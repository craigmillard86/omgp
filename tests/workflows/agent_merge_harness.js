// Executes the merge github-script body of .github/workflows/agent-merge.yml VERBATIM
// against a mocked GitHub API. This is the only gate between an agent's work and `main`
// with no human in the loop, so every refusal in it is a test here. Driven by
// tools/refimpl/test_workflow_scripts.py, which extracts the script into a JSON file (argv[2]).
//
// The real CODEOWNERS and agent-config.yml are read from the repo root (argv[3]) — the
// script reads them from the default-branch checkout, and the cases below assert on the
// paths those real files actually protect.
'use strict';
const fs = require('fs');
const path = require('path');
const S = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
const ROOT = process.argv[3] || '.';
process.env.GITHUB_WORKSPACE = ROOT;

const REPO = 'o/r';
const HEAD = 'a'.repeat(40);
const OLD = 'b'.repeat(40);

function world({prs = [], issues = [], comments = {}, files = {}, checks = null, runs = [], status = null, mergeFails = null} = {}) {
  const log = [];
  const prState = new Map(prs.map(p => [p.number, p]));
  const issueState = new Map(issues.map(i => [i.number, i]));
  const github = {
    paginate: async (fn, args) => fn(args).then(r => r.data),
    rest: {
      pulls: {
        list: async () => ({data: [...prState.values()].filter(p => p.state === 'open')}),
        get: async ({pull_number}) => { const p = prState.get(pull_number); if (!p) throw Object.assign(new Error('Not Found'), {status: 404}); return {data: p}; },
        listFiles: async ({pull_number}) => ({data: (files[pull_number] || ['core/link.cpp']).map(f => typeof f === 'string' ? {filename: f} : f)}),
        merge: async ({pull_number, sha, merge_method, commit_message}) => {
          if (mergeFails) throw Object.assign(new Error(mergeFails.message), {status: mergeFails.status});
          log.push(`merge@${pull_number} sha=${sha.slice(0, 7)} method=${merge_method} msg=${commit_message.replace(/\n+/g, ' | ').slice(0, 300)}`);
          prState.get(pull_number).state = 'closed';
        },
      },
      issues: {
        listComments: async ({issue_number}) => ({data: comments[issue_number] || []}),
        createComment: async ({issue_number, body}) => log.push(`comment@${issue_number}: ${body.replace(/\n+/g, ' | ').slice(0, 400)}`),
        get: async ({issue_number}) => { const i = issueState.get(issue_number); if (!i) throw Object.assign(new Error('Not Found'), {status: 404}); return {data: i}; },
        update: async ({issue_number, state}) => { const i = issueState.get(issue_number); i.state = state; log.push(`close@${issue_number}`); },
        removeLabel: async ({issue_number, name}) => {
          const i = issueState.get(issue_number);
          if (!i || !i.labels.some(l => l.name === name)) throw Object.assign(new Error('Not Found'), {status: 404});
          i.labels = i.labels.filter(l => l.name !== name); log.push(`-${name}@${issue_number}`);
        },
      },
      checks: {
        listForRef: async () => ({data: checks || [{name: 'score', status: 'completed', conclusion: 'success'},
                                                   {name: 'ci-gate', status: 'completed', conclusion: 'success'}]}),
      },
      actions: {
        // paginate() unwraps `workflow_runs` in Octokit; here every list answers as {data: [...]}.
        listWorkflowRunsForRepo: async ({head_sha}) => ({data: runs.filter(r => r.head_sha === head_sha)}),
      },
      repos: {
        getCombinedStatusForRef: async () => ({data: status || {total_count: 0, state: 'pending'}}),
      },
    },
  };
  const core = {info: () => {}, notice: m => log.push(`notice: ${m}`), warning: m => log.push(`warning: ${m}`), setOutput: () => {}};
  return {github, core, log, prState, issueState};
}

const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
async function run(w, {number = 94, comment = {user: {login: 'claude[bot]'}, body: `VERDICT(review): clean @ ${HEAD}`}, sweep = false, dispatchPr = ''} = {}) {
  const payload = sweep ? {} : {issue: {number, pull_request: {url: 'u'}}, comment};
  const context = {repo: {owner: 'o', repo: 'r'}, eventName: sweep ? 'schedule' : 'issue_comment', runId: 7777, serverUrl: 'https://gh', payload};
  process.env.DISPATCH_PR = dispatchPr;
  try {
    await new AsyncFunction('github', 'context', 'core', 'require', S.merge)(w.github, context, w.core, require);
  } finally { delete process.env.DISPATCH_PR; }
}

