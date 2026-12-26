---
name: harvest
description: 'Work through the notes agents left in their run reports (audit/<login> branches) with the person running it, most important first: product problems left for later, things that slowed a run down, tips for the next run. Groups them, drops what an open or closed-as-not-planned issue already covers, asks one short question per group, files as few `task` issues as possible, never changes code. Use when the user types /harvest or a run ended with `Harvest due: run /harvest`.'
argument-hint: "(no arguments)"
disable-model-invocation: true
---

# /harvest

Adapted from orion's `/harvest` for omgp (2026-12-26). Only a person starts it; agents merely print
`Harvest due: run /harvest` when 10 notes are unharvested. Read `CLAUDE.md` and `docs/RUN-REPORTS.md`
first; they win over this file. **This skill never changes code.** Its one pull request carries only
`docs/harvest-state.json`, a `docs/changelog/` entry and, when decided, rule edits (`CLAUDE.md`, this
skill). Nothing is filed, fixed or dropped without the person's word.

## Talk to a person who knows nothing

The person has no context. Say what each note is in plain words, never by number alone, and name its
kind first: **a product problem left for later** (`deferred`), **something that slowed a run down**
(`friction`), **a tip for the next run** (`lessons_learned`). Three lines per question: the problem and
what that part does; how much it matters and why (**worth doing soon / some day / probably never
matters**); what you suggest and what it would touch.

## Phase 0 — Gather

1. `gh auth status`; `git fetch origin` and `git fetch origin 'refs/heads/audit/*:refs/remotes/origin/audit/*'`.
2. Read `docs/harvest-state.json` (`harvested_through`: login -> last run id harvested; `carried`: notes
   an earlier harvest skipped, part of the pile again; `last_harvest`).
3. For each `origin/audit/<login>`: `git ls-tree -r --name-only origin/audit/<login> runs/`; keep reports
   whose run id is newer than that login's bookmark (compare the `yyyymmdd-hhmmss` part, never the
   string). Read with `git show origin/audit/<login>:<path>` — **never check an audit branch out**.
4. Collect every `deferred`, `friction` and `lessons_learned` entry plus `carried`. Nothing -> say so in
   one line and stop.

## Phase 1 — Understand, filter, group

1. **Still true?** Open the code/doc the note names. A later merge may have fixed it: list it as done,
   do not show it.
2. **Already tracked?** Search `gh issue list --state open --search "<words>"` AND
   `gh issue list --state closed --search "<words>" --json number,title,stateReason`. An open issue that
   covers it, or a closure with `stateReason: not_planned`, means the note is **not shown**: it goes in
   the PR table as "already tracked / already declined by <issue>". Never defer to a closed (completed)
   issue either: reopen or file new with a link.
3. **Rate** (first test that holds): `high` = a user would see it, or it broke/blocked a run, or three or
   more runs hit it; `medium` = hit once and an open task or later user will meet it; `low` = the rest.
   You may lift one level with a concrete reason, never lower.
4. **Group** notes touching the same module, file, rule or spec requirement into one group (the unit
   that becomes a ticket). A group's rating is its highest item's.
5. **Measure what acting would touch**: files, the tests that cover them, open `task` issues on the same
   area, and whether it touches a protected path (`CLAUDE.md` "Delivery conventions").
6. **Recommend a destination** per group: *Fix now* (a one-line, one-file, no-test-change fix: hand to a
   normal session as its own PR, never inside the harvest PR), *Rule change* (a line in `CLAUDE.md`
   or a project skill), *Ticket* (one `task` issue, written to `.github/ISSUE_TEMPLATE/story.yml`'s
   sections: Intent, Spec references, Acceptance criteria as checkboxes, Evidence required, Out of
   scope, Dependencies, Expected risk tier — and the label `task` ONLY; release to `ready`/`queued` is
   the maintainer's, DEFINITION-OF-READY.md), *Add to an existing task* (a comment; never on a
   `needs-human` issue and never on one that is in flight), *Drop* (only on the person's word; the
   recommendation for every "probably never matters" note).

## Phase 2 — Present and decide

1. Say once what this does and what you already took off the list (one line per tracked/done note, then
   counts by kind and rating). The goal: as few new tasks as possible; nothing thrown away unasked.
2. Print an overview: one line per high and medium group (kind, plain title, importance, destination,
   what it touches), then the number of low notes.
3. High groups first, then medium: one question per group, up to four per `AskUserQuestion`, always the
   same five options in plain words — **fix it now / make it a task / add it to an existing task / throw
   it away / not this time** — recommendation first, marked "(Recommended)".
4. Then **how many tasks in all** (one question with the recommended merge of same-area groups).
5. Then every low note in ONE question: throw them all away (Recommended) / keep for later / one by one.
6. Answer questions plainly and carry on where you stopped. A changed decision replaces the earlier one.
7. Record every decision before acting. "Not this time" and kept lows go to `carried`.

## Phase 3 — Act (one PR, `chore/harvest-<yyyymmdd>`, from `origin/main`)

1. Rule change -> edit the rule file. Note: a `CLAUDE.md` edit makes the PR a human-merge PR.
2. Ticket -> `gh issue create` with the story sections and `task` label, naming the audit runs under
   References; verify it with `gh issue view <N> --json title,body,labels,comments`.
3. Add to an existing task -> a comment headed `Harvest of <date>:`.
4. Write `docs/harvest-state.json`: `harvested_through` = newest run id seen per login (time-part rule);
   `carried` = everything left for next time; `last_harvest` = today. **Audit branches are never written
   to by the harvest.**
5. Add `docs/changelog/<YYYY-MM-DD>-chore-harvest-<yyyymmdd>.md` (one line).
6. `./pipeline.sh quality` (rule edits can break the formatting/embedded-path check); commit with
   Conventional Commits `chore(harvest): ...`, **never `git add -A`**; push; open the PR with this table:

```
| Group | Kind(s) and items | How much it matters | What it would touch | Decision | Where it went |
|---|---|---|---|---|---|
```

7. **Merge** per `CLAUDE.md` "Agent merge": a PR touching only the bookmark, the changelog entry and
   non-protected files merges itself on green (squash, pinned to the head sha, then delete the branch);
   one that touches `CLAUDE.md` or any protected path waits for the person, with its link and the reason.

## Rules

- **Never start from another skill; a person harvests.** One pile: only `runs/*/*.json` on `audit/*`.
- Never propose what an open task covers or a not-planned closure declined.
- Never file "to be safe": the harvest exists so the backlog is decided, not grown.
- A lesson about this project goes to `CLAUDE.md` or a project skill; there is no orion-owned file here.
