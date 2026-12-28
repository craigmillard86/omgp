"""Regression tests for the story-release workflows (ready-gate.yml, promote-queued.yml).

The workflows only fire on real label/close events, so their github-script bodies are
extracted from the YAML here and executed VERBATIM by tests/workflows/story_gate_harness.js
against a mocked GitHub API. Added after the review of PR #90 found that the evidence for a
section-parser fix was a one-off manual check with nothing committed (CLAUDE.md rule 8).
Cases include the two reported bugs: #26's bold section titles reading as "all sections
missing", and a bold aside inside a section ending it early (hiding a later dependency)."""
from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import subprocess

import pytest
import yaml

ROOT = pathlib.Path(__file__).resolve().parents[2]
HARNESS = ROOT / "tests" / "workflows" / "story_gate_harness.js"


def _script(workflow: str, job: str, step_id: str | None = None) -> str:
    """The github-script body of a job, or of one step in it.

    Without `step_id` this returns the FIRST github-script step, which is what every caller
    predating 2026-09-12 expects. That default is also why a job's later steps were never
    tested: agent-dispatch and review-fix each carry a second github-script step whose
    `if: failure()` guard could not fire for a run that exits success having produced nothing,
    and no test could see it. Select by `id` to reach those.
    """
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / workflow).read_text())
    steps = wf["jobs"][job]["steps"]
    scripts = [s for s in steps if "actions/github-script" in s.get("uses", "")]
    if step_id is None:
        return next(s["with"]["script"] for s in scripts)
    return next(s["with"]["script"] for s in scripts if s.get("id") == step_id)


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_story_release_scripts_against_mocked_github(tmp_path):
    scripts = {"gate": _script("ready-gate.yml", "validate"), "promote": _script("promote-queued.yml", "promote")}
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps(scripts))
    r = subprocess.run(["node", str(HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


# --- ci-failure-router.yml (GOVERNANCE.md §4 "CI-failure auto-resolution") ---------------------

ROUTER = ROOT / ".github" / "workflows" / "ci-failure-router.yml"
ROUTER_HARNESS = ROOT / "tests" / "workflows" / "ci_failure_router_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_ci_failure_router_routing_against_mocked_github(tmp_path):
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"route": _script("ci-failure-router.yml", "route"),
                             "sweep": _script("ci-failure-router.yml", "sweep")}))
    r = subprocess.run(["node", str(ROUTER_HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


def _run_cfg_step(cfg_script: str, cwd: pathlib.Path, tmp_path: pathlib.Path) -> str:
    """Execute a cfg `run:` block verbatim the way the runner would, returning the max= value."""
    gh_out = tmp_path / f"gh_out_{abs(hash(cfg_script + str(cwd)))}"
    gh_out.write_text("")
    subprocess.run(["bash", "-euo", "pipefail", "-c", cfg_script], cwd=cwd, check=True, timeout=30,
                   env={**os.environ, "GITHUB_OUTPUT": str(gh_out)})
    return dict(l.split("=", 1) for l in gh_out.read_text().splitlines() if "=" in l).get("max", "")


def test_ci_failure_router_wiring(tmp_path):
    """The bounds that make the loop safe live in the YAML, not only in the script."""
    wf = yaml.safe_load(ROUTER.read_text())
    on = wf[True] if True in wf else wf["on"]           # PyYAML reads the bare key `on` as True
    assert set(on["workflow_run"]["workflows"]) == {"ci", "security"}
    assert on["workflow_run"]["types"] == ["completed"]
    assert "head_branch" in wf["concurrency"]["group"] and wf["concurrency"]["cancel-in-progress"] is False
    route, autofix = wf["jobs"]["route"], wf["jobs"]["autofix"]
    # The cfg step is the bound's only real input, so it is EXECUTED here, not just grepped
    # (red-team round 2 on #120: a copy-paste of the sed to a different key left the ruling
    # inert with the whole suite green). Against the real config it must yield the configured
    # digits; against an operator's `0  # OFF` it must yield 0 — the off-switch fails CLOSED.
    cfg = next(st for st in route["steps"] if st.get("id") == "cfg")["run"]
    assert "auto_fix_max_attempts" in cfg
    # Shape pin accepting every DOCUMENTED form (review+red-team round 4 on #120: the first
    # shape pin rejected `0  # OFF`, `-1` and quoted values — the very forms agent-config.yml
    # documents — so pulling the off-switch turned ci-gate red repo-wide). The VALUE
    # semantics (fail-closed 2, <1 disables, clamp 10) are pinned by harness cases.
    _KNOB = re.compile(r'^auto_fix_max_attempts: *"?(-?\d+)"?( *#.*)?$', re.M)
    _m = _KNOB.findall((ROOT / ".github" / "agent-config.yml").read_text())
    assert _m, "auto_fix_max_attempts missing or in an undocumented form"
    want = _m[-1][0]  # last match: YAML last-key-wins, matching the cfg step's tail -1
    assert _run_cfg_step(cfg, ROOT, tmp_path) == want
    # The sed's whole contract (red-team round 4 on #120): documented forms pass through,
    # digit-PREFIX values do NOT truncate — they emit nothing and the route script fails
    # closed to 2. `0x10` truncating to `0` silently disabled auto-fix.
    synth = tmp_path / "synth"
    (synth / ".github").mkdir(parents=True)
    for raw, expect in [("0  # OFF during incident", "0"), ("-1", "-1"), ('"4"', "4"),
                        ("1e3", ""), ("0x10", ""), ("4.9", ""), ("4 attempts", "")]:
        (synth / ".github" / "agent-config.yml").write_text(f"auto_fix_max_attempts: {raw}\n")
        assert _run_cfg_step(cfg, synth, tmp_path) == expect, raw
    # least privilege per job (review on #96): the always-running router holds no OIDC/contents/actions write
    assert "permissions" not in wf
    assert autofix["permissions"]["id-token"] == "write" and autofix["permissions"]["contents"] == "write"
    assert "id-token" not in route["permissions"] and route["permissions"].get("contents", "read") == "read" and route["permissions"]["actions"] == "read"
    # Hard-failure conclusions all route (red-team round 2): the guard, the script re-check
    # and the sweep filter share the same three-conclusion set.
    assert '["failure", "timed_out", "startup_failure"]' in route["if"] and "head_repository.full_name == github.repository" in route["if"]
    _st = next(st for st in wf["jobs"]["route"]["steps"] if "actions/github-script" in st.get("uses", ""))
    assert "MAX_ATTEMPTS" in _st.get("env", {})   # bound is the agent-config knob (ruling 2026-09-03)
    # red-team #120 F1: the sweep holds NO bound — it re-delivers even at/after exhaustion,
    # because the escalation is the router decision that needs the delivery backstop most.
    _sw = next(st for st in wf["jobs"]["sweep"]["steps"] if "actions/github-script" in st.get("uses", ""))
    assert "MAX_ATTEMPTS" not in _sw.get("env", {})
    # (the documented-forms knob pin lives above, beside the executed cfg step)
    assert autofix["needs"] == "route" and "route.outputs.route == 'autofix'" in autofix["if"]
    action = next(s for s in autofix["steps"] if "claude-code-action" in s.get("uses", ""))
    assert "claude_code_oauth_token" in action["with"]
    for must in ("CLAUDE.md", "OPERATING-POLICY", "gh run view --log-failed", "./pipeline.sh", "environmental", "gh run rerun"):
        assert must in action["with"]["prompt"], must
    tools = action["with"]["claude_args"]
    assert "Bash(git*)" in tools and "Bash(gh run rerun*)" in tools and "Bash(gh pr create*)" not in tools
    assert autofix["steps"][0]["with"]["ref"] == "${{ needs.route.outputs.branch }}"
    # docs/OPEN-QUESTIONS.md 2026-08-31 fix (a): a push carrying GITHUB_TOKEN credentials
    # suppresses the workflow_run delivery for the CI run it starts, so the router never saw
    # its own attempt's failure. The agent must push with the Claude App token instead.
    assert autofix["steps"][0]["with"]["persist-credentials"] is False
    # ...and the autofix job must read the failure from the router's outputs, so the
    # dispatch path (belt (b)) routes through exactly the same code as the event path.
    assert "github.event.workflow_run" not in yaml.dump(autofix)


def test_ci_failure_router_delivery_backstop():
    """Belt (b) from the same entry: workflow_run delivery is not trustworthy for this loop,
    so a scheduled sweep re-dispatches failures the router never saw. Demonstrated on #108:
    neither the auto-fix push's CI failure nor a manual `gh run rerun` produced a router run,
    and attempt 2 could not fire by any existing mechanism."""
    wf = yaml.safe_load(ROUTER.read_text())
    on = wf[True] if True in wf else wf["on"]
    assert "schedule" in on and on["schedule"], "no scheduled sweep"
    assert "run_id" in on["workflow_dispatch"]["inputs"], "no manual routing path for a suppressed failure"
    sweep = wf["jobs"]["sweep"]
    assert sweep["permissions"]["actions"] == "write"           # dispatching the router
    assert sweep["permissions"].get("contents", "read") == "read"   # the sweep never writes code
    assert "schedule" in sweep["if"] and "inputs.run_id" in sweep["if"]
    script = next(s for s in sweep["steps"] if "actions/github-script" in s.get("uses", ""))["with"]["script"]
    # The sweep decides nothing about the failure: it re-delivers, the bounds stay in `route`
    # (red-team #120 F1: it must NOT stop at the bound — exhaustion needs delivery too).
    for must in ("agent-authored", "needs-human", "ci-failure-router sha=", "createWorkflowDispatch"):
        assert must in script, must
    assert "MAX_ATTEMPTS" not in script
    assert "addLabels" not in script and "claude" not in script.lower()
    route = wf["jobs"]["route"]
    assert "workflow_dispatch" in route["if"] and "inputs.run_id" in route["if"]


def test_main_ci_failures_reach_triage():
    """The router files the issue; agent-triage handles it exactly like nightly-failure."""
    triage = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-triage.yml").read_text())
    assert "'ci-failure'" in triage["jobs"]["triage"]["if"] and "'nightly-failure'" in triage["jobs"]["triage"]["if"]


# --- WIP cap as a knob, counting stories (ruling 2026-09-03) -----------------------------------

PICK_HARNESS = ROOT / "tests" / "workflows" / "agent_pick_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_agent_pick_wip_cap_against_mocked_github(tmp_path):
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"pick": _script("agent-dispatch.yml", "pick")}))
    r = subprocess.run(["node", str(PICK_HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


def test_wip_cap_wiring():
    """The knob is a T3 config value read by the workflow, not a constant in the script."""
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    assert "wip_cap: 4" in cfg
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-dispatch.yml").read_text())
    steps = wf["jobs"]["pick"]["steps"]
    script_step = next(s for s in steps if "actions/github-script" in s.get("uses", ""))
    assert "WIP_CAP" in script_step.get("env", {})
    gov = (ROOT / "docs" / "GOVERNANCE.md").read_text()
    assert "wip_cap" in gov


def test_dispatch_implement_may_run_the_bootstrap_pipeline():
    """The dispatch allow-list was `Bash(./pipeline.sh*)` only, and a `PATH=...`-prefixed
    invocation does not start with that literal — so every `PATH=/usr/bin:/bin ./pipeline.sh`
    the #62 agent tried was denied outright (comments on #62, 2026-09-15 06:47 and 19:33: the
    same denial both times). This pins the grant that lifts that denial on BOTH Claude steps,
    and pins it as the exact literal, not a `PATH=*` wildcard: the `gh pr edit*` lesson
    (review-fix, round 2 on #466) is that a wide trailing wildcard on a grant spans the rest of
    the command line, so scope stays a literal prefix, matching every other grant's shape
    (`Bash(./pipeline.sh*)` itself already carries that same accepted trailing-wildcard risk for
    pipeline.sh's own flags — this doesn't widen that, only what may precede it).

    WHAT THIS DOES NOT ESTABLISH (rule 11; copilot review on #617, confirmed): lifting the denial
    does not make #62's AC2 — "the bootstrap g++ fallback path (`cmake` masked from `PATH`)" —
    reachable in this job. The `Toolchain` step apt-installs cmake, which the Debian/Ubuntu
    package puts in `/usr/bin`, so `command -v cmake` still succeeds under that PATH and
    `pipeline.sh:181` takes the CMake branch; the same PATH also hides the pip-installed pinned
    clang-format that `stage_quality` requires on CI. The last assertion below pins the first
    half of that — it fails the day the cmake install moves or goes away, which is the day
    `docs/OPEN-QUESTIONS.md`'s 2026-09-15 AC2 entry (options A/B/C, ruling PENDING) needs
    revisiting."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-dispatch.yml").read_text())
    steps = wf["jobs"]["implement"]["steps"]
    claude = [s for s in steps if "claude-code-action" in s.get("uses", "")]
    assert len(claude) == 2, "expected the first attempt and the one retry"
    for st in claude:
        granted = set(re.search(r'--allowedTools "([^"]*)"', st["with"]["claude_args"]).group(1).split(","))
        assert "Bash(PATH=/usr/bin:/bin ./pipeline.sh*)" in granted, (
            st.get("id"), "the bootstrap-path grant must be present, exact, and unwidened")
        assert not any(g.startswith("Bash(PATH=") and g != "Bash(PATH=/usr/bin:/bin ./pipeline.sh*)" for g in granted), (
            st.get("id"), "no broader PATH= grant than the one AC2 evidence needs")
    toolchain = "\n".join(s.get("run", "") for s in steps)
    assert "install -y cmake" in toolchain, (
        "this job still installs cmake into /usr/bin, so the grant above lifts a denial but does "
        "NOT force pipeline.sh's bootstrap branch — see docs/OPEN-QUESTIONS.md 2026-09-15 '#62 "
        "(T044) AC2'. If this assertion fails, that entry is stale and must be re-ruled.")


# The jobs still to be changed. An edit to their workflows stops the reviews of the PR that makes it
# (the action refuses a workflow file that differs from the default branch's), so it goes alone.
CHECKOUT_CREDENTIAL_STILL_STORED = {"claude-review.yml:review", "red-team.yml:attack-pr",
                                    "red-team.yml:attack-protocol"}


def test_no_agent_job_stores_the_checkout_credential():
    """#1541: an agent listed git's configuration and printed the job's GitHub credential, which
    actions/checkout had stored in a file it includes. Any agent that can read a file can read that
    one, whatever commands it may run, so no job that runs an agent may store it. A control, not a
    guarantee: it covers the checkout's credential only, not the action's own token."""
    stored, agent_jobs = set(), set()
    for path in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        for name, job in yaml.safe_load(path.read_text(encoding="utf-8"))["jobs"].items():
            steps = job.get("steps", [])
            if not any("claude-code-action" in s.get("uses", "") for s in steps):
                continue
            agent_jobs.add(f"{path.name}:{name}")
            for s in steps:
                if (s.get("uses", "").startswith("actions/checkout@")
                        and s.get("with", {}).get("persist-credentials") is not False):
                    stored.add(f"{path.name}:{name}")
    assert len(agent_jobs) == 11, agent_jobs   # the loop found them; a new one is a decision
    assert stored == CHECKOUT_CREDENTIAL_STILL_STORED


# --- model tiers for agent workflows (ruling 2026-08-31) ---------------------------------------

def _claude_steps(workflow):
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / workflow).read_text())
    return [s for j in wf["jobs"].values() for s in j.get("steps", []) if "claude-code-action" in s.get("uses", "")]


# The per-loop model pin, keyed by workflow file because that is the granularity the model-tier
# rulings are written at. The 2026-09-11 ruling put all ten loops on claude-opus-5; the
# 2026-12-20 ruling (#1101) moved agent-dispatch's `implement` loop alone to claude-opus-5-5 and
# left the other nine; the 2026-12-26 ruling moved that same loop on to claude-opus-5-6. A ruling that moves one loop adds one entry here; it must not be
# expressed by weakening the comparison below.
MODEL_DEFAULT = "claude-opus-5"
MODEL_BY_WORKFLOW = {"agent-dispatch.yml": "claude-opus-5-6"}


def test_every_agent_loop_runs_on_opus():
    """Rulings 2026-09-11, 2026-12-20 and 2026-12-26 (docs/OPEN-QUESTIONS.md): every Claude loop runs
    claude-opus-5 -- the implementation loops (router auto-fix, mentions, review-fix) as well as
    the judgement loops -- EXCEPT agent-dispatch's `implement` loop, which runs claude-opus-5-6
    (MODEL_BY_WORKFLOW). No step may fall back to the action's default model.

    The model id is matched as an EXACT token, not a substring. Until 2026-12-20 this asserted
    `"--model claude-opus-5" in args`, which `--model claude-opus-5-5` also satisfies -- so it
    could not tell those two ids apart, would not go red when a loop was moved to a neighbouring
    id, would not catch a half-applied move (one step moved and its twin left behind), and
    silently accepted any future claude-opus-5* id. See #1098.

    Checked over EVERY workflow file, not only the named list, so a new workflow that adds a
    Claude step without the flag fails here. The named list is kept as well, so a loop that
    loses its Claude step (and would pass the sweep vacuously) is noticed too."""
    LOOPS = ["claude-review.yml", "red-team.yml", "story-enrich.yml", "agent-converge-audit.yml",
             "agent-triage.yml", "continuous-improvement.yml",
             "agent-dispatch.yml", "ci-failure-router.yml", "claude-mention.yml", "review-fix.yml"]
    for wfn in LOOPS:
        assert _claude_steps(wfn), f"{wfn} no longer has a Claude step"
    swept = 0
    for path in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        expect = MODEL_BY_WORKFLOW.get(path.name, MODEL_DEFAULT)
        for s in _claude_steps(path.name):
            swept += 1
            args = s["with"].get("claude_args", "")
            assert args.count("--model") == 1, (
                path.name, s.get("name"), "exactly one --model flag; zero falls back to the "
                "action default, two is ambiguous")
            found = re.search(r"--model\s+(\S+)", args).group(1)
            assert found == expect, (
                path.name, s.get("name"), f"model is {found!r}, expected {expect!r}")
    assert swept >= len(LOOPS)


def test_the_implement_loop_checks_the_model_it_ran_on():
    """#1505: an exact pin says what was asked for, not what ran. The action writes every
    pass to ONE fixed path, so each pass is judged before the next can overwrite it, and the
    first pass's file is removed before the retry. finalize is always() and reads only detect's
    outputs so that a mismatch
    can never keep a claim from being released."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-dispatch.yml").read_text())
    steps = wf["jobs"]["implement"]["steps"]
    ids = [s.get("id") for s in steps]
    step = steps[ids.index("model")]
    assert step["env"]["PINNED"] == MODEL_BY_WORKFLOW["agent-dispatch.yml"]
    assert step["env"]["EXEC_FILE"] == "${{ steps.agent.outputs.execution_file }}"
    assert step["if"] == "always() && steps.agent.conclusion != 'skipped'"
    retry = steps[ids.index("model_retry")]
    assert retry["env"]["EXEC_FILE"] == "${{ steps.agent_retry.outputs.execution_file }}"
    assert retry["if"] == "always() && steps.agent_retry.conclusion != 'skipped'"
    assert retry["env"]["PINNED"] == step["env"]["PINNED"]
    for s in (step, retry):
        assert "checkModel" in s["with"]["script"]
    order = [ids.index(i) for i in ("agent", "detect", "model", "agent_retry", "detect_retry", "model_retry", "finalize")]
    assert order == sorted(order), order
    between = steps[ids.index("model") + 1:ids.index("agent_retry")]
    settle = [s for s in between if s.get("if") == steps[ids.index("agent_retry")]["if"]]
    assert len(settle) == 1 and 'rm -f "$EXEC_FILE"' in settle[0]["run"]
    assert settle[0]["env"]["EXEC_FILE"] == step["env"]["EXEC_FILE"]
    assert str(steps[ids.index("finalize")]["if"]) == "always()"


# --- agent PR approval below T3 (ruling 2026-08-31) --------------------------------------------

APPROVE_HARNESS = ROOT / "tests" / "workflows" / "agent_approve_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_agent_approval_against_mocked_github(tmp_path):
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"approve": _script("agent-approve.yml", "approve")}))
    r = subprocess.run(["node", str(APPROVE_HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


def test_agent_approval_wiring():
    """The safety properties live in the YAML. Hardened per the Copilot review on #103:
    approval runs from the DEFAULT-BRANCH workflow definition (issue_comment trigger), so a
    PR cannot rewrite the gate, the tier resolver, or the knob in its own diff — the
    pull_request-triggered claude-review runs the PR's own workflow version and must
    therefore never hold the approval logic."""
    review = yaml.safe_load((ROOT / ".github" / "workflows" / "claude-review.yml").read_text())
    on = review[True] if True in review else review["on"]
    assert "synchronize" in on["pull_request"]["types"]          # verdicts must exist for the CURRENT head
    prompt = next(s for s in review["jobs"]["review"]["steps"] if "claude-code-action" in s.get("uses", ""))["with"]["prompt"]
    assert "VERDICT(review):" in prompt and "head" in prompt
    assert "approve" not in review["jobs"]                       # never in the PR-controlled workflow
    approve_wf = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-approve.yml").read_text())
    aon = approve_wf[True] if True in approve_wf else approve_wf["on"]
    # `created` alone missed the deciding verdict on PR #610 (2026-09-15): claude-code-action
    # posts its verdict comment as a placeholder, then EDITS it in — the `created` webhook fires
    # on the pre-verdict body, and no later event ever re-checked the finalised one. agent-merge's
    # sweep then tried to merge on a verdict that was never actually approved and hit GitHub's
    # branch-protection 405. `edited` must be a member too; script logic is action-agnostic
    # (doesn't read context.payload.action) so no script change is required, only the trigger.
    assert set(aon["issue_comment"]["types"]) == {"created", "edited"}
    approve = approve_wf["jobs"]["approve"]
    assert "issue.pull_request" in approve["if"] and "VERDICT(" in approve["if"]
    # The author guard is the fence around the surface `edited` widens, so pin it here too:
    # dropping it from the job `if:` used to pass this test (red team on #614, F4). Runtime
    # impact of dropping it is nil — the script re-checks it — but a gate's `if:` is exactly
    # where a fence is expected to be readable.
    assert "comment.user.login == 'claude[bot]'" in approve["if"]
    assert approve["permissions"] == {"contents": "read", "pull-requests": "write"}
    steps = approve["steps"]
    checkout = next(s for s in steps if "actions/checkout" in s.get("uses", ""))
    assert "ref" not in checkout.get("with", {})                 # issue_comment checks out the DEFAULT branch
    redteam = yaml.safe_load((ROOT / ".github" / "workflows" / "red-team.yml").read_text())
    rt_on = redteam[True] if True in redteam else redteam["on"]
    # At T2 approval needs a red-team verdict for the CURRENT head, so red-team must re-run
    # per push exactly as claude-review does (live gap: no red-team run existed for #108's
    # auto-fixed head 58e4e91, 2026-08-31).
    assert "synchronize" in rt_on["pull_request"]["types"]
    rt_prompt = next(s for s in redteam["jobs"]["attack-pr"]["steps"] if "claude-code-action" in s.get("uses", ""))["with"]["prompt"]
    assert "VERDICT(red-team):" in rt_prompt
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    assert "auto_approve_max_tier: 2" in cfg


# Reads of the webhook action, in the spellings a gate could plausibly use. The plain
# `payload.action` substring is not enough on its own: `const {action} = context.payload`
# walks straight past it (red team round 2 on #614, F1, demonstrated with a mutant that kept
# the whole suite green). This regex closes the spellings we know of — it is still a SPELLING
# check, so it is the cheap early warning, not the guarantee. The property itself ("the script
# decides identically on created and on edited") is pinned behaviourally by the action-parity
# cases in tests/workflows/agent_approve_harness.js, which no rewording evades.
_ACTION_READ = re.compile(
    r"payload\s*\.\s*action\b"                       # context.payload.action
    r"|payload\s*\[\s*['\"]action['\"]\s*\]"         # context.payload['action']
    r"|github\.event\.action\b"                      # ${{ github.event.action }} in an if:
    r"|\{[^{}]*\baction\b[^{}]*\}\s*=\s*[\w.]*payload"   # const {action} = context.payload
)


def _issue_comment_workflows() -> dict:
    """Every workflow in .github/workflows triggered by `issue_comment`, parsed."""
    found = {}
    for path in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        wf = yaml.safe_load(path.read_text())
        on = wf.get(True, wf.get("on"))
        if isinstance(on, dict) and "issue_comment" in on:
            found[path.name] = wf
    return found


def test_issue_comment_gates_are_action_agnostic():
    """Every `issue_comment` gate must decide the same way on `created` and on `edited`.

    This is the ENTIRE argument for why widening a trigger to `[created, edited]` (PR #614,
    live gap on #610) needs no script change — and before this test it was asserted only in
    prose, in a workflow comment and a test comment (red team on #614, F3). CLAUDE.md rule 11:
    a claim that holds only by the current contents of a file is a control, not a guarantee,
    unless something executable pins it.

    What THIS test establishes, and what it does not (round 2 on #614, F1): it is a spelling
    scan over every job `if:`, step `if:` and github-script body of every issue_comment-triggered
    workflow — not just the first script of one job, which is all `_script()` returns and is why
    a read inserted into review-fix's `fix` job used to pass. A scan cannot establish a semantic
    property; `agent_approve_harness.js` runs the approve script on both payload shapes and
    demands an identical decision, and that is where the property is actually pinned.
    """
    gates = _issue_comment_workflows()
    # Non-vacuity: the four decision gates must be among what was discovered, so a rename or a
    # parse change cannot quietly reduce this test to iterating over nothing.
    assert {"agent-approve.yml", "agent-merge.yml", "review-fix.yml", "review-followups.yml"} <= set(gates)
    for name, wf in gates.items():
        sources = []
        for job in wf["jobs"].values():
            sources.append(str(job.get("if", "")))
            for step in job.get("steps", []):
                sources.append(str(step.get("if", "")))
                if "actions/github-script" in step.get("uses", ""):
                    sources.append(step["with"]["script"])
        for src in sources:
            assert not _ACTION_READ.search(src), (
                f"{name}: the gate branches on the webhook action, so `edited` is no longer "
                "a no-op for it — re-argue the edited path before landing this")


def test_bot_triggered_agent_workflows_allow_their_bot_actors():
    """A repository_dispatch sent with GITHUB_TOKEN runs as github-actions[bot], and
    claude-code-action refuses bot actors unless named (first hit: #77 on claude-review;
    live failure: run 33332211854 — the #93 backlog-changed nudge claimed #28, then
    implement died 'Workflow initiated by non-human actor: github-actions'). Every
    workflow whose claude-code-action step can be reached from a bot-caused trigger
    must declare that bot in allowed_bots."""
    for workflow, bot in [("agent-dispatch.yml", "github-actions"),   # repository_dispatch: backlog-changed (ready-gate, GITHUB_TOKEN)
                          ("agent-triage.yml", "github-actions"),     # issues.labeled by nightly/ci-failure-router
                          ("ci-failure-router.yml", "github-actions"),  # workflow_run caused by bot pushes/dispatches
                          ("claude-review.yml", "claude"),            # agent PRs are opened by the Claude App
                          ("claude-review.yml", "github-actions"),    # synchronize from a router auto-fix push runs as github-actions (live: run 33435939888 on #108)
                          ("claude-review.yml", "dependabot"),        # a Dependabot PR's own push is the triggering actor (live 401 on #661, 2026-09-20)
                          ("claude-review.yml", "Copilot"),           # a Copilot coding-agent push (e.g. resolving conflicts) is the triggering actor (live 401 on #647, 2026-09-20)
                          ("red-team.yml", "claude"),
                          ("red-team.yml", "github-actions"),     # same synchronize path once red-team gains it; opened-by-bot today
                          ("red-team.yml", "dependabot"),         # same class as claude-review.yml above
                          ("red-team.yml", "Copilot"),            # same class as claude-review.yml above
                          ("review-fix.yml", "claude")]:          # the trigger is claude[bot]'s own findings verdict
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / workflow).read_text())
        actions = [s for j in wf["jobs"].values() for s in j.get("steps", []) if "claude-code-action" in s.get("uses", "")]
        assert actions, workflow
        for a in actions:
            assert bot in a["with"].get("allowed_bots", ""), (workflow, "allowed_bots must include " + bot)


def test_router_labels_are_provisioned():
    setup = (ROOT / "tools" / "gh-setup.sh").read_text()
    # auto-fix-1..10: the knob clamps at 10 and the first-free-index write can reach any of
    # them, so every label the router can create is provisioned (review round 3 on #120).
    for l in (*[f"auto-fix-{n}" for n in range(1, 11)], "ci-failure",
              "review-fix-1", "review-fix-2", "review-fix-3", "review-fix-4"):
        assert f"L {l} " in setup or f'L "{l}"' in setup, l


# --- review-finding auto-resolution (review-fix.yml) -------------------------------------------

REVIEW_FIX = ROOT / ".github" / "workflows" / "review-fix.yml"
REVIEW_FIX_HARNESS = ROOT / "tests" / "workflows" / "review_fix_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_review_fix_gate_against_mocked_github(tmp_path):
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"gate": _script("review-fix.yml", "gate")}))
    r = subprocess.run(["node", str(REVIEW_FIX_HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


def test_review_fix_wiring():
    """The loop that closes the review-findings gap: claude-review and red-team are
    read-only and agent-approve only WITHHOLDS approval, so before this workflow a
    green-CI agent PR carrying findings stalled with no agent able to act. Its safety
    properties live in the YAML, like the CI router's."""
    wf = yaml.safe_load(REVIEW_FIX.read_text())
    on = wf[True] if True in wf else wf["on"]
    # Default-branch definition runs (same rationale as agent-approve): a PR cannot rewrite
    # this loop's own bounds in its own diff.
    # FIXED (#614 red team, 2026-09-15): `edited` was missing here for the #610 reason — a
    # `findings` verdict that claude-code-action edits into its placeholder would never have
    # started this loop, and the gate's `listComments` rescan could not have recovered it,
    # because a rescan only ever happens inside a run that was triggered. This one was less
    # urgent than review-followups for the failure DIRECTION, not the rescan: a missed verdict
    # stalled the PR (visible, human-resolvable) instead of dropping a record silently — landed
    # anyway, for parity.
    # The bound below is deliberate (round-2 review + red team F2, #614): `created` must stay,
    # `edited` may be present — but nothing else may. `deleted` is the type that must never
    # appear: that webhook carries the PRE-delete body, so a retracted verdict would still start
    # the fix loop.
    types = set(on["issue_comment"]["types"])
    assert "created" in types and types <= {"created", "edited"}
    gate, fix = wf["jobs"]["gate"], wf["jobs"]["fix"]
    assert "claude[bot]" in gate["if"] and "VERDICT(" in gate["if"]
    checkout = next(s for s in gate["steps"] if "actions/checkout" in s.get("uses", ""))
    assert "ref" not in checkout.get("with", {})            # issue_comment checks out the DEFAULT branch
    # least privilege: only the fix job may write code
    assert gate["permissions"].get("contents", "read") == "read" and "id-token" not in gate["permissions"]
    assert fix["permissions"]["contents"] == "write" and fix["permissions"]["id-token"] == "write"
    assert fix["needs"] == "gate" and "gate.outputs.go == 'yes'" in fix["if"]
    assert fix["steps"][0]["with"]["ref"] == "${{ needs.gate.outputs.branch }}"
    assert fix["steps"][0]["with"]["persist-credentials"] is False   # the push must re-trigger review/CI
    action = next(s for s in fix["steps"] if "claude-code-action" in s.get("uses", ""))
    prompt = _prompt_text("review-fix.yml", "fix")   # follows the .github/agent-prompts/ hoist
    for must in ("CLAUDE.md", "OPERATING-POLICY", "./pipeline.sh", "tests/vectors/",
                 "protocol/omgp-protocol.yaml", "SCOPE POLICY", "BLOCKING finding"):
        assert must in prompt, must
    # The bound lives in agent-config.yml, not in the workflow: retuning it must not need a
    # workflow-scope push, because the fixer agent itself cannot edit .github/workflows/*.
    gate_script = next(s for s in gate["steps"] if "actions/github-script" in s.get("uses", ""))["with"]["script"]
    assert "review_fix_max_attempts" in gate_script and "ATTEMPT_LABELS" in gate_script
    assert "review-fix-1" not in gate_script.replace("`review-fix-${i + 1}`", "")   # no hard-coded attempt list
    assert "review_fix_max_attempts: 4" in (ROOT / ".github" / "agent-config.yml").read_text()
    # The scope policy (#134) is the point of the loop: findings route by SCOPE, not severity —
    # blocking findings are fixed, follow-ups become issues, and a fix may SHRINK the diff
    # (removing out-of-scope machinery, not only adding) — the lever that ends #128-style creep.
    assert "A FOLLOW-UP finding" in prompt
    assert "you MAY SHRINK" in prompt   # a blocking fix may remove out-of-scope work, not only add
    # No silent all-follow-up stop branch (#136 red-team liveness fix): a `findings` verdict
    # always means blocking, so the fixer always has work — the guardrail/liveness pins live
    # in test_scope_routing_guardrails_are_pinned.
    # The fixer must not touch the loop's own bounds, open PRs, or approve anything.
    assert ".github/workflows/" in prompt and "Do not approve" in prompt
    tools = action["with"]["claude_args"]
    assert "Bash(gh pr create*)" not in tools and "Bash(gh pr review*)" not in tools and "Bash(gh pr merge*)" not in tools
    # Both reviewers must emit the severity tokens the policy routes on.
    for wfn, job in (("claude-review.yml", "review"), ("red-team.yml", "attack-pr")):
        p = next(s for s in yaml.safe_load((ROOT / ".github" / "workflows" / wfn).read_text())["jobs"][job]["steps"]
                 if "claude-code-action" in s.get("uses", ""))["with"]["prompt"]
        assert "`[HIGH]`" in p and "`[MEDIUM]`" in p and "`[LOW]`" in p, wfn


def _prompt_text(wfn, job):
    """The prompt a Claude step actually runs, following the file hoist if there is one.

    agent-dispatch and review-fix read ONE prompt from .github/agent-prompts/ so their first pass
    and their retry cannot diverge (#361 AC2). The content pins below must follow that indirection
    rather than read `${{ steps.prompt.outputs.text }}`: a pin that reads the expression does not
    fail, it passes VACUOUSLY — and several of these assertions are negative ("must NOT say"),
    which would then stop checking anything at all."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / wfn).read_text(encoding="utf-8"))
    steps = wf["jobs"][job]["steps"]
    prompt = next(s for s in steps if "claude-code-action" in s.get("uses", ""))["with"]["prompt"]
    # "Contains an expression" is not "is a reference": claude-review and red-team keep their
    # prompts inline and merely interpolate values into them. Only a prompt whose ENTIRE value is
    # the loader step's output follows the hoist.
    stripped = prompt.strip()
    if not (stripped.startswith("${{") and stripped.endswith("}}") and "outputs.text" in stripped):
        return prompt
    refs = [m for st in steps for m in re.findall(r"\.github/agent-prompts/[\w.-]+\.md", str(st.get("run", "")))]
    assert refs, f"{wfn}:{job} uses an expression for its prompt but no step names a prompt file"
    return (ROOT / refs[0]).read_text(encoding="utf-8")


def _verdict_prompt(wfn, job):
    return _prompt_text(wfn, job)


def test_scope_routing_guardrails_are_pinned():
    """#136 red team [HIGH]: the ruling's permissive half (FOLLOW-UP / MAY SHRINK) was pinned,
    but the sentences that BOUND it were not — so inverting "when unsure, BLOCK" to "prefer
    FOLLOW-UP" kept the suite green. The guardrails are what make the loosening safe; pin them.

    - Both verdict-emitting reviewers must carry the never-defer rule and key `clean` off the
      absence of BLOCKING findings (not the absence of all findings).
    - review-fix must state that a defect/security/weakened-test/spec-divergence is ALWAYS
      blocking, whatever its label."""
    review = _verdict_prompt("claude-review.yml", "review")
    assert "NEVER route a defect" in review, "claude-review dropped the never-defer guardrail"
    assert "When unsure, BLOCK" in review, "claude-review dropped the tie-breaker"
    assert "NO BLOCKING findings" in review, "claude-review verdict must key off BLOCKING findings"

    redteam = _verdict_prompt("red-team.yml", "attack-pr")
    assert "NEVER route a weakness the change introduced" in redteam, "red-team dropped the never-defer guardrail"
    assert "no CONFIRMED BLOCKING finding" in redteam, "red-team verdict must key off BLOCKING findings"
    # The FOLLOW-UP class must be an ADVERSARIAL still-report, not a licence to stay quiet.
    assert "Still report it" in redteam and "falsification is your job" in redteam

    fix = _verdict_prompt("review-fix.yml", "fix")
    assert "ALWAYS blocking" in fix, "review-fix dropped the never-defer guardrail"
    # Liveness (#136 red team [MEDIUM]): no silent "all follow-up -> stop" branch that leaves
    # a findings verdict with no push and no escalation.
    assert "change\n                 no code" not in fix and "change no code" not in fix, (
        "review-fix must not silently stop on an all-follow-up verdict (stall with no escalation)")


# --- review follow-up filer (review-followups.yml, scope ruling #134) --------------------------

REVIEW_FOLLOWUPS = ROOT / ".github" / "workflows" / "review-followups.yml"
REVIEW_FOLLOWUPS_HARNESS = ROOT / "tests" / "workflows" / "review_followups_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_review_followups_filer_against_mocked_github(tmp_path):
    """The FOLLOW-UPS section needs a consumer, or an out-of-scope suggestion evaporates (#136
    red team, MEDIUM). This runs the filer's github-script verbatim: parse the section, strip
    the title, dedup open tasks, cap a runaway, and label `task` only."""
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"file": _script("review-followups.yml", "file")}))
    r = subprocess.run(["node", str(REVIEW_FOLLOWUPS_HARNESS), str(f), str(ROOT)],
                       capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout and "cases passed" in r.stdout


def test_review_followups_wiring():
    """Safety lives in the YAML: default-branch definition (a PR can't rewrite it), least
    privilege, and it files `task` only — never a label that releases work to the dispatcher."""
    wf = yaml.safe_load(REVIEW_FOLLOWUPS.read_text())
    on = wf[True] if True in wf else wf["on"]
    # Same bound as review-fix, same reason: `edited` may be added, `deleted` may not — this
    # filer decides entirely from the webhook payload, so under `deleted` it would file `task`
    # issues out of the body of a comment that no longer exists (round-2 red team F2, #614).
    types = set(on["issue_comment"]["types"])
    assert "created" in types and types <= {"created", "edited"}
    # FIXED (#614 red team, 2026-09-15, BLOCKING there): `edited` was load-bearing HERE in a way
    # it is not for the other three `issue_comment` decision gates (agent-approve, agent-merge,
    # review-fix all rescan). This filer reads only `context.payload.comment` and never calls
    # `listComments` — pinned below — so a `## FOLLOW-UPS` section that claude-code-action edits
    # into its placeholder had NO later event able to recover it: those proposals would not have
    # been filed late, they would never have been filed, which is exactly what GOVERNANCE.md's
    # "scheduled, not dropped" promises cannot happen. `types: [created, edited]` is the fix;
    # the assertion below stays as the invariant it always was — this filer relies on the
    # triggering comment's own (now possibly edited) body being enough, never on a rescan.
    assert "listComments" not in _script("review-followups.yml", "file"), (
        "this filer has gained a rescan, which changes why `edited` alone is sufficient here — "
        "re-read the comment above and update it")
    perms = wf["permissions"]
    assert perms["issues"] == "write" and perms.get("contents", "read") == "read" and "id-token" not in perms
    job = wf["jobs"]["file"]
    for must in ("issue.pull_request", "claude[bot]", "VERDICT(", "## FOLLOW-UPS"):
        assert must in job["if"], must
    script = next(s for s in job["steps"] if "actions/github-script" in s.get("uses", ""))["with"]["script"]
    assert "labels: ['task']" in script, "the filer must label task"
    for banned in ("'ready'", "'queued'", '"ready"', '"queued"'):
        assert banned not in script, f"the filer must never apply a release label: {banned}"
    assert "duplicates open task" in script and "CAP" in script   # dedup + runaway cap
    # The disclosure is not a follow-up list (2026-09-08): the stop test must survive the marker
    # being emphasised or given its own heading, which is how ~57 scope bullets were filed as
    # tasks on 2026-09-07. Behaviour is proved by the harness; this pins that the guard is here.
    assert "NOT EXAMINED\\b" in script and "unmark(" in script, "the NOT EXAMINED stop must tolerate markdown"
    # Presence pins only; behaviour (both threshold directions, word order) is the harness's job.
    assert ">= 0.9" in script, "dedup threshold must be the calibrated 0.9"
    assert "sameOrder(" in script, "dedup must respect word order (#341 red team round 2)"
    # [HIGH] only (#1489; was #134 guardrail 2's MEDIUM+), and the tag is recognised backticked
    # as well as bare — the old bare-only strip never fired on real verdicts. Behaviour is the
    # harness's job; this pins that the guard exists at all.
    assert "severityOf(" in script and "SEVERITY" in script, "the filer must apply the [HIGH]-only threshold (#1489)"


NOOP_WORKFLOWS = (("agent-dispatch.yml", "implement", "ISSUE"), ("review-fix.yml", "fix", "PR"))


def test_noop_guards_run_on_success_and_use_the_shared_module():
    """The guard must run when the job SUCCEEDS — that is the whole defect (#361).

    Five runs on 2026-09-07/08 and 2026-09-11 exited `success` having produced no branch, no PR
    and no comment, one of them after 156 turns and $9.07. Both workflows already had a
    release/report step; both were `if: failure()`, so neither could fire. Behaviour lives in
    tools/ci/agent-noop.js and is proved by agent_noop_harness.js; these are wiring pins."""
    for wf_name, job, _ in NOOP_WORKFLOWS:
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / wf_name).read_text())
        steps = wf["jobs"][job]["steps"]
        by_id = {s.get("id"): s for s in steps if s.get("id")}
        for sid in ("detect", "finalize"):
            assert sid in by_id, (wf_name, job, f"a `{sid}` step must exist")
            cond = str(by_id[sid].get("if", ""))
            assert "failure()" not in cond, (wf_name, sid, "must not be gated on failure() — a no-op succeeds")
        assert "always()" in str(by_id["finalize"].get("if", "")), (wf_name, "finalize must run even when a step failed")
        # `detect` must ALSO be always(): asserting only the absence of failure() let `if: success()`
        # keep this test green while silently disabling the guard for every failed run — finalize
        # would then read an empty NOOP and return, holding the claim (round-1 red team, #416 f.5).
        assert "always()" in str(by_id["detect"].get("if", "")), (wf_name, "detect must run whatever the outcome")
        # A claim released is not a release DECISION: neither step may apply `ready`/`queued`
        # (GOVERNANCE §1). Pinned on the YAML, where such a label would actually be written.
        for sid in ("detect", "finalize"):
            body = _script(wf_name, job, sid) + str(by_id[sid].get("env", ""))
            assert "ready" not in body and "queued" not in body, (wf_name, sid, "must never touch a release label")
        # The detector must come from the default branch AND live somewhere the monitored agent
        # cannot write. Round 1 established the first half; round 2 showed the pin only asserted
        # that a checkout EXISTED — a mutant moving it back above the Claude step reintroduced the
        # vulnerability verbatim and the whole suite stayed green (66 passed). Worse, my own AC2
        # retry step then ran AFTER that checkout holding Edit/Write/Bash(git*), so the agent could
        # rewrite .agent-ci/tools/ci/agent-noop.js and have github-script execute it with
        # issues:write — and .agent-ci is untracked and not in .gitignore, the exact hazard
        # review-fix.yml's own comment gives for writing the prompt to RUNNER_TEMP instead.
        #
        # So the PROPERTY, not the mechanism: whatever path the detector is loaded from must not be
        # inside the workspace any Claude step can write. RUNNER_TEMP satisfies it by construction;
        # a workspace checkout only satisfies it if no Claude step runs after it, which the retry
        # makes impossible. Pinned so a future restructure cannot quietly lose it.
        for sid in ("detect", "finalize"):
            body = _script(wf_name, job, sid)
            assert "agent-noop.js" in body, (wf_name, sid, "must load the shared detector")
            assert "GITHUB_WORKSPACE" not in body, (
                wf_name, sid,
                "the detector must not be loaded from the job workspace: every Claude step in this "
                "job holds Edit/Write there, so the monitored agent could rewrite its own gate")
        claude_idx = [i for i, st in enumerate(steps) if "claude-code-action" in st.get("uses", "")]
        fetch_idx = [i for i, st in enumerate(steps)
                     if "agent-noop.js" in str(st.get("run", "")) or
                        str(st.get("with", {}).get("path", "")) == ".agent-ci"]
        for f in fetch_idx:
            assert all(c < f for c in claude_idx) or "RUNNER_TEMP" in str(steps[f].get("run", "")), (
                wf_name, f"step {f} puts the detector in the workspace with a Claude step after it")
        # The RAW transcript must NOT be uploaded. GOVERNANCE §4b: "This repository is public",
        # so an artifact is downloadable by anyone, and secret masking covers step logs, not bytes
        # inside an uploaded file. The execution file is arbitrary tool output — `git remote -v`,
        # `gh auth status` and the like land in it verbatim — from a job holding
        # CLAUDE_CODE_OAUTH_TOKEN. The figures (turns, denials, is_error) are what diagnosing a
        # stall actually needs, and they go in the comment and the job log (round-1 review, #416).
        for st in steps:
            if "upload-artifact" in st.get("uses", ""):
                path = str(st.get("with", {}).get("path", ""))
                assert "execution_file" not in path, (
                    wf_name, "the raw execution file is not uploaded on a public repo")


def test_noop_round3_wiring():
    """Round-3 findings on #416 that live in the YAML, not the module.

    RT-1/REV-1: `t0` had no `if:`, so a failed apt/pip/checkout step skipped it, SINCE arrived
    empty, and detection fell OPEN on stale evidence while the retry could fire with an EMPTY
    prompt (the prompt step was skipped too). RT-2/RT-3/REV-2: finalize must know whether the
    run PRODUCED (an errored run that pushed keeps its attempt spent / its claim held) and, for
    dispatch, whether production was PARTIAL (a branch with no PR is loud, not green).
    REV-3: the detector must be loaded from RUNNER_TEMP by construction, not merely "not from
    GITHUB_WORKSPACE" — `require('./tools/ci/agent-noop.js')` satisfied the old pin and is round
    1's vulnerability verbatim."""
    load = re.compile(r"require\(`\$\{process\.env\.RUNNER_TEMP\}/agent-noop\.js`\)")
    for wf_name, job, _ in NOOP_WORKFLOWS:
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / wf_name).read_text())
        steps = wf["jobs"][job]["steps"]
        by_id = {s.get("id"): s for s in steps if s.get("id")}
        assert "always()" in str(by_id["t0"].get("if", "")), (wf_name, "t0 must record the start whatever ran before it")
        retry = by_id["agent_retry"]
        assert "steps.agent.conclusion != 'skipped'" in str(retry.get("if", "")), (
            wf_name, "the retry must not run when the first pass never ran — its prompt would be empty")
        env = by_id["finalize"].get("env", {})
        assert "PRODUCED" in env and "steps.detect.outputs.produced" in str(env["PRODUCED"]), (
            wf_name, "finalize must be told whether the run produced output")
        if wf_name == "agent-dispatch.yml":
            assert "PARTIAL" in env and "steps.detect.outputs.partial" in str(env["PARTIAL"]), (
                wf_name, "finalize must be told when a branch was pushed with no PR")
            assert "PARTIAL" in _script(wf_name, job, "finalize"), (
                wf_name, "finalize's early return must not swallow a partial run")
        for st in steps:
            body = str(st.get("with", {}).get("script", ""))
            if "agent-noop.js" not in body:
                continue
            assert load.search(body), (wf_name, st.get("id"), "the detector must be loaded from RUNNER_TEMP, literally")
            assert not re.search(r"__dirname|process\.cwd|\./tools|GITHUB_WORKSPACE", body), (
                wf_name, st.get("id"), "no workspace-relative load of the detector")
    # The fixer's comment is recognised by a marker the prompt tells it to write; the module's
    # `spoke` looks for exactly this shape (agent_noop_harness.js FIXER). Pinned together here so
    # the two cannot drift apart silently. CONTROL, not guarantee: a fixer that ignores the
    # instruction is declared a no-op — the loud direction.
    prompt = (ROOT / ".github" / "agent-prompts" / "review-fix.md").read_text()
    assert "review-fix({{ATTEMPT}}) @ {{HEAD}}" in prompt, "review-fix.md must tell the fixer to open its comment with the marker"


def prompt_text_for_review_fix():
    return (ROOT / ".github" / "agent-prompts" / "review-fix.md").read_text()


def test_rebuttal_only_fix_run_is_escalated_and_the_fixer_may_edit_the_body():
    """#463 (seen on #452): a review-fix run that comments without a commit is production for the
    no-op detector and a dead end for the loop — no new head, no new review, no label. Two pins:
    (a) finalize is told ONLY_COMMENT and applies `needs-human`; (b) the fixer may correct a
    PR-body-only finding itself (`gh pr edit`), since the round-budget ruling makes such a
    finding blocking at every round and the fixer was the one agent that could not touch it."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "review-fix.yml").read_text())
    steps = wf["jobs"]["fix"]["steps"]
    by_id = {s.get("id"): s for s in steps if s.get("id")}
    env = by_id["finalize"].get("env", {})
    assert "ONLY_COMMENT" in env and "steps.detect.outputs.only_comment" in str(env["ONLY_COMMENT"]), (
        "finalize must be told when the run's only output was a comment")
    assert "ONLY_COMMENT" in _script("review-fix.yml", "fix", "finalize"), (
        "finalize's early return must not swallow a comment-only run")
    claude = [st for st in steps if "claude-code-action" in st.get("uses", "")]
    import fnmatch
    for st in claude:
        granted = set(re.search(r'--allowedTools "([^"]*)"', st["with"]["claude_args"]).group(1).split(","))
        # Round-1 review on #466: `Bash(gh pr edit*)` is a prefix glob and `gh pr edit` is not a
        # body-only verb — it also adds/removes labels (`needs-human`, `risk:t<n>`,
        # `review-fix-<n>`), which is the surface agent-merge and the attempt budget READ. The
        # grant is scoped to the one form the prompt sanctions: this PR's number, then
        # --body-file. Checked with the allow-list's own prefix semantics, not by string equality.
        # Round 2: a trailing `*` spans the rest of the command line, so `--body-file x
        # --remove-label needs-human` matched the round-1 grant. The grant is now the EXACT
        # command the prompt dictates — this PR, this file path, nothing after — with no wildcard.
        edit_grants = [g for g in granted if g.startswith("Bash(gh pr edit")]
        assert edit_grants == ["Bash(gh pr edit ${{ needs.gate.outputs.pr }} --body-file /tmp/pr-body.md)"], (
            st.get("id"), "the fixer's gh pr edit grant must be the exact sanctioned command", edit_grants)
        assert not any("*" in g for g in edit_grants), "no wildcard anywhere in the gh pr edit grant"
        pats = [g[5:-1] for g in granted if g.startswith("Bash(")]
        pr = "${{ needs.gate.outputs.pr }}"
        allowed = lambda c: any(fnmatch.fnmatchcase(c, p) for p in pats)
        assert allowed(f"gh pr edit {pr} --body-file /tmp/pr-body.md"), "the sanctioned body edit must be permitted"
        for c in (f"gh pr edit {pr} --remove-label needs-human", f"gh pr edit {pr} --add-label risk:t0",
                  f"gh pr edit {pr} --remove-label review-fix-1", f"gh pr edit {pr} --base main",
                  "gh pr edit 999 --body-file /tmp/pr-body.md", f"gh pr edit {pr} --title x --body-file /tmp/pr-body.md",
                  f"gh pr edit {pr} --body-file /tmp/pr-body.md --remove-label needs-human",
                  f"gh pr edit {pr} --body-file /tmp/pr-body.md --add-label risk:t0 --remove-label risk:t3",
                  f"gh pr edit {pr} --body-file /tmp/pr-body.md --remove-label review-fix-1",
                  f"gh pr edit {pr} --body-file /tmp/other.md", f"gh pr edit {pr} --body-file /tmp/pr-body.md;gh pr edit {pr} --base main"):
            assert not allowed(c), (st.get("id"), "must be denied by the allow-list", c)
        # ...and still nothing that reaches the approval path.
        for banned in ("Bash(gh pr review*)", "Bash(gh pr merge*)", "Bash(gh api*)", "Bash(gh*)", "Bash(*)"):
            assert banned not in granted, (st.get("id"), banned)
    assert "/tmp/pr-body.md" in prompt_text_for_review_fix(), "the prompt must dictate the exact sanctioned command"
    # The Closes/Fixes/Resolves set the merge gate acts on is snapshotted by the gate and compared
    # by detect; finalize is told REFS_CHANGED and must not return early on it.
    assert "closes" in wf["jobs"]["gate"]["outputs"], "the gate must export the body's closing-reference set"
    # Round 3: ONE implementation. The gate loads the module from the default-branch checkout
    # (that job runs no Claude step, so the workspace is trusted there) and calls closingRefs;
    # no second regex may exist in the gate script.
    gate_script = _script("review-fix.yml", "gate")
    assert "agent-noop.js" in gate_script and "closingRefs(" in gate_script, "the gate must snapshot with the shared closingRefs"
    assert "close[sd]?" not in gate_script, "no private copy of the closing-keyword regex in the gate"
    denv = by_id["detect"].get("env", {})
    assert "CLOSES_BEFORE" in denv and "needs.gate.outputs.closes" in str(denv["CLOSES_BEFORE"]), "detect must receive the snapshot"
    assert "REFS_CHANGED" in env and "steps.detect.outputs.refs_changed" in str(env["REFS_CHANGED"]), "finalize must be told"
    assert "REFS_CHANGED" in _script("review-fix.yml", "fix", "finalize"), "finalize's early return must not swallow it"
    prompt = prompt_text_for_review_fix()
    assert "gh pr edit" in prompt, "review-fix.md must tell the fixer it may correct the PR body"
    assert "Closes" in prompt and "must not" in prompt, "the prompt must forbid touching the closing references"
    # Round-1 red team on #466, finding 5: a body edit does not move the head, so on its own the
    # run the grant enables is the run the escalation catches. The prompt must make the fixer
    # push an empty commit after a body-only correction, so the reviewers re-read it.
    assert "--allow-empty" in prompt, "after a body-only correction the fixer must push an empty commit"


def test_reference_guard_reads_at_least_what_agent_merge_reads(tmp_path):
    """Round-10 red team on #466: the guard's `KEYWORD #n` parser was narrower than agent-merge's
    (`agent-merge.yml`'s release/close regex), so a body edit could add or remove a reference the
    merge automation acts on while the guard said "unchanged". Pin the property, not a spelling:
    extract agent-merge's literal regex from its workflow and check, on a corpus of awkward bodies,
    that the GUARD's compared set (`closingRefs`, what the gate snapshots and `detect` compares)
    contains every match agent-merge's regex finds — as a `merge:` element, or as the identical
    span read by the wider reader (whose spelling then ENDS with agent-merge's text, e.g.
    `***fixes #131` for `fixes #131`; the module drops the duplicate only on that positional
    condition, never on text). Round 12: the corpus loop had drifted onto the release path, which
    by then WAS agent-merge's regex, so it was a tautology; it reads the guard now."""
    if shutil.which("node") is None:
        pytest.skip("node not present")
    merge_src = (ROOT / ".github" / "workflows" / "agent-merge.yml").read_text()
    m = re.search(r"matchAll\((/\\b\(\?:close\[sd\]\?\|fix\(\?:e\[sd\]\)\?\|resolve\[sd\]\?\)[^/]*/gi)\)", merge_src)
    assert m, "agent-merge.yml's closing-reference regex not found where expected"
    merge_re = m.group(1)
    corpus = [
        "Closes #463", "Also fixes #131-followup in passing.", "resolves #131_x", "closes #131abc",
        "***fixes #131*** — noted.", "**Closes** #12", "Closes:#12", "closes:  #12", "Fixes #1, fixes #2\nResolved #3",
        "```\nCloses #7\n```", "<!-- Closes #8 -->", "- a\n    - Closes #9", "text\n\n    Closes #10",
        "Closes #11\nfixes GH-12\ncloses o/r#13\nresolves https://github.com/o/r/issues/14",
    ]
    runner = tmp_path / "cmp.js"
    runner.write_text(
        "const noop = require(process.argv[2]); const bodies = JSON.parse(process.argv[3]);\n"
        "const mergeRe = " + merge_re + ";\n"
        "let bad = [];\n"
        "for (const b of bodies) {\n"
        "  const merge = [...new Set([...b.matchAll(mergeRe)].map(x => Number(x[1])))];\n"
        "  const guard = noop.closingRefs(b, 'o', 'r').split(',');\n"
        "  for (const m of b.matchAll(mergeRe)) { const sp = 'merge:' + m[0].replace(/\\s+/g, ' '); if (!guard.some(g => g === sp || g === sp.slice(6) || g.endsWith(sp.slice(6)))) bad.push(JSON.stringify(b) + ' -> agent-merge reads ' + JSON.stringify(m[0]) + ', the guard set lacks ' + JSON.stringify(sp)); }\n"
        "}\n"
        "console.log(bad.length ? bad.join('\\n') : 'SUPERSET');\n")
    r = subprocess.run(["node", str(runner), str(ROOT / "tools" / "ci" / "agent-noop.js"), json.dumps(corpus)],
                       capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    assert r.stdout.strip() == "SUPERSET", r.stdout
    # Round 11: the superset holds by CONSTRUCTION — the module carries agent-merge's regex
    # verbatim as a second reader. Pin the two literals equal, so a change to either without the
    # other turns red here rather than surfacing as a silent divergence.
    noop_src = (ROOT / "tools" / "ci" / "agent-noop.js").read_text()
    m2 = re.search(r"const MERGE_RE = (/[^\n]*?/gi);", noop_src)
    assert m2, "agent-noop.js must carry agent-merge's closing-reference regex as MERGE_RE"
    assert m2.group(1) == merge_re, f"MERGE_RE {m2.group(1)} != agent-merge.yml {merge_re}"


def test_review_fix_finalize_glue_calls_finalize_on_a_comment_only_run(tmp_path):
    """Round-1 red team on #466, finding 4: the wiring test asserted the literal ONLY_COMMENT in
    the finalize step, not the condition — inverting `!== 'true'` to `=== 'true'` survived the
    suite with the whole change silently undone. So: EXECUTE the three-line glue under node with
    a stub module, for the three (NOOP, ONLY_COMMENT) shapes the workflow can send."""
    if shutil.which("node") is None:
        pytest.skip("node not present")
    script = _script("review-fix.yml", "fix", "finalize")
    stub = tmp_path / "agent-noop.js"
    stub.write_text("module.exports = { finalize: async () => { process.stdout.write('FINALIZE_CALLED'); } };")
    runner = tmp_path / "run.js"
    runner.write_text(
        "const S = process.argv[2]; const AF = Object.getPrototypeOf(async function(){}).constructor;\n"
        "(async () => { await new AF('github','context','core','require', S)({}, {}, {notice(){},warning(){}}, require); })();")
    def calls(noop, only, refs="false"):
        env = dict(os.environ, RUNNER_TEMP=str(tmp_path), NOOP=noop, ONLY_COMMENT=only, REFS_CHANGED=refs, KIND="fix", PR="1")
        r = subprocess.run(["node", str(runner), script], capture_output=True, text=True, env=env, timeout=30)
        assert r.returncode == 0, r.stderr
        return "FINALIZE_CALLED" in r.stdout
    assert calls("false", "true"), "a comment-only run must reach finalize (it is escalated)"
    assert not calls("false", "false"), "an ordinary produced run must return early"
    assert calls("true", "false"), "a no-op run must reach finalize (it is released)"
    assert calls("true", "true"), "an errored comment-only run must reach finalize (it fails loudly)"
    assert calls("false", "false", "true"), "a run that changed the closing references must reach finalize"
    # The implement path has no comment-only outcome; the signal must not leak into dispatch.
    dwf = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-dispatch.yml").read_text())
    denv = {s.get("id"): s for s in dwf["jobs"]["implement"]["steps"] if s.get("id")}["finalize"].get("env", {})
    assert "ONLY_COMMENT" not in denv


def test_every_claude_step_has_an_id_so_its_execution_file_is_readable():
    """`execution_file` (turns, denials, is_error) is a step output; an id-less step has none."""
    for wf_name, job, _ in NOOP_WORKFLOWS:
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / wf_name).read_text())
        claude = [s for s in wf["jobs"][job]["steps"] if "claude-code-action" in s.get("uses", "")]
        assert claude, (wf_name, job, "expected a claude-code-action step")
        assert all(s.get("id") for s in claude), (wf_name, job, "every Claude step needs an id")


def test_agent_retry_max_is_configured_and_spent():
    """#361 AC2: a no-op run is retried up to `agent_retry_max` (default 1) before the claim goes.

    The first version of this change shipped the key at 0 with no retry step and a PENDING ruling.
    The round-1 review is right that #361 is a directive with explicit parameters, not a spec
    ambiguity with a safe default — so the budget is real, and the workflows must be able to spend
    it. The prompt lives in a file both Claude steps read, because two inline copies would drift
    and a drifted retry prompt silently changes the agent's instructions on the second pass."""
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    m = re.search(r"^agent_retry_max: *(\d+)", cfg, re.M)
    assert m, "agent_retry_max must exist in agent-config.yml"
    configured = int(m.group(1))
    assert configured == 1, "#361 names 1 as the default; changing it is a ruling, not a tweak"

    for wf_name, job, _ in NOOP_WORKFLOWS:
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / wf_name).read_text())
        steps = wf["jobs"][job]["steps"]
        claude = [st for st in steps if "claude-code-action" in st.get("uses", "")]
        assert len(claude) == configured + 1, (
            wf_name, job, f"agent_retry_max={configured} needs {configured + 1} Claude steps, found {len(claude)}")
        # The retry runs only when the first pass produced nothing, and only while budget remains.
        retry = claude[-1]
        cond = str(retry.get("if", ""))
        # Keyed on `produced`, not `noop`: AC2 says an attempt that produced output is never
        # retried, while also naming is_error as a no-op trigger — so a review-fix run that pushed
        # and then errored was a no-op that must NOT be retried (round-2 review). The two questions
        # are answered by two outputs, and the retry asks the one about production.
        assert "produced" in cond, (wf_name, "the retry must be gated on whether anything was produced")
        # ...and it must fail CLOSED on a budget it could not read: `n != '0'` alone is TRUE for the
        # empty string a failed `budget` step leaves behind, and every later step is always().
        assert "steps.budget.outputs.n != ''" in cond, (
            wf_name, "the retry must not be spent on an unreadable budget (AC2 fail-closed)")
        assert "retry" in str(retry.get("id", "")), (wf_name, "the retry step needs its own id")
        # One prompt, read from a file — not a second inline copy that can drift from the first.
        prompts = {st.get("with", {}).get("prompt", "") for st in claude}
        assert len(prompts) == 1, (wf_name, "both Claude steps must use the SAME prompt text")
        # AC2's fourth clause: a delay between attempts. #361 describes the observed no-ops as
        # "probably a transient problem on the Claude side at the time", so an immediate retry
        # re-enters the window that caused them. Nothing pinned this and nothing implemented it
        # (round-2 review) — a scan of the whole diff for sleep/delay/wait found only `await`.
        ids_in_order = [st.get("id") for st in steps]
        pause = [i for i, st in enumerate(steps) if "sleep" in str(st.get("run", ""))]
        assert pause, (wf_name, "AC2 requires a delay between attempts; no step sleeps")
        d, rr = ids_in_order.index("detect"), ids_in_order.index("agent_retry")
        assert any(d < i < rr for i in pause), (
            wf_name, "the delay must sit between the detection and the retry, not elsewhere")

        # Detection must run again after the retry, or the retry's outcome is never judged.
        ids = [st.get("id") for st in steps]
        assert ids.count("detect") + ids.count("detect_retry") >= 2, (
            wf_name, "the retry's outcome needs its own detection")


def test_both_workflows_declare_the_same_seven_sections():
    gate = _script("ready-gate.yml", "validate")
    promote = _script("promote-queued.yml", "promote")
    names = ["Intent", "Spec references", "Acceptance criteria", "Evidence required",
             "Out of scope", "Dependencies", "Expected risk tier"]
    for n in names:
        assert f"'{n}'" in gate and f"'{n}'" in promote, n


# --- autonomous merge (agent-merge.yml; ruling 2026-09-02) --------------------------------------

MERGE = ROOT / ".github" / "workflows" / "agent-merge.yml"
MERGE_HARNESS = ROOT / "tests" / "workflows" / "agent_merge_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: workflow scripts not exercised in this environment)")
def test_agent_merge_against_mocked_github(tmp_path):
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"merge": _script("agent-merge.yml", "merge")}))
    r = subprocess.run(["node", str(MERGE_HARNESS), str(f), str(ROOT)], capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "FAIL" not in r.stdout
    assert "cases passed" in r.stdout


def test_agent_merge_wiring():
    """This is the only gate between agent work and `main` with no human in the loop, so its
    safety properties are asserted in the YAML as well as exercised in the harness."""
    wf = yaml.safe_load(MERGE.read_text())
    on = wf[True] if True in wf else wf["on"]
    # Default-branch definition runs (agent-approve's rationale): a PR cannot rewrite the
    # gate, the CODEOWNERS exception list or the tier knob in its own diff.
    assert on["issue_comment"]["types"] == ["created"]
    assert "schedule" in on and on["schedule"], "no sweep: the merge-ready moment is a check going green, not a comment"
    job = wf["jobs"]["merge"]
    checkout = next(s for s in job["steps"] if "actions/checkout" in s.get("uses", ""))
    assert "ref" not in checkout.get("with", {})
    assert job["permissions"]["contents"] == "write" and job["permissions"]["checks"] == "read"
    assert "id-token" not in job["permissions"]        # no agent runs here: this workflow only merges
    assert not [s for s in job["steps"] if "claude-code-action" in s.get("uses", "")]
    script = next(s for s in job["steps"] if "actions/github-script" in s.get("uses", ""))["with"]["script"]
    # The merge is pinned to the head the verdicts were issued for: with dismiss_stale_reviews
    # off, this is what stops an approval from carrying an unreviewed head to main.
    assert "sha: head" in script and "merge_method: 'merge'" in script
    # The claim release must never close a pull request (Copilot review on #117): issues and
    # PRs share a number namespace and this path goes through the issues API.
    assert "iss.pull_request" in script
    assert "tier >= 3" in script                        # T3 never
    assert "auto_merge_max_tier" in script
    for must in ("agent-authored", "needs-human", "VERDICT", "listForRef", "getCombinedStatusForRef", "CODEOWNERS"):
        assert must in script, must
    # Only the two paths OPERATING-POLICY §2 sanctions agents to write are exempt from the
    # CODEOWNERS refusal — nothing may be added here without a T3 ruling.
    assert "const SANCTIONED = ['/docs/OPEN-QUESTIONS.md', '/specs/**/tasks.md'];" in script
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    assert "auto_merge_max_tier: 2" in cfg


def test_codeowners_still_protects_ground_truth_and_governance():
    """agent-merge exempts two owner paths; every other owned path must still be owned, or
    the exemption list silently widens as CODEOWNERS changes."""
    owned = [l.split()[0] for l in (ROOT / ".github" / "CODEOWNERS").read_text().splitlines()
             if l.strip() and not l.strip().startswith("#")]
    for must in ("/protocol/", "/tests/vectors/", "/docs/protocol-l3.md", "/docs/GOVERNANCE.md",
                 "/docs/OPERATING-POLICY.md", "/.github/", "/CLAUDE.md", "/pipeline.sh"):
        assert must in owned, must


# --- weekly governance feedback loop (continuous-improvement.yml) -------------------------------

CI_IMPROVE = ROOT / ".github" / "workflows" / "continuous-improvement.yml"


def test_continuous_improvement_is_read_only_by_construction():
    """The loop proposes governance changes and must never make them: CLAUDE.md and the
    constitution are CODEOWNERS-owned, and GOVERNANCE.md §3 makes an agent-authored T3 change
    a policy breach signal. `contents: read` is what enforces that — the prompt only says it."""
    wf = yaml.safe_load(CI_IMPROVE.read_text(encoding="utf-8"))
    job = wf["jobs"]["analyse"]
    assert wf["permissions"]["contents"] == "read", "the analyser must not be able to commit"
    assert wf["permissions"]["issues"] == "write"          # the filing step's channel
    assert wf["permissions"]["pull-requests"] == "read"    # it reads reviews, never writes them
    # A job-level `permissions:` block REPLACES the workflow-level one, so asserting only the
    # top-level grant would let six lines under jobs.analyse hand the job contents: write with
    # this test still green — the guarantee test not testing the guarantee (red team on #125).
    assert "permissions" not in job, "a job-level permissions block would override the guarantee above"
    action = next(s for s in job["steps"] if "claude-code-action" in s.get("uses", ""))
    tools = action["with"]["claude_args"]
    # No Edit. NOTE (review on #125): `Write` is not path-restricted, so the tool list alone
    # does not stop the agent overwriting CLAUDE.md in the workspace — `contents: read`,
    # asserted above, is what stops that reaching the repository. This assertion narrows the
    # blast radius; it is not the guarantee.
    # An ALLOW-LIST, not a denylist. The previous version asserted `"gh api" not in tools`
    # and friends, which a WIDENING defeats rather than an addition: `Bash(git*)` re-admits
    # git push, `Bash(gh*)` re-admits gh api — and both broad forms already exist elsewhere
    # in this repo, so that is not a hypothetical edit shape (red team on #125). A denylist
    # over a wildcard grammar cannot establish "by construction"; enumeration can.
    # Exactly one --allowedTools flag, and no CLI escape hatch that makes the enumeration
    # moot: `--dangerously-skip-permissions` / `--permission-mode` bypass allowedTools
    # entirely and a second `--allowedTools` (the CLI takes the last) would leave this
    # `re.search` reading a stale one — both survived the previous, single-match version of
    # this test (review round 3, #125).
    allowedtools_matches = re.findall(r'--allowedTools "([^"]*)"', tools)
    assert len(allowedtools_matches) == 1, "exactly one --allowedTools flag expected"
    assert "--dangerously-skip-permissions" not in tools
    assert "--permission-mode" not in tools
    granted = set(allowedtools_matches[0].split(","))
    permitted = {
        # reads over the PR/issue/run stream the analysis is made of
        "Bash(gh pr list*)", "Bash(gh pr view*)", "Bash(gh pr diff*)",
        "Bash(gh issue list*)", "Bash(gh issue view*)",
        "Bash(gh run list*)", "Bash(gh run view*)",
        # history for Stage 7, and the date for the window
        "Bash(git log*)", "Bash(git show*)", "Bash(git diff*)", "Bash(git blame*)", "Bash(date*)",
        # the two report files; see the note below on why Write is not the guarantee
        "Read", "Grep", "Glob", "Write",
    }
    assert granted <= permitted, f"tool grant widened beyond the read-only set: {granted - permitted}"
    # Belt, in the grammar's own terms: no bare-verb wildcard can appear at all.
    for wide in ("Bash(git*)", "Bash(gh*)", "Bash(*)", "Edit", "Bash(gh api*)"):
        assert wide not in granted, wide


def test_continuous_improvement_python_steps_do_not_put_the_checkout_on_sys_path():
    """HIGH (review + red team on #125): the agent holds unrestricted `Write` in the checkout,
    and Python prepends the cwd to sys.path — so a planted `json.py` in the repo root would
    shadow the stdlib and run arbitrary code inside the LATER steps, one of which holds
    GH_TOKEN with `issues: write`. `contents: read` does not stop that: the escalation is
    code execution in this job's own steps, not a commit. Every step that runs `python3` must
    therefore drop the unsafe path entry, via `PYTHONSAFEPATH=1` on the step (== `python3 -P`)
    or `-P` on each invocation, so `import json` is always the stdlib."""
    wf = yaml.safe_load(CI_IMPROVE.read_text(encoding="utf-8"))
    py_steps = [s for s in wf["jobs"]["analyse"]["steps"] if "python3" in (s.get("run") or "")]
    assert py_steps, "expected steps that invoke python3"
    for s in py_steps:
        name = s.get("name", s.get("id", "?"))
        env = s.get("env") or {}
        safe_env = str(env.get("PYTHONSAFEPATH", "")).strip().lower() in ("1", "true")
        # If not set for the whole step, every python3 call in it must carry -P itself.
        run = s["run"]
        calls = re.findall(r"\bpython3\b(?!\s*-P\b)([^\n]*)", run)
        # a call is hardened iff it is `python3 -P ...`; the negative-lookahead above
        # collects only the calls that are NOT `python3 -P`.
        all_calls_flagged = not calls
        assert safe_env or all_calls_flagged, (
            f"continuous-improvement step {name!r} runs python3 without sys.path hardening "
            f"(set PYTHONSAFEPATH=1 on the step or -P on each call): a planted json.py would "
            f"shadow the stdlib and execute in a token-holding step")


def test_continuous_improvement_prompt_lives_outside_the_workflow():
    """The analysis is the part that will need tuning, and a prompt inlined in a workflow file
    can only be edited with the `workflow` OAuth scope the Claude App token does not carry
    (demonstrated on #113) — so the loop could never improve its own instructions."""
    wf = yaml.safe_load(CI_IMPROVE.read_text(encoding="utf-8"))
    action = next(s for s in wf["jobs"]["analyse"]["steps"] if "claude-code-action" in s.get("uses", ""))
    prompt = action["with"]["prompt"]
    assert ".github/agent-prompts/continuous-improvement.md" in prompt
    assert len(prompt) < 1200, "the prompt body belongs in the prompt file, not the workflow"
    body = (ROOT / ".github" / "agent-prompts" / "continuous-improvement.md").read_text(encoding="utf-8")
    # The issue is filed by a workflow step with the labels fixed in YAML, never by the agent:
    # an unconstrained `--label` would have let injected PR text reach `ready`, the label
    # agent-dispatch claims work by (HIGH, second review round on #125).
    filing = next(s for s in wf["jobs"]["analyse"]["steps"] if s.get("name") == "File the governance issue")
    assert "--label converge-audit --label needs-human" in filing["run"]
    assert "issue_title" in body and "duplicate_of" in body, "the agent must emit the issue as data"
    # The bindings that stop it reporting fiction about this repository's layout.
    assert ".specify/memory/constitution.md" in body, "constitution path binding missing"
    assert "docs/GOVERNANCE.md" in body
    assert "NO_UPDATE_REQUIRED" in body and "UPDATE_RECOMMENDED" in body
    for stage in range(1, 13):
        assert f"# Stage {stage} " in body, f"Stage {stage} missing"


def test_continuous_improvement_runs_weekly_and_no_update_is_a_success():
    wf = yaml.safe_load(CI_IMPROVE.read_text(encoding="utf-8"))
    on = wf[True] if True in wf else wf["on"]
    assert on["schedule"], "not scheduled"
    cron = on["schedule"][0]["cron"].split()
    assert cron[4] != "*", "not weekly (no day-of-week)"
    # Must not collide with agent-converge-audit, the other Monday-morning agent job.
    audit = yaml.safe_load((ROOT / ".github" / "workflows" / "agent-converge-audit.yml").read_text(encoding="utf-8"))
    aon = audit[True] if True in audit else audit["on"]
    assert on["schedule"][0]["cron"] != aon["schedule"][0]["cron"], "same slot as agent-converge-audit"
    # "No update required" must not fail the run: a self-improving system that cannot decline
    # to add a rule only ever adds rules. Assert the DECISION VALIDATOR accepts both literals
    # — the previous version of this test asserted `"exit 0" in run and "exit 1" not in run`,
    # which matched an unrelated branch and would have passed even if the validator were
    # narrowed to UPDATE_RECOMMENDED only, i.e. it did not test its own claim (review on
    # #125). It also forbade ever failing on missing outputs, locking in the blind spot the
    # next assertion now requires.
    steps = wf["jobs"]["analyse"]["steps"]
    check = next(s for s in steps if s.get("id") == "outputs")
    run = check["run"]
    assert "'UPDATE_RECOMMENDED','NO_UPDATE_REQUIRED'" in run.replace(", ", ",").replace('"', "'"), \
        "the decision validator must accept both literals"
    # ...and a run that produced NOTHING must fail, so "no update required" and "crashed" are
    # never the same observable outcome (review + red team on #125).
    assert "exit 1" in run, "missing outputs must fail the job, not warn"
    assert "::error::" in run
# --- reviewer safety: it verifies by READING CI results, never by executing PR code ------------
# F1 (red team on #127): the earlier design gave the verdict-signing reviewer a toolchain and a
# checkout of the PR head so it could RUN the diff's tests. But this job holds the claude[bot]
# App token the approval gate trusts, and executed test code (a conftest.py, a modified
# pipeline.sh) is not bound by --allowedTools — so it could post a forged `VERDICT(review):
# clean` and auto-merge (auto_merge_max_tier=2 covers T0/T1/T2; this workflow runs at every
# tier). The fix is structural: the reviewer executes NOTHING and grounds its verdict in the
# results the `native` / `deep-verify` jobs already produced. These tests pin that.


def _review_action():
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "claude-review.yml").read_text(encoding="utf-8"))
    steps = wf["jobs"]["review"]["steps"]
    action = next(s for s in steps if "claude-code-action" in s.get("uses", ""))
    return wf, steps, action


