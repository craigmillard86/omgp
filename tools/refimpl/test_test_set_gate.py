"""The unit stage proves the test SET, not only the check COUNT (#133, #143).

`UNIT_TEST_FLOOR` catches a mass drop of assertions. It cannot see one
`tests/{unit,property}/test_*.cpp` that is (1) compiled but never registered with
`add_test`, (2) present in the tree but compiled by no target (a CMakeLists line
re-pointed elsewhere), or (3) registered but not executed (DISABLED, or filtered
out) — as long as the remaining binaries keep the sum above the floor. The
`unit` stage therefore runs `tools/check_test_set.py`, which reads the BUILD
ARTEFACTS (compile_commands.json, the object files, `ctest --show-only`) and THIS
RUN's `--output-junit` record, and names every source that escaped. The floor
check stays, independent of it: each failure is reported on its own.

The execution evidence is ctest's JUnit record, not `LastTest.log`: the log
interleaves ctest's own framing with each test's verbatim stdout, so a test could
print `N/M Testing:` / `Command:` lines and mint execution evidence for a binary
that never ran (PR #172 red team, finding 1). In the JUnit file a test's stdout is
XML-escaped text inside its own `<testcase>`, the status is ctest's, and the test
is matched by NAME to `ctest --show-only`'s command, whose command[0] must BE the
target's binary (`build/native/<target>`; red team @94f2462 finding 2) and must
carry no arguments (a filtered run is not execution of the source — @94f2462
finding 1; @7dbf9d8 finding 2 had asked for tolerance because the LOG's argv
quoting broke the match, which the record does not need). Raw bytes in the output
(@7dbf9d8 finding 3) are ctest's to replace. The record must postdate every
registered binary (finding 4), is deleted before ctest runs so a stale one cannot
vouch (@94f2462 finding 3), and the source set must be non-empty (finding 5).

Every scenario below runs the real `stage_unit` (`bash pipeline.sh unit`) in a
FAKE tree — the pipeline script, the presets, two stub sources, a hand-written
compile_commands.json / CTestTestfile.cmake and two fake binaries that print an
`EXECUTED:` line — because a real cmake build per escape would cost minutes each
and prove nothing extra: the stage never reads the sources' contents. Two
controls then tie the fake to the real tree: the tool over the real build
artefacts verifies every real source, and the same artefacts with one binary's
registration removed name that source.
"""
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "check_test_set.py"
SOURCES = sorted(   # the same recursive set pipeline.sh's unit_sources() and the tool's sources() walk
    p.relative_to(ROOT).as_posix()
    for d in ("tests/unit", "tests/property")
    for p in (ROOT / d).rglob("test_*.cpp") if p.is_file()
)
ON_CI = bool(os.environ.get("GITHUB_ACTIONS"))
HAVE_CTEST = shutil.which("ctest") is not None
# NOT the same signal as HAVE_CTEST, and the three real-tree controls below need the
# CMake one: ci.yml's `bootstrap` job removes `cmake` from PATH but not its sibling `ctest`/
# `cpack` binaries in the same toolcache directory (/usr/local/bin) — measured directly, not
# assumed, after HAVE_CTEST read True there and the three controls below fired anyway
# (#743/#747 fix, round 2). `pipeline.sh` itself branches on `command -v cmake`
# (pipeline.sh:218), so cmake's presence, not ctest's, is what actually predicts whether
# `build/native/CTestTestfile.cmake` exists.
HAVE_CMAKE = shutil.which("cmake") is not None
# make_tree() copies the REAL pipeline.sh, so the REAL UNIT_TEST_FLOOR gates these fake trees
# too. Both numbers are READ, never restated: the fake count was the literal 600000, chosen
# when the floor was 509360, and the T032/#50 checkpoint raise (582360 -> 606565) put the floor
# ABOVE it — so every scenario that runs a single fake binary started failing stage_unit on the
# COUNT gate, and its `assert r.returncode != 0` stopped witnessing anything about the SET gate
# it exists to test (red team @e6a104b finding 1, demonstrated against a `|| true` mutant of
# stage_unit's gate line). Sizing the default from the floor makes that impossible to repeat at
# any future raise, for the one-binary scenarios and the two-binary ones alike; every count in
# this file derives from it, and none is spelled out. EXECUTED_LINE is the echo the fake
# binaries print, so a scenario that writes its own script body still uses the same number.
FLOOR = int(re.search(r"^UNIT_TEST_FLOOR=(\d+)", (ROOT / "pipeline.sh").read_text(), re.M).group(1))
DEFAULT_EXECUTED = FLOOR + 1
EXECUTED_LINE = f'echo "EXECUTED: {DEFAULT_EXECUTED}"'
# `echo "EXECUTED: 0"` padded to EXECUTED_LINE's own byte length. The two in-place-rewrite
# scenarios overwrite a fake binary with EXECUTED_LINE and put its mtime back, so only ctime
# tells them apart — which needs the two bodies to be the same size whatever width the derived
# DEFAULT_EXECUTED has. Computed, not counted by hand.
ZERO_LINE_PADDED = 'echo "EXECUTED: 0"'.ljust(len(EXECUTED_LINE))


def _need(cond, why, required=None):
    if cond:
        return
    if required if required is not None else ON_CI:
        pytest.fail(f"{why} (this is the ctest path CI runs; the check cannot be skipped here)")
    pytest.skip(why)