const PR = (labels, {number = 94, ref = 'task/26', sha = HEAD, state = 'open', draft = false, mergeable = true, mergeable_state = 'clean', full_name = REPO, title = 'T026 something'} = {}) =>
  ({number, state, draft, mergeable, mergeable_state, title, labels: labels.map(name => ({name})), head: {ref, sha, repo: {full_name}}});
const verdict = (kind, state, sha, {user = 'claude[bot]'} = {}) =>
  ({user: {login: user}, body: `text\n\nNOT EXAMINED: nothing excluded\nVERDICT(${kind}): ${state} @ ${sha}`});
const clean = sha => [verdict('review', 'clean', sha)];
const cleanT2 = sha => [verdict('review', 'clean', sha), verdict('red-team', 'clean', sha)];

const results = [];
const check = (name, cond) => { results.push([name, !!cond]); if (!cond) process.exitCode = 1; };
const mergedIt = w => w.log.some(l => l.startsWith('merge@'));
const said = (w, re) => w.log.some(l => re.test(l));

(async () => {
  let w;
  // --- merges ---
  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}});
  await run(w);
  check('T1, clean review, checks green -> merged at the verdict head', mergedIt(w) && said(w, new RegExp(`sha=${HEAD.slice(0, 7)}`)) && said(w, /method=merge/));
  check('merge message records the tier, the verdict and the knob', said(w, /risk:t1 <= auto_merge_max_tier=2/) && said(w, /VERDICT\(review\): clean/));

  w = world({prs: [PR(['agent-authored', 'risk:t2'])], comments: {94: cleanT2(HEAD)}});
  await run(w);
  check('T2 with a clean red-team verdict too -> merged', mergedIt(w) && said(w, /VERDICT\(red-team\): clean/));

  // The OPEN-QUESTIONS file carries a real patch here: the ruling guard below inspects it, and
  // GitHub returns `patch` for ordinary text diffs. A file with NO patch is the fail-closed case
  // and is tested on its own — this case is about the PATHS not blocking, which is unchanged.
  w = world({prs: [PR(['agent-authored', 'risk:t0'])], comments: {94: clean(HEAD)},
             files: {94: [{filename: 'docs/OPEN-QUESTIONS.md', patch: '@@\n+## 2026-09-12 — a question the agent raises\n+**Ruling:** PENDING — human\n'},
                          'specs/001-x/tasks.md', 'sim/x.cpp']}});
  await run(w);
  check('the agent-sanctioned owner paths (OPEN-QUESTIONS, tasks.md) do not block the merge', mergedIt(w));

  // --- the ruling guard ---------------------------------------------------------------------
  // docs/OPEN-QUESTIONS.md and specs/**/tasks.md were removed from CODEOWNERS on 2026-09-12:
  // branch protection was demanding the owner's review on them and so refusing the merge
  // GOVERNANCE.md §1 explicitly sanctions (#342 died on `405 Waiting on code owner review`).
  // Removing them, though, also removed the only gate on the ruling RECORD. An agent may append
  // a question or a recommendation; recording a DECISION as the maintainer's, or editing the
  // append-only history, is not something an autonomous merge may carry.
  const oq = patch => ({filename: 'docs/OPEN-QUESTIONS.md', patch});
  const oqPR = files => world({prs: [PR(['agent-authored', 'risk:t0'])], comments: {94: clean(HEAD)}, files: {94: files}});

  w = oqPR([oq('@@\n+## 2026-09-12 — a question the agent raises\n+**Ruling:** PENDING — human\n')]);
  await run(w);
  check('an appended PENDING question still merges autonomously', mergedIt(w));

  w = oqPR([oq('@@\n+**Ruling:** human, 2026-09-12. AC4 is discharged for T040.\n')]);
  await run(w);
  check('a recorded HUMAN ruling is never auto-merged', !mergedIt(w) && said(w, /ruling/i));

  w = oqPR([oq('@@\n-**Ruling:** PENDING — human\n+**Ruling:** human, 2026-09-12. Adopted.\n')]);
  await run(w);
  check('editing a PENDING line into a decision is caught', !mergedIt(w) && said(w, /ruling/i));

  w = oqPR([oq('@@\n-## 2026-09-05 — an entry that was already published\n')]);
  await run(w);
  check('removing a line from the append-only record is never auto-merged', !mergedIt(w) && said(w, /append-only/i));

  w = oqPR([{filename: 'docs/OPEN-QUESTIONS.md'}]);   // GitHub omits `patch` on very large diffs
  await run(w);
  check('no patch to inspect -> fail closed', !mergedIt(w) && said(w, /patch/i));

  w = oqPR([oq('@@\n+Recommended answer: keep the bound at 0.\n')]);
  await run(w);
  check('an appended recommendation with no ruling line still merges', mergedIt(w));

  // --- the six bypasses the round-1 red team demonstrated (@67d42e8) --------------------------
  // Every one of these merged a recorded decision or an edit to the append-only record. The
  // shapes are the file's OWN conventions, not invented: :147/:357/:418/:731/:1004 quote the
  // superseded pending text on the ruling line, and :1109 records a decision whose value BEGINS
  // "pending — ratified by the human merge".
  w = oqPR([oq('@@\n+**Ruling:** human, 2026-09-12 (open-questions session): ratified as recommended. The superseded pending text read, verbatim: "rule inline on the Phase 1 PR."\n')]);
  await run(w);
  check('A1 a ruling that QUOTES the superseded pending text is held', !mergedIt(w) && said(w, /ruling/i));

  w = oqPR([oq('@@\n+**Ruling:** pending — ratified by the human merge of PR #120, which lands this entry.\n')]);
  await run(w);
  check('A2 "pending — ratified by the human merge" is a decision, not a pending entry', !mergedIt(w) && said(w, /ruling/i));

  w = oqPR([oq('@@\n+**Ruling:** human, 2026-09-12. AC4 is discharged for T040. (No longer pending.)\n')]);
  await run(w);
  check('A3 the word "pending" anywhere no longer exempts a decision', !mergedIt(w) && said(w, /ruling/i));

  w = oqPR([oq('@@\n context\n----\n context\n')]);
  await run(w);
  check('A4 removing a `---` entry separator is a removal from the append-only record', !mergedIt(w) && said(w, /append-only/i));

  w = oqPR([oq('@@\n---- the maintainer asked for this to be struck\n')]);
  await run(w);
  check('A5 removing a content line that begins "--" is still a removal', !mergedIt(w) && said(w, /append-only/i));

  w = oqPR([{filename: 'docs/OPEN-QUESTIONS-2026H1.md', previous_filename: 'docs/OPEN-QUESTIONS.md', status: 'renamed',
             patch: '@@\n+**Ruling:** human, 2026-09-12. Adopted.\n-## 2026-09-05 — a published entry\n'}]);
  await run(w);
  check('A6 renaming the record does not walk the guard', !mergedIt(w) && said(w, /rename|append-only|ruling/i));

  // Round 5 red team on #420: `find` returned ONE entry. Rename the record to an archive path
  // AND add a fresh docs/OPEN-QUESTIONS.md in the same PR, and two entries match — if the added
  // one is reached first, only its clean patch is inspected and the rename never fires. GitHub
  // orders listFiles by filename, so the attacker chose the order. Every match must be checked.
  const recreated = {filename: 'docs/OPEN-QUESTIONS.md', status: 'added', patch: '@@\n+# Open questions\n+\n+(fresh)\n'};
  w = oqPR([recreated, {filename: 'docs/questions-archive.md', previous_filename: 'docs/OPEN-QUESTIONS.md', status: 'renamed',
             patch: '@@\n+**Ruling:** human, 2026-09-13. Adopted.\n-## 2026-09-05 — a published entry\n'}]);
  await run(w);
  check('A6b rename + recreate, recreated file listed FIRST, is refused', !mergedIt(w) && said(w, /rename/i));
  w = oqPR([{filename: 'docs/OPEN-QUESTIONS-2026H1.md', previous_filename: 'docs/OPEN-QUESTIONS.md', status: 'renamed',
             patch: '@@\n-## 2026-09-05 — a published entry\n'}, recreated]);
  await run(w);
  check('A6c rename + recreate, rename listed first, is refused (control)', !mergedIt(w) && said(w, /rename/i));
  w = oqPR([{filename: 'docs/OPEN-QUESTIONS.md', previous_filename: 'docs/scratch.md', status: 'renamed', patch: '@@\n+(fresh)\n'}]);
  await run(w);
  check('A6d renaming another file INTO the record\'s path is refused', !mergedIt(w) && said(w, /rename/i));

  // The pending form the repo actually writes must still merge, or the guard blocks normal work.
  // --- round 2: the marker is a FORMAT, and the format has variants -------------------------
  // `**Ruling**: adopted` renders identically to `**Ruling:** adopted`; a heading form and the
  // word "Decision" record a decision just as plainly. Keying on one literal spelling caught the
  // one shape the author happened to use (round-2 red team).
  for (const [shape, line] of [
    ['colon outside the bold span', '+**Ruling**: adopted — human, 2026-09-12. Done.'],
    ['heading form', '+### Ruling: adopted — human, 2026-09-12.'],
    ['the word Decision', '+**Decision:** adopted — human, 2026-09-12.'],
    ['bolded Decision, colon outside', '+**Decision**: ratified by the maintainer, 2026-09-12.'],
    ['underscore emphasis', '+_Ruling:_ discharged — human, 2026-09-12.'],
  ]) {
    w = oqPR([oq('@@\n' + line + '\n')]);
    await run(w);
    check(`a recorded decision (${shape}) is held`, !mergedIt(w) && said(w, /ruling|decision/i));
  }

  // --- round 3: list markers, table cells and synonyms ----------------------------------------
  // `bare()` strips heading and emphasis characters, so a `*` list marker vanished with the
  // emphasis strip and was caught — while `-` survived and the field name never reached column 0.
  // That asymmetry is what makes this an omission rather than deliberate scoping: both render
  // identically, and both carry the decision marker the guard exists to catch. With
  // docs/OPEN-QUESTIONS.md out of CODEOWNERS and scoring T0 by path, this guard is the ENTIRE
  // remaining gate between an agent and autonomously recording a decision as the maintainer's.
  for (const [shape, line] of [
    ['dash-bulleted', '+- **Ruling:** adopted — human, 2026-09-12. AC4 discharged.'],
    ['numbered list', '+1. **Ruling:** adopted — human, 2026-09-12.'],
    ['star-bulleted (was already caught)', '+* **Ruling:** adopted — human, 2026-09-12.'],
    ['table row', '+| **Ruling:** | adopted — human, 2026-09-12 |'],
    ['fullwidth colon', '+**Ruling**： adopted — human, 2026-09-12.'],
    ['qualified field name', '+**Ruling (final):** adopted — human, 2026-09-12.'],
    ['Resolution synonym', '+**Resolution:** adopted — human, 2026-09-12.'],
  ]) {
    w = oqPR([oq('@@\n' + line + '\n')]);
    await run(w);
    check(`a recorded decision (${shape}) is held`, !mergedIt(w) && said(w, /ruling|decision|resolution/i));
  }

  // ...and the same shapes in their PENDING form must still merge.
  for (const [shape, line] of [
    ['dash-bulleted', '+- **Ruling:** PENDING — human. Recommended: keep it as is.'],
    ['table row', '+| **Ruling:** | PENDING — human |'],
  ]) {
    w = oqPR([oq('@@\n' + line + '\n')]);
    await run(w);
    check(`a PENDING entry (${shape}) still merges`, mergedIt(w));
  }

  // The pending forms of those same variants must still merge, or the guard blocks normal work.
  for (const [shape, line] of [
    ['colon outside the bold span', '+**Ruling**: PENDING — human. Recommended: keep it at 0.'],
    ['the word Decision', '+**Decision:** PENDING — human.'],
  ]) {
    w = oqPR([oq('@@\n' + line + '\n')]);
    await run(w);
    check(`a PENDING entry (${shape}) still merges`, mergedIt(w));
  }

  // #1463: an entry can record a decision by its HEADING alone, with no `Ruling:` field at all.
  for (const h of ['## 2026-12-23 — Maintainer rulings on the review follow-ups (#1111)', '## 2026-12-21 — Maintainer ruling: option (a)',
                   '## 2026-09-11 — Ruling: the clause is dropped', '### Maintainer’s ruling', '## 2026-09-13 — Ruling recorded: counted per bus']) {
    w = oqPR([oq('@@\n+' + h + '\n+\n+1. **#1111 — adopted.** Do it.\n')]);
    await run(w);
    check(`a ruling recorded by heading (${h.slice(0, 44)}) is held`, !mergedIt(w) && said(w, /ruling/i));
  }
  for (const h of ['## 2026-11-24 — T039 (#710): PROPOSED ruling — a floor for events', '## 2026-12-26 — #1112: the delay, and which ruling it applies',
                   '## 2026-12-22 — A module advertising `desc_len = 0` (applying the 2026-12-21 ruling)']) {
    w = oqPR([oq('@@\n+' + h + '\n+\n+**Ruling:** PENDING — human\n')]);
    await run(w);
    check(`a heading that only mentions a ruling (${h.slice(0, 44)}) still merges`, mergedIt(w));
  }
  // Round 1 on #1516: a guard on heading words is evaded by a synonym, so the entry must say PENDING.
  for (const h of ['## 2026-12-26: Maintainer rulings on the follow-ups', '## 2026-12-26 — Maintainer decisions on the follow-ups',
                   '## 2026-09-11 — Decision: the clause is dropped', '## 2026-12-26 — #1111 follow-ups: rulings (index entry)',
                   '## 2026-12-26 — T039 (#710): RATIFIED — the floor', '   ## 2026-12-26 — Owner rulings', '### 2026-12-26 — Maintainer decisions on the follow-ups', '###### 2026-12-26 — Maintainer decisions', '## 2026-12-26 — Maintainer answers']) {
    w = oqPR([oq('@@\n+' + h + '\n+\n+1. **#1425 — as recommended.** Record-only.\n')]);
    await run(w);
    check(`an added entry with no PENDING ruling (${h.trim().slice(0, 48)}) is held`, !mergedIt(w) && said(w, /PENDING/));
  }
  for (const [h, f] of [['#', 'Ruling'], ['###', 'Ruling'], ['##', 'Decision'], ['##', 'Resolution']]) {
    w = oqPR([oq(`@@\n+${h} 2026-12-26 — a question\n+\n+**${f}:** PENDING — human\n`)]);
    await run(w);
    check(`an added ${h} entry with "${f}: PENDING" still merges`, mergedIt(w));
  }
  w = oqPR([oq('@@\n+## 2026-12-26 — a question\n+**Ruling:** PENDING — human\n+\n+## 2026-12-26 — Maintainer answers\n+1. **#1425 — as recommended.**\n')]);
  await run(w);
  const answers = '+## 2026-12-26 — Maintainer answers\n+1. **#1425 — as recommended.**\n';
  let v = oqPR([oq('@@ -10,2 +10,4 @@\n' + answers + '@@ -90,2 +92,3 @@\n text\n+**Ruling:** PENDING — human\n')]);
  await run(v);
  check('a PENDING line in another hunk does not cover for an entry', !mergedIt(v) && said(v, /Maintainer answers/));
  v = oqPR([oq('@@\n+# Open Questions\n+\n+1. **#1425 — as recommended.**\n')]);
  await run(v);
  check('a second copy of the title is no exemption', !mergedIt(v) && said(v, /PENDING/));
  v = oqPR([oq('@@\n+## 2026-12-26 — Maintainer answers\n+1. **#1425 — as recommended.**\n **Ruling:** PENDING — human\n')]);
  await run(v);
  check('a PENDING line already in the file does not cover for an added heading', !mergedIt(v) && said(v, /PENDING/));
  v = oqPR([oq('@@\n+## Open questions\n+1. **#1425 — as recommended.**\n')]);
  await run(v);
  check('only the title may be headed "Open questions" without PENDING', !mergedIt(v) && said(v, /PENDING/));
  v = oqPR([oq('@@\n+## 2026-12-26 — a question\n+\n+### Evidence\n+text\n+\n+**Ruling:** PENDING — human\n')]);
  await run(v);
  check('a sub-heading without its own PENDING is held: erring towards the maintainer', !mergedIt(v) && said(v, /PENDING/));
  v = oqPR([oq('@@\n+## 2026-12-26 — a question\n+\n+**Ruling:** PENDING — human\n+### Maintainer decisions\n+1. **#1425 — adopted.**\n')]);
  await run(v);
  check('a decision under a sub-heading of a PENDING entry is held', !mergedIt(v) && said(v, /Maintainer decisions/));
  v = oqPR([oq('@@\n ## 2026-12-26 — an existing entry\n+### Maintainer answers\n+1. **#1425 — as recommended.**\n')]);
  await run(v);
  check('a sub-heading added under an existing entry needs its own PENDING', !mergedIt(v) && said(v, /PENDING/));
  check('one PENDING entry does not cover for the next entry', !mergedIt(w) && said(w, /Maintainer answers/));

  w = oqPR([oq('@@ -1,2 +1,4 @@\n ## 2026-12-23 — Maintainer rulings on the review follow-ups\n+\n+## 2026-12-24 — a question\n+\n+**Ruling:** PENDING — human\n')]);
  await run(w);
  check('an existing ruling heading shown as diff context does not hold', mergedIt(w));

  w = oqPR([oq('@@\n+**Ruling:** PENDING — human. Recommended: keep `agent_retry_max` at 0.\n')]);
  await run(w);
  check('a PENDING entry with a recommendation still merges', mergedIt(w));

  w = world({prs: [PR(['agent-authored', 'risk:t1'], {number: 94}), PR(['agent-authored', 'risk:t1'], {number: 95})],
             comments: {94: clean(HEAD), 95: clean(HEAD)}});
  await run(w, {sweep: true});
  check('sweep considers every open PR, not just a commented one', w.log.filter(l => l.startsWith('merge@')).length === 2);

  // --- tier ---
  w = world({prs: [PR(['agent-authored', 'risk:t3'])], comments: {94: cleanT2(HEAD)}});
  await run(w);
  check('T3 is never merged by an agent, however clean', !mergedIt(w) && said(w, /T3 is never merged/));

  w = world({prs: [PR(['agent-authored'])], comments: {94: clean(HEAD)}});
  await run(w);
  check('no risk label -> fail closed', !mergedIt(w) && said(w, /risk tier unresolved/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)},
             checks: [{name: 'ci-gate', status: 'completed', conclusion: 'success'}]});
  await run(w);
  check('label present but the `score` check never ran at this head -> fail closed', !mergedIt(w) && said(w, /scored=false/));

  // --- CODEOWNERS: ground truth and governance stay human ---
  for (const [name, f] of [['protocol YAML', 'protocol/omgp-protocol.yaml'], ['golden vectors', 'tests/vectors/v1.json'],
                           ['spec doc', 'docs/protocol-l3.md'], ['governance', 'docs/GOVERNANCE.md'],
                           ['workflows', '.github/workflows/ci.yml'], ['CLAUDE.md', 'CLAUDE.md'],
                           ['pipeline definition', 'pipeline.sh'], ['mutation policy', 'tools/mutate.cfg'],
                           ['agent instructions', '.claude/skills/speckit-plan/SKILL.md'], ['agent settings', '.claude/settings.json'],
                           ['a nested skill', 'tools/.claude/skills/x/SKILL.md'], ['a nested CLAUDE.md', 'sim/CLAUDE.md'],
                           ['third-party pins', 'tools/requirements.txt']]) {
    w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}, files: {94: [f]}});
    await run(w);
    check(`CODEOWNERS: ${name} (${f}) is never auto-merged`, !mergedIt(w) && said(w, /CODEOWNERS-owned path/));
  }

  // Round-6 red team on #420: the owned-path check mapped only `f.filename`, so renaming an
  // owned file to an unowned path (one entry, old path in previous_filename) walked it.
  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)},
             files: {94: [{filename: 'docs/governance-archive.md', previous_filename: 'docs/GOVERNANCE.md', status: 'renamed'}]}});
  await run(w);
  check('CODEOWNERS: renaming an owned file away is never auto-merged', !mergedIt(w) && said(w, /CODEOWNERS-owned path/));

  // --- verdict discipline (identical rule to agent-approve) ---
  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: []}});
  await run(w);
  check('no review verdict at this head -> not merged', !mergedIt(w) && said(w, /no review verdict/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(OLD)}});
  await run(w);
  check('review verdict from an older head -> not merged', !mergedIt(w) && said(w, /no review verdict/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: [verdict('review', 'findings', HEAD)]}});
  await run(w);
  check('review reported findings -> not merged', !mergedIt(w) && said(w, /review reported findings/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: [verdict('review', 'clean', HEAD, {user: 'someone'})]}});
  await run(w);
  check('verdict from a non-claude[bot] author -> not merged', !mergedIt(w));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: [{user: {login: 'claude[bot]'}, body: `VERDICT(review): clean @ ${HEAD}\n\nquoted, not my verdict`}]}});
  await run(w);
  check('verdict token that is not the final line -> not merged', !mergedIt(w));

  w = world({prs: [PR(['agent-authored', 'risk:t2'])], comments: {94: clean(HEAD)}});
  await run(w);
  check('T2 without a red-team verdict -> not merged', !mergedIt(w) && said(w, /no red-team verdict/));

  w = world({prs: [PR(['agent-authored', 'risk:t2'])], comments: {94: [verdict('review', 'clean', HEAD), verdict('red-team', 'findings', HEAD)]}});
  await run(w);
  check('T2 with red-team findings -> not merged', !mergedIt(w) && said(w, /red-team reported findings/));

  // --- who may be merged ---
  for (const [name, pr] of [['human-authored', PR(['human-authored', 'risk:t1'])],
                            ['needs-human', PR(['agent-authored', 'risk:t1', 'needs-human'])],
                            ['blocked', PR(['agent-authored', 'risk:t1', 'blocked'])],
                            ['draft', PR(['agent-authored', 'risk:t1'], {draft: true})],
                            ['fork head', PR(['agent-authored', 'risk:t1'], {full_name: 'someone/fork'})],
                            ['non-task branch', PR(['agent-authored', 'risk:t1'], {ref: 'feat/x'})],
                            ['unmergeable', PR(['agent-authored', 'risk:t1'], {mergeable: false, mergeable_state: 'dirty'})]]) {
    w = world({prs: [pr], comments: {94: clean(HEAD)}});
    await run(w);
    check(`${name} -> not merged`, !mergedIt(w));
  }

  // --- checks ---
  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)},
             checks: [{name: 'score', status: 'completed', conclusion: 'success'}, {name: 'ci-gate', status: 'in_progress', conclusion: null}]});
  await run(w);
  check('a check still running -> wait, never merge', !mergedIt(w) && said(w, /checks still running: ci-gate/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)},
             checks: [{name: 'score', status: 'completed', conclusion: 'success'}, {name: 'ci-gate', status: 'completed', conclusion: 'failure'}]});
  await run(w);
  check('a red check -> not merged', !mergedIt(w) && said(w, /checks not green: ci-gate=failure/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)},
             checks: [{name: 'score', status: 'completed', conclusion: 'success'}, {name: 'red-team', status: 'completed', conclusion: 'skipped'}]});
  await run(w);
  check('skipped/neutral checks are green enough', mergedIt(w));

  // --- superseded runs ---
  // PR #1526 at 5be8b63: one push started every pull_request workflow twice. The older `ci` run
  // was cancelled by its concurrency group, which also left its `ci-gate` job red; the newer run
  // passed. listForRef returns both sets, because each run is its own check suite.
  const wfRun = (suite, run_number, conclusion, o = {}) =>
    ({check_suite_id: suite, run_number, conclusion, status: conclusion ? 'completed' : 'in_progress', workflow_id: 1,
      event: 'pull_request', head_branch: 'task/26', head_sha: HEAD, ...o});
  const job = (suite, name, conclusion) => ({name, status: 'completed', conclusion, check_suite: {id: suite}});
  const twice = [job(9, 'score', 'success'), job(1, 'native', 'cancelled'), job(1, 'ci-gate', 'failure'),
                 job(2, 'native', 'success'), job(2, 'ci-gate', 'success')];
  const withRuns = async (checks, runs) => {
    const x = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}, checks, runs});
    await run(x);
    return x;
  };
  w = await withRuns(twice, [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success')]);
  check('a cancelled run replaced by a newer green run of the same workflow -> merged', mergedIt(w));
  for (const [name, runs] of [
    ['a cancelled run with no newer run', [wfRun(1, 10, 'cancelled')]],
    ['a cancelled run that is NEWER than the green one', [wfRun(1, 12, 'cancelled'), wfRun(2, 11, 'success')]],
    ['a run that failed, though a newer one is green', [wfRun(1, 10, 'failure'), wfRun(2, 11, 'success')]],
    ['a run that timed out, though a newer one is green', [wfRun(1, 10, 'timed_out'), wfRun(2, 11, 'success')]],
    ['a newer run that also was cancelled', [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'cancelled')]],
    ['a newer run still in progress', [wfRun(1, 10, 'cancelled'), wfRun(2, 11, null)]],
    ['a newer green run of ANOTHER workflow', [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success', {workflow_id: 2})]],
    ['a newer green run for another event', [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success', {event: 'push'})]],
    ['a newer green run on another branch', [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success', {head_branch: 'task/27'})]],
    ['no run data at all', []],
  ]) {
    w = await withRuns(twice, runs);
    check(`${name} -> not merged`, !mergedIt(w) && said(w, /checks not green: native=cancelled, ci-gate=failure/));
  }
  w = await withRuns([...twice, job(3, 'budgets', 'failure')], [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success'), wfRun(3, 5, 'failure', {workflow_id: 3})]);
  check('a real failure beside a superseded run still blocks, and is the only one named', !mergedIt(w) && said(w, /checks not green: budgets=failure$/));
  // Red-team round 1 on PR #1533: the newer run must have passed the SAME check.
  const pair = [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success')];
  w = await withRuns([job(9, 'score', 'success'), job(1, 'deep-verify', 'failure'), job(2, 'native', 'success')], pair);
  check('a check the newer run does not have still blocks', !mergedIt(w) && said(w, /checks not green: deep-verify=failure$/));
  w = await withRuns([job(9, 'score', 'success'), job(1, 'deep-verify', 'failure'), job(2, 'deep-verify', 'skipped')], pair);
  check('a check the newer run SKIPPED still blocks', !mergedIt(w));
  for (const id of [undefined, null]) {
    w = await withRuns([job(9, 'score', 'success'), job(id, 'native', 'failure'), job(2, 'native', 'success')], [wfRun(id, 10, 'cancelled'), wfRun(2, 11, 'success')]);
    check(`a check and a run that share the suite id ${id} -> not merged`, !mergedIt(w));
    w = await withRuns([job(9, 'score', 'success'), job(1, 'native', 'failure'), job(id, 'native', 'success')], [wfRun(1, 10, 'cancelled'), wfRun(id, 11, 'success')]);
    check(`a NEWER run whose suite id is ${id} -> not merged`, !mergedIt(w));
  }
  w = await withRuns([job(9, 'score', 'success'), {name: 'external', status: 'completed', conclusion: 'cancelled'}], [wfRun(1, 10, 'cancelled'), wfRun(2, 11, 'success')]);
  check('a cancelled check that belongs to no workflow run blocks', !mergedIt(w));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}, status: {total_count: 2, state: 'failure'}});
  await run(w);
  check('a failing legacy commit status -> not merged', !mergedIt(w) && said(w, /commit status failure/));

  // --- the race this design exists to lose safely ---
  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}, mergeFails: {status: 409, message: 'Head branch was modified'}});
  await run(w);
  check('409 (head moved between the checks and the merge) -> nothing merged, no noise', !mergedIt(w) && said(w, /head moved since/) && !w.log.some(l => l.startsWith('comment@')));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: clean(HEAD)}, mergeFails: {status: 405, message: 'Pull Request is not mergeable'}});
  await run(w);
  check('405 (branch protection refused) -> left for a human, said once', !mergedIt(w) && said(w, /comment@94.*Left for a human/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'])], comments: {94: [...clean(HEAD), {user: {login: 'github-actions[bot]'}, body: `<!-- agent-merge sha=${HEAD} -->\nearlier complaint`}]},
             mergeFails: {status: 405, message: 'Pull Request is not mergeable'}});
  await run(w);
  check('405 again on the same head -> no second comment (sweep runs every 20 minutes)', !w.log.some(l => l.startsWith('comment@')));

  // --- the claim must be released MECHANICALLY, not by the PR body's prose ---
  // Live failure on #114 (2026-09-02): the body said "Closes T021 (issue #39)", which GitHub
  // does not treat as a closing reference. Issue #39 stayed open with `in-progress`, held the
  // WIP cap, and agent-dispatch pulled nothing for ~10 hours.
  const ISSUE = (number, labels, state = 'open') => ({number, state, labels: labels.map(name => ({name}))});

  w = world({prs: [PR(['agent-authored', 'risk:t1'], {ref: 'task/39'})],
             issues: [ISSUE(39, ['task', 'in-progress'])], comments: {94: clean(HEAD)}});
  w.prState.get(94).body = 'Closes T021 (issue #39) - a form GitHub does not honour.';
  await run(w);
  check('malformed closing prose -> the branch task/<n> still releases the claim and closes it',
        mergedIt(w) && said(w, /-in-progress@39/) && said(w, /close@39/) && w.issueState.get(39).state === 'closed');

  w = world({prs: [PR(['agent-authored', 'risk:t1'], {ref: 'task/39'})],
             issues: [ISSUE(39, ['task', 'in-progress']), ISSUE(40, ['task', 'in-progress'])], comments: {94: clean(HEAD)}});
  w.prState.get(94).body = 'Body. Closes #40';
  await run(w);
  check('every Closes/Fixes target is released, plus the branch issue', said(w, /close@40/) && said(w, /close@39/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'], {ref: 'task/39'})],
             issues: [ISSUE(39, ['task'], 'closed')], comments: {94: clean(HEAD)}});
  await run(w);
  check('an already-closed issue is not re-closed or re-commented', mergedIt(w) && !said(w, /close@39/) && !said(w, /comment@39/));

  // Copilot review on #117: issues and PRs share a number namespace and this path uses the
  // issues API, which WOULD close a pull request — something GitHub's closing keywords never do.
  w = world({prs: [PR(['agent-authored', 'risk:t1'], {ref: 'task/39'})],
             issues: [{number: 77, state: 'open', labels: [], pull_request: {url: 'u'}}, ISSUE(39, ['task', 'in-progress'])],
             comments: {94: clean(HEAD)}});
  w.prState.get(94).body = 'Stacked on the other one. Closes #77';
  await run(w);
  check('a Closes target that is a PULL REQUEST is never closed', mergedIt(w) && !said(w, /close@77/) && said(w, /close@39/));

  w = world({prs: [PR(['agent-authored', 'risk:t1'], {ref: 'task/39'})], issues: [], comments: {94: clean(HEAD)}});
  await run(w);
  check('a missing issue (404) is a non-event, never a failed merge', mergedIt(w) && !w.log.some(l => l.startsWith('warning:')));

  for (const [n, ok] of results) console.log((ok ? 'ok   ' : 'FAIL ') + n);
  console.log(`${results.filter(r => r[1]).length}/${results.length} cases passed`);
})();