# Read-only surface the auto-merge-tier reviewer is allowed to hold. Everything here READS
# (the diff, the CI results, the linked issue) or posts the single verdict comment.
_REVIEWER_ALLOWED = {
    "Bash(gh pr view*)", "Bash(gh pr diff*)", "Bash(gh pr checks*)", "Bash(gh pr comment*)",
    "Bash(gh run view*)", "Bash(gh run list*)", "Bash(gh issue view*)",
    "Read", "Grep", "Glob",
}
# Grants that execute arbitrary commands or forge/apply anything — never for the reviewer.
# (cmake -E env <cmd>, ctest -S <script>, python3 -c '<anything>', g++ -wrapper <prog> all
# run arbitrary programs; gh pr review/merge/api reach the approval path; Edit/Write mutate.)
_REVIEWER_FORBIDDEN = {
    "Bash(./pipeline.sh*)", "Bash(python3*)", "Bash(python3 -m pytest*)", "Bash(python*)",
    "Bash(ctest*)", "Bash(cmake*)", "Bash(g++*)", "Bash(bash*)", "Bash(sh*)",
    "Bash(gh*)", "Bash(gh pr review*)", "Bash(gh pr merge*)", "Bash(gh api*)", "Bash(*)",
    "Edit", "Write",
}


def test_the_auto_merge_tier_reviewer_never_executes_pr_code():
    """The verdict this workflow emits is trusted by agent-approve/agent-merge at every tier it
    can auto-merge (auto_merge_max_tier=2 → T0/T1/T2). So the job that produces it must not run
    PR-controlled code: no PR-head/merge-ref checkout, no toolchain step, and no execution tool
    in the allowlist. It reads CI results instead (see the prompt). red-team.yml is a SEPARATE,
    accepted case — it must execute PR code to write and run adversarial repros, and runs only
    at T2/T3; whether that exposure is acceptable at auto_merge_max_tier=2 is its own open
    question (red team F5 on #127), not enforced here."""
    wf, steps, action = _review_action()
    # No checkout may reference the PR head or the implicit merge ref.
    for s in steps:
        if "actions/checkout" not in s.get("uses", ""):
            continue
        ref = str((s.get("with") or {}).get("ref", ""))
        assert "steps.head" not in ref and "head.sha" not in ref and "head.ref" not in ref, (
            f"the reviewer must not check out the PR head: {ref!r}")
        assert "refs/pull/" not in ref, f"refs/pull/<n>/* is PR-controlled code: {ref!r}"
    # No toolchain: nothing that installs a compiler/test runner into this job.
    for s in steps:
        run = s.get("run") or ""
        assert "apt-get install" not in run, "the reviewer must not install a toolchain"
        assert "setup-python" not in s.get("uses", ""), "the reviewer needs no python runtime"
    # No execution tool, and the prompt must tell it to read CI output rather than run.
    granted = set(re.search(r'--allowedTools "([^"]*)"', action["with"]["claude_args"]).group(1).split(","))
    assert granted <= _REVIEWER_ALLOWED, f"reviewer holds tools outside the read-only set: {granted - _REVIEWER_ALLOWED}"
    assert "Bash(gh run view*)" in granted, "the reviewer needs to READ the CI job logs"
    prompt = action["with"]["prompt"]
    assert "gh run view" in prompt and "DO NOT run" in prompt, (
        "the prompt must direct the reviewer to READ CI results, not execute the diff")