def _executable(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def make_tree(
    tmp_path: Path,
    *,
    sources=("test_a", "test_b"),
    compiled=None,        # {target: source-name} — which source each target's object was built from
    registered=None,      # targets with an add_test line
    disabled=(),          # registered targets marked DISABLED
    binaries=None,        # targets with a binary on disk
    executed=DEFAULT_EXECUTED,  # what each fake binary prints as EXECUTED: (ONE of them clears the floor)
    ctest=True,           # False: no CTestTestfile.cmake -> stage_unit takes the bootstrap path
    args=None,            # {target: "argument"} — add_test registers the command WITH that argument
    scripts=None,         # {target: bash body} — what the fake binary runs instead of the EXECUTED echo
    props=None,           # {target: "PROP value"} — an extra set_tests_properties line
    real_slack=False,     # True: keep pipeline.sh's own UNIT_TEST_FLOOR_SLACK_MAX
) -> Path:
    """A minimal tree in which `bash pipeline.sh unit` runs for real."""
    compiled = dict.fromkeys(sources, None) if compiled is None else compiled
    compiled = {t: (s or t) for t, s in compiled.items()}
    registered = tuple(sources) if registered is None else tuple(registered)
    binaries = tuple(sources) if binaries is None else tuple(binaries)
    args = args or {}
    scripts = scripts or {}
    props = props or {}
    root = tmp_path / "tree"
    build = root / "build" / "native"
    build.mkdir(parents=True)
    shutil.copy(ROOT / "pipeline.sh", root / "pipeline.sh")
    if not real_slack:   # two fake binaries count to twice the floor, which is far over the real slack
        script = (root / "pipeline.sh").read_text()
        script, n = re.subn(r"^UNIT_TEST_FLOOR_SLACK_MAX=\d+", f"UNIT_TEST_FLOOR_SLACK_MAX={10 * FLOOR}", script, flags=re.M)
        assert n == 1, "pipeline.sh sets no UNIT_TEST_FLOOR_SLACK_MAX"
        (root / "pipeline.sh").write_text(script)
    shutil.copy(ROOT / "CMakePresets.json", root / "CMakePresets.json")
    (root / "tools").mkdir()
    if TOOL.exists():
        shutil.copy(TOOL, root / "tools" / TOOL.name)
    lines = []
    for s in sources:
        src = root / "tests" / "unit" / f"{s}.cpp"
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_text(f"// stub {s}\n")
        lines.append(f"omgp_add_catch_test({s} tests/unit/{s}.cpp)")
    # The grep-predicate trap: a NON-registration line that still mentions test_b.cpp, so a
    # `grep <src> CMakeLists.txt` control would pass on the re-pointed tree (recorded in the PR).
    lines.append("set(PARKED tests/unit/test_b.cpp)")
    (root / "CMakeLists.txt").write_text("\n".join(lines) + "\n")
    cc = []
    for target, s in compiled.items():
        obj = f"CMakeFiles/{target}.dir/tests/unit/{s}.cpp.o"
        (build / obj).parent.mkdir(parents=True, exist_ok=True)
        (build / obj).write_bytes(b"\x7fELF-stub")
        src = root / "tests" / "unit" / f"{s}.cpp"
        cc.append({"directory": str(build),
                   "command": f"/usr/bin/c++ -std=gnu++17 -o {obj} -c {src}",
                   "file": str(src)})
        # The Makefiles generator's link line, naming the objects the binary was linked from
        # (the real tree's CMakeFiles/<target>.dir/link.txt has exactly this shape).
        (build / f"CMakeFiles/{target}.dir/link.txt").write_text(f"/usr/bin/c++ -g {obj} -o {target} \n")
    (build / "compile_commands.json").write_text(json.dumps(cc, indent=2))
    for t in binaries:
        body = scripts.get(t, f'echo "EXECUTED: {executed}"')   # EXECUTED_LINE when executed is the default
        _executable(build / t, f"#!/usr/bin/env bash\n{body}\n")
    if ctest:
        reg = []
        for t in registered:
            arg = f' "{args[t]}"' if t in args else ""
            reg.append(f'add_test([=[{t}]=] "{build / t}"{arg})')
            if t in disabled:
                reg.append(f"set_tests_properties([=[{t}]=] PROPERTIES DISABLED TRUE)")
            if t in props:
                reg.append(f"set_tests_properties([=[{t}]=] PROPERTIES {props[t]})")
        (build / "CTestTestfile.cmake").write_text("\n".join(reg) + "\n")
    return root


def extra_entry(root: Path, src_name: str, target: str, *, first=False) -> None:
    """One more compile_commands.json entry crediting tests/unit/<src_name>.cpp to <target>,
    with a stub object where the entry says (red team @8b0e4f4 finding 1's reproducer)."""
    build = root / "build/native"
    src = root / "tests" / "unit" / f"{src_name}.cpp"
    obj = f"CMakeFiles/{target}.dir/tests/unit/{src_name}.cpp.o"
    (build / obj).parent.mkdir(parents=True, exist_ok=True)
    (build / obj).write_bytes(b"\x7fELF-stub")
    entry = {"directory": str(build), "command": f"/usr/bin/c++ -std=gnu++17 -o {obj} -c {src}", "file": str(src)}
    cc = build / "compile_commands.json"
    entries = json.loads(cc.read_text())
    cc.write_text(json.dumps([entry] + entries if first else entries + [entry], indent=2))


def run_unit(root: Path, *, floor_may_fire=False, ci=None):
    """`bash pipeline.sh unit` in the fake tree — and, unless the scenario is ABOUT the floor,
    a refusal to let the COUNT gate fire. stage_unit runs the two gates independently and
    `rc=1` from either ends the stage, so a scenario whose fake counts fall below
    UNIT_TEST_FLOOR has an `assert r.returncode != 0` that is satisfied by the floor whatever
    the set gate did — it stops witnessing the escape it exists for (red team @e6a104b
    finding 1, demonstrated there against a `|| true` mutant of stage_unit's gate line). The
    counts derive from FLOOR so this cannot happen by staleness; this is the structural
    control that says so for every scenario in the file at once, not just the ones that
    happen to assert on stderr.

    `ci`: None leaves the stage the environment this test has; True or False sets what it sees."""
    env = dict(os.environ)
    if ci is not None:
        env.pop("GITHUB_ACTIONS", None)
        env["CI"] = "true" if ci else "false"
        if ci:
            env["GITHUB_ACTIONS"] = "true"
    r = subprocess.run(["bash", "pipeline.sh", "unit"], cwd=root, env=env,
                       capture_output=True, text=True, timeout=300)
    if not floor_may_fire:
        assert "below floor" not in r.stderr, (
            "the COUNT gate fired in a scenario that is not about the floor, so its exit-status "
            "assertions no longer witness the SET gate; size the fake counts from "
            f"DEFAULT_EXECUTED (={DEFAULT_EXECUTED}, floor {FLOOR}):\n{r.stderr}")
    return r


def run_tool(*args, cwd=ROOT):
    return subprocess.run([sys.executable, str(TOOL), *args], cwd=cwd,
                          capture_output=True, text=True, timeout=300)


def snapshot(root: Path, build: Path = None) -> Path:
    """The stage's pre-run snapshot of the build artefacts, taken NOW and written to a file
    outside the tree — for scenarios that drive the tool directly rather than through
    `bash pipeline.sh unit` (which holds its snapshot in the shell's memory). Taken now, the
    "unchanged during the run" comparison is vacuous; such scenarios test the other rules."""
    build = build or root / "build" / "native"
    r = run_tool("--snapshot", "--root", str(root), "--build", str(build))
    assert r.returncode == 0, r.stdout + r.stderr
    pre = root.parent / f"pre-{root.name}.json"
    pre.write_text(r.stdout)
    return pre


VERIFIED = re.compile(r"^unit: verified (\d+) test binar(?:y|ies) \(compiled, registered, executed; ctest path\)$", re.M)


def test_fixture_counts_still_clear_the_floor():
    """Every scenario here asserts something other than the floor, so each is only meaningful
    while the fake binaries it RUNS clear the real UNIT_TEST_FLOOR the copied pipeline.sh
    carries — and many of them run exactly ONE (enumerated by the red team at @e6a104b; no
    cardinality is restated here, because that list is an upper bound: at least one entry,
    test_registration_of_a_same_named_binary_elsewhere_is_refused, appends an add_test for a
    second binary that also prints a count, so two run). That was an unstated assumption
    until the T032/#50 raise (582360 -> 606565) broke its single-binary half, which read as an
    unrelated "below floor" assertion rather than as this file going stale (red team
    @e6a104b finding 1). DEFAULT_EXECUTED is derived from FLOOR above, so this holds by
    construction today; the assertion is the tripwire for the day it is restated as a literal.
    Sizing the DEFAULT upward is the fix; lowering the floor is not."""
    assert DEFAULT_EXECUTED > FLOOR, (
        f"DEFAULT_EXECUTED={DEFAULT_EXECUTED}: one fake binary no longer clears "
        f"UNIT_TEST_FLOOR={FLOOR}, so every single-binary scenario below fails on the COUNT "
        f"gate and witnesses nothing about the SET gate; raise DEFAULT_EXECUTED, not the floor")


@pytest.mark.parametrize("ctest", [
    pytest.param(True, marks=pytest.mark.skipif(not HAVE_CTEST and not ON_CI, reason="no ctest on PATH")),
    False])
def test_a_floor_left_far_below_the_count_is_reported(tmp_path, ctest):
    """A floor nobody raises stops seeing a loss as large as its own lag (#1529 stood 43,424
    below its total, #1201 472,831). Past UNIT_TEST_FLOOR_SLACK_MAX the stage says so and still
    passes (ruling 2026-12-28); on GitHub it also annotates the run. Both of stage_unit's paths,
    and the edge from both sides."""
    m = re.search(r"^UNIT_TEST_FLOOR_SLACK_MAX=(\d+)", (ROOT / "pipeline.sh").read_text(), re.M)
    assert m, "pipeline.sh sets no UNIT_TEST_FLOOR_SLACK_MAX"
    edge = FLOOR + int(m.group(1))
    at = make_tree(tmp_path / "at", sources=("test_a",), executed=edge, ctest=ctest, real_slack=True)
    r = run_unit(at, ci=True)
    assert r.returncode == 0 and "above floor" not in r.stderr and "::warning" not in r.stdout, r.stdout + r.stderr
    over = make_tree(tmp_path / "over", sources=("test_a",), executed=edge + 1, ctest=ctest, real_slack=True)
    for ci in (True, False):
        r = run_unit(over, ci=ci)
        assert r.returncode == 0 and f"({edge + 1}) is more than" in r.stderr, r.stdout + r.stderr
        assert ("::warning title=UNIT_TEST_FLOOR lags::" in r.stdout) == ci, r.stdout


# --- ctest path: the four outcomes -------------------------------------------------------

@pytest.mark.skipif(not HAVE_CTEST and not ON_CI, reason="no ctest on PATH: the ctest-path scenarios need it")
class TestCtestPath:
    def test_consistent_tree_is_verified_and_the_log_survives(self, tmp_path):
        root = make_tree(tmp_path)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "2", r.stdout
        assert f"unit: executed {2 * DEFAULT_EXECUTED} check(s) (ctest path)" in r.stdout
        # `ctest --show-only` REWRITES LastTest.log (measured: 0 EXECUTED lines after it). The
        # tool must leave the run's log as ctest wrote it, or the next reader sees nothing ran.
        log = (root / "build/native/Testing/Temporary/LastTest.log").read_text()
        assert log.count(f"EXECUTED: {DEFAULT_EXECUTED}") == 2

    def test_built_but_not_registered_is_named(self, tmp_path):
        # Escape 1: test_b compiles and links; its add_test line is gone. Only test_a executes,
        # so its count alone must clear the floor — DEFAULT_EXECUTED is sized from pipeline.sh's
        # current UNIT_TEST_FLOOR for exactly this reason, because a stale count here makes the
        # scenario fail on the COUNT gate and say nothing about the set gate it exists to test.
        root = make_tree(tmp_path, registered=("test_a",))
        r = run_unit(root)
        assert r.returncode != 0
        assert "tests/unit/test_b.cpp" in r.stderr and "not registered" in r.stderr, r.stderr
        assert "below floor" not in r.stderr

    def test_source_compiled_by_no_target_is_named(self, tmp_path):
        # Escape 2: CMakeLists re-pointed test_b's target at test_a.cpp. Binary, registration
        # and execution of a `test_b` all exist; tests/unit/test_b.cpp is compiled by nothing.
        root = make_tree(tmp_path, compiled={"test_a": "test_a", "test_b": "test_a"})
        r = run_unit(root)
        assert r.returncode != 0
        assert "tests/unit/test_b.cpp" in r.stderr and "compiled by no" in r.stderr, r.stderr

    def test_registered_but_not_executed_is_named(self, tmp_path):
        # Escape 3: DISABLED. ctest exits 0 ("Not Run (Disabled)"), the log block has no
        # EXECUTED line, and the floor is still cleared by test_a — which is the only binary
        # that runs here, so its count carries the floor alone, as in Escape 1.
        root = make_tree(tmp_path, disabled=("test_b",))
        r = run_unit(root)
        assert r.returncode != 0
        assert "tests/unit/test_b.cpp" in r.stderr and "did not run" in r.stderr, r.stderr

    def test_floor_and_set_check_fail_independently(self, tmp_path):
        # Below the floor with a consistent set: the floor message alone, and the set check
        # still reports its verified count (it ran; it passed).
        root = make_tree(tmp_path, executed=5)
        r = run_unit(root, floor_may_fire=True)   # the one scenario that is ABOUT the floor
        assert r.returncode != 0
        assert "below floor" in r.stderr and "tests/unit/" not in r.stderr, r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "2", r.stdout
        # Both broken: both messages, neither masks the other.
        root = make_tree(tmp_path / "both", registered=("test_a",), executed=5)
        r = run_unit(root, floor_may_fire=True)
        assert r.returncode != 0
        assert "below floor" in r.stderr and "tests/unit/test_b.cpp" in r.stderr, r.stderr

    def test_one_default_binary_clears_the_floor_on_its_own(self, tmp_path):
        # Red team @e6a104b finding 1: many scenarios below execute exactly ONE fake binary
        # (registered=/disabled=/binaries=, or a script that prints no countable line),
        # and their `assert r.returncode != 0` is satisfied by whichever gate fires. Once the
        # T032 raise put UNIT_TEST_FLOOR above the fixture default, the COUNT gate fired in all
        # of them and `returncode != 0` stopped witnessing that the SET gate FAILS THE STAGE —
        # demonstrated by the red team against a `|| true` mutant of stage_unit's gate line.
        # The general guard is test_fixture_counts_still_clear_the_floor; this is the
        # end-to-end half, through the real pipeline.sh in a one-source tree: a consistent tree
        # whose single binary prints the default count must pass, floor included.
        root = make_tree(tmp_path, sources=("test_a",))
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert "below floor" not in r.stderr, r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "1", r.stdout

    # --- PR #172 red team @7dbf9d8 --------------------------------------------------------

    def test_forged_ctest_framing_in_test_stdout_mints_nothing(self, tmp_path):
        # Finding 1: test_b is DISABLED; test_a prints the exact lines a LastTest.log parser
        # took as ctest's own framing for a test_b block. The record must be ctest's, not the
        # tests' stdout. (The red team's reproducer, verbatim in shape.)
        forge = (f'{EXECUTED_LINE}\n'
                 f'echo "2/2 Testing: forged"\n'
                 f'echo "Command: \\"$(dirname "$0")/test_b\\""\n'
                 f'echo "EXECUTED: 1"')
        root = make_tree(tmp_path, disabled=("test_b",), scripts={"test_a": forge})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "did not run" in r.stderr, r.stderr

    def test_registered_with_an_argument_is_refused(self, tmp_path):
        # Red team @7dbf9d8 finding 2 asked for arguments to be TOLERATED (the log's argv
        # quoting broke the match); red team @94f2462 finding 1 [HIGH] showed why they must
        # not be: `add_test(… test_x "[tag]")` runs a filtered subset, and a spec matching
        # nothing plus --allow-running-no-tests exits 0, status="run", `EXECUTED: 0` — twelve
        # of the real seventeen binaries fit inside the floor's slack at once. CMakeLists
        # registers `COMMAND ${name}` bare; anything else is not execution of the source.
        root = make_tree(tmp_path, args={"test_b": "[sometag]"})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "argument" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_executed_zero_is_not_execution(self, tmp_path):
        # The count-bearing half of the same finding: a run that reports `EXECUTED: 0` ran no
        # test case (the listener prints on testRunEnded regardless). Not execution.
        root = make_tree(tmp_path, scripts={"test_b": 'echo "EXECUTED: 0"'})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "EXECUTED: 0" in r.stderr, r.stderr

    def test_registration_of_a_same_named_binary_elsewhere_is_refused(self, tmp_path):
        # Red team @94f2462 finding 2 [MEDIUM]: registration was matched on the BASENAME of
        # command[0], so an add_test pointing at /somewhere/else/test_b vouched for the source
        # while the real build/native/test_b had no add_test at all — escape #1 of #133.
        root = make_tree(tmp_path, registered=("test_a",))
        decoy = tmp_path / "decoy" / "test_b"
        _executable(decoy, f"#!/usr/bin/env bash\n{EXECUTED_LINE}\n")
        with (root / "build/native/CTestTestfile.cmake").open("a") as f:
            f.write(f'add_test([=[decoy]=] "{decoy}")\n')
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "not this target's binary" in r.stderr, r.stderr

    def test_stale_record_does_not_survive_a_failed_ctest(self, tmp_path):
        # Red team @94f2462 finding 3 [LOW]: `rm -f` of the record was an unkilled mutant. A
        # CTestTestfile with a syntax error makes ctest exit 8 WITHOUT writing a record
        # (measured, CMake 3.22); the previous run's record must not still be there to vouch.
        root = make_tree(tmp_path)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        record = root / "build/native/Testing/junit.xml"
        assert record.exists()
        (root / "build/native/CTestTestfile.cmake").write_text('add_test([=[x]=] "/bin/true"\n')  # unclosed
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert not record.exists(), "the previous run's record survived a run in which ctest wrote none"
        # The broken registration also fails --snapshot; the missing record is checked before
        # any comparison, so an empty (well-formed) snapshot is enough to reach that line.
        stub = tmp_path / "pre-stub.json"
        stub.write_text(json.dumps({"sources": {}, "compile_commands": "", "objects": {}, "links": {}, "registered": [], "binaries": {}}))
        r = run_tool("--ctest", "--pre", str(stub), cwd=root)
        assert r.returncode != 0 and "no execution record" in r.stderr, r.stderr

    def test_non_utf8_test_output_is_tolerated(self, tmp_path):
        # Finding 3: the property tests push arbitrary bytes through the codecs; a CAPTURE of a
        # raw buffer or an ASan report puts non-UTF-8 in the output. Not the gate's business.
        root = make_tree(tmp_path, scripts={"test_a": f'printf "raw \\xff byte\\n"\n{EXECUTED_LINE}'})
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert "Traceback" not in r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "2", r.stdout

    def test_execution_record_older_than_a_binary_is_refused(self, tmp_path):
        # Finding 4: "this run's" record was asserted, not checked. A binary relinked AFTER the
        # run is not what the record executed; the tool must say so rather than vouch.
        root = make_tree(tmp_path)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        record = root / "build/native/Testing/junit.xml"
        assert record.exists(), "stage_unit must leave ctest's JUnit record in the build tree"
        later = record.stat().st_mtime + 60
        os.utime(root / "build/native/test_b", (later, later))
        r = run_tool("--ctest", "--pre", str(snapshot(root)), cwd=root)
        assert r.returncode != 0, r.stdout
        assert "tests/unit/test_b.cpp" in r.stderr and "predates" in r.stderr, r.stderr
        assert r.stderr.count("unit: tests/") == 1, r.stderr

    def test_compile_entry_whose_object_is_missing_is_named(self, tmp_path):
        # Held finding: the "object missing" branch was reached by no test (a mutant deleting
        # it survived). compile_commands.json names the object; it is not on disk.
        root = make_tree(tmp_path)
        (root / "build/native/CMakeFiles/test_b.dir/tests/unit/test_b.cpp.o").unlink()
        r = run_unit(root)
        assert r.returncode != 0
        assert "tests/unit/test_b.cpp" in r.stderr and "missing" in r.stderr, r.stderr

    def test_skipped_test_that_printed_its_count_did_not_run(self, tmp_path):
        # A SKIP_RETURN_CODE test prints EXECUTED: and then exits with the skip code: ctest is
        # green, the floor is cleared, the record says status="notrun" (measured, CMake 3.22).
        # The status is load-bearing on its own — a mutant ignoring it survived the other cases.
        root = make_tree(tmp_path, props={"test_b": "SKIP_RETURN_CODE 77"},
                         scripts={"test_b": f"{EXECUTED_LINE}\nexit 77"})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "did not run" in r.stderr, r.stderr

    def test_ran_without_an_executed_line_did_not_count(self, tmp_path):
        # The converse: status="run", exit 0, but no EXECUTED: line — a binary that is not the
        # Catch2 harness at all (or whose reporter was replaced). The line is load-bearing too.
        root = make_tree(tmp_path, scripts={"test_b": 'echo "hello"'})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "did not run" in r.stderr, r.stderr

    def test_chatty_test_output_keeps_its_execution_evidence(self, tmp_path):
        # Red team @3880d35: `ctest --output-junit` truncates a PASSING test's <system-out> at
        # --test-output-size-passed (default 1024 bytes), dropping the TAIL — and EXECUTED: is
        # the last line the listener prints. A binary that says 2 KB of anything on a green
        # run lost its evidence and was blamed as DISABLED/skipped. (`--test-output-truncation
        # head` is silently accepted and ignored by CMake 3.22 — measured; the size flag works.)
        chatty = 'printf "%s\\n" "' + "x" * 2000 + f'"\n{EXECUTED_LINE}'
        root = make_tree(tmp_path, scripts={"test_b": chatty})
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "2", r.stdout
        assert f"unit: executed {2 * DEFAULT_EXECUTED} check(s) (ctest path)" in r.stdout

    def test_truncated_record_is_named_as_truncated(self, tmp_path):
        # The same tree, but the record written by a ctest WITHOUT the size flag (an out-of-band
        # run): the tool must say the record is truncated, not "DISABLED, skipped".
        chatty = 'printf "%s\\n" "' + "x" * 2000 + f'"\n{EXECUTED_LINE}'
        root = make_tree(tmp_path, scripts={"test_b": chatty})
        build = root / "build/native"
        subprocess.run(["ctest", "--output-junit", "Testing/junit.xml"], cwd=build,
                       capture_output=True, text=True, timeout=300, check=True)
        r = run_tool("--ctest", "--pre", str(snapshot(root)), cwd=root)
        assert r.returncode != 0, r.stdout
        assert "tests/unit/test_b.cpp" in r.stderr and "truncated" in r.stderr, r.stderr
        assert "DISABLED" not in r.stderr, r.stderr

    def test_source_newer_than_its_object_is_refused(self, tmp_path):
        # Red team @ceab86f finding 3: freshness was binary-vs-record only. A source edited
        # after its object was built was still "compiled, registered, executed" — its current
        # contents never were. Named, like the record freshness: a control, not a guarantee.
        root = make_tree(tmp_path)
        assert run_unit(root).returncode == 0
        src = root / "tests/unit/test_b.cpp"
        src.write_text("// TEST_CASEs all deleted after the build\n")
        t = time.time() + 60
        os.utime(src, (t, t))
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "newer than its object" in r.stderr, r.stderr

    def test_object_newer_than_its_binary_is_refused(self, tmp_path):
        # Red team @6fbdebf finding 1 [MEDIUM]: the chain source -> object -> binary was
        # ordered in time at its first hop only. An object recompiled after the last link,
        # the link never rerun (interrupted or failed), passed: the binary ctest ran cannot
        # contain that object, and the bootstrap path already refuses the same tree (`-nt`).
        # Named like the two neighbouring freshness rules: an mtime comparison is a control,
        # not a guarantee.
        #
        # The tree is the header-rebuild shape (red team @17315ed finding 3): the SOURCE is
        # older than the binary — untouched — and only the object is newer (a header it
        # includes changed, so it was recompiled). A rule reading the source's mtime instead
        # of the object's (M-X) passes this tree; the previous shape (source edited too) let
        # both operands satisfy the predicate and could not tell them apart.
        root = make_tree(tmp_path)
        b = root / "build/native"
        t0 = time.time() - 1000
        os.utime(root / "tests/unit/test_a.cpp", (t0 - 300, t0 - 300))                # never edited
        os.utime(b / "test_a", (t0, t0))                                              # last link
        os.utime(b / "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o", (t0 + 200, t0 + 200))  # recompiled, not relinked
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_a.cpp" in r.stderr and "newer than" in r.stderr, r.stderr
        assert "test_a.cpp.o" in r.stderr and "build/native/test_a" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_link_line_newer_than_its_binary_is_refused(self, tmp_path):
        # Red team @17315ed finding 1 [MEDIUM]: the link line is what makes the object ->
        # binary hop mean anything (3713ab0), and it was compared only against the pre-run
        # snapshot — never placed in time against the binary. A link line regenerated AFTER
        # the last link (cmake re-run with a changed source list, the relink never performed)
        # names an object the binary cannot contain, and that object, being older than the
        # binary, does not trip the object rule. Same reachability as the object case: an
        # interrupted build, then `./pipeline.sh unit` alone. Named in the shape of its three
        # neighbours; a control, not a guarantee.
        root = make_tree(tmp_path)
        b = root / "build/native"
        t0 = time.time() - 1000
        os.utime(root / "tests/unit/test_a.cpp", (t0 - 200, t0 - 200))
        os.utime(b / "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o", (t0 - 100, t0 - 100))
        os.utime(b / "test_a", (t0, t0))                                              # last link
        os.utime(b / "CMakeFiles/test_a.dir/link.txt", (t0 + 100, t0 + 100))          # regenerated after it
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_a.cpp" in r.stderr and "newer than" in r.stderr, r.stderr
        assert "link.txt" in r.stderr and "build/native/test_a" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_link_line_that_produces_another_binary_is_refused(self, tmp_path):
        # Red team @17315ed finding 2 [LOW]: "the object is on target test_a's link line" said
        # nothing about what that line PRODUCES. A line whose `-o` is some other file is not
        # evidence about build/native/test_a, whatever objects it names. cmake never writes
        # such a line and a mid-run rewrite is caught by the snapshot — a control gap in a rule
        # this PR introduced, closed because the `-o` token is already parsed.
        root = make_tree(tmp_path)
        b = root / "build/native"
        obj = "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o"
        (b / "CMakeFiles/test_a.dir/link.txt").write_text(f"/usr/bin/c++ -g {obj} -o some_other_binary \n")
        os.utime(b / "test_a")                                                        # the binary is the newest file
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_a.cpp" in r.stderr and "some_other_binary" in r.stderr, r.stderr
        assert "build/native/test_a" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_link_line_naming_no_output_fails_closed(self, tmp_path):
        # The `-o` rule's other branch: a link line with no `-o` at all produces nothing this
        # tool can name, so it is refused by name rather than assumed to produce the target.
        root = make_tree(tmp_path)
        b = root / "build/native"
        obj = "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o"
        (b / "CMakeFiles/test_a.dir/link.txt").write_text(f"/usr/bin/c++ -g {obj} \n")
        os.utime(b / "test_a")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_a.cpp" in r.stderr and "link.txt" in r.stderr, r.stderr
        assert "no -o" in r.stderr or "no output" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_compile_entry_crediting_another_sources_object_is_refused(self, tmp_path):
        # Red team @4012926 finding 1 [MEDIUM] (review @4012926 finding 1): every rule after
        # `hits[0]` is about the entry's OBJECT — exists, on the link line, in the binary that
        # ran — and none asks whether it is THIS source's object. So an entry crediting test_b.cpp
        # to test_a's real, linked object walks through the whole chain honestly, and test_b.cpp
        # (no target, no object, no binary, no add_test — #133's escape 2 exactly) is "verified".
        # The stub-object fix at 8b0e4f4 refused a stub; this names a real one. cmake derives the
        # object's path from the source's (CMakeFiles/<target>.dir/<source rel path>.o), so the
        # entry must name that path and no other.
        root = make_tree(tmp_path, compiled={"test_a": "test_a"}, registered=("test_a",), binaries=("test_a",))
        b = root / "build/native"
        obj = "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o"                      # test_a's REAL object
        src = root / "tests/unit/test_b.cpp"
        cc = b / "compile_commands.json"
        entries = json.loads(cc.read_text())
        entries.append({"directory": str(b), "command": f"/usr/bin/c++ -std=gnu++17 -o {obj} -c {src}", "file": str(src)})
        cc.write_text(json.dumps(entries, indent=2))
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "not this source's object" in r.stderr, r.stderr
        assert "tests/unit/test_b.cpp.o" in r.stderr, r.stderr                    # names what cmake would have written
        assert "verified" not in r.stdout, r.stdout

    def test_object_that_is_a_symlink_to_another_object_is_refused(self, tmp_path):
        # Red team @4012926 finding 2 [LOW]: exists(), identity() and the link-line membership
        # all reason about the object's PATH; a symlink at test_b's object path reaching test_a's
        # object passes all three, though the bytes linked into test_b are test_a's compilation.
        # The binary and the source already have this rule; the object is the last link in the
        # chain without one.
        root = make_tree(tmp_path)
        b = root / "build/native"
        a = b / "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o"
        o = b / "CMakeFiles/test_b.dir/tests/unit/test_b.cpp.o"
        o.unlink()
        o.symlink_to(a)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "test_b.cpp.o" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_object_hard_linked_to_another_object_is_refused(self, tmp_path):
        # Same finding, hard link: nothing to resolve, so the object must be the one plain file
        # the compiler wrote — a second name for it (st_nlink > 1) means the bytes are shared
        # with something this tool cannot name. No ccache/hard-link mode is used anywhere in
        # this repo's builds (grep of the workflows, presets and scripts), so a real tree's
        # objects have one name each; a control on that fact.
        root = make_tree(tmp_path)
        b = root / "build/native"
        a = b / "CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o"
        o = b / "CMakeFiles/test_b.dir/tests/unit/test_b.cpp.o"
        o.unlink()
        os.link(a, o)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "hard link" in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_source_in_a_subdirectory_is_checked(self, tmp_path):
        # Finding 4: a non-recursive glob made tests/unit/link/test_lost.cpp invisible — the
        # forgotten-CMakeLists-line escape, one directory down. The walk is recursive now.
        root = make_tree(tmp_path)
        lost = root / "tests/unit/link/test_lost.cpp"
        lost.parent.mkdir(parents=True)
        lost.write_text("// never built, never registered, never run\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/link/test_lost.cpp" in r.stderr and "compiled by no target" in r.stderr, r.stderr

    def test_symlinked_binary_does_not_inherit_anothers_registration(self, tmp_path):
        # Finding 5: keying both sides on realpath() let an UNREGISTERED test_b, whose binary
        # is a symlink to test_a, inherit test_a's registration and execution. The target's own
        # binary is compared by absolute path (no symlink resolution); realpath is only for the
        # decoy message.
        root = make_tree(tmp_path, registered=("test_a",))
        build = root / "build/native"
        (build / "test_b").unlink()
        (build / "test_b").symlink_to(build / "test_a")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "not registered" in r.stderr, r.stderr

    def test_two_registrations_reaching_one_file_are_refused(self, tmp_path):
        # Red team @3dde163 finding 3 [LOW]: the exact-path rule held only when the add_test
        # named the OTHER path. Register build/test_b by its own path while it is a symlink to
        # test_a's binary: both registrations pass the path comparison and test_a's single run
        # vouches for test_b's object, which is in no binary that ran. One file cannot be two
        # targets' binaries: both sources are named.
        root = make_tree(tmp_path)
        build = root / "build/native"
        (build / "test_b").unlink()
        (build / "test_b").symlink_to(build / "test_a")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "tests/unit/test_a.cpp" in r.stderr, r.stderr
        assert "also registered" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_hard_linked_binary_under_two_registrations_is_refused(self, tmp_path):
        # Same rule, hard link: no symlink to resolve, so the file identity (st_dev, st_ino)
        # is what the comparison must use — a realpath comparison passes this tree (mutant
        # M22 at round 5 survived until this test).
        root = make_tree(tmp_path)
        build = root / "build/native"
        (build / "test_b").unlink()
        os.link(build / "test_a", build / "test_b")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "also registered" in r.stderr, r.stderr

    def test_one_binary_registered_twice_by_its_own_path_is_refused(self, tmp_path):
        # Red team @2f40596, lead (a): the one-file-one-registration rule compared distinct
        # paths (links), so the SAME path registered twice — here a second, filtered
        # registration of test_a — was accepted on its first registration alone and the
        # no-argument rule was never applied to the second. One file, one registration,
        # whichever way it is spelled.
        root = make_tree(tmp_path)
        build = root / "build/native"
        (build / "CTestTestfile.cmake").write_text(
            f'add_test([=[test_a]=] "{build / "test_a"}")\n'
            f'add_test([=[test_a_tagged]=] "{build / "test_a"}" "[tag]")\n'
            f'add_test([=[test_b]=] "{build / "test_b"}")\n')
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_a.cpp" in r.stderr and "registered more than once" in r.stderr, r.stderr
        assert "test_a_tagged" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_two_registrations_under_one_name_are_refused(self, tmp_path):
        # Red team @aed9693 [MEDIUM]: registration is keyed by binary, execution by ctest test
        # NAME, and nothing tied a name to one binary — so test_a's testcase `dup` vouched for
        # test_b, which printed nothing. Real CMake produces this shape from add_subdirectory
        # + a shared runtime dir (measured by the red team). One name, one registration: both
        # sources are named.
        root = make_tree(tmp_path, scripts={"test_b": "echo nothing-ran; exit 0"})
        build = root / "build/native"
        (build / "CTestTestfile.cmake").write_text(
            f'add_test([=[dup]=] "{build / "test_a"}")\nadd_test([=[dup]=] "{build / "test_b"}")\n')
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "tests/unit/test_a.cpp" in r.stderr, r.stderr
        assert "one name" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_registration_rewritten_during_the_run_is_refused(self, tmp_path):
        # Same finding, reproducer 2: `ctest --show-only` runs AFTER the tests, so a test that
        # rewrites CTestTestfile.cmake chooses the registration set the tool checks. The run's
        # record names every test ctest saw; a registration set that differs from it is not
        # the set that ran, and is refused as such.
        root = make_tree(tmp_path, disabled=("test_b",))
        build = root / "build/native"
        rewrite = (f'cat > "{build}/CTestTestfile.cmake" <<EOF\n'
                   f'add_test([=[test_a]=] "{build}/test_a")\nadd_test([=[test_a]=] "{build}/test_b")\nEOF\n'
                   f'{EXECUTED_LINE}')
        _executable(build / "test_a", f"#!/usr/bin/env bash\n{rewrite}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "registration set" in r.stderr and "record" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_compile_evidence_written_during_the_run_is_refused(self, tmp_path):
        # Red team @f8bce32 [MEDIUM]: the registration set and the record were pinned to the
        # run, but compile_commands.json and the objects were read AFTER the tests with no
        # snapshot — so a test that wrote an entry and an object for an uncompiled, unbuilt,
        # unregistered source while it ran made #133 escape 2 green (the forged object is
        # older than the record and newer than the source, so both freshness rules held).
        # The artefacts are fingerprinted before ctest and must be found unchanged after it.
        root = make_tree(tmp_path, compiled={"test_a": "test_a"}, registered=("test_a",), binaries=("test_a",))
        build = root / "build/native"
        cc, obj = build / "compile_commands.json", "CMakeFiles/test_a.dir/tests/unit/test_b.cpp.o"
        src_b = root / "tests/unit/test_b.cpp"
        forged = json.loads(cc.read_text()) + [{
            "directory": str(build),
            "command": f"/usr/bin/c++ -std=gnu++17 -o {obj} -c {src_b}",
            "file": str(src_b)}]
        (build / "forged_cc.json").write_text(json.dumps(forged, indent=2))
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'mkdir -p "{build}/CMakeFiles/test_a.dir/tests/unit"\n'
                    f'printf "\\x7fELF" > "{build}/{obj}"\n'
                    f'cp "{build}/forged_cc.json" "{cc}"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "compile_commands.json changed during the ctest run" in r.stderr, r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "before the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_registration_rewritten_keeping_the_name_set_is_refused(self, tmp_path):
        # The residual the f8bce32 body stated rather than closed: a rewrite that keeps the
        # record's name set was not detected (it could re-attribute runs, not mint them). The
        # registration set — names, binaries, arguments — is now snapshotted before ctest and
        # must be identical afterwards, so swapping two binaries between two names (both ran,
        # both counted) is refused as a change during the run.
        root = make_tree(tmp_path)
        build = root / "build/native"
        swap = (f'cat > "{build}/CTestTestfile.cmake" <<EOF\n'
                f'add_test([=[test_a]=] "{build}/test_b")\nadd_test([=[test_b]=] "{build}/test_a")\nEOF\n'
                f"{EXECUTED_LINE}")
        _executable(build / "test_a", f"#!/usr/bin/env bash\n{swap}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "registration set changed during the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_binary_rewritten_during_the_run_is_refused(self, tmp_path):
        # Third leg of the same class: the record-mtime rule catches a binary rebuilt AFTER
        # the run, not one overwritten by an earlier test DURING it (older than the record,
        # so the rule holds — and the file that ran is not the file the build produced).
        # ctest runs the registrations serially, in order: test_a rewrites test_b in place —
        # same inode, same size (the original is padded to the rewrite's length), mtime put
        # back with `touch -r` — then test_b runs as the rewrite. Only ctime tells, which
        # utime cannot set: that is the leg of the fingerprint this scenario relies on.
        root = make_tree(tmp_path, scripts={"test_b": ZERO_LINE_PADDED})
        build = root / "build/native"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'cp -p "{build}/test_b" "{build}/test_b.ref"\n'
                    f"printf '#!/usr/bin/env bash\\n{EXECUTED_LINE}\\n' > \"{build}/test_b\"\n"
                    f'touch -r "{build}/test_b.ref" "{build}/test_b"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "changed during the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_object_rewritten_during_the_run_is_refused(self, tmp_path):
        # The object leg of the same fingerprint (added to kill mutant M31, which no other
        # scenario reached): an object that exists before the run but is rewritten during it
        # is not the object the binary was linked from, and is refused as changed.
        root = make_tree(tmp_path)
        build = root / "build/native"
        obj = build / "CMakeFiles/test_b.dir/tests/unit/test_b.cpp.o"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'printf "\\x7fELF-rewritten" > "{obj}"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "changed during the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_record_carrying_a_name_twice_is_refused(self, tmp_path):
        # Red team @f8bce32 [LOW]: the "recorded more than once" clause had no killing test.
        # One registration cannot yield two <testcase>s of one name (the tests cannot write
        # XML structure), so such a record is not this registration set's run. Driven
        # directly: the stage's own ctest would never write it.
        root = make_tree(tmp_path, sources=("test_a",))
        build = root / "build/native"
        pre = snapshot(root)
        case = (f'<testcase name="test_a" status="run"><system-out>EXECUTED: {DEFAULT_EXECUTED}\n'
                f'</system-out></testcase>')
        (build / "Testing").mkdir(exist_ok=True)   # `ctest --show-only` (the snapshot) may have made it
        (build / "Testing/junit.xml").write_text(f"<testsuite>{case}{case}</testsuite>\n")
        r = run_tool("--ctest", "--pre", str(pre), cwd=root)
        assert r.returncode != 0, r.stdout
        assert "recorded more than once" in r.stderr and "test_a" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_registration_that_is_a_superset_of_the_record_is_named_as_such(self, tmp_path):
        # Same finding: with strict equality relaxed to "record ⊆ registration", test_b would
        # still fail — but only as "did not run", the wrong diagnosis. A registration ctest
        # never saw is a registration-set/record mismatch and is named as one (the per-source
        # line follows; the mismatch line is what the relaxed clause loses).
        root = make_tree(tmp_path)
        build = root / "build/native"
        pre = snapshot(root)
        (build / "Testing").mkdir(exist_ok=True)   # `ctest --show-only` (the snapshot) may have made it
        (build / "Testing/junit.xml").write_text(
            f'<testsuite><testcase name="test_a" status="run"><system-out>EXECUTED: {DEFAULT_EXECUTED}\n'
            f'</system-out></testcase></testsuite>\n')
        r = run_tool("--ctest", "--pre", str(pre), cwd=root)
        assert r.returncode != 0, r.stdout
        assert "registration set differs from the run's record" in r.stderr, r.stderr
        assert "registered but not in" in r.stderr and "['test_b']" in r.stderr, r.stderr

    def test_source_deleted_during_the_run_is_refused(self, tmp_path):
        # Red team @2f40596 [MEDIUM], reproducer A verbatim: the snapshot fingerprinted the
        # artefacts but not the SOURCE SET, and the check walks sources() AFTER ctest — so a
        # built-but-never-registered source (escape 1, the one this gate exists for) is
        # verified away by any test that deletes the file while running. The source list is
        # now part of the snapshot; a tree that lost (or gained) a source is refused up front.
        root = make_tree(tmp_path, registered=("test_a",))   # test_b: compiled + built, NOT registered
        build = root / "build/native"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'rm -f "{root}/tests/unit/test_b.cpp"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "source set changed during the ctest run" in r.stderr, r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_source_rewritten_during_the_run_is_refused(self, tmp_path):
        # The same fingerprint on the sources themselves: a source rewritten in place mid-run
        # (same 15 bytes, mtime put back with `touch -r`, as in the binary scenario) is not
        # the source the object was built from. The source-newer-than-object rule cannot see
        # it; ctime can.
        root = make_tree(tmp_path)
        build = root / "build/native"
        src = root / "tests/unit/test_b.cpp"     # make_tree wrote `// stub test_b\n`
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'cp -p "{src}" "{src}.ref"\n'
                    f"printf '// stub tost_b\\n' > \"{src}\"\n"
                    f'touch -r "{src}.ref" "{src}"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "source changed during the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_second_compile_entry_crediting_another_target_is_refused(self, tmp_path):
        # Red team @8b0e4f4 [MEDIUM], reproducer verbatim: compiled_targets() kept only the
        # LAST compile_commands.json entry per source, so one extra entry crediting test_b.cpp
        # to test_a (registered, executing) turned escape 1 green — and the verdict depended on
        # entry order, which nothing controls. One source, one compile entry: a source with
        # entries under two targets is refused naming both, whichever comes last.
        for first in (False, True):
            root = make_tree(tmp_path / str(first), registered=("test_a",))
            extra_entry(root, "test_b", "test_a", first=first)
            r = run_unit(root)
            assert r.returncode != 0, r.stdout + r.stderr
            assert "tests/unit/test_b.cpp" in r.stderr and "more than one target" in r.stderr, r.stderr
            assert "test_a" in r.stderr and "test_b" in r.stderr, r.stderr
            assert "verified" not in r.stdout

    def test_disabled_target_with_a_second_compile_entry_is_refused(self, tmp_path):
        # The same extra entry over escape 3 (registered but DISABLED).
        root = make_tree(tmp_path, disabled=("test_b",))
        extra_entry(root, "test_b", "test_a")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "more than one target" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_compile_entry_whose_object_was_never_linked_is_refused(self, tmp_path):
        # The same extra entry over escape 2 with the honest entry ABSENT: test_b.cpp's only
        # entry credits it to test_a, so by the compilation database it is a second source of
        # test_a's binary. The link line (CMakeFiles/test_a.dir/link.txt, a build artefact)
        # says which objects that binary was linked from, and this one is not on it.
        root = make_tree(tmp_path, compiled={"test_a": "test_a"})
        extra_entry(root, "test_b", "test_a")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "link line" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_missing_link_line_fails_closed(self, tmp_path):
        # No link.txt for a target (another generator, or deleted): the linked-from check
        # cannot be made, so the source is named rather than assumed linked.
        root = make_tree(tmp_path)
        (root / "build/native/CMakeFiles/test_b.dir/link.txt").unlink()
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "link.txt" in r.stderr, r.stderr

    def test_link_line_rewritten_during_the_run_is_refused(self, tmp_path):
        # The link line joins the snapshot: a test that rewrites it mid-run (here: to name an
        # object it was not linked from) is refused like any other artefact written during
        # the run.
        root = make_tree(tmp_path, compiled={"test_a": "test_a"})
        extra_entry(root, "test_b", "test_a")
        build = root / "build/native"
        link = build / "CMakeFiles/test_a.dir/link.txt"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f"printf '/usr/bin/c++ -g CMakeFiles/test_a.dir/tests/unit/test_a.cpp.o "
                    f"CMakeFiles/test_a.dir/tests/unit/test_b.cpp.o -o test_a\\n' > \"{link}\"\n"
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "changed during the ctest run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_link_line_through_a_response_file_is_read(self, tmp_path):
        # Positive: a link line that names its objects through an @response file (CMake's
        # long-command shape) is read through it — else a real tree built that way would be
        # refused wholesale, and the rsp path of linked_objects() would be untested code.
        root = make_tree(tmp_path)
        build = root / "build/native"
        (build / "CMakeFiles/test_b.dir/objects1.rsp").write_text("CMakeFiles/test_b.dir/tests/unit/test_b.cpp.o\n")
        (build / "CMakeFiles/test_b.dir/link.txt").write_text("/usr/bin/c++ -g @CMakeFiles/test_b.dir/objects1.rsp -o test_b\n")
        os.utime(build / "test_b")   # the binary is linked AFTER its link line, as in a real build (@17315ed rule)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert VERIFIED.search(r.stdout).group(1) == "2", r.stdout

    def test_symlinked_directory_under_the_source_dirs_is_refused(self, tmp_path):
        # Red team @8b0e4f4 [LOW]: rglob (Python 3.12) and `find` without -L do not descend a
        # symlinked directory, so tests/unit/sub/test_c.cpp was outside the set on both paths
        # and never named — while the docstring claimed "ANY depth". The set is plain files
        # and directories: a symlink anywhere under tests/unit or tests/property is refused
        # by name, so what the walk reaches is the whole set by construction.
        root = make_tree(tmp_path)
        hidden = root / "hidden"
        hidden.mkdir()
        (hidden / "test_c.cpp").write_text("// never built, never registered, never run\n")
        (root / "tests/unit/sub").symlink_to(Path("../../hidden"), target_is_directory=True)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/sub" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_symlinked_source_dir_itself_is_refused(self, tmp_path):
        # The top of the walk: os.walk FOLLOWS a symlink handed to it as the root (only nested
        # links are left alone), so `tests/property -> ../hidden` was walked as if it were the
        # directory — found while closing @3713ab0 finding 1. The bootstrap path's `find -P`
        # lists the starting point itself as type l. Refused by name on both.
        root = make_tree(tmp_path)
        hidden = root / "hidden"
        hidden.mkdir()
        (hidden / "test_c.cpp").write_text("// reached only through the link\n")
        (root / "tests/property").symlink_to(Path("../hidden"), target_is_directory=True)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/property" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_unreadable_directory_under_the_source_dirs_is_refused(self, tmp_path):
        # Red team @3713ab0 [MEDIUM]: os.walk without onerror= swallows the OSError scandir
        # raises for a directory it cannot read, so tests/unit/deep/test_c.cpp was outside the
        # set on the ctest path — before AND after the run, so the source-set comparison did
        # not fire either — and the stage printed `verified 2` over a tree of three sources.
        # A directory the walk cannot enter is refused by name, like a symlink: the walked set
        # is the whole tree only if every directory in it was walked.
        _need(os.geteuid() != 0, "root reads a mode-000 directory; the scenario needs an unprivileged uid")
        root = make_tree(tmp_path)
        deep = root / "tests/unit/deep"
        deep.mkdir()
        (deep / "test_c.cpp").write_text("// never built, never registered, never run\n")
        os.chmod(deep, 0o000)
        try:
            r = run_unit(root)
        finally:
            os.chmod(deep, 0o700)   # owner only: enough for tmp_path's cleanup (CodeQL py/overly-permissive-file)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "unit: tests/unit/deep" in r.stderr and "could not be read" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_unsearchable_but_readable_directory_is_refused(self, tmp_path):
        # Red team @4b78242 [LOW]: mode 0o400 — scandir() succeeds (readable), so os.walk's
        # onerror= never fires, and the walk then lstat()s the entries it listed, which
        # needs x on the parent: an uncaught PermissionError traceback out of the snapshot,
        # not the by-name refusal the mode-000 case gets and the docs promise. The bootstrap
        # path already named it (`! -executable`). A directory the walk cannot ENTER is
        # named whether or not it can be LISTED.
        _need(os.geteuid() != 0, "root enters a mode-400 directory; the scenario needs an unprivileged uid")
        root = make_tree(tmp_path)
        deep = root / "tests/unit/deep"
        deep.mkdir()
        (deep / "test_c.cpp").write_text("// never built, never registered, never run\n")
        os.chmod(deep, 0o400)
        try:
            r = run_unit(root)
        finally:
            os.chmod(deep, 0o700)   # owner only (CodeQL py/overly-permissive-file)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "Traceback" not in r.stderr, r.stderr
        # The DIRECTORY is named (`deep:`), not the entry the lstat tripped over (`deep/test_c.cpp`)
        assert "unit: tests/unit/deep:" in r.stderr and "could not be read" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_executed_line_must_stand_alone(self, tmp_path):
        # Red team @3713ab0 [LOW]: EXECUTED_RE is anchored at both ends (^EXECUTED: (\d+)$) and
        # no scenario failed with either anchor dropped. A line that merely CONTAINS the marker
        # is not the run's own count: a trailing ` (cached)` kills the trailing anchor (the red
        # team's mutant), a leading `note: ` the leading one (`^` dropped AND match -> search;
        # either alone still anchors at the line start, so it is one mutant).
        # What clears the floor here is NOT what clears the tool (red team @b05da68 [LOW],
        # which caught this comment claiming otherwise): stage_unit's ctest-path sum greps
        # UNANCHORED (pipeline.sh:273, `grep -o 'EXECUTED: [0-9]\+'`), so it credits the
        # contaminated line as well as test_a's — the floor is cleared twice over, asserted
        # below as 2 * DEFAULT_EXECUTED so a change to either path shows up here. The SET
        # gate is the one that refuses it: check_test_set.py's EXECUTED_RE is anchored, does
        # not credit the line, and names test_b as not run. That anchored/unanchored split is
        # the subject of this scenario; do not restate the tool's property as the floor's.
        for sub, line in (("tail", f'echo "EXECUTED: {DEFAULT_EXECUTED} (from the previous run, cached)"'),
                          ("head", f'echo "note: EXECUTED: {DEFAULT_EXECUTED}"')):
            (tmp_path / sub).mkdir()
            root = make_tree(tmp_path / sub, scripts={"test_b": line})
            r = run_unit(root)
            assert r.returncode != 0, sub + "\n" + r.stdout + r.stderr
            assert "tests/unit/test_b.cpp" in r.stderr and "did not run" in r.stderr, sub + "\n" + r.stderr
            assert "verified" not in r.stdout, sub
            # The unanchored floor sum counted the contaminated line too (see above).
            assert f"unit: executed {2 * DEFAULT_EXECUTED} check(s) (ctest path)" in r.stdout, sub + "\n" + r.stdout

    def test_symlinked_source_is_refused(self, tmp_path):
        # The file case of the same rule (supersedes the @2f40596 lead-b statement that a
        # symlinked source is verified by the file it resolves to): a link is not a source.
        root = make_tree(tmp_path)
        (root / "tests/unit/test_c.cpp").symlink_to(Path("test_a.cpp"))
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_c.cpp" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_missing_record_is_a_named_failure(self, tmp_path):
        # stage_unit deletes the record before ctest; if ctest then writes none, the tool must
        # say so by name rather than fall over in the XML parser.
        root = make_tree(tmp_path)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        (root / "build/native/Testing/junit.xml").unlink()
        r = run_tool("--ctest", "--pre", str(snapshot(root)), cwd=root)
        assert r.returncode != 0, r.stdout
        assert "no execution record" in r.stderr and "Traceback" not in r.stderr, r.stderr

    def test_no_sources_is_a_failure_not_a_vacuous_pass(self, tmp_path):
        # Finding 5 / review MEDIUM: `verified 0 test binaries`, exit 0 is a dead gate with a
        # green line. An empty source set is the loudest possible escape.
        root = make_tree(tmp_path)
        empty = tmp_path / "empty"
        (empty / "tests" / "unit").mkdir(parents=True)
        pre = snapshot(empty, root / "build/native")
        r = run_tool("--ctest", "--pre", str(pre), "--root", str(empty), "--build", str(root / "build/native"))
        assert r.returncode != 0, r.stdout
        assert "no test sources" in r.stderr, r.stderr
        assert "verified" not in r.stdout


# --- bootstrap path: one binary per source, every one runs --------------------------------

class TestBootstrapPath:
    def test_consistent_tree_is_verified(self, tmp_path):
        root = make_tree(tmp_path, ctest=False)
        r = run_unit(root)
        assert r.returncode == 0, r.stdout + r.stderr
        assert "unit: verified 2 test binaries (built and executed; bootstrap path)" in r.stdout
        assert f"unit: executed {2 * DEFAULT_EXECUTED} check(s) (bootstrap path)" in r.stdout

    def test_source_without_a_binary_is_named(self, tmp_path):
        # Before #133 the loop walked build/native/test_* — a source whose binary was never
        # built was simply absent from the walk. Now the loop walks the SOURCES.
        root = make_tree(tmp_path, ctest=False, binaries=("test_a",))
        r = run_unit(root)
        assert r.returncode != 0
        assert "tests/unit/test_b.cpp" in r.stderr and "no binary" in r.stderr, r.stderr

    def test_executed_zero_is_refused_here_too(self, tmp_path):
        # Red team @ceab86f finding 1 [MEDIUM]: the bootstrap path printed "built and
        # executed" for a binary that ran and executed NOTHING — the escape the ctest path
        # refuses by name. Same predicate on both paths now: EXECUTED: n with n > 0.
        root = make_tree(tmp_path, ctest=False, scripts={"test_b": 'echo "EXECUTED: 0"'})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "EXECUTED: 0" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_no_executed_line_is_refused_here_too(self, tmp_path):
        # The red team's standalone reproducer: a stub that prints anything but a count.
        root = make_tree(tmp_path, ctest=False, scripts={"test_b": 'echo "hello, I ran nothing"'})
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "no EXECUTED line" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_source_in_a_subdirectory_is_named_here_too(self, tmp_path):
        # Finding 4's bootstrap half: stage_build compiles the flat list, so a nested source
        # has no binary — and the walk must reach it to say so.
        root = make_tree(tmp_path, ctest=False)
        lost = root / "tests/unit/link/test_lost.cpp"
        lost.parent.mkdir(parents=True)
        lost.write_text("// never built\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/link/test_lost.cpp" in r.stderr and "no binary" in r.stderr, r.stderr

    def test_same_basename_twice_is_refused(self, tmp_path):
        # Red team @3dde163 finding 1 [MEDIUM]: the walk maps a source to $BIN/<basename>, so
        # tests/unit/link/test_a.cpp and tests/unit/test_a.cpp share ONE binary — the build
        # clobbers one with the other, the walk runs the survivor twice, reports "verified 2"
        # and adds its count to the floor twice. The bootstrap path has one binary per
        # basename by construction, so two sources with one basename must be named, not merged.
        root = make_tree(tmp_path, ctest=False)
        twin = root / "tests/unit/link/test_a.cpp"
        twin.parent.mkdir(parents=True)
        twin.write_text("// same basename as tests/unit/test_a.cpp\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/link/test_a.cpp" in r.stderr and "tests/unit/test_a.cpp" in r.stderr, r.stderr
        assert "same basename" in r.stderr, r.stderr
        assert "verified" not in r.stdout and f"executed {3 * DEFAULT_EXECUTED}" not in r.stdout, r.stdout

    def test_same_basename_twice_is_refused_despite_a_quoted_sibling(self, tmp_path):
        # Red team @6fbdebf finding 2 [LOW]: unit_sources_unique() fed the sorted source list
        # through `xargs -rn1 basename`; xargs treats an unmatched quote as syntax, printed an
        # error and STOPPED, dropping every later line — and its exit status vanished inside
        # `$(...)`. A source named test_a'q.cpp, sorting before a colliding pair, voided the
        # check for that pair: the clobbering binary was run twice, counted twice, exit 0. The
        # same tree without the quoted sibling is test_same_basename_twice_is_refused.
        root = make_tree(tmp_path, ctest=False)
        twin = root / "tests/unit/sub/test_z.cpp"
        twin.parent.mkdir(parents=True)
        twin.write_text("// same basename as tests/unit/test_z.cpp\n")
        (root / "tests/unit/test_z.cpp").write_text("// stub\n")
        _executable(root / "build/native/test_z", f"#!/usr/bin/env bash\n{EXECUTED_LINE}\n")
        quoted = "test_a'q"
        (root / "tests/unit" / f"{quoted}.cpp").write_text("// an unmatched quote in the name\n")
        _executable(root / "build/native" / quoted, f"#!/usr/bin/env bash\n{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/sub/test_z.cpp" in r.stderr and "tests/unit/test_z.cpp" in r.stderr, r.stderr
        assert "same basename" in r.stderr, r.stderr
        assert "xargs" not in r.stderr, r.stderr
        assert "verified" not in r.stdout, r.stdout

    def test_source_newer_than_its_binary_is_refused_here_too(self, tmp_path):
        # Finding 2 [LOW]: the freshness comparison landed on the ctest path only; a binary
        # from an earlier build vouched for a source edited since. Same kind of message here,
        # same label: an mtime comparison is a control, not a guarantee.
        root = make_tree(tmp_path, ctest=False)
        assert run_unit(root).returncode == 0
        src = root / "tests/unit/test_b.cpp"
        src.write_text("// every TEST_CASE deleted after the build\n")
        t = time.time() + 60
        os.utime(src, (t, t))
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "newer than its binary" in r.stderr, r.stderr

    def test_binary_forged_by_an_earlier_test_is_refused(self, tmp_path):
        # Red team @2f40596 [LOW], reproducer E verbatim: the bootstrap walk gathered each
        # source's evidence INSIDE the loop that runs the binaries, so source n+1's binary was
        # looked for after source n's binary had run arbitrary code — an earlier test could
        # mint a later source's binary. Now every source's binary is required (and
        # fingerprinted) BEFORE any binary runs: test_b's absence is named up front.
        root = make_tree(tmp_path, ctest=False, compiled={"test_a": "test_a"}, binaries=("test_a",))
        build = root / "build/native"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'printf "#!/usr/bin/env bash\\necho \\"EXECUTED: {DEFAULT_EXECUTED}\\"\\n" > "{build}/test_b"\n'
                    f'chmod +x "{build}/test_b"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "no binary" in r.stderr, r.stderr
        assert "verified" not in r.stdout and f"executed {2 * DEFAULT_EXECUTED}" not in r.stdout, r.stdout

    def test_binary_rewritten_during_the_run_is_refused_here_too(self, tmp_path):
        # The other half of the same finding: a binary that EXISTS before the run but is
        # overwritten by an earlier test (in place, size and mtime put back) is not the file
        # stage_build produced; the pre-run fingerprint (dev, ino, size, mtime, ctime) refuses
        # it after the run, as the ctest path's does.
        root = make_tree(tmp_path, ctest=False, scripts={"test_b": ZERO_LINE_PADDED})
        build = root / "build/native"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'cp -p "{build}/test_b" "{build}/test_b.ref"\n'
                    f"printf '#!/usr/bin/env bash\\n{EXECUTED_LINE}\\n' > \"{build}/test_b\"\n"
                    f'touch -r "{build}/test_b.ref" "{build}/test_b"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/test_b.cpp" in r.stderr and "changed during the run" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_source_deleted_during_the_run_is_refused_here_too(self, tmp_path):
        # Finding 1's bootstrap half. The red team found it held only because unit_sources()
        # had been consumed before the first binary ran — timing, not construction. The source
        # list is now taken once before the run and compared after it.
        root = make_tree(tmp_path, ctest=False)
        build = root / "build/native"
        _executable(build / "test_a", "#!/usr/bin/env bash\n"
                    f'rm -f "{root}/tests/unit/test_b.cpp"\n'
                    f"{EXECUTED_LINE}\n")
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "source set changed during the run" in r.stderr and "tests/unit/test_b.cpp" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_symlinked_directory_is_refused_here_too(self, tmp_path):
        # Finding 2 (@8b0e4f4) on the bootstrap path: `find` without -L did not descend
        # tests/unit/sub either.
        root = make_tree(tmp_path, ctest=False)
        hidden = root / "hidden"
        hidden.mkdir()
        (hidden / "test_c.cpp").write_text("// never built\n")
        (root / "tests/unit/sub").symlink_to(Path("../../hidden"), target_is_directory=True)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/unit/sub" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_symlinked_source_dir_itself_is_refused_here_too(self, tmp_path):
        root = make_tree(tmp_path, ctest=False)
        hidden = root / "hidden"
        hidden.mkdir()
        (hidden / "test_c.cpp").write_text("// reached only through the link\n")
        (root / "tests/property").symlink_to(Path("../hidden"), target_is_directory=True)
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "tests/property" in r.stderr and "symlink" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_unreadable_directory_is_refused_here_too(self, tmp_path):
        # Red team @3713ab0 finding 1 measured this path failing CLOSED (`find` exits 1 on the
        # unreadable directory and `set -e` ends the stage) but not by the stage's own name:
        # the only message was find's. Named like a symlink, before the walk.
        _need(os.geteuid() != 0, "root reads a mode-000 directory; the scenario needs an unprivileged uid")
        root = make_tree(tmp_path, ctest=False)
        deep = root / "tests/unit/deep"
        deep.mkdir()
        (deep / "test_c.cpp").write_text("// never built\n")
        os.chmod(deep, 0o000)
        try:
            r = run_unit(root)
        finally:
            os.chmod(deep, 0o700)   # owner only: enough for tmp_path's cleanup (CodeQL py/overly-permissive-file)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "unit: tests/unit/deep" in r.stderr and "could not be read" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_unsearchable_but_readable_directory_is_refused_here_too(self, tmp_path):
        # Red team @4b78242: the killing test for `! -executable` in unit_sources_plain()'s
        # probe — the mode-000 case above is matched by `! -readable` alone, so without this
        # the clause could be dropped unnoticed. Green on the pristine tree (the probe already
        # has the clause); RED with it removed.
        _need(os.geteuid() != 0, "root enters a mode-400 directory; the scenario needs an unprivileged uid")
        root = make_tree(tmp_path, ctest=False)
        deep = root / "tests/unit/deep"
        deep.mkdir()
        (deep / "test_c.cpp").write_text("// never built\n")
        os.chmod(deep, 0o400)
        try:
            r = run_unit(root)
        finally:
            os.chmod(deep, 0o700)   # owner only (CodeQL py/overly-permissive-file)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "unit: tests/unit/deep" in r.stderr and "could not be read" in r.stderr, r.stderr
        assert "verified" not in r.stdout

    def test_no_sources_is_a_failure_here_too(self, tmp_path):
        # Finding 5's bootstrap half: the source walk over nothing must not print
        # `verified 0` and exit 0.
        root = make_tree(tmp_path, ctest=False, sources=())
        r = run_unit(root)
        assert r.returncode != 0, r.stdout + r.stderr
        assert "no test sources" in r.stderr, r.stderr
        assert "verified" not in r.stdout


# --- controls on the real tree ------------------------------------------------------------

def test_real_build_tree_verifies_every_source(tmp_path):
    # Positive control: the tool, over the real build artefacts and the latest ctest record,
    # verifies exactly the sources in the tree. Needs a cmake build + a `unit` run (CI runs
    # build -> unit -> refimpl in that order); the tool itself refuses a record older than
    # any registered binary, so a stale record fails here rather than vouching.
    _need(TOOL.exists(), f"{TOOL.name} missing")
    # required=ON_CI and HAVE_CMAKE, not plain ON_CI: the `bootstrap` job (ci.yml) removes
    # cmake from PATH, so this control's own artefact cannot exist there by construction and
    # ON_CI alone wrongly demanded it (#743/#747). HAVE_CMAKE, not HAVE_CTEST: that job's
    # removal step strips only the `cmake` binary, not sibling `ctest`/`cpack` files in the
    # same toolcache directory (measured — HAVE_CTEST read True there, round 1 of this fix).
    # pipeline.sh itself branches on `command -v cmake` (pipeline.sh:218), so cmake's presence
    # is what actually predicts this artefact, and this still fails hard on the `native` job,
    # where cmake is always installed before this stage runs.
    _need((ROOT / "build/native/CTestTestfile.cmake").exists(), "no cmake build tree at build/native",
          required=ON_CI and HAVE_CMAKE)
    _need((ROOT / "build/native/Testing/junit.xml").exists(), "no ctest record: run `./pipeline.sh unit` first")
    pre = tmp_path / "pre.json"   # taken now, after the run: the unchanged-during-run rule is vacuous here
    pre.write_text(run_tool("--snapshot").stdout)
    r = run_tool("--ctest", "--pre", str(pre))
    assert r.returncode == 0, r.stdout + r.stderr
    assert len(SOURCES) > 0
    assert int(VERIFIED.search(r.stdout).group(1)) == len(SOURCES), (r.stdout, SOURCES)


def test_real_artefacts_minus_one_registration_name_that_source(tmp_path):
    # Negative control on REAL artefacts, no rebuild: the real tests/, the real
    # compile_commands.json (its object paths still point into the real build tree), the real
    # ctest record, and the real CTestTestfile.cmake with test_link_master's lines deleted.
    _need(TOOL.exists(), f"{TOOL.name} missing")
    real = ROOT / "build/native"
    # required=ON_CI and HAVE_CMAKE — see the matching comment on the positive control above
    # (#743/#747): the `bootstrap` job has no cmake/ctest, so this artefact cannot exist there.
    _need((real / "CTestTestfile.cmake").exists(), "no cmake build tree at build/native",
          required=ON_CI and HAVE_CMAKE)
    _need((real / "Testing/junit.xml").exists(), "no ctest record: run `./pipeline.sh unit` first")
    root = tmp_path / "scratch"
    build = root / "build" / "native"
    (build / "Testing" / "Temporary").mkdir(parents=True)
    (root / "tests").symlink_to(ROOT / "tests", target_is_directory=True)
    shutil.copy(real / "compile_commands.json", build / "compile_commands.json")
    shutil.copy2(real / "Testing/junit.xml", build / "Testing/junit.xml")   # copy2: keep the mtime
    # The registration must run THIS build dir's <target> by absolute path (red team @94f2462
    # finding 2; @ceab86f finding 5 ended symlink resolution on the comparison): the scratch
    # tree's binaries are symlinks to the real ones and the copied registrations are rewritten
    # to name the scratch paths. Without either, every source would be named — the decoy-path
    # refusal, not this control.
    for src in SOURCES:
        target = Path(src).stem
        (build / target).symlink_to(real / target)
    kept = [ln.replace(str(real), str(build))
            for ln in (real / "CTestTestfile.cmake").read_text().splitlines()
            if "test_link_master" not in ln and not ln.startswith("subdirs(")]
    assert any(str(build) in ln for ln in kept), kept   # the rewrite found the real paths
    (build / "CTestTestfile.cmake").write_text("\n".join(kept) + "\n")
    r = run_tool("--ctest", "--pre", str(snapshot(root, build)), "--root", str(root), "--build", str(build))
    assert r.returncode != 0, r.stdout
    assert "tests/unit/test_link_master.cpp" in r.stderr and "not registered" in r.stderr, r.stderr
    # Only that one: every other source is still consistent with the same artefacts.
    assert r.stderr.count("unit: tests/") == 1, r.stderr


def test_real_artefacts_plus_one_decoy_entry_name_that_source(tmp_path):
    # Red team @8b0e4f4 finding 1 on the REAL artefacts: the minus-one control's tree plus ONE
    # compile_commands.json entry crediting test_link_master.cpp to test_smoke (a stub object
    # where the entry says). At 8b0e4f4 this printed `verified 16` and exited 0: the repo's
    # largest binary dropped out of the run and nothing compared the count against anything.
    # The record is written by a real ctest run over THIS registration (the 16 real binaries,
    # ~3 s), as the red team's reproducer did — the real tree's record still carries
    # test_link_master, and the registration-vs-record rule would fire on it instead.
    _need(TOOL.exists(), f"{TOOL.name} missing")
    real = ROOT / "build/native"
    # required=ON_CI and HAVE_CMAKE — see the matching comment on the positive control above
    # (#743/#747): the `bootstrap` job has no cmake/ctest, so this artefact cannot exist there.
    _need((real / "CTestTestfile.cmake").exists(), "no cmake build tree at build/native",
          required=ON_CI and HAVE_CMAKE)
    _need(all((real / Path(src).stem).exists() for src in SOURCES), "not every test binary is built")
    root = tmp_path / "scratch"
    build = root / "build" / "native"
    (build / "Testing" / "Temporary").mkdir(parents=True)
    (root / "tests").symlink_to(ROOT / "tests", target_is_directory=True)
    shutil.copy(real / "compile_commands.json", build / "compile_commands.json")
    for src in SOURCES:
        target = Path(src).stem
        (build / target).symlink_to(real / target)
    kept = [ln.replace(str(real), str(build))
            for ln in (real / "CTestTestfile.cmake").read_text().splitlines()
            if "test_link_master" not in ln and not ln.startswith("subdirs(")]
    (build / "CTestTestfile.cmake").write_text("\n".join(kept) + "\n")
    cc = build / "compile_commands.json"
    entries = json.loads(cc.read_text())
    victim = next(e["file"] for e in entries if e["file"].endswith("test_link_master.cpp"))
    obj = "CMakeFiles/test_smoke.dir/tests/unit/test_link_master.cpp.o"
    (build / obj).parent.mkdir(parents=True)
    (build / obj).write_bytes(b"\x7fELF-decoy")
    entries.append({"directory": str(build), "command": f"/usr/bin/c++ -o {obj} -c {victim}", "file": victim})
    cc.write_text(json.dumps(entries))
    pre = snapshot(root, build)
    subprocess.run(["ctest", "--output-junit", "Testing/junit.xml", "--test-output-size-passed", "10000000"],
                   cwd=build, capture_output=True, check=True, timeout=300)
    r = run_tool("--ctest", "--pre", str(pre), "--root", str(root), "--build", str(build))
    assert r.returncode != 0, r.stdout
    assert "tests/unit/test_link_master.cpp" in r.stderr and "more than one target" in r.stderr, r.stderr
    assert "test_smoke" in r.stderr, r.stderr
    assert "verified" not in r.stdout
