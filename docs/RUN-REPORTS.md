# Run reports — the one pile agents leave behind

Adapted from orion's audit/harvest convention (2026-12-26 maintainer choice; see
`docs/OPEN-QUESTIONS.md` "Selective orion adoption"). omgp keeps its own pipeline, workflows and
OPEN-QUESTIONS process; this file only adds where an agent's *leftover notes* go.

## Why

Agents finish a task knowing things nobody asked them to act on: a real problem outside the task, a step
that wasted their time, a tip for the next run. Filing each as an issue floods the backlog (500 piled up
in November 2026, #951); dropping them loses them. A run report keeps them in one place, and a person
decides in one sitting (`/harvest`) which become tickets.

## Where

One file per run, on a per-developer branch that is **never merged to `main`** and is the one branch
exempt from the PR rule (it is pushed directly; it holds no product code):

```
audit/<github login>  ->  runs/<run id>/<issue-or-pr>.json
```

Run id: `omgp-<yyyymmdd-hhmmss>-<4 hex>`, UTC. An interactive session writes its own report when it
finishes a task. Autonomous workflow runs (`agent-dispatch`, `review-fix`) do not write one yet — that
needs a workflow change (a protected path), tracked as a follow-up issue.

```json
{
  "run_id": "omgp-20261226-141233-a4f1",
  "issue": 710,
  "pr": 952,
  "login": "craigmillard86",
  "outcome": "merged",
  "summary": "One or two sentences for someone who never read the issue.",
  "friction": ["one line per thing that cost real time (>= ~10 min or a review round) and should not have"],
  "lessons_learned": ["what the next run should know up front"],
  "deferred": [
    {"severity": "medium", "area": "core/", "what": "what goes wrong, concretely",
     "why": "why it was not fixed here", "owner": "unowned"}
  ]
}
```

`outcome`: `merged`, `needs-human`, `failed`, `inherited-red`. `severity`: `medium` or `high` only.

## The bar — important or critical only

A line goes in when leaving it would cost the next run real time, mislead a user, lose data, or block
another task. Routine waits (CI minutes, a retry that worked) are not recorded. A LOW finding is
recorded nowhere: fix it now if it is small, safe and in a file already being changed, else drop it.
Empty lists are the normal result of a clean run. **Critical** findings (data loss, security, a
broken release) are filed as an issue straight away, linked from the PR; everything else waits for the
harvest.

## Review follow-ups

A review's `## FOLLOW-UPS` bullets are the same kind of note. Until `review-followups.yml` is changed
(follow-up issue), a session that sees them filed as individual `task` issues treats them as pile items:
the harvest groups and closes them, never one-by-one.

## Harvest

`/harvest` (`.claude/skills/harvest/SKILL.md`) is run by a person, never by another skill. Agents only
count: at **10 unharvested notes** an agent ends its report with `Harvest due: run /harvest`. The
bookmark is `docs/harvest-state.json` on `main`.