def test_reviewer_holds_no_execution_or_approval_grant():
    """Belt for the set-subset check above, in the grammar's own terms: no arbitrary-command
    executor and no approval/write path may appear, however the allowlist is edited. Every
    forbidden form is an escape the red team demonstrated (cmake -E env, ctest -S, python3 -c,
    g++ -wrapper) or a direct approval path (gh pr review/merge/api)."""
    _wf, _steps, action = _review_action()
    args = action["with"]["claude_args"]
    granted = set(re.search(r'--allowedTools "([^"]*)"', args).group(1).split(","))
    for forbidden in _REVIEWER_FORBIDDEN:
        assert forbidden not in granted, f"reviewer holds an execution/approval grant: {forbidden}"
    # No CLI escape hatch that makes the allowlist moot.
    assert "--dangerously-skip-permissions" not in args and "--permission-mode" not in args
    assert len(re.findall(r'--allowedTools "', args)) == 1, "exactly one --allowedTools flag"
    # The verdict must stay unforgeable from inside the job: no approval path anywhere in args.
    for banned in ("gh pr review", "gh pr merge", "gh api"):
        assert banned not in args, banned


def test_review_checks_out_only_the_trusted_base():
    """Exactly one checkout, pinned to the trusted base branch — never the PR head or the
    implicit `refs/pull/<n>/merge` (which INCLUDES PR files, red team F3). `risk-tier`, a local
    composite action whose shell body is read from the checkout and run with GH_TOKEN under
    `pull-requests: write`, must therefore run from trusted code. The fork guard still resolves
    the head sha the prompt stamps and refuses a fork on the workflow_dispatch arm."""
    wf, steps, _action = _review_action()
    checkouts = [i for i, s in enumerate(steps) if "actions/checkout" in s.get("uses", "")]
    assert len(checkouts) == 1, "the reviewer checks out only the trusted base"
    trusted_ref = (steps[checkouts[0]].get("with") or {}).get("ref", "")
    assert trusted_ref, "the checkout must PIN a trusted ref, not default to refs/pull/<n>/merge"
    assert "base.ref" in trusted_ref or "default_branch" in trusted_ref, (
        f"the checkout must pin the base/default branch, got: {trusted_ref!r}")

    # Every local composite action must be read from that trusted checkout (there is no other).
    local_actions = [i for i, s in enumerate(steps) if s.get("uses", "").startswith("./")]
    assert local_actions, "no local composite action found"
    assert all(i > checkouts[0] for i in local_actions), "a local action runs before the trusted checkout"

    # The fork guard: resolves .head.sha (a commit, not a mutable ref) and refuses a fork,
    # non-advisory. Kept for the workflow_dispatch arm the job-level `if` does not cover.
    guard = next(i for i, s in enumerate(steps) if s.get("id") == "head")
    assert steps[guard].get("continue-on-error") is not True, "the fork guard must not be advisory"
    body = steps[guard]["run"]
    fork_branch = re.search(r'if \[ "\$repo" != "\$GITHUB_REPOSITORY" \];(.*?)\n *fi', body, re.S)
    assert fork_branch and "exit 1" in fork_branch.group(1), "the fork branch must exit non-zero"
    assert re.search(r'sha=\$\([^)]*--jq \.head\.sha\)', body), "the guard must resolve .head.sha"
    # The prompt stamps the guard's resolved sha, not a mutable ref.
    assert "steps.head.outputs.sha" in _action_prompt(steps), "the verdict head must be the vetted sha"


def _action_prompt(steps):
    return next(s for s in steps if "claude-code-action" in s.get("uses", ""))["with"]["prompt"]


# --- the verdict-presence guards (red-team.yml, claude-review.yml) parse what agent-approve parses

# (workflow, job, verdict kind) for each job whose final claude-code-action step can finish
# "success" having posted nothing, and whose absent verdict then stalls agent-approve on a green
# check: attack-pr since #141; review since the maintainer's 2026-09-06 direction (run
# 34036822817 was green with no VERDICT(review) — the same stall, on the side every tier needs).
VERDICT_GUARDS = [("red-team.yml", "attack-pr", "red-team"), ("claude-review.yml", "review", "review")]
GUARD_STEP = "A verdict for this head exists"


def _verdict_guard(workflow: str, job: str):
    """The jq filter and the grep regex of a workflow's "A verdict for this head exists" step,
    lifted from the YAML so the test runs the exact text the job runs."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / workflow).read_text(encoding="utf-8"))
    step = next(s for s in wf["jobs"][job]["steps"] if s.get("name") == GUARD_STEP)
    run = step["run"]
    jq = re.search(r"--jq '([^']*)'", run)
    grep = re.search(r'grep -E "([^"]*)"', run)
    assert jq and grep, run
    return jq.group(1), grep.group(1)


def _agent_approve_would_accept(comments, head, kind) -> bool:
    """agent-approve.yml verdictOf, transcribed: claude[bot] only; body trimmed, split on \\n,
    LAST line, trimmed; full-line regex with the exact head."""
    rx = re.compile(rf"^VERDICT\({kind}\):\s*(clean|findings)\s*@\s*{head}$")
    return any(rx.match((c.get("body") or "").strip().split("\n")[-1].strip()) is not None
               for c in comments if (c.get("user") or {}).get("login") == "claude[bot]")


HEAD = "a16d7a6d2a903ec53d129507fa970031012e9d9b"
_BOT, _HUMAN = {"login": "claude[bot]"}, {"login": "someone"}


def _verdict_cases(kind):
    v = f"VERDICT({kind})"
    return [
        ("last line, trailing newlines", [{"user": _BOT, "body": f"prose\n\n{v}: clean @ {HEAD}\n\n"}]),
        ("last line, CRLF and indent", [{"user": _BOT, "body": f"prose\r\n  {v}: findings @ {HEAD}  \r\n"}]),
        ("verdict then a trailing signature", [{"user": _BOT, "body": f"{v}: clean @ {HEAD}\n\n-- posted by the pass\n"}]),
        ("verdict quoted mid-comment", [{"user": _BOT, "body": f"the format is:\n{v}: clean @ {HEAD}\nbut I found more.\n"}]),
        ("verdict at another head", [{"user": _BOT, "body": f"{v}: clean @ {'0' * 40}"}]),
        ("short sha", [{"user": _BOT, "body": f"{v}: clean @ {HEAD[:7]}"}]),
        ("right shape, wrong author", [{"user": _HUMAN, "body": f"{v}: clean @ {HEAD}"}]),
        ("the OTHER kind's verdict at this head", [{"user": _BOT, "body": f"VERDICT({'review' if kind == 'red-team' else 'red-team'}): clean @ {HEAD}"}]),
        ("null body", [{"user": _BOT, "body": None}]),
        ("one of several comments", [{"user": _HUMAN, "body": "x"}, {"user": _BOT, "body": "no verdict"},
                                     {"user": _BOT, "body": f"{v}: findings @ {HEAD}"}]),
    ]


VERDICT_CASES = [(wf, job, kind, name, comments)
                 for wf, job, kind in VERDICT_GUARDS for name, comments in _verdict_cases(kind)]


@pytest.mark.skipif(shutil.which("jq") is None,
                    reason="jq not present (blind spot: the verdict guards' jq filter not exercised here; ubuntu-latest has it)")
@pytest.mark.parametrize("workflow,job,kind,name,comments", VERDICT_CASES,
                         ids=[f"{c[2]}: {c[3]}" for c in VERDICT_CASES])
def test_verdict_guard_agrees_with_agent_approve(workflow, job, kind, name, comments):
    """#141 review @a16d7a6 (MEDIUM): the guard's comment says it parses agent-approve's shape
    (last non-empty line, full sha) but its grep matched EVERY line of every claude[bot]
    comment — a verdict followed by a signature was "present" here and absent for
    agent-approve, the exact stall the step exists to expose; a quoted verdict mid-comment
    counted, the #103 laxness back. Run the step's own jq + grep on each shape and require
    the same answer agent-approve's transcribed parser gives — for BOTH guards, so the review
    side cannot drift from the red-team side (a review verdict must not satisfy the red-team
    guard, nor the reverse: the "OTHER kind" case)."""
    jq_filter, grep_re = _verdict_guard(workflow, job)
    lines = subprocess.run(["jq", "-r", jq_filter], input=json.dumps(comments), capture_output=True, text=True, check=True).stdout
    hit = subprocess.run(["grep", "-E", grep_re.replace("$HEAD", HEAD)], input=lines, capture_output=True, text=True).returncode == 0
    assert hit == _agent_approve_would_accept(comments, HEAD, kind), (name, lines)


@pytest.mark.parametrize("kind", [g[2] for g in VERDICT_GUARDS])
def test_verdict_guard_cases_cover_both_answers(kind):
    """The parametrised agreement above would be vacuous if every case had the same answer."""
    answers = {_agent_approve_would_accept(c, HEAD, kind) for _, c in _verdict_cases(kind)}
    assert answers == {True, False}


def test_review_verdict_guard_wiring():
    """claude-review.yml's guard (maintainer direction 2026-09-06; the review-side twin of
    #141's attack-pr step): it runs AFTER the action, on EVERY tier (no `if` — T0/T1
    approvals hang off this verdict, unlike attack-pr's `deep` gate), is not advisory, greps
    for the review kind at the vetted head (`steps.head.outputs.sha`, the sha the prompt
    stamps — never a mutable ref), and reads comments with the job's own GITHUB_TOKEN via
    `gh api` in a plain run step: nothing is added to the reviewer's --allowedTools, so the
    read-only surface pinned above is unchanged (that test still runs against this file)."""
    wf, steps, action = _review_action()
    idx = lambda pred: next(i for i, s in enumerate(steps) if pred(s))
    agent = idx(lambda s: "claude-code-action" in s.get("uses", ""))
    guard = idx(lambda s: s.get("name") == GUARD_STEP)
    assert guard > agent, "the guard must run after the action has had its chance to post"
    g = steps[guard]
    assert "if" not in g, "every tier is reviewed, so every tier must show a verdict"
    assert g.get("continue-on-error") is not True, "the guard must fail the job, not warn"
    env = g.get("env") or {}
    assert env.get("HEAD") == "${{ steps.head.outputs.sha }}", env
    assert "${{ github.token }}" in str(env.get("GH_TOKEN")), env
    _jq, grep_re = _verdict_guard("claude-review.yml", "review")
    assert grep_re.startswith("^VERDICT\\(review\\):"), grep_re
    assert "$HEAD$" in grep_re, "the head must be anchored at end of line"
    assert "exit 1" in g["run"]
    # Same PR-number expression as the rest of the job (the dispatch arm has no event PR).
    assert "${{ github.event.pull_request.number || inputs.pr }}" in g["run"]


# --- red-team.yml: a restored build tree is another commit's binaries ---------------------------

def _attack_steps():
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "red-team.yml").read_text())
    return wf["jobs"]["attack-pr"]["steps"]


def test_red_team_deletes_the_restored_binaries_before_the_agent_can_run_them(tmp_path):
    """The cache restore keys on CMakeLists.txt/CMakePresets.json only, so build/native arrives
    from another commit (normally main's), and the allow-list lets the agent run
    ./build/native/* directly: skip the build and every experiment — the final "held" claim
    included — executes main's code while reporting on the PR (#141 review @d1fc20b, MEDIUM).
    A step between the restore and the agent deletes every executable under the restored
    tree, so nothing under build/native can run until the PR's own build has produced it;
    the step's exact shell is run here on a fake tree. Clock order is pinned alongside: the
    BUDGET's job start is the first step, before checkout and the toolchain (LOW)."""
    steps = _attack_steps()
    idx = lambda pred: next(i for i, s in enumerate(steps) if pred(s))
    restore = idx(lambda s: "actions/cache/restore" in s.get("uses", ""))
    purge = idx(lambda s: s.get("name") == "Nothing runnable before the build")
    agent = idx(lambda s: "claude-code-action" in s.get("uses", ""))
    assert restore < purge < agent, [s.get("name") or s.get("uses") for s in steps]
    assert steps[purge].get("if") == steps[restore].get("if"), "the purge must run whenever the restore does"
    # No step between them may run anything from the tree.
    assert all("build/native" not in (s.get("run") or "") for s in steps[restore + 1:purge])
    run = steps[purge]["run"]
    fake = tmp_path / "build" / "native"
    (fake / "CMakeFiles" / "3.28" / "CompilerIdCXX").mkdir(parents=True)
    (fake / "gen").mkdir()
    executables = [fake / "test_link_master", fake / "scenario_runner", fake / "omgp", fake / "l3_helper",
                   fake / "CMakeFiles" / "3.28" / "CompilerIdCXX" / "a.out"]
    kept = [fake / "CMakeCache.txt", fake / "build.ninja", fake / "libomgp_link.a", fake / "gen" / "omgp_protocol.h"]
    for p in executables:
        p.write_text("#!/bin/sh\necho main's binary\n")
        p.chmod(0o755)
    for p in kept:
        p.write_text("x")
    r = subprocess.run(["bash", "-euo", "pipefail", "-c", run], cwd=tmp_path, capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    assert not any(p.exists() for p in executables), r.stdout
    assert all(p.exists() for p in kept), "only executables go; objects, cache and headers stay for the incremental build"
    assert f"removed {len(executables)} executable(s)" in r.stdout, r.stdout
    # A cache miss (no tree at all) is not an error.
    (tmp_path / "miss").mkdir()
    r = subprocess.run(["bash", "-euo", "pipefail", "-c", run], cwd=tmp_path / "miss", capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    # The prompt tells the agent the same thing, so it does not go looking for the binaries.
    prompt = steps[agent]["with"]["prompt"]
    assert "another commit" in prompt and "build/native" in prompt, prompt
    # LOW: the clock that the BUDGET quotes as the job start must be the first thing that runs.
    clock = idx(lambda s: s.get("id") == "clock")
    assert clock == 0, "the Clock step must be first: timeout-minutes counts from the job start, not from after checkout+toolchain"
    assert "steps.clock.outputs.start" in prompt and "steps.clock.outputs.deadline" in prompt


# --- adversarial round budget (tools/round_budget.py, ruling 2026-09-07) -----------------------

ROUND_BUDGET = ROOT / "tools" / "round_budget.py"


def _round_budget(comments, head, config="adversarial_round_budget: 3\n", tmp_path=None):
    """Run the round counter over a mocked comments payload; return its GITHUB_OUTPUT dict."""
    cfg = tmp_path / "agent-config.yml"
    cfg.write_text(config)
    r = subprocess.run(["python3", str(ROUND_BUDGET), "--head", head, "--config", str(cfg)],
                       input=json.dumps(comments), capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
    return dict(line.split("=", 1) for line in r.stdout.strip().splitlines() if "=" in line)


def _verdict(sha, kind="red-team", state="findings", login="claude[bot]", trailer=""):
    return {"user": {"login": login},
            "body": f"## Round\n\nsome findings\n\nNOT EXAMINED: nothing\n\n"
                    f"VERDICT({kind}): {state} @ {sha}{trailer}"}


A = "a" * 40
B = "b" * 40
C = "c" * 40
D = "d" * 40


def test_round_budget_counts_distinct_earlier_heads(tmp_path):
    """The round number is what makes the budget mechanical: how many heads of THIS PR have
    already been adversarially examined. Distinct earlier heads, not comments — a red-team
    verdict following a review verdict on the same commit is the same round (the review-fix
    loop's own "at most one attempt per head" rule, GOVERNANCE §4)."""
    assert _round_budget([], D, tmp_path=tmp_path)["round"] == "1"
    assert _round_budget([_verdict(A)], D, tmp_path=tmp_path)["round"] == "2"
    # Same head twice (review + red team) is one round; three distinct earlier heads is round 4.
    same_head = [_verdict(A, "review"), _verdict(A, "red-team")]
    assert _round_budget(same_head, D, tmp_path=tmp_path)["round"] == "2"
    assert _round_budget([_verdict(A), _verdict(B), _verdict(C)], D, tmp_path=tmp_path)["round"] == "4"
    # A verdict at the CURRENT head is this round's own earlier pass, never a previous round.
    assert _round_budget([_verdict(A), _verdict(D, "review")], D, tmp_path=tmp_path)["round"] == "2"


def test_round_budget_accepts_gh_paginate_concatenated_arrays(tmp_path):
    """gh api --paginate prints one JSON array per page; the counter must accept concatenated arrays."""
    cfg = tmp_path / "agent-config.yml"
    cfg.write_text("adversarial_round_budget: 3\n")
    stdin = json.dumps([_verdict(A)]) + "\n" + json.dumps([_verdict(B)])
    r = subprocess.run(["python3", str(ROUND_BUDGET), "--head", D, "--config", str(cfg)],
                       input=stdin, capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
    out = dict(line.split("=", 1) for line in r.stdout.strip().splitlines() if "=" in line)
    assert out["round"] == "3"


def test_round_budget_exceeded_only_past_the_budget(tmp_path):
    """Rounds 1..budget are unchanged; the re-routing starts only after."""
    for prior, expected in (([], "false"), ([_verdict(A)], "false"),
                            ([_verdict(A), _verdict(B)], "false"),
                            ([_verdict(A), _verdict(B), _verdict(C)], "true")):
        out = _round_budget(prior, D, tmp_path=tmp_path)
        assert out["budget_exceeded"] == expected, out

def test_round_budget_parses_verdicts_exactly_as_the_approval_gate_does(tmp_path):
    """Same shape agent-approve.yml parses: claude[bot] only, LAST non-blank line, trimmed.
    A quoted verdict mid-comment must not advance the round — otherwise a PR could spend its
    own budget by quoting itself (#103's rule, applied here)."""
    quoted = {"user": {"login": "claude[bot]"},
              "body": f"I disagree with `VERDICT(review): clean @ {A}`\n\nNOT EXAMINED: none\n"}
    assert _round_budget([quoted], D, tmp_path=tmp_path)["round"] == "1"
    # Trailing text after the verdict line is no verdict either.
    assert _round_budget([_verdict(A, trailer="\n\nps. more")], D, tmp_path=tmp_path)["round"] == "1"
    # Whitespace around the last line is tolerated, as in the gate's jq.
    assert _round_budget([_verdict(A, trailer="   ")], D, tmp_path=tmp_path)["round"] == "2"
    # A human (or another bot) writing a verdict-shaped line does not advance the round.
    assert _round_budget([_verdict(A, login="someone")], D, tmp_path=tmp_path)["round"] == "1"


def test_round_budget_reports_the_previous_verdict_head(tmp_path):
    """Past the budget the blocking set narrows to what the FIX ROUNDS introduced, so the
    caller needs the head the last verdict was given at to diff against."""
    out = _round_budget([_verdict(A), _verdict(B)], D, tmp_path=tmp_path)
    assert out["previous_head"] == B
    assert _round_budget([], D, tmp_path=tmp_path)["previous_head"] == ""


def test_round_budget_fails_closed_on_an_unreadable_or_disabled_budget(tmp_path):
    """Fail closed means TODAY's behaviour (every in-scope finding blocks), never a wider
    licence: an unreadable, absent, zero or negative value leaves the budget off. Mirrors
    auto_fix_max_attempts' own clamping rules (agent-config.yml)."""
    many = [_verdict(A), _verdict(B), _verdict(C)]
    for cfg in ("adversarial_round_budget: 0\n", "adversarial_round_budget: -1\n",
                "adversarial_round_budget: 4.9\n", "adversarial_round_budget: 0x10\n",
                "wip_cap: 2\n", ""):
        out = _round_budget(many, D, config=cfg, tmp_path=tmp_path)
        assert out["budget_exceeded"] == "false", (cfg, out)
    # An inline comment after the value is tolerated, as elsewhere in agent-config.yml.
    out = _round_budget(many, D, config="adversarial_round_budget: 3   # ruling 2026-09-07\n",
                        tmp_path=tmp_path)
    assert out["budget_exceeded"] == "true"
    # Clamped, so a typo cannot switch the loop off by making the budget unreachable.
    out = _round_budget(many, D, config="adversarial_round_budget: 99\n", tmp_path=tmp_path)
    assert out["budget"] == "10" and out["budget_exceeded"] == "false"


def test_round_budget_is_wired_into_both_verdict_prompts():
    """The budget only ever LOOSENS what blocks, so its own guardrails are the safety: the
    [HIGH] escape hatch, the regression clause, the false-claim clause, and where a moved
    finding goes: it stays in the verdict comment, and only a [HIGH] one is filed (#1489,
    #1509). Pinned the same way #136's were, after the same lesson."""
    for wfn, job in (("claude-review.yml", "review"), ("red-team.yml", "attack-pr")):
        prompt = _verdict_prompt(wfn, job)
        assert "ROUND BUDGET" in prompt, f"{wfn} dropped the round budget clause"
        assert "steps.rounds.outputs.budget_exceeded" in prompt, f"{wfn} budget flag unwired"
        assert "steps.rounds.outputs.previous_head" in prompt, f"{wfn} previous head unwired"
        assert "`[HIGH]`" in prompt, f"{wfn} dropped the HIGH escape hatch"
        assert "SINCE the previous verdict head" in prompt, f"{wfn} dropped the regression clause"
        assert "recorded in this comment, not filed" in " ".join(prompt.split()), f"{wfn} must say where a moved finding goes"
        assert "scheduled, not dropped" not in prompt, f"{wfn} still promises a ticket for a moved finding (#1509)"
        assert "## FOLLOW-UPS" in prompt, f"{wfn} needs the section review-followups.yml consumes"


def test_verdict_prompts_require_a_severity_tag_on_every_follow_up():
    """#951: 471 of 487 bot-filed follow-ups were UNTAGGED, so review-followups.yml's [LOW]
    filter (#134 guardrail 2) almost never fired — it can only drop what the reviewer tagged.
    Since #1489 the filer files only [HIGH], so an untagged bullet is NOT filed and the tag
    matters more. The lever is the prompt: both verdict-emitting reviewers must demand a tag on
    every bullet and say that only [HIGH] is filed (#1509). Presence pin only: whether a model obeys is measured on real traffic
    (tag rate of filed issues), not proved here."""
    for wfn, job in (("claude-review.yml", "review"), ("red-team.yml", "attack-pr")):
        prompt = _verdict_prompt(wfn, job)
        assert "[HIGH|MEDIUM|LOW]" in prompt, f"{wfn} does not require a severity tag"
        assert "EVERY follow-up bullet" in prompt, f"{wfn} must say the tag is required on every bullet"
        flat = " ".join(prompt.split())
        assert "files ONLY a [HIGH] bullet" in flat, f"{wfn} must say which bullets are filed"
        assert "filed as MEDIUM" not in flat, f"{wfn} still says an untagged bullet is filed (#1509)"


def test_incremental_red_team_scope_excepts_the_spec_kit_ground_truth():
    """GOVERNANCE §4: a spec.md or contracts/ file is T3 (#1364), so a delta touching one is not
    docs-only and the whole PR is attacked. The prompt must carry the same exception (#1509)."""
    prompt = " ".join(_verdict_prompt("red-team.yml", "attack-pr").split())
    assert "*.md file — except a Spec Kit `spec.md` or anything under a `contracts/` directory" in prompt


def test_round_budget_inputs_come_from_the_default_branch_not_the_pr():
    """red-team's checkout IS the PR's head (it must build and run the change), and the budget
    can only loosen — so a PR that edited tools/round_budget.py or agent-config.yml would be
    granting itself an unbounded budget. Both are read from origin/main there. claude-review
    checks out the trusted base already (red team F3), so it reads them from the workspace."""
    wf = yaml.safe_load((ROOT / ".github" / "workflows" / "red-team.yml").read_text())
    step = next(s for s in wf["jobs"]["attack-pr"]["steps"] if s.get("id") == "rounds")
    assert "git show origin/main:tools/round_budget.py" in step["run"]
    assert "git show origin/main:.github/agent-config.yml" in step["run"]
    assert "tools/round_budget.py --head" not in step["run"], "must not run the PR's own copy"

    review = yaml.safe_load((ROOT / ".github" / "workflows" / "claude-review.yml").read_text())
    co = next(s for s in review["jobs"]["review"]["steps"] if "actions/checkout" in s.get("uses", ""))
    assert "base.ref" in co["with"]["ref"], "review must keep checking out the trusted base"


def test_round_budget_steps_fail_soft():
    """A missing or broken counter must never take a verdict job down with it — the budget is
    an optimisation on top of the review, not a precondition for it. Live failure on the very
    PR that adds it (#252, run 34094405452/34094405488): claude-review checks out the trusted
    BASE and red-team reads origin/main, neither of which carried tools/round_budget.py yet,
    so the step exited 2 / 128 and both gates went red. The fallback is the pre-ruling
    behaviour (budget off, every in-scope finding blocks) — the same direction as every other
    failure mode here."""
    for wfn, job in (("claude-review.yml", "review"), ("red-team.yml", "attack-pr")):
        wf = yaml.safe_load((ROOT / ".github" / "workflows" / wfn).read_text())
        step = next(s for s in wf["jobs"][job]["steps"] if s.get("id") == "rounds")
        run = step["run"]
        assert "budget=0" in run, f"{wfn}: no budget-off fallback"
        assert "budget_exceeded=false" in run, f"{wfn}: fallback must not claim the budget is spent"
        assert "|| out=\"\"" in run, f"{wfn}: the counter's failure must not fail the step"
        assert "set -euo pipefail" not in run, f"{wfn}: -e would abort before the fallback runs"
    # red-team must still refuse to run the PR's own copy (the guardrail the fallback sits on)
    rt = yaml.safe_load((ROOT / ".github" / "workflows" / "red-team.yml").read_text())
    run = next(s for s in rt["jobs"]["attack-pr"]["steps"] if s.get("id") == "rounds")["run"]
    assert "git cat-file -e origin/main:tools/round_budget.py" in run
    assert "python3 tools/round_budget.py" not in run


def test_round_budget_config_key_is_present_and_sane():
    """The ruled range is 1..10 (#666 lowered the value itself to 1). Read here so a silent
    deletion of the key (which the script reads as "budget off") is a test failure rather
    than an invisible policy reversal."""
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    m = re.search(r"^adversarial_round_budget:\s*(\d+)", cfg, re.MULTILINE)
    assert m, "agent-config.yml lost adversarial_round_budget — the budget would be off"
    assert 1 <= int(m.group(1)) <= 10, f"budget {m.group(1)} outside the ruled range"


RISK_HARNESS = ROOT / "tests" / "workflows" / "risk_score_harness.js"


@pytest.mark.skipif(shutil.which("node") is None,
                    reason="node not present (blind spot: the tiering regexes are not exercised here)")
def test_risk_score_tiering(tmp_path):
    """risk-score decides the tier every autonomy gate reads, and had no tests at all (#420 round 1).

    The hole that mattered: `removedTests` is anchored at `^tests/`, so deleting anything under
    tools/refimpl/ — the 436-test Python suite — scored T1, inside
    auto_merge_max_tier, i.e. autonomously mergeable."""
    f = tmp_path / "scripts.json"
    f.write_text(json.dumps({"score": _script("risk-score.yml", "score")}))
    r = subprocess.run(["node", str(RISK_HARNESS), str(f)],
                       capture_output=True, text=True, cwd=ROOT, timeout=120)
    print(r.stdout)
    failed = [l for l in r.stdout.splitlines() if l.startswith("FAIL")]
    assert not failed, "\n".join(failed) + "\n" + r.stdout
    assert r.returncode == 0, r.stdout + r.stderr
    assert "cases passed" in r.stdout


# --- gate budgets and incremental red-team scope (#153 items 1-3, ruling 2026-09-14) -------------

GATE_BUDGETS = ROOT / "tools" / "ci" / "gate-budgets.sh"
# The values that were hard-coded in the workflows before the ruling: what an unreadable
# config falls back to. A fallback is never wider than what the workflows already granted.
BUDGET_DEFAULTS = {"review_timeout_minutes": "30", "red_team_timeout_minutes": "50",
                   "deep_verify_timeout_minutes": "45", "review_max_turns": "150",
                   "red_team_max_turns": "150"}
# What the config holds where a later ruling moved it: the code review's 45 minutes, 2026-12-28.
BUDGET_RULED = dict(BUDGET_DEFAULTS, review_timeout_minutes="45")
MEASURED_MAX_TURNS = 62   # largest num_turns over the last six successful runs of each action, 2026-09-14


def _budgets(config_text, tmp_path, path=None):
    cfg = tmp_path / "agent-config.yml"
    cfg.write_text(config_text)
    r = subprocess.run(["bash", str(GATE_BUDGETS), str(path or cfg)], capture_output=True, text=True,
                       timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
    return dict(line.split("=", 1) for line in r.stdout.strip().splitlines() if "=" in line)


def test_gate_budgets_reader_reads_the_ruled_keys(tmp_path):
    """Each budget is one key in agent-config.yml; a key that is absent keeps its default, an
    inline comment after the value is tolerated (as everywhere in that file), and the red
    team's posting deadline is DERIVED from its timeout (ten minutes before the kill) so the
    two can never drift apart the way two literals could."""
    out = _budgets("review_timeout_minutes: 20\nred_team_timeout_minutes: 40   # ruling\n"
                   "review_max_turns: 80\n", tmp_path)
    assert out["review_timeout_minutes"] == "20"
    assert out["red_team_timeout_minutes"] == "40"
    assert out["red_team_deadline_minutes"] == "30"
    assert out["review_max_turns"] == "80"
    assert out["deep_verify_timeout_minutes"] == BUDGET_DEFAULTS["deep_verify_timeout_minutes"]
    assert out["red_team_max_turns"] == BUDGET_DEFAULTS["red_team_max_turns"]


def test_gate_budgets_reader_fails_closed_to_the_hard_coded_values(tmp_path):
    """Unreadable, absent, zero, negative, fractional, hex or out-of-range values fall back to
    the value the workflow carried before the ruling — never to a wider budget. Timeouts are
    accepted in 5..120 minutes, turn caps in 10..500; a missing file yields every default."""
    for cfg in ("", "wip_cap: 2\n", "review_timeout_minutes: abc\n", "review_timeout_minutes: 0\n",
                "review_timeout_minutes: -5\n", "review_timeout_minutes: 4.9\n",
                "review_timeout_minutes: 0x10\n", "review_timeout_minutes: 121\n",
                "review_timeout_minutes: 4\n"):
        out = _budgets(cfg, tmp_path)
        assert out == dict(BUDGET_DEFAULTS, red_team_deadline_minutes="40"), (cfg, out)
    assert _budgets("review_max_turns: 9\nred_team_max_turns: 501\n", tmp_path)["review_max_turns"] == "150"
    assert _budgets("review_max_turns: 9\nred_team_max_turns: 501\n", tmp_path)["red_team_max_turns"] == "150"
    assert _budgets("review_max_turns: 10\n", tmp_path)["review_max_turns"] == "10"
    assert _budgets("review_timeout_minutes: 120\n", tmp_path)["review_timeout_minutes"] == "120"
    missing = _budgets("", tmp_path, path=tmp_path / "nope.yml")
    assert missing["red_team_timeout_minutes"] == "50" and missing["red_team_deadline_minutes"] == "40"


def test_gate_budgets_config_keys_are_present_and_measured(tmp_path):
    """The keys exist in agent-config.yml (a silent deletion is a policy reversal, not a
    no-op), the timeouts are the ruled values as the gates get them (through the reader, which
    falls back without failing on a value it cannot use), and the turn caps sit above
    the largest measured round with headroom (ruling: ~2.5x) but inside the reader's range."""
    cfg = (ROOT / ".github" / "agent-config.yml").read_text()
    read = _budgets("", tmp_path, path=ROOT / ".github" / "agent-config.yml")
    for key, default in BUDGET_RULED.items():
        m = re.search(rf"^{key}:\s*(\d+)", cfg, re.MULTILINE)
        assert m, f"agent-config.yml lost {key}"
        if key.endswith("_max_turns"):
            assert MEASURED_MAX_TURNS < int(m.group(1)) <= 500, (key, m.group(1))
        else:
            assert m.group(1) == read[key] == default, (key, m.group(1), read[key], "the rulings fix the timeouts")


def _job(wfn, job):
    return yaml.safe_load((ROOT / ".github" / "workflows" / wfn).read_text(encoding="utf-8"))["jobs"][job]


def test_gate_budgets_are_read_from_the_default_branch_and_wired():
    """A budgets job reads the values from the DEFAULT branch (a PR must not widen its own
    gate), and each gated job takes its timeout-minutes from that job's outputs; the two Claude
    actions carry --max-turns from it too. The red team's deadline and the timeout it quotes in
    its prompt come from the same source, not from literals that drift."""
    for wfn, job, tkey, turnkey in (("claude-review.yml", "review", "review_timeout_minutes", "review_max_turns"),
                                    ("red-team.yml", "attack-pr", "red_team_timeout_minutes", "red_team_max_turns"),
                                    ("ci.yml", "deep-verify", "deep_verify_timeout_minutes", None),
                                    ("ci.yml", "deep-verify-mutate", "deep_verify_timeout_minutes", None)):
        budgets = _job(wfn, "budgets")
        co = next(s for s in budgets["steps"] if "actions/checkout" in s.get("uses", ""))
        assert "default_branch" in co["with"]["ref"], f"{wfn}: budgets must check out the default branch"
        read = next(s for s in budgets["steps"] if "tools/ci/gate-budgets.sh" in s.get("run", ""))
        # Bootstrap + fail-soft (found live on the PR that added the job, run 34819298347/51 and
        # ci 34819298330: reader absent on the default branch -> empty outputs -> fromJSON('')
        # failed the gated job at setup). pipefail, presence test, six-line validation, and a
        # fallback that is exactly the pre-ruling literals.
        assert read.get("shell") == "bash", f"{wfn}: the read step needs pipefail (shell: bash)"
        assert "[ -f tools/ci/gate-budgets.sh ]" in read["run"], f"{wfn}: no bootstrap presence test"
        assert "-ne 6" in read["run"], f"{wfn}: the reader's output is not validated"
        for lit in ("review_timeout_minutes=30", "red_team_timeout_minutes=50", "deep_verify_timeout_minutes=45",
                    "review_max_turns=150", "red_team_max_turns=150", "red_team_deadline_minutes=40"):
            assert lit in read["run"], f"{wfn}: fallback lost {lit}"
        gated = _job(wfn, job)
        assert "budgets" in (gated.get("needs") or []), f"{wfn}: {job} does not need budgets"
        assert f"needs.budgets.outputs.{tkey}" in str(gated["timeout-minutes"]), (wfn, gated["timeout-minutes"])
        if turnkey:
            step = next(s for s in gated["steps"] if "claude-code-action" in s.get("uses", ""))
            assert f"--max-turns ${{{{ needs.budgets.outputs.{turnkey} }}}}" in step["with"]["claude_args"], wfn
    clock = next(s for s in _job("red-team.yml", "attack-pr")["steps"] if s.get("id") == "clock")
    assert "needs.budgets.outputs.red_team_deadline_minutes" in clock["run"]
    assert "+40 min" not in clock["run"], "the deadline is derived from the budget, not a literal"
    prompt = _verdict_prompt("red-team.yml", "attack-pr")
    assert "needs.budgets.outputs.red_team_timeout_minutes" in prompt
    assert "killed 50 min later" not in prompt


def test_round_budget_reports_the_previous_red_team_verdict(tmp_path):
    """Incremental scope (ruling 2026-09-14) may rest only on a previous CLEAN red-team verdict,
    so the counter reports the red-team state at the previous head: clean, findings, or ""
    when that head carried a review verdict only."""
    out = _round_budget([_verdict(A, "red-team", "findings"), _verdict(B, "review", "clean"),
                         _verdict(B, "red-team", "clean")], D, tmp_path=tmp_path)
    assert out["previous_head"] == B and out["previous_red_team"] == "clean"
    assert _round_budget([_verdict(B, "red-team", "findings")], D, tmp_path=tmp_path)["previous_red_team"] == "findings"
    assert _round_budget([_verdict(B, "review", "clean")], D, tmp_path=tmp_path)["previous_red_team"] == ""
    assert _round_budget([], D, tmp_path=tmp_path)["previous_red_team"] == ""
    # A later findings verdict at the same head wins over an earlier clean one (the LAST word).
    out = _round_budget([_verdict(B, "red-team", "clean"), _verdict(B, "red-team", "findings")], D, tmp_path=tmp_path)
    assert out["previous_red_team"] == "findings"


def test_incremental_red_team_scope_is_pinned():
    """The permissive half (attack only the delta) is safe only with its two conditions and its
    fallback; pin all three, and the governance text that states them."""
    prompt = _verdict_prompt("red-team.yml", "attack-pr")
    assert "INCREMENTAL SCOPE" in prompt
    assert "steps.rounds.outputs.previous_red_team" in prompt
    assert "steps.rounds.outputs.previous_head" in prompt
    for token in ("docs/**", "specs/**", "tests/**", "*.md", "attack the WHOLE PR"):
        assert token in prompt, token
    gov = (ROOT / "docs" / "GOVERNANCE.md").read_text(encoding="utf-8")
    assert "Incremental red-team scope" in gov and "docs- or tests-only" in gov
    assert "Gate budgets" in gov
    rt = next(s for s in _job("red-team.yml", "attack-pr")["steps"] if s.get("id") == "rounds")
    assert "previous_red_team=" in rt["run"], "the fail-soft fallback must define previous_red_team too"


def test_bootstrap_pipeline_step_has_pipefail():
    """Regression pin for #742/#746 (fixed on PR #800): the bootstrap job's pipeline step pipes
    `./pipeline.sh` into `tee`. GitHub Actions' implicit default shell is `bash -e` with no
    `pipefail`, so without `shell: bash` the step's reported exit status is `tee`'s (always 0),
    not `pipeline.sh`'s — a required, T3-gating check silently green over a real pipeline
    failure. Confirmed live: this exact gap shipped once already and was caught only by reading
    a run's log by hand, not by any test — this pins the shape so a later edit that drops the
    key cannot regress it back to that state unnoticed."""
    boot = _job("ci.yml", "bootstrap")
    step = next(s for s in boot["steps"] if "./pipeline.sh" in s.get("run", "") and "tee" in s.get("run", ""))
    assert step.get("shell") == "bash", (
        "ci.yml: the bootstrap job's pipeline step pipes into tee without shell: bash, so it "
        "can report success while ./pipeline.sh itself fails (#742/#746)")
