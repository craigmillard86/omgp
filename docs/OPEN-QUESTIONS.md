# Open Questions

Append-only log of spec ambiguities encountered during implementation, and
their resolutions. Entries are dated and append-only. Exactly one in-place
edit is part of the format: filling a `pending` **Ruling:** field with the
decision it was waiting for (that is what the placeholder is for). Every
other line of a landed entry is never edited or deleted; SUBSTANTIVE
superseded text that a filled ruling replaces is quoted verbatim inside the
ruling — the placeholder stub itself (the word `pending` plus a scheduling
note of who or when would rule, e.g. "pending — human, with T062") needs no
quoting, since it records no decision or fact. A
decision is changed by appending a new, superseding entry that references
the entry it supersedes — never by editing history. (Lifecycle written
down 2026-09-03 per review on PR #122, the precedent-setting instance.)

## Entry format

```
## YYYY-MM-DD — <short title>

**Context:** what was ambiguous and where (spec section, file).
**Recommendation:** the safe default proposed, if any.
**Ruling:** human decision, or "pending" until one is made.
**Supersedes:** (optional) link/reference to the prior entry this replaces.
```

---

## 2026-08-28 — Software licence: Apache-2.0

**Context:** `docs/omgp-spec-v0.7.md` §50 "Licensing Direction" says
licensing "remains to be formally selected" (Apache-2.0 or MIT plausible
for software), while `docs/GOVERNANCE.md` §4b and constitution Principle
VIII state Apache-2.0. The committed `LICENSE` file contained no licence
text at all — only a sandbox network-egress error message captured when
an earlier fetch of the Apache-2.0 text failed — so no licence was
actually granted for this public repository.
**Recommendation:** Apache-2.0, as already stated by the constitution and
GOVERNANCE.md; replace `LICENSE` with the canonical text.
**Ruling:** Apache-2.0 — human instruction 2026-08-28. `LICENSE` replaced
with the canonical Apache License 2.0 text (sourced from the system
licence store, not the network). Spec §50 should be updated to record the
decision; the spec is a human-ruling artefact, so that edit is left to a
human.
**Supersedes:** none.

## 2026-08-28 — L3 response payload layouts (IDENTIFY, READ_DESC, GET_PARAM, GET_EVENT)

**Context:** `docs/protocol-l3.md` §3.1 describes these four responses in
prose only ("Returns protocol version, module type, descriptor length,
descriptor CRC-16"; "response carries value"; etc.) with no field widths
or order. Feature `specs/001-protocol-foundation` (FR-008) cannot encode
them faithfully without a fixed layout.
**Recommendation:** adopt concrete provisional layouts, little-endian per
§4 convention: IDENTIFY = u8 major, u8 minor, u8 module_type, u16
desc_len, u16 desc_crc; READ_DESC = u16 offset (echo), u8 len, u8[len];
GET_PARAM = u8 param_id, u8 scope, u16 value; GET_EVENT = u8 event_type,
u8 remaining_count, u8[] detail. Add them to `protocol/omgp-protocol.yaml`
and the §3.1 table in the same (T3, CODEOWNERS-reviewed) change.
**Ruling:** adopted as recommended — human, 2026-08-28. Provisional: the
GET_EVENT layout may be revisited when protocol-l3.md §6.4 (drain multiple
events per call?) is settled; that would be a superseding entry here.
**Supersedes:** none.

## 2026-08-28 — Backplane opcode payloads (BP_SLOT_MAP, BP_POWER, BP_ROUTE)

**Context:** `docs/protocol-l3.md` §3.1 gives BP_SLOT_MAP and BP_POWER in
prose only and marks BP_ROUTE "format TBD with routing hardware"; §6.1
questions whether BP_ROUTE belongs at L3 at all. Feature
`specs/001-protocol-foundation` (FR-009) must still exercise the opcode
dispatch path for every v1 opcode.
**Recommendation:** opaque passthrough — header codec plus verbatim
payload bytes, no field-level validation — so a future field-level codec
is a purely additive change with no wire-format break.
**Ruling:** adopted as recommended — human, 2026-08-28. Field-level
layouts remain open pending backplane hardware design (slot count, rail
set) and the §6.1 decision; expect a superseding entry per opcode.
**Supersedes:** none.

## 2026-08-28 — Test-only dependencies for feature 001 (test framework, mutation tool)

**Context:** GOVERNANCE.md §1 makes any new dependency a human decision
and OPERATING-POLICY §2 forbids agents introducing one without a
`needs-human` ruling. Feature `specs/001-protocol-foundation` needs a
C++ unit-test framework for a large codec suite and a mutation-testing
tool so the CI `deep-verify` job can fail (both stubs currently exit 0).
The alternative (hand-rolled harness + repo-local mutator) was offered.
**Recommendation:** no new dependencies (repo-local tooling).
**Ruling:** the recommendation was NOT adopted. Human, 2026-08-28: one
C++ test framework and one mutation-testing tool are approved, on
condition that each is open-source under an Apache-2.0-compatible
licence, pinned to an exact version, builds offline (vendored or
equivalent), and never becomes a host-core dependency. Specific tool
selection is delegated to the feature plan; introduction lands as its own
T2 slice (spec FR-032). Adopting a framework must keep the pipeline's
executed-check floor working (spec FR-033).
**Supersedes:** none.

## 2026-08-28 — Descriptor CRC-16 variant and scope (IDENTIFY desc_crc)

**Context:** `docs/protocol-l3.md` §3.1 says IDENTIFY returns a
"descriptor CRC-16" and §4.1 uses it for descriptor caching, but neither
names the CRC variant nor the bytes it covers. `protocol/omgp-protocol.yaml`
records `link_trunk.crc: crc16_ccitt_false` for trunk frames only.
**Recommendation:** CRC-16/CCITT-FALSE over the entire descriptor blob
exactly as served by READ_DESC — reuses the trunk's variant, for which a
C++ helper and Python reference already exist and are differentially
tested; record the variant in the YAML under the descriptor limits.
**Ruling:** adopted as recommended — human, 2026-08-28. Feature 001
provides `descriptor_crc()` in both implementations (spec FR-034); the
YAML/docs update travels with the FR-008 T3 slice.
**Supersedes:** none.

## 2026-08-28 — Protocol version after pre-release YAML additions

**Context:** feature 001 adds response layouts and the descriptor CRC
variant to `protocol/omgp-protocol.yaml`. `docs/protocol-l3.md` §4.2 says
minor versions are purely additive, but is silent on whether pre-release
draft completion counts as a version-worthy change.
**Recommendation:** stay at 1.0 — the draft ("provisional until exercised
by the virtual bus") is being completed, not extended; no deployed module
can observe the change.
**Ruling:** adopted as recommended — human, 2026-08-28. Minor-version
discipline begins at the first tagged protocol release; until then,
definition-file changes do not bump `protocol.minor`.
**Supersedes:** none.

## 2026-08-28 — L3 payload details not fixed by §3.1 (feature 001 defaults)

**Context:** implementing `specs/001-protocol-foundation` surfaced
details `docs/protocol-l3.md` §3–§4 leaves open beyond the layouts ruled
above (plan research R-11). Each has a safe default that the codecs adopt
now; the reviewer of the feature's Phase 1 PR is asked to rule inline.
**Recommendation (adopted as defaults):**
- Responses to SELECT_CHANNEL / SET_BYPASS / SET_PARAM are empty
  (acceptance); failures arrive as ERROR. (§3.2 says "responds
  immediately with accepted" and names no field.)
- GET_EVENT on an empty queue returns `event_type = 0x00` — a new
  `events.NONE` symbol — with `remaining_count = 0` and no detail.
- PING / IDENTIFY / GET_STATUS / GET_EVENT requests carry no payload.
- ERROR `detail` is optional bytes after the code, preserved verbatim.
- Required string records (NAME, MANUFACTURER) may be empty: the spec gives
  only an upper bound; a lower bound is host acceptance policy.
- POWER_TUBE `power_class` is 1–4 (T1–T4); 0 and >4 are rejected.
- READ_DESC response `len` ≤ 61 (64 − 3); the 28-byte module-bus chunk is
  a transport limit the codec does not enforce.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): ratified — all seven defaults stand as the ruling; future changes need superseding entries. The superseded pending text read, verbatim: "rule inline on the Phase 1 PR of feature 001, or append a superseding entry per item."
**Supersedes:** none.

## 2026-08-28 — Mutation kill-rate threshold for deep-verify

**Context:** `tools/mutate.cfg` carries `threshold_pct = 80`, the provisional
value from the feature-001 plan (research R-04: "tune after first real
run"). The first real run — Mull 0.34.0, diff scope = the descriptor
commit (`l3/l3_descriptor.*`, `l3/l3_utf8.hpp`), oracle = the three unit
binaries — measured a **62 % kill rate** (107 killed / 171 reached).
Survivors are dominated by mutants the unit tests cannot distinguish
(byte-shift/or operators in `get16` when test values have a zero high
byte, `assign_const` on report counters, boundary `<`/`<=` on values the
tests never place at the edge). The property tests would kill more but
are too slow per mutant at `-O0`. Lowering a gate threshold is a human
ruling (GOVERNANCE.md §1), not something the agent adjusts to go green.
**Recommendation:** keep 80 % as the target; set the enforced threshold
to 60 % now with the measured baseline recorded here, and raise it as
unit tests gain boundary cases (raising is agent-safe; lowering is T3).
Alternatively enforce 80 % immediately and accept that `deep-verify` is
red for this feature's PR until survivors are killed.
**Ruling:** closed 2026-09-03 (session Q&A) as superseded by the 2026-08-29 triage-gate ruling: no percentage is ever enforced; the whole-tree rate is a trend only.
**Supersedes:** none.

## 2026-08-28 — Mutation kill-rate threshold: corrected measurement

**Context:** the 62 % in the previous entry was measured before the
harness scoped mutants correctly — Mull's own `gitDiffRef` filter keeps
mutants in *modified* files and drops every mutant in files the diff
*adds*, so that run had scored `tools/canonical.cpp` mutants against the
descriptor unit tests. With scoping done by `tools/mutate.sh` from
`git diff -U0` (new files included) the descriptor commit measures
**76.8 % (265 killed / 345, 80 survived)**; survivors are boundary
comparisons (`<`→`<=`, `>`→`>=`) and `assign_const` on report counters
in `l3/l3_descriptor.cpp` and the UTF-8 byte-class bounds in
`l3/l3_utf8.hpp`.
**Recommendation:** keep 80 % as the enforced threshold — the gap is
small and every survivor names a missing boundary test; killing them is
ordinary agent work (CLAUDE.md working agreements: "kill surviving
mutants rather than chasing line %"). Enforce on `deep-verify` from
T062 onward.
**Ruling:** closed 2026-09-03 (session Q&A) as superseded by the 2026-08-29 triage-gate ruling, with the entry above.
**Supersedes:** the previous entry's measurement and its 60 % suggestion.

## 2026-08-29 — trunk-link-layer.md §8 bridging bullet reads as self-contradictory

**Context:** raised by review on PR #13. `docs/trunk-link-layer.md` §8 says the
backplane "holds the trunk response until the module answers or its
module-bus timeout (5 ms) expires, whichever is sooner — but must always
respond on the trunk within T_resp" (200 µs). Read literally, a response
cannot both wait up to 5 ms and meet a 200 µs deadline. The intended
behaviour is unambiguous elsewhere (constitution Principle VII; the same
bullet's next clause: "if the module transaction is still in flight, the
backplane answers `ERROR: busy` … MUST NOT stall the trunk"): the backplane
answers on the trunk within T_resp *every time* — with the module's reply
if it is already available, otherwise with `ERR_BUSY` — while the module-bus
transaction continues autonomously under its own 5 ms timeout and the host
retries later. The "holds the trunk response" phrase is the misleading part.
**Recommendation:** reword the bullet to: "Frames whose L3 node ID belongs
to one of the backplane's slots are translated to module-bus transactions.
The backplane MUST answer on the trunk within T_resp on every poll: with the
module's reply if it has arrived, otherwise `ERROR: busy` (the host retries
later). The module-bus transaction proceeds independently under the 5 ms
module-bus timeout; the backplane never waits on I2C while the trunk is
waiting on it." No change to timing values or codec behaviour.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): rewording adopted as recommended; docs/trunk-link-layer.md §8's first bullet is amended in the same PR (CODEOWNERS review is the ruling's gate). The landed text also carries the recommendation's forward-progress clause (`ERR_BUSY` never abandons the module-bus transaction) and two scoping sentences added per red-team review on #122: the MUST applies to accepted polls only (§4 silent discard stands), and an `ERR_BUSY` answer is a valid response for §7's failure accounting. The superseded pending text read, verbatim: "the trunk document is a human-ruling artefact; not edited by the agent." AUTHORISATION RECORD (review round 4 on #122): the maintainer directly instructed the session agent to prepare this §8 amendment as part of the 2026-09-03 rulings PR — a ONE-OFF authorisation exercised through a CODEOWNERS-gated PR the maintainer reviews; it does not generalise. Whether OPERATING-POLICY §2 should gain a matching carve-out is the maintainer's own decision, in the policy, by their own hand.
**Supersedes:** none.

## 2026-08-28 — CodeQL and dependency review become required checks

**Context:** GOVERNANCE.md §2 listed "CodeQL + dependency review" as a
gate, but branch protection on `main` required only `ci-gate`, and the
security workflow's jobs cannot be wired into `ci-gate` (different
workflow). On PR #15 the code-scanning results check was red while the
PR was mergeable — the doc and the mechanism disagreed.
**Recommendation:** make the checks required in branch protection
(`CodeQL` = GitHub's code-scanning results check, encoding "no new alert
at or above the configured severity"; `codeql` and `dependency-review` =
the security workflow's jobs), accepting that protection now names four
contexts instead of one. Alternatives considered: moving the security
jobs into ci.yml (permission and schedule differences); leaving them
advisory (a security finding would never block a merge).
**Ruling:** adopted — human, 2026-08-28 ("1"). Applied the same day via the
API: required contexts `ci-gate, CodeQL, codeql, dependency-review`,
`strict` (branch up to date) kept `true`; review count, CODEOWNERS and
force-push settings untouched. Consequence: PRs are blocked by vendored
third-party alerts until `codeql-ignore-third-party.patch` lands, and
`--admin` merges still bypass (enforce_admins is off — see §7).
**Supersedes:** none.

## 2026-08-29 — Mutation gate: per-survivor triage replaces the kill-rate threshold

**Context:** the two 2026-08-28 entries above asked for a percentage
(60 % / 80 %) to gate `deep-verify`. Measured on the whole of `l3/`
(Mull 0.34.0, unit binaries as oracle) the survivors split into three
kinds a percentage cannot tell apart: bounds the tests never place at
the edge (a missing test), mutations no observable behaviour can
distinguish (equivalent), and error-path minutiae where a test would
assert an implementation detail. A threshold passes a PR that adds an
untested branch as long as the rest of the file is well covered, and
fails a PR that adds one equivalent mutant to a small file.
**Recommendation:** none needed — direct human ruling.
**Ruling:** adopted — human, 2026-08-29. Percentage gating is the wrong
policy for this codebase. Every surviving mutant on the feature-001
code is triaged into exactly one of: (a) missing test — write the test
that kills it; (b) equivalent — labelled on its source line
`// mutant-ok(equivalent): <one line>`; (c) accepted — error-path
minutiae not worth a test, `// mutant-ok(accepted): <one line>`. The
gate is **zero survivors without a label** on changed lines
(`tools/mutate.cfg [policy] max_unlabelled_survivors = 0`,
`label_categories = equivalent accepted` — T3 constants, never lowered
to get green). The whole-repo kill rate is reported as a trend
(`mutation-trend:` line; nightly) and is never gated. The triage of the
existing survivors is recorded in the PR #15 body per CLAUDE.md rule 11.
Implemented in `tools/mutate_report.py` / `tools/mutate.sh`.
**Supersedes:** both 2026-08-28 "Mutation kill-rate threshold" entries
(their measurements stand as history; their pending rulings are closed).

## 2026-08-29 — Feature label ids: `feature:f1-codecs` … `feature:f5-cli`

**Context:** CLAUDE.md and OPERATING-POLICY §2/§4a say PRs and task
issues carry `feature:<id>` but never define `<id>`; `tools/gh-setup.sh`
creates `feature:f1-codecs`, `feature:f2-link`, `feature:f3-core`,
`feature:f4-simrig`, `feature:f5-cli`, while Spec Kit numbers feature
directories `specs/001-…`. The first agent PRs used `feature:001` in
prose and could not be labelled at all because the labels had not been
created (setup obligation GOVERNANCE §7 item 3, run 2026-08-29).
**Recommendation:** use the `gh-setup.sh` ids as the canonical labels
and map Spec Kit directories to them (001-protocol-foundation →
`feature:f1-codecs`); adding a feature means adding its id to
`gh-setup.sh` in the same PR as its spec directory.
**Ruling:** adopted — human, 2026-08-29 ("use feature:f1-codecs"). PRs
#15 and #16 relabelled accordingly.
**Supersedes:** none.

## 2026-08-29 — Trunk §4: a single invalid escape aborts the frame

**Context:** `docs/trunk-link-layer.md` §4 discards a frame at "≥ 8
consecutive stuffing violations" but never says how fewer than eight
decode. Feature 002 (trunk link layer) needs the host-core and Python
frame parsers to agree byte-for-byte, so the rule must be exact.
**Recommendation:** any invalid escape (`0x7D` followed by anything but
`0x5E`/`0x5D`) aborts the frame immediately, resynchronising on the next
FLAG; the "8" is read as a bound on how long a receiver may keep consuming
a babbling stream before abandoning the current frame, not as a tolerance.
**Ruling:** adopted — human, 2026-08-29 (feature 002 clarification Q1,
option A). Spec FR-002. The trunk document's wording could say so
explicitly; that edit is a human's (T3).
**Supersedes:** none.

## 2026-08-29 — Trunk §7: BUS_FAULT means every enrolled node SUSPECT at once

**Context:** §7 declares BUS_FAULT "if all nodes fail simultaneously"
without defining failure or saying whether one enrolled node counts.
**Recommendation:** BUS_FAULT when every enrolled node (HEALTHY, SUSPECT or
OFFLINE — never UNKNOWN) is SUSPECT or worse at the same time; a single
enrolled node counts as all, because the fallback re-probe — not the node
count — is what distinguishes a dead node from a dead bus. Declared once
per episode with one alert.
**Ruling:** adopted — human, 2026-08-29 (feature 002 clarification Q2,
option A). Spec FR-024.
**Supersedes:** none.

## 2026-08-29 — Trunk §7: after BUS_FAULT, alternate probe rates; the answering rate wins

**Context:** §7 says the host "re-probes at the fallback bit rate, and
surfaces a system alert" — nothing about retrying the reference rate, how
long, or what clears the fault.
**Recommendation:** while BUS_FAULT is declared, enrolment probes alternate
between the reference and fallback bit rates; the first valid response at
either rate clears the fault exactly once (recovery notification) and that
rate becomes the rate in use until the layer above changes it. Diagnoses
both "wrong rate" and "cable reconnected" with one policy.
**Ruling:** adopted — human, 2026-08-29 (feature 002 clarification Q3,
option A). Spec FR-026.
**Supersedes:** none.

## 2026-08-30 — Deep-verify mutation gate: pure-interface headers can never produce a mutant

**Context:** PR #91 (T007, `link/clock.hpp` + `link/byte_wire.hpp`) failed the
`deep-verify` / `Diff-scoped mutation` CI job: `tools/mutate.sh --diff
origin/main --require` reported `mutation: scope: link/byte_wire.hpp
link/clock.hpp` then `mode=diff ... mutants=0` and failed with "scope is
non-empty but Mull generated no mutants — failing (blind spot:
instrumentation is not reaching the code)" (`tools/mutate_report.py`).
Root cause: both files are pure abstract interfaces — every member is a
`= 0` pure-virtual declaration, no function body anywhere in either file.
Mull mutates operators/expressions inside function bodies; a file with none
can never yield a mutant regardless of which test binaries run, how the
diff-scoping ranges are computed, or whether a consumer/test includes the
header (confirmed: PR #91's follow-up commit added
`tests/unit/test_link_interfaces.cpp`, exercising both interfaces under
ASan/UBSan, and the gate still failed the same way — the body that would
need to move is in the *test*, not the *header*). This is structurally
different from the blind spot the check exists to catch (a real bug or
misconfiguration silently excluding mutable code from instrumentation) —
it is a class of file, not a class of bug, and any future PR touching only
declaration-only interface headers (`link/`, `l3/`, `core/`) hits the same
wall.
**Recommendation:** a narrow, explicit, per-file opt-out — `//
mutation-exempt(no-body): <justification>` anywhere in the file, checked
by `tools/mutate_report.py` only on the "no mutants in a non-empty scope"
path and only when every file named in the diff's scope ranges carries the
marker (any changed file in scope without one still fails the existing
way, so real blind spots on files that do have executable code stay
caught). Reviewed like `mutant-ok`, just at file granularity, so a human
sees and can dispute the claim "this file has no mutable code" in the PR
diff. Does not touch `tools/mutate.cfg [policy]`'s T3 constants
(`max_unlabelled_survivors`, `label_categories`) — those are unchanged and
still gate every file that does contain logic.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): ratified as implemented; the per-file marker is the mechanism. The superseded pending text read, verbatim (quoted per review on #122 so the prior wording survives byte-for-byte): "Implemented as the safe default per CLAUDE.md (\"implement nothing speculative... proceed only if a safe default exists\"): `tools/mutate_report.py` (`NO_BODY_EXEMPT`, `exempt_reason`), markers added to `link/clock.hpp` and `link/byte_wire.hpp`, doc comment in `tools/mutate.sh`. If a human ruling instead prefers, e.g., excluding declaration-only files from `scope_dirs` matching entirely, or a tree-wide static check that a file has zero function bodies (removing the need for a per-file marker), that should supersede this entry."
**Supersedes:** none.

---

## 2026-08-30 — T010 (MockWire) is scheduled before the Deframer it must call

**Question:** `specs/002-trunk-link-layer/tasks.md` places T010 (`tests/support/`
`FakeClock` + `MockWire` skeleton, issue #28) in Phase 2/Foundational, but
`contracts/mock-wire.md` requires `MockWire::transmit` to deframe every frame "with
the real `Deframer`" — and the `Deframer` is T022 (issue #40), Phase 3/US1, two
phases later. T010's own Out-of-scope forbids stubbing framing in `tests/support/`.
Found live: the dispatch agent claimed #28 (runs 33332211854, 33332538294), verified
`link/frame.*` does not exist, implemented nothing, and escalated `needs-human` with
this analysis — the contradiction is in the plan artefacts, not the story content.
**Options:** (1) pull T022 (and its Python-first US1 predecessors) ahead of T010 —
drags the whole vector/golden-commit chain before Phase 2 closes; (2) split T010
(skeleton + `Silence` now, `Respond` after T022) — two PRs and a contract amendment;
(3) re-slot T010/T011 after T022 — nothing in US1 consumes `MockWire` (its tests are
codec-level: vectors, torture corpus, fuzz); the first consumer is US2 (T028+).
**Recommendation:** (3), as the smallest coherent change: no contract edit, no task
split, US1 critical path unchanged.
**Ruling:** human, 2026-08-30 ("do it", this session): option (3). tasks.md dependency
notes amended in the same PR; issue #28 re-queued with `- #40 (T022)` as its blocking
dependency (promote-queued releases it when #40 closes); #29 (T011) already chains
behind #28. US1 stories no longer list #28/#29 as blockers.
**Supersedes:** none.

## 2026-08-30 — T013: torture-corpus `Element` shape and `frames` parameter meaning

**Context:** implementing `tools/refimpl/test_torture.py` (T013, issue #31) against
`torture.py`'s not-yet-written contract surfaced two mismatches between
`specs/002-trunk-link-layer/contracts/link-python.md` and `data-model.md` §11 that the
test's exact assertions must pick one reading of:
(1) contracts/link-python.md types `Element` as a flat 4-tuple `(stream: bytes,
expected: list[Frame], expected_discards: int, recipe: str)`; data-model.md gives a
richer shape (`seed`, a `segments: [{kind, bytes}]` list, and `expected_discards:
{reason: n}` as a per-reason tally). Neither document says the two are the same object
described at different detail, and the acceptance criteria (issue #31, sourced verbatim
from contracts/link-python.md's own "pytest" section) name exactly `stream`, `expected`,
`expected_discards`, `recipe` — never `segments` or a per-reason dict.
(2) `corpus(seed, frames: int = 10_000, ...)` — whether `frames` bounds the corpus's
total *element* count (valid + corrupted) or only its count of *valid, deliverable*
frames (SC-002: "a torture corpus of at least 10,000 frames with at least 1,000
corruptions of every class" reads corruptions as additional to, not part of, the
10,000). The issue's own enrichment comment flagged this second point for a human
second look; the releasing comment accepted the reading below without objecting but
asked for it to be rechecked at PR time.
**Recommendation:** (1) `Element` is a flat one-corruption-per-element record with
exactly the four contract fields — `stream` is the complete byte sequence for that
element (a lone valid encoded frame, or one corrupted rendering of one), `recipe` is
either `"valid"` or one of the eight corruption-class names, and `expected_discards` is
a single int (0 for a valid element, else the discard count that stream produces) —
matching the differential's own description in data-model.md §11 ("compares … the
total discard count"), not a per-reason dict. `segments`/per-reason tallying is
`torture.py`'s (T024) internal generation detail, not part of the public `Element`
contract this test pins. (2) `frames` counts delivered/valid frames only; total corpus
size is `frames` valid elements plus at least `per_class` corrupted elements per class
(≥ 8 × `per_class` beyond `frames`). `test_torture.py` asserts against this reading only
(sum of `len(element.expected)` ≥ `frames`; per-class tally of `recipe` ≥ `per_class`),
not against total element count.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): both readings ratified (flat four-field Element; frames counts delivered/valid frames). The superseded pending text read, verbatim (quoted per review on #122): "safe default implemented per CLAUDE.md (\"implement nothing speculative … proceed only if a safe default exists\"); flagged for the human review this issue's releasing comment already asked for, at PR time for #31." — this ruling is that review.
**Supersedes:** none.

---

## 2026-08-30 — Splitting a write-first test task from its implementation turns the merge gate red

**Question:** spec-002's decomposition puts write-first test files and the module they
import/include in separate issues two phases or several tasks apart (T012 vs T018,
T013 vs T024, T014–T017 vs T022). A bare `import`/`#include` of the missing module
fails pytest collection (or the C++ build) for the WHOLE tree, so the test task's PR
turns `ci-gate` red by design — incompatible with the green-CI merge gate. Observed
twice live: PR #99 (T012) and PR #100 (T013), each triggering a ci-failure-router
auto-fix cycle that resolved it by implementing the partner task in-attempt.
**Options:** (1) `pytest.importorskip` guards in write-first Python test files —
Python-only; a C++ test referencing a nonexistent header cannot skip, it cannot
compile; (2) accept per-pair router bundling as the mechanism — works, but collapses
the decomposition by accident each time and burns an auto-fix cycle; (3) make each
test+implementation pair ONE dispatch unit: one PR, test commits first with the
recorded failing run as rule-8 evidence, then the implementation, closing both issues
— the pattern PR #94 (T008+T009) already used cleanly, and consistent with CLAUDE.md's
"prefer small vertical slices" working agreement.
**Recommendation:** (3).
**Ruling:** human, 2026-08-30 ("do it", this session): option (3). tasks.md Phase-3
preamble and "Within Each User Story" amended; DEFINITION-OF-READY gains the
"Test-first pairs are one dispatch unit" section; the enricher is instructed to mark
partner stories as same-PR siblings; US1's remaining pair (T014–T017 + T022,
issues #32–#35 + #40) marked as one unit on the issues.
The working precedent for option (3) is PR #94 (T008+T009): both commits pushed
together, green throughout. PR #99 (T012+T018) and PR #100 (T013+T024) are NOT that
shape — each pushed its test commit alone, went red, and the second commit came from
an option-(2) router auto-fix cycle, accepted retroactively; they MOTIVATED this
ruling rather than exemplify it (red-team on PR #101, 2026-08-30). Accordingly the
unit is pushed ONCE, complete: the failing state exists only in local commit history,
evidenced by the recorded failing run in the PR body. Pushing the test commits alone
recreates the incident — and for C++ pairs a missing header aborts the entire native
build stage (every later pipeline stage with it), a larger blast radius than Python's
collection error.
**Supersedes:** none.

---

## 2026-08-31 — Agent approval below T3 (verdict-gated)

**Context:** every merge required one human review; with the WIP-cap-1 pipeline the
human review became the throughput bound for low-risk agent PRs. Green checks alone
were demonstrably insufficient to replace it: PRs #94, #99 and #100 were fully green
on every required check while the advisory Claude review then found real HIGH
defects (byte_time_us(0) UB; the Deframer TooLong-clobber phantom-frame bug; torture
corpus class mislabeling). In all three, the REVIEW was the control that worked.
**Recommendation:** allow the required approval to be satisfied mechanically, but
only by the control that worked: a clean machine-readable review verdict
(`VERDICT(review): clean @ <head sha>`, plus `VERDICT(red-team)` at T2) for the
exact pushed head, for `agent-authored` PRs only, fail-closed on anything
unresolved. Recommended starting tier: 1, extending to 2 after a month of verdict
accuracy per GOVERNANCE §6.
**Ruling:** human, 2026-08-31 ("do it at tier 2", this session):
`auto_approve_max_tier: 2` from the start — the T1 staging recommendation was
considered and overridden; the accepted risk is a reviewer miss on a clean verdict
at T2 (protocol-critical paths), named here with #94/#99/#100 as the evidence that
findings-bearing PRs are NOT approvable under this gate (all three carried
findings, so none would have auto-approved). Mechanics: claude-review reviews every
agent PR per push (`synchronize`) and emits the verdict; a separate minimal-
permission workflow (`agent-approve.yml`) approves as github-actions[bot]
(distinct from the authoring claude[bot]). Hardened per the Copilot review on
#103 (2026-08-31): the approval workflow triggers on `issue_comment`, so the
DEFAULT-BRANCH definition runs and its inputs (risk-tier resolver, the knob)
come from the default branch — a same-repo PR cannot rewrite the gate in its
own diff (pull_request-triggered workflows run the PR's version and never hold
approval logic); verdicts are accepted only from claude[bot] exactly, and only
as the final non-empty line of the comment (a quoted verdict token mid-comment
never counts); the bot dismisses its own stale approvals when the head
moves and never touches a human review; T3 is never auto-approved; CODEOWNERS
paths still require the owner; the merge click remains human (GOVERNANCE §1).
Kill switch: `auto_approve_max_tier: -1` or disable the workflow. Monthly review
(§6) tracks auto-approved PRs later found defective; sustained misses lower the
tier.
**Supersedes:** none.

---

## 2026-08-31 — Model tiers for agent workflows

**Context:** every Claude CI workflow ran claude-code-action's default model
(claude-sonnet-5, verified in run logs; no workflow set a model). With approvals now
gated on review/red-team verdicts (ruling above), the quality of the judgement loops
directly bounds what can merge with one human click.
**Recommendation:** run the judgement-heavy, low-volume loops on claude-opus-5 —
claude-review (backs approvals), red-team (both modes), story-enrich (planning:
decomposition + tier prediction), agent-converge-audit (weekly spec drift),
agent-triage (failure diagnosis) — and keep the high-volume implementation loops
(agent-dispatch implement, ci-failure-router auto-fix, claude-mention) on the
default: their output passes through the full mechanical gate stack plus the
now-opus reviews, so extra model cost buys less there. Pinned per workflow by a
wiring test so the split is a reviewable diff, not a drift.
**Ruling:** human, 2026-08-31 ("lets use higher models on critical areas, planning,
reviews etc", this session): adopted as recommended. Assumed until the first run:
claude-opus-5 is available to the CLAUDE_CODE_OAUTH_TOKEN subscription — if a run
fails on model access, the flag is the one-line revert.
**Supersedes:** none.

---

## 2026-08-31 — SC-008's "exactly 142 bytes" worst-case frame is unreachable

**Context:** dispatching #38 (T020, `frame_*` golden vectors), the agent proved the
`frame_worst_stuffing` acceptance criterion unsatisfiable and escalated `needs-human`
without landing anything: spec.md SC-008 demanded a 142-byte wire frame, but
`docs/trunk-link-layer.md` §4's layout makes `ctrl` (low nibble ≤ 0x3: response, retry,
seq only) and `len` (≤ 0x40) structurally incapable of requiring stuffing — so at most
68 of the 70 unstuffed body bytes can escape, ceiling 140. Verified independently by
execution: an exhaustive sweep of ALL 4,177,920 legal frames with the vector's defined
64 × 0x7E payload (every dst 0x00–0xFE × src × response × retry × seq) gives a maximum
of **139 bytes** (e.g. dst = src = 0x7D); the agent's own brute force found the same
number. 142 = `kMaxWire`, the conservative buffer-sizing formula
`2 + 2 × (4 + 64 + 2)` — a bound, conflated in SC-008 with an achievable length.
**Options:** (a) correct SC-008 and the contract row to the measured achievable
maximum (first measured 139 for the all-0x7E payload; final 140 — see Ruling; bound
stays 142, untouched); (b) keep "142" reworded as the sizing bound only — leaves the vector's
expected length unstated, the exact ambiguity that cost this dispatch cycle;
(c) make `ctrl`'s reserved bits usable so 142 becomes reachable — a wire-protocol
change in service of a test vector.
**Recommendation:** (a).
**Ruling:** human, 2026-08-31 ("do it", this session): option (a), with the number
settled by two rounds of execution. First pass set the target to 139 (the exhaustive
maximum for the vector's then-specified all-0x7E payload). The Opus review of PR #104
(finding 4) conjectured from CRC affinity that 140 — the structural ceiling — is
reachable with a mixed 0x7D/0x7E payload; confirmed by execution: dst = src = 0x7D,
response = 1, retry = 1, seq = 11 with the payload recorded in
contracts/frame-vectors.md yields CRC 0x7D7E (both CRC bytes escape) → exactly
140 wire bytes. Final ruling: SC-008 says 140 bytes / 1.40 ms with that pinned frame
as the vector; "legal" is scoped as encoder-legal (dst ≠ 0xFF) — a §5-conformant
trunk address plan yields less; `kMaxWire = 142` stays the untouched sizing bound.
tasks.md T014, plan.md and research.md R-02/R-09 stale "142 on the wire" claims
corrected in the same PR (review findings 1 and 3). Issue #38's acceptance criteria
pin the same frame; the story is re-released; the `tests/vectors/` commit remains
human-triggered (CLAUDE.md rule 9).
Round three (review pass 3 on PR #104): the review correctly flagged that the
ceiling sentences were scoped only to encode — a RECEIVED frame may carry reserved
`ctrl` bits (spec Edge Cases) and an escaping `ctrl` makes 69 escapable bytes, a
naive wire length of 141 —
but its 141 receive-path ceiling overclaimed: CRC-16/CCITT-FALSE's generator has the
factor x+1, so CRC parity follows message parity, constant across every
all-escapable body; the four both-CRC-bytes-escaping values are even-weight while
that class is odd — for EVERY body in the class, by construction (review pass 4
re-derived the same proof independently: G(1)=0 since 0x1021 has weight 4; the
0xFFFF init flips 16 bits, preserving message parity; so codeword weight is even and
CRC parity equals message parity, which is 403 mod 2 = odd for every 141-candidate
body, while all four both-escape CRC values have popcount 12, even). The 24k-body
corner-combination run corroborates (one parity class observed, zero hits) but is
NOT the warrant — at ~1.46 expected unconstrained hits, zero hits would also occur
~23% of the time if the claim were false. 141 (wire length; 69 escapable bytes) is
unreachable; 140 is the wire maximum on both paths. The six affected sentences
(four from round three, two more in research.md R-02 found by review pass 4) are
now scoped accordingly.
**Supersedes:** none.

---

## 2026-08-31 — A bot approval satisfied require_code_owner_reviews (live gate bypass)

**Context:** the first live auto-approval (github-actions[bot] on PR #104, per the
"Agent approval below T3" ruling) produced `reviewDecision: APPROVED` and
`mergeState: CLEAN` on a PR that changed two CODEOWNERS-listed paths
(`docs/OPEN-QUESTIONS.md`, `specs/002-trunk-link-layer/tasks.md`) with
`require_code_owner_reviews: true` on `main`. The design assumption stated across
that ruling — "a bot approval never satisfies code-owner review" — was falsified by
the live event: the merge button went green with no human review. Demonstrated, not
theoretical. (Merge itself still required a human click; auto-merge is disabled.)
**Recommendation:** make the gate independent of GitHub's approval-counting
semantics: `agent-approve` refuses to approve any PR whose changed files match any
CODEOWNERS pattern (patterns read from the default-branch checkout; unreadable
CODEOWNERS refuses too — fail closed), so owned paths always reach the owner
unreviewed-by-bots. Also enable `dismiss_stale_reviews` on `main` as the platform
brace behind the gate's own stale-approval dismissal.
**Ruling:** human, 2026-08-31 ("do it", this session): adopted.
`dismiss_stale_reviews` enabled (verified true). The fail-closed check lands in
`agent-approve.yml` with harness cases for exact, `**`, directory and root-file
patterns plus the unreadable-file path. The risk-score T3 regex is deliberately NOT
extended to `specs/` (agents are sanctioned to produce those artefacts; with this
fix, owned specs paths cannot auto-approve regardless of label — the label gap is
accepted and revisitable).
**Supersedes:** none (extends "Agent approval below T3", same date).

---

## 2026-08-31 — Deframer must discard, not deliver, a frame addressed to reserved dst 0xFF

**Context:** CI run 33432903844 (PR #108, `ci-failure-router` auto-fix) failed
`deep-verify`'s `fuzz_frame` target after only 13,618 runs: `fuzz: fuzz_frame ...
findings=1 exit=77`, `ERROR: libFuzzer: deadly signal`. `tests/fuzz/fuzz_frame.cpp`
asserts that any frame the `Deframer` delivers must re-encode via `encode_frame` to the
same fields (round-trip stability) — a property neither the contract nor
`docs/trunk-link-layer.md` states explicitly but that any frame codec needs to hold, and
that the vectors/property tests never exercise because they deliberately exclude `dst ==
0xFF` from every frame they generate (`tests/property/test_link_resync.cpp:34`,
`test_link_stuffing.cpp:40`, `tools/refimpl/torture.py:53`). Root cause: `encode_frame`
refuses `dst == 0xFF` (`Status::ReservedAddress`, trunk §5: "MUST NOT be used in v1"),
but the `Deframer`'s `on_flag()` never checked the address — a wire frame carrying it
(bit corruption, or a future sender ignoring the rule) was delivered as a `FrameFields`
that `encode_frame` then refused, tripping the fuzz harness's own
`__builtin_trap()`. Identical gap in the Python reference (`tools/refimpl/omgp_link.py`
checked `_RESERVED_DST` only in `encode_frame`, not `_on_flag`), confirming the bug
predates the C++ port (frame.cpp's own header comment: "Ported 1:1 from ...
omgp_link.py"). Neither `docs/trunk-link-layer.md` §4's discard list (`BadCrc, BadLength,
≥8 stuffing violations`) nor §5's reserved-address clause say what a *receiver* must do
with an incoming `dst == 0xFF` frame — §5 only constrains transmission.
**Recommendation:** treat receipt of `dst == 0xFF` the same as any other structurally
invalid frame: discard it silently and count it, mirroring the encode-side refusal
instead of contradicting it. Add `Discard::ReservedAddress` (new last entry before
`COUNT`, preserving existing indices 0-3) to both `link/link_types.hpp` and
`tools/refimpl/omgp_link.py`'s `stats` dict; `Deframer::on_flag`/`_on_flag` check `dst ==
0xFF` immediately after the CRC check passes (so a corrupted-CRC frame that happens to
decode to `dst == 0xFF` is still counted `BadCrc`, not `ReservedAddress`) and discard
before incrementing `delivered`.
**Ruling:** adopted as the safe default per CLAUDE.md ("implement nothing speculative …
proceed only if a safe default exists"); this is the minimal change that restores the
codec's round-trip invariant without touching `protocol/omgp-protocol.yaml`,
`tests/vectors/`, or the trunk document itself (human-ruling artefacts, untouched).
Implemented in `link/frame.cpp`, `link/link_types.hpp`,
`tools/refimpl/omgp_link.py`, with new unit/pytest coverage
(`tests/unit/test_link_frame.cpp`, `tests/unit/test_link_types.cpp`,
`tools/refimpl/test_link.py`) written first and confirmed red before the fix. Pending a
human second look: whether `docs/trunk-link-layer.md` §4's discard list should name this
reason explicitly (a documentation edit only, no behaviour change) — left to a human as
that document is a human-ruling artefact.
**Supersedes:** none.

---

## 2026-08-31 — workflow_run events are not delivered for auto-fix pushes: the router cannot see its own attempt's failure

**Context:** PR #108's auto-fix (attempt 1) pushed commit 58e4e91; the resulting `ci`
run failed deep-verify (9 unlabelled mutation survivors) at ~21:10 — and NO
`ci-failure-router` run was created for it, so attempt 2 never fired and the PR
stalled red at `auto-fix-1`. The only router run near that time was for an unrelated
`main` event. Root-cause hypothesis (consistent with every observation): the auto-fix
agent pushed using the checkout's persisted `GITHUB_TOKEN` credentials — the same
mechanism that made the push's `synchronize` actor `github-actions` (the bug PR #109
patches around in allowed_bots) — and GitHub suppresses `workflow_run` chaining off
runs originating from such pushes. Net effect: the router's core loop (fix → push →
re-run CI → route the result) silently loses exactly the failures it exists to route.
A manual `gh run rerun <ci-run> --failed` was tried as remediation and DID NOT work:
the rerun completed (failure, 21:32) and produced no router run either — re-runs are a
second suppressed delivery path (demonstrated, not hypothesized). With no
workflow_dispatch trigger on the router, attempt 2 currently cannot fire by any
existing mechanism.
**Options:** (a) `persist-credentials: false` on the router autofix job's checkout, so
the agent's `git push` uses the claude App token — fixing the actor at the source
(synchronize events then run as claude[bot], already in allowed_bots) AND restoring
workflow_run chaining; (b) a scheduled router sweep (e.g. 2-hourly) that scans open
agent PRs for a failing required check with no fresh attempt marker and routes them —
a delivery backstop independent of event semantics; (c) both — (a) as the fix, (b) as
the belt, mirroring the dispatcher's own nudge+cron pattern.
**Recommendation:** (c). (a) alone leaves any future event-suppression variant
undetected; (b) alone leaves the first ~2 hours dark. After the rerun evidence, (b)'s
sweep is not a belt but the only delivery path that does not depend on
`workflow_run` semantics at all.
**Ruling:** (c), 2026-09-02 — human, both parts implemented in `ci-failure-router.yml`.
(a) the `autofix` checkout takes `persist-credentials: false`, so the agent's push carries
the Claude App token. (b) a `sweep` job on a 2-hourly cron scans open agent PRs for a
failed `ci`/`security` run at the current head with no `ci-failure-router sha=<sha>
pass=<n>` marker and re-dispatches the router for it via `workflow_dispatch`
(input `run_id`), which doubles as the manual path for a suppressed failure. The sweep
decides NOTHING: `route` holds the bounds and escalation for both entry paths, which is
why `route` now reads the failed run from the API when no event delivered one, and
`autofix` reads the branch/sha/run from `route`'s outputs rather than the event context.
Regression cover: `test_ci_failure_router_delivery_backstop` and the persist-credentials
assertion in `test_ci_failure_router_wiring` (tools/refimpl/test_workflow_scripts.py).
NOT EXAMINED: neither part is demonstrated against live GitHub — the delivery semantics
that caused this entry cannot be exercised in the mocked harness, so the first real
auto-fix push after this change is the evidence that (a) works.
**Supersedes:** none (extends the PR #109 findings; same date).

---

## 2026-09-01 — MockWire (T010) design choices: Respond's answer, wildcard-script ordering, and deferred-REQUIRE capacity checks

**Context:** review on PR #111 (T010, `tests/support/mock_wire.{hpp,cpp}`) flagged three
`MockWire` decisions as unrecorded interpretations rather than code defects, per
CLAUDE.md's rule that spec ambiguity is resolved here, not in a code comment.
(1) `contracts/mock-wire.md`'s `Kind::Respond` says "the node's `RequestHandler`
(usually a real `Responder`) answers" — but neither `RequestHandler` nor `Responder`
exists yet (`Responder` is US2/T031). `schedule_respond()` instead echoes the request
payload back to the sender as its own deterministic answer.
(2) `next_step()` reads an exhausted per-node script as falling through to the shared
`node == 0xFF` wildcard script before the documented default (`Respond`,
`TRUNK_T_turn_min_us`) applies; the contract's "an exhausted script behaves as Respond
with the default delay" is also readable as own-script exhaustion going straight to the
default, with `0xFF` only covering nodes that never had a script at all.
(3) Three "never a silent drop" checks that used to be plain `REQUIRE` at the point of
failure (RX-queue capacity, transcript capacity, `encode_frame` refusing a `Respond`
answer) all run on the call stack of `transmit()` — which `Master`/`Responder`
(T028/T031) call, and which `link/CMakeLists.txt` builds with `-fno-exceptions`. A
`REQUIRE` thrown from there would unwind through those frames, which is undefined
behaviour and loses the diagnostic exactly when it fires. Fixed by recording a
`fault_` message instead and `REQUIRE`-ing it drained at the next `advance_to()` call
(always on the test's own stack) — but this defers the failure by up to one
`advance_to()` step rather than reporting the instant an overflow occurs, which
pressures the contract's "overflow is a REQUIRE failure" wording.
**Recommendation:** (1) keep the echo as the interim `Respond` answer — it is the
smallest thing that makes `Respond` usable before `Responder` exists, and T034 already
plans to replace the mock's per-node handling with a real `Responder`; no contract
change needed, just this record of the interim behaviour. (2) keep own-script →
wildcard → default as the combined per-node sequence (implemented, `mock_wire.cpp`'s
`next_step()`) — it lets a wildcard script express rig-wide default behaviour (e.g. "every
node responds late unless scripted otherwise") without every test authoring a
17-element per-node script; if a future test needs "wildcard applies only to
never-scripted nodes", that is a distinguishable, additive change (an `own_script_set`
flag), not a revert. (3) accept the deferred-REQUIRE reading of "overflow is a REQUIRE
failure" — a failure that fires with a one-`advance_to()`-call lag but before the test
draws any conclusion from the wire's state is still "the test fails and says why", which
is what the contract clause protects against (a silent drop the test never notices).
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): all three defaults ratified (interim echo until T034; first-matching-step order; deferred REQUIRE on capacity). The superseded pending text read, verbatim (quoted per review on #122): "Implemented as the safe default per CLAUDE.md (\"implement nothing speculative … proceed only if a safe default exists\"); T011 (#29) and T028/T031 should be written against these three readings, or a superseding entry should replace them first." That instruction stands and is forward-looking: T011/T028/T031 are unimplemented at this head and are TO BE written against these readings.
**Supersedes:** none.

---

## 2026-09-02 — `Step::count` (`uint16_t`) cannot represent `Kind::Rate`'s bit-rate values

**Context:** review on PR #111 (T010, `tests/support/mock_wire.hpp`) flagged that
`contracts/mock-wire.md`'s `Step` struct (and `data-model.md` §10, `research.md` R-07,
which all agree with each other) types `count` as `uint16_t`, but the same contract
defines `Kind::Rate` as "the node now hears only at `count` interpreted as bit rate
(1 000 000 or 115 200)" — neither value fits in `uint16_t` (max 65 535). The
inconsistency is in the spec artefacts themselves, not introduced by this PR's code,
which copies the documented width verbatim. Not yet load-bearing: `Rate` is
unimplemented until T030 (surfaced as a loud `fault_` if scripted today, per the
2026-09-01 MockWire entry above), so no script has attempted to author a `Rate` step's
`count` yet.
**Recommendation:** widen `count` to `uint32_t` in `contracts/mock-wire.md`,
`data-model.md` §10, `research.md` R-07 and `tests/support/mock_wire.hpp::Step`
together, in the T030 change that first gives `Rate` a body — a struct-layout change
across three human-ruling documents plus code is a single T3 slice, not a T010 fix.
Until then `count` stays `uint16_t` (matches every current spec artefact); a future
`Rate` step's `count` cannot yet be authored at either documented bit rate, which is a
pre-existing spec gap, not a new one.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): widen `count` to uint32_t atomically in T030 across all four artefacts; baked into issue #48's criteria.
**Supersedes:** none.

---

## 2026-09-02 — review findings had no fix loop: the L3 cycle stopped at "findings"

**Context:** `claude-review` and `red-team` are read-only by design and end in a
machine-readable verdict; the only consumer of that verdict, `agent-approve`, merely
WITHHOLDS approval when it reads `findings`. Nothing anywhere was triggered by a findings
verdict. The single Claude-writes-code loop in the repository, `ci-failure-router`'s
`autofix`, fires on `workflow_run` completion of `ci`/`security` — CI failures only. Net
effect: an agent PR with green CI and open review findings could not be advanced by any
agent, and sat until a human either fixed it or closed it. The review pass ran, the verdict
was correct, and the cycle simply had no edge leading out of it.
**Options:** (a) leave it — a human addresses every finding, and the review pass is
advisory only; (b) let `claude-review` fix what it finds in the same run — rejected: the
authoring and reviewing passes must stay separate, and a reviewer that edits the code it is
judging cannot produce an independent verdict; (c) a separate bounded `review-fix` loop
triggered by the findings verdict, on the agent's own branch, with the same shape of bounds
and escalation as the CI router.
**Recommendation:** (c).
**Ruling:** (c), 2026-09-02 — human. Implemented as `.github/workflows/review-fix.yml`;
GOVERNANCE.md §4 records the loop. Two decisions worth naming:
1. **Severity policy (human direction):** HIGH and MEDIUM findings are fixed; a LOW finding
   is fixed only where the agent is already changing that code, otherwise it is listed as
   consciously deferred. LOW-only churn burns attempts and re-review cycles for no risk
   reduction. `claude-review` and `red-team` now emit `[HIGH]`/`[MEDIUM]`/`[LOW]` prefixes
   so the policy has something to route on.
2. **Accepted consequence:** a deferred LOW keeps the verdict at `findings`, so
   `agent-approve` will never auto-approve that PR and a human merges it. Making deferred
   LOWs read as clean would change the meaning of the verdict the approval gate parses —
   a T3 change to the 2026-08-31 approval ruling — and is NOT done here. If the deferral
   turns out to block enough PRs to matter, that is the question to reopen.
Regression cover: `tests/workflows/review_fix_harness.js` (24 cases: verdict discipline,
who may be pushed to, one attempt per head commit, the two-attempt bound and its
escalation) plus `test_review_fix_wiring`.
NOT EXAMINED: the loop has not run live; the severity policy's effect on how many PRs
reach `needs-human` is unmeasured, and `delivery-metrics` does not yet record review-fix
attempts.
**Supersedes:** none.

---

## 2026-09-02 — the merge click was the last human step: autonomous merge below T3

**Context:** with `review-fix` closing the findings edge (entry above), every step of the
cycle except one was autonomous: dispatch, implement, review, red team, fix, approve. The
merge itself still waited on a human, so a PR could sit complete, approved and green for as
long as it took someone to click — the queue, not the work, became the constraint.
**Options:** (a) keep the human merge click (GOVERNANCE.md §1 as written); (b) GitHub native
auto-merge — enable it on approval and let GitHub merge when checks pass; (c) a workflow that
performs the merge itself, pinned to the head the verdicts were issued for.
**Ruling:** (c) with a T2 ceiling, 2026-09-02 — human. Implemented as
`.github/workflows/agent-merge.yml`, knob `auto_merge_max_tier: 2`; GOVERNANCE.md §1, §2
and §4 updated.
Why NOT (b): branch protection has `dismiss_stale_reviews` OFF (the reason `agent-approve`
dismisses its own stale approvals). Under native auto-merge a push landing after approval
could be merged on the older head's approval — an unreviewed head reaching main through a
mechanism nobody watched. (c) passes `sha` to the merge API, so exactly that race ends in a
409 and no merge. Native auto-merge becomes viable if `dismiss_stale_reviews` is ever turned
on, and would then be the simpler mechanism.
**CODEOWNERS scope (human direction):** the owner keeps every owned path EXCEPT
`docs/OPEN-QUESTIONS.md` and `specs/**/tasks.md` — the two OPERATING-POLICY §2 already
sanctions agents to write. Without that exception nearly every PR recording a spec ambiguity
would still have waited for a human, and the loop would have been autonomous in name only.
The alternative offered — merging owner paths too, relying on the PR #104 finding that a
github-actions[bot] approval satisfies `require_code_owner_reviews` — was declined: it would
leave the risk label as the only thing between an agent and `protocol/` or `.github/`.
Regression cover: `tests/workflows/agent_merge_harness.js` (37 cases, including one per
protected CODEOWNERS class, the 409 race, and every fail-closed refusal) plus
`test_agent_merge_wiring` and `test_codeowners_still_protects_ground_truth_and_governance`,
which fails if the exemption list ever widens or an owned path is dropped.
NOT EXAMINED, and worth watching on the first live merges: (1) whether `GITHUB_TOKEN` is
permitted to merge under the current branch-protection rules at all — if it is not, the
workflow comments once per head and leaves the PR, it never retries around the rule; (2) the
check-completeness rule assumes every required check appears as a check RUN at the head — a
required check that only ever appears as a legacy commit status is covered by the combined
status call, but a required check that has not started at all reads as "no such check", not
as "pending", so a protection rule requiring it is the backstop, not this workflow; (3) the
kill switch is now split — revoking the Claude token stops the agents but NOT the merger.
**Supersedes:** extends the 2026-08-31 approval ruling (auto-approval ≤ T2); does not change
it.

---

## 2026-09-02 — CodeQL on review-fix.yml: privileged checkout accepted, moving tag pinned

**Context:** CodeQL's Actions pack raised two alerts against the new `review-fix.yml` on
PR #113, failing the required `CodeQL` results check (GOVERNANCE.md §2, ruled 2026-08-28):
alert 187 (medium, `actions/unpinned-tag`) for `anthropics/claude-code-action@v1`, and
alert 186 (high, `actions/untrusted-checkout`) for the `fix` job checking out the PR's own
branch in a privileged, secret-holding workflow triggered by `issue_comment`.
The high alert describes a real and DELIBERATE exposure, not a defect: a fixer that cannot
check out the branch it is fixing cannot run `./pipeline.sh` on it or push the fix.
`ci-failure-router`'s `autofix` job does exactly the same thing and is not flagged only
because its trigger is `workflow_run` rather than `issue_comment` — the exposure is
identical, the query's heuristic differs.
**Options:** (a) dismiss 186 as accepted, keeping the explicit `ref:` checkout; (b)
restructure to `claude-mention`'s shape — check out the default branch, then switch to the
branch in a controlled `run:` step — which stops the query matching WITHOUT changing what
the agent then executes; (c) leave the check red pending a repo-wide pinning and
untrusted-checkout pass covering both fix loops at once.
**Recommendation:** (a). (b) buys a green check by moving the same code past the heuristic,
which is worse than recording the decision: the alert becomes invisible instead of judged.
**Ruling:** (a), 2026-09-02 — human. Alert 186 dismissed as "won't fix" citing this entry.
Alert 187 fixed properly instead of dismissed: the action is pinned to commit 8251c103 (the
commit `v1` resolved to on this date) in `review-fix.yml` only.
The mitigation that makes (a) acceptable is the `gate` job, which runs from the
DEFAULT-branch definition and refuses forks, non-`agent-authored` PRs, non-`task/*` heads
and `needs-human` PRs BEFORE the privileged job starts — so the checked-out code is always
claude[bot]'s own work inside this repository, never a fork contributor's.
NOT EXAMINED: the other workflows still track the moving `v1` tag and still carry the same
untrusted-checkout shape; neither was touched here because they are not new code on this PR.
A repo-wide pinning pass and a single ruling covering `ci-failure-router`'s `autofix` under
the same reasoning are still open — option (c) reduced to a follow-up rather than a blocker.
If the dismissal is ever reverted, the required check fails again and this entry is the
place to re-argue it.
**Supersedes:** none.

---

## 2026-09-02 - the first autonomous merge worked; the claim it left behind stalled the loop

**Context:** PR #114 (T021, `risk:t1`) was reviewed clean and merged by `agent-merge` at
21:25 with no human in the loop - the cycle working end to end for the first time. It then
stopped: issue #39 stayed OPEN with `in-progress`, because the PR body wrote
`Closes T021 (issue #39)` and GitHub only honours a closing reference that directly follows
the keyword. `agent-dispatch`'s WIP cap counts open issues labelled `task,in-progress`, so
every one of the eight dispatch runs over the next ~10 hours logged "WIP cap: a task is
already in progress - not pulling" and did nothing, with 26 `queued` and 2 `ready` tasks
behind it. Nothing failed; nothing was red; the loop was simply wedged, and only a human
reading the labels would notice.
**Options:** (a) tighten the dispatch prompt so the agent writes `Closes #n` exactly;
(b) have `agent-merge` release the claim itself after a successful merge, from the body's
references AND the branch's `task/<n>`; (c) have a sweep detect `in-progress` issues whose
PR has merged and release them after the fact.
**Recommendation:** (b) with (a). (a) alone is an instruction to an LLM about prose - the
same class of thing that just failed. (b) makes the release mechanical at the exact moment
the fact becomes true. (c) is a slower rediscovery of the same state and is unnecessary once
(b) holds.
**Ruling:** (b) + (a), 2026-09-02 - human. `agent-merge` now removes `in-progress` and closes
each target after merging (404 = non-event; anything else is a `warning`, because an
unreleased claim silently blocks every later dispatch). The dispatch prompt additionally
states the exact required form and cites this incident. Issue #39 was closed and its claim
released by hand to unblock the queue.
Regression cover: four new cases in `tests/workflows/agent_merge_harness.js` (41 total),
including the malformed-prose case reproduced from #114 verbatim.
NOT EXAMINED: the same wedge is reachable through paths this fix does not cover - a PR
CLOSED unmerged, or an implement run that dies after claiming, both leave `in-progress` with
no merge event to hang the release off. `ci-failure-router` releases the claim only on
auto-fix exhaustion. A periodic claim-reaper (option (c)) remains the honest answer for
those; it is not implemented here.
**Supersedes:** none (extends the 2026-09-02 autonomous-merge ruling).

---

## 2026-09-03 - review-fix bound raised from 2 to 4, and made a config knob

**Context:** PR #116 (T023) was the loop's first live run and it exhausted the two-attempt
bound in 38 minutes: attempt 1 fixed a MEDIUM contract divergence, attempt 2 fixed a real
`strtoul` range bug in `parse_uint`, and the third review still found 2 MEDIUM + 6 LOW. The
bound did what it was written to do, but it stopped a loop that was demonstrably still
converging - each round fixed genuine defects rather than churning. Two attempts was a guess
made before any live evidence existed.
**Options:** (a) leave it at 2 and let a human take every PR that needs a third round;
(b) raise it to a larger fixed number in the workflow; (c) raise it AND move the number to
`.github/agent-config.yml` so it can be retuned from evidence.
**Recommendation:** (c). The number is a tuning parameter, not a safety property - the safety
properties are one-attempt-per-head-commit, the labels being the bound, and nothing but a
human resetting them, all unchanged. Keeping it in the workflow also makes it the one thing
the fixer agent can never adjust: `.github/workflows/*` needs a `workflow` OAuth scope the
Claude App token does not carry (demonstrated on #113).
**Ruling:** (c), 2026-09-03 - human direction. `review_fix_max_attempts: 4`; the gate reads it
from the DEFAULT-branch config at run time and fails closed if it is unreadable, absent or
below 1. Labels `review-fix-3`/`review-fix-4` provisioned in `tools/gh-setup.sh`. The
attempt and exhaustion comments state the configured bound rather than a hard-coded 2.
Regression cover: the harness derives its expectations from the real config file, so the
bound and the tests cannot drift apart (`review_fix_harness.js`, 29 cases).
NOT EXAMINED: whether 4 is right either. The evidence for it is one PR. What is now cheap is
changing it: a one-line edit to a non-workflow file. Worth revisiting once
`delivery-metrics` records attempt counts - it does not today, so the only way to see how
often the bound is hit is to read PR labels by hand.
**Supersedes:** the two-attempt bound in the 2026-09-02 review-fix ruling; nothing else in
that entry changes.

## 2026-09-03 — Frame line out-of-range fields: C++ rejects, Python reference masks/accepts

**Context:** review on PR #116 (T023, @ d30ef1c) flagged that `tools/canonical.cpp`'s
`parse_frame_line` rejects out-of-range `dst`/`src`/`flags`/`seq`/`payload` tokens as `ERR
BadRequest`, while `tools/refimpl/canonical.py`'s `canonical_to_frame` accepts the same tokens
and either masks them (`omgp_link.py:97`, `dst`/`src`/`seq`) or raises a Python exception with
no canonical rendering. Three concrete cases: `seq=16` -> C++ `ERR BadRequest`, Python masks to
`seq=0` and returns `OK`; a 256-byte `payload=` -> C++ `ERR BadRequest`, Python `ERR
PayloadTooLong` — inverting the PR body's own stated intent that above-limit payloads keep
their contract spelling instead of collapsing into `BadRequest` (true for 65-255 bytes, false
at exactly 256); `dst=0x100` -> C++ `ERR BadRequest`, Python raises `ValueError` (neither
`CanonicalError` nor `FrameError`, so `canonical.py:293`'s error mapper has nothing to render).
`contracts/frame-vectors.md` does not define behaviour for out-of-range frame-line fields at
all, so neither side contradicts the contract — they contradict each other, and nothing pins
which is normative before `tools/diffcheck.py --frames` (T025, issue #43) compares them
line-for-line.
**Recommendation:** the C++ side (reject as `ERR BadRequest`) becomes normative, and the Python
reference is brought in line with it as part of T025: rejecting malformed/out-of-range text
before it reaches the codec is the stricter, fail-closed behaviour, matches this task's existing
choice to reject rather than mask (`tools/canonical.cpp` comment above `parse_frame_line`), and
keeps a caller error from silently being reinterpreted as a different, valid request.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): C++ strict rejection is normative; T025 aligns the Python reference (no seq masking); baked into issue #43's criteria. Precision (per red-team on #122): `ERR BadRequest` covers malformed input text AND, for `FDEC`, well-formed hex whose bytes run out mid-frame with no discard counted (`test_canonical_frame.cpp`) — it is not purely pre-codec.
**Supersedes:** none.

## 2026-09-03 — l3_helper frame verbs: three error shapes outside the frame-vectors contract vocabulary

**Context:** review on PR #116 (T023, @ d30ef1c) flagged that `contracts/frame-vectors.md`
defines exactly two error shapes (`ERR <Status>` for FENC, `ERR <Discard>` for FDEC) and, for
FSTREAM, zero or more `OK <canonical frame line>` lines followed by one `END <discards>` line —
but the code emits `ERR BadRequest` from three places neither the contract nor
`tools/refimpl/canonical.py`'s `frame_error_to_canonical` has a counterpart for: `fdec_line`
(malformed/truncated input with no discard counted), `fenc_response` (malformed canonical text
ahead of `encode_frame_line`), and `fstream_response` (malformed hex, terminated with `END 0`
per the prior review-fix pass on this PR). The `END 0` termination itself is correct and
uncontested; the gap is that no artefact records `ERR BadRequest` as part of any of these three
verbs' vocabulary, so a future differential test has nothing to check FDEC's truncated-input
path against.
**Recommendation:** amend `contracts/frame-vectors.md` to name `ERR BadRequest` explicitly as
the malformed-input-text response for FENC, FDEC and FSTREAM, distinct from a codec-level `ERR
<Status>`/`ERR <Discard>` refusal of well-formed-but-invalid input, and add a
`frame_error_to_canonical`-equivalent mapping on the Python side. No behaviour change implied —
this documents what the code already does.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): contract amended in the same PR: `ERR BadRequest` is the malformed-input-text response for FENC/FDEC/FSTREAM, distinct from codec-level refusals.
**Supersedes:** none.

## 2026-09-03 — Correction: the Python reference does not mask `dst`/`src`, only `seq`

**Context:** review on PR #116 (@ 641ee1e) flagged that the "Frame line out-of-range fields"
entry above (2026-09-03) misstates what `tools/refimpl/omgp_link.py`'s `encode_frame` does with
out-of-range `dst`/`src`: it says the Python side "masks them (`omgp_link.py:97`, `dst`/`src`/
`seq`)", but line 97 (`ctrl = ... | ((f.seq & 0x0F) << 4)`) only masks `seq`. `dst` and `src` are
never masked — they go straight into `bytes([f.dst, f.src, ctrl, len(f.payload)])`, which raises
`ValueError` for anything outside 0-255 — exactly what the same entry's own `dst=0x100` example
already said two sentences later, so the entry contradicted itself on its central claim. Per
CLAUDE.md's append-only rule for this file, the error is corrected here rather than by editing
the original entry's text.
**Why it matters:** left uncorrected, a human ruling T025 from that entry could read "Python
masks `dst`/`src`" and choose masking as the normative behaviour for both sides. `dst=0x100`
would then silently become `dst=0x00` instead of being rejected — a frame addressed to the wrong
node accepted instead of the caller's malformed request being refused.
**Recommendation:** when ruling on the superseded entry's question, treat only `seq` as
masked by the Python reference; `dst`/`src` out-of-range is a raised `ValueError` with no
canonical rendering on that side, same as the entry's `dst=0x100` example.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): folded into the strict-input ruling above — only `seq` was masked; dst/src raised bare ValueError; all become uniform `ERR BadRequest` rejections at T025. (Superseded pending text, verbatim: "travels with the superseded entry's own ruling at T025.")
**Supersedes:** 2026-09-03 — Frame line out-of-range fields: C++ rejects, Python reference
masks/accepts (corrects its "masks them ... `dst`/`src`/`seq`" sentence only; every other claim
in that entry stands).

## 2026-09-03 — FSTREAM's multi-line response will desynchronise a naive T025 driver

**Context:** red-team pass on PR #116 (T023, @ 65922b5) ran `tools/diffcheck.py`'s own `Helper`
class (`Helper.ask()` reads exactly one line per request, `tools/diffcheck.py:49-63`) against
`build/native/l3_helper` as an early preview of what T025 (`diffcheck.py --frames`, issue #43)
will do. FSTREAM is the first verb in this task to emit more than one line (zero or more `OK
<frame>` lines then one `END <discards>` line, per `contracts/frame-vectors.md`); batching an
FSTREAM request alongside later requests through `Helper.ask()` shifts every later answer by one
line with no exception raised, so the differential silently compares the wrong pairs instead of
failing. Concretely: `["FSTREAM <hex>", "CRC 01020304", "CRC 05060708"]` returns the FSTREAM
line, then `END 0` where `CRC 01020304`'s answer belongs, and the `CRC 05060708` answer is left
unread in the pipe for whatever request comes next. Nothing in this PR or in `diffcheck.py`
today is affected — `diffcheck.py` does not yet call FENC/FDEC/FSTREAM at all (that's T025's own
job), so this is a trap laid for that future driver, not a live break, and out of this task's
declared scope (`tools/canonical.{hpp,cpp}`, `tools/l3_helper.cpp`).
**Recommendation:** T025's `Helper` (or its own request driver) must read frame-verb responses
by verb, not by line count: read one line for FENC/FDEC, and read lines until `END` for FSTREAM,
never assume a 1:1 request:line ratio once frame verbs are mixed into a batch.
**Ruling:** human, 2026-09-03 (open-questions session, one-at-a-time Q&A): the differential driver reads BY VERB (one line for FENC/FDEC; until `END` for FSTREAM); baked into issue #43's criteria.
**Supersedes:** none.

---

## 2026-09-03 — WIP cap widened to 2 stories, as an agent-config knob

**Context:** the cap of 1 froze the pipeline whenever a single agent PR stalled:
observed live — PR #118 (T037, auto-fix exhausted, needs-human) held the cap while
#43 (T025, cleanly `ready`) starved; `pick` logged "WIP cap: agent PR awaiting
review — not pulling". tasks.md anticipated the widening ("US4 … can run in
parallel with US2/US3 by a second agent — but the WIP cap is one"), and the
GOVERNANCE §6 cadence names the cap as the intended widening lever.
**Options:** (1) keep 1 and clear stalls by hand each time; (2) cap 2, counting
STORIES in flight — open agent-authored PRs ∪ claimed task issues, joined on the
task/<n> head-branch convention so a story with both counts once, with
needs-human PRs still counting (they are review load; pressure to resolve them
stays real without freezing everything) and non-task/<n> agent branches counting
fail-closed; (3) also exclude needs-human PRs from the count — maximises
throughput but lets stalled PRs accumulate invisibly.
**Known friction accepted with (2):** two concurrent PRs may both bump
UNIT_TEST_FLOOR in pipeline.sh or append to this file; with strict up-to-date
checks the second lands BEHIND and needs an update-branch, occasionally a trivial
conflict — rebase noise, not a correctness risk.
**Recommendation:** (2), as `wip_cap: 2` in .github/agent-config.yml (T3 constant;
`1` restores the original behaviour and is the kill switch; an unreadable value
fails closed to 1).
**Ruling:** human, 2026-09-03 ("do it but also ask open questions", this session):
option (2) adopted. Pick logic harness-covered for the first time (12 cases:
cap counting, the both-halves dedupe, needs-human skipping, cap=1 equivalence,
fail-closed parsing). GOVERNANCE §2's cap row updated; OPERATING-POLICY §2's
"one item in flight" wording is a human-ruling artefact left for the
maintainer's own hand (same precedent as the §4 loop table).
**Supersedes:** none.

---

## 2026-09-03 — Auto-fix attempt bound raised to 4, as an agent-config knob

**Context:** the 2-attempt bound (ruled 2026-08-30 with the router) has exhausted on
real work twice (#108's mutation survivors needed a maintainer @claude mention as a
third attempt, which then succeeded; #118 escalated needs-human with the failure
plausibly fixable). Two attempts often covers only "diagnose + one fix"; genuinely
iterative failures (fuzz findings, mutation triage) can need more.
**Options:** (1) keep 2 and route third attempts through @claude mentions by hand;
(2) 4, as `auto_fix_max_attempts` in .github/agent-config.yml — same knob pattern as
`wip_cap`/`auto_approve_max_tier`, labels auto-fix-1..4, unreadable values failing
closed to the previously ruled 2; (3) unlimited with a time budget — unbounded spend,
rejected out of hand.
**Recommendation:** (2).
**Ruling:** human, 2026-09-03 ("meant the auto-fix attempt bound should be 4 rather
than 2", this session): option (2). Router counts `auto-fix-<n>` labels against the
knob; comments say "attempt n of <max>"; exhaustion says "after <max> attempts";
labels 3/4 provisioned in gh-setup.sh and created in-repo. Harness re-pinned: two
priors now yields attempt 3, four priors exhausts, `auto_fix_max_attempts: 2`
reproduces the original bound exactly, unreadable knob fails closed with a notice.
**Supersedes:** the bound sentence of "CI-failure auto-resolution" (2026-08-30);
the rest of that ruling stands.

---

## 2026-09-03 — auto_fix_max_attempts knob semantics beyond the value 4

**Context:** review round 3 on PR #120: GOVERNANCE §4 states knob semantics that
the 2026-09-03 bound entry above does not record — the ruling recorded option (2)
(value 4, unreadable fails closed to 2) and nothing else. The additional
semantics were added on PR #120 in response to red-team findings F2/F5/F7 and
review findings there, and this append-only file must not trail the governing
document.
**Recommendation (as implemented on PR #120, for ratification with that PR's
CODEOWNERS review):** a value < 1 DISABLES auto-fix (route posts one marker
comment per sha+pass so the boundless sweep stays quiet); non-digit values are
unreadable and fail closed to 2; values above 10 are clamped to 10 (the ruled-out
"unlimited" enforced against a fat-fingered knob); attempt labels are written to
the first FREE index so the bound stays reachable after a human removes a label
(label index is a free slot, not the attempt ordinal); labels auto-fix-1..10 are
provisioned to cover the clamp range. Red-team round 2 on #120 added: the knob
value tolerates an inline comment or quotes (an operator's `0  # OFF` must
disable, not silently mean 2 — an off-switch failing open), and `timed_out` /
`startup_failure` conclusions route as failures end-to-end (guard, script,
sweep) — previously the exhaustion report listed them as failures while the
router could never act on them.
**Ruling:** pending — ratified by the human merge of PR #120, which lands this
entry and the semantics in the same commit history.
**Supersedes:** nothing; extends the 2026-09-03 "auto-fix attempt bound" entry
above (its option (2) ruling stands).

---

## 2026-09-03 — Persistent ERR_BUSY: no bound anywhere detects a wedged bridge

**Context:** review on PR #122 (MEDIUM). The §8 rewording makes `ERR_BUSY` the
mandated per-poll answer while a module transaction is in flight, and the first
draft of that PR's scoping sentence said a busy answer "is not a failed
transaction" for §7. §7's only health triggers are 3 consecutive failed
transactions → SUSPECT and 1 s in SUSPECT without a valid response → OFFLINE —
so under that sentence a backplane wedged answering `ERR_BUSY` forever stays
ENROLLED indefinitely, undetected by any bound in the document (proved by
reading §7 as it stands; no accounting code exists yet — `link/` holds only
`HealthState`, so there is no code divergence). T031/T039 implement against
this text, so the question must be ruled before they land. To be precise
about what §8 as amended does and does not settle (review round 3 on #122):
it DOES decide the per-poll case — a single `ERR_BUSY` is a valid response,
not a failed transaction, and via §7's "valid response" clause it would also
rescue a SUSPECT node — and it marks only the PERSISTENCE bound as open.
**Recommendation:** bound persistent busy explicitly in §7: N consecutive
`ERR_BUSY` answers to the same outstanding request (spanning its retries)
count as one failed transaction, so ordinary busy stays harmless while a
wedged bridge still walks to SUSPECT. LAYERING CONSEQUENCE the ruling must
weigh (review round 3 on #122): §7's health accounting is L2, implemented in
`link/` (T031 master, T039 HealthTracker), and the architecture invariant
says `link/` never interprets payloads — but distinguishing an `ERR_BUSY`
answer from any other response IS payload inspection, so this option needs
either a narrow, explicitly-sanctioned carve-out (e.g. L4 feeds a
busy/not-busy hint back to the tracker) or it violates L2/L3 opacity.
Alternative with no layering conflict: an explicit sentence declaring
persistent busy out of node-health scope and owned by L4 — which is already
where §7 reports OFFLINE.
**Ruling:** ADOPTED the recommendation's bound — human, 2026-09-06, via #110 F1(b): see the
2026-09-06 entry "#110 F1: a backplane that never answers, and a node that answers ERR_BUSY
forever, are both bounded" — a "failed transaction" is a timeout, a CRC failure, or eight
consecutive `ERR_BUSY` answers to the same request, after which the host backs off
exponentially for that node and reports to L4 (documents: #155; host: #157). The LAYERING
CONSEQUENCE above is NOT ruled by F1(b): where the busy-count lives (an L4 hint fed back to
the tracker, or a sanctioned carve-out in `link/`) is a design ruling owed before #157/T039
is written (review of PR #163, FOLLOW-UP). Filled 2026-09-06 (was: pending — human; blocks
nothing until T031/T039).
**Supersedes:** none (the §7-accounting sentence this entry discusses was
replaced within the still-unmerged PR #122, not by a landed entry).

---

## 2026-09-03 — specs/**/contracts/ are T3 artefacts no path gate treats as T3

**Context:** review round 3 on PR #122 (MEDIUM). The pending text superseded on
that PR said, verbatim, "`contracts/frame-vectors.md` is a T3 artefact; a human
amends it (or rules otherwise), with T025." — but nothing enforces that: risk-score's T3 regex covers protocol/,
tests/vectors/, .github/, CLAUDE.md, the named docs/*, .specify/memory/ and
tools/mutate.cfg, while CODEOWNERS covers only `specs/**/tasks.md` under specs/.
PR #122 scored T3 solely because it also touches docs/trunk-link-layer.md; an
identical amendment to frame-vectors.md alone would score T0 and be eligible for
autonomous merge under GOVERNANCE §1. The same gap was recorded for T030's
`tests/support/**` slice (issue #48, now needs-human).
**Recommendation:** extend the mechanical gates rather than relying on entry
text: add `specs/**/contracts/`, `specs/**/data-model.md` and
`specs/**/research.md` to CODEOWNERS and to risk-score's T3 regex (a T3 workflow
change, its own CODEOWNERS-gated PR). Until then, contract amendments ride only
in PRs that also touch an already-gated artefact, as this one does. Companion
verification gap (red-team round 4 on #122): nothing EXECUTES the artefact's
claims either — the full pipeline stays green with a factually wrong helper
description in the tree. The same gate-extension ruling should add a refimpl
test that drives `build/native/l3_helper` with the verb table's own probes
(truncated-hex FDEC, bad-hex FSTREAM, the 65 B and 256 B payload boundaries)
and asserts the documented spellings — it would have caught two of this PR's
own review findings mechanically.
**Ruling:** pending — human; the gate extension is a one-line T3 PR when ruled.
**Supersedes:** none.

---

## 2026-09-03 — Bridged replies after ERR_BUSY: retention and correlation unspecified

**Context:** red-team round 4 on PR #122 (HIGH). §8 as amended mandates that the
module-bus transaction proceed after the poll is answered `ERR_BUSY` ("never
abandons or restarts it"), but states no rule for where the module's reply goes
when it arrives after its poll was already answered. T_resp (200 µs) is ~25×
shorter than the module-bus timeout (5 ms), so `ERR_BUSY` is the COMMON first
answer for every bridged request, not a corner. Consequence on the plain
reading: the §7 single-frame replay buffer for that seq holds `ERR_BUSY`, so
`GET_EVENT` — the protocol's only non-idempotent opcode, justified in the YAML
as "replay-safe via L2 seq replay buffer" — can drain an event whose reply has
nowhere defined to go; a retry drains another. Two §8-conformant
implementations both lose events (drop the late reply; or serve it uncorrelated
to the next poll). Golden rule 2 ("retries at L2 must always be safe") is not
provably preserved by the text as it stands. A backplane that answers event
reads from its own prefetch cache (which the `event_pending` status summary
already gestures at) never hits this path — but §8's plain reading describes
and permits the unsafe model.
**Recommendation:** rule one of: (a) retain-and-correlate — the backplane keeps
the completed reply and serves it to the next poll carrying the same request,
with the correlation rule (same src+seq? same opcode?) spelled out; (b) the
backplane MUST NOT begin a module-bus transaction whose reply it cannot
deliver (restores the replay-buffer justification directly); (c) event reads
are answered from a backplane-side event cache filled autonomously, making
GET_EVENT bridge-local and never subject to the late-reply hole — likely the
intended design, and the recommendation. §8 now marks the question open
(§10.6) and mandates none of the three.
**Ruling:** pending — human; must be ruled before any bridge implementation
(feature f4), gates nothing in feature 002.
**Supersedes:** none.

---

## 2026-09-03 — next_probe's "no candidate" sentinel is not in the contract

**Context:** review on PR #118 (MEDIUM). `HealthTracker::next_probe` returns
`Probe{ADDR_host, ...}` when no UNENROLLED/OFFLINE address exists — the steady
state of a healthy rig. The behaviour is tested and `ADDR_host` is never a real
probe target, but `contracts/link-cpp.md` "Health tracker" declares no "none"
value, so a T039 scheduler written from the contract alone would spend trunk §6's
one enrolment-probe slot per superframe addressing the host itself.
**Recommendation:** amend `contracts/link-cpp.md` to state the sentinel, or —
better for callers — replace it with an explicit `bool valid` on `Probe` in the
same amendment. Until ruled, the sentinel is documented at the declaration
(`link/health.hpp`) and pinned by tests; T039 (issue #57) must not be
implemented against the contract's silence.
**Ruling:** pending — human, with T039.
**Supersedes:** none.

---

## 2026-09-03 — A comment-only diff in scope_dirs is indistinguishable from broken instrumentation

**Context:** review + red-team on PR #124 (HIGH, convergent). Moving a `mutant-ok`
label onto its own comment-only line — the placement `tools/mutate_report.py`'s own
docstring prescribes for clang-format stability — made that comment the diff's only
in-scope line. Mull attributes no mutant to a comment, so the report saw zero
in-scope mutants and took the blind-spot branch ("instrumentation is not reaching
the code"), failing deep-verify with a bogus FAIL. Demonstrated at 4265f78 (the CI
run) and by the red-team's saturated-report reproducer: 170 survivors elsewhere in
the file, exit 1 regardless. Any future PR whose only embedded-path change is a
comment hits the same wall; `mutation-exempt(no-body)` is not an answer (it is a
file-level claim about files with no function bodies).
**Recommendation:** teach the blind-spot check the difference: when every in-scope
changed line is a comment or blank (strip → empty or starting `//`), report
"comment-only change: no mutable code in the diff" and pass instead of failing.
DIRECTION CHANGE, stated plainly (review round 4 on #124): that branch alone
flips today's fail-closed behaviour to fail-open for exactly the diff shape that
adds triage labels — a PR whose only scope_dirs change is a new `mutant-ok`
comment line would produce no survivor report at all, never consult
`Label.covers()`, and skip the stale-label sweep. So the second clause is PART OF
the recommendation, not optional: a changed `mutant-ok` label line must pull the
line it governs into scope, so the labelled survivor is re-examined and the
label's mutator list is enforced. Gate-scoping semantics either way, so a human
rules it (both reviewers declined to pick a remedy for the same reason). PR #124
itself sidesteps it in-diff: a short trailing `// labelled above` marker keeps
the governed line in scope without disturbing the format-stable label placement.
**Ruling:** pending — human; the workaround unblocks #124, the tool fix is the
durable answer.
**Supersedes:** none.

---

## 2026-09-04 — May a HealthListener re-enter HealthTracker from on_notice?

**Context:** red-team round 6 on #124 showed the notify-after-state-assign ordering in tick()
is observable only under a re-entrant listener (one that calls on_result/tick
from inside on_notice), and that no document defines whether re-entrancy is
allowed — specs/002-trunk-link-layer/contracts/link-cpp.md is silent. F3's
scheduler is the real listener and its needs are not yet designed.
**Recommendation:** forbid re-entry for now (a doc sentence on
HealthListener::on_notice, added in #124 alongside this entry), and let F3's
design either keep the prohibition or supersede this entry with a defined
re-entrancy contract plus tests. Forbidding is the safe default: no current
listener re-enters, and it leaves tick()'s internal ordering an implementation
detail rather than a promise.
**Ruling:** pending — F3 design (safe default applied: prohibition documented).
**Supersedes:** none.

---

## 2026-09-03 — Frame line out-of-range fields: recommendation landed with T025

**Context:** the 2026-09-03 "Frame line out-of-range fields" entry above carries the HUMAN
ruling (filled 2026-09-03, session Q&A): C++ strict rejection is normative and T025 aligns
the Python reference — no `seq` masking, no bare `ValueError` for `dst`/`src`. (An earlier
draft of this entry misquoted that ruling line as still "pending"; corrected per review
round 6 on #121 — the correction is an ordinary edit, this entry being unmerged.) A review
on PR #121 (T025, @ ed9f0ae) reported the alignment as not yet implemented, a HIGH finding: `tools/refimpl/canonical.py`'s `canonical_to_frame` still accepted `seq=16` (masked to
`0` downstream by `omgp_link.encode_frame`), silently dropped high bits of `flags` above `0x03`,
and raised an unmapped `ValueError` for `dst`/`src` outside `0-0xFF` — none of which match
`tools/canonical.cpp`'s `parse_frame_line`, so a line invalid on one side of the differential
could still be `OK` (or crash) on the other, undetected by the frame corpus itself (it is
valid-only by construction, per `contracts/frame-vectors.md`).
**Fix:** `canonical_to_frame` now validates `dst`/`src` (0-0xFF), `flags` (0-0x03), `seq`
(0-0x0F) and `len(payload)` (<=0xFF) before constructing a `Frame`, raising `CanonicalError` —
the same exception every other malformed-token path in this function already raises — instead
of masking or falling through to an unmapped `ValueError`. `dst=0xFF` (reserved, in-range) and
payload lengths 65-0xFF (in-range here, refused by `encode_frame`'s own `PayloadTooLong`) are
deliberately left to `encode_frame`'s own checks, matching `parse_frame_line`'s own layering
(the boundary is "does it fit the wire representation at all", not "is it a legal frame").
TDD: `tools/refimpl/test_canonical.py::test_canonical_to_frame_rejects_out_of_range_fields`
(5 cases at the time; review rounds 3-4 later folded in `negative-seq`, `negative-dst` and
`leading-whitespace` for 8) and `test_canonical_to_frame_does_not_mask_seq`, confirmed
failing pre-fix (`DID NOT RAISE CanonicalError` for all 6 then present), then passing; `./pipeline.sh refimpl diffcheck`
green (counts as recorded at commit 94eefff, before the concurrent branch's tests were
unioned in; 42287 cases, frames 10000/torture 18000 still agree — the real corpus is
valid-only, so this is a regression guard, not a change to today's differential pass/fail).
**Not done:** the sibling entry above (`l3_helper` frame verbs: `ERR BadRequest` outside the
contract vocabulary) recommends a `frame_error_to_canonical`-equivalent mapping so a live
Python-side driver could render `CanonicalError` as `ERR BadRequest` the way `tools/l3_helper`
does. No such driver exists in this repo (the real differential always talks to the compiled
`l3_helper` binary; `canonical_to_frame` is invoked directly by tests, `genvectors.py`, and the
`FakeHelper` fixtures in `test_diffcheck_frames.py`, which now propagate `CanonicalError` the
same as any other malformed-line failure), so there is nothing to render it into — left for
that entry, unstarted here.
**Ruling:** none made here — this entry records the T025 IMPLEMENTATION of the human ruling
already filled in the entry above (GOVERNANCE §1 keeps spec-ambiguity resolution with the
human; no agent-authored ruling exists to confirm, and no ruling line anywhere is stale).
**Supersedes:** none; the prior entry's ruling line is live and this implements it.
(Relocated to the file tail per review round 11 on #121 — entries stay in
append order; an ordinary edit, this entry being unmerged.)

---

## 2026-09-04 — Reserved ctrl bits 2-3: is ignore-on-receive a spec rule or just current behaviour?

**Context:** review round 16 on #121 (LOW). trunk §4 (docs/trunk-link-layer.md:38)
defines ctrl bits 2-3 as "reserved 0" and its discard-conditions bullet lists bad CRC,
bad length and >=8 stuffing violations — it does NOT state that a receiver must IGNORE
those bits when set. link/frame.cpp and omgp_link.py both ignore them (mask seq from the
high nibble, never inspect bits 2-3), and #121's run_streams now pins that behaviour with
a reserved-ctrl-bit delivery element. The tooling contract briefly attributed the rule to
"§4 forward compatibility", which overstated the spec's backing.
**Recommendation:** treat ignore-on-receive as the intended forward-compatibility rule
(it mirrors L3's "unknown TLV types skipped, unknown events ignored", CLAUDE.md golden
rule 7) and add one sentence to trunk §4 stating it, so the behaviour the corpus pins has
a normative source. Until then the tooling contract cites the implementation/test, not §4.
**Ruling:** pending — human (spec amendment to trunk §4, a human-ruling artefact).
**Supersedes:** none.

---

## 2026-09-04 — No hostile-TEXT differential corpus for ENC/DENC; two pre-existing message-codec divergences

**Context:** red-team round 17 on #121 (LOW). The differential feeds malformed BYTES to
DEC/DDEC/DVAL but never malformed canonical TEXT to ENC/DENC, though T025's rounds 12-17
hardened exactly those shared parsers (_int, _parse_named, _hexbytes, _tokens,
_split_records). Its absence is what let round 16's descriptor CR regression (fixed at
round 17) ship green. A PR-vs-merge-base sweep surfaced two divergences, both verified
PRE-EXISTING against 02507ee, neither introduced by #121: (a) an out-of-range scalar like
`channel=17500` is silently masked to uint8 on the C++ side (`1052cf00015c`) while the
Python reference raises `ERR OutOfRange` — the "text names one value, wire carries another"
hazard the parse_uint guards fight, one field-width layer up; (b) `DENC ... s="\x"` raised
a bare `ValueError` out of unquote_str (now mapped to CanonicalError here in round 17, so a
future corpus will not crash diffcheck with a traceback).
**Recommendation:** add a hostile-text ENC/DENC differential corpus (mirroring run_invalid's
byte corpus) AND fix the C++ scalar-masking so out-of-range message fields answer
`ERR OutOfRange`/`ERR BadRequest` on both sides. This is message-codec parity work beyond
T025's frame-differential scope and touches tools/canonical.cpp's message path; it belongs
in its own task rather than being bolted onto #121 at round 17. The unquote_str crash is
closed here as an in-scope robustness fix; the corpus and the masking divergence are
deferred and flagged for the CODEOWNER handling this PR's needs-human escalation.
**Ruling:** pending — human (follow-up task scope).
**Supersedes:** none.

---

## 2026-09-05 — Route review findings by scope, not severity (#134)

**Context:** the review-fix loop routed by severity (fix HIGH/MEDIUM, defer LOW),
which caused scope creep — a review found an adjacent weakness, the fix loop bolted
on code to satisfy it, and that code generated the next round's findings. PR #128
(T027) spent four review-fix rounds plus a red-team round on registration/selftest
gate machinery that was never in #45's acceptance criteria and was itself foolable;
scoping the PR back to its criteria and filing the durable gate as a new issue (#133)
reached the right place in one move. Severity and scope are orthogonal: a MEDIUM
"you could also harden X" outside the criteria should not block a correct PR, while a
LOW weakened assertion inside the diff should.

**Recommendation / ruling:** ADOPTED (human, via #134). Route findings by scope.
- BLOCKING (fixed in the PR, counts toward the verdict): a defect in the changed
  code, a security hole, a weakened/narrowed test, a spec divergence, an unmet
  acceptance criterion of the linked issue, or a false claim the PR makes (dropping
  the claim is a valid fix). Never deferrable, at any severity.
- FOLLOW-UP (proposed as an issue, does NOT count toward the verdict): a real
  improvement, hardening or pre-existing gap OUTSIDE the linked issue's acceptance
  criteria. MEDIUM-or-above only; pure style is a noted LOW.
- `claude-review`'s verdict is `clean` iff there are no BLOCKING findings; `review-fix`
  fixes only BLOCKING findings and MAY SHRINK the diff (remove out-of-scope machinery),
  not only add code. Human override stays: the maintainer can pull a deferred finding
  back into the PR or reject a proposed issue.
- **Dependency:** this makes the acceptance criteria the load-bearing contract, so it
  pairs with tighter enrichment (precise, testable criteria); weak criteria make a
  mis-classification able to wave a real gap through into auto-approve.
- **Both reviewers aligned (corrected after the #136 red-team round).** An earlier draft
  deferred aligning `red-team`'s verdict — the #136 red team showed that deferral created
  a liveness stall (out-of-scope red-team `findings` → review-fix does nothing → head
  never moves → the `needs-human` terminal state is unreachable). So `red-team` now
  classifies block-vs-follow-up and emits `clean` iff no BLOCKING finding, same as
  `claude-review`; a `findings` verdict always means real work. The guardrails
  (never-defer defects/security/weakened-tests, verdict-on-blocking) are pinned by tests
  (`test_scope_routing_guardrails_are_pinned`). Follow-ups are consumed by the new
  `review-followups` workflow, which files each as a dedup'd `task` issue.
**Supersedes:** the 2026-09-02 review-fix severity policy (that entry and GOVERNANCE §
"Review-finding auto-resolution").

---

## 2026-09-05 — Kind::CrcError's corrupted CRC byte is not a literal "XOR 0xFF"

**Context:** review round 4 on #137 (MEDIUM). `contracts/mock-wire.md`'s Step table says
Kind::CrcError produces "the real response with its last CRC byte XOR 0xFF". A bare XOR
0xFF crosses the FLAG/ESCAPE byte-stuffing boundary for exactly four real high-byte values
(0x7E/0x7D <-> 0x81/0x82), which would silently change the corrupted frame's wire length
relative to the real response's — breaking every timing assertion in
tests/unit/test_link_master.cpp that computes an expected instant from the UNCORRUPTED
response's own encode_frame length. `tests/support/mock_wire.cpp`'s `corrupt_crc_hi()`
deliberately picks a different (still-wrong) byte on the same side of that boundary for
those four values instead, and is tested for length-preservation
(`tests/unit/test_link_master.cpp`, "a CrcError response's wire length matches..."). T028
(#46) is specified to generate the tooling/reference implementation's Kind::CrcError
behaviour from this same contract table, so an implementation written from the table's
literal text would not match `mock_wire.cpp`'s behaviour at those four values.
**Recommendation:** amend `contracts/mock-wire.md`'s CrcError row to state the
length-preserving exception (or reference `corrupt_crc_hi()`'s rule directly) before T028
is implemented, so both implementations corrupt the CRC the same way at every value.
**Ruling:** pending — human (contract-doc amendment; not one of CLAUDE.md's three
authoritative `docs/` documents, but still a human-ruling artefact per GOVERNANCE §3).
**Supersedes:** none.

---

## 2026-09-05 — Master::begin() refuses dst >= kAddrCount, beyond encode_frame's contract

**Context:** review round on #137 (LOW). `contracts/link-cpp.md` specifies `begin()`'s
address refusals "as `encode_frame`", which refuses only `dst == 0xFF` (trunk §5 reserved
broadcast). `link/master.cpp`'s `begin()` adds a stricter refusal — `dst >= kAddrCount` →
`Status::ReservedAddress` — because `next_seq_`/`stats_` are `kAddrCount`-entry tables
indexed directly by `dst`; without it `begin(0x20, …)` wrote past both tables (the HIGH
that refusal fixed). trunk §5 makes `0x00–0x0F` the only trunk node addresses, so the
stricter refusal is correct and necessary, but the contract text now diverges from the
implementation.
**Recommendation:** amend `contracts/link-cpp.md`'s `begin()` refusal clause to state the
`dst >= kAddrCount → ReservedAddress` guard explicitly (the same way the Kind::CrcError
entry above records `corrupt_crc_hi()`'s deviation), so an implementation written from the
contract matches `master.cpp`.
**Ruling:** pending — human (contract-doc amendment; not one of CLAUDE.md's three
authoritative `docs/` documents, but still a human-ruling artefact per GOVERNANCE §3).
**Supersedes:** none.

---

## 2026-09-05 — Master::begin(dst == ADDR_host) is accepted; the host transacts with itself

**Context:** review round on #137 (red-team, LOW). `Master::begin()` refuses `dst == 0xFF`
and `dst >= kAddrCount`, but `ADDR_host` is itself a valid trunk address (`0x00..0x0F`), so
`begin(ADDR_host, …)` is accepted: the master transmits a request to itself and can book a
successful transaction against its own `stats_[ADDR_host]`. It does not crash or over-index
(ADDR_host is in range) — but a single-master trunk has no reason to address itself, and
`contracts/link-cpp.md` neither blesses nor forbids it. Adding a refusal is a behaviour
change to `begin()`'s contract, so it is recorded here rather than implemented speculatively
(CLAUDE.md working agreement: no speculative behaviour without a ruling or a safe default).
**Recommendation:** refuse `dst == host_addr_` in `begin()` (e.g. `Status::ReservedAddress`,
or a dedicated status) and state it in `contracts/link-cpp.md`, with a test. Low priority —
no corruption today, only a nonsensical-but-accepted input.
**Ruling:** pending — human (contract-doc amendment + a small behaviour change to `begin()`).
**Supersedes:** none.

---

## 2026-09-05 — an in-window CRC failure ends the attempt and is charged to the polled node

**Context:** review round on #137 (red-team, LOW). `Master::poll()` ends the open attempt on
ANY in-window CRC failure (`end_attempt(CrcFailed)`) without waiting out the rest of `T_resp`,
and charges `crc_failures` to `dst_`. A bad-CRC frame is by definition unattributable — its
source field did not survive the CRC check — so a hostile station emitting a short bad-CRC
frame early in node N's response window costs node N an attempt and a `crc_failure` even though
node N's own conforming answer arrives later in that same window and would have been accepted.
Repeated, trunk §7's failure accounting marks an innocent node SUSPECT on traffic it never sent
— squarely the hostile-module threat model CLAUDE.md names for an open platform.
**Recommendation:** the fast-fail is a literal reading of trunk §7 ("a CRC-failed response is a
failure"), so changing it is a spec question, not a code cleanup. Two candidate rulings: (a)
keep the fast-fail but do NOT charge `crc_failures`/health to `dst_` for a frame whose source
cannot be authenticated; or (b) do not surrender the attempt at all — count the CRC failure on
the bus, keep waiting out `T_resp`, and let a genuine answer still win. (b) costs latency only
in the already-failing case and removes the amplification entirely; (a) is the smaller change.
Recommend (b), with the bus-level count retained for diagnostics.
**Ruling:** pending — human (trunk §7 semantics; affects health/SUSPECT accounting).
**Supersedes:** none.

---

## 2026-09-05 — what should the Master do when the bus is NEVER idle for T_gap? (babble)

**Context:** review round on #137 (red-team, HIGH). `fire_pending()` re-evaluates the
gap-deferred transmit instant against the latest bus activity, so the engine never transmits
on top of an arriving frame. The unhandled case is the opposite one: if a station keeps bytes
on the wire continuously, `last_activity_ + T_gap` advances on every poll and the deferred
instant is pushed out **indefinitely** — no transmission, no retry, no `Failed`, `busy()` true
forever. trunk §3's "≥ T_gap of idle before transmitting" is physically unsatisfiable while
that continues, so *some* deferral is correct; deferring silently and unboundedly is not.
trunk §7 names babble as a failure mode, but this engine has no path to report it: the only
outcomes it can produce today are `Answered` and `Failed{Timeout|CrcFailed}`.
**Recommendation / what #137 now does:** option (a) below is IMPLEMENTED in #137; option (b)
remains open and is tracked in #138. (a) The engine no longer sits in `PendingTransmit`
indefinitely: the deferral is bounded by one worst-case frame (trunk §4) beyond the instant it
was originally deferred to, and — critically — the guard fires only when the bus has actually
DENIED a T_gap window in that time (the transmit instant is still in the future), never on
elapsed time alone. An elapsed-time-only guard cannot tell a busy bus from an infrequent
caller, and since `TRUNK_T_poll_us` (2000) exceeds that budget (1420 at `TRUNK_bit_rate`) it
abandoned every gap-deferred transaction and retry at the documented superframe cadence on a
completely idle wire. The transaction concludes `Failed{Timeout}` and NO per-node counter is
charged, since the request never reached the node and booking it a failure would feed trunk
§7's SUSPECT rule against an innocent node. (b) Still open: a caller cannot distinguish "the
node did not answer" from "the trunk was unusable"; that needs a distinct bus-fault
outcome/health transition, which changes `MasterEvent`'s contract and so wants a ruling.
**Note on process:** an earlier revision of this entry said the whole question was deliberately
left unimplemented in #137. That is superseded by the above — (a) shipped, (b) did not.
**Ruling:** pending — human (trunk §7 babble semantics; may need a new MasterEvent outcome).
**Supersedes:** none.

---

## 2026-09-05 — Master under a never-idle bus: bounded courtesy, then transmit (supersedes the babble entry)

**Context:** seventh review round on #137 (red-team at `afed239`, HIGH). The prior entry's
option (a) — conclude `Failed{Timeout}` once the bus has "denied a T_gap window" for one
worst-case frame — was the third bound of that shape to be falsified: sampled at `poll()`
instants, ONE stray byte per superframe made the bus look permanently busy, so a cheap
adversary (or a noisy line) blocked every transaction with a false "babble" outcome that
the caller reads as a node failure. The common root cause of all three: the engine observes
and transmits only at `poll()` instants, so any inference "the bus is unusable" drawn from
those samples is spoofable or a false positive, and any `Failed` it synthesises is
node-shaped. Two corrections to the record while here: (1) trunk §7 does NOT name babble —
the prior entry's "trunk §7 names babble as a failure mode" is wrong; the only authoritative
babble text is `specs/002-trunk-link-layer/spec.md` Edge Cases "Babble" ("the host discards
everything that is not the polled node's frame; the transaction in progress fails or succeeds
on its own merits; the babbling node's health is not adjusted on the host side"). (2)
contiguity of bytes within a frame (which `fire_pending()`'s protection argument relies on)
comes from spec.md's "Assumptions" transmission-time model, not trunk §4.
**Reading adopted (implemented in #137):** trunk §3 makes the host the only initiator ("no
multi-master arbitration, no CSMA, no token") and owes ≥ `T_gap` of idle after ITS OWN
transactions (FR-010's head clause: "the end of one transaction … and the start of the
next"). Deferring a transmission for bytes that are not the host's own is a courtesy on top
of that, bounded at `defer_origin + max_frame + T_gap` — long enough for any single frame
already on the wire at the deferred instant to finish AND receive its full gap (established
by construction in `fire_pending()`; demonstrated by `tests/unit/test_link_master.cpp`'s
"worst-case-length frame starting exactly at the deferred instant" case). Past the cap the
engine transmits on schedule and the transaction fails or succeeds on its own merits.
`MasterEvent::Failed` reasons stay exactly `Timeout | CrcFailed`; nothing is ever concluded
from the bus state. A trunk that stays jammed is found the way trunk §7 designed: every node's
transactions time out → BUS_FAULT via the per-node accounting (data-model §7).
**Tension acknowledged:** FR-010's parenthetical ("last byte transmitted or received") read
literally is unsatisfiable under continuous foreign traffic, so every option departs from a
literal reading somewhere; this one departs only for a station that is itself violating §3.
**Trade-off (assumed, re F3):** under a stuck driver each transaction now concludes after its
full three attempts (≈17 ms at the superframe cadence) instead of the falsified bound's ≈1.7 ms
false-Fail, so BUS_FAULT is reached ~10× later — in exchange no bus condition is ever misread
as a node outcome.
**Contract text:** `contracts/link-cpp.md` ("Master engine") and `data-model.md` §4 "Gap" are
amended in #137 to state the bound, marked *pending a ruling*; their previous wording
("deferred to that instant", "no earlier than `last_activity + T_gap`") described the
unbounded behaviour. Ruling wanted on the reading AND the amendment together.
**Still open (#138):** option (b) of the prior entry — a distinct bus-level outcome/counter so a
caller can tell "node silent" from "trunk unusable" (also wanted by the CRC-attribution entry
above for its bus-level count); and `begin()` transmitting without first draining the wire,
which means the cap's protection guarantee for a fresh `begin()` assumes `poll(now)` ran
immediately before it (true of every test and the intended F3 loop; not enforced). trunk §10
(open questions) has six numbered items; this deserves a seventh — a human edit to an
authoritative doc.
**Ruling:** pending — human (trunk §3/§7 reading; contract amendment; T3 artefacts).
**Supersedes:** the 2026-09-05 entry "what should the Master do when the bus is NEVER idle for
T_gap? (babble)" — its option (a) is withdrawn as falsified; its option (b) remains open in #138.

## 2026-09-06 — bounded courtesy: the worst-case conclusion time is larger than the entry above states (FLAG-delimited babble)

**Context:** red-team at `40355cf` (#137, MEDIUM). The entry above and the suite's "within a
symbol-derived bound" case gave the time for a full three-attempt transaction under continuous
babble as `3·(F + 2G + B) + 3·(n·B + R) + 6·P` (F = `kMaxWire` byte times, G = `T_gap`,
B = one byte time, R = `T_resp`, P = poll cadence, n = request bytes). That is the bound for
FLAG-FREE filler only: the filler never opens a frame, so the `T_resp` in-flight hold ("the
timeout gates the START BIT — a frame that opened inside the window is allowed to finish",
trunk §3) is never entered. A station that opens a frame on the last wire slot inside each
attempt's window and streams `kMaxUnstuffed` escaped FLAGs holds that attempt's timeout off
for one worst-case frame — exactly `kMaxWire·B` (= F), by construction from the Deframer's
`Discard::TooLong` limit plus `frame_arriving()`'s one-byte slack; a second frame cannot add
to it because its opening FLAG lands at or after the deadline, outside the window.
**Corrected bound (implemented in #137):** `3·(F + 2G + B) + 3·(n·B + R + F) + 6·P` —
≈ 9.7 ms at a 1 µs cadence / 1 Mb/s (measured 9.66 ms: tight), ≈ 21.7 ms at the superframe
cadence, ≈ 88.8 ms at the fallback rate and superframe cadence (measured 84 ms). Pinned by
two new cases in `tests/unit/test_link_master.cpp` (the FLAG-delimited adversary at both
cadences and both rates; the single-attempt hold pinned EXACTLY at `deadline + kMaxWire·B`).
The "≈17 ms" in the entry above is therefore the FLAG-free figure; the worst case at the
superframe cadence is ≈ 21.7 ms, and the "~10× later BUS_FAULT" trade-off becomes ~13×.
What is unchanged: `Failed{Timeout}` on the node's merits, never `CrcFailed`, never a Failed
synthesised from the bus state; three transmissions; `busy()` clear afterwards.
**Tension with trunk §6:** "host-visible within (backplane module-poll period) + (≤ 2 × T_poll),
independent of load" is not met against such a station — one transaction alone may span up to ~11
superframes (the bound; 6 measured at 1 Mb/s). §6 describes a conforming bus; a station transmitting outside its own response
window is a §3 violator and the spec's remedy is §7's BUS_FAULT, not a faster conclusion. If
the maintainers want a tighter worst case, the lever is the in-flight hold's length (today one
worst-case frame, i.e. the Deframer's `kMaxUnstuffed`), not the courtesy cap. Recommended:
accept the figure; note it against §6 in the trunk §10 item the entry above asks for.
**Ruling:** pending — folded into the "bounded courtesy" ruling above.
**Amends:** the 2026-09-05 "bounded courtesy" entry's ≈17 ms / ~10× figures (that entry's
reading and contract text are unchanged).
**Supersedes:** none — amends, not replaces, the 2026-09-05 "bounded courtesy" entry (its reading stays live; see **Amends:**).

## 2026-09-06 — a bit-rate change while another station's frame is still arriving: what does the wire model mean?

**Context:** red-team at `40355cf` (#137, LOW). `Master::poll()` computes every drained
byte's END as `start + byte_time_us(wire.bit_rate())` at DRAIN time; `ByteWire::receive()`
reports a byte's start instant only, not its duration. After `set_bit_rate()` upwards (trunk
§7's recovery from the fallback rate back to `TRUNK_bit_rate`), bytes another station put on
the wire at the OLD, slower rate are recorded as ending ~76 µs early, the engine perceives
gaps > `T_gap` between them, and a gap-deferred transmit can go out INSIDE that frame
(reproducer: frame spanning [494, 12706) at the fallback rate, rate raised at 494 + 10 slow
bytes, host transmits at 1414). `fire_pending()`'s "never transmits over an arriving frame"
holds by construction only at a CONSTANT rate; its comments and the T-4 case now say so
(rule 11). Nothing in the suite asserts the collision invariant across a rate change.
**Options:** (a) treat it as a modelling artefact — on real hardware a UART re-rated mid-frame
receives framing errors/garbage, not the sender's bytes, so `MockWire` handing the old-rate
bytes over intact after the change is the unrealistic part; the ByteWire contract
(`byte-wire-and-clock.md`) would state that bytes already queued at a rate change are
delivered as garbage / dropped, and no engine change is needed. (b) extend `ByteWire::receive()`
to report each byte's duration (or the rate it was received at) so the engine can compute true
ends — an interface change for F3/F4. (c) have the engine hold off for one worst-case frame at
the OLD rate after any upward rate change — simple, but re-introduces a fixed hold of the kind
this PR removed elsewhere. **Recommended:** (a), as a contract clarification; it matches the
physics and keeps the engine's inference honest without new state. Until ruled, the claim in
`master.cpp` is narrowed rather than the behaviour changed.
**Where it lives:** #138 (Master follow-ups), alongside the `begin()`-drain assumption, which
is the same shape of gap (a protection guarantee that holds only under an unstated operating
assumption).
**Ruling:** pending — human (ByteWire contract; F3/F4 interface).
**Supersedes:** none.

## 2026-09-06 — Master::set_bit_rate(0) is refused; the contract has no refusal clause

**Context:** review at `e3af74d` (#137, LOW). `contracts/link-cpp.md` specifies `set_bit_rate`
as "pass-through to the wire + `BusStats.rate_changes`" — no refusal, no return value. The
engine calls `byte_time_us(wire_.bit_rate())` on every `poll()`, and `byte_time_us` has a
nonzero precondition (`link/link_types.hpp`): a zero rate accepted here would make the engine
violate its own precondition from the inside (an assert in a debug build, a divide-by-zero
otherwise — red-team on #137, LOW). Implemented in #137: `bps == 0` returns without forwarding
and without bumping `rate_changes` (pinned by `tests/unit/test_link_master.cpp` "set_bit_rate(0)
is refused"). Every other divergence from that contract file in this PR was logged here; this one
was not (review, LOW) — recorded now.
**Options:** (a) refuse silently, as implemented — the caller (F3's HealthTracker, whose `Probe`
rates come from trunk §9's two nonzero constants) can never legitimately pass 0, so a silent
no-op is the least-surprise behaviour and keeps the `void` signature; (b) return a `Status`
(`ReservedAddress`-style refusal code, or a new one) so a misuse is observable — an interface
change for F3; (c) clamp to `TRUNK_bit_rate_fallback` — rejected: no rate is a defensible
stand-in for "no rate". **Recommended:** (a), with the contract text amended to say so (done in
#137, marked pending); revisit if F3 ever computes a rate rather than selecting one of §9's.
**Ruling:** pending — human (contract text).
**Supersedes:** none.

## 2026-09-06 — Deframer::in_frame() is a public member the contract's Deframer listing did not have

**Context:** review at `3a15d29` (#137, MEDIUM). `contracts/link-cpp.md` "Frame codec" listed
`Deframer`'s public surface as exactly `Deframer()`, `feed`, `reset`, `stats`. #137 added
`bool in_frame() const` (`state_ != Hunting`) so `Master::frame_arriving()` can pair the
parser's state with byte cadence for the trunk §3 T_resp in-flight test (a response whose
START BIT arrived inside the window must be allowed to finish). `frame.hpp` is US1's closed
deliverable (T027/#45), so this is drift in a settled artefact; every other contract divergence
in #137 was logged here and this one was not — recorded now, and the listing is amended in
#137 (marked pending).
**Options:** (a) accept the member as part of the codec's contract, documented as a STATE
predicate only (it never goes false on a quiet wire — the T_resp hold needs cadence on top of
it, which is why `Master` owns that pairing rather than the Deframer); (b) keep it out of the
contract and have `Master` track "a FLAG has been seen since the last discard" itself — a
duplicate of parser state the Deframer already holds, and a second place for the two to
disagree; (c) expose a richer query (e.g. the accumulator length) — more surface than any
caller needs today. **Recommended:** (a).
**Ruling:** pending — human (US1 contract text).
**Supersedes:** none.

## 2026-09-06 — Master::set_bit_rate refuses any rate whose byte time truncates to 0 µs (amends the set_bit_rate(0) entry above)

**Context:** red-team at `3a15d29` (#137, LOW). The entry above records the refusal of
`bps == 0` on the grounds that `byte_time_us()` has a nonzero precondition. The same hazard sits
one step out: any `bps > 10 000 000` passes that guard and makes `byte_time_us(bps) ==
10000000u / bps == 0`, at which point `frame_arriving()` degenerates to `now_us <= last_rx_us_`
(the T_resp in-flight hold disappears) and `max_frame_us()` becomes 0 (the courtesy cap
collapses to `defer_origin + T_gap`) — both protections this PR adds become silent no-ops.
Not reachable from trunk §9's own rates (1 Mb/s, 115 200), hence LOW. Implemented in #137: the
refusal is `bps == 0 || byte_time_us(bps) == 0`, i.e. "a byte must take at least 1 µs at this
rate" — the property the engine's timing arithmetic actually needs, stated once. Pinned by
`tests/unit/test_link_master.cpp` "set_bit_rate() refuses a rate whose byte time truncates to
zero".
**Options:** as the entry above — (a) refuse silently (implemented); (b) return a `Status`;
(c) clamp. A further option (d): restrict `set_bit_rate` contractually to trunk §9's two rates.
**Recommended:** (a) with the byte-time condition, not (d): §9's rate table is the protocol's,
and a generic "≥ 1 µs per byte" precondition does not need re-stating if it ever grows.
**Ruling:** pending — human (contract text; folds into the ruling on the entry above).
**Amends:** the 2026-09-06 "set_bit_rate(0)" entry's refusal condition (`bps == 0` becomes
`bps == 0 || byte_time_us(bps) == 0`); its options and recommendation stand.
**Supersedes:** none — amends, not replaces, the 2026-09-06 "set_bit_rate(0)" entry above (its reading stays live; see **Amends:**).

## 2026-09-06 — the protection claimed for the bounded courtesy was FALSE at 3a15d29: poll()'s drain loop stopped early

**Context:** red-team at `3a15d29` (#137, HIGH). The 2026-09-05 "bounded courtesy" entry and
`fire_pending()` claimed, by construction, that "a frame whose start bit lands at or before
`defer_origin + T_gap` is never transmitted over", resting on the drain loop recording EVERY
received byte's end in `last_activity_`. The recording was not unconditional across a `poll()`:
the loop `break`-ed on the byte that concluded an attempt (Answered, or an in-window CRC
failure), leaving bytes already due behind it unread, and `fire_pending()` at the bottom of the
same `poll()` — or a `begin()` the caller issued on the terminal event, the intended F3 loop —
judged the bus idle from a `last_activity_` that predated them. Three reproducers (the engine's
own retry after a CRC failure; the polled node's `Kind::Duplicate` second copy still arriving
when the host starts the next transaction; the F3 loop with a third station's frame) each
transmitted mid-frame at the `T_poll` cadence. Fixed in #137: the drain loop no longer breaks —
every byte due at `now_us` is read, and the attempt-ending byte's outcome is preserved because
the acceptance checks are gated on `awaiting` (re-evaluated per byte and false once the attempt
has ended). Pinned by three cases under "the drain loop reads every due byte". With that fix the
by-construction argument holds as stated (at a constant bit rate, see the "rate change" entry):
the last byte drained at `now` has start <= now < end, so `last_activity_ > now` whenever a
frame is arriving. The `begin()`-without-`poll()` gap tracked in #138 is unchanged by this: its
guarantee assumes `poll(now)` immediately precedes `begin()`, which — after this fix, and not
before it — is sufficient.
**Also changed:** `discards` attribution (review at `3a15d29`, LOW). A frame delivered while a
transaction is open but NOT awaiting a response (gap-deferred before its first or a retried
transmission) used to be charged to `dst_`; spec US2 AC6 scopes the per-destination `discards`
to frames "arriving during an open response window". Now charged to the frame's own claimed
`src` (when in range), as when fully idle. Diagnostic-only (`discards` does not feed trunk §7's
SUSPECT accounting). Contract text amended in #137, marked pending.
**Ruling:** none needed for the fix (a bug against the PR's own stated property); the
attribution change folds into the pending ruling on the amended contract text.
**Supersedes:** none.

---

## 2026-09-06 — Master's constructor does not validate host_addr; an out-of-range value fails silently

**Context:** review at `2056e56` (#137, LOW). `begin()` refuses `dst >= kAddrCount` and
`dst == 0xFF` (entries above), but the constructor's `host_addr` gets no guard. It reaches the
wire as every request's `src` and is the acceptance predicate `f.dst == host_addr_` in
`poll()`. `Master m(wire, clock, 0xFF)`: `encode_frame` validates only `f.dst`, so requests go
out with `src = 0xFF`; a conforming node mirrors it into its answer's `dst`, and the host's own
Deframer discards every such answer as `Discard::ReservedAddress` (trunk §5). Every transaction
then runs three attempts and concludes `Failed{Timeout}`, charging three timeouts per node
toward SUSPECT (trunk §7) with no diagnostic. (Other out-of-range values, `0x10..0xFE`, are
not discarded by anything — the engine works with them, in violation of trunk §5's address
range.) Proved by construction from `link/frame.cpp`'s reserved-address discard; that every caller in the repo passes `ADDR_host` is the current
contents of the repo — a control, not a guarantee. Same class as the `begin(dst == ADDR_host)`
entry above (misuse-hardening of a construction-time constant, not a defect in the engine as
used), so recorded rather than implemented speculatively; the precondition is now STATED on the
constructor in `master.hpp` (trunk §5: `0x00..0x0F`).
**Options:** (a) `begin()` returns `Status::ReservedAddress` while `host_addr_ >= kAddrCount`
(the constructor cannot return a status; this makes the misuse observable at the first call
that would put it on the wire, with a test at exactly `kAddrCount` and at `0xFF`); (b) the
constructor substitutes `ADDR_host` — silent, and a different kind of surprise; (c) leave it
stated-only, since F3 is the sole constructor caller and passes `ADDR_host`.
**Recommendation:** (a), together with the `begin(dst == host_addr_)` refusal above — both
are one ruling on what `begin()` refuses, and one contract clause.
**Ruling:** pending — human (contract-doc amendment + a small behaviour change to `begin()`).
**Supersedes:** none.

## 2026-09-06 — a discarded frame whose claimed src is out of range (0x10..0xFE) is counted nowhere; FR-011 says every discard MUST be counted

**Context:** review at `5a458c2` (#137, MEDIUM). `poll()` charges a discarded frame to `dst`'s
`AddrStats` while `dst`'s response window is open (spec US2 AC6), otherwise to the frame's
own claimed `src` — guarded by `f.src < kAddrCount`, because `AddrStats` is a
`kAddrCount`-entry table (FR-011a: "per trunk address") and an intact frame's `src` is
wire-derived: the Deframer refuses only `dst == 0xFF`, so `src` can be any byte
`0x00..0xFE`. A frame claiming `src = 0x40` while the host is idle or gap-deferred is
therefore discarded and counted in no counter at all — every `stats(a).discards` stays 0 and
`BusStats` has no discard field. FR-011 (`spec.md`) says such frames "MUST be counted
(FR-011a) so tests and the simulator can observe them", with no in-range qualifier; FR-011a's
counter block is per trunk address, so the two requirements can only both be met for
in-range sources. Proved by construction from the table size; `tests/unit/test_link_master.cpp`
"an unsolicited frame while idle whose claimed source is exactly kAddrCount…" pins the
uncounted outcome (it exists to catch the off-by-one write under ASan). `frame.cpp`'s
Deframer does not itself count either (its discards are visible only through `Master`).
**Options:** (a) a bus-level `discards` counter in `BusStats` (data-model.md `BusStats`
gains a field; FR-011a's "per bus" list gains "frames discarded with no attributable
address") — the reading that keeps FR-011 unconditional; (b) amend FR-011 to "counted
against the attributed address when there is one" — records the gap rather than closing it;
(c) have the Deframer refuse `src >= kAddrCount` as a reserved/invalid address, so the frame
never reaches `Master` as an intact frame (trunk §5's range is `0x00..0x0F`; but §5 reserves
only `0xFF`, so this widens the Deframer's refusal beyond the spec text and removes the
observability rather than adding it).
**Recommendation:** (a), folded into #138 item 3 (bus-level outcome/counter) — same field
family, same data-model amendment, and the CRC-attribution entry above also wants a bus-level
count. Not added in #137: a `BusStats` field is a data-model change and this PR's
contract amendments already await a ruling.
**Ruling:** pending — human (data-model amendment).
**Supersedes:** none.

## 2026-09-06 — the T_resp in-flight hold was bounded in BYTES, not time; a time cap was added (amends the FLAG-delimited babble entry above)

**Context:** red-team at `9547634` (#137, HIGH). The 2026-09-06 "FLAG-delimited babble" entry
says the in-flight hold is "exactly `kMaxWire·B` (= F), by construction from the Deframer's
`Discard::TooLong` limit plus `frame_arriving()`'s one-byte slack". That was true only for a
CONTIGUOUS stream. `frame_arriving()` is sampled at `poll()` instants against the MOST RECENT
byte (`now_us <= last_rx_us_ + B`); a station that puts one byte on the wire at every poll
instant satisfies that at every observation the engine makes, and the silence between polls
is never in view. The hold then ended only at `Discard::TooLong` — ~`kMaxWire` wire bytes,
i.e. ~`kMaxWire` POLL PERIODS: 283 850 µs per attempt at the superframe cadence for 143
attacker bytes (0.5 % duty), 852 000 µs for a three-attempt transaction, linear in the poll
period and independent of bit rate. `busy()` true throughout — a liveness/starvation defect
(it does terminate), and a falsified bound stated in four places (`master.hpp`,
`master.cpp`, `contracts/link-cpp.md`, the test's "this is the maximum, not merely an
instance"). Same class as the transmit-side deferral fixed with the courtesy cap; the
receive side had no symmetric cap.
**Fix (implemented in #137):** `frame_arriving()` additionally requires
`now_us <= resp_open_us_ + max_frame_us()` — one worst-case frame from the opening FLAG,
symmetric with the courtesy cap. Labelled: the cap is the MAXIMUM hold at any cadence **by
construction** of the conjunction; for a contiguous stall the cap and the cadence bound
release at the same instant (`deadline + F` when the FLAG lands at `deadline − 1`), so the
contiguous figure and its test are unchanged; no legitimate response can reach the cap (at
most `kMaxWire` contiguous bytes, SC-008's achievable maximum 140 — it closes ≥ 2B before
it). **Demonstrated** by three cases in `tests/unit/test_link_master.cpp` (red before the
cap, green after): one byte per superframe poll releases at the first poll past
`resp_open + F` at both rates; the boundary is exact (`resp_open + F` still holds, `+ 1 µs`
does not); a whole transaction under one byte per poll with a hostile FLAG in every window
concludes `Failed{Timeout}` inside `3·(F + 2G + B) + 3·(n·B + R + F) + 6·P` at both rates.
**Effect on the figures above:** the corrected bound in the entry above now holds at EVERY
poll cadence (before, only at cadences where a byte time exceeds the poll period). The
"~11 superframes" worst case and the ~13× BUS_FAULT trade-off stand; the lever remark
("the in-flight hold's length") now names a real knob: the cap term, not the Deframer limit.
**Alternative considered and rejected:** inter-byte gap detection in the drain loop
(`deframer_.reset()` when a byte starts more than one byte time after the previous ended).
More machinery, a tolerance choice that itself changes the bound (a lenient tolerance gives
2F), and FR-011 counting questions for the synthesised discard. The cap is one conjunct.
**Contract impact:** `contracts/link-cpp.md` (Master engine bound paragraph) and
`data-model.md` §4 "Response acceptance" now state the cap — amended in #137 and marked
pending, folded into the "bounded courtesy" ruling.
**Ruling:** pending — folded into the "bounded courtesy" ruling above.
**Amends:** the 2026-09-06 "FLAG-delimited babble" entry's "by construction … exactly F"
sentence (true of a contiguous stream; the cap makes it true at any cadence).
**Supersedes:** none — amends, not replaces, the 2026-09-06 "FLAG-delimited babble" entry (its reading stays live; see **Amends:**).

## 2026-09-06 — the set_bit_rate byte-time guard screens one caller; `wire_.bit_rate()` is the value the engine computes from (amends the two set_bit_rate entries above)

**Context:** red-team at `2627be9` (#137, LOW). The two entries above frame the refusal in
`Master::set_bit_rate` as "the property the engine's timing arithmetic actually needs, stated
once". It is stated on one door. `ByteWire::set_bit_rate` is public and unguarded, and
`max_frame_us()` / `frame_arriving()` divide by `wire_.bit_rate()` unconditionally — so the
rate the engine's two protections (the T_resp in-flight time cap, the courtesy cap) are
computed from is whatever the wire reports, not what the Master guard screened. Their
reproducer sets 20 Mb/s through `MockWire::set_bit_rate` directly while still delivering bytes
at a 10 µs cadence: `max_frame_us()` is 0, the courtesy cap collapses to `defer_origin + T_gap`,
and the engine transmits into a frame another station opened 50 µs earlier — the HIGH class
this PR fixed, re-reachable through the other door. That door is the one `MockWire`'s
`Kind::Rate` step (T030) and F4's virtual wire will use, since they drive the rate from
scenario data. **Honest scope (rule 11):** the reproducer's wire is internally inconsistent
(reports 20 Mb/s, delivers at 1 Mb/s); what it establishes is that the guard is a control on
one caller, not a guarantee about `bit_rate()`. **Not reachable today** — no in-repo `ByteWire`
reports a rate outside trunk §9 (a control: the current contents of the repo).
**Options:** (a) state the precondition where it belongs — on `ByteWire` itself, in
`contracts/byte-wire-and-clock.md`: "`bit_rate()` reports a rate at which a byte takes at least
1 µs (`byte_time_us(bit_rate()) >= 1`); the engine's timing is undefined otherwise" — and keep
the Master guard as the engine-side check of its own input; (b) re-check `byte_time_us(
wire_.bit_rate()) >= 1` on every poll and treat a violation as … something (there is no good
"something": refusing to poll is a hang, transmitting is the reproducer); (c) nothing beyond
the Master guard, documented as one-door.
**Recommended:** (a). A wire that reports a rate its own byte model cannot express is a
broken wire, and a precondition on the interface is the honest place to say so; the F4
virtual wire and the `Kind::Rate` step then carry the obligation explicitly, and (b) buys no
safe behaviour. Not implemented in #137: a `ByteWire` precondition is a contract change and
the maintainer's ruling. The `master.cpp` `set_bit_rate` comment now says the guard screens
this caller only.
**Ruling:** pending — human (contract text; folds into the set_bit_rate ruling above).
**Amends:** the "stated once" sentence in the two 2026-09-06 set_bit_rate entries.
**Supersedes:** none — amends, not replaces, the two 2026-09-06 set_bit_rate entries above (its reading stays live; see **Amends:**).

---

## 2026-09-06 — the third statement of the T_gap rule (`byte-wire-and-clock.md` "What the engines guarantee to the wire") was left unconditional by the bounded courtesy

**Context:** review at `0263d0f` (#137, MEDIUM). The bounded courtesy (2026-09-05 entry above)
lets the Master transmit past `defer_origin + max_frame + TRUNK_T_gap_us` while bytes are
still arriving — zero idle since the last received byte's stop bit — and
`tests/unit/test_link_master.cpp` "under continuous babble the request goes out exactly at
deferred_to + kMaxWire byte times + T_gap when polled every microsecond" demonstrates it
(green in the `native` job at `928877c`, run 34021853034). #137 amended the two places that
state the T_gap rule as a state-machine description (`contracts/link-cpp.md` "That push-out
is bounded", `data-model.md` §4 "Gap") but not the third, `contracts/byte-wire-and-clock.md`
§"What the engines guarantee to the wire": *"Never call `transmit()` … nor within
`TRUNK_T_gap_us` after the last received byte's final stop bit (Master)."* That is the
strongest of the three wordings — an engine→wire guarantee — and an F3/F4 implementer
reading it would rely on an invariant the engine no longer holds.
**Fix in #137:** the bullet is amended in place (marked *pending a ruling*) to state the
exception in the same terms as `link-cpp.md`: the unconditional rule holds until the
courtesy cap; past it the Master transmits on schedule (trunk §3: sole initiator, no CSMA).
No behaviour changes; no test changes. What the engine actually guarantees the wire is
therefore: never before the previous transmission's returned instant (unconditional), and
never within `T_gap` of received activity *unless* that activity has already deferred the
transmission by one worst-case frame plus `T_gap`.
**Recommended:** rule as one question with the 2026-09-05 "bounded courtesy" entry — if
the courtesy is accepted, all three statements read alike; if it is rejected (FR-010
"never transmit into activity" kept absolute), `byte-wire-and-clock.md` reverts to its
first wording with the other two, and the babble outcome question reopens.
**Ruling:** pending — folded into the "bounded courtesy" ruling above.
**Amends:** the 2026-09-05 "bounded courtesy" entry's list of amended contract text (it
named two of the three statements of the rule).
**Supersedes:** none — amends, not replaces, the 2026-09-05 "bounded courtesy" entry (its reading stays live; see **Amends:**).

---

## 2026-09-06 — Mull path filters are safe at RUN time; the "no include/exclude paths" rule was measured at compile time only

**Context:** `deep-verify` timed out at its 45-minute limit on every push of PR #137 from
`3a15d29` on (eight runs), and `attack-pr` three times at 50 with no verdict (`e1978ab` on
#128; `150d256`, `928877c` on #137). The mutation step was the cost:
`tools/mutate.sh` instruments every translation unit and the runner executed every mutant
it found — 16 906 across the five `link/` oracle binaries at #137's round 19, of which
`tools/mutate_report.py` kept **122** (only `l3/ link/ core/` on changed lines count; 2 671
per binary are Catch2's amalgamated source). `test_link_master` alone: 4 050 mutants,
14 m 30 s on 12 cores, and the runner has 4. The harness's recorded rule (research.md trap
(4), `contracts/tooling.md` step 3, the comments in `mutate.sh`) says `includePaths`/
`excludePaths` "must not be used at all" because excluding Catch2's `main()` TU removes the
mutant dispatch. That was measured with the keys in the **compile-time** config, where it
is true. Measured today on the same round-19 binaries with the keys in the **run-time**
config only (`MULL_CONFIG` → a file with `includePaths: [^<root>/(l3|link|core)/.*]`,
no rebuild): the runner discovers 4 050 mutants and executes 260 — exactly the set
`in_scope()` keeps — in 43 s instead of 14 m 30 s, and all 260 statuses are identical to
the full run (228 killed / 30 survived / 2 timeout both ways; `tools/mutate_diff_reports.py`
lists any mutant that differs, and listed none). Dispatch is unaffected because the filter
is applied after discovery, in the runner, not in the plugin. Demonstrated by that
comparison, on Mull 0.34.0 / LLVM 14. CI runs the LLVM 18 package of the same release;
the gate-budget PR's own `deep-verify` cannot check that (its diff has no scope-dir source,
so the mutation step is a no-op there — #141 review, HIGH), so it was checked in a
`ubuntu:24.04` container with the CI recipe (clang 18.1.3, the pinned Mull LLVM-18 `.deb`,
`--diff origin/main --require`) on #137's tree at `1057568`: the same gate line,
`mutants=122 killed=112 survived=10 labelled[equivalent=8 accepted=2] unlabelled=0`, PASS,
in 2 m 44 s on 12 cores; the unfiltered old-script run in the same container is the
LLVM-18 oracle for the per-mutant comparison (recorded on the PR). Labelled (rule 11): the
"executes only scope-dir mutants, same verdicts" claim is **demonstrated** on LLVM 14
locally and on LLVM 18 in that container; that the 4-core GitHub runner behaves as the
container is **assumed** (core count changes time, not verdicts) until the first T2 push
after merge runs it — the log would show the old ~4 000-mutant counts if the filter matched
nothing there.
**Recommendation:** (a) phase-2 `mull.yml` carries `includePaths` derived from
`mutate.cfg`'s `scope_dirs` (done in the gate-budget PR); the compile-time config stays
mutators-only; the report post-filter stays the gate for what it SEES — it can only remove
mutants, never restore ones the runner declined to execute, so a filter regex that silently
misses one dir would narrow the gate with no signal (#141 review, LOW): `mutate_report.py`
therefore fails a diff-scoped run in which a changed dir has no executed mutant at all (per
changed dir, any line; exempt only when every changed file there is
`mutation-exempt(no-body)`), and `mutate.sh` anchors the regexes on `pwd -P`. A regression
in the runner filter then either makes the run slower or fails it — never narrows it
silently. (b) Amend research.md trap (4)
and `contracts/tooling.md` step 3 to say "at compile time" (done in place, marked). (c) Do
NOT reach for the levers that would make the run faster by making the gate smaller:
`timeout_ms`/`--minimum-timeout` (Timeout ranks as killed), `--coverage-info` (uncovered →
`NoCoverage`, never triaged), a shorter oracle list, or Mull's `gitDiffRef` (drops added
files — the 2026-08-28 entry above). Each is listed so it is not mistaken for free.
**Ruling:** pending — human (tooling contract amendment; `tools/mutate.sh` is gate machinery).
**Supersedes:** none — amends the "corrected measurement" entry of 2026-08-28 (its
`gitDiffRef` finding stands; this entry narrows the *path-filter* finding to compile time).

---

## 2026-09-06 — T034's SC-004 loop bridges MockWire by hand instead of driving it through Kind::Duplicate/CrcError/Silence

**Context:** PR #145 review @ `9e28db5` (MEDIUM) flagged that
`tests/unit/test_link_loop.cpp` (T034, spec 002 issue #52) does not exercise SC-004's
fault matrix through `MockWire`'s own `Kind::Duplicate`, `Kind::CrcError` or a `Respond`
with `delay_us >= TRUNK_T_resp_us` — the mechanisms #52's own task text names ("the
mock's handler for node *n* is `Responder` *n*"). It instead builds a hand-rolled
bidirectional bridge (`host_wire`/`node_wire`, `run_transaction()`) from `MockWire`'s
public surface (`inject_bytes`/`transcript`/`advance_to`) and shapes each attempt's fault
by hand. The reason is real, not an oversight: `MockWire::schedule_respond()`
(`tests/support/mock_wire.cpp`) always fabricates the answer itself — it echoes the
request's own payload rather than invoking a node's `RequestHandler` — so it cannot
exercise a real `Responder`'s replay buffer, which is exactly the property SC-004 exists
to prove (`stats().replays_served`, "handler invocations == 1 per new sequence"). Wiring
`MockWire` itself to call through to a real `RequestHandler` is out of scope for #52
(named as such in the file's own header comment and in tasks.md), and is the same gap
`specs/002-trunk-link-layer/contracts/mock-wire.md:16` already documents as unmet.
**Recommended:** read #52's "each node's `MockWire` handler being that node's `Responder`"
as satisfied by the hand-built bridge (it still runs a real `Master` and a real
`Responder`, over `MockWire`'s existing byte-level RX/TX/transcript surface, with no new
`Kind` and no change to `MockWire`'s step semantics — the bridge supplies only what
`Kind::Respond` cannot yet do), rather than blocking #52 on a `MockWire` rewrite. File the
follow-up named in the PR #145 review/red-team ("make `MockWire::Kind::Respond` answer
via the node's `RequestHandler`, per `contracts/mock-wire.md:16`") as its own issue so
T039 (#57) and T042 (#60) can extend one shared loop instead of each hand-building their
own bridge.
**Ruling:** pending — human (accept the bridge as meeting #52's criterion, or amend the
criterion/file a blocking prerequisite issue instead).
**Supersedes:** none.

---

## 2026-09-06 — SC-004's "retry 1"/"retry 2" columns collapse to one case for Drop/CrcError at TRUNK_retries == 2

**Context:** PR #145 review @ `9e28db5` (MEDIUM) found that
`tests/unit/test_link_loop.cpp`'s "drop through retry 2" and "CRC-corrupted response
through retry 2" cases scripted the identical fault sequence as their "through retry 1"
siblings ({Drop,Drop,Clean} and {Corrupt,Corrupt,Clean} respectively) and asserted
nothing their sibling did not. This is not a copy-paste slip: with `TRUNK_retries == 2`
there are only 3 transmissions per transaction (attempts 0, 1, 2), so for a fault that
must clear before Master can succeed (Drop, CrcError — as opposed to Duplicate/
DelayPastTResp, where the *stale* copy is what "retry 2" delivers, genuinely
distinguishing it from "retry 1"), there are only three distinguishable outcomes:
recovers at attempt 1 ("at attempt 0"), recovers only at attempt 2 (the full retry
budget — labelled "through retry 1" in the file, since the fault persists through that
retry), or never recovers ("after give-up"). A fourth, distinct "through retry 2"
still-recovers case cannot exist for these two fault kinds: recovering after attempt 2
would require a 4th transmission, which `TRUNK_retries == 2` does not allow. #52's task
text (`specs/002-trunk-link-layer/tasks.md` T034) nonetheless states the matrix as
{drop, duplicate, delay-past-T_resp, corrupt} × {attempt 0, retry 1, retry 2, after
give-up} — 16 cells — naming 4 positions per fault uniformly.
**Recommended:** the safe default applied in PR #145: drop the two non-distinguishable
cells (14 SC-004 cases, not 16, for this reason alone — Duplicate and DelayPastTResp keep
all 4 positions, since their "retry 2" case is genuinely distinct) rather than keep
verbatim-duplicate tests solely to match a literal cell count, and record why here rather
than in a code comment. If a maintainer instead wants 16 always-distinct cells, that
requires either raising `TRUNK_retries` for this suite alone (not proposed — it is a
protocol constant, golden rule 1) or redefining what "retry 2" asserts for a
non-terminal-recovery fault when only 3 attempts exist.
**Ruling:** pending — human (accept 14 SC-004 cases for the Drop/CrcError rows, or amend
tasks.md's T034 matrix description).
**Supersedes:** none.

---

## 2026-09-06 — an idle-time discard is charged to the frame's CLAIMED in-range src; nothing authenticates it (amends the out-of-range entry above)

**Context:** review at `1a55116` (#137, LOW). The out-of-range entry above records that a
discarded frame claiming `src >= kAddrCount` is counted nowhere. Its in-range half was not
recorded: with no transaction open (or one gap-deferred), `poll()` charges the discard to
`stats_[f.src]` — spec US2 AC6 and issue #47 AC6 scope the per-destination counter to frames
"arriving during an open response window" (the `awaiting` branch, correct and tested); the
`else` branch is a design choice made in #137 beyond that criterion. `src` is wire-derived and
unauthenticated (trunk §5 reserves only `0xFF`), so any station injecting intact frames with
`src = 0x03` while the host is idle inflates `stats(0x03).discards` and node 3 never
transmitted; nothing downstream can tell the two apart. **Impact today:** diagnostics only —
no health or scheduling decision reads `AddrStats::discards` (a control: the current contents
of `core/` and `link/`); it becomes load-bearing the moment `discards` feeds trunk §7
SUSPECT/OFFLINE accounting, which is the same forgeability the "not attributable to a
specific `dst_`" CRC branch was written to avoid.
**Options:** (a) as the entry above — a bus-level `discards` counter in `BusStats` for every
discard with no open window, in-range or not, so an unattributable discard is never charged
to an address (per-address discards then mean "during that address's own window" and nothing
else); (b) keep the claimed-src attribution and document it as unauthenticated, forbidding
health logic from reading it; (c) drop the `else` branch and count idle-time discards nowhere
(worsens the FR-011 gap the entry above records).
**Recommendation:** (a), the same field and the same data-model amendment as the out-of-range
entry — one counter closes both halves. Folded into #138 item 3 (bus-level outcome/counter),
where the forgeability of the in-range half is now noted alongside the out-of-range half. Not
changed in #137: the same data-model ruling is pending.
**Ruling:** pending — human (data-model amendment; folds into the out-of-range entry's ruling).
**Amends:** the out-of-range entry above (its "otherwise to the frame's own claimed `src`"
description of the code is complete; this entry records that the in-range half is forgeable).
**Supersedes:** none — amends, not replaces, the 2026-09-06 out-of-range entry (its reading stays live; see **Amends:**).

---

## 2026-09-06 — correction to the claimed-src entry above: the counting requirement is FR-011/FR-011a, not AC6, and `awaiting` is wider than "the window"

**Context:** review at `9632347` (#142, LOW). The entry above attributes to "spec US2 AC6" a
scoping AC6 does not state. `specs/002-trunk-link-layer/spec.md` AC6 says only that such a
frame "is discarded and the window keeps running" — nothing about a counter. The counting
requirement is FR-011 ("frames arriving while no transaction is open" are among the frames
that MUST be discarded *and* MUST be counted) and FR-011a (the per-address counter block).
Two corrections to the record the ruling will be made from:
(a) the `else` branch is not a design choice "beyond" any criterion — FR-011 requires an
idle-time discard to be counted *somewhere*, so the branch answers a requirement; what it
chooses is *where* (the frame's claimed `src`). That is exactly why the entry's option (c)
(count nowhere) is a regression against FR-011, and why option (a) — a bus-level counter —
satisfies FR-011 without the forgeable attribution.
(b) "the `awaiting` branch, correct and tested" is wider than the quoted window: `awaiting`
is `open_ && sub_phase_ == AwaitResponse` (`link/master.cpp`), so a frame whose opening FLAG
fell *outside* the window but during an open transaction is also charged to `stats_[dst_]`
(the case "a matching answer whose FLAG opens INSIDE the host's own transmission is discarded
by the window's lower bound" asserts that shape), and its `src` is just as unauthenticated.
The forgeability recorded above is therefore not confined to the `else` branch; the
`awaiting` branch charges the *polled* address rather than the claimed one, which is the
attribution the spec's per-destination counter intends, but it too is driven by wire bytes.
**Options:** unchanged from the entry above; (a) remains the recommendation and now rests on
FR-011 explicitly.
**Recommendation:** (a), as above. No code change here.
**Ruling:** pending — human (same data-model amendment as the entry above).
**Amends:** the 2026-09-06 "claimed in-range src" entry above (its options, recommendation and
impact statement stand; its citation of AC6 as the counting criterion and its "beyond that
criterion" characterisation of the `else` branch are withdrawn in favour of FR-011/FR-011a).
**Supersedes:** none — amends, not replaces, the entry above (see **Amends:**).

## 2026-09-06 — Host T_resp acceptance window stays [tx_end, tx_end + T_resp); T_turn_min binds the node, not the host (PR #142 red-team @43ec6f5)

**Context:** trunk §3 gives the node a turnaround of `T_turn = 20 µs to 100 µs` after the
request's final stop bit (`TRUNK_T_turn_min_us` / `TRUNK_T_turn_max_us`, YAML `timing`).
`link/master.cpp` opens the host's acceptance window at `window_start_us_ = tx_end` and
closes it at `tx_end + T_resp` (`in_window`, `link/master.cpp:368`): a response whose FLAG
opens in `[tx_end, tx_end + T_turn_min)` — zero or sub-minimum turnaround, which §3 forbids a
node to produce — is accepted (delivered, or counted as a CRC failure) rather than
discarded. The `[link][timing:T_resp]` case "opening EXACTLY at tx_end — zero turnaround"
(`tests/unit/test_link_master.cpp:3677`) pins this permissive lower bound on purpose. The
red-team asked whether the host should instead enforce the node's minimum.
**Options:** (a) keep the window permissive — the host accepts any response after its own
transmission ends; §3's minimum is a node obligation (driver-enable timing against the host's
release within 10 µs) that the host cannot observe with its byte-level wire model anyway; a
too-early answer from a real transceiver is a collision, and §7 accounting (CRC failure /
timeout → SUSPECT) already covers what the host does see. (b) enforce `window_start_us_ =
tx_end + T_turn_min_us`: converts a sub-minimum answer into a silent discard plus a full
T_resp timeout — a faulty station's CRC failure becomes a timeout on a different counter, the
exact outcome the CRC lower-bound cases were written to prevent.
**Recommendation:** (a). No code change to `link/`; the test comment at the case above
WILL cite this entry (deferred to the next f2-link PR touching that file; at the time of
this entry it cites only the #142 red-team follow-up) so the permissiveness reads as ruled,
not accidental.
**Ruling:** ADOPTED (a) — human, 2026-09-06 (maintainer, Claude Code session: "keep
permissive, document it"). The host window is `[tx_end, tx_end + T_resp)`; `T_turn_min`
constrains the node under §3 and is not a host-side filter.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 red-team of the protocol documents: rulings (index entry)

**Context:** issue #110 (protocol/spec red-team, 12 findings F1–F12 plus a backplane trust
class) was walked through finding-by-finding with the maintainer on 2026-09-06; the rulings
are recorded on #110 and, per this file's role as the ruling log, in the entries that
follow. Every finding is adopted as the red-team's defence proposes, with parameters fixed
here. Nothing in this entry or the twelve below changes code: the YAML/codec amendments are
#154 (T3, human-directed), the document amendments #155 (T3), `docs/THREAT-MODEL.md` #156
(T3); the host-side mitigations are `task` stories #157–#162 (`feature:f3-core`), blocked on
a `core/` spec that does not yet exist and therefore not to be released until it does.
**Recommendation:** as recorded per finding below.
**Ruling:** ADOPTED — human, 2026-09-06 (maintainer, via #110). #110 stays open as the index
until #154, #155 and #156 merge.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F1: a backplane that never answers, and a node that answers ERR_BUSY forever, are both bounded

**Context:** trunk §8 lets a backplane answer `ERR_BUSY` indefinitely while its module bus
is wedged (§10.5 names persistent busy as open); §7 counts "failed transactions" toward
SUSPECT without defining failure, and a valid `ERR_BUSY` response is not a failed
transaction, so a stuck slot never trips §7. L4 preset recall then waits forever.
**Recommendation:** (a) trunk §8 / spec §28: slot recovery is mandatory — three consecutive
module-bus timeouts on one slot ⇒ the backplane isolates or power-cycles that slot, raises a
backplane event, and the host marks the node `FAULT`; slots are serviced round-robin so one
wedged slot cannot starve the others. (b) trunk §7: "failed transaction" is defined as a
timeout, a CRC failure, or exhaustion of the `ERR_BUSY` budget — eight consecutive
`ERR_BUSY` answers to the same request ⇒ exponential back-off for that node and a report to
L4. (c) L4: every preset recall has a deadline and a partial-completion report.
**Ruling:** ADOPTED (a)(b)(c) — human, 2026-09-06 (via #110). Documents: #155. Host budget /
back-off: #157.
**Amends:** the 2026-09-03 entry "Persistent ERR_BUSY: no bound anywhere detects a wedged
bridge" — (b) is the bound that entry asked for; its pending Ruling is filled with a pointer
here. Its layering consequence (busy-detection is payload inspection, which `link/` must not
do) is not ruled here and is carried to #155/#157. **Supersedes:** none.

## 2026-09-06 — #110 F2: ERROR.detail is capped; the §6 status-poll budget is derived, not asserted

**Context:** `ERROR.detail` had no maximum, so an ERROR response could be as large as any
payload; trunk §6 asserted a fixed status-poll cadence "independent of load" for every
enrolled node, which no frame-time arithmetic supports at the enrolled-node maximum.
**Recommendation:** (a) YAML `l3_payloads.ERROR.response.detail.max: 4`, enforced by both
codecs (C++ and Python reference). (b) trunk §6: status polls are
round-robin with a stated staleness bound; the maximum satisfiable enrolled-node count is
derived from frame times at the rate in use; "independent of load" is withdrawn as written.
(c) the scheduler budgets by measured frame time and demotes a node that consistently
overruns its share.
**Ruling:** ADOPTED (a)(b)(c) — human, 2026-09-06 (via #110). YAML/codecs: #154. §6: #155.
Scheduler: #162.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F3: the descriptor cache is a latency optimisation, never a trust boundary

**Context:** protocol §4.1 keys the descriptor cache on `desc_crc` (CRC-16); the red-team
showed any module can present another module's `desc_crc` and inherit its cached descriptor,
including anything power-relevant the host had derived from it.
**Recommendation:** state in §4.1 that `desc_crc` detects corruption and staleness, not
forgery; nothing power- or safety-relevant is decided from a cache hit — rail approval is
re-derived from a descriptor read at this insertion and enforced by the per-slot eFuse (spec
§16). Accepted risk, named: on an open platform any module can impersonate any other at the
descriptor level. The hash is not strengthened (a stronger hash without a key changes
nothing about impersonation).
**Ruling:** ADOPTED — human, 2026-09-06 (via #110): "state the trust boundary, don't
strengthen the hash". Documents: #155; the accepted risk is listed in `docs/THREAT-MODEL.md`
(#156).
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F4: the bit rate is a property of the trunk; the reference rate wins whenever any enrolled node answers at it (supersedes "the answering rate wins")

**Context:** the 2026-08-29 ruling "after BUS_FAULT, alternate probe rates; the answering
rate wins" lets a single node that answers only at the fallback rate pin the whole trunk to
the fallback — a one-node downgrade of every other node's `T_poll` and §6 budget, which the
red-team demonstrated on paper as a babbling or misconfigured node.
**Recommendation:** the reference rate is in use whenever any enrolled node answers at it;
the host falls back only while no enrolled node answers at the reference rate; while at the
fallback rate the host re-probes the reference rate on a fixed cadence and returns to it as
soon as a quorum of enrolled nodes answers there. `T_poll` and the §6 budget derive from the
rate in use. Babble containment is named in trunk §3 as a required node behaviour with a
test (driver-enable watchdog / transceiver fault detection). Consequences for open work: #61
(T043, `queued`) says "clear-and-pin on the first valid answer" and #59 (T041) rests on the
same ruling — both amended by comment on 2026-09-06; `specs/002-trunk-link-layer/
data-model.md` §7 and `contracts/link-cpp.md` carry the superseded text and are amended in
#155.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110): "supersede: reference rate wins,
fallback re-probes". The superseded text, verbatim from the 2026-08-29 entry: "the first
valid response at either rate clears the fault exactly once (recovery notification) and that
rate becomes the rate in use until the layer above changes it."
**Amends:** none.
**Supersedes:** the 2026-08-29 entry "Trunk §7: after BUS_FAULT, alternate probe rates; the
answering rate wins" (spec FR-026) — its alternation of probe rates while BUS_FAULT is
declared stands; its "answering rate becomes the rate in use" clause is replaced by the rule
above.

## 2026-09-06 — #110 F5: a response's L3 node_id must belong to the answering L2 src

**Context:** nothing binds the L3 `node_id` inside a response to the L2 `src` that carried
it; a backplane (or any station) can answer on behalf of a node id it does not own and the
host attributes the answer to that node.
**Recommendation:** receiver rule in protocol §2 and trunk §5: a response is acceptable only
if its L3 `node_id` is the answering L2 `src` itself, or a node id the host assigned to a
slot of that `src`; anything else is discarded and counted.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110). Documents: #155. Host check: #158.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F6: GET_EVENT drains are bounded per node per superframe; remaining_count is advisory (closes protocol §6 open question 4)

**Context:** protocol §3.1 (the `GET_EVENT` row: "repeat until empty", `u8 remaining_count`)
lets a node report `remaining_count` and the host drain until it reaches zero; a node that always reports more pending events holds the host in its drain loop
and starves the superframe. §6 open question 4 asked how many events a single drain may
take.
**Recommendation:** at most K = 1 `GET_EVENT` per node per superframe; a per-node event-rate
budget (events per second over a window, value fixed with the scheduler) beyond which the
host stops draining, marks the node `FAULT`, and reports to L4; `remaining_count` is
advisory and never sizes a buffer or bounds a loop.
**Ruling:** ADOPTED with K = 1 — human, 2026-09-06 (via #110). Protocol §6 open question 4 is
ruled with this K. Documents: #155. Host drain: #159.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F7: descriptor field ranges, uniqueness and referential integrity are enforced; power under-declaration is an accepted risk controlled by the eFuse

**Context:** descriptor TLVs carried physical quantities (rail currents, settle times, tube
supply parameters, audio levels) with no YAML range, no uniqueness rule for `CHANNEL.index`
/ `PARAM.param_id`, no consistency rule between a declared power class and declared
currents, and no check that `PARAM_ENUM` / scope references resolve.
**Recommendation:** (1) YAML ranges enforced by the codecs: `POWER_LV` per-rail maxima from
spec §15; `SWITCHING.settle_ms ≤ 5000`; `POWER_TUBE` bounds from §18/§19 including the 40 mA
v1 B+ cap; `AUDIO` bounds from §9. (2) YAML `limits.max_channels` and `limits.max_params`;
`CHANNEL.index` and `PARAM.param_id` MUST be unique within a descriptor (streaming
validator, bitmap). (3) §18: declared currents must be consistent with the declared class;
the class wins on disagreement. (4) a documented host referential-integrity pass before a
descriptor is admitted (dangling `PARAM_ENUM` / scope references rejected) — a second pass,
not part of the streaming validator. (5) §16 names the per-slot eFuse as the control for
power under-declaration (accepted risk).
**Ruling:** ADOPTED (1)–(5) — human, 2026-09-06 (via #110). YAML/codecs: #154. Documents:
#155. Integrity pass: #160. Accepted risk (5): `docs/THREAT-MODEL.md` (#156).
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F8: a READ_DESC response must echo the requested offset and be non-empty while bytes remain; the host's read budget is fixed

**Context:** protocol §3.1/§4 let a module answer `READ_DESC` with an empty chunk, or a chunk
at a different offset, indefinitely; the host's read loop then never terminates and a
`desc_crc` change without re-insertion is silently re-read.
**Recommendation:** protocol: a `READ_DESC` response MUST carry the requested offset and MUST
be non-empty while bytes remain — violations are a module fault, not a retry. Host: a fixed
attempt budget per descriptor read ⇒ `descriptor-unreadable` state, reported, never retried
forever; one full read per physical attach; a `desc_crc` change without re-insertion is
itself a fault signal.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110). Documents: #155. Host budget: #161.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F9: CHANNEL_SETTLED detail is (channel, seq) and the host cross-checks GET_STATUS before un-muting

**Context:** `CHANNEL_SETTLED` carried no detail, so a settle event could not be matched to
the `SELECT_CHANNEL` that caused it; a stale or forged settle would un-mute the wrong
channel.
**Recommendation:** protocol §3.4 + YAML: `CHANNEL_SETTLED` detail is `u8 channel, u8 seq`
(`seq` echoes the causing `SELECT_CHANNEL`); the host accepts a settle only for the channel
it asked for and cross-checks `GET_STATUS.active_channel` before un-muting.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110): "define detail = channel + seq".
YAML/codecs: #154.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F10: the L3 message limit and the L3 payload limit are two symbols; an unforwardable module message is ERR_INTERNAL plus a module fault

**Context:** one `limits.max_l3_*` value served both as the trunk-frame budget and as the
payload budget, so `PAYLOAD_INFO`'s `*_max` columns could not be satisfied at the frame
limit; trunk §8 did not say what a backplane does with a module message it cannot fit into a
trunk frame.
**Recommendation:** YAML: `limits.max_l3_message: 64` (the trunk-frame budget) and derived
`limits.max_l3_payload: 59`; `PAYLOAD_INFO` `*_max` columns corrected to the payload limit.
Trunk §8: an unforwardable module message ⇒ `ERR_INTERNAL` to the host and a module fault
raised.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110): "split the limits; bridge answers
ERR_INTERNAL". YAML/codecs: #154. §8: #155.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F11: IRQ# is sampled per slot and a slot whose alerts yield no event is masked

**Context:** a module holding IRQ# asserted with nothing to report makes the host poll the
whole backplane for events on every alert cycle, indefinitely.
**Recommendation:** spec §28 + trunk §8: IRQ# is sampled per slot; after N alert cycles in
which a slot's alert yields no event (N fixed with the backplane design; suggest 3) the
backplane masks that slot's IRQ#, raises a backplane event, and the host marks the node
`FAULT`.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110). Documents: #155.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 F12: slots per backplane are capped in the YAML and node ids are allocated from a per-backplane quota (constraint on the future BP_SLOT_MAP)

**Context:** `BP_SLOT_MAP` is not yet defined; without a cap a backplane can claim the whole
node-id space for its slots.
**Recommendation:** YAML caps slots per backplane (spec §5 reference: 8–16 FX, 4 preamp) as a
limit symbol now; the host allocates node ids from a fixed per-backplane quota. The
`BP_SLOT_MAP` format itself is defined later and must respect the cap.
**Ruling:** ADOPTED — human, 2026-09-06 (via #110). Limit symbol: #154; format: deferred to
the `BP_SLOT_MAP` definition.
**Amends:** none. **Supersedes:** none.

## 2026-09-06 — #110 backplane class: the trust boundary is the backplane; docs/THREAT-MODEL.md becomes an authoritative document

**Context:** several #110 attacks (rail control, routing, power readback, slot events) need
no protocol flaw — the backplane owns the rails and the module bus, and no L3 mechanism can
constrain it. The accepted risks named in F3, F4 and F7(5) had no single place to live.
**Recommendation:** new `docs/THREAT-MODEL.md`: the trust boundary is the backplane; modules
are untrusted; no L3 mechanism constrains a backplane; spec §22 hardware protection is the
control for power readback; the accepted risks from F3, F4, F7(5) and #110's backplane item
7 are listed there. Added to CLAUDE.md's authoritative-documents list in the same PR. From
the "attacks that failed" residue: the receiver rule "preserve reserved L3 flag bits, ignore
them" (FR-012) gets one sentence in `docs/protocol-l3.md` §3 (#155).
**Ruling:** ADOPTED — human, 2026-09-06 (via #110): "add docs/THREAT-MODEL.md". #156
(T3; CLAUDE.md is a ground-truth artefact).
**Amends:** none. **Supersedes:** none.

---

## 2026-09-06 — Responder replay buffer: keyed on sequence alone, `data-model.md` §5 is silent on the requester

**Context:** red-team on #149 (Responder engine, T033/T035) at `033182a`, escalated to
BLOCKING (an earlier pass at `907dfbe` had classified the same finding a FOLLOW-UP,
reasoning that closing it needed a spec change). `data-model.md` §5 states the replay
condition as `retry == 1 && valid && seq == buffer.seq -> retransmit buffer` — silent on
whether the retrying frame's `src` must match the station the buffered response was
actually encoded for. As written, a second station that happens to send `retry=1` with a
sequence colliding with another station's most-recently-buffered sequence is served that
other station's response, addressed to that other station (the replying frame's `dst` is
read back out of the buffer, not recomputed from the current request's `src`) — the
requester that actually asked gets no answer at all, and an uninvolved third party
receives an unsolicited frame in what looks like its own response window. Trunk §5
reserves only `0xFF`; `src` is otherwise wire-derived and unauthenticated, the same
forgeability class as the two `claimed-src` entries above, and, per the red-team pass, the
same class of hazard this PR already hardens against for `src == 0xFF` (`link/responder.cpp`
"Request acceptance") — rejecting one wire-forgeable `src` misuse while accepting another
in code added by the same PR was judged inconsistent enough to be blocking rather than
deferred.
**Impact today:** `sim/`/`core/` do not yet drive `Responder` (F4 wiring is a later
story), so nothing downstream observes the misdirected frame yet; it becomes load-bearing
the moment a virtual backplane or scenario puts more than one station on a trunk segment
sharing a `Responder`.
**Options:** (a) key the replay strictly on `{peer, seq}` — store the requester's `src`
alongside the buffered response and require it match before treating a retry as a replay;
any mismatch falls through to the "otherwise -> new" branch (handler invoked, buffer
replaced, addressed to whoever actually asked) rather than being discarded outright. (b)
same, but discard-and-count a colliding-sequence retry from a different station instead of
answering it as new. (c) leave `data-model.md` §5 exactly as written and accept the
cross-station replay as spec-literal.
**Recommendation:** (a) — it never withholds an answer from a station that legitimately
asked, never sends a stale answer to the wrong address, and degrades to exactly the
documented behaviour whenever there is only one station retrying (the case §5 was written
for). Safe default per CLAUDE.md ("implement nothing speculative … proceed only if a safe
default exists"): stricter than the literal §5 text, never contradicts it (identical
behaviour whenever `f.src == buffer.peer`, which is every single-master trunk case the
existing test suite exercises), and needs no `protocol/omgp-protocol.yaml` or golden-vector
change.
**Ruling:** adopted as the safe default per CLAUDE.md, pending a human look at whether
`data-model.md` §5 should be reworded to state the `{peer, seq}` key explicitly (a
documentation clarification only, no further behaviour change). Implemented in
`link/responder.hpp` (`ReplayBuffer::peer`) and `link/responder.cpp` (`on_request`'s
`is_replay` condition), with `tests/unit/test_link_responder.cpp` ("a retry-flagged
request from a different station is treated as new rather than replaying the previous
requester's buffered answer") written first and confirmed red before the fix.
**Supersedes:** none.

---

## 2026-09-06 — Responder: a request arriving while a response is Scheduled or Transmitting is held, not discarded; `data-model.md` §5 is silent on arrival while busy

**Raised by:** red team @e510b29 on PR #149 (finding 1, BLOCKING), confirmed by the review
at the same head (finding 1). **Affects:** `link/responder.cpp` (`Responder::poll`,
`Responder::on_request`), `specs/002-trunk-link-layer/data-model.md` §5, FR-014/FR-015/FR-016.
**Question:** `data-model.md` §5 gives the Responder three states (Listening, Scheduled,
Transmitting) and an acceptance rule for an intact request addressed to the node, but says
nothing about a request whose bytes arrive while a previous response is Scheduled (encoded,
not yet due) or Transmitting (occupying the half-duplex wire). The implementation at
`e510b29` discarded and counted such a request. The red team showed two consequences with
runnable reproducers: (1) two requests queued ahead of one late `poll()` — the second is
swallowed (at a 2 ms poll period, 2 of 8 well-spaced requests were answered), against
FR-014's "transmitted at once … counted, not dropped"; (2) a trunk §7 retry queued behind
its own original in the same batch is discarded rather than replayed, against FR-015's
unconditional MUST ("retry=1 with the same seq MUST be answered from the replay buffer").
Neither is a rogue station: both are one master obeying the spec, and one Responder polled
infrequently — the FR-014 situation by definition.
**Options:** (a) stop draining the wire while `state_ != Listening`: bytes already arrived
stay in the wire's receive queue (a UART's RX FIFO does the same) and are decoded, intact,
by the first `poll()` after the wire is free; the queued request then takes the ordinary
path — replay, new, late-counted — with the single replay buffer untouched. (b) keep
draining and keep the discard-and-count (the `e510b29` behaviour). (c) a second replay
buffer / queue of pending responses.
**Recommendation:** (a). It needs no new state or storage (rule 5: no allocation after
init), never overwrites a pending response, never transmits outside a window (FR-017), and
makes FR-014/015/016 hold uniformly for queued requests. The observable cost: a request
that arrives while a response is pending is answered after that response, from the wire's
own queue — its own turnaround window may then be missed, in which case it is counted
late exactly as FR-014 prescribes for any late poll. (b) violates FR-015 as shown. (c) is
speculative storage for a case the spec does not describe.
**Ruling:** (a) adopted as the safe default per CLAUDE.md (stricter than the literal §5
text, contradicts nothing in it; identical behaviour whenever no request arrives while
busy, which is every case the pre-`e510b29` suite exercised). Implemented in
`link/responder.cpp` (`poll()` breaks out of its drain loop while `state_ != Listening`;
the `on_request` busy-discard branch is removed), with four cases in
`tests/unit/test_link_responder.cpp` written first and red at `94f6424`. Pending a human
look at whether `data-model.md` §5 should state the "held in the receive queue" rule
explicitly (a documentation clarification only).
**Supersedes:** none.

---

## 2026-09-06 — Responder "held, not discarded" rests on the `ByteWire` receive-queue depth; no minimum depth is stated anywhere

**Context:** the 2026-09-06 entry above ("held, not discarded") adopts option (a): while a
response is Scheduled or Transmitting the Responder does not drain the wire, and bytes that
arrive meanwhile wait in the wire's receive queue. Both the red team and the review at
`70d7660` (PR #149) point out what that assumption depends on and that nothing pins it:
the engine declines to drain for up to `T_turn_max` plus one full response transmission,
so the queue must hold whatever a conformant peer can send in that interval. `MockWire`
holds `4 * kMaxWire` (568 B) and fails loudly on overflow — the native suite can never
lose a held request silently (six max-payload requests, 432 B, were queued behind a busy
Responder with `discards == 0`, red team @`70d7660`). The ESP32-S3 hardware UART FIFO is
128 B, smaller than one worst-case stuffed frame (`kMaxWire == 142`); on the target the
rule would rest on the IDF driver's ring buffer, not on the hardware FIFO. Unverified:
the target was not instrumented (both jobs state this).
**Options:** (a) state a minimum receive-queue depth in the `ByteWire` contract
(`contracts/link-cpp.md`) that any implementation must provide, e.g. at least
`2 * kMaxWire`, with an overrun counter the Responder's `stats()` can surface; (b) leave
the depth to each `ByteWire` implementation and re-open when the F4 hardware transport is
written; (c) have the Responder drain into a second buffer while busy (option (c) of the
2026-09-06 entry — rejected there as speculative storage).
**Recommendation:** (a), as a contract line only, at the point the hardware `ByteWire` is
specified; no code change in #149. Under a strict-poll master (trunk §3) nothing arrives
while the Responder is busy, so the depth only matters for the coarse-poll case the rule
exists for; a stated minimum makes the FR-015 claim "held, not discarded" checkable
against an implementation rather than assumed. Material to the human ruling the
2026-09-06 entry awaits (whether `data-model.md` §5 should state the held-in-queue rule).
**Ruling:** pending human. No code change; the Responder's behaviour and its tests are as
in the 2026-09-06 entry.
**Supersedes:** none (adds a dependency note to the 2026-09-06 entry; does not change it).

---

## 2026-09-06 — Responder `{peer, seq}` replay key (adopted above) lets one forged frame evict a pending station's replay entry and defeat FR-015 for that station's own retry

**Raised by:** red team on PR #145 @ `d0cc3bf` (finding 1, BLOCKING). **Affects:**
`link/responder.cpp` (`on_request`'s `is_replay` condition and its `buffer_` overwrite on
the "new" path), `link/responder.hpp` (`ReplayBuffer::peer`), the entry immediately above
this one ("Responder replay buffer: keyed on sequence alone..."), and
`tests/unit/test_link_responder.cpp:793` ("a retry-flagged request from a different
station is treated as new...").
**Question:** the entry above closed one hazard (a colliding-sequence retry from a
different station stealing another station's buffered answer) by keying replay on
`{peer, seq}` and, when the incoming frame's `src` does not match `buffer_.peer`, falling
through to "treated as new" — re-invoking the handler and overwriting `buffer_` with the
new frame's own `peer`. Trunk §3 states "the host is the only initiator", but `on_request`
does not check `f.src` against `ADDR_host` for either path (replay or new); nothing stops
an impostor frame with an arbitrary `src` from taking the "new" branch. Demonstrated
(`d0cc3bf`, finding 1): after the host's request seq 5 is answered (`buffer_.peer ==
ADDR_host`), a single retry-flagged frame `{src: 0x02, seq: 5}` is accepted as new
(`buffer_.peer` becomes `0x02`), so the host's own subsequent genuine retry of seq 5 no
longer matches `buffer_.peer` either — it is *also* treated as new, re-invoking the
handler a second time and violating FR-015's unconditional "retry MUST NOT invoke the
application" for the station that actually asked. One forged frame, from any address,
timed between a request and its own retry, defeats replay for that request.
**Options:** (a) validate `f.src == ADDR_host` for every accepted request (replay or new)
and discard-and-count anything else, per trunk §3's "the host is the only initiator" —
closes the hole outright, since an impostor's frame can then never reach either branch.
(b) leave `{peer, seq}` keying as the sole guard (today's code) and accept that any
station able to place one well-timed frame on the trunk can evict another station's
in-flight replay entry.
**Why not implemented directly as a safe default:** (a) is the FR-conformant fix, but it
requires reversing `tests/unit/test_link_responder.cpp:793-820`'s assertions (that test
currently REQUIREs a frame from a non-host `src` (`0x07`) to be treated as new, answered,
and counted — exactly the acceptance (a) would remove); that test itself resulted from an
explicit prior ruling (the entry above). CLAUDE.md and `docs/OPERATING-POLICY.md` both
prohibit an agent weakening, skipping or reversing an existing test's assertions without
an explicit human instruction naming it, so no code or test change is made here despite
(a) being the recommendation.
**Recommendation:** (a): add the `f.src == ADDR_host` check (mirroring the existing
`f.src == 0xFF` reserved-address discard already in `on_request`) and update
`tests/unit/test_link_responder.cpp:793` to assert the frame from `0x07` is discarded
(`stats().discards` increments, no transmission, no handler call) rather than answered as
a new station — a human decision, since it reverses that test's current, deliberately-set
expectation.
**Ruling:** pending — human (reverses an existing test's assertions; not a decision an
agent makes unilaterally per CLAUDE.md/OPERATING-POLICY §2).
**Amends:** none. **Supersedes:** none — narrows the entry above pending the ruling.

---

## 2026-09-06 — `RequestHandler`'s "called at most once per NEW sequence" doc claim overclaims: a request duplicated with the retry bit CLEAR re-invokes it

**Raised by:** red team on PR #145 @ `d0cc3bf` (finding 2, BLOCKING as a CLAUDE.md rule 11
unlabelled-claim violation); the same underlying gap was raised as a non-blocking spec
question ("FU-3") by an earlier red-team pass on this branch but was never recorded here.
**Affects:** `link/responder.hpp` (`RequestHandler`'s doc comment), `link/responder.cpp`
(`on_request`'s `is_replay` condition, `f.retry && ...`), spec 002 SC-004 ("the
application runs exactly once per new sequence"), trunk §7 line 70 ("a retry of a
sequence it already answered" — silent on a duplicate with the retry bit clear).
**Question:** `data-model.md` §5 and trunk §7 gate replay on the retry bit; `link/
responder.hpp`'s `RequestHandler` comment claims unconditionally "Called at most once per
NEW sequence ... a retried sequence is replayed from the buffer, never re-invoking this"
— true only for `f.retry == true`. A request-shaped frame duplicated on the wire with
`retry == 0` and a colliding `seq` (a reflection, a repeater, or `Kind::Duplicate` applied
to the request direction rather than the response) satisfies data-model.md §5's literal
replay condition being false, so `on_request` takes the "new" branch: the handler runs
again and a second response is transmitted. This is the same code path SC-004 pins for
the *response* direction (drop/duplicate/delay/corrupt); no cell in
`tests/unit/test_link_loop.cpp`'s matrix duplicates a *request*.
**Options:** (a) treat any frame matching `{seq == buffer_.seq, valid}` as a replay
regardless of the retry bit — closes the SC-004 gap but contradicts data-model.md §5's
literal condition and trunk §7's wording, and would also suppress a legitimately new
request that coincidentally reuses a sequence value 16 transactions later (the wrap case
already on file above). (b) leave the code as-is (matches the ratified design) and correct
only the doc comment's claim to state its actual, narrower scope. (c) both a comment fix
and a new pinning test recording today's behaviour, without changing it.
**Recommendation:** (c) as the immediate, safe-default step (no behaviour change, so
nothing this repo currently depends on can regress): reworded the `RequestHandler` comment
in `link/responder.hpp` to state the guarantee only holds when the repeat carries the
retry bit, and added a case to `tests/unit/test_link_responder.cpp` pinning the current
(gap) behaviour for a retry-bit-clear duplicate. Whether (a) should also be adopted — i.e.
whether SC-004's "exactly once per new sequence" or data-model.md §5's retry-bit-gated
replay condition governs — is a spec conflict for a human to resolve, same class as the
entry immediately above.
**Ruling:** pending — human (spec conflict between SC-004 and data-model.md §5 / trunk
§7). Comment relabelled and pinning test added as the non-behaviour-changing part.
**Amends:** none. **Supersedes:** none.

---

## 2026-09-06 — Responder "held, not discarded" makes the held-request queue unbounded and uncounted: one answer per `poll()`, oldest first; FR-014 and FR-017 conflict on a stale queued request

**Raised by:** red team @17554c8 on PR #149 (finding 1, MEDIUM; finding 2, LOW), confirmed
by the review at the same head (finding 1, MEDIUM, mechanism by construction from the diff).
**Affects:** `link/responder.cpp` (`Responder::poll`), `specs/002-trunk-link-layer/spec.md`
FR-014 / FR-017, the two 2026-09-06 entries above ("held, not discarded"; "rests on the
`ByteWire` receive-queue depth").
**Context:** the "held, not discarded" ruling above (option (a)) stops draining the wire
while a response is Scheduled or Transmitting. Independently, one accepted request sets
`state_ = Scheduled` and ends the drain loop, and simulated time does not advance inside a
`poll()`. Together: **one `poll()` answers exactly one queued request, oldest first**, and
nothing bounds how old a queued request may be, how deep the backlog grows, or counts a
request while it waits. Reproducer (now `tests/unit/test_link_responder.cpp`, "requests
arriving faster than poll() is called queue up …", CHECK-pinned as an open question, not
asserted as desired): a station at 0x07 sends one request to the node every 300 µs, the
engine is polled every 1 ms, the host sends its own request at t = 8 ms. At `17554c8` and at
this head: 21 polls, 20 answers, all 20 counted `late_responses`, the host **never answered**
12 ms after its request (host `T_resp` = 200 µs), `discards == 0`. Same run against the
pre-`70d7660` rule (drain always; discard-and-count a request decoded while busy; red team's
counterfactual): the host answered at the very next poll, `discards == 48`. On MockWire the
backlog eventually overflows the receive queue loudly (`RX queue capacity exceeded`, red
team finding 2); on the ESP32-S3 UART FIFO it would overflow silently, and no `AddrStats`
field moves either way — the Responder cannot observe an overrun through `ByteWire`.
**Two spec requirements pull opposite ways on a stale queued request.** FR-014: "If the
engine is not given control until after that window has closed … it MUST still transmit —
at once — and MUST count the occurrence as a late response"; the suite pins this at +1000 µs
after `T_turn_max` (three cases: the single late poll, the queued pair, the queued retry).
FR-017: the engine "MUST never transmit outside a response window". The spec's own Edge
Cases resolve the pair for a *single* late poll ("the late poll is the simulator's defect,
not the protocol's, and the counter is how a scenario notices") — not for a steady state in
which every answer is late and the freshest request is unreachable. Both red teams cited
the spec: @e510b29 asked for hold (FR-014/FR-015, "none dropped", which the ruling above
adopted and the case "eight well-spaced requests … whatever the poll cadence" pins);
@17554c8 asks for a bound (FR-017, and visibility). The traffic that reaches the state is
either out-of-spec (only the host originates requests, trunk §3; a second station's
requests are hostile or a bus fault) or a conformant host plus a poll cadence coarser than
`T_resp` — the simulator's defect FR-014 is written for, but continuous rather than one-off.
**Options:** (a) keep the rule (this head): unbounded, uncounted; FR-014 literal. (b) revert
to drain-always with discard-and-count while busy (`e510b29`): bounded by the poll cadence
and counted, but drops a queued trunk §7 retry against FR-015 (red team @e510b29 finding 1)
and drops a fresh request behind a stale pending response. (c) **bound the hold by
staleness**: a request decoded at `now_us > request_end_us + TRUNK_T_resp_us` is dropped and
counted — the host's own exclusive timeout is the one point the spec gives at which the
master has *provably* abandoned the transaction (spec.md Edge Cases: "a start bit at or
after `T_resp` is late"; "the host discards the late response"), so nothing the host could
still accept is ever dropped, and the backlog can never exceed one `T_resp` of arrivals per
poll. FR-014's late-transmit survives for lateness in `(T_turn_max, T_resp]`; beyond it the
counter, not the transmission, is what the scenario notices. Counter: a new `AddrStats`
field (`stale_requests`) — a `contracts/link-cpp.md` and `data-model.md` §5 change — or
reuse `discards` (no interface change, but conflates a stale request with a corrupt frame).
(d) cap the queue depth instead (e.g. answer at most N per poll, drop-and-count the rest):
bounds depth but not age, and N is a number the spec does not have.
**Recommendation:** (c), with a distinct counter. It is the smallest rule that answers every
request the host can still accept, never transmits a response the host is guaranteed to
discard (which on a shared half-duplex bus can land inside the *next* transaction's window
— the babble Edge Case — and fail another node's poll), and keeps the loss visible. It
bounds a queued retry the same way: a retry decoded within `T_resp` of its *own* stop bit
is replayed (FR-015); a staler one is dropped and counted like any stale request — the host
that sent it has already timed it out too. It is a **spec change**: FR-014's "MUST still
transmit" and FR-015's "MUST retransmit" as written have no upper bound, and three existing
cases pin +1000 µs (the single late poll, the queued pair, the queued retry); under (c)
those cases move to lateness ≤ `T_resp` and a fourth asserts drop-and-count beyond it.
Not implemented here: CLAUDE.md "documents win; implement nothing speculative" — a MUST is
being narrowed, and the two entries above already await the same human's look at
`data-model.md` §5. What lands in #149 is the pinning test, this entry, and a comment in
`Responder::poll` stating the consequence.
**Corrects two sentences in the "held, not discarded" entry above** (review @17554c8
finding 2): its recommendation says option (a) "never transmits outside a window (FR-017)"
and "makes FR-014/015/016 hold uniformly for queued requests". Neither is unconditionally
true: every held response answered after its window transmits outside it (that is what
`late_responses` counts — 20 of 20 in the reproducer), and FR-014's late-transmit clause
is what (a) leans on, not FR-017. The accurate form: (a) never transmits *over* another
transmission (trunk §3 half-duplex, by construction of the Transmitting state) and never
drops a request or a retry; it does transmit outside the window whenever the poll is late,
counted. The entry's Impact/Options text stands; only those two absolutes are withdrawn.
**Ruling:** pending — human. Options (a)–(d) above; the recommendation is (c) with a
`stale_requests` counter. Until ruled, behaviour is (a) and the pinning test records it.
**Amends:** the 2026-09-06 "held, not discarded" entry (two sentences of its recommendation,
as stated). **Supersedes:** none.

## 2026-09-07 — the Responder's replay entry has no age bound: after a seq wrap a retry can be answered from a stale buffer

**Context:** red team @`71caba0` finding 2 (#149). `link/responder.cpp`'s replay key is
`f.retry && buffer_.valid && f.seq == buffer_.seq && f.src == buffer_.peer`: no comparison
against the request bytes, and `buffer_.valid` is set once and never cleared. `seq` is 4 bits
(`link/frame.cpp:129`), so it wraps every 16 transactions. Reachable by a *conformant* host,
not only a forger: if this node accepts nothing for 16 of the host's transactions (a noise
burst, SUSPECT-rate polling, a deaf window), the buffer still holds `seq = 5` when the host's
counter comes round to 5 again — and if the host's first attempt at that new request is lost
and it retries, the responder replays the ancient answer. L3 then receives a stale reply: a
stale parameter value, or an ACK for a SET that was never executed. Reproducers A2 and A3 on
#149 (A3: still replayed 10 s on, 10× the §7 OFFLINE bound). CLAUDE.md rule 2 does not cover
it — idempotency makes *re-execution* safe; it does not make *not executing, and answering
from a stale buffer*, safe. trunk §7 scopes a replay to "a retry of a sequence **it already
answered**", which this is not.
**Recommendation:** invalidate the entry once the answered request's own response window has
passed (`request_end + T_resp`): a retry arriving after that is treated as new and re-invokes
the handler, which rule 2 makes safe. The alternative — keep the entry but compare the
buffered request's bytes — closes the same case without inventing a lifetime, at the cost of
storing the request alongside the response (fixed buffer, embedded-path budget to check).
Neither trunk §7 nor `data-model.md` §5 bounds a replay's lifetime, so no code was written
on #149: CLAUDE.md, "when a spec ambiguity blocks you, implement nothing speculative".
**Ruling:** PENDING — human. (Maintainer's direction 2026-09-07: record it, do not implement.)
**Amends:** none. **Supersedes:** none — distinct from the 2026-09-06 `{peer, seq}` entry,
which is about a FOREIGN `src` evicting an entry; this is the same peer served the wrong
answer, and that entry's recommended `f.src == ADDR_host` screen does not address it.

## 2026-09-07 — the Responder's late path defers for an idle bus, which FR-014 and data-model §5 do not describe

**Context:** review @`2efcb67` (#149), MEDIUM. FR-014 (`spec.md`) says a late poll "MUST still
transmit — at once", and `data-model.md` §5 says "transmitted at `now`". Since @`71caba0`'s
red-team HIGH the engine instead transmits at
`min(last_activity + T_gap, defer_origin + max_frame_us + T_gap)` — up to ~1.47 ms at `TRUNK_bit_rate`, ~12.3 ms at the fallback rate (the wait is rate-dependent: `max_frame_us()` recomputes from the wire's current rate, and `HealthTracker` re-probes at the fallback under `bus_fault()`) later —
because "at once" on a bus another station is occupying means keying down inside that
station's frame, corrupting a frame addressed to a THIRD node and driving it toward SUSPECT
under trunk §7. Both documents outrank the code (CLAUDE.md), so the divergence is recorded
rather than argued away. It is exactly the courtesy §4 already records for the Master, where
PR #137 carries the same "(Amended …)" marker and the 2026-09-05 "bounded courtesy" entry;
§5 had no such note until this entry.
**Recommendation:** read FR-014's "at once" as "on the first poll that reaches it, subject to
trunk §3's half-duplex media access", i.e. adopt the Master's bounded courtesy verbatim for
the Responder, and amend FR-014 and §5 to say so. The alternative — transmit unconditionally
at `now` — makes FR-014 override FR-017 ("never transmit outside a response window") and
trunk §3 for the one case where the engine can see the conflict, which is the reading the
red team falsified three rounds running.
**Ruling:** PENDING — human. Related and separate: the FR-014-vs-FR-017 starvation question
(2026-09-06) is about the AGE of a queued request; this is about the INSTANT a due response
may key down.
**Amends:** `specs/002-trunk-link-layer/data-model.md` §5 (marker added in PR #149).
**Supersedes:** none.

## 2026-09-07 — the Responder's acceptance screen refuses more than data-model §5 lists

**Context:** review @`2efcb67` (#149), MEDIUM. §5 lists acceptance as "intact frame,
`dst == my_addr`, `response == 0`". The engine also refuses `src == my_addr` (a station is
never its own peer), `src` outside trunk §5's `ADDR_host..ADDR_backplane_max`, and — since
red team @`71caba0` finding 3 — every request when the node's own `my_addr_` is outside that
range, so a misconfigured node never originates a non-L2 source address. Each came from a
red-team finding and each is demonstrated by a named test; none is in §5. `ReplayBuffer` in
§5 is likewise specified as `{valid, seq, len, bytes}` while the engine keys on `peer` too
(red team @`033182a` finding 3, on file 2026-09-06).
**Recommendation:** amend §5's acceptance list and `ReplayBuffer` to match, since trunk §5's
address range is the higher-authority document and the screens follow from it —
`link/master.cpp:85-88` and `link/health.cpp` already bound the same wire-derived class the
same way. No code change either way; this is a documentation debt, recorded so the next
reader of §5 is not misled.
**Ruling:** PENDING — human.
**Amends:** `specs/002-trunk-link-layer/data-model.md` §5 (marker added in PR #149).
**Supersedes:** none.

## 2026-09-07 — a Responder that stops reading to avoid dropping: latency, and the ESP32-S3 RX FIFO

**Context:** maintainer's ruling 2026-09-07 on #149, after red team @`b262d46` / @`2efcb67` /
@`7a80ec3` found the same defect three rounds running at successively relocated boundaries.
A late response must not key down on a bus the engine has not read, and the engine must not
destroy a byte it has taken off the wire. With any fixed buffer those two duties collide at
its capacity, so the engine now **decodes as it drains** and holds up to `kHeldRequests` (2)
completed requests; on the next one it **stops reading**, leaving everything behind it in the
wire's own receive queue, and reports its reading of the bus as partial — which makes the
wait fall back to the bounded cap rather than to a `last_activity` it knows is incomplete.
Nothing is dropped and nothing is destroyed; the cost is latency, and it is not small: a
backlog drains at roughly one cap (`max_frame + T_gap`, ~1.47 ms at `TRUNK_bit_rate`, ~12.3 ms at the fallback rate (the wait is rate-dependent: `max_frame_us()` recomputes from the wire's current rate, and `HealthTracker` re-probes at the fallback under `bus_fault()`)) per absorbed batch rather
than at wire speed. Measured on the suite's own cases: a 142-byte burst of back-to-back
requests, all answered, takes ~23 ms to clear; the starvation cell at `test_link_responder`
`:998` moves from 7 answers per 21 polls to 6.
**Consequence worth stating plainly:** while the engine is stopped it is not draining, and
the ESP32-S3's UART RX FIFO is 128 bytes — smaller than `kMaxWire` (142), already on file
2026-09-06. On target, a long enough stop overflows that FIFO and the hardware drops bytes
the model says are safely queued. The model's "nothing is lost" is therefore a statement
about this engine, **not** about the node it runs on.
**Recommendation:** accept the trade for now (it is the only one of the four considered that
loses no request and never transmits on a partial reading), and treat the FIFO bound as the
real limit: on target, size the poll cadence so a stop cannot outlast 128 bytes of arrivals,
or drain into a driver-level ring larger than `kMaxWire`. Both are firmware-side, outside
this PR. The alternative rulings, each rejected and why: transmit on a partial reading
(the collision this PR was reopened to fix, three times); destroy the byte at a buffer bound
(silently loses a request straddling it); discard-and-count the third request during a wait
(counted, but re-opens the defect @`e510b29`'s "eight well-spaced requests ... none
discarded" was written to close — measured at 6/8, 4/8 and 3/8 answered at 400 µs, 1 ms and
2 ms cadences).
**Ruling:** PENDING — human. The design is the maintainer's 2026-09-07 direction; what is
open is whether the latency is acceptable and how the target's FIFO bound is to be met.
**Amends:** the 2026-09-07 entry "the Responder's late path defers for an idle bus" — same
mechanism, this records what the deferral now costs. **Supersedes:** none.

## 2026-09-07 — does trunk §4's T_gap bind every station, or only the host between its own transactions?

**Context:** red team @`5830fc4` finding 3 (#149), reported by the red team itself as unsure
rather than as a certain divergence — correctly, in my reading. When a Responder answers a
request it held through a wait, that answer's deadline is already past, so it is transmitted
the instant the previous response leaves the wire: measured `resp0 [2000, 2110)`,
`resp1 start = 2110` — **zero idle** between two frames belonging to two different
transactions. `docs/trunk-link-layer.md:27`/`:88` requires "≥ T_gap = 50 µs of bus idle
between transactions", but names the **host** as the party that leaves it, and says nothing
about a responder's own back-to-back frames. The engine enforces `T_gap` against bytes it
RECEIVES (`transmit_if_due`) and never against bytes it SENDS. The existing case "two
requests queued before one late poll ... the second the instant the wire is free" currently
asserts the zero-gap behaviour, so this cannot be changed without a human instruction naming
that test (GOVERNANCE §1).
**Recommendation:** read §4's gap as binding **every** station, and have the Responder owe
`T_gap` after its own transmission as well as after received bytes — a receiver cannot tell
which station's frame preceded it, and the gap exists for the physical settling of an RS-485
line, not for the host's bookkeeping. That is one line (fold `transmit_until_us_` into
`last_activity_us_` on transmit) plus an update to the case above. The alternative, if the
gap is deliberately the host's obligation alone, is to say so in trunk §4 so this engine is
not read as violating it.
**Ruling:** PENDING — human.
**Amends:** none. **Supersedes:** none.

## 2026-09-07 — the Responder's late path CAN transmit into a frame it has not read: the trade, both corners measured, and a correction

**Supersedes** the Recommendation of the 2026-09-07 entry "a Responder that stops reading to
avoid dropping: latency, and the ESP32-S3 RX FIFO". That entry says the adopted option "never
transmits on a partial reading". **That is false**, and this entry exists because a ruling made
from it would be made on a wrong premise (review @`a2157ff`, MEDIUM). It is also the entry the
code comments in `link/responder.{hpp,cpp}` point at for "the open ruling on which corner of
that trade to take" — until now no entry posed that ruling at all, so the escalation lived only
in PR #149's thread. This is the record.

**The defect, reproduced (red team @`6440074` finding 1; I reproduced it independently).** When
`kHeldRequests` (2) requests have been decoded during one late wait, `poll()` stops draining
before `wire_.receive()` and reads **nothing** for the rest of the deferral — up to
`max_frame_us + T_gap` (1470 µs at `TRUNK_bit_rate`). At the cap `transmit_if_due()` fires
unconditionally, against a bus the engine has not looked at since it stopped. Measured: a
third station's frame occupying `[2631, 2721)` is transmitted over at `tx = 2661`. The
consequence is trunk §7's: the corrupted frame was addressed to a THIRD node, which does not
answer, and the host escalates that innocent node toward SUSPECT.

**Why it keeps coming back.** Rounds 8–12 of #149 each moved this boundary — 142 bytes of a
byte stash, then 143 with a reserve slot, then one held request, then two — and the same
collision reappeared at the new boundary every time. It is not an oversight but a trilemma: on
a bounded engine, FR-014 ("MUST still transmit"), FR-015/FR-016 ("nothing dropped") and FR-017
("never outside a response window") cannot all hold. Any bounded holding capacity forces the
engine to either stop reading (a blind window, hence this collision) or discard.

**Both corners are built and measured, with the same probe:**

| | the round-11 collision | requests lost | first answer in the probe |
|---|---|---|---|
| stop reading, hold 2 (**adopted**, current head) | **reproduces**: `tx = 2661`, inside the frame | none | 2661 (the full cap) |
| ...the same stop, on a bus that is **silent** | n/a | none | **1331 µs late** — with the hold full the engine cannot tell a busy bus from a quiet one, because it stops before `wire_.receive()`. Both rows are one property, which is why moving the boundary never helped (red team @`80df7af` finding 2) |
| never stop, hold 2, discard-and-count the excess | **closed**: `tx = 1341`, well before that frame | **regresses**: 7/8, 5/8, 4/8 answered at 400 µs / 1 ms / 2 ms poll periods — the defect the case "eight well-spaced requests … none discarded" was written to close (red team @`e510b29`), counted rather than silent | 1341 |

The second is better on the collision *and* on latency, worse on loss. There is no third column
in which both are green; four rounds of looking did not find one.

**What the cap is not.** An earlier revision of `link/responder.hpp` claimed the bounded wait
gives "the protection level Master documents and accepts". Retracted (review @`6440074`): the
Master's cap argument rests on a drain loop that never exits early — `link/master.cpp:224-227`
records that when it once did, "the argument was false for exactly the bytes left behind it" —
and this path is precisely that excluded case. On the late path a frame beginning after
`defer_origin + T_gap` is not necessarily a §3 violator either, because the host has already
timed this node out and may legitimately open a new transaction.

**Decisive update (red team @`bab7378` finding 2), which weakens the adopted corner in the one
dimension it was chosen for.** "Nothing is dropped" holds for the engine's bookkeeping, not end
to end. The blind window RECURS every cap cycle while the hold is full, so the cumulative
exposure is unbounded rather than one worst-case frame — and it fires in the native harness,
not only on target: one station offering this node a request every 300 µs (~37 % occupancy,
conformant) against a 1 ms poll gives **74 requests offered, 7 answered**, with MockWire's own
568-byte queue overflowing at t = 23 ms. `stats().discards` stays **0** throughout, because the
engine never sees the bytes the wire destroyed. Pre-@`e510b29` this same branch counted them
(48 discards). So the choice is not "lose nothing" versus "lose some, counted"; it is **lose
some, uncounted, at the wire** versus **lose some, counted, in the engine** — and FR-016's
`stats().discards` channel exists for exactly the second.

**Recommendation:** rule the trade, not the mechanism. If FR-017 and trunk §3 outrank
FR-015/FR-016 when they conflict, take the second corner (never stop reading; discard and
COUNT beyond the hold, making the loss visible in `stats()` where today the backlog is
invisible) and amend the "none discarded" case to assert counted drops. If FR-015/FR-016 wins,
keep the current corner and record the collision as an accepted, bounded risk in
`docs/THREAT-MODEL.md`, with the bound stated: only reachable when two requests to this node
complete inside one late wait, and confined to `max_frame_us + T_gap`. Either way, the losing
side's cost should be written into the spec rather than left in a test comment. A third option
— widen the hold — only moves the boundary again, as four rounds have shown.
**Ruling:** PENDING — human. This is the entry to rule from; the earlier one's Recommendation
clause is corrected here.
**Amends:** the 2026-09-07 entry "a Responder that stops reading to avoid dropping" — its
"never transmits on a partial reading" clause is false and is corrected here; the rest of that
entry (the latency figures, the RX FIFO bound) stands. **Supersedes:** none.

## 2026-09-07 — retraction: the Responder's late-path deferral is NOT "exactly" the Master's courtesy, and not to be adopted "verbatim"

**Amends** the 2026-09-07 entry "the Responder's late path defers for an idle bus, which
FR-014 and data-model §5 do not describe". That entry calls the deferral "exactly the courtesy
§4 already records for the Master" and recommends adopting it "verbatim". **Both words are
wrong**, and this PR says so in three other places — `link/responder.cpp` ("Master's cap
without Master's precondition"), `data-model.md` §5 as amended, and the 2026-09-07 entry
"…CAN transmit into a frame it has not read". The entry whose *title* names the deferral was
the one place still asserting the equivalence, so a maintainer opening it by title would rule
on a mechanism the engine does not implement — the wrong-premise failure the other retraction
exists to prevent for its neighbour (review @`18ef2a8`).

**What is actually true.** §4's Master property rests on a drain loop that **never exits
early**: `last_activity` advances with every byte received during the deferral, so the engine
"never transmits over an arriving frame". The Responder's late path *does* exit early — that
is what `belief_stale` reports — so it has the Master's cap without the Master's precondition,
and on that path it can key down inside a frame it has not read.

**Correspondingly, the recommendation is narrowed:** adopt the Master's bounded courtesy for
the Responder's *complete-reading* case, where the precondition does hold, and rule the
stale-reading case as part of the trilemma in "…CAN transmit into a frame it has not read" —
which remains **the entry to rule from**. The wait's magnitude is rate-dependent: `~1.47 ms`
at `TRUNK_bit_rate` and `~12.3 ms` at `TRUNK_bit_rate_fallback` (142 × 86 µs + 50), the larger
figure being the operative one when the trunk is degraded.
**Ruling:** PENDING — human, as part of the trilemma entry.
**Amends:** the 2026-09-07 "…defers for an idle bus" entry — its "exactly" and "verbatim" are
retracted here. **Supersedes:** none.

## 2026-09-07 — a CRC-corrupt frame arriving with no transaction open moves no counter at all

**Context:** found while adding the CrcError row's missing "after give-up" cell to
`tests/unit/test_link_loop.cpp` (#145; review @`ef1ec22` MEDIUM). The cell was written
expecting the bad CRC to be charged to the node and measured otherwise: with no window open,
`stats(node).crc_failures` is unmoved, `stats(node).discards` is 0 and `bus_stats().bus_faults`
is 0 — the frame is invisible in `stats()` entirely. The mechanism is not a bug in this PR:
a corrupt frame never decodes, so there is no `f.src` to attribute it to, and
`link/master.cpp`'s discard accounting charges `dst_` only while awaiting a response. The
Duplicate row's late copy is counted precisely because it decodes cleanly and has a source.
**Why it may matter:** trunk §4 makes discards the bus's own health signal, and §7 escalates
on failure accounting. Corruption occurring *between* transactions — a marginal transceiver,
a babbling station whose bytes happen to form a bad frame — is exactly the condition that
signal exists for, and today it is unobservable: a rig could be visibly corrupting frames
with every counter reading zero.
**Recommendation:** count a frame-level discard with no window open against a bus-level
counter rather than a node one (`BusStats.bus_faults`, or a new `BusStats.orphan_discards`
if `bus_faults` is reserved for the §7 all-nodes-failing condition). It cannot be charged to
a node, and that is the point: it is bus-level evidence. Not implemented here — the code is
`link/master.cpp` (T031/#49, closed), outside #52's diff, and #145 has pinned today's
observable rather than changed it.
**Ruling:** PENDING — human. If adopted, it wants its own issue against T031.
**Amends:** none. **Supersedes:** none.

## 2026-09-07 — SC-004's collapsed cells: only the Drop row's is collapsed now, so the earlier entry's proposal is no longer what #145 does

**Context:** review @`410ce9f` (#145), LOW. The 2026-09-06 entry "SC-004's 'retry 1'/'retry 2'
columns collapse to one case for Drop/CrcError at `TRUNK_retries == 2`" recommends dropping
*two* non-distinguishable cells and asks for a ruling on "14 SC-004 cases … for the
Drop/CrcError rows". That is no longer the tree it describes: at `049abac` the **CrcError**
row regained a real fourth cell — a corrupt frame arriving with **no transaction open**,
which is a distinct scenario rather than a verbatim duplicate (the Duplicate and Delay rows
test the same no-window shape). Only the **Drop** row's cell is collapsed at this head, so
the matrix is **15 of the 16** cells #52 enumerates, not 14. A maintainer reading the earlier
entry would be ruling on a proposal this PR no longer makes, and that entry is where two of
the review's findings route their decision — hence this one, appended rather than edited
(CLAUDE.md: supersede by appending, never by editing history).
**Recommendation:** unchanged in substance for the Drop row, and narrowed to it: accept
**15** SC-004 cells, the missing one being Drop's "retry 2", which at `TRUNK_retries == 2`
scripts `{Drop, Drop, Drop}` — byte-identical to its own "after give-up" cell, so a
sixteenth case could only be a verbatim duplicate. The alternatives named in the earlier
entry (raise `TRUNK_retries` for this suite; redefine what "retry 2" asserts for a
non-terminal-recovery fault) stand, and both remain worse than accepting 15.
**Ruling:** PENDING — human. Rule on THIS entry; the 2026-09-06 one describes a tree that no
longer exists.
**Amends:** none. **Supersedes:** the 2026-09-06 entry "SC-004's 'retry 1'/'retry 2' columns
collapse to one case for Drop/CrcError at TRUNK_retries == 2" — same question, corrected
scope (Drop only) and corrected count (15, not 14).

## 2026-09-07 — SC-004: all 16 positions ARE exercised, by 15 cases, because two rows share one script across two columns

**Supersedes** the 2026-09-07 entry "SC-004's collapsed cells: only the Drop row's is collapsed
now…", which is **false** and which itself superseded the 2026-09-06 entry. Review @`47d481f`
demonstrated the error by reading the four delay plans, and its framing is better than either
of mine — the count was never the interesting question.

**What the matrix actually does.** At `TRUNK_retries == 2` there is no fourth attempt, so a
fault at retry 2 that prevents recovery *always* ends `Failed` with the answer (if any)
arriving after give-up. "Retry 2" and "after give-up" are therefore the same script for such a
fault, and the file scripts each once:

Cited by **fault plan and case name**, not by line number: the previous version of this table
gave line numbers that were already 7 short when it was written, because the same commit
inserted lines above them (review @`2348d2a`). A table whose only job is saying which cell is
which must not carry references that rot on the next edit.

| row | "retry 2" | "after give-up" |
|---|---|---|
| Drop | — | `{Drop, Drop, Drop}` — "drop after give-up"; this IS the drop-at-retry-2 cell, filed under the later name |
| delay-past-`T_resp` | — | `{Drop, Drop, Delay}` — "delay-past-T_resp after give-up"; the delay IS at retry 2 |
| CRC-corrupt | `{Corrupt, Corrupt, Corrupt}` — "CRC-corrupted response through retry 2" | `{Corrupt, Corrupt, Corrupt}` + a corrupt frame with **no window open** — "CRC-corrupted frame after give-up"; genuinely distinct |
| duplicate | `{Drop, Drop, Duplicate}` — "duplicate through retry 2" | `{Drop, Drop, Drop}` + two late duplicates — "duplicate after give-up"; genuinely distinct |

So **all 16 positions are exercised by 15 `TEST_CASE`s**, two rows sharing one script across
two columns — not "15 of 16 with one missing", which is what both earlier entries claimed and
what a maintainer would otherwise have been asked to accept.

The `{Delay, Delay, Clean}` cell was mislabelled "through retry 2": its delays are at attempts
0 and 1, making it the **two-strays** cell (`discards == 2`, against the one-stray cell's `1`).
Renamed to "delay-past-T_resp at attempts 0 AND 1"; it was mislabelled, not vacuous, and is not
being removed.

**Recommendation:** amend T034's matrix description to say that at `TRUNK_retries == 2` the
"retry 2" and "after give-up" columns coincide for any fault that prevents recovery, and that
the criterion is met by 15 cases covering 16 positions. The alternatives previously offered
(raise `TRUNK_retries` for this suite; add a verbatim-duplicate case) are both worse and
neither is needed, since no position is actually uncovered.
**Ruling:** PENDING — human. Rule on THIS entry: the two earlier ones state a coverage gap
that does not exist.
**Amends:** none. **Supersedes:** the 2026-09-07 entry "SC-004's collapsed cells: only the
Drop row's is collapsed now…" and, transitively, the 2026-09-06 entry it superseded.

## 2026-09-07 — adversarial rounds are unbounded in time; scope routing alone does not terminate

**Context:** #134/#136 bounded findings by SCOPE (a defect in the changed code blocks; an
adjacent improvement is a filed follow-up). It did not bound them by TIME, and the two are
independent. The red team's search space is the set of properties the code does *not* check
— absent branches, which no mutation gate can enumerate — so a faithful PR can be attacked
indefinitely and every round can be legitimate. Measured on this repo: #149 six adversarial
rounds, #145 five, each round costing a `deep-verify` + `attack-pr` cycle; three of #149's
six re-raised the same on-file unruled question, because an unruled divergence blocks by
rule and no agent may rule it. #136's own body deferred the matching red-team half
("aligning red-team's verdict at the T2 auto-merge boundary is its own task").
**Recommendation:** `adversarial_round_budget: 3` in `.github/agent-config.yml`. A round is
a HEAD, not a comment (review + red team at one commit is one round), counted by
`tools/round_budget.py` in the shape `agent-approve` already parses. Rounds 1..N unchanged;
past N a finding BLOCKS only if it is `[HIGH]`, a regression in code changed since the
previous verdict head, or a false claim in the PR body — everything else is routed to
`## FOLLOW-UPS` and filed as a `task` issue by `review-followups.yml`. Nothing is
suppressed: findings are still reported in full with their reproducers, and the comment must
name what the budget moved. Accepted cost, stated plainly: a clean verdict past the budget
can co-exist with known, filed, non-HIGH weaknesses, and `agent-approve`/`agent-merge` act
on that verdict. The `[HIGH]` hatch keeps a severe defect blocking at any round (#149's
round-6 bus-busy finding would still have blocked). Kill switch `0`; unreadable fails closed
to `0`; the counter and the budget are read from the default branch, never the PR.
**Ruling:** PENDING — human. Drafted on the maintainer's direction (2026-09-07, "draft (2)
as a T3 PR"); the direction authorises the draft and the workflow edits, not the ruling.
**Amends:** the 2026-09-06 scope-routing entry (#134/#136) — adds a time bound to its scope
bound; that entry's rules stand unchanged inside the budget. **Supersedes:** none.

---

## 2026-09-11 — Model tiers: the implementation loops move to claude-opus-5 too

**Context:** the 2026-08-31 entry split the agent workflows in two. The judgement loops
(claude-review, red-team, story-enrich, agent-converge-audit, agent-triage,
continuous-improvement) got claude-opus-5; the high-volume implementation loops
(agent-dispatch `implement`, ci-failure-router auto-fix, claude-mention, review-fix) stayed on
the action default, claude-sonnet-5. The argument was that their output passes the full
mechanical gate stack plus the Opus reviews, so extra model cost buys less there.

Since then, two implementation-loop runs exited `success` having produced nothing:
- agent-dispatch run 34165186276 for #54: 33 turns, 7 permission denials, no branch or PR.
- review-fix run 34255866575 for #342: 85 turns, 18 permission denials, no push.

Their transcripts were not kept, so the cause is **unknown**. This entry does **not** claim
Opus would have prevented them; #361 covers retry and loud failure for that. The review
rounds on #145/#149/#341 also show the implementation side sets the round count: each round
answers findings the review loop raised, so a weaker implementation step costs whole review
rounds, and each of those is an Opus review plus an Opus red team.

**Ruling:** human, 2026-09-11 ("can we also update to use opus for the agents", this session).
Every Claude loop runs claude-opus-5: `--model claude-opus-5` is added to the four
implementation workflows. Pinned by `test_every_agent_loop_runs_on_opus`. That test sweeps
every workflow file, so a new Claude step without the flag fails the suite rather than
silently getting the default. Accepted trade-off: the implementation loops are the
high-volume ones, so this is the larger share of model cost. Model access is demonstrated
already, since the six judgement loops have run on claude-opus-5 since 2026-08-31. If cost
needs pulling back, the revert is the four flags and the test's list.

**Supersedes:** the 2026-08-31 "Model tiers for agent workflows" entry — its judgement-loop
half stands unchanged; its implementation-loop half is replaced.

---

## 2026-09-11 — Maintainer rulings on the pending entries (session of 2026-09-11)

**Context:** this session ruled the 2026-09-07 Responder/SC-004 cluster and two governance entries: **11 pending entries, 8 decisions** once the supersede chains collapse. Each ruling is recorded here rather than by editing the entries (this file is append-only). Where an entry's own recommendation was changed or withdrawn, that is stated.

**This is NOT a sweep of the backlog, and an earlier revision of this entry wrongly said it was.** That revision claimed "every entry still marked PENDING or carrying no ruling line: 12 entries". The sweep behind it matched one spelling, `**Ruling:** PENDING`. Measured at this PR's base (`main`): **44 entries carry a pending ruling** — 11 upper-case `PENDING` and 33 lower-case `pending`, of which 27 read `pending — human`; the other six use different tails and at least four are already resolved in substance. (This PR appends one further `PENDING` entry, the T_gap tie-break below, so 45 at its head.) The 33 this session does not rule are untouched and remain open, several of them adjacent to what is ruled here — `"the held-request queue unbounded and uncounted; FR-014 and FR-017 conflict on a stale queued request"`, `"the `{peer, seq}` replay key lets one forged frame evict a pending station's replay entry"`, and `"RequestHandler's 'called at most once per NEW sequence' overclaims"`. Normalising the marker so the backlog is mechanically countable is filed separately.

1. **2026-09-07 "adversarial rounds are unbounded in time; scope routing alone does not terminate"** — **Ruling:** adopted as built in #252 (`adversarial_round_budget: 3`). `GOVERNANCE.md` §4 already records it as ruled; this closes the entry's PENDING line.
2. **2026-09-05 "Route review findings by scope, not severity (#134)"** — **already ruled; recorded here only for completeness.** The entry carries "**Recommendation / ruling:** ADOPTED (human, via #134)", a combined field the sweep did not match, which is why an earlier revision of this entry wrongly called it unruled. `GOVERNANCE.md` records "ruled 2026-09-05". Nothing changes.
3. **2026-09-07 "SC-004: all 16 positions ARE exercised, by 15 cases…"** — **Ruling:** adopted in substance: no matrix position is uncovered and no duplicate case is required. **The count in the entry's title is wrong, and so was an earlier revision of this ruling.** Counted at this head, `tests/unit/test_link_loop.cpp` holds 16 `TEST_CASE`s across the four matrix rows (drop 3, delay-past-T_resp 5, CRC-corrupted 4, duplicate 4). Two of the delay row's cases occupy no matrix position — "at attempts 0 AND 1" and "at the boundary" — so **14 scripts cover the 16 positions**, two rows each sharing one script across the coinciding "retry 2"/"after give-up" columns at `TRUNK_retries == 2`. T034's description is amended to those numbers. The two earlier SC-004 entries it supersedes are closed with it.
4. **2026-09-07 "the Responder's acceptance screen refuses more than data-model §5 lists"** — **Ruling:** amend §5 to match the code, because trunk §5's address range is the higher authority. Done in `data-model.md` §5.
5. **2026-09-07 "the Responder's late path CAN transmit into a frame it has not read"**, with "…defers for an idle bus", "…stops reading to avoid dropping" and the "retraction" entry — **Ruling:** the property preserved is **"the engine never keys down onto a bus it has not read, nor over another station's arriving frame"**, and it outranks FR-014's "MUST still transmit — at once" and data-model §5's "nothing is dropped". *(Corrected: an earlier revision of this ruling said "FR-017 and trunk §3 outrank …". That framing is wrong and the repo had already withdrawn it once, at the 2026-09-06 entry on the held-request queue: a late response is by construction outside its response window — that is what `late_responses` counts — so FR-017 is **not** the property this design preserves. FR-017 and trunk §3's "never transmit outside its response window" bullet remain unamended and in tension with FR-014's late-transmit clause. That tension is NOT ruled here; it is the still-open 2026-09-06 entry named above.)* The engine never stops reading during a late wait. A completed request beyond `kHeldRequests` is discarded and counted in `stats()`, so a late response keys down only on a bus the engine has read. Implementation: #372. FR-014 and data-model §5 carry ruling markers.
   - **Why:** the merged hold-and-stop corner lost requests at the wire without counting them. Red team @`bab7378`: 74 requests at ~37% bus occupancy, 7 answered, RX overflow, `discards == 0`. It can also key down inside another station's frame, disrupting traffic to healthy nodes. Counting the excess confines an overloaded node's degradation to that node, and makes it visible.
   - **Correction:** the question put to the maintainer labelled this "FR-015/016 ('nothing dropped')". FR-015/016 are the replay-buffer requirements. The clause in tension is FR-014's "at once" together with data-model §5's "nothing is dropped". The choice ruled — count the excess rather than hold-and-stop — is unaffected.
   - **Second correction**, to an explanation given in session: a late answer does **not** always miss the host's window. The host accepts a response whose first byte starts in `[tx_end, tx_end + T_resp)` (data-model §4). A node polled late on an idle bus transmits at once and can still land inside it. The window is missed when the node is later than that, or when the engine defers for a busy bus — the case in which requests accumulate and this trade arises.
6. **2026-09-07 "does trunk §4's T_gap bind every station, or only the host between its own transactions?"** — the clause is trunk **§3**. **Ruling:** the gap binds every station, between transactions; within a transaction, `T_turn` governs the request→response turnaround. Trunk §3's bullet and the timing table are amended. Implementation: #374.
   - **Two limits, added after review.** (a) This does **not** license a node to transmit outside a response window: trunk §3's "a node transmits only in the response window" and FR-017 still forbid that, FR-014 is what requires the late transmit, and that conflict stays open. What the gap bounds is the instant at which such a transmission may key down, and §3 now names both cases: a node's own back-to-back transmissions, and the late response counted by `late_responses`. *(A first revision of the §3 amendment gave the late response as an example of a licensed transmission; a second excluded it altogether, leaving the node half of the clause binding nothing. Both are corrected.)* (b) The host and a node can otherwise become legal at the same microsecond on a bus §3 says has no arbitration, no CSMA and no token. The amendment therefore states that **the node yields**: the host is the sole initiator, so where both gaps expire together the node waits. That tie-break was not put to the maintainer and is the conservative reading, recorded so it is visible rather than assumed.
7. **2026-09-07 "the Responder's replay entry has no age bound…"** — **Ruling:** replay a retry only when it repeats the request that was answered, compared over **`dst`, `src`, `len` and the L3 payload**, with `ctrl` (which carries the retry bit) and the CRC **excluded**. `ReplayBuffer` gains a fixed-size copy of those bytes. Implementation: #373; data-model §5 marker.
   - **A non-matching retry is discarded, not treated as new** (added after the round-2 review). A frame with the retry bit set whose `seq` and `peer` match the buffer but whose compared bytes differ is discarded and counted: the handler is not invoked and the buffer is left intact. Treating it as new would let a spoofed frame — L2 has no authentication — evict the buffer and turn one logical `GET_EVENT` into two drains, widening the very eviction surface this ruling narrows and breaching golden rule 2.
   - **Which bytes, and why it matters.** An earlier revision said "request bytes" without qualification. In these documents "bytes" means the complete frame, and trunk §7 has the host retransmit with `ctrl.retry` set, so a retry is never byte-identical to the request it retries. Taken literally that rule would never match, every retry would re-enter the handler, and replay would be disabled — the very outcome for which this ruling withdraws the entry's own proposal, and a hit on golden rule 2, since a retried `GET_EVENT` would drain a second event.
   - **The entry's own recommendation is withdrawn.** It proposed expiring the entry at `request_end + T_resp`, but the host retries only after that window has passed (trunk §7), so that would disable replay. `GET_EVENT` (protocol-l3 `0x15`) drains one event per call, so its retry is safe only when replayed.
8. **2026-09-07 "a CRC-corrupt frame arriving with no transaction open moves no counter at all"** — **Ruling:** count it at bus level. The canonical issue is #144, where the ruling is recorded. #271, #274, #276, #293, #295, #321 and #336 are follow-up-filer duplicates of it.

**Still pending after this session:** **33 entries** whose ruling line is lower-case `pending` (27 of them `pending — human`), untouched by this session and listed by the marker-normalisation issue; plus 2026-09-11 "#340's AC 1 ('stop at a horizontal rule') conflicts with its AC 2", which is on PR #341's branch and is enacted when #341 merges.

**Supersedes:** none. This entry records rulings on the entries named, and each keeps its history.

---

## 2026-09-11 — T_gap tie-break: which station yields when the host's gap and a node's expire together?

**Context:** the 2026-09-11 ruling that `T_gap` binds every station (trunk §3, amended in PR #375) creates a case the document does not otherwise settle. Take `R1` = the end of a node's response. The host's earliest legal request is `R1 + T_gap`; a node's earliest legal next transmission is also `R1 + T_gap`. Trunk §3 states there is "no multi-master arbitration, no CSMA, no token", and the document contains no tie-break, priority or backoff rule. Both engines already compute the same expression from the same input (`link/master.cpp:129`, `link/responder.cpp:298`), so on a half-duplex RS-485 trunk both drivers key down together.

**Recommendation:** the node yields — the host is the sole initiator, so where both gaps expire at the same instant the node waits and the host transmits. The §3 amendment in #375 states this, marked as the conservative reading rather than a ruling.

**Ruling:** PENDING — human. Raised by the round-2 red team and review of #375 (the review's point being that a normative sentence in a ground-truth document must carry a countable pending marker, not live only as prose inside a rulings entry). If ruled otherwise, trunk §3's amended gap bullet and #374 both change.

**Amends:** the 2026-09-11 rulings entry, item 6. **Supersedes:** none.
## 2026-09-11 — #340's AC 1 ("stop at a horizontal rule") conflicts with its AC 2; the rule stop is not implemented

**Context:** #340 lists the acceptance criteria for the follow-up filer fix (PR #341). Two of them conflict:
- **AC 1:** the section scan stops at the NOT EXAMINED marker in any spelling "**and at a horizontal rule**".
- **AC 2:** "a follow-up proposed *before* the marker is still filed (the stop must not move too early)".

Verdicts use `---` as an in-prose separator *between* findings, so a rule stop ends the scan early.

This was measured, not assumed. On the 92-comment corpus of 2026-09-08 (verdicts on #145 and #149), 41 `---` rules sit inside a `## FOLLOW-UPS` section before its marker. The filer at `88691a8`, which had the rule stop, filed 39 issues from that corpus. Without the rule stop it files 45, and the 6 it recovers are real proposals that follow an in-prose `---` (#341 round-1 red team, findings 2 and 3; commit `6574462`). The corpus shape that motivated the rule, "follow-ups, `---`, then `**NOT EXAMINED:**`", is fully handled by the emphasis- and heading-tolerant marker test on its own. `tests/workflows/review_followups_harness.js` pins both halves:
- "the corpus shape (rule, then an emphasised marker) files nothing";
- "a `---` rule between proposals does not end the section".

**Recommendation:** amend #340 AC 1 by dropping "and at a horizontal rule". AC 2 wins: a missed stop at a rule costs nothing once the marker stops the scan, and a false stop silently loses proposals. That is the failure #340 exists to prevent. PR #341 implements this answer (review round 3 at `63cc303`: "do not implement the rule stop … the two clauses of #340 conflict, and this PR resolved the conflict the right way; what is missing is the record").

**Ruling:** PENDING — human. Merging #341 as written enacts the recommendation.

**Amends:** #340 AC 1. **Supersedes:** none.

---

## 2026-09-11 — Ruling: #340 AC 1's horizontal-rule clause is dropped

**Ruling:** human, 2026-09-11, in session. The recommendation of the 2026-09-11 entry "#340's AC 1 ('stop at a horizontal rule') conflicts with its AC 2" is adopted: AC 1 no longer includes "and at a horizontal rule", and AC 2 governs. The emphasis- and heading-tolerant NOT EXAMINED test handles the "follow-ups, `---`, marker" shape on its own. Also recorded on #340.

**Supersedes:** none — this rules on that entry.

---

## 2026-09-12 — Does an empty mutation scope discharge a checkpoint task's "local mutation run" clause?

**Context:** the US2/US3/US4 checkpoint tasks of `specs/002-trunk-link-layer/tasks.md`
(T032, T036, T040) each require a "local mutation run" alongside the full `./pipeline.sh`
and `./pipeline.sh esp32` runs and the `UNIT_TEST_FLOOR` raise. A checkpoint PR that adds
no source — T040/#58 (PR #401) is one: its diff is `pipeline.sh`, `tasks.md` and this file
— changes nothing under `tools/mutate.cfg`'s `scope_dirs` (`l3 link core`).
`tools/mutate.sh:105-108` then prints `mutation: nothing in scope (origin/main) — no
changed sources under: l3 link core` and exits 0 *before* the Mull presence check
(`:105` `if [ -z "$SCOPE" ]; then`, `:106` the echo, `:107` `exit 0`), so the command
"passes" without
building, mutating or executing anything. The clause is therefore unsatisfiable in
substance on such a PR, while being trivially satisfiable in letter. Nothing in
`tasks.md`, `docs/GOVERNANCE.md` or `docs/OPERATING-POLICY.md` says which reading binds.

The same shape recurs: it is issue #146 (mutation attestation for PRs that change no
scoped source), and it is what made the T040 red-team finding blocking — the box had been
ticked with the clause admittedly not run.

**Recommendation:** the clause is discharged **only by an explicit, checkable
attestation**, not by a green vacuous exit and not by silence. Concretely: a checkpoint PR
whose `scope_dirs` diff is empty states that fact, names the commit where the mutation
evidence for the certified sources actually lives (for US4: PR #124 / issue #56, whose CI
`deep-verify` ran `./tools/mutate.sh --diff origin/main --require`), and labels that
evidence *assumed* rather than re-demonstrated, per CLAUDE.md rule 11. Until #146 makes
that attestation mechanical, an agent does not tick the checkpoint box on an empty scope;
a human ticks it, or rules the clause discharged here. The conservative default is chosen
because the opposite reading lets "mutation run: pass" mean "no mutant was ever built",
which is the blind spot `mutate.sh`'s own no-oracle and no-body rules exist to close.

Not recommended: dropping the clause from the checkpoint tasks (it is load-bearing when
the checkpoint PR *does* carry source), or adding a mutation stage to `pipeline.sh` on
this branch (that is #146's design decision and outside T040's scope).

**Ruling:** ANSWERED — see the entry immediately below, appended on merge of #409
(2026-09-12): an empty diff scope discharges the clause, and the defect is in the criterion.
This question was raised by the round-1 red team on PR #401 (finding 1, at `3ad363c`) and is
recorded as asked; only this ruling line is updated, so the pending count does not carry a
question that has been answered.

**Supersedes:** none.

---

## 2026-09-12 — T040's "local mutation run": an empty diff scope discharges it, and the criterion is the defect

**Context:** T040 (#58) requires a "local mutation run" as its fourth acceptance criterion. The dispatch agent could not run one — `tools/mutate.sh` is outside the dispatch allow-list and `pipeline.sh` has no mutation stage (tracked as #402) — and said so rather than working around the denial. It then found the more interesting reason, which stands even with the tooling unblocked: **the branch changes no file inside `tools/mutate.cfg`'s `scope_dirs` (`l3 link core`)**. `tools/mutate.sh:105-108` short-circuits on an empty scope, printing "nothing in scope" and exiting 0 *before* the Mull presence check. A run there would have produced a vacuous pass — a green tick attesting nothing about `link/health.cpp`.

The real evidence exists where those lines actually changed: #124 → #56, where `deep-verify` ran `mutate.sh --diff origin/main --require` against installed Mull. Its triage survives in-tree: `link/health.cpp:18` carries `mutant-ok(equivalent, cxx_ge_to_gt)`, with commit `55b5500` showing it was produced against a live run, and the residual wrap comparison at `health.cpp:31-33` is documented as demonstrated-killed by the bad-address cases in `test_link_health.cpp`. Zero `accepted` labels; PR #401 adds none.

**Ruling:** human, 2026-09-12. **AC4 is discharged for T040** on that evidence. The defect is in the criterion, not the PR: a checkpoint task must not demand diff-scoped mutation evidence from a diff that contains no in-scope source, because the only run it can produce is vacuous. Checkpoint criteria should require the mutation gate *where the scoped source changed*, and otherwise cite it.

**Consequences, recorded so they are not lost:**
- PR #401 is the instance. Its `tasks.md` text already states the mechanism and points here; this entry is the ruling it defers to.
- #402 (a `mutate` stage in `pipeline.sh`) remains worth doing so the gate is reachable at all — but it would NOT have changed this outcome, and that is the part my own earlier advice got wrong: I told the maintainer not to re-release #58 until that stage existed.
- #146 covers the general case (mutation attestation for a PR that changes no scoped source) and now has a concrete instance.
- **#58 must not close silently.** `agent-merge` derives close targets from the branch name as well as the body (`agent-merge.yml:178-180`), and #401's head is `task/58`, so #58 closes on merge whichever keyword the body uses. If it closes before this ruling is recorded, reopen it.

**Supersedes:** none. **Amends:** T040's fourth acceptance criterion, as stated in `specs/002-trunk-link-layer/tasks.md` (whose own wording PR #401 corrects).

---

## 2026-09-12 — #134 guardrail 2 was never implemented: the filer filed every follow-up bullet

**Context:** the 2026-09-05 scope ruling (#134) carries a second guardrail, in its own words: *"Threshold: only file issues for MEDIUM+ substance genuinely out of scope. Pure-style LOWs are noted, not issued (no backlog spam)."* `review-followups.yml` never implemented it. It filed **every** bullet in a `## FOLLOW-UPS` section, on every review round, on every PR.

Measured on 2026-09-12: **190 open issues, 183 labelled `task`, 152 of them filed by this workflow** — 80% of the backlog from one mechanism. By source PR: #172 produced 35, #145 31, #149 22, #341 16, #375 13, #342 12. A PR that survives six adversarial rounds emits follow-ups six times, so the harder the review, the larger the backlog. Creation outran closure roughly 3:1 over the week (243 created, 84 closed, and 70 of those closures were two hand sweeps).

Two related defects found while implementing the threshold:
- The severity tag is written **backticked** in real verdicts (`` `[LOW]` ``), and the existing "drop a leading severity tag" strip matched only a bare `[LOW]`. It therefore never fired on real traffic, which is why filed titles kept their tags (seen on #343, noted by #341's round-2 review).
- Because the tag survived into the title, it also polluted dedup: the same proposal tagged and untagged compares as two different titles.

**Ruling:** none needed — this enforces a ruling already made (#134, adopted 2026-09-05, recorded in the 2026-09-11 rulings entry). Implemented 2026-09-12: a bullet tagged `[LOW]` is noted in the job log and not filed; `[MEDIUM]` and `[HIGH]` are filed as before; the tag is stripped from the title in all three wrappings (backticked, bolded, bare).

**The one judgement this adds, recorded because #134 does not state it:** an **untagged** bullet is treated as MEDIUM and filed. The alternative — treat untagged as LOW and drop it — fails toward silence, and a reviewer omitting a tag would then lose a real proposal without a trace. Failing toward filing keeps the loss visible as a closeable issue, which is the same direction every other choice in this workflow takes. If the maintainer prefers the stricter reading, it is a one-word change and this entry is the place to record it.

**Supersedes:** none. **Amends:** nothing — it implements #134 as written.

---

## 2026-09-12 — Autonomy gates: branch protection was overriding GOVERNANCE §1, and the floor's datum sat in an owned file

**Context:** the maintainer observed that "everything gets escalated to needs-human" and that they appear to have to verify every merge. Measured over the last 40 merged PRs: **39 were merged by the maintainer, 1 by the bot**, while only 18 were T3. So roughly 22 were eligible by tier (`auto_merge_max_tier: 2`) and were merged by hand anyway. The causes are three, and only one of them was intended:

1. **`agent-merge.yml:113` merges only `task/*` heads.** 14 of the last 25 merges were on `governance/`, `docs/`, `ci/`, `policy/` branches — the governance work — so they were structurally ineligible. *This is correct and is not changed:* governance changes should be the maintainer's.
2. **`pipeline.sh` is CODEOWNERS-owned, and every checkpoint raises `UNIT_TEST_FLOOR`.** Of the 8 PRs that were `task/*` AND `risk:t2` (past both the branch and tier gates), **5 were blocked by that one file**, and all five were floor raises.
3. **Branch protection contradicted the written policy.** `GOVERNANCE.md` §1 (and §4, :215) states that a human merges "any CODEOWNERS-owned path **except** `docs/OPEN-QUESTIONS.md` and `specs/**/tasks.md`", and `agent-merge`'s `SANCTIONED` list implements exactly that. But CODEOWNERS *also* listed those two paths, and GitHub's "require review from Code Owners" knows nothing about the workflow's exception. PR #342 is the instance: `risk:t2`, clean review and red-team verdicts, every check green, autonomous merge due — and GitHub answered **`405 Waiting on code owner review from craigmillard86`**. The exception existed only in the half of the system that does not enforce.

**Ruling:** none needed for (3) — it enforces `GOVERNANCE.md` §1 as already written, and the maintainer directed the change on 2026-09-12. (2) is a placement decision, recorded below.

**What changed:**
- `.github/CODEOWNERS` no longer lists `docs/OPEN-QUESTIONS.md` or `specs/**/tasks.md`. Branch protection now matches the policy instead of overriding it.
- **The ruling record keeps a gate, mechanically instead of by ownership.** `agent-merge` now refuses any PR whose `OPEN-QUESTIONS` diff adds a `**Ruling:**` line that is not `PENDING`, or removes a line from the append-only history, or whose patch GitHub omitted (fail closed). Appending a question or a recommendation stays autonomous; recording a decision as the maintainer's does not. This is the property the CODEOWNERS listing was quietly buying, and it would have been lost silently.
- **The floor move was attempted and WITHDRAWN.** `UNIT_TEST_FLOOR` stays in `pipeline.sh`, where changing it needs the owner mechanically. Three adversarial rounds each found a new hole in the replacement, and the third showed why: see below.

**Corrected after adversarial round 1 (@`67d42e8`), and the corrections matter more than the entry did.** The red team and review together raised eleven findings; all were correct. Two of them were **false claims in the text above as first written**, not merely gaps:

- *"Deleting that ratchet is a reduction of test content, T3, so it cannot ride in on an autonomous merge."* False. `risk-score.yml`'s rule was anchored at `^tests/`, and the ratchet lives at `tools/refimpl/test_floor_datum.py` — deleting it scored **T1**, inside `auto_merge_max_tier: 2`. Worse, a one-line change to the floor datum is `+1/-1`, so `deletions > additions` is false and it scored **T0**: the number this PR moved out of an owned file could have been lowered by an autonomous merge with nothing to stop it. The claim is now true because this PR makes it true — the rule covers `tools/refimpl/test_*`, and the datum scores T2.
- *"Fails closed on CI where the base ref is fetched."* False. The only job running that test is `native`, which checks out with no `fetch-depth` — `ci.yml:126` says in the repo's own words that "a depth-1 clone has no such ref". `origin/main` was absent on every PR run, so the ratchet took its skip branch **every time**, and the ON_CI fail-closed branch was unreachable because its own guard needed the same ref. The test now fetches the base explicitly and fails, rather than skipping, when it cannot.

Also fixed: the ruling guard's `PENDING` test was a whole-line substring match, which this file's own conventions defeat — six recorded human rulings quote the superseded *pending* text on the ruling line (`:147`, `:357`, `:418`, `:731`, `:1004`) and `:1109` records a decision whose value *begins* "pending — ratified by the human merge". The guard now requires the ruling's **value** to start with PENDING **and** the line to carry no decision marker. The append-only check's `!startsWith('---')` clause protected nothing (a `patch` never contains file headers) while hiding removals of the file's 48 bare `---` separators; it is gone. Renaming the record walked the guard entirely; `previous_filename` is now matched and a rename is refused. Both floor readers took the *first* bare integer while this file documents the *last*, so a raise appended the way its own instructions describe silently kept the old floor; both now refuse an ambiguous datum outright. `risk-score.yml` gained the harness it never had (`tests/workflows/risk_score_harness.js`, 12 cases).

**Round 2 (@`4211c8b`) found three more, and two of them were in round 1's own fixes.**

- *`[HIGH]` The gate and the ratchet did not read the same number.* Round 1 made each reader refuse an ambiguous datum, and I wrote that they "mirror `pipeline.sh` exactly, so the two readers cannot disagree". False. `tr -d '[:blank:]'` deleted **internal** blanks, so the shell read `1 0 0` as `100` while `parse_floor` rejected it; `.strip()` dropped a trailing CR that `tr` left in place, so `582360\r` was invisible to the gate and visible to the ratchet. Composed, each reader saw exactly one integer — a *different* one — and the unit-test count gate could have run at **100** with `test_the_floor_is_never_lowered` green. Every per-reader check stayed green because each reader was only ever checked against itself. Both now trim leading and trailing whitespace only, identically, and the test compares the two **values** rather than asking whether each refuses.
- *`[HIGH]` Renaming a test out of the collector's glob removed it with no deletion anywhere.* Round 1 taught this exact lesson in `agent-merge.yml` — a rename reports the old path in `previous_filename` — and I did not apply it three files away in `risk-score.yml`. Renaming the ratchet out of `test_*.py` scored **T1**; doing that *while* lowering the floor scored **T2**, inside `auto_merge_max_tier`, past `needs-human`, past CODEOWNERS. The broad `^tests/` deletion rule is kept exactly as it was — narrowing it to `test_*` would have stopped counting deletions of scenarios and vectors — and a rename **out of** the collected-test glob is now a reduction of test content on top of it.
- *`[MEDIUM]` The ruling guard keyed on one literal spelling.* `**Ruling**: adopted` renders identically to `**Ruling:** adopted`; a heading form and the word "Decision" record a decision just as plainly. The marker is now read after stripping heading and emphasis characters.

**What the ruling guard does NOT do, stated because the round-2 reproducer includes it:** prose that records a decision with no marker at all — "the maintainer approved this in session; treat it as ruled" — is not detectable by any pattern, and the guard does not claim to catch it. It is a **control over the recorded form**, not a guarantee about the file's meaning. The forms it covers are the ones every entry in this file actually uses.

**Round 3 (@`7fc5176`) and the maintainer's decision to split (2026-09-12).**

Round 3 found the floor half's flaw is structural rather than a bug to patch. The attack is a *balanced* edit: flip one assertion in the ratchet (`== "ok"` → `in ("ok","lowered")`, one line added, one removed → **T1**) and change the datum `582360` → `100` (one line added, one removed → **T2**). Total **T2** — inside `auto_merge_max_tier`, no owned path, no `needs-human`, ratchet green, `unit` green, merged autonomously with the count gate switched off. Deleting the ratchet and renaming it were made mechanical in rounds 1 and 2; **neutering it in place is not**, and cannot be: for a floor raise to merge autonomously the number must be unowned, and any guard protecting it is then unowned too and editable in the same PR.

Round 3 also found the ratchet had made this PR's own `native` check RED (run `34698191598`): the datum does not exist on `main`, so the base lookup returned nothing, and round 1's fail-closed rule could not tell *"the file is new"* from *"the base is unreachable"*. The PR that introduces the datum could not pass its own ratchet, and the only route to green would have been to weaken it — the worst possible pressure to build into a gate.

The three rounds, on that half alone: the ratchet never ran → the two readers disagreed (the gate would have run at **100** with every check green) → in-place neutering, plus a self-inflicted red build.

**Ruling:** human, 2026-09-12. **Split the change.** The CODEOWNERS correction and the ruling guard stay — they are what `GOVERNANCE.md` §1 already authorised and what PR #342's `405` was costing — and drew no findings across three rounds. The floor move is withdrawn: `UNIT_TEST_FLOOR` returns to `pipeline.sh`. The cost is accepted and should be recorded plainly: a checkpoint PR that raises the floor still needs the maintainer's merge, which is 5 of the 8 otherwise-eligible T2 PRs measured at the top of this entry. That friction is the price of the number being owned, and owning it is the only control that survived attack.

**Kept from the withdrawn half, because the hole is real either way:** `risk-score.yml`'s "reduces test content" rule now covers `tools/refimpl/test_*` and treats a rename OUT of the collected-test glob as a removal. Deleting the 441-test Python suite scored T1 before any of this.

**Still true and still stated:** the ruling guard is a control over the recorded FORM, not a guarantee about the file's meaning. Prose that records a decision with no marker is not detectable by any pattern. `docs/OPEN-QUESTIONS.md` also scores T0 by path, and deliberately so — tiering it T3 would re-block every sanctioned agent append behind `needs-human`, which is the friction this entry exists to remove.

**Supersedes:** none. **Amends:** `.github/CODEOWNERS`; `.github/workflows/risk-score.yml`; `docs/GOVERNANCE.md` §1 and §4 (which described those paths as an ownership exception they no longer have, and did not record the ruling guard); SC-008 in `specs/001-protocol-foundation/spec.md`; `specs/001-protocol-foundation/contracts/tooling.md`; `docs/ADDING-AN-OPCODE.md`.

---

## 2026-09-13 — Correction by supersession: the 2026-09-12 autonomy-gates entry describes work that `2389c40` withdrew

**Context:** review round 4 of PR #420 (@`2389c40`) found that the entry above was written before the split and not re-read after it. Its **Amends** line, three present-tense sentences in its round-1 and round-2 sections, and two figures describe the withdrawn floor half as shipped. This file is append-only, so that entry stands as written and this one corrects it.

**What is wrong in the 2026-09-12 entry, and what is true at `2389c40`:**

- `:3197` **Amends** lists SC-008 in `specs/001-protocol-foundation/spec.md`, `specs/001-protocol-foundation/contracts/tooling.md` and `docs/ADDING-AN-OPCODE.md`. None is amended: all three edits were reverted by `2389c40`, and `spec.md` and `ADDING-AN-OPCODE.md` still point at `pipeline.sh`, which is where the floor stays. The line also omits `.github/workflows/agent-merge.yml`, where the ruling guard it records lives. The files #420 changes are exactly: `.github/CODEOWNERS`, `.github/workflows/agent-merge.yml`, `.github/workflows/risk-score.yml`, `docs/GOVERNANCE.md` §1 and §4, this file, and the three harnesses `tests/workflows/agent_approve_harness.js`, `agent_merge_harness.js`, `risk_score_harness.js` with their driver `tools/refimpl/test_workflow_scripts.py`. *Demonstrated by `git diff origin/main...2389c40 --stat`: nine files, none of them `pipeline.sh` or the three specs/docs named.*
- `:3170` *"the datum scores T2"* — there is no datum. `tests/unit-test-floor.txt` was deleted with the withdrawal. What survives is the rule: `risk-score.yml` counts a deletion, or a rename out of the collected glob, under `tools/refimpl/test_*` as reduced test content.
- `:3171` *"The test now fetches the base explicitly and fails, rather than skipping"* — `tools/refimpl/test_floor_datum.py` was deleted; no such test exists at this head.
- `:3177` *"Both now trim leading and trailing whitespace only, identically, and the test compares the two values"* — both readers and that test were withdrawn. `pipeline.sh` is byte-identical to `main` and reads `UNIT_TEST_FLOOR` exactly as it did before #420.
- `:3173` says `risk_score_harness.js` has **12 cases**; it has **15** at this head (counted: 15 `check(` calls).
- `:3193` says the Python suite has **441** tests; `python -m pytest tools/refimpl/ --collect-only -q` collects **436** at this head. The same figure sat in comments at `tests/workflows/risk_score_harness.js:8`, `tools/refimpl/test_workflow_scripts.py:1118` and `.github/workflows/risk-score.yml:27`, each also naming the withdrawn ratchet as a reason the rule exists; all three are corrected in this PR. Comments only; no test changes.

The round-1, round-2 and round-3 narratives of the floor readers, the ratchet and the rename attack remain a true record of what was found and why that half was withdrawn. Only their "now" clauses are stale, and they are the ones listed above.

**Round 5 (@`5c6b71e`) found one more hole in the guard itself:** the rename check inspected a single entry, so renaming the record to an archive path *and* adding a fresh file at the old path in one PR let the fresh file's clean patch through, with GitHub's filename ordering choosing which entry was seen. Fixed at `2d800bf`: every matching entry is checked and a rename in either direction is refused. Red first: `A6b`/`A6c`/`A6d` in `agent_merge_harness.js`, 72/74 at `4bc512f`, 74/74 after. Round 5 also found that the first draft of this entry recorded a dated human ruling and an instruction to merge #420 with no artefact behind either, which is the exact form the guard refuses; the line below is what remains.

**Ruling:** PENDING — human. Recommended: correct the record by supersession, as this entry does.

**Supersedes:** the 2026-09-12 entry "Autonomy gates: branch protection was overriding GOVERNANCE §1, and the floor's datum sat in an owned file" — on its Amends line and the five present-tense claims listed above only. Its measurement, the CODEOWNERS correction, the ruling guard and the split ruling stand. **Amends:** nothing beyond that entry.

---

## 2026-09-12 — #361: a no-op agent run is detected on SUCCESS, and retried once before the claim is released

**Context:** a `claude-code-action` run can exit `success`, with `is_error: false`, having pushed no branch, opened no PR and posted no comment. It happened five times: #54 twice, #342's fix twice, and #58 after 156 turns, 26 permission denials and $9.07. Each run left its claim in place — `in-progress` on the issue, or a spent `review-fix-<n>` label on the PR — so the WIP cap stayed held and the loop stalled until a human looked, in one case for three days. Both workflows already carried a step written to catch exactly this, and neither could ever run: `agent-dispatch.yml:134` and `review-fix.yml:278` were `if: failure()`, and a silent no-op is not a failure.

**What lands:** detection in `tools/ci/agent-noop.js`, required by both workflows on steps that run whatever the outcome. A no-op releases the dispatch claim, or hands back the review-fix attempt the gate had already spent (`review-fix.yml:161` applies the label *before* the job runs), applies `needs-human` on the review-fix side, comments the per-attempt figures, and **fails the job** — the silence was the defect. No transcript artifact is uploaded — this repository is public (`GOVERNANCE.md` §4b); the figures go to the job log and the comment `finalize` posts.

**AC2, the bounded retry, is built.** `agent_retry_max` is **1**, #361's stated default: a run that produced nothing is retried once in-job before the claim is released or the attempt returned. Unreadable, absent, negative or non-numeric fails closed to 0; values above **1** are clamped down to the one retry step the workflows contain (a clamp of 2 advertised an attempt that was not spendable — round-2 review), the same shape as `auto_fix_max_attempts`.

The first version of this entry argued for shipping **0**, on the grounds that a retry step must duplicate the primary prompt verbatim (Actions has no YAML anchors) and that the observed no-ops died on permission denials, so the same prompt would hit the same wall. The round-1 review on #416 was right to reject that: #361 is a directive with explicit parameters, not a spec ambiguity with a safe default, so `PENDING — human` was the wrong route. And the duplication objection was answerable — both Claude steps now read ONE prompt from `.github/agent-prompts/`, the directory this repo already used for `continuous-improvement.md`, so there is no second copy to drift.

**Two further judgements, stated rather than buried:**
- *What counts as production* is deliberately generous: for dispatch, an open PR on `task/<issue>` created or pushed to by this run, or commits pushed to that branch with no PR (**partial**: kept and not retried, but reported and the job failed, since AC1 names "a pushed branch *and* an opened PR"); for review-fix, a moved head **or** the *fixer's own* comment made during the run — identified by the first line `review-fix(<attempt>) @ <head>` that `review-fix.md` step 5 now requires — because the fixer is explicitly allowed to rebut a finding and change no code. Other workflows post as `claude[bot]` on the same PR and are not the fixer. `VERDICT(...)` comments are excluded — claude-review and red-team post on the same PR, and one landing mid-run must not be mistaken for the fixer's work. A false no-op (a real PR abandoned, a claim released under a working agent) is worse than a missed one, which is merely today's behaviour.
- *No transcript artifact.* The first version uploaded the raw execution file for 7 days and called it "private to the repo". `GOVERNANCE.md` §4b says plainly that **this repository is public**, so the artifact was downloadable by anyone, and secret masking covers step logs rather than bytes inside an uploaded file — from a job holding `CLAUDE_CODE_OAUTH_TOKEN`. The upload is gone. The figures that actually diagnose a stall (turns, denials, `is_error`) go in the job log and in the comment `finalize` posts.

**Corrected after adversarial round 1 (@`44e58f7`).** Twelve findings between the review and the red team; all correct. Three were false claims in this entry and in the workflows' own comments, not gaps:

- *"Both guards were `if: failure()`, so neither could ever run."* False. Run `33332211854` shows the dispatch guard firing: the Claude step failed, and "Release claim if no PR was opened" ran and released the claim. The true, narrower claim is that it could not fire for a run that **exits success** having produced nothing — which is every one of the five. The distinction is load-bearing, because the old step also covered *failures*, and the first version of `finalize` returned silently when `detect` itself threw. An unknown outcome now fails closed and releases the claim, as the old step did.
- *"The artifact is private to the repo."* False, as above.
- *"`agent_retry_max` ships at 0, PENDING — human."* Superseded: AC2 is built, at the stated default of 1.

Also fixed: a missing execution file no longer un-establishes production that detection has already found (a cancelled run was declaring a no-op while its own `reason` said the head had moved, releasing a live claim); a `task/<n>` PR left open by an **earlier** dispatch no longer vouches for this run — the exact #58 → #401 shape, where the claim is released and the issue re-picked while the first PR is still open; the verdict exclusion now scans every line unwrapped from backticks and emphasis, because the repo writes verdicts backticked and review comments end with an attribution footer; `dropLabel` distinguishes "already absent" from "removal failed", so the comment can no longer assert that no claim was held when the WIP cap is in fact stuck; `finalize` reports `detect`'s actual reason instead of a hard-coded sentence that could contradict it; and the escalation comment can no longer be lost to a 403 on `needs-human`. The dispatch job now loads the detector from the **default branch**, as review-fix already did — the monitored agent runs first, holding `Edit`/`Write` on that workspace, so requiring the gate from there let it rewrite its own check.

Three mutants survived the first suite (the `SINCE` window, the `state: 'open'` filter, the fail-closed term); all three now have cases.

**Corrected after adversarial round 2 (@`c76c6ac`).** The clamp was lowered from 2 to 1, as above; `noop` and `produced` became separate outputs so a review-fix run that pushed and then errored is escalated but never retried; `updated_at` was replaced by the PR's last commit date as the push signal, because GitHub bumps `updated_at` on any comment or label; a rebuttal that *quotes* the verdict it rebuts is production, not a verdict; the detector and config are fetched from the default branch into `$RUNNER_TEMP`, outside the tree the agent edits and commits from.

**Corrected after adversarial round 3 (@`2559c21`).** Seven findings between the review and the red team, all in code this change introduced:

- *An unknown run start fell open.* `t0` had no `if:`, so a failed apt/pip/checkout step skipped it, `SINCE` arrived empty, and every window test passed: an older PR, a stale `task/<n>` branch or attempt 1's comment vouched for a run in which no agent ran, and the claim was held — where the replaced `if: failure()` step released it. This falsified this entry's own sentence "an unknown outcome now fails closed", which was true only when `detect` threw. Now `t0` is `always()` **and** the module treats an empty or unparseable `SINCE` as unknown: nothing is attributable, the claim is released, the job fails. A moved head still counts, since `HEAD_BEFORE` comes from the gate.
- *The retry could run with an empty prompt.* The same skipped prompt step left `steps.prompt.outputs.text` empty while the retry gate was true. Both retry steps are gated on the first Claude step not having been skipped.
- *Any `claude[bot]` comment vouched for the fixer.* The marker line, as recorded above. A verdict written as a list item or inside HTML tags now unwraps to a verdict; `<blockquote>` is a quote, like `>`.
- *An errored run that had produced output was handled as if it had produced nothing.* `finalize` handed `review-fix-<n>` back on a run that pushed code, and released `in-progress` under a PR its own `Detected:` line said was opened. `finalize` now reads `produced`: the attempt stays spent, the claim stays with the work, the headline matches the reason, the job still fails.
- *A branch pushed with no PR exited green.* Round 2 was right to keep the claim and wrong to go quiet: it is #58's exact shape. `partial`, as recorded above.
- *The detector-location pin asserted a string, not the property.* `require('./tools/ci/agent-noop.js')` satisfied "not `GITHUB_WORKSPACE`". The pin now requires the literal `RUNNER_TEMP` load and forbids `__dirname`, `process.cwd` and `./tools`.
- Two stale figures: the clamp text above, and the case count in the PR body.

**Judgement added by round 3, stated because it is a control and not a guarantee (rule 11):** the fixer is recognised by a marker its prompt tells it to write. A fixer that ignores the instruction is declared a no-op — escalated, returned, failed — which is the loud direction. The prompt and the detector both load from the default branch, so they cannot drift apart within a run; `test_noop_round3_wiring` pins the literal in both.

**Supersedes:** none.

---

## 2026-09-13 — Ruling recorded: unattributable discards are counted per bus (`BusStats.discards`), implemented in #144

**Context:** the maintainer ruled on 2026-09-11 — in the "Maintainer rulings on the pending
entries (session of 2026-09-11)" entry above, item 8, and in their own comment on issue #144 —
that a frame discarded with no attributable address is **counted at bus level**. The field is
#144's own proposal, `BusStats.discards` (a dedicated `orphan_discards` was named as equally
inside the ruling; one field is used, because the entries it settles are one question). This
entry records the ruling against the entries that carry it and states what landed, so the
answer is findable from each of them.

**Ruling:** option (a) — a frame discarded with no attributable address is counted at bus
level, in `BusStats.discards`; ratified by the maintainer, 2026-09-11. Stated as a field line
because the decision has to be *mechanically* findable, not only readable: `docs/GOVERNANCE.md`
§1 reserves the merge click for any diff that records a ruling in this file, and since the
2026-09-12 CODEOWNERS amendment only `agent-merge`'s guard enforces it. That guard reads a
field name at the start of an added line; until this line every decision in the entry lived
mid-line as `**Ruled: …**`, so the guard never fired and a ruling-recording diff was eligible
for autonomous merge (round-4 review). **Demonstrated by** reading
`.github/workflows/agent-merge.yml:199`'s pattern against the entry's added lines — a read of
the regex, *not* a run of its harness.

**Answers, by appending — the entries below keep their own text and history.** *Scope of the
ruling, labelled (rule 11): the maintainer's item 8 and their comment on #144 name the
**2026-09-07** CRC entry explicitly. That the same decision settles the three **2026-09-06**
entries below is an **inference** by this pull request, not a quoted decision — it follows from
the maintainer releasing #144, whose acceptance criteria are exactly the claimed-`src`
attribution and are written "conditional on the ruling selecting option (a)". It is a sound
reading and the whole feature rests on it, but it is this agent's reading; if the maintainer
holds the ruling narrower, the two "Ruled: option (a)" lines below are what changes, and the
code under them with it.*

- **2026-09-06 "a discarded frame whose claimed src is out of range (0x10..0xFE) is counted
  nowhere; FR-011 says every discard MUST be counted"** — **Ruled: option (a).** Such a frame
  now increments `bus_stats().discards`.
- **2026-09-06 "an idle-time discard is charged to the frame's CLAIMED in-range src; nothing
  authenticates it"** — **Ruled: option (a).** The claimed-src attribution is removed
  entirely; the in-range half goes to the same bus counter. Option (b) (keep it, document it
  as unauthenticated) and option (c) (count idle-time discards nowhere) are both rejected.
- **2026-09-06 "correction to the claimed-src entry above: the counting requirement is
  FR-011/FR-011a, not AC6"** — its correction stands and is what the amended `spec.md` text
  rests on; AC6 is not cited.
- **2026-09-07 "a CRC-corrupt frame arriving with no transaction open moves no counter at
  all"** — **Ruled: count it at bus level.** A CRC-failed frame outside any open attempt's
  window increments the same counter. `crc_failures` stays per node.

**What landed (#144):** `BusStats` gains `uint32_t discards`; `Master::drain_wire()` charges
`stats_[dst_]` only while that address's own transaction is `awaiting`, and everything else to
`bus_stats_.discards`; `spec.md` FR-011a's per-bus list gains "frames discarded with no
attributable address"; `data-model.md` §8 and `contracts/link-cpp.md` carry the field and the
split. `AddrStats::discards` now means "a **decoded** frame discarded during that address's
own transaction" and nothing else.

**The split's criterion, corrected (red team @25545f5 finding 1).** An earlier revision of
this entry, and the three documents above, said `AddrStats::discards` counts frames
"discarded while that address's own transaction is awaiting a response", and justified the
bus counter with "a discard outside any open response window has no address the engine may
charge". Neither survives the `awaiting`-but-out-of-window state, which this feature's own
suite proves reachable: there a CRC-failed frame goes to `bus_stats().discards` while a
decoded one is charged to `stats(dst).discards`. What decides it is whether the frame
DECODED — a decoded frame arrives during a transaction this host itself opened, so there is
an address it may charge; a corrupt frame decodes to nothing and can be attributed only by
its window, inside which it is `crc_failures` and never `discards`. **Demonstrated by**
`tests/unit/test_link_master.cpp` "while dst's transaction is awaiting but the frame opened
outside its window, a DECODED discard is charged to dst and a CRC-failed one goes to the
bus". The engine's behaviour is unchanged by the correction; only the statements about it
are. *(Corrected in place, not superseded: the text amended is this entry as added by #144's
own unmerged commit `722e859`/`25545f5`, part of the pull request under review rather than
recorded history on `main`. No pre-existing entry is edited.)*

**Claim labels (rule 11).** "No address is charged for a frame merely because that frame
claimed its address" is **proved by construction** of `drain_wire()`'s if/else: the only
`AddrStats` write on the discard path is to `dst_`, an address this engine itself addressed;
the wire-derived `f.src` indexes no table. **Demonstrated by**
`tests/unit/test_link_master.cpp` "an idle-time discard claiming an in-range source …", "… a
source well past kAddrCount …" (under ASan), "a frame discarded while dst's own transaction is
awaiting …" and "a CRC-corrupt frame arriving with no transaction open …". The **wider**
property "no address is charged for a frame it did not send" is **false and not claimed** (an
earlier revision of this entry, of the `link/master.cpp` comment and of a test name asserted
it; red team @722e859 finding 1): while `dst_`'s transaction is awaiting, a discarded frame is
charged to `dst_` whoever actually sent it, so a third station's frame under its own `src`
lands on the polled node. That attribution predates #144, the ruling above leaves it alone,
and it is **demonstrated by** the new case "inside dst's window, a THIRD station's frame is
charged to dst …". Whether an innocent polled node should carry it is a separate question,
open only once something consumes the counter. That no *other* code path writes
`AddrStats::discards` is a **control** — the current contents of `link/` — not a guarantee. That nothing yet *reads* `BusStats::discards` is also a
control: the counter is diagnostic today, and feeding it into trunk §7 SUSPECT/OFFLINE
accounting remains a separate, ruling-bearing change (the claimed-src entry's own note).

**Supersedes:** none. **Amends:** none — it records a ruling on the entries named.

---

## 2026-09-13 — structural Deframer discards are still invisible above the engine; #144's bus counter does not cover them

**Context:** #144 (ruling above) closes FR-011's counting gap for the two discard classes
`Master` itself decides: a decoded frame that fails the acceptance screen with no transaction
awaiting a response, and a CRC-failed frame outside any awaiting transaction's window. It does **not** cover the
Deframer's *structural* discards — `Discard::BadLength`, `BadEscape`, `TooLong`,
`ReservedAddress` (`link/frame.cpp`). Those reach `drain_wire()` as `feed()` returning false
with no `BadCrc` delta, take the `if (!delivered) continue` path, and are counted only in
`DeframerStats`, which `Master` does not expose — so a rig emitting structurally malformed
frames between transactions still reads zero on every counter the layer above can see. Pinned,
not asserted as desired, by `tests/unit/test_link_master.cpp` "a structurally-discarded frame
updates last_activity …", which now checks `bus_stats().discards == 0` alongside its existing
`stats(ADDR_host).discards == 0`.

**Why it may matter:** the 2026-09-07 entry's own argument for counting CRC corruption applies
unchanged to a garbled length or a dangling escape — "a marginal transceiver, a babbling
station whose bytes happen to form a bad frame" produces both, and trunk §4 makes discards the
bus's own health signal. The asymmetry is an artefact of how `Master` observes the Deframer (it
samples the `BadCrc` cell specifically), not a considered distinction.

**Options:** (a) count every Deframer discard the drain observes at bus level, by comparing the
*total* of `DeframerStats::discarded[]` across a `feed()` rather than the `BadCrc` cell alone —
smallest change, keeps the counter's meaning "a frame-level discard with no attributable
address"; (b) expose `DeframerStats` through `Master` as its own accessor, leaving `BusStats`
to frame-level decisions — more observable, a contract addition, and two counters a caller must
add up; (c) leave it: structural garbage is arguably not "a frame" in FR-011's sense, which
enumerates frames that decode but are not the expected response.

**Recommendation:** (a), as a separate change, because it alters what `bus_stats().discards`
counts after this repo has begun asserting on it, and because "is a structurally malformed
burst one discard or several?" (the Deframer can count several across one byte run) needs the
same human eye as the entry above did. Nothing speculative implemented in #144.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none.

---

## 2026-09-13 — #463: a comment-only review-fix run is escalated, and the fixer may correct the PR description

**Context:** PR #452 (`task/148`, T0) stalled for 40 minutes on 2026-09-13 and was merged by hand. Its round-2 review had one blocking finding, `[LOW]`, entirely in the PR description. The fixer confirmed it, could not act on it (`gh pr edit` was outside `review-fix.yml`'s allow-list, and that file is outside its bounds), and commented asking for a human. Under #361's detector that comment is production, so the attempt stood and nothing escalated; no new head meant no new review; `agent-merge` reported "review reported findings" every 20 minutes. Every other terminal state in the loop applies `needs-human`; this one only said so in prose.

**Two changes:**
- `tools/ci/agent-noop.js` reports `only_comment` on the fix path (the fixer's marker comment with an unchanged head), and `finalize` then applies `needs-human` with a comment saying the fixer answered without a commit. The attempt stays spent — it produced — and the job does not fail, because the fixer did what its prompt says. Pinned by `agent_noop_harness.js` and `test_rebuttal_only_fix_run_is_escalated_and_the_fixer_may_edit_the_body`.
- `review-fix.yml`'s two Claude steps gain the exact command `Bash(gh pr edit <this PR> --body-file /tmp/pr-body.md)` — no wildcard — and `review-fix.md` dictates it and limits its use to correcting the description for a body-only finding, never title, base or labels. The round-budget ruling (2026-09-07) makes a false PR-body claim blocking at every round; without this grant the fixer is the one agent that cannot address the one class of finding that always blocks, so any body nit on the autonomous path becomes a human merge.

**What this does not do:** it does not judge the rebuttal. A comment-only run is escalated whether the fixer was right or wrong; the human rules. `gh pr edit` can also change title, base and labels; the allow-list permits one exact command, so for the verb the restriction is mechanical, and the wiring test checks eleven other forms against the allow-list's own prefix semantics. What no allow-list bounds is the *content* of the new body: the closing references are guarded by the gate/detect comparison below, and everything else is the reviewers' to judge at the next head. The approval path (`gh pr review`, `gh pr merge`, `gh api`) stays ungranted, pinned by the same test.

**Corrected after adversarial round 1 (@`ce5ccb1`).** Five findings between the review and the red team, all correct, two of them regressions this change introduced:
- *The grant was a prefix glob over a verb that is not body-only.* `Bash(gh pr edit*)` permitted `--remove-label needs-human`, `--add-label risk:t0`, `--remove-label review-fix-<n>` and `--base` — the label surface `agent-merge` and the attempt budget read, so the fixer could clear the very escalation this entry adds. Round 1's answer, `Bash(gh pr edit <this PR> --body-file*)`, was **not a fix**: the trailing `*` spans the rest of the command line, so every one of those flags was still permitted written *after* `--body-file` (round 2, both reviewers). An earlier revision of this bullet said it was corrected; it was reordered. The grant is now the exact command the prompt dictates, `Bash(gh pr edit <this PR> --body-file /tmp/pr-body.md)`, with no wildcard, and the wiring test checks eleven forms — flags before and after the file, another file, another PR, a `;` chain — with the allow-list's own prefix semantics.
- *The comment-only branch swallowed `is_error`.* It ran before the produced-then-errored branch and never consulted `noop`, so an errored or cancelled run whose only output was a comment exited green with a comment calling the crash a considered answer. It now requires `noop == false`; an errored one fails loudly as before.
- *`finalize` had no case for the string `'false'`* the workflow sends on every ordinary run, and the workflow's three-line guard was pinned as a literal, not a condition. `finalize` now mirrors the guard explicitly, cases pass `'false'`, and the guard is executed under node for all four shapes.
- *The body grant reached the `Closes`/`Fixes`/`Resolves` references* (round 2). `agent-merge` closes, and the exhaustion path releases, every issue the body names, and the fixer could now rewrite that text. The gate snapshots the set before the run (`none` when empty), `detect` compares it to the body afterwards, and a change is escalated with the before/now sets, the attempt kept spent, and the job failed. The prompt forbids touching them; the comparison is what enforces it.
- *The `PARTIAL` clause of `finalize`'s early return was unpinned* (round 2): dropping it restored #361's AC1 regression with the suite green. Pinned.
- *The reference guard compared only `KEYWORD #n`* (round 3): GitHub also closes on `GH-n`, `owner/repo#n` and the issue URL, so a reference added in those forms escaped; and the gate and `detect` carried two private copies of the regex, which could drift into a spurious failing escalation on every run. `closingRefs` in `tools/ci/agent-noop.js` is now the one implementation for every form, the gate loads it from its default-branch checkout, and the gate harness asserts the exported value. `agent-merge.yml`'s own release regex still reads only `#n` — pre-existing, filed as a follow-up, not changed here.
- *The reference guard canonicalised, and ignored markup* (round 4): folding `o/r#465` to `465` hid a rewrite into a form `agent-merge`'s own `#n`-only parser does not read, so a closed issue would have kept `in-progress`; and a reference moved into a code block or an HTML comment, which GitHub does not honour, read as unchanged. References are now compared as spelled, code and comments are stripped first, linked and autolinked URLs count, and a cross-repo form counts only under this repo's owner. `closingIssues` gives the release paths their numbers. The header comment now claims the spellings it covers, not GitHub's parser.
- *Round 5:* comparing the reference token alone still folded `Closes:#n`, `**Closes** #n` and `Closes [#n](url)` into `#n`, while `agent-merge`'s parser reads only `KEYWORD<space>#n`. Each element is now the whole spelling — keyword, separator and token, whitespace collapsed — so any re-spelling is a change; a line wrap is not.
- *Round 5, red team:* replacing stripped markup with a space let `Closes` bind to a `#n` across a code span, a comment or a fence — a reference that existed only because the markup was removed; a sentinel now breaks the binding. `~~~` fences, longer backtick fences and indented code are code too. A markdown link's target is part of the spelling, and the release path trusts it only when it is this repo's issue with the same number as the display text. Round 4's owner filter on `owner/repo#n` was a blind spot the URL form did not share and is reversed: cross-owner references count, and `fixes core/scheduler#3` in prose is a documented false positive in the loud direction.
- *Round 6, red team:* the guard modelled GitHub's parser, but the thing it protects — `agent-merge`'s release/close path and this workflow's exhaustion release — regexes the raw body with no stripping, so a reference added inside a fence, a code span, an HTML comment or a nested list item changed what the merge automation acts on while the guard said "unchanged"; and the round-5 indented-code strip treated every 4-space line as code, which CommonMark does not. The guard now compares two views, what `agent-merge` reads and what GitHub honours, and a change in either escalates; the release path reads the raw body like `agent-merge`; indented lines are code only after a blank line and outside a list; a missing snapshot fails closed.
- *Round 7, red team:* the round-6 strip stripped only the first line of an indented code block. The block is now stripped whole; a fence's end and a thematic break end a paragraph. The same pass asked whether any CI job executes the JavaScript harnesses: it does — `tools/refimpl/test_agent_noop.py` and `test_workflow_scripts.py` run them under node from the `refimpl` stage of `pipeline.sh`, which the `native` job runs on every PR, with a named skip if node were absent.
- *Round 8, red team:* three spellings of code the GitHub view did not strip — multi-backtick code spans, a fence at a list item's content column, an unterminated HTML comment — let a reference leave GitHub's honoured set with both views unchanged; on a hand merge, where `agent-merge` never runs, GitHub's auto-close is the only thing that closes the issue. The strip now follows CommonMark for code spans (6.1), fences (4.5) and HTML comments (4.6). What this establishes, labelled: a control over the spellings the stripper knows, checked against the cases named; GitHub's parser remains the authority.
- *Round 9: the GitHub-renderer view is withdrawn.* Rounds 4-9 tried to model what GitHub's renderer honours with a hand-written stripper; each round found another CommonMark spelling it did not know, and the stripper itself opened holes. A partial markdown parser is a control that cannot be labelled honestly (rule 11). The guard now compares what the merge automation *reads* — the raw body's references, as spelled — and nothing else; that is proved by the shared function and pinned by the harness. **Residual, stated:** on a hand merge (T3), where `agent-merge` never runs, closure depends on GitHub's auto-close, and a fixer that wraps a live reference in code leaves that issue open — visible in the issue, recoverable by a human, forbidden by the prompt. Removing it is a small separate change: close and release the raw-referenced issues on *any* merged PR, so closure never depends on the renderer (filed as a follow-up issue).
- *Round 10, red team:* the guard's own `KEYWORD #n` parser was narrower than `agent-merge`'s (a trailing-character restriction, a two-character emphasis cap), so `fixes #131-followup` was live for the merge automation and invisible to the guard. Widened, and the property that matters — the guard reads at least what `agent-merge` reads — is now pinned against `agent-merge.yml`'s own literal regex over a corpus of awkward bodies (`test_reference_guard_reads_at_least_what_agent_merge_reads`), so the two parsers cannot drift apart in the silent direction unnoticed. The shim for an older snapshot format is gone; an unrecognised format fails closed.
- *Round 11, red team:* a lookbehind still hid `a**closes #131` from the guard while `agent-merge`'s word boundary matched it. Rather than another regex repair, the guard now carries `agent-merge`'s regex verbatim as a second reader (the wiring test pins the two literals equal), so the superset holds by construction; and the exhaustion release uses that reader alone, so it never writes a label for a form `agent-merge` would not close.
- *Round 12:* round 11's union deduped `agent-merge`'s matches against the wider reader by text suffix, so `_closes #131_` (wider-reader only) swallowed a distinct `a**closes #131**` elsewhere that `agent-merge` acts on; and the superset test had drifted onto the release path, which by then *was* `agent-merge`'s regex — a tautology. `agent-merge`'s matches now carry their own `merge:` namespace and are dropped only when they lie inside a wider-reader match ending on the same token; the test reads the guard. The exhaustion release again releases every same-repo issue the body claims in a spelling GitHub honours (round 11 had narrowed it and left claimed issues' `in-progress` stale): a claim is a claim in any spelling.
- *Round 13, red team:* the compared set was joined and re-split on `,`, and a markdown-link target may contain one, so a shredded element could stand in for a separate reference. Commas inside an element are percent-encoded (`%` first). Recorded, budget-moved: the reference regex backtracks quadratically on a 65 KB body (~9 s per parse) — bounded by GitHub's body limit, a cost rather than a hole, a follow-up.
- *A body-only correction could not succeed autonomously* — a body edit does not move the head, so the run the grant enables was the run the escalation catches. The prompt now has the fixer push an empty commit after correcting the body, so the reviewers re-read it and the run counts as production. Whether a reviewer then passes it is the reviewer's call, as before.

**Ruling:** PENDING — human. Recommended: adopt both. The allow-list widening is a workflow edit (T3); the maintainer's merge of the PR carrying this entry is the ruling.

**Supersedes:** none. **Amends:** `.github/workflows/review-fix.yml`; `.github/agent-prompts/review-fix.md`; `tools/ci/agent-noop.js`.

---

## 2026-09-13 — F4's two deferred values: ruled, then withdrawn the same day — there is no automatic return from the fallback rate; the fallback rate is a bring-up rate

**Context:** the F4 ruling (2026-09-06) made the bit rate a property of the trunk and said the host, while at the fallback rate, "re-probes the reference rate on a fixed cadence" and "returns to it as soon as a quorum of enrolled nodes answers there". Neither value existed anywhere in the repo, golden rule 4 forbids an inline timing constant, and #59 (T041) and #60 (T042) stopped on it. The maintainer ruled both values in session on 2026-09-13 (`T_rate_reprobe_ms = 1000`, one node per probe; a strict majority of live nodes) and they were carried into the YAML and the documents at `b85171d`.

**Why they are withdrawn.** The round-1 red team on PR #472 read the amendment against trunk §2: a node's rate is set by *strap or configuration*, and no artefact in this repo specifies auto-baud, rate negotiation or a host-side way to change a node's rate. A node running at the fallback rate therefore hears a reference-rate probe as line noise and can never answer it; the return quorum is unreachable by construction, and the host would burn a poll slot every second probing a rate nobody listens at. The same pass showed the strict-majority quorum let one healthy node hold a two-node trunk at the fallback rate, and that the "seen within one health epoch" justification was true only for a single node. All correct. Rather than specify a node mechanism the hardware does not have, the maintainer withdrew the automatic return.

**Ruling:** human, 2026-09-13 (in session; recorded by the maintainer's comments on #59 the same day, and ratified by the merge of the PR carrying this entry). **No automatic return.** F4's core stands: the host *prefers* the reference rate — while BUS_FAULT is declared, a valid answer at the reference rate clears the fault at the reference rate at once, and a valid answer at the fallback rate clears it at the fallback rate only after one reference-rate probe of every enrolled address (exactly |enrolled| probes, SUSPECT and OFFLINE alike, by `next_probe()` without alternating) has drawn no answer, so a single node strapped at the fallback rate does not pin a reference-rate rig *while any reference-rate node answers within that pass*. This is a control, not a guarantee (CLAUDE.md rule 11): the pass is |enrolled| probes, each issued at the reference rate one per superframe, at most 15 × T_poll = 30 ms whichever rate was in use before the fault (a superframe stretches only for the rate of the transaction it issues), and the fault was declared because every enrolled node was silent — a trunk-wide outage that outlasts the pass (a re-plugged cable, a brownout, a simultaneous reset) draws nothing, and the trunk then stays at the fallback rate until a human acts. That is the accepted cost of no automatic return, not a property the rule provides. While the fault is declared the alternating probes also reach SUSPECT addresses, not only OFFLINE and UNENROLLED ones (data-model §6 amended). Once the fault is cleared, the rate in use stands until the layer above or a human changes it: the fallback rate is a **bring-up** rate, and "restoring the reference rate later is an L4/human action" (the 2026-08-29 clarification) is reaffirmed. The 2026-09-06 F4 clauses "re-probes on a fixed cadence" and "returns when a quorum answers" are withdrawn; no `T_rate_reprobe_ms`, no `rate_return_quorum_pct`, no per-node `ref_ok`.

**Refined after the round-4 red team on #472 (same day).** Enrolling the fallback answerer at once starved it: with one `bit_rate` field, its status polls during the reference pass went out at the reference rate it cannot hear, it fell to SUSPECT within the pass, and the recovery at the fallback rate was re-declared as a fault in the same evaluation — an oscillation that never settled. So: no status polls are sent while a fault is declared (`poll_due()` false for every address); the fallback answerer's enrolment is deferred until the fault clears at the fallback rate and applied before the declare rule is re-evaluated; the clear at the fallback rate is conditioned on a recorded answerer, not on `ref_pass_left == 0` alone. The pass is single-shot by this ruling — with no automatic return, a live reference-rate node that misses its one probe (three attempts, trunk §7) leaves the trunk at the fallback rate until a human acts; that is the accepted cost of not specifying a node-side mechanism, stated here rather than left silent. T041 and T042 in `tasks.md` carried the withdrawn clear-and-pin assertions and are amended in place.

**Refined after the round-8 red team on #472:** `ref_pass_left` counts outcomes, not probes issued (a tick between the last probe and its result must not fire the clear); the pass-state reset happens after the deferred enrolment is applied; `quickstart.md` §6, a fifth artefact stating clear-and-pin, is amended; and F4's own sentence "`T_poll` and the §6 budget derive from the rate in use" is carried into trunk §7 and data-model §7 as a scaled superframe at the fallback rate, since §6's 2 ms schedule cannot run at 115.2 kbit/s. Recorded, not ruled: on a clear, every address frozen by "no status polls during a fault" is due at once — up to 15 status polls in one superframe, 3 × T_poll at the reference rate; trunk §6's carry-over rule absorbs it, and staggering `last_poll` on the clear would avoid it — a scheduler (F3) choice.

**Refined after the round-9 red team on #472:** `ref_pass_left` is decremented only by pass-probe outcomes — which, under F3 obligation 1 (probes the only traffic during a fault — an assumption of this rule, round 12), are the only outcomes there are; and the rate-scaling of the superframe is keyed to the rate a transaction is *issued* at, since `bit_rate` is assigned only by a clear and every fault-time fallback probe is issued at a rate other than `bit_rate`.

**Refined after the round-10 red team and review on #472:** rounds 9 and 10 specified a matcher for outcomes arriving out of order (`pass_addr`, then `outstanding` and a "nothing to issue" probe). Trunk §3 forbids the premise: the trunk is a strict master poll with one transaction at a time, so the fallback answer that starts a pass is the outcome of the only transaction there was, and every outcome during the pass is the pass probe's. That machinery is withdrawn. Round 11 then showed trunk §3 alone was not enough either: `on_result` reports every transaction, and a demand-slot outcome landing mid-pass would have ended the pass early — so FR-026 now requires that probes be the only traffic while a fault is declared. Suspending demand traffic is the scheduler's (F3's) to do, not this feature's — round 12 — so it is recorded as an obligation on F3 in the link contract's "What F3/F4 need" note and **assumed** here (rule 11), with a second obligation beside it: `next_probe()` is called once per probe issued. This layer's own control: the pass counts only the first outcome for `pass_addr`, the address of the pass probe in flight, which clears it; while an outcome is outstanding `next_probe()` re-yields that address and advances nothing, so a scheduler that mis-calls it still completes the pass (round 13: deleting that re-yield had made the mis-call a deadlock). What the control cannot do is told apart at this interface — a non-probe outcome for the just-probed address arriving before the probe's own — does not arise under obligation 1, which the rule assumes. Every pass probe is issued at the reference rate and a superframe stretches only for the rate of the transaction it issues, so the pass bound is 30 ms whichever rate was in use before the fault (round 12 settled the keying that rounds 10 and 11 had each stated differently).

**Open, recorded with a recommendation rather than ruled here:** a rig strapped entirely at the fallback rate with no node ever enrolled never declares BUS_FAULT (`|enrolled| = 0`), so the alternating probes never start and the host, probing at the reference rate, never discovers it — "bring-up rate" is not delivered by the health machinery alone (round-5 review on #472). Recommended: bring-up at the fallback rate is an L4/human action through `Master::set_bit_rate` (contracts/link-cpp.md), the same path that restores the reference rate; if instead the enrolment rotation should alternate rates for never-answered addresses, that is a separate ruling with a cost in discovery time. **Ruling on this point:** PENDING — human.

**Recorded as future options, not requirements** (each would need its own ruling and a node-side specification): a host-commanded rate switch as a new L3 opcode, where a node acknowledges at the old rate before switching — deterministic, makes a return quorum meaningful, but a protocol change (YAML opcode, codec, vectors, idempotency argument, trunk §2); or dual-rate listening in nodes (auto-baud on a break or preamble), which keeps the host simple and pushes complexity into every node's UART handling. Either would reopen this entry.

**Where it lands** (seven artefacts, each with a dated 2026-09-13 marker): `docs/trunk-link-layer.md` §7; `specs/002-trunk-link-layer/data-model.md` §6 (`next_probe()` during a fault and during the pass; `poll_due()` false while faulted) and §7 (`BusState` gains three fields — `fallback_answerer`, the address to enrol on the clear; `ref_pass_left`; `pass_addr`, the pass probe in flight — and the clear rule as above; implemented by T043); `spec.md` FR-026 (rewritten as one rule), the 2026-08-29 clarification and US5 acceptance scenario 3; `contracts/link-cpp.md` `bit_rate()`, `poll_due()`, `next_probe()`, `on_result()`, the health Rules and the two F3 obligations in "What F3/F4 need"; `tasks.md` (US5 goal, T041, T042, T043); `research.md`; `quickstart.md` §6 — the last three stated the superseded clear-and-pin rule. `protocol/omgp-protocol.yaml` is unchanged at this head (the two keys were added at `b85171d` and removed again). The remainder of #155 (F1, F2(b), F3) is untouched here.

**Supersedes:** the "re-probes on a fixed cadence … returns when a quorum answers" clauses of the 2026-09-06 F4 entry, which keeps its history; and this entry's own first revision at `b85171d`. **Amends:** the seven artefacts named above, each with a dated marker.

---

## 2026-09-13 — `contracts/mock-wire.md:16`'s "(usually a real `Responder`)" still names a type that cannot occupy the seat #147 built

**Context:** #147 retired item (1) of the 2026-09-01 entry above by implementing the
literal reading of `contracts/mock-wire.md:16`: `MockWire::set_handler(node, handler)`
seats an `omgp::link::RequestHandler&` per trunk address, and `Kind::Respond` — plus the
`CrcError`/`Duplicate` rows' "the real response" — now answers from it. The interim echo
survives only where no handler is registered for the addressed `dst`, so no existing
script changes meaning and `tests/unit/test_link_master.cpp`'s response-length timing
assertions are untouched. That much is settled by the issue, which a human released.

What is not settled is the row's parenthetical. `contracts/mock-wire.md:16` reads "the
node's `RequestHandler` (usually a real `Responder`) answers", and the 2026-09-03 ruling
above phrased the same expectation as "T034 already plans to replace the mock's per-node
handling with a real `Responder`". But an `omgp::link::Responder` is **not** a
`RequestHandler`: `link/responder.hpp:40` shows it *takes* one by reference, alongside a
`ByteWire`, a `Clock` and an address. A `Responder` therefore cannot be passed to
`set_handler()`, and the two readings cannot both be satisfied by one API — seating a real
`Responder` would mean `MockWire` driving a sub-`ByteWire` per node plus turnaround
polling, so that the replay buffer is what answers. #147 out-of-scoped that larger reading
explicitly (F4/T034 territory) and forbade amending the contract, directing any residual
wording problem here instead.

The gap is not academic: SC-004's whole point is that a replay buffer must be shown never
to re-invoke the handler, and a seated `RequestHandler` cannot demonstrate that on its own
— `tests/unit/test_link_loop.cpp` still bridges `MockWire` by hand for exactly this reason
(2026-09-06 entry "T034's SC-004 loop bridges MockWire by hand"). What #147 delivers is
the seat #57 (T039) and #60 (T042) need; what it does not deliver is a node whose answer
comes from a real engine.

**Recommendation:** amend `contracts/mock-wire.md:16` to drop "(usually a real
`Responder`)" and say instead that the node's `RequestHandler` answers, with a real
`Responder` driven over a virtual wire being F4's job rather than the mock's — a
documentation change only, matching what is now implemented. If instead the
`Responder`-level reading is wanted from `MockWire`, it should be a new, separately
released story (the enricher's judgement call (1) on #147, flagged for veto and not
vetoed), because it is a different feature and not a correction to this one.

**Ruling:** pending — human. `contracts/mock-wire.md` is a Spec Kit contract and a T3
artefact (2026-09-03 entry "specs/**/contracts/ are T3 artefacts"), so an agent does not
edit it; nothing in the tree depends on the parenthetical's resolution today.

**Supersedes:** item (1) of the 2026-09-01 entry "MockWire (T010) design choices:
Respond's answer, wildcard-script ordering, and deferred-REQUIRE capacity checks" — the
interim echo is no longer the answer for a node with a handler registered, and covers only
the no-handler fallback. Items (2) (own-script → wildcard → default ordering) and (3)
(deferred `fault_` capacity checks) are untouched and stand as ruled.

---

## 2026-09-14 — after #372, the Responder's late-path cap can still fire into a frame it HAS read: the residual, its exact bound, and why it is not the collision the ruling closed

**Context:** the maintainer ruling of 2026-09-11 (the "Maintainer rulings on the pending
entries" entry, item 5) preserves "the engine never keys down onto a bus it has not read, nor
over another station's arriving frame", and #372 implements the first half: `poll()` drains
`ByteWire` to the end of its queue on every path, holds `kHeldRequests` requests decoded
during a late wait and discards-and-counts the rest, so `last_activity_us_` is always a
complete reading. The reproduced blind collision (red team @`6440074` finding 1: transmit at
`2661` inside a third station's frame at `[2631, 2721)`) is closed and pinned by
`tests/unit/test_link_responder.cpp` "the hold filling during a late wait does not blind the
engine …" — the answer now goes out at `1341`.

**The residual, stated so the ruling's property is not read as fully delivered.** The late path
still transmits at `min(last_activity + T_gap, defer_origin + max_frame + T_gap)`. The second
term is a cap, and `link/responder.cpp` records why Master's justification for it does not
carry across: Master argues that any frame beginning after `defer_origin + T_gap` is a trunk §3
violator, but on the late path the host has already timed this node out after `T_resp` and may
legitimately open a new transaction one `T_gap` after the bus goes idle. Such a frame can begin
inside the wait and still be running when the cap expires, and the engine then keys down over
it — over a frame it HAS read, which is the difference from @`6440074`.

**The bound, by construction** (CLAUDE.md rule 11: this is a structural argument, not a test —
no case in the suite demonstrates it, and none is added, because pinning a defect's timing as
an expectation would make it harder to fix): reachable only for a frame that begins strictly
after `defer_origin + T_gap` and is still transmitting at `defer_origin + max_frame + T_gap`,
i.e. only when the bus was busy **as sampled at every poll instant** from `defer_origin` up to
that frame's start. The engine sees the bus only where it samples it — `ByteWire`
(`link/byte_wire.hpp`) offers `receive()` alone, and the gap is judged from
`last_activity_us_`, the end of the last byte drained (`link/responder.cpp`) — so an idle
window that contains no poll is invisible to it and does not release the wait.
`max_frame` is one worst-case stuffed frame (142 byte times), so the overlap cannot exceed one
frame's duration, and it is zero whenever a **poll** lands `T_gap` or more after the end of the
last byte the engine has read — **not** merely whenever the bus goes idle for `T_gap`, which at
a poll cadence coarser than `T_gap` it may do entirely between two polls. Review @`948cdf0`
finding 1 states the counter-example (`T_gap` 50 µs, 10 µs/byte, 1 ms polls, this suite's
cadence): traffic from `defer_origin` for 100 µs, then 300 µs — six `T_gap`s — of idle spanning
no poll instant, then back-to-back frames from `+400 µs` still running past the cap; the poll
after the cap finds `want = cap <= now` and keys down into the frame in flight, with the bus
having been genuinely idle for six `T_gap`s during the wait. Corner (a) below must be judged
against that reachability, not against the narrower "continuously busy" reading.
Removing the cap entirely is not available: FR-014's "MUST still transmit" then loses to
a babbling station, which is exactly what the cap was added for (`link/master.cpp`, and this
suite's "the wait for an idle bus is bounded …").

**Recommendation:** rule it with the still-open 2026-09-06 entry "the held-request queue is
unbounded and uncounted; FR-014 and FR-017 conflict on a stale queued request", which is the
same conflict at a different point — whether a node's late answer may go out over a bus that is
legitimately busy, or must wait indefinitely. Two candidate corners, both cheap to build: (a)
keep the cap and accept the overlap as a bounded, documented risk (`docs/THREAT-MODEL.md`), on
the ground that the host has already timed this node out and will retry (trunk §7); or (b) let
the cap release the *wait* but still require `T_gap` of idle before keying down, i.e. abandon
the late response after the cap when the bus never grants a gap, counting the abandonment in
`stats()` — which respects FR-017 and trunk §3 absolutely, at the cost of FR-014's "MUST still
transmit" in exactly the babble case. (b) inverts the 2026-09-11 precedence between those two
clauses, so it is a maintainer's call, not an implementation detail.

**Ruling:** PENDING — human. **Amends:** none — the 2026-09-11 ruling stands as made; this
records what its implementation does and does not establish. **Supersedes:** none.

---

## 2026-09-14 — item 5 of the 2026-09-11 rulings also discards a trunk §7 retry, against FR-015 and FR-016, which item 5 did not amend

**Context:** item 5 of the 2026-09-11 "Maintainer rulings on the pending entries" entry rules
that "a completed request beyond `kHeldRequests` is discarded and counted in `stats()`", and its
own **Correction** states which clauses it is trading against: *"FR-015/016 are the
replay-buffer requirements … The clause in tension is FR-014's 'at once' together with
data-model §5's 'nothing is dropped'."* FR-014 (`specs/002-trunk-link-layer/spec.md:402-409`)
and data-model §5 (`data-model.md:161`) accordingly carry item 5's ruling marker; **neither
FR-015 nor FR-016 carries one.**

**Precisely, because the near-miss is easy to act on wrongly** (review @`dcde3a2`): FR-015
*does* carry a 2026-09-11 maintainer-ruling marker (`spec.md:416-423`), but it is **item 7's**
— the replay-request-byte-matching amendment from the 2026-09-07 "replay entry has no age
bound" entry, implementation #373. That marker qualifies *which retries match the buffer*; it
does not reach what happens to a matching retry that is discarded before the replay test is
ever applied, which is this entry's subject. FR-016 carries no 2026-09-11 marker at all. So
the clause this entry is about is unamended in both requirements, and a maintainer must add
item 5's marker **beside** item 7's on FR-015, never over it.

That correction is no longer complete for the engine the ruling produced. `hold_or_discard()`
(`link/responder.cpp`) takes its discard branch for **any** `acceptable()` frame once
`held_count_ == kHeldRequests`, and `acceptable()` screens `dst`, the response bit, `src !=
my_addr_` and trunk §5's address range — **never `f.retry`**. A trunk §7 retry is `acceptable()`
like any other request, so a retry that completes third inside one late wait is counted in
`stats().discards` and receives neither the buffered frame (FR-015: "MUST retransmit the
buffered frame unchanged") nor a fresh answer (FR-016: "MUST be treated as new"). The host sees
a second `T_resp` timeout and, per trunk §7, a consecutive failure against this node.

**Demonstrated, not argued** (CLAUDE.md rule 11): `tests/unit/test_link_responder.cpp` "a trunk
§7 retry completing when the hold is already full is discarded and counted, NOT replayed" runs
the same script twice, differing only in how many requests sit between the retry and the hold.
With the hold full: 4 offered, 3 answered, `replays_served == 0`, `discards == 1`, and exactly
one answer carries the retried sequence — the retry's own answer never goes out. One filler
short of the bound: the retry is held and answered. So what loses it is the hold bound, not the
retry bit. Reachability is ordinary, not adversarial: this suite's amended cases reach the bound
at 2 ms poll cadence (4 of 8 answered) and in the burst case (3 of 16), and nothing makes a
retry rarer than a new request.

**The divergence is not only against the requirements — it is against an authoritative
document, flagged here rather than chosen silently (CLAUDE.md: "the documents win; flag the
conflict").** `docs/trunk-link-layer.md` §7 states the same rule as FR-015, unconditionally and
without a ruling marker: *"A node receiving a retry of a sequence it already answered re-sends
its previous response (single-frame replay buffer per node)."* Adopting the recommendation
below without amending §7 too would leave the trunk spec contradicting the engine — the
divergence surviving its own ruling. `docs/trunk-link-layer.md` is a human-ruling artefact an
agent does not edit (OPERATING-POLICY §2), so the amendment is proposed here, not made.

**Recommendation:** **amend FR-015, FR-016 and `docs/trunk-link-layer.md` §7 to carry item 5's
2026-09-11 ruling marker, the one FR-014 and data-model §5 already carry** — on FR-015 that is
an *addition* alongside the item 7 (#373) marker already there, not a replacement for it, and
FR-016 and §7 carry no 2026-09-11 marker to start from (§7 because it is the
authoritative document behind FR-015 and says the same thing; a marker on the requirements
alone would leave the conflict in place), i.e. accept the discard for a retry on the ground that
a retry *is* a request and the ruled property ("the engine never keys down onto a bus it has not
read") is indifferent to the retry bit; the host's own trunk §7 retry budget is the recovery
path, and exempting retries would reintroduce exactly the unbounded, uncounted hold the ruling
removed. Two alternatives, both more expensive and neither recommended:
(a) **serve a retry from the discard branch** — replay `buffer_` when `f.retry && buffer_.valid
&& f.seq == buffer_.seq && f.src == buffer_.peer`, instead of discarding. Cheap in code but it
transmits inside another station's traffic during a late wait, which is the collision the
2026-09-11 ruling exists to close; it also reorders a retry ahead of held requests.
(b) **reserve a hold slot for retries** — raises `kHeldRequests` and re-opens the
`(head ± count) % kHeldRequests` equivalence the depth-2 ring depends on
(`link/responder.cpp`), for a guarantee that still fails on the second retry.

Whichever is ruled, the divergence must stop being invisible: until then `link/responder.cpp`
states it at both the `poll()` comment and the discard branch, and the case above pins it.

**Ruling:** PENDING — human. **Amends:** the 2026-09-11 rulings entry, item 5 — specifically
its **Correction**, which names FR-014 and data-model §5 as the only clauses in tension.
**Supersedes:** none.

---

## 2026-09-14 — T_gap tie-break: ruled, the node yields

**Context:** the 2026-09-11 entry "T_gap tie-break: which station yields when the host's gap and a node's expire together?" recorded the conservative reading (the node yields) as PENDING — human; trunk §3's amended gap bullet carried it marked as "the conservative reading rather than an explicit ruling".

**Ruling:** human, 2026-09-14 (in session with Claude Code; ratified by the merge of the PR carrying this entry). **The node yields.** The host is the sole initiator on a bus with no arbitration, no CSMA and no token (trunk §3), so where both gaps expire at the same instant the node waits and the host transmits. Alternatives considered and not taken: the host yielding (would make the node's late transmission a second initiator), and a fixed node back-off after `T_gap` (a new timing symbol for a case the yield rule already settles). trunk §3's bullet now cites this ruling; #374 stands as filed.

**Refined after the round-1 red team on #523:** the ruling was ahead of the engines. Both key down at exactly `last activity + T_gap` — the host at `max(deadline, last_activity + T_gap)`, the node at `last_activity + T_gap` — and the existing `[timing:T_gap]` cases in `test_link_master` and `test_link_responder` pin those identical instants (demonstrated by the red team on the pristine tree). A node cannot see the host's pending gap, so "yield" is implementable only as a node-side margin: earliest transmission strictly after the gap. That obligation is filed as #527 (tests first; the host side unchanged), trunk §3 now says so beside the rule, and until it lands the sentence is document text the engines do not implement (rule 11: a recorded divergence).

**Refined after the round-3 red team on #523:** the round-1 statement "both engines key down at exactly `last activity + T_gap`" was true of the uncapped path only. Both engines also carry the bounded-courtesy cap (`defer_origin + max_frame + T_gap`), and where the cap binds the node keys down with less than `T_gap` of idle. *(Corrected at round 5, after #372 merged under this PR: the round-3 wording described a `want_us = cap_us` partial-drain path that #372 removed — the wait is now `min(last activity + T_gap, defer_origin + max_frame + T_gap)`, `last_activity_us_` consulted on every path, and the residual is recorded by the merged 2026-09-14 entry "the cap can still fire into a frame it HAS read" and #528, not by the 2026-09-07 entry.)* trunk §3 now states both paths; #527 covers the uncapped tie only and says so; the capped path stays with #528.

**Amends:** the 2026-09-11 tie-break entry (ruled) and trunk §3's gap bullet marker. **Supersedes:** none.

---

## 2026-09-14 — cold fallback-rate rig: bring-up at the fallback rate is an L4/human action through `Master::set_bit_rate`

**Context:** the 2026-09-13 F4 entry left one point open: a rig strapped entirely at the fallback rate with no node ever enrolled never declares BUS_FAULT (`|enrolled| = 0`), so the alternating probes never start and the host, probing at the reference rate, never discovers it — "bring-up rate" is not delivered by the health machinery alone (round-5 review on #472).

**Ruling:** human, 2026-09-14 (in session with Claude Code; ratified by the merge of the PR carrying this entry). **Bring-up at the fallback rate is the layer above's action through `Master::set_bit_rate`** (`contracts/link-cpp.md`), the same path that restores the reference rate; the 2026-08-29 clarification that rate selection is an L4/human action covers both directions. The alternative — the enrolment rotation alternating rates for never-answered addresses while no fault is declared (while BUS_FAULT is declared the alternating probes already reach every address, UNENROLLED included, data-model §6) — is not taken: it would double discovery time for every reference-rate rig to serve a case that is a deliberate bench configuration, and it would need a data-model §6 change. What this gives up, stated: a cold fallback-rate rig is silent to a host that nobody told; that is the accepted cost, not a property the health rule provides (rule 11). Recorded in trunk §7's bus-health bullet and data-model §7.

**Refined after the round-1 red team on #523:** naming `Master::set_bit_rate` alone was wrong. That call is a pass-through to the wire, and the tracker's `bit_rate()` — the value F3 derives `T_poll` and the §6 budget from, and the rate enrolment probes are issued at — was assigned only by a clear; on a cold rig there is no fault and no clear, so the red team's stub-wire reproducer showed `wire.bit_rate() = 115200` against `health.bit_rate() = 1000000` (8.68×) after the ruled call, and the next enrolment probe would have undone the bring-up. `contracts/link-cpp.md` now gives `HealthTracker` a `set_bit_rate` (the layer above's selection; never a clear; T043) and a third F3 obligation — the wire and the tracker are set in the same step; data-model §7 says `bit_rate` is assigned by a clear or by that call. The ruling's substance (bring-up is the layer above's action, not the rotation's) stands.

**Refined after the round-2 red team on #523:** three corrections to the round-1 wording. (1) Obligation 3 could not deliver "in step" while only `Master::set_bit_rate` had a refusal rule (`bps == 0`, `bps > 10 Mb/s`, `byte_time_us` would be 0; neither setter reports acceptance) — a refused argument changed the tracker and not the wire (demonstrated with a stub wire: `bps=0 → wire=1000000 tracker=0`). `HealthTracker::set_bit_rate` now carries the identical refusal rule, so a refused rate changes neither. (2) data-model §7's "Fall back" bullet said the declare rule was the only way off the reference rate; it now names the setter as the second path and states the consequence of using it on a live rig (enrolled nodes polled at a rate they cannot hear → SUSPECT → fault → cleared pinned at the fallback rate) as the layer above's choice, not a property the tracker guards. (3) The setter comment's "the rate enrolment probes are issued at" is qualified with "while `!bus_fault()`": during a fault the probe's rate is the probe's own (alternation, reference pass).

**Refined after the round-3 red team and review on #523:** the round-2 consequence chain was the opposite of what §7 produces — after the layer above drops a live reference-rate rig to the fallback rate, the nodes fall SUSPECT, the fault is declared, the alternating probes reach them at the reference rate and the first answer there clears the fault at the reference rate: the health rules undo the selection (an automatic return, at the cost of one fault cycle), so the "pinned at the fallback rate" outcome was unreachable. data-model §7 now says so. Two further corrections: the setter counts an accepted rate once in `BusState.rate_changes` (§7's "on each change of `bit_rate`") while `Master::set_bit_rate` counts the same action once in `BusStats.rate_changes` — two counters answering two questions, stated deliberately; and the setter's cases are written into T041 (tests first), with T043 adding them red-first if T041 has landed without them.

**Amends:** the 2026-09-13 F4 entry's "Open, recorded with a recommendation rather than ruled here" point (ruled as recommended). **Supersedes:** none.

---

## 2026-09-14 — #146: mutation attestation for test-only PRs — Option A, attest and never gate

**Context:** #146 (from the review of #142): `tools/mutate.sh --diff <ref>` scopes by changed *sources*, so a PR whose whole purpose is killing surviving mutants gets no machine attestation — `deep-verify` logs `nothing in scope`. spec 001 FR-027 and GOVERNANCE §2 define the gate as "survivors on a changed line", so that exit is the specified behaviour; changing what the gate attests was a ruling, and the enrichment set out two options with very different blast radius.

**Ruling:** human, 2026-09-14 (in session with Claude Code; recorded on #146 the same day). **Option A.** When a PR changes a test file that exercises a scope directory and no source in it, the harness runs that directory's mutants in trend mode and reports (the attestation the reviewer asked for); the exit code on that path stays 0 and FR-027's gate is unchanged. Option B — gating a test-only PR on survivors sitting on lines it never touched — is rejected: it changes the gate's meaning and fails PRs on pre-existing debt. Deliverable is `tools/mutate.sh` plus tests (T2, agent-implementable; `ready` applied by hand since T2 is above `auto_ready_max_tier`); the run-time bound (the proposed split's item 3) is its own story if the measurement demands one.

**Amends:** none. **Supersedes:** none.

---

## 2026-09-14 — #48: the `Step::count` width slice is done by the maintainer; the remaining kinds go to the agent as T0

**Context:** the 2026-09-03 ruling on the 2026-09-02 `Step::count` entry made the `uint16_t → uint32_t` widening an atomic T3 slice across four artefacts, baked into #48. The Opus review on #122 then observed that no mechanical gate would label the resulting agent PR T3 — `risk-score`'s path rules and CODEOWNERS cover neither `specs/**/contracts/` nor `tests/support/**` — so #48 was held `needs-human` on 2026-09-03 with two ways out: a human releases the issue deliberately, or the coverage is extended.

**Ruling:** human, 2026-09-14 (in session with Claude Code). **The maintainer does the width slice** as a human-authored, human-merged PR (`maint/step-count-u32`: the four artefacts and a red-then-green test), and #48 and #60 are released to the agent once it merges — the rest of T030 (`Garbage`/`Babble`/`Rate` bodies) touches only `tests/support/**` and scores T0 honestly. Extending `risk-score`/CODEOWNERS to those paths was considered and not taken now: it would make every test-support change a human merge to guard one already-ruled slice. Releasing #48 as-is (accepting a T0 auto-merge of a ruled-T3 change) was rejected.

**Amends:** the 2026-09-02 `Step::count` entry (its ruling is now implemented). **Supersedes:** none.

---

## 2026-09-14 — Mull path filters: the 2026-09-06 entry is ratified; `contracts/tooling.md` step 3 and research trap (4) drop the "pending a ruling" marker

**Context:** the 2026-09-06 entry "Mull path filters are safe at RUN time; the 'no include/exclude paths' rule was measured at compile time only" measured 260/260 identical mutant statuses with `includePaths` in the run-time config (Mull 0.34.0, LLVM 14 locally and LLVM 18 in a `ubuntu:24.04` container) and amended `specs/001-protocol-foundation/contracts/tooling.md` step 3 and `research.md` trap (4) in place, marked "pending a ruling". #153 item 4 carried the ruling.

**Ruling:** human, 2026-09-14 (in session with Claude Code; ratified by the merge of the PR carrying this entry). **Ratified as recommended:** run-time `includePaths` derived from `mutate.cfg`'s `scope_dirs` are the harness's filter; the compile-time config stays mutators-only; the per-changed-dir "no executed mutant" failure and the `pwd -P` anchoring stay as the controls that make a silent narrowing impossible (a regression in the runner filter makes the run slower or fails it — never narrows it silently; demonstrated by `tools/mutate_diff_reports.py` on the 2026-09-06 comparison, assumed on GitHub's 4-core runner as that entry states). The "pending a ruling" markers in both artefacts are replaced by this entry's date.

**Amends:** the 2026-09-06 Mull path-filter entry (ruled), `contracts/tooling.md` step 3 and `research.md` trap (4) markers. **Supersedes:** none.

---

## 2026-09-14 — #153 items 1–3: turn caps from measured runs, gate budgets in `agent-config.yml`, and incremental red-team scope under two conditions

**Context:** #141 (gate budgets) left four decisions to the maintainer, carried by #153: (1) a `--max-turns` cap for the review and red-team actions, to be read from completed runs rather than guessed; (2) the budgets (`timeout-minutes`, deadline) in `.github/agent-config.yml` with a reader job, instead of hard-coded 30/45/50; (3) whether a red-team verdict `clean @ head` may rest on attacking only the delta since the previous verdict; (4) the tooling-contract entry (ruled above).

**Measured** (2026-09-14, the last six successful runs of each action, `num_turns` from the action's result line in the run log): `attack-pr` 33, 38, 40, 46, 54, 57 turns (7.5–11.2 min); `claude-review` 26, 29, 38, 42, 53, 62 turns (8.1–13.1 min). Demonstrated by those logs; that future rounds stay in that band is assumed.

**Ruling:** human, 2026-09-14 (in session with Claude Code; the implementation is the `governance/gate-budgets` PR, T3, human-merged). (1) **`--max-turns 150`** for both actions — about 2.5× the largest measured count, so a normal round is never cut and a runaway loop is bounded twice (turns and the clock). (2) **Budgets move to `agent-config.yml`** (`review_timeout_minutes: 30`, `red_team_timeout_minutes: 50`, `deep_verify_timeout_minutes: 45`, `review_max_turns: 150`, `red_team_max_turns: 150`), read by a `budgets` job from the **default branch** so a PR cannot widen its own gate; unreadable or out-of-range values fail closed to the values that were hard-coded; the red team's posting deadline is derived from its timeout (ten minutes before the kill) instead of a second literal. (3) **Incremental red-team scope is allowed under exactly two conditions, otherwise whole-PR:** the previous red-team verdict (at the previous verdict head `tools/round_budget.py` reports) was `clean`, AND every file changed since that head is docs- or tests-only (`docs/**`, `specs/**`, `tests/**`, `*.md`) — then the attack may cover only that delta and still post `clean @ head`, saying so and naming the head it rests on. Any source, workflow, tool or protocol file in the delta, or a previous verdict of `findings`, means the whole PR is attacked again. What this gives up, stated: a clean verdict may then rest on an earlier pass's coverage of unchanged source; the conditions are chosen so that the unchanged source is exactly what that pass already attacked.

**Amends** (in the `governance/gate-budgets` PR, #524 — not in the PR carrying this entry, which changes no workflow, config or GOVERNANCE text): GOVERNANCE §4 "Adversarial round budget" (a scope sub-bullet), a new §4 "Gate budgets" bullet, `agent-config.yml` and the red-team prompt. **Supersedes:** none.

---

## 2026-09-14 — #139: the survivor set was produced by hand and pasted; whole-tree run at `eef9def` shows no unlabelled survivor

**Context:** #139 asks for every surviving mutant on `link/master.cpp` to be killed or truthfully labelled, and names the Mull report at the head as the authority. The dispatched agent could not produce it: `tools/mutate.sh` and Mull are outside the dispatch envelope and installing Mull unattended would be a new third-party dependency (OPERATING-POLICY §2). It stopped honestly with `needs-human`.

**Ruling:** human, 2026-09-14 (in session with Claude Code): the maintainer runs the whole-tree report locally and pastes it on the issue as the authority; the agent triages against that list. Adding a CI `workflow_dispatch` job that posts the report was considered and not taken now (a T3 workflow change to serve one issue); it becomes worth doing if a second issue needs the same. **Measured** at `main` @ `eef9def` (Mull 0.34.0 / LLVM 14 extracted from the release package, `./tools/mutate.sh --require`, whole tree): `mutants=1020 killed=982 survived=38 kill_rate=96.3% labelled[equivalent=28 accepted=10] unlabelled=0` — nine labelled survivors on `link/master.cpp`, no `UNLABELLED survivor:` line anywhere. Demonstrated by that run; CI's LLVM 18 package yielding the same set is assumed (the 2026-09-06 entry measured the two agreeing on #137's tree). What remains for the agent is whether each of the nine labels is true, not whether one is missing.

**Amends:** none. **Supersedes:** none.

---

## 2026-09-14 — The mutation blind-spot rule reds a diff that changes only comment lines

**Context:** PR #558 (task/139, `link/master.cpp`) failed the `deep-verify` diff-scoped
mutation step: `mutation: mode=diff ... mutants=0 ...` then "scope is non-empty but Mull
generated no mutants, and the following changed file(s) carry no `mutation-exempt(no-body)`
marker — failing (blind spot: instrumentation is not reaching the code): link/master.cpp"
(CI run 34847204694). The instrumentation was in fact reaching the code, and the same run says
so three lines earlier: `test_link_master: Surviving mutants: 29`, with mutants in six further
link/ binaries. What is zero is the count *after* the changed-line filter — every line this PR
adds to `link/master.cpp` is a `//` comment, because the PR's whole content is rewritten
`mutant-ok` justifications. `tools/mutate_report.py`'s "no mutants in a non-empty scope" rule
reads that zero as the tool-failure signal it was written for, and fails.

This is the 2026-08-30 entry's situation one level down. There the class was a *file* that can
carry no mutant (a pure abstract interface); here it is a *line* — and unlike the file case,
the argument needs no human judgement to check: backslash-newline is spliced in translation
phase 2 and what is then a comment is replaced by a space in phase 3, both before any
expression Mull could mutate exists, so no mutant can be located on a line that is still a
comment after phase 2, whatever the instrumentation, the oracle or the ranges do. Nor is it
rare: any PR
that answers the mutation gate by writing or rewriting a justification produces exactly this
diff, so the gate reds the very PRs it asks for.

**Recommendation:** exempt a changed file from the blind-spot rule when every line the diff
added or changed in it is blank or starts with `//` — alongside, not instead of, the
`mutation-exempt(no-body)` marker, in both places that marker is honoured (the whole-scope rule
and the per-changed-dir rule). No marker of its own, because the property is decidable from the
diff. It fails closed: one changed line that is neither blank nor a `//` comment (a `/* */`
continuation line included — deliberately, rather than widen this into a comment parser) puts
the file back under the old rule, and so do a line the ranges name but the checked-out tree
does not have, a `//` comment whose last character is `\` (phase 2 splices the line below it
into the comment, so that changed line deletes mutable code — `-Werror=comment` fails such a
build before this gate sees it, but that is a control in `CMakeLists.txt` and the predicate
does not lean on it), and a file the diff touched with no added-or-changed line at all, which
`tools/mutate.sh` records as an empty range list when every hunk in it is a pure deletion —
there is nothing there for the predicate to have read. Because the exempted diff shape is
precisely the shape that carries policy labels, the malformed-`mutant-ok` check moves ahead of
the count-based rules and widens to every changed line (it previously ran only over files that
had an in-scope mutant, so a malformed label in a comment-only PR was read by nothing): the
exemption is from the blind-spot rule, never from the label syntax.

Does not touch `tools/mutate.cfg [policy]`'s T3 constants (`max_unlabelled_survivors = 0`,
`label_categories`): a changed *code* line with an unlabelled survivor gates exactly as before.
Implemented as the safe default per CLAUDE.md ("proceed only if a safe default exists"), in
`tools/mutate_report.py` (`changed_lines_all_comments`, `no_mutant_reason`), with
`tools/refimpl/test_tooling.py` pinning all five edges — exempt, fails-closed on a changed code
line, on a `\`-continued comment line and on a deletion-only range list, malformed label still
fails. If a human ruling instead prefers that comment-only diffs be
dropped from `tools/mutate.sh`'s scope entirely (which would also skip the instrumented build
for such a PR, at the cost of the oracle's evidence that the dir is still reachable), that
should supersede this entry.

**Ruling:** PENDING — human. **Supersedes:** none — it extends the 2026-08-30 "pure-interface
headers" entry (ratified 2026-09-03), whose per-file marker stands exactly as ruled.

---

## 2026-09-14 — The comment-only exemption must read both halves of the hunk

**Context:** amends the 2026-09-14 entry above ("The mutation blind-spot rule reds a diff that
changes only comment lines"), whose recommendation decides the exemption from the *added* lines
alone — the range list `tools/mutate.sh` builds from `git diff -U0`. The red-team pass on
PR #558 showed two shapes where a line that reads as a comment is not evidence that the diff
changed no mutable code:

1. **A mixed hunk.** `@@ -4,2 +4 @@`, deleting an `if (a > 9)` guard and adding
   `// the guard is now the caller's job`, yields the range list `[[4, 4]]` — one comment line.
   Deciding on that list certifies the file while reading strictly *less* of the diff than the
   all-deletions case the same recommendation rejects, and prints a reason ("every line the diff
   changed there is blank or a `//` comment") that is false of the two deleted lines. A PR under
   `l3/`/`link/`/`core/` replacing a guard with a comment would green a gate that `main` reds.
2. **`*/` on a changed line.** In the ordinary toggle idiom — `/* disabled:`, then the disabled
   code, then `// */   return 2;` — the `*/` *ends* the block comment and what follows it on
   that same line is executable. "Is this line a comment after phase 2" is not decidable one
   line at a time, and `-Wcomment` does not fire on this shape (it warns about `/*` inside a
   comment), so no control outside the predicate catches it.

**Recommendation:** keep the exemption, with the predicate reading every line the diff *added
or deleted*, not only the added ones. `tools/mutate_ranges.py` (new; the one parser of
`git diff -U0`, driven from a real diff by `tools/refimpl/test_tooling.py`) writes the deleted
lines' text alongside the ranges, `tools/mutate.sh` passes it as `--removed`, and a deleted line
that is neither blank nor a `//` comment puts the file back under the blind-spot rule. The
per-line test additionally rejects a line carrying `*/` (shape 2 above). Three further shapes
fail closed for the same reason — the predicate must not certify what it did not read:
`--removed` absent at all (an older caller: "nothing was deleted" and "nobody looked" are
different answers); an added line whose predecessor in the tree ends with `\`, since inserting a
comment into a spliced logical line truncates it and comments out the continuation without
deleting any line; and a file containing `R"` anywhere, because inside a raw string literal a
`//` line is string data, the literal may open on a line the diff never touched, and `R"x( )x"`
delimiters are not decidable line by line — never parsed, never exempt.

Still no marker (the property remains decidable from the diff), still nothing touched in
`tools/mutate.cfg [policy]`, and still only an exemption from the blind-spot *heuristic* — the
survivor triage, the malformed-label check and `max_unlabelled_survivors = 0` are unchanged. The
predicate stays a set of syntactic refusals rather than a C++ comment parser: each refusal is
one line with a named case in `tools/refimpl/test_tooling.py`, and every shape it cannot decide
from what it is handed is a refusal — which is a control, not a guarantee (rule 11): it refuses
the shapes it has been shown, and the round-8 review on #558 showed one it had not been. The
added half carried the backslash-splice check (a `//` comment inserted after a `\`-ended line
truncates the logical line) while the deleted half was judged by its text alone, so a `//`
comment DELETED from right after a `\`-ended line — which re-splices the line below into the
macro — was exempted. `tools/mutate_ranges.py` now hands over each deleted line with the
post-image line of its surviving predecessor (`after`; -1 when that predecessor was deleted
too, 0 at the top of the file), and the predicate applies the same check to both halves;
a deleted half without positions is treated as never handed over.

**Ruling:** PENDING — human, together with the entry it amends: a ruling that drops comment-only
diffs from `tools/mutate.sh`'s scope entirely would supersede both. **Amends:** the 2026-09-14
entry above. **Supersedes:** none.

---

## 2026-09-14 — T042 (#60) AC3's `bus_stats().bus_faults` names no receiver, and `Master`'s has no writer

**Context:** found while attempting T042 (#60). Its acceptance criterion 3 reads, verbatim:

> Once every enrolled node is SUSPECT (or OFFLINE), exactly one `BUS_FAULT` and exactly one
> `ALERT` notice fire (count equality, not "at least one"), and `bus_stats().bus_faults == 1`
> (FR-024, SC-007).

The receiver is unqualified — AC3 does not say *whose* `bus_stats()`, and T041's criterion is
written the same bare way (`specs/002-trunk-link-layer/tasks.md:266`). Two objects can answer to
it in `tests/unit/test_link_loop.cpp`: `Master`, the only `bus_stats()` in scope in that file
today (`loop.master.bus_stats()`, e.g. `:786`), whose `bus_faults` nothing increments; and the
real `HealthTracker` the same file already constructs alongside the `Loop` (`:1043`), which
decides the fault and gains a `bus_stats()` in open PR #530. Which one AC3 means is unruled, and
so is whether `Master`'s counter is ever written at all.

*The quotation above is **demonstrated by** #60's body as read and quoted in PR #583's round-2
review; the agent that wrote this entry cannot run `gh issue view`, so the wording is
second-hand — check it against the issue before ruling. What is verified first-hand here is the
rest: the receivers in scope, and the absence of a writer.*

**Not part of this question: T041 (#59).** T041's `bus_faults == 1`
(`specs/002-trunk-link-layer/tasks.md:266`) is already ruled and already implemented, so this
entry does not ask about it. #59 was rescoped on 2026-09-06 (maintainer): the accessor T041's
assertions read is "added by T043 inside this same PR", with the matching amendment to
`specs/002-trunk-link-layer/contracts/link-cpp.md` "Health tracker" marked pending a ruling,
and T041's criteria keep their `bus_stats()` assertions as written. Open PR #530 (`task/59`,
T041+T043) does exactly that: `const BusStats& bus_stats() const` on `HealthTracker`,
`++stats_.bus_faults` in `link/health.cpp`, the marked contract amendment, and
`tracker.bus_stats().bus_faults == 1`/`== 2` in `tests/unit/test_link_busfault.cpp`.
**Demonstrated by** reading #59's body and its 2026-09-06 maintainer comment and PR #530's diff
at its current head — a control over that PR as it stands, not a guarantee of what merges. Nor
is T043 confined to `link/health.cpp`: `specs/002-trunk-link-layer/tasks.md:271` (amended
2026-09-14) has it implement `HealthTracker::set_bit_rate`, i.e. new public API in
`link/health.hpp`.

**What is open.** `BusStats::bus_faults` is declared at `link/link_types.hpp:124` and specified
at `specs/002-trunk-link-layer/contracts/link-cpp.md:29` and
`specs/002-trunk-link-layer/data-model.md:319`, whose §8 rule is "incremented at the point the
event is decided" (`data-model.md:321-322`). On `Master` nothing increments it. A whole-tree
search at `ac0f36f` (`grep -rn bus_faults` over `link/ core/ sim/ tests/ specs/`) returns nine
hits and no writer among them: the declaration, the two artefact lines above,
`specs/002-trunk-link-layer/tasks.md:266` (T041's criterion), and five test reads, all of which
assert it is *unchanged* or `== 0` (`tests/unit/test_link_master.cpp:3162,3616,4321`,
`tests/unit/test_link_loop.cpp:786`, `tests/unit/test_link_types.cpp:118`). No increment
anywhere. This is **demonstrated by that search over the current repo contents** — a control, not
a guarantee: it says no writer exists today, not that none can.

Nor can the layer that decides the fault reach that counter. This too is a **control over the
contents of these files at `ac0f36f`**, not a proof by construction — the tasks under discussion
add public API, and `link/health.hpp` gains an accessor in #530:

- `Master` owns `BusStats` and cannot be told a fault occurred. `Master::set_bit_rate`
  (`link/master.cpp:24-44`) bumps `rate_changes` only, and `link/master.hpp:66-83` exposes no
  method through which trunk-health policy could report a declare.
- `HealthTracker` decides the fault and owns the count internally — `data-model.md:227` lists
  `BusState.faults` and `:231` makes `faults++` part of the declare rule. On this branch it
  exposes no accessor for it (`link/health.hpp:60-61` has `bus_fault()` and `bit_rate()` and no
  counter, and the contract listing `contracts/link-cpp.md` "Health tracker" likewise names
  `bus_fault()`/`bit_rate()`/`set_bit_rate()` and no count); #530 adds one.

So T042's rig can observe a declare only through the tracker, while the only `bus_stats()` its
file has in scope today is `Master`'s — and whether `Master`'s `bus_faults` is ever written, by
F3 mirroring the `BUS_FAULT` notice or not at all, is unruled against `data-model.md:321-322`.
None of the three F3 obligations in `contracts/link-cpp.md` "What F3/F4 need" mirrors a declare
into it either. Left unruled, T042 has to choose a receiver for AC3 by itself: on `Master`'s
counter it lands asserting `== 0` forever or drops the criterion; on the tracker's it satisfies
AC3's words as written, but decides silently that `Master`'s counter is somebody else's. SC-007
("a bus fault is declared exactly once") is the success criterion T042 exists to prove at loop
level, so which counter carries it is a ruling, not an implementation detail.

**Recommendation:** rule that AC3's `bus_stats()` is the tracker's — the accessor #530 adds to
`HealthTracker`, which `tests/unit/test_link_loop.cpp` already constructs alongside the `Loop`
(`:1043`) — since that is the object that decides the fault and keeps the number. On that ruling
#60's text needs no amendment: AC3 as written is satisfied by
`tracker.bus_stats().bus_faults == 1`. Leave `BusStats::bus_faults` on `Master` for the layer
above (F3) to mirror if it wants one number per bus; the two-counters-two-questions precedent is
already set for `rate_changes` (`contracts/link-cpp.md` "Health tracker", round-3 red team on
#523). If that is the ruling, say so in `contracts/link-cpp.md` "Health tracker" and
`data-model.md` §8 in the same change, so `Master::bus_stats().bus_faults` is recorded as
F3-owned and unwritten at L2 rather than reading as an unimplemented counter. Alternative, if
the two counters must stay one: F3 wires the `BUS_FAULT` notice to a new `Master` method — not
recommended here, because it puts trunk health policy inside the frame engine.

This entry records the question only; no code, test or contract change is proposed unilaterally,
since `contracts/link-cpp.md` and `data-model.md` are human-ruling artefacts
(`docs/OPERATING-POLICY.md` §2).

**Ruling:** ANSWERED, human, 2026-09-15 (settled together with #574, "BusStats has two disjoint
owners", entry below) — this entry's own recommendation: AC3's `bus_stats()` is the tracker's.
`Master`'s `bus_faults` stays declared-but-unwritten, F3-owned per the two-counters-two-questions
precedent this entry already named for `rate_changes`, now generalised. `contracts/link-cpp.md`
"Health tracker" and `data-model.md` §8 are amended in the same change, as this entry asked.
**Amends:** none. **Supersedes:** none.

---

## 2026-09-14 — T043: an outstanding probe's rate record across an episode boundary — what the tracker can and cannot tell apart

**Context:** `on_result` carries no bit rate, so the health tracker classifies "a valid answer at the reference rate" versus "at the fallback rate" (data-model §7) by the rate the last probe to that address went out at (`BusState::probe_fallback`, one bit per address). Rounds 5–10 of the adversarial loop on PR #530 (T041+T043) each found a way to make that record wrong at an episode boundary, and each fix reopened another: (5) no per-episode reset — a bit from an earlier episode misread; (6) an unconditional reset overwrote the record of a probe still outstanding at the boundary; (7) the exemption for outstanding probes (`probe_live`) had no lifetime, so a probe whose outcome never arrives froze its address for ever; (9) bounding it by `T_resp` from issue was shorter than a fallback-rate request's own transmission, and one stamp for the set was re-armed by any later probe; (9→10) "only the newest handout stays live" contradicted the F3 obligations as written (two outstanding probes violate neither) and reinstated round 6; (8→10) reading a repeated answer from the recorded fallback answerer as a fresh one restarted the pass, and a retried or babbling answerer starved the trunk.

**What stands at the head of #530** (`ae74a62` and after; the `3cd2bc0` wording "a repeated ok outcome for the recorded fallback answerer is a no-op" was superseded by round 11): the exemption is per address (`HealthRecord::probe_issued_us`), bounded by the slowest transaction's whole outcome window — `2 × kMaxWire × byte_time_us(TRUNK_bit_rate_fallback) + TRUNK_T_resp_us`, ≈ 24.6 ms, spec symbols only — and never cancelled by a later handout; the same window bounds the reference pass's hold on its outstanding probe (round 14: unbounded, one pass probe whose outcome never arrived wedged the trunk for ever — the probe is written off as "drew nothing" after the window and the pass advances, clearing at the fallback rate if it was the last). Outside a fault, an ok outcome for a probe that went out at a rate other than the rate now in use — the late answer to a written-off pass probe after a fallback clear, or to an alternation probe after a reference clear — moves no §6 state while that probe is still outstanding inside its window (round 15: enrolling on it stranded the node as ENROLLED on a trunk it cannot hear, or polled it straight back into a re-declared fault; round 16: read from the last probe's rate bit alone the rule suppressed ordinary status-poll answers for ever, so it is bounded to a live probe inside its window, ok and failure alike). Past the window — which is where every written-off pass probe's late outcome lands, by construction — the outcome is indistinguishable from a fresh one and is read as one: a late reference-rate answer enrols the node on the fallback-rate trunk, and §6 returns it to SUSPECT within `TRUNK_suspect_after_failures` polls it cannot hear; a late failure counts. The clear is not undone. The same accepted cost as the window itself, in both directions. Every address that answered at the fallback rate in the episode is remembered (`BusState::fallback_seen`); an ok outcome from any of them is never a reference-rate clear, a §6 transition or a pass restart, but if that address's pass probe is outstanding it is that probe's outcome and advances the pass (round 11: a complete no-op stalled the pass for ever, and a single answerer field protected one address). **A second divergence from data-model §7, recorded here (round-12 review):** on a fallback-rate clear every address in that record takes its deferred §6 transition, where §7 says "the recorded answerer → ENROLLED". Recommended amendment to §7: "every address that answered at the fallback rate in this episode → ENROLLED" (each demonstrated it hears that rate; enrolling one and leaving the rest SUSPECT would have them status-polled at the rate now in use, which they hear, so it is a delay, not a hazard — but the record is what the code does). `BusState.fallback_answerer` stays as the data model's named field, written and not read.

**What this cannot do, stated (rule 11):** inside one outcome window an abandoned probe (outcome dropped at L2, abandoned at a superframe boundary, timeout never reported) is indistinguishable from an outstanding one, so its record is honoured for up to ≈ 24.6 ms and written off after. A reference-rate answer from that address arriving inside the window is read at the abandoned probe's fallback bit and deferred to a pass rather than clearing at once; the pass then probes it at the reference rate and clears there, one pass late. The round-7 reproducer's 10 ms abandonment reads that way by design. The alternatives each produced a demonstrated worse failure: a shorter window wrote off live probes (round 9), supersession dropped live records for a conforming scheduler (round 10), and no exemption at all inverted both clear rules (round 6).

**Recommendation:** accept the window as the only bound. Under the F3 obligations (probes are the only traffic during a fault; one `next_probe()` call per probe issued; every issued probe gets an `on_result`, answer or timeout, within its transaction's window) no probe is abandoned, and the cost above is reachable only through obligation slack. If a tighter bound is wanted, the honest way is a fourth obligation — F3 reports every issued probe's outcome — not a shorter timer.

**Ruling:** PENDING — human (T043 design point raised across #530's rounds 5–10; the maintainer's session made the round-7–10 changes).

**Amends:** none. **Supersedes:** none.

---

## 2026-09-15 — #146 delivered (Option A), and the attest run's wall clock is still UNMEASURED

**Context:** the 2026-09-14 ruling "#146: mutation attestation for test-only PRs — Option A"
is implemented on `task/146`: `tools/mutate.sh` derives a TEST scope (changed
`tests/unit/test_<dir>_*.<ext>`, `<dir>` from `scope_dirs`, `<ext>` from `source_ext` — the one
list) when the source scope is empty, mutates those dirs whole and calls `tools/mutate_report.py`
with an empty `--ref`, i.e. trend mode. **What "never gates" means, exactly** (the first draft of
this entry said "trend mode, which cannot gate", and red-team round 1 on PR #593 falsified it —
three of `mutate_report.py`'s `return 1` paths run before the `diff_mode` guard): no FINDING of
an attest run gates — not a survivor, not a malformed `mutant-ok` label, not the kill rate —
because the diff changed no source line, so every finding is pre-existing debt, and gating on one
is the Option B this ruling rejected. The label rule, which did gate at PR #593's first head, is
now reported-not-gated on that path alone. What still exits 1 is the run failing to HAPPEN: no
oracle binary for an attested dir, no source file under one (checked per attested dir, not over
their union: red-team round 4 showed a whole-scope check passes `l3 link` through whenever `l3/`
alone has sources), no Mull report, no mutant in a
non-empty scope, and — added after red-team round 3 on PR #593 — **no mutant executed under an
attested dir**, where *executed* is the mutant's status and not its presence in the report: the
first draft of that rule counted every mutant the report listed, so a dir whose mutants all came
back `NoCoverage` — Mull's own "no binary reached it", i.e. the unreached-directory blind spot
itself — still attested green at 100 % (red-team round 4). That last one needed its own rule:
the pre-existing per-changed-dir rule is
guarded on `diff_mode and ranges`, which an attestation (trend mode, no ranges) can never
satisfy, while a dir's `test_<dir>_*` oracle binaries carry the sibling scope dirs' mutants too,
so a non-zero total over the whole scope said nothing about the dir being attested — and the
attest path is the only one that names directories in `report.json`. Without it an attestation of
`link/` could record a 100 % kill rate having executed no `link/` mutant at all. Those are the
harness's blind-spot rules, not a gate on the PR's content — a
green empty attestation would be a false green — and the mode line says so:
`gate=blind-spot-only`. FR-027 is **not** superseded: its
gate ("survivors on a changed line", exit 1 on an unlabelled one) is reached on exactly the diffs
it was reached on before, which `test_mutate_source_change_scoping_is_unchanged` pins by
comparing a source-only diff against the same diff plus a test change. The new path is the
attestation FR-027's fast path left missing, not a second gate.

**The gap this entry exists to record.** The issue's evidence list asks for the MEASURED
wall-clock of one test-only attest run scoped to `link/`, to say whether it fits `deep-verify`'s
45-minute budget (which already spends ~10 min in `fuzz-smoke.sh 600`). **It was not measured
and is not measurable in the dispatch environment:** Mull is absent and `tools/mutate.sh` is
outside the dispatch allow-list, the same wall recorded on 2026-09-12 (T040) and 2026-09-14
(#139). Everything else in the acceptance list is demonstrated by named tests in
`tools/refimpl/test_tooling.py`; this one is not, and no run in this PR stands in for it.

What is known, and it is an **estimate, not a measurement**: the attest run for `link/` builds 7
instrumented binaries (`test_link_frame|health|interfaces|loop|master|responder|types`) rather
than the 17 of a whole-tree run. The first draft of this entry added "and executes only `link/`
mutants under the phase-2 `includePaths` filter"; **that is false, proved by construction** and
falsified by red-team round 3 on PR #593: `SCOPE_DIRS` is assigned once (`tools/mutate.sh:69`,
from `cfg scope_dirs` = `l3 link core`) and `phase2_config` emits one `includePaths` regex per
entry of it (`:94`) — nothing on the attest path narrows the filter to the attested dirs. An
attest run of `link` therefore executes every `l3/`, `link/` and `core/` mutant its 7
`test_link_*` binaries reach, so the run-time half of the estimate below is scaled from the wrong
population and is, if anything, optimistic. The recorded points are PR #137 round 19 (12 cores):
whole-tree instrumented build of 17 binaries ~15 min of a 17-min run; `test_link_master` 4050
mutants / 14m30s unfiltered → 260 / 43 s filtered — and that 43 s was measured under the same
3-dir filter, so the *number* survives even though the mechanism stated for it did not. Scaling
the build by binary count and taking the 7 binaries' filtered runs at the same order as that 43 s
suggests single-digit minutes of run time on top of a build in the 5-10 min range — **assumed**,
on a 12-core machine, where GitHub's runner has 4. Narrowing `includePaths` to the attested dirs
would make the run smaller and the claim true; it is a behaviour change outside #146's acceptance
criteria and is left for an issue, not taken in PR #593.

**`link/` alone is NOT the worst case**, and the measurement should not be taken as if it were
(red-team round 1 on PR #593, `--dry-run`-confirmed): nothing bounds an attestation to one
directory. A diff touching `tests/unit/test_link_*.cpp` *and* `tests/unit/test_l3_*.cpp` — an
ordinary "kill the surviving mutants in l3 and link" PR, the exact shape #146 exists to serve —
attests both dirs: **12 of the 17 binaries and 22 sources**, close to the whole-tree run the
estimate contrasts itself against. The trigger surface is wider than "a PR that kills mutants",
too: **deleting** a unit test, **adding** one never registered in `CMakeLists.txt`, and a
`tests/unit/test_link_*.hpp` helper (`hpp` is in `source_ext`) each start a full attest run,
`--dry-run`-confirmed. None is wrong — the dirs' mutants are still what the changed tests are the
oracle for — but each is `deep-verify` minutes on a PR that cannot have changed a mutant's
outcome, and the budget question should be asked about the 12-binary case, not the 7-binary one.

**Why that matters before merge, not after:** `.github/workflows/ci.yml:220` (the
`Diff-scoped mutation` step of `deep-verify`; the `:170-172` cited in the first draft of this
entry is the `actions/checkout` step, and went stale when the `budgets` job landed in #153)
already calls `--diff origin/main --require`, so this mode needs no wiring — the next test-only
PR takes it in CI. If the estimate is wrong the failure mode is a `deep-verify` timeout, i.e. a
red gate on a PR that changed only tests.

**Recommendation (agent):** before merging #146, the maintainer takes one local measured run
(the same setup as the 2026-09-14 whole-tree run at `eef9def`) of `./tools/mutate.sh --diff
<ref>` on a branch whose only change is a `tests/unit/test_link_*.cpp` edit, and records the
wall clock here — and, given the paragraph above, a second on a branch that also edits
`tests/unit/test_l3_*.cpp`, which is the reachable maximum and the one the 45-minute budget has
to hold. If it does not fit the budget, the bound is the enrichment's split item 3 — its
own story, with the bound chosen from that number — and this PR should wait for it rather than
ship a timeout. No timeout, cap or budget constant is introduced here: `tools/mutate.cfg` and
`.github/**` are T3 and this PR changes neither (`git diff --exit-code` on both is empty).

**Ruling:** PENDING — human (the measurement above; the A/B question is already ruled).
**Amends:** the 2026-09-14 "#146 … Option A" entry (records its implementation and the one
undischarged evidence item). **Supersedes:** none.

---

## 2026-09-15 — #62 (T044) AC6: the 2026-09-12 mutation discharge applies; cites PR #530

**Context:** #62 (T044)'s **sixth** acceptance criterion — "a local diff-scoped mutation run
(`tools/mutate.sh --diff origin/main`) … reports zero unlabelled survivors" — is the same shape
the 2026-09-12 T040/#58 ruling already decided. #62 has no diff yet (nothing is implemented on
`task/62`). **Corrected a second time** (review on #617, re-checked and confirmed against the
tree rather than taken on trust): an earlier draft of this entry scoped the future diff to
`pipeline.sh` (AC4), the SC-005 mode→script comment table in `tests/unit/test_link_loop.cpp`
(AC9), and `tasks.md`, and reasoned from that. **#572 (PR #630) has since delivered AC9** —
`tests/unit/test_link_loop.cpp` now carries the `BUS_FAULT`/`wrong-rate probe`/`BUS_RECOVERED`
rows, *demonstrated by the absence of any `reserved: T042` line in the file at this head* — so
that file is no longer part of what #62's own remaining diff touches. #62's own "Out of scope"
forbids new engine code, so **no source under `tools/mutate.cfg`'s `scope_dirs` (`l3 link
core`) changes** either way.

What #62's now-narrower diff (`pipeline.sh` + `tasks.md` only) does at the current head of
`tools/mutate.sh` — *demonstrated by reading the control flow*:

- It **does** take the empty-scope exit (`tools/mutate.sh:150-152`, "nothing in scope"): that
  branch needs `SCOPE` *and* `TEST_SCOPE` both empty. `pipeline.sh` matches neither `l3`, `link`
  nor `core` (`tools/mutate.cfg`'s `scope_dirs`), so `SCOPE` would be empty; `tasks.md` matches
  neither `tests/unit` nor #146's test-derived pattern (`tools/mutate.sh:146-148`,
  `^tests/unit/test_(l3|link|core)_[^/]*\.(cpp|hpp)$`), so `TEST_SCOPE` would be empty too — and
  with `tests/unit/test_link_loop.cpp` no longer part of #62's own remaining diff, nothing else
  could populate either. *Demonstrated by the two file paths against those patterns, not by
  running the diff — #62 has no diff yet.* The run prints "nothing in scope" and **exits 0**,
  before the Mull presence check — attestation mode (`:154-163`) is never entered.
- The clause is therefore **vacuous** in exactly the sense the 2026-09-12 T040/#58 ruling
  already covers: a green tick attesting nothing about `link/`'s scoped sources, because the
  diff that would produce it changes none of them.

(The now-superseded middle draft of this entry, written between #572 landing on `main` and this
correction, argued the opposite — that the diff *did* still touch `test_link_loop.cpp` and so
entered attestation mode, "redundant" rather than "vacuous". That was correct for the tree as it
stood when written, and wrong for the tree #62 will actually be released against, once #572 had
already merged. The two branches are observably different — exit 0 unconditionally vs. fail
closed without Mull — so this is not a wording fix.)

Where the real evidence for `link/`'s scoped sources lives is unchanged: **PR #530** (issues
#59+#61), whose CI `deep-verify` mutation run drove commit `c1b7843`'s triage, surviving in-tree
as `mutant-ok` labels across `link/` — 38 lines, counted here by `grep -rc mutant-ok link/`:
`health.cpp` 15, `responder.cpp` 10, `master.cpp` 9, `frame.cpp` 3, `responder.hpp` 1. That a
live Mull run produced them is *assumed* from that commit message, not re-demonstrated here.

**Ruling:** human, 2026-09-15. Applying the 2026-09-12 ruling's own terms ("a human ticks it, or
rules the clause discharged here"): **AC6 is discharged for #62**, citing PR #530's `deep-verify`
run and the `mutant-ok` triage above — unaffected by the correction, since the discharge holds
under either branch above; only the recorded reason for it needed fixing. A `tools/mutate.sh
--diff origin/main` run on #62's branch is still welcome as disclosure and will, on the current
tree, simply confirm "nothing in scope". This is the standing 2026-09-12 principle applied to a
second checkpoint, not a new one; recorded per-issue because `tasks.md` still asks for the
clause literally.

**Amends:** none — applies the 2026-09-12 T040/#58 ruling's stated principle to #62, corrected
in place (still unmerged) for #572 landing on `main` mid-entry. **Supersedes:** none.

---

## 2026-09-15 — #62 (T044) AC2: the bootstrap grant lifts the denial but does not mask `cmake`

**Context:** the 2026-09-15 maintainer ruling on #62 records AC2's blocker as a "dispatch
allow-list gap fixed in #617", granting `Bash(PATH=/usr/bin:/bin ./pipeline.sh*)` on both Claude
steps of `agent-dispatch.yml`'s `implement` job. Review of #617 (copilot, 2026-09-15) found the
grant necessary but **not sufficient**, and re-checking that here confirms it. Two facts about
the job the agent runs in:

1. Its `Toolchain` step runs `sudo apt-get install -y cmake ninja-build`. The Debian/Ubuntu
   `cmake` package installs `/usr/bin/cmake` — so under `PATH=/usr/bin:/bin`, `command -v cmake`
   **succeeds**, `pipeline.sh:181` takes the *CMake* branch, and the run is not bootstrap
   evidence at all. (*Proved by the package's file layout, which is what `apt-get install cmake`
   guarantees; not measured on a dispatch runner here — the review sandbox cannot stat
   `/usr/bin`. The falsifier is cheap: a genuine bootstrap run prints "build: cmake not found ->
   bootstrap g++ build"; its absence is the tell.*)
2. The same step `pip install -r tools/requirements.txt`, which is where the **pinned
   `clang-format`** lands (setup-python's toolcache bin dir, not `/usr/bin`). `PATH=/usr/bin:/bin`
   hides it, and `stage_quality` runs *before* `stage_build` and returns 1 on CI when the pin is
   missing (`pipeline.sh:149-151`, the hole #135 closed). So a full `PATH=/usr/bin:/bin
   ./pipeline.sh` in that job reds at `quality`, before reaching any build branch.

No PATH value fixes this: on that image `cmake`, `g++`, `python3`, `git` and `find` all live in
`/usr/bin`, so any PATH that hides `cmake` hides the toolchain the bootstrap build needs. **AC2's
literal wording ("`cmake` masked from `PATH`") is unsatisfiable in the `implement` job as
configured** — *proved by construction from the two facts above, given that job's steps*.

The grant is still correct to keep: it removes a denial that was mechanically blocking the agent
(#62, 2026-09-15 06:47 and 19:33), and it is the narrowest literal that does so. It just does not,
on its own, make AC2 demonstrable, and #617's workflow comment and test docstring have been
corrected not to claim that it does.

**Options for making AC2 reachable** (none taken here — all three touch T2/T3 artefacts):

- **A. A force-bootstrap selector in `pipeline.sh`** (e.g. `OMGP_BUILD=bootstrap` honoured by
  `stage_build` *and* by `stage_unit`'s ctest predicate at `pipeline.sh:219`, which would
  otherwise pick up a stale `build/native/CTestTestfile.cmake`), granted as
  `Bash(OMGP_BUILD=bootstrap ./pipeline.sh*)`. Cheapest, but it proves the bootstrap *branch*
  rather than the *detection* AC2 words — the objection the 2026-09-15 dispatch agent raised
  when it declined to add one.
- **B. A CI job that never installs `cmake`** (a `bootstrap` job in `ci.yml` installing
  `tools/requirements.txt` but not `cmake`/`ninja`, running the full default stages).
  *Recommended.* It makes the fallback path a standing gate instead of a one-off agent
  transcript, which is what CLAUDE.md's "the build stage falls back to a bootstrap g++ build
  with identical sources" is worth having evidence for, and it needs no change to `pipeline.sh`
  and no new Bash grant.
- **C. Amend AC2** to name whichever mechanism is chosen, so the criterion and the evidence
  agree.

**Ruling:** ANSWERED, human, 2026-09-16 — **option B**, implemented directly (see the entry
below, "#62 (T044) AC2, option B implemented"). **Amends:** the 2026-09-15 maintainer ruling on
#62 blocker 2 (records that its fix is necessary but not sufficient). **Supersedes:** none.

---

## 2026-09-15 — `Kind::Rate`'s wrong-rate `Garbage` branch names no burst LENGTH

**Context:** T030 (#48), implementing the `Kind::Rate` body in `tests/support/mock_wire.cpp`.
`contracts/mock-wire.md`'s Rate row reads: "the node now 'hears' only at `count` interpreted as
bit rate (1 000 000 or 115 200); requests at another rate behave as `Silence` (or `Garbage` if
`seed != 0`)". `research.md` R-07 says the same. The `Garbage` row those five words defer to is
parameterised by `count` PRNG bytes — but on a `Rate` step `count` is spent on the bit rate and
`seed` is spent on selecting the branch, so **no field is left to carry the burst length**, and
neither document states one. `delay_us` is the only remaining field, and it already means "when
this step's output starts" for every other row. The same gap covers the *delay* of a burst
produced by a LATER request: the `Rate` step that armed the deafness has been consumed by then,
so its `delay_us` has to be remembered or re-invented.

**Options:** (a) fix a length in the mock and say so — one full frame's worth of line noise
(`omgp::link::kMaxWire`), which is what a receiver mis-sampling a foreign-rate transmission sees
over one frame time; (b) model it physically — the node answers at its own rate and the host,
sampling at another, sees roughly `wire_len × byte_time(node_rate) / byte_time(host_rate)` bytes
of noise — faithful, but it invents a rate-conversion model no document asks for and makes the
burst length a function of an answer the node never produced; (c) widen `Step` again with a
length field — a fourth artefact-wide struct change for one row, which is exactly the cost the
2026-09-03/2026-09-14 `Step::count` widening was weighed against; (d) make the wrong-rate branch
always `Silence` and drop the `seed != 0` clause — deletes contract text.

**Recommended:** (a), as a contract clarification, with the mock remembering the arming step's
`delay_us` and `seed` per node so a later wrong-rate request starts its burst at
`request_end + delay_us` of the step that armed it. It is the smallest choice that leaves every
stated part of the row true, needs no new field, and keeps a burst inside the RX queue's
`4 × kMaxWire`. **Implemented that way in T030/#48** (`kWrongRateNoiseBytes` in
`tests/support/mock_wire.cpp`, one named constant citing this entry).
`tests/unit/test_mock_wire.cpp`'s `Kind::Rate` case deliberately asserts the burst's START
instant, cadence, determinism and "no valid frame" but **not** its length, so a ruling for (b)
or (c) changes the constant and no test. `contracts/mock-wire.md` is a human-ruling artefact and
is **not** edited here.

**Ruling:** PENDING — human (contract text; `specs/002-trunk-link-layer/contracts/mock-wire.md`
Rate row).

**Amends:** none. **Supersedes:** none.

---

## 2026-09-15 — A node deafened by `Kind::Rate`: does its pending `Kind::Babble` step still fire?

**Context:** T030 (#48), PR #610 red-team round 1 finding 1. `contracts/mock-wire.md`'s `Babble`
row emits "`count` PRNG bytes at `request_end + delay_us` **regardless of addressee** (also
emitted when a different node is polled, i.e. outside any window)"; its `Rate` row makes a node
"hear" only at one bit rate, with "requests at another rate behav[ing] as `Silence` (or `Garbage`
if `seed != 0`)". Both rows sit under a table header scoping every Kind to "the next request
addressed to `node`" — which the `Babble` row overrides along the ADDRESSEE axis and which
neither row addresses along the HEARING axis. So when one node's script carries a `Rate` step and
then a `Babble` step, and a request then arrives at a rate that node cannot hear, no artefact
says whether the burst fires, or whether the step is consumed.

**Options:** (a) deafness gates babbling — an unheard request does not reach the node's script at
all, so the `Babble` step neither fires nor advances, and fires on the first request the node
does hear; (b) deafness does not gate babbling — a babbler transmits unprompted, so the burst
fires whether or not the node heard the request that triggered it; (c) refuse the combination by
name, treating a script that pairs the two Kinds on one node as a script bug.

**Recommended:** (a). It is the reading `transmit()` already applies to the ADDRESSED node ("a
node that cannot hear the wire's current rate never received this request at all, so its script
must not advance"), and the mock anchors every burst at `request_end + delay_us` — an instant a
node that cannot demodulate the wire cannot locate. (b) is defensible in isolation (a real
babbler is a node that has lost sync and squawks unprompted), but it would advance the script of
a node the same code path says heard nothing, and it needs its own answer for what an unheard
burst is anchored to. (c) costs expressiveness for no stated benefit: under (a) the combination
stays scriptable — arm the deafness, move the wire to the node's rate, and the burst fires.

The code as first written was neither: `fire_foreign_babble()` consulted no node's hearing, so a
deaf node babbled (and advanced its script) for ANOTHER node's poll while staying silent for its
own — addressee-DEPENDENT for exactly the nodes carrying both Kinds, which is the one property
the `Babble` row states. **Implemented as (a) in PR #610** (`hears_current_rate()` in
`tests/support/mock_wire.cpp`, consulted by both `fire_foreign_babble()` and
`deaf_to_current_rate()`), with `tests/unit/test_mock_wire.cpp`'s "Kind::Rate's deafness gates
Kind::Babble the SAME way whoever is addressed…" case asserting both halves of the symmetry and
the step's survival. A ruling for (b) changes that case and one `continue`; for (c), those plus a
named refusal. `contracts/mock-wire.md` is a human-ruling artefact and is **not** edited here.

**Ruling:** PENDING — human (contract text; `specs/002-trunk-link-layer/contracts/mock-wire.md`,
the `Babble` and `Rate` rows).

**Amends:** none. **Supersedes:** none.

---

## 2026-09-15 — Two `Kind::Babble` bursts scheduled at one instant are interleaved, not collided

**Context:** T030 (#48), PR #610 red-team round 1 finding 3. Two nodes scripted with `Babble`
steps of equal `delay_us` put their bursts on `MockWire`'s RX queue at identical start instants.
`contracts/byte-wire-and-clock.md` fixes the release ORDER ("earliest start instant first") but
says nothing about two bytes sharing one instant, and `contracts/mock-wire.md` "Capacity" only
forbids a silent drop. The mock therefore delivers BOTH bursts, whole and byte-perfect,
alternating one byte per transmitter per instant — whereas `docs/trunk-link-layer.md` §3 makes
two nodes transmitting at once on the half-duplex pair a collision, from which neither
transmission would survive intact.

**Options:** (a) keep the interleave and state it — the mock models the SCHEDULING of a §3
violation, not its electrical outcome; (b) model the collision — damage or drop bytes that share
an instant, which invents a line model no artefact asks for and changes what every
multi-transmitter script puts on the wire; (c) refuse equal instants by name, making a colliding
script a test-authoring error.

**Recommended:** (a) for now. The engine under test sees noise either way (a burst is frame-free
by construction, checked at generation), no case in the repo draws a conclusion about collision
damage, and (b) is a modelling decision whose consequences land at engine level — it belongs with
T042's §7 bus-fault work, where a collision first has an observable meaning. (c) would forbid
exactly the script the `Babble` row's addressee-independence makes natural to write.

**Implemented as (a) in PR #610:** no code change. `tests/unit/test_mock_wire.cpp`'s "two nodes
babbling at once both reach the wire, interleaved rather than collided" section now asserts the
instants (each carried twice, in ascending pairs), that de-interleaving recovers exactly what
each babbler puts on the wire alone, and that the stream replays byte-for-byte — where it
previously asserted only a byte count and left the model unstated. WHICH transmitter takes the
first slot at a shared instant is the RX queue's insertion order, which no artefact states, and
is deliberately NOT pinned. A ruling for (b) or (c) changes that section and `enqueue()`; nothing
else in the repo depends on it.

**Ruling:** PENDING — human (`specs/002-trunk-link-layer/contracts/byte-wire-and-clock.md` /
`contracts/mock-wire.md`: what the mock does with two transmitters at one instant).

**Amends:** none. **Supersedes:** none.

---

## 2026-09-15 — A `Kind::Babble` step in the 0xFF wildcard script

**Context:** T030 (#48), PR #610 review round 2 finding 1. Two clauses of
`contracts/mock-wire.md` meet with no stated result. The `Babble` row (`:21`) emits "`count`
PRNG bytes at `request_end + delay_us` **regardless of addressee** (also emitted when a
different node is polled, i.e. outside any window)"; the scripts paragraph (`:25`) says "Steps
with `node == 0xFF` apply to every node". A `Babble` step in the wildcard script is therefore
*every* node's pending babble at once, and no artefact says how many bursts one request then
puts on the wire, nor whose cursor advances. The 2026-09-01 entry above (item (2), ruled by a
human 2026-09-03) settled the wildcard's ORDERING — own script, then wildcard, then the default
`Respond` — for Kinds scoped to "the next request addressed to `node`". `Babble` is the one Kind
that escapes that scoping, so the ruling does not reach it.

**Options:** (a) refuse a wildcard `Babble` by name — a script bug, on the same deferred-fault
path as the mock's other refusals; (b) fire it for every non-addressed node, i.e.
`kAddrCount − 1` bursts per request; (c) fire it for the addressed node only, which is what
drawing it through `next_step()` and doing nothing else amounts to; (d) fire it once from some
designated node, which would have to be invented.

**Recommended:** (a). (b) is the literal reading of the two clauses together and is unusable —
though not for the reason first given here (corrected after PR #610 red-team round 3, finding 1;
an earlier revision of this paragraph said 16 bursts "cannot fit the RX queue's `4 × kMaxWire`",
so that an ordinary script "would raise the capacity fault every time", which is false for short
bursts and overstates the case). What is true: one request becomes `kAddrCount − 1` = 15 bursts
nobody authored per node, and the `Babble` row names no count to size them by, so whether the
rig-wide storm fits is `count`-dependent rather than a property of `kAddrCount` — the RX queue
holds `4 × kMaxWire` = 568 bytes, so 15 bursts fit whenever `count ≤ 37` (the red team's case C1:
15 × 8 bytes, no fault) and overrun above it (its case A4: 15 × `kMaxWire` = 2130 bytes, named
capacity fault). *Demonstrated by those two red-team cases, which are scratch TUs in that
round-3 comment and not in the repo; the arithmetic itself is proved by construction from
`kRxCapacity` and `kAddrCount`.* The objection to (b) therefore stands on the unstated count and
the unauthored multiplication — a step that looks like one burst is fifteen, with the capacity
fault reachable from a script that reads as ordinary — not on arithmetic impossibility.
(c) is worse than unusable — it is *silently* narrower: the step would reach only
the addressed node, which is exactly `Kind::Garbage`, with the one property the `Babble` row
states (addressee-independence) absent and nothing saying so. (d) invents a rule no artefact
hints at. (a) costs nothing expressive — a babbler is scripted per node today
(`set_script(0x03, {{0x03, Kind::Babble, …}}, 1)`), which is how every `Babble` case in the repo
is written and how `fire_foreign_babble()` finds one — and it keeps the "never a silent drop"
doctrine whole.

**Implemented as (a) in PR #610** (`transmit()`'s `Kind::Babble` arm in
`tests/support/mock_wire.cpp`: `step->node == 0xFF` → a named fault, no burst; `set_script()`
already `REQUIRE`s every step's `node` to equal the script's registered node, so that test is
exactly "drawn from the wildcard"). Pinned by `tests/unit/test_mock_wire.cpp`'s "A Garbage,
Babble or Rate step the mock cannot honour is refused by name…" case, section "Kind::Babble in
the 0xFF wildcard script", which asserts the fault fires, that nothing reaches the wire, and that
the step is consumed rather than re-raised on the next poll. No repo script uses a wildcard
`Babble`, so nothing else changes behaviour. A ruling for (b) or (c) replaces that section and
the arm's `if`; under (b) `fire_foreign_babble()`'s per-node scan would also grow a wildcard
pass. `contracts/mock-wire.md` is a human-ruling artefact and is **not** edited here.

**Ruling:** PENDING — human (contract text; `specs/002-trunk-link-layer/contracts/mock-wire.md`,
the `Babble` row against the "Steps with `node == 0xFF` apply to every node" sentence).

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-01 "MockWire (T010) design
choices…" entry, item (2) (wildcard-script ordering, ruled 2026-09-03), and the 2026-09-15 "A
node deafened by `Kind::Rate`…" entry (the other axis the `Babble` row leaves open).

---

## 2026-09-15 — T032's mutation clause: the T040 ruling applied, and what the tasks.md note adds on top of it

**Context:** T032 (#50) is the US2 checkpoint. Its fourth acceptance criterion asks for
`tools/mutate.sh --diff origin/main` run locally "against the diff that introduced
`link/master.hpp`, `link/master.cpp`, and `tests/support/mock_wire.{hpp,cpp}`", reporting zero
unlabelled survivors. Three separate facts bear on it, and only the first is already ruled:

1. **The empty-scope shape, ruled 2026-09-12** ("T040's 'local mutation run': an empty diff
   scope discharges it, and the criterion is the defect"). A checkpoint branch that adds no
   source under `tools/mutate.cfg`'s `scope_dirs` (`l3 link core`) can only produce a vacuous
   run: `tools/mutate.sh` prints "nothing in scope" and exits 0 before the Mull presence check.
   That ruling's general half — "a checkpoint task must not demand diff-scoped mutation
   evidence from a diff that contains no in-scope source … Checkpoint criteria should require
   the mutation gate *where the scoped source changed*, and otherwise cite it" — reads on T032
   exactly as it read on T040. This branch's `scope_dirs` diff is empty (`pipeline.sh`,
   `tasks.md`, this file), so the clause is discharged by citation, not by a local run. The
   citation: `link/master.{hpp,cpp}`'s diff-scoped gate ran on PR #137's `deep-verify`, and its
   thirteen reported survivors were triaged to completion by **#139** (closed), whose own
   criteria required the whole-tree run at that head to print no `UNLABELLED survivor:
   link/master.cpp:…` line. The nine surviving labels are readable in-tree today at
   `link/master.cpp:129, 171, 276, 320, 353, 400, 463, 524, 540` (*demonstrated* — grep of the
   working tree; the runs that produced them are *assumed*, not re-demonstrated here).

2. **`tests/support/mock_wire.{hpp,cpp}` has never been in mutation scope at all, and cannot
   be.** `scope_dirs` is `l3 link core`, so the diff filter (`mutate.sh:129`) never selects it;
   and #146's attestation path matches only `^tests/unit/test_(l3|link|core)_…`, which
   `tests/unit/test_mock_wire.cpp` does not. So the T028/T030 work (#46, #48) produced an
   empty scope *and* an empty attestation. AC4 names those files as if the gate covered them;
   it does not, by construction from `mutate.cfg` and `mutate.sh`. This is stated so that "the
   mutation clause is discharged" is not read as "the mock is mutation-covered".

3. **The open question this entry actually asks.** The `tasks.md` T032 note (added with #139)
   says what keeps T032 open includes "the same triage for the other files in scope (`l3/`,
   `link/{frame,health,responder}.cpp` — 29 of the run's 38 survivors)". Those 29 are survivors
   of a **whole-tree** run, and `tools/mutate.cfg` says in terms that whole-tree runs "report
   the kill rate as a trend only — never a gate"; `mutate.sh` only gates with `--diff`. Each of
   those files was gated diff-scoped when its own lines changed, and each carries labels in-tree
   today — `link/health.cpp` 15, `link/responder.cpp` 10, `link/frame.cpp` 3, plus the ring note
   in `link/responder.hpp`, and under `l3/` a further 11 (`l3_descriptor.cpp` 6, `l3_utf8.hpp` 3,
   `l3_payload.cpp` 2) (*demonstrated* by `grep -rc 'mutant-ok(' link/ l3/ core/` at this head;
   that those labels are each still *true* is assumed, not re-checked here). So either the note
   imports a
   whole-tree triage obligation that no gate in the repo asserts — in which case T032 cannot be
   closed by any mechanism `mutate.sh` offers — or the note is describing a nightly trend and
   is not an acceptance criterion.

**Recommended:** (3) is the note describing a trend, not a criterion: T032's mutation clause is
the diff-scoped gate on US2's own source, and that is discharged by #139 per (1). The whole-tree
kill rate on `l3/` and `link/{frame,health,responder}.cpp` stays what `mutate.cfg` and
GOVERNANCE §2 already make it — a weekly signal routed through `nightly-failure` issues, never a
merge gate and never a checkpoint box. Not recommended: treating it as a criterion, which would
make every future checkpoint task inherit the whole tree's trend; and equally not recommended is
deleting the note, which records real work someone may still want done as its own issue.

**Applied on this branch:** (1) and (2) are stated as evidence in PR for #50 with their claim
labels; (3) is left as this pending question and T032's box is **not** ticked, mirroring how
T040's box was left in `tasks.md` after PR #401.

**Ruling:** PENDING — human (checkpoint acceptance criteria; `specs/002-trunk-link-layer/tasks.md`
T032's note and `tools/mutate.cfg` `[policy]`, which is T3).

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-12 entries "Does an empty
mutation scope discharge a checkpoint task's 'local mutation run' clause?" (ANSWERED) and
"T040's 'local mutation run'…" (the ruling this applies), and #146 (mutation attestation for a
PR that changes no scoped source).

---

## 2026-09-15 — #62 (T044) AC2, corroborated by execution: what the dispatch job measured, and why the blocker is the allow-list rather than the environment

**Context:** the 2026-09-15 entry "#62 (T044) AC2: the bootstrap grant lifts the denial but does
not mask `cmake`" left its ruling PENDING and proved its fact (1) — that `apt-get install cmake`
puts a `cmake` in `/usr/bin`, so `PATH=/usr/bin:/bin` does not mask it — *by construction from the
package layout*, noting it could not be measured from the review sandbox and naming the falsifier:
"a genuine bootstrap run prints `build: cmake not found -> bootstrap g++ build`; its absence is the
tell." This dispatch ran inside the `implement` job, so the measurement is now available. It agrees
with the entry's two facts, adds one the entry did not have, and **narrows the universal the entry
drew from them** — see (4), added after the red-team pass at `7f51da1` falsified it as worded.

**Measured this run, on `task/62` at `78d140f`:**

1. **Fact (1) holds — *demonstrated by execution*, not by package layout.** `PATH=/usr/bin:/bin
   ./pipeline.sh build` (the granted literal) printed `Preset CMake variables: …`, `-- Build files
   have been written to: /home/runner/work/omgp/omgp/build/native`, and the CMake target lines. The
   named falsifier — `build: cmake not found -> bootstrap g++ build` — **did not appear**. Had
   `/usr/bin/cmake` been absent, that line is the one `pipeline.sh`'s `stage_build` would have
   printed instead, so this output distinguishes the two branches rather than being consistent with
   both. The later `unit` stage confirms it independently: `unit: executed 609585 check(s) (ctest
   path)` — the ctest predicate, which is the CMake path's, not the bootstrap path's.
2. **Fact (2) holds — *demonstrated by execution*.** `PATH=/usr/bin:/bin ./pipeline.sh` (all default
   stages) exits non-zero at `quality`, before any build branch: `quality: clang-format 18.1.8 is
   required on CI, found '18.1.3' — pip install -r tools/requirements.txt`. `/usr/bin/clang-format`
   is 18.1.3; the pin lives in setup-python's toolcache bin dir, which that PATH hides.
3. **New — the near-miss workaround does not exist, and is denied anyway.** `which cmake` in this
   job answers `/usr/local/bin/cmake`, which is *not* the apt copy, so a PATH that keeps the
   toolcache bin and `/usr/bin:/bin` while dropping `/usr/local/bin` looks at first like a fourth
   option needing no artefact change — it would mask the runner image's `cmake` and keep the pinned
   `clang-format`. It is not: the apt copy at `/usr/bin/cmake` is still found, which is exactly what
   (1) measures. Separately, that invocation is refused by the dispatch allow-list
   (`Bash(PATH=/usr/bin:/bin ./pipeline.sh*)` is a literal prefix, not a pattern over PATH values) —
   *demonstrated by the denial in this run*. So that candidate is void on both counts. It does
   **not** confirm the entry above's "No PATH value fixes this", which is a universal over PATHs
   and is false as worded — (4).
4. **Correction — "No PATH value fixes this" holds only for PATHs built out of the existing system
   `bin` directories.** That sentence, and the one-line summary of it this branch first wrote into
   `tasks.md` ("no PATH masks `cmake` without also hiding `g++`/`python3`"), are true of *directory
   subsets*: `cmake`, `g++`, `python3`, `git` and `find` share `/usr/bin` on this image, so no
   selection of whole `bin` directories separates them — that is what facts (1) and (3) measure.
   They are false of PATHs in general. A scratch directory of symlinks to every tool on the current
   PATH *except* `cmake` masks `cmake` and leaves the bootstrap toolchain whole, and `stage_build`
   picks its branch with `command -v cmake` (`pipeline.sh:218`), so such a PATH takes the bootstrap
   branch. *Proved by construction from that line plus the symlink set; **demonstrated** on this
   runner by the red-team pass at `7f51da1`, which built such a directory and observed `cmake ->
   None` with `g++`, `python3`, `git`, `make`, `bash` and `ninja` all still resolving — not re-run
   here, my own allow-list refused it.* Recorded as an amendment, per the append-only rule: the
   2026-09-15 entry above is **not** edited — only this one, which is still unmerged on `task/62`,
   so correcting it in place amends a draft rather than landed history (review-fix pass 1, PR #644).

   **What survives the correction:** AC2 is still **not** demonstrated. The obstacle measured in
   this job is the **dispatch allow-list** — it grants the literal prefix `Bash(PATH=/usr/bin:/bin
   ./pipeline.sh*)` and no other PATH value, so `PATH=<shim-dir> ./pipeline.sh build` is refused
   (*demonstrated by the denials in this run and in the red-team pass*) — **not** the environmental
   impossibility this entry first asserted. Whether the bootstrap branch compiles and runs `link/`'s
   bus-fault sources green is unexamined by anyone, here or in CI; AC2 is the criterion that would
   close that gap and it remains open.

**What this run could reach.** `PATH=/usr/bin:/bin ./pipeline.sh build unit refimpl diffcheck
scenarios` — the granted literal with `quality` dropped — is green through `unit` (20/20, 609585
checks) and then reds at `refimpl` with `/usr/bin/python3: No module named pytest`, the same
toolcache-masking cause as (2). Neither that nor any `quality`-less invocation is AC2 evidence: both
take the CMake branch, so they demonstrate the *stages* under a narrowed PATH, never the *bootstrap
build*. Recorded so the transcript is not mistaken for a partial discharge.

**Recommended:** unchanged — **option B** (a `bootstrap` job in `ci.yml` that installs
`tools/requirements.txt` but not `cmake`/`ninja`, running the full default stages). Option A (a
force-bootstrap selector) is now slightly worse than the entry above judged it: with `/usr/bin/cmake`
present regardless, a selector proves the branch while the *detection* `stage_build` performs is
never exercised anywhere in CI, so the gap the criterion exists to close would stay open. T049 asks
for the same bootstrap-path evidence ("with `cmake` masked from PATH"), so whichever option is taken
disposes of two criteria, not one.

**A fourth option, which (4) puts on the table: D. a shim-directory PATH** — a scratch directory of
symlinks to the current PATH's tools minus `cmake`, used by whoever produces the bootstrap evidence.
It needs no `pipeline.sh` change and no `ci.yml` job, only a Bash grant admitting the PATH value (a
pattern, not today's literal), and unlike A it exercises the *detection* AC2 words rather than
bypassing it. Not implemented and **not run** here (allow-list): only that the bootstrap branch is
*selectable* that way is established — that it *builds green* is unexamined. B is still recommended
over D, on the same ground as before: D yields a transcript, B yields a standing gate.

**Ruling:** ANSWERED, human, 2026-09-16 — **option B**, implemented directly (see the entry
below, "#62 (T044) AC2, option B implemented").

**Amends:** the 2026-09-15 "#62 (T044) AC2" entry — its facts (1) and (2) move from proved-by-
construction to demonstrated-by-execution; its "No PATH value fixes this" gains the
`/usr/local/bin` candidate it did not name, and is **narrowed by (4)** to PATHs composed of the
existing system `bin` directories, its universal form being false. Its conclusion — "AC2's literal
wording is unsatisfiable in the `implement` job as configured" — is likewise narrowed: unsatisfiable
*under the current allow-list grant*, not unsatisfiable *in that environment*. **Supersedes:** none.
**Related:** T049 (`tasks.md`), which carries the same bootstrap-path clause, and the 2026-09-12
T040/#58 ruling (the amend-the-criterion precedent, option C).

---

## 2026-09-16 — the rate in use is a ONE-BIT quantity in `HealthTracker`, so `set_bit_rate` cannot mirror `Master`'s refusal rule

**Context:** red team round 2 on PR #651 (#578), finding 1 [MEDIUM].
`contracts/link-cpp.md` "Health tracker" specifies `HealthTracker::set_bit_rate` as
"Refused (not assigned) on **exactly** `Master::set_bit_rate`'s rule — `bps == 0` or
`bps > 10 Mb/s`". That rule is a *byte-timing* precondition, and it admits every rate from
1 bit/s to 10 Mb/s. `HealthTracker` cannot hold such a rate. Every trunk §7 rule in
`link/health.cpp` stores a probe's rate as ONE BIT (`BusState::probe_fallback`,
"fallback : reference"), and `evaluate_declare()` reduces the rate in use to that same bit
(`bus_.bit_rate == TRUNK_bit_rate_fallback ? kAllProbeBits : 0`). With a third rate
accepted, every address owing the layer no outcome was recorded as "polled at the REFERENCE
rate": an answer to a poll that went out at 500 kb/s took §7's first clear rule, cleared the
fault at 1 Mb/s, moved the rate in use to 1 Mb/s and enrolled its node there — the same
inversion the "a new episode at the fallback rate reads a pre-declare poll's answer as a
fallback one" case exists to prevent, one rate to the side of the two
`docs/trunk-link-layer.md` §9 names. Reachable only through `set_bit_rate`: before it,
`bus_.bit_rate` was written only by the private `clear_fault`, which is called with §9's two
constants and nothing else (a control on the file's contents, not a language guarantee).

**Options:** (a) **refuse, at this layer, every rate §9 does not name** — the rate model
gains no third value and the §7 rules keep the domain they are written for; stricter than
`Master`'s rule and subsuming it (both §9 rates have a nonzero byte time), so the property
that rule exists for still holds. (b) Give the rate model a real rate rather than a bit
(per-address stored rates, §7's clear rules rewritten in terms of "the rate this probe went
out at" vs "the rate in use") — a large change, and it needs §7 semantics for a rate §9 does
not define. (c) Leave `set_bit_rate` permissive and have F3 promise never to select a third
rate — an unenforceable obligation guarding a silent, rig-level misbehaviour.

**Recommended:** (a), implemented on `task/578`: `bps != TRUNK_bit_rate && bps !=
TRUNK_bit_rate_fallback` returns, assigning nothing and counting nothing. This is a **stated
divergence** from the contract sentence quoted above, not a silent one; the contract file is
unchanged here (a human-ruling artefact). Two consequences a ruling should address: the
contract's "exactly `Master::set_bit_rate`'s rule" needs amending to "§9's two rates" for
this method, and F3 obligation 3 ("the wire and this tracker set to the layer above's rate
in the same step") becomes unsatisfiable for a rate outside §9 — a caller that selects one
puts the two out of step, which is that obligation's violation and not a state this layer
can represent. `Master::set_bit_rate` itself is untouched: it times bytes, it does not
classify rates, so the 2026-09-06 amendment's recommendation (a) still stands there and its
option (d) — restricting `Master` contractually to §9's two rates — is still unruled and
still not taken.

**Ruling:** pending — human (contract text; `contracts/link-cpp.md` "Health tracker").
**Related:** the 2026-09-06 "Master::set_bit_rate refuses any rate whose byte time truncates
to 0 µs" entry, whose option (d) this is the `HealthTracker`-side analogue of; that entry is
neither amended nor superseded — its subject is `Master`.
**Supersedes:** none.

---

## 2026-09-16 — the late-outcome exception is bounded by the CLEAR, not by the fault at the handout: a stated WIDENING of "a fault-time probe"

**Context:** red team round 3 on PR #651 (#578), finding 1 [HIGH].
`contracts/link-cpp.md` "Health tracker" writes the exception as: outside a fault, the late
outcome — ok or failure — of **a fault-time probe** still outstanding inside its outcome
window and issued at a rate other than the rate now in use moves no state. Bounding it by
"went out while `bus_fault()` was true", recorded at the handout, leaves a hole the rule's
own rationale (round 15 on #530 — never enrol a node on a trunk it has not answered) does
not: `kOutcomeWindowUs` is ~24.6 ms and a whole episode — declare, one alternation probe, a
one-address reference pass, clear — fits inside it. An **ordinary** enrolment probe issued
before the declare therefore survives the episode, and when that episode clears at the
FALLBACK rate (§7's second clear rule, which FR-025/FR-026 leave in place for ever), its
reference-rate answer was applied: §6's `UNENROLLED | ok -> ENROLLED` fired and the node was
`poll_due()` at once, at 115.2 kb/s, on the strength of an answer at 1 Mb/s. It would then
fail back into SUSPECT and re-declare the fault that had just cleared. Demonstrated by "a
probe issued BEFORE an episode does not enrol its node at the rate the clear moved the trunk
to" in `tests/unit/test_link_busfault.cpp`, red before the change.

**Options:** (a) **bound the exception by the clear** — one bit per address
(`BusState::probe_across_clear`), set by `clear_fault()` for every address still owing this
layer an outcome and cleared by `note_probe()` on the next handout to that address.
(b) Leave the bound at the handout and have `set_bit_rate` clear `probe_live` for the probes
its selection strands — same effect for round 1's case, but it also releases a FAULT-TIME
probe the contract's sentence keeps, so it narrows the contract instead of widening it.
(c) Read the contract's "fault-time probe" literally and accept the enrolment above as
correct — rejected: it is the harm the exception exists for, one input to the side.

**Recommended:** (a), implemented on `task/578`. It is a **widening**: the set is "every
probe outstanding when a §7 clear decided the rate in use", a strict superset of the
contract's "fault-time probe", because `!bus_fault()` after an episode is reached only
through `clear_fault` and every fault-time probe still live there takes the bit. So no
outcome the contract's own wording preserves is suppressed; what is added is the ordinary
pre-declare probe. A ruling should either amend the contract sentence to "a probe still
outstanding when a clear decided the rate in use" or say why the pre-declare probe's answer
should be applied at a rate it was not issued at. Not resolved in a code comment: the
divergence is named in `link/health.{hpp,cpp}`, `link/README.md` and here.

**Ruling:** pending — human (contract text; `contracts/link-cpp.md` "Health tracker", the
"Rules:" paragraph).
**Related:** the 2026-09-16 "the rate in use is a ONE-BIT quantity" entry above (same PR,
same contract section, independent question); the 2026-09-13 "no automatic return" ruling,
which is what leaves the fallback rate in use after the clear and so makes this reachable.
**Supersedes:** none.

---

## 2026-09-16 — a rate move by `set_bit_rate` does not strand an outstanding probe; the same move by a clear does. Which of the two is right is a contract question

**Context:** red team round 4 on PR #651 (#578), finding 1 [HIGH]; the review at the same
head (`c6a8d08`) reached the same asymmetry and classified it a follow-up needing a ruling.
`contracts/link-cpp.md` "Health tracker" scopes the late-outcome exception to **a fault-time
probe**. An ORDINARY enrolment probe on a rig with no fault in its history is therefore
outside it, and §6's "any valid response → ENROLLED" applies — which is what the code does.
The trajectory that follows: `next_probe()` hands out a probe at 1 Mb/s; the layer above
selects the fallback rate while it is on the wire (trunk §7's own use case, F3 obligation 3);
the node's 1 Mb/s answer arrives inside `kOutcomeWindowUs` and enrols it; it is `poll_due()`
at once at 115.2 kb/s, a rate it has answered nothing at; being strapped to 1 Mb/s (trunk §2)
it answers no poll, reaches SUSPECT after `TRUNK_suspect_after_failures`, and — as the one
enrolled address — FR-023 declares `BUS_FAULT` on a trunk that never had one. Demonstrated by
"the node enrolled by the two cases above is then polled at the rate the selection moved to,
and can walk to SUSPECT and declare a fault there" in `tests/unit/test_link_busfault.cpp`, a
characterization case: green before and after the run that added it, with a control tracker
whose only difference is that the selection precedes the handout.

The asymmetry: a **clear** that makes the identical move (1 Mb/s probe outstanding, rate in
use moved to 115.2 kb/s) strands that probe and voids its outcome — the entry above, and "a
probe issued BEFORE an episode does not enrol its node at the rate the clear moved the trunk
to". `set_bit_rate` does not. The physics are the same on both sides; only the mover differs.

**Options:** (a) **Leave it** — the contract's "fault-time probe" is read as written and the
enrolment is correct; the trajectory above is F3's to avoid under obligations 2 and 3 (one
`next_probe()` per probe issued, and the wire and tracker moved in the same step), since the
scheduler is what owns probe/outcome ordering and is the only thing that can know a probe is
in flight when it selects. (b) **Widen the exception a second time**, to "every probe
outstanding when the rate in use moved, by a clear or by a selection" — `set_bit_rate` would
`|= probe_live` into `BusState::probe_across_clear` exactly as `clear_fault()` does, the
field renamed to say "the rate in use moved under this probe". The node then stays
UNENROLLED, which self-heals: UNENROLLED addresses are what the enrolment rotation probes,
at the rate now in use, within one rotation. (c) Make the exception asymmetric in the outcome
— suppress an `ok` (no enrolment at a rate the node has not answered) but apply a failure.
Rejected as a recommendation: it re-opens round 1's finding from the other side (a voided
failure and an applied failure blind the table in opposite directions) and no contract
sentence distinguishes the two.

**Recommended:** (b), and **not implemented on `task/578`**. Two reasons, both bounds rather
than judgements about which behaviour is better. It would be a **second** widening of a
contract sentence whose first widening (the entry above) is itself awaiting a ruling, and the
contract is a human-ruling artefact (OPERATING-POLICY §2) — CLAUDE.md's working agreement is
to record a spec ambiguity and implement nothing speculative. And it would require inverting
the assertions of "a selection under an outstanding probe does not suppress that probe's
outcome ..." and "every node that answers a probe enrols ...", two cases added red-first in
this same PR to fix red team round 1's finding 1, which was itself BLOCKING: reversing one
blocking finding's fix to satisfy another is a ruling, not a review fix. A ruling that takes
(b) should say so on both entries at once, since (b) subsumes the bit the entry above
introduces.

**Ruling:** pending — human (contract text; `contracts/link-cpp.md` "Health tracker", the
"Rules:" paragraph and F3 obligations 2/3 under "What F3/F4 need").
**Related:** the 2026-09-16 "the late-outcome exception is bounded by the CLEAR" entry
immediately above — same sentence, same PR; a ruling for (b) here settles that one too. The
2026-09-13 "no automatic return" ruling, which is why the selected rate stays in use.
**Supersedes:** none.

---

## 2026-09-15 — BusStats has two disjoint owners: ruled by design, never summed (#574)

**Context:** `BusStats` (`data-model.md` §8) is produced by two engines — `Master`'s own
instance and `HealthTracker`'s own — each incrementing only the fields it decides:
`Master.discards` and `Master.rate_changes` (one per `set_bit_rate` call it makes — "what the
wire was told"); `HealthTracker.rate_changes` (one per change of the rate *in use* — §7's
declare/alternate/clear rules) and `HealthTracker.bus_faults` (one per declare). `Master`'s
`bus_faults` field and `HealthTracker`'s `discards` field are each declared but never written
by their owner — `Master` decides no faults, the tracker sees no frames. `contracts/link-cpp.md`
"Health tracker" already marked this "pending a ruling" (amended in PR #530), and `spec.md`
FR-011a's singular "a fixed-size counter block … per bus" reads as one block where the
implementation has two. #574 (filed from #530's review) asked for the ruling; enrichment on
2026-09-15 found the question could not be released as a code task until answered, and split
it: this ruling (T3, human), and a follow-up code issue for `HealthTracker::reset_stats()`
once ruled.

A narrower instance of the same question was already on file: the 2026-09-14 entry
"T042 (#60) AC3's `bus_stats().bus_faults` names no receiver, and `Master`'s has no writer",
whose own recommendation is the answer below — ruled together with this entry, not separately,
so the two cannot land in opposite directions.

**Ruling:** human, 2026-09-15. **By design, not an omission: the two `BusStats` blocks are read
and reset separately and never summed.** They answer different questions — `Master`'s block is
what the wire was told and what it decided to discard; `HealthTracker`'s is what the rate in
use did and what it declared — matching the two-counters-two-questions precedent already ruled
for `rate_changes` alone (`contracts/link-cpp.md`, round-3 red team on #523), now generalised to
the whole block. `Master.bus_faults` and `HealthTracker.discards` stay declared-but-unwritten:
neither engine has the information to decide the other's field, and nothing here manufactures a
combined view — F3 (not yet built) is where an aggregated view, if ever wanted, belongs.
`HealthTracker::reset_stats()` does not exist yet; `Master` has one and the tracker does not,
which is the one real asymmetry here (not a ruling question, an implementation gap) — filed as
a follow-up task, T2, dispatchable once this ruling lands, since it is ordinary code-to-contract
work with no ambiguity left once the ruling is recorded.

`spec.md` FR-011a, `data-model.md` §8 and `contracts/link-cpp.md` "Health tracker" are amended
in this same change to say so explicitly, clearing PR #530's "pending a ruling" marker.

**Amends:** none — this is the first ruling on the question; the PR #530 contract marker it
clears was never itself a ruling, only a flag that one was owed. **Supersedes:** none.
**Related:** settles the 2026-09-14 "T042 (#60) AC3…" entry above in the same direction.

---

## 2026-09-16 — #62 (T044) AC2, option B implemented: a standing `bootstrap` job in `ci.yml`

**Context:** the two entries above (2026-09-15, "AC2: the bootstrap grant lifts the denial but
does not mask `cmake`" and its correction "AC2, corroborated by execution") both recommended
**option B** — a CI job that never installs `cmake`, making pipeline.sh's bootstrap g++ fallback
(`stage_build`, `pipeline.sh:218`) a standing gate instead of a one-off dispatch-agent
transcript — and left the choice among A/B/C/D `PENDING — human`. Ruled: option B.

**What "never installs `cmake`" turned out to need**, learned from the entries above's own
correction and not assumed here either: the runner image ships a pre-installed `cmake` (fact
(3), previous entry — `/usr/local/bin/cmake`, separate from anything `apt-get install` would
add at `/usr/bin`). A job that simply omits `apt-get install cmake` still has one on `PATH`. The
new `bootstrap` job (`.github/workflows/ci.yml`) therefore:

1. Installs `tools/requirements.txt` only (the pinned `clang-format` and `pytest`) — no
   `cmake`, no `ninja`.
2. Actively removes every `cmake` found on `PATH` (bounded to 10 attempts, not an unbounded
   `while` — an early draft of this job hung in a sandbox with no `sudo` when a removal failed
   silently; bounding it turns that failure mode into an immediate loud error instead of a
   25-minute timeout).
3. **Asserts** `command -v cmake` then fails, rather than assuming the removal worked — the same
   discipline the entries above applied to "no PATH value fixes this" after it was falsified as
   a universal once already.
4. Runs `./pipeline.sh codegen quality build unit refimpl diffcheck scenarios`, tee'd to a log.
5. Greps that log for `pipeline.sh`'s own tell (`pipeline.sh:223`,
   `"cmake not found -> bootstrap g++ build"`) and fails if it is absent — so a future runner
   image that silently re-adds `cmake` to `PATH` reds this job instead of quietly taking the
   CMake branch and reporting nothing about the path it exists to prove.

Added to `ci-gate`'s required jobs (`needs: [native, bootstrap, esp32, deep-verify, budgets]`)
— a standing gate, not an advisory job, per the "gate" word in option B's own description above.

**Disposes of two open items, as the previous entry predicted:** T049's bootstrap-path half
(`specs/002-trunk-link-layer/tasks.md`, "with `cmake` masked from PATH") now has the CI evidence
it asked a dispatch agent to produce by hand; the quickstart.md walkthrough half of T049 is
untouched by this and remains its own task. AC2 itself: the checkpoint's own criterion asked
whether the bootstrap path builds green with `cmake` masked, which this job now demonstrates on
every PR and on `main` — #62 may cite this job's own green runs as AC2's evidence going forward,
though closing #62 is still a maintainer action, not this entry's.

**Ruling:** human, 2026-09-16. Option B, over A (proves the branch, not the detection `stage_
build` performs — worse once fact (3) above was known), C (amends the criterion rather than
meeting it) and D (a shim-directory PATH grant — yields a transcript per PR, not a standing
gate). Implemented in `.github/workflows/ci.yml`.

**Amends:** none — this is the decision the two entries above left PENDING, recorded here with
its own dated entry per the "supersede by appending, never by editing" rule; their own `Ruling:`
lines are updated to point here rather than restate the decision twice. **Supersedes:** none.

---

## 2026-09-20 — Batch single-purpose governance/workflow-tuning PRs instead of same-day, one-off

**Context:** A delivery-data audit (git history, PR/issue graph, `origin/metrics`
delivery-log.jsonl/task-log.jsonl, and full review-fix/red-team comment bodies) found that of 67
`risk:t3` PRs, 58 (87%) touch `.github/workflows/**` and 18 (27%) touch nothing else —
single-purpose automation edits, each its own CODEOWNERS-gated review cycle. `feature:none` PRs
are 47 of 98 delivery-ledger entries. This is the verified driver of T3/CODEOWNERS review
volume: checked directly against every T3 PR's changed-file list, and 0 of the 67 were triggered
by `specs/**` housekeeping alone, ruling out an earlier hypothesis that `risk-score` over-fires
on spec/doc paths.

**Recommendation:** Batch routine workflow/process tuning into the existing weekly
`continuous-improvement` review (docs/GOVERNANCE.md, "Weekly governance feedback") instead of a
same-day PR per tweak. Keep the same-day fast path for LIVE correctness/security gaps only —
e.g. the `agent-approve`/`review-followups` trigger gaps found and fixed same-day on 2026-09-15
were correctly urgent and should stay so under this recommendation, not be deferred.

**Ruling:** pending — human.

**Supersedes:** none.

---

## 2026-09-21 — A body-only LOW finding costs a PR its whole review-fix budget the same as a code defect; #134's scope rule may need a narrower exception, not a reversal

**Context:** PR #731 (T002, #673) went through all 4 `review-fix` attempts, each round fixing a
real BLOCKING finding — three of the four were PR-**description** corrections (a false
transcript, a stale claim), not code changes; `git diff e8752c4..5d77de0` and
`git diff 7100f25..81dd0b6` are both empty. Round 5 (after the budget was exhausted) found one
more BLOCKING finding, `[LOW]`, again body-only: a wrong `plan.md` line citation. Exhaustion
fired and the PR was labelled `needs-human` — correct per #134's own rule ("false claim... never
deferrable, at any severity"), but the actual fix, once looked at, was a one-line text edit that
took under a minute. Separately (recorded here because it surfaced in the same incident, not
folded into the recommendation below): the round-5 finding was itself **wrong** — the reviewer's
claimed line range (`:118-125` as the "Documentation" tree) did not match the real file content
at that head (`:118-125` is in fact the correct `core/` layout block; verified directly against
`git show <head>:specs/003-host-core-engine/plan.md`). A human caught this only by re-reading the
file instead of trusting the finding; nothing in the loop does that check today.

**This is not the case #134 (2026-09-05) already settled.** That ruling's own example — "a LOW
weakened assertion inside the diff should [block]" — is about a finding that is cheap to *state*
but expensive to *miss*: a weakened test is a real, silent regression if waved through. A wrong
line-citation in a PR description is cheap to state **and** cheap to fix **and** carries no
regression risk if merged unfixed (it misleads a future reader, which matters, but does not ship
a defect) — a different risk shape #134's text does not distinguish. #134 was itself a correction
to an earlier severity-based policy that caused scope creep (PR #128 spent 4 rounds building
unrequested gate machinery); this proposal is not a request to re-litigate that fix, only to add
a narrower carve-out on top of it for a shape of finding #134 was not written against.

**Options:**
(a) **Give a blocking finding whose fix touches only the PR description (no source file in the
diff) one small, separate attempt budget** — e.g. 1 extra attempt, gated on the fix being a body
edit alone (a check the loop can already make: every round-fix comment so far states whether
`git diff` is empty). Code-touching fixes keep the existing 4-attempt budget and #134's
always-blocks rule untouched. Narrowest change; leaves #134's actual holding (severity does not
excuse a real defect) completely alone.
(b) **On exhaustion, if every remaining BLOCKING finding is `[LOW]` and body-only, apply the
literal fix the finding already proposes and re-verify once, instead of escalating** — the
exhaustion handler already has the finding's own text (review comments name the "smallest fix");
mechanical, no new agent judgement. Slightly more automation than (a); same scope limit (never
touches source).
(c) **No change — keep the current rule.** `needs-human` here cost a human under a minute once
looked at directly; the alternative (an unbounded or extended retry budget) is exactly the shape
of risk #134 itself was written to close off (PR #128's scope creep came from a loop that kept
trying). The cheapness of THIS instance's fix is not evidence the general case is cheap.
(d) **Require the fixer (or a dedicated check) to independently re-verify a "false claim" finding
against the real file before accepting it as blocking**, separately from (a)/(b)/(c) — this is
what would have caught round 5's own error and is a reviewer-reliability fix, not a scope-policy
fix; worth doing regardless of which of (a)–(c) is chosen, since an unverified false-claim finding
can now cost a PR its terminal `needs-human` state on the strength of a hallucination.

**Recommended:** (d) always, plus (a). (d) directly addresses what actually happened in this
incident — the finding that triggered escalation was wrong, and nothing checked it — and is
lower-risk than either (a) or (b) alone would be without it (an unverified LOW body-claim could
otherwise consume a bonus attempt or an auto-applied fix on a hallucinated problem, same failure
mode one level down). (a) over (b): a fresh, bounded verification round is more legible in the PR
history than a mechanical self-edit with no independent check, and matches the loop's existing
pattern of pushing an empty commit so reviewers re-read the corrected body.

**Ruling:** ADOPTED (human, 2026-09-21). Both (d) and (a), as recommended.
- (d) implemented in `claude-review.yml` and `red-team.yml`'s attack-pr prompt: a "false claim"
  finding must be personally re-verified against the real file content before it is posted.
  Not applicable to `red-team.yml`'s separate scheduled protocol-scan prompt, which carries no
  BLOCKING/false-claim classification at all.
- (a) implemented as a body-only exception, not a separate attempt-budget state machine: a fix
  whose diff touches no source file (`git diff --name-only`, computed by a new `source_diff`
  step in `review-fix.yml`'s `fix` job) does not spend a `review_fix_max_attempts` slot —
  `tools/ci/agent-noop.js`'s `finalize` returns the spent `review-fix-<n>` label instead of
  leaving it counted, reusing the same `dropLabel` path the no-op case already used. #134's own
  rule is untouched: a false claim (once verified per (d)) still always blocks, at any severity
  — only the ATTEMPT BUDGET stops being charged for fixing one. Fails CLOSED throughout: an
  absent or unreadable `SOURCE_CHANGED` signal counts the attempt exactly as before this ruling.
  Tested: `tests/workflows/agent_noop_harness.js` (5 new cases) and
  `tools/refimpl/test_workflow_scripts.py` (unchanged, still green).

**Related:** the 2026-09-05 "#134" entry above (this is a narrow exception on top of it, not a
reversal); the 2026-09-12 "#134 guardrail 2" entry (a prior narrowing of the same ruling, for
FOLLOW-UP filing rather than BLOCKING routing — same pattern, different half of #134).

**Amends:** none. **Supersedes:** none — additive to #134, not a replacement for it.

## 2026-09-21 — `BP_SLOT_MAP` wire format (R-01): reconciling the cap with F10's `max_l3_payload` split

**Context:** `specs/003-host-core-engine/research.md` R-01 and `contracts/bp-slot-map.md`
defined `BP_SLOT_MAP`'s response payload — `u8 slot_count` plus two `ceil(slot_count/8)`-byte
bitmaps (`occupied`, `changed`) — as a *recommended default, ruling pending* (this file's
working agreement: implement nothing speculative, proceed on a safe default). The contract
computed its cap, `limits.bp_slot_map_max_slots = 248`, against the payload limit that existed
when it was written (`LIMIT_max_l3_payload = 64`). #154 (2026-09-21, this file's own
"#110 rulings" entries) split that single limit into `max_l3_message` (64, unchanged — the L2
frame budget) and a new, smaller `max_l3_payload` (59 — 64 minus the 5-byte L3 header), and
separately named `limits.max_slots_per_backplane: 16` (F12) — a *different* concept (the
reference backplane's own physical slot count, spec §5) that this task's own issue (#676, AC1)
flagged as a possible naming collision with the contract's `bp_slot_map_max_slots`.

**Reconciliation (implemented in #676, the same PR/commit that adds the payload):**

1. **The two symbols are not a collision — they measure different things, and both are kept.**
   `limits.max_slots_per_backplane` (16) is design guidance: the largest reference backplane
   spec §5 describes. `limits.bp_slot_map_max_slots` is the wire protocol's own representable
   ceiling — necessarily larger, so a future backplane bigger than the reference design stays
   protocol-legal without a wire-format change. Both are named in the YAML with a comment
   cross-referencing the other, so a future reader does not have to rediscover this.
2. **The value moves from 248 to 232**, recomputed against the corrected `LIMIT_max_l3_payload`
   (59, not 64): the largest `slot_count` such that `1 + 2 × ceil(slot_count / 8) <= 59` is
   232 (`1 + 2×29 = 59`); 233 needs `1 + 2×30 = 61 > 59`. The contract's own arithmetic pattern
   is preserved exactly, only the input limit changed. Derivation restated in the YAML comment,
   not left implicit.
3. **AC3's codegen question is resolved by *not* extending `tools/codegen.py`.** The generator's
   `bytes` field type is a bound-computation aid (`_bounds()` sums fixed-width fields and adds a
   tail), not a code generator for the hand-written `l3_payload.cpp`/`omgp_l3.py` codecs — those
   always implement the real encode/decode logic by hand regardless of the YAML shape. Modelling
   `response` as `slot_count: u8` plus one combined trailing `bitmaps: bytes` field (bound
   `max: 58`, i.e. two 29-byte bitmaps back to back) produces byte-identical wire bytes and the
   correct `resp_min`/`resp_max` (1 / 59) without a new derived-length field form that would have
   no other consumer. The hand-written codec still treats the wire bytes as two logically
   separate `occupied`/`changed` bitmaps, exactly as `contracts/bp-slot-map.md` specifies —
   only the YAML's bound-computation model is collapsed, not the actual codec or the wire format.
4. **AC10: both pre-existing opaque golden vectors for this opcode are regenerated in this
   commit** (`msg_bp_slot_map_req.json`, `msg_bp_slot_map_resp.json`) — their previous bytes were
   `l3::OpaquePayload` passthrough content that is no longer a legal `BP_SLOT_MAP` response the
   moment the payload stops being opaque (rule 9: regenerated with the reason stated in the
   commit message, never hand-edited). The new `msg_bp_slot_map_resp_full_occupancy` vector
   (`slot_count = 232`, every bit set — the corrected size boundary) is added alongside them.

**Ruling:** *proceeding on this reconciliation as the recommended default, per the working
agreement (`CLAUDE.md` "When a spec ambiguity blocks you... proceed only if a safe default
exists") — ruling pending, human review at the #676 PR.* Nothing here is a new design decision
beyond what R-01 and #154 already established; it is arithmetic and a codegen-scope choice
flowing from combining rulings already made.

**Related:** the 2026-08-28 "Backplane opcode payloads" entry above (superseded **for
`BP_SLOT_MAP` only** — `BP_POWER`/`BP_ROUTE` remain opaque, that entry's reasoning for them is
unchanged); the 2026-09-21 "#110 rulings" entries (F10, F12 — the two limits this entry
reconciles).

**Amends:** none. **Supersedes:** the 2026-08-28 "Backplane opcode payloads" entry, for
`BP_SLOT_MAP` only.

## 2026-09-21 — `BP_SLOT_MAP`: PAYLOAD_FIELDS overclaim correction, and two questions the
above entry did not actually rule on

**Context:** PR #773 (implementing the entry above) went through two adversarial review/red-team
rounds. Three things came out of them that this append records rather than silently folding
back into the entry above (append-only; that entry's own text is unchanged).

**1. Correction to item 3 above.** Item 3 said modelling `BP_SLOT_MAP.response` as one combined
`bitmaps: bytes` field meant "only the YAML's bound-computation model is collapsed, not the
actual codec or the wire format" — implying nothing externally visible was lost. That is false:
`tools/codegen.py` also emits `PAYLOAD_FIELDS`, contracted by
`specs/001-protocol-foundation/contracts/generated-constants.md` as a documented
machine-readable per-opcode field schema. The collapsed model erases the real `occupied`/
`changed` split and the `len == ceil(slot_count/8)` relationship from that published schema, not
just from an internal bound computation — a consumer generating code from `PAYLOAD_FIELDS` alone
gets a decoder that is wrong for this opcode. The engineering choice in item 3 (not extending
`codegen.py` for a one-consumer derived-length field form) still stands; the claim that nothing
is lost does not. Corrected in `protocol/omgp-protocol.yaml`'s comment on the `bitmaps` field
(PR #773, `a22187a`).

**2. Open question, not yet ruled: does `bp_slot_map_max_slots` (232) conflict with F12's
adopted ruling?** F12 (this file, 2026-09-21 "#110 rulings"): *"`BP_SLOT_MAP` ... must respect
the cap [`limits.max_slots_per_backplane`, 16]."* The entry above introduces a second, larger
cap (232, the largest `slot_count` whose wire encoding fits `max_l3_payload`) and asserts the
two are "not a collision" because they measure different things — but that assertion is this
same entry's own reconciliation, made by the agent that also implemented it, not a human ruling
on whether F12's "must respect the cap" already settled the question the other way. Failure
scenario if 232 stands unruled: a backplane may legally claim `slot_count` up to 232, letting one
backplane's `BP_SLOT_MAP` response occupy far more of the module id space
(`ADDR_module_min..ADDR_module_max` = 112 ids) than F12's adopted reasoning ("without a cap a
backplane can claim the whole node-id space for its slots") intended to prevent. No code in
`core/` reads `slot_count` yet (`reconcile_slot_map()` is T018, unbuilt), so nothing is harmed
today; T018 will be written against whichever cap stands. **Options:** (a) bind `slot_count` to
`limits.max_slots_per_backplane` directly and drop `bp_slot_map_max_slots`; (b) a human
explicitly amends F12 here — "must respect the cap" narrowed to "must respect its own wire cap,
which may exceed the reference-design capacity" — with the reasoning for allowing headroom
recorded, before the docs/YAML text that recorded the original constraint is left rewritten
without it. **Recommendation:** (b), since the headroom reasoning (a future backplane class
larger than the reference design should not need a wire-format break) is real, but it is a
choice, not an already-adopted position — recorded here as unruled per this file's working
agreement, not implemented as if ruled.

**3. Open question, not yet ruled: is `BP_SLOT_MAP` actually `idempotent: true`?** Red team (PR
#773 round 1, finding 2) built a reproducer: a backplane implementing `changed` exactly as
`contracts/bp-slot-map.md` defines it — "differs from the backplane's own last-reported state
... regardless of who polled it" — advances that reference point on every response it *sends*,
whether or not the host receives it. Two identical requests (a poll whose response was lost,
followed by a fresh poll next superframe, not a same-L2-sequence retry) then do not produce
identical responses: the second's `changed` silently omits whatever the first (lost) response
would have reported. `GET_EVENT` has the same drain-on-read property and is honestly flagged
`idempotent: false` with a `replay-safe via L2 seq replay buffer` qualifier
(`protocol/omgp-protocol.yaml`); `BP_SLOT_MAP` claims `idempotent: true` outright. `occupied` is
unaffected (it is absolute state, always re-converges); only the `changed` edge signal can be
lost this way — reachable per `link/responder.hpp`'s own documented note that replay suppression
does not cover a fresh, differently-sequenced request. No code implements a backplane's
`changed` state yet, so this is a design question, not a demonstrated field bug. **Options:**
(a) flag `BP_SLOT_MAP` `idempotent: false` with the same `GET_EVENT`-style qualifier; (b) redefine
`changed` against a reference point that does not advance on an unacknowledged send (e.g. only
when the host's request sequence itself advances in a way the backplane can observe as
acknowledgment — mechanism not designed); (c) accept the loss as bounded and documented (occupancy
itself is never wrong, only a same-slot swap's evidence can be missed) and mark it explicitly
rather than claim idempotency. **Recommendation:** (a) — cheapest, honest, and `reconcile_slot_map()`
(T018) can then be written to poll for absolute `occupied` state and treat `changed` as a hint
rather than a trustworthy delta, matching how the host already must treat `GET_EVENT`.

**Ruling:** ADOPTED (human, 2026-09-22). Both recommended options, as recommended.
- **Item 2, option (b):** F12 (this file, 2026-09-21 "#110 rulings") is hereby AMENDED — its
  "must respect the cap" is narrowed from "the cap = `limits.max_slots_per_backplane`" to "must
  respect its own wire cap (`limits.bp_slot_map_max_slots`), which may exceed
  `max_slots_per_backplane`'s reference-design capacity." Reasoning adopted: a future backplane
  class larger than the 8-16-slot reference design should not require a wire-format break;
  `limits.max_slots_per_backplane` (16) remains the reference-design *guidance* value, and
  `limits.bp_slot_map_max_slots` (232) the *protocol* ceiling — the two were always meant to
  answer different questions, this ruling just makes that a decided position rather than an
  agent's own reconciliation. No YAML/code change: `bp_slot_map_max_slots: 232` already
  implements this. `docs/protocol-l3.md`/the contract's existing "distinct from
  `max_slots_per_backplane` ... deliberately exceeds" wording now states the ruled position, not
  an unruled default.
- **Item 3, option (a):** `BP_SLOT_MAP` is flagged `idempotent: false` with a `GET_EVENT`-style
  qualifier, implemented in PR #773. `occupied` stays trustworthy (absolute state, always
  re-converges); `changed` is documented as a best-effort hint a lost response can silently
  drop, never a guaranteed delta — `reconcile_slot_map()` (T018, not yet written) must be built
  against that reading, the same way existing code already treats `GET_EVENT`.
- Item 1 was already implemented (PR #773, `a22187a`).

**Related:** the entry directly above (this one's item 1 corrects its item 3; items 2 and 3 are
new, not previously filed as their own entries). F12, 2026-09-21 "#110 rulings".

**Amends:** none (append-only; item 1 corrects a claim in the entry above by addition here, not
by editing it). **Supersedes:** none.

---

## 2026-09-23 — MockL3Node: an opcode class with no step ever scripted, and how SilenceStep/ErrorStep are targeted

**Context:** T012/T013 (#683/#684), one dispatch unit.
`specs/003-host-core-engine/contracts/mock-l3-node.md` gives nine step structs and one
consumption rule — "steps consumed in order per opcode class ... An exhausted script answers the
next request with whatever the last step of its kind specified (steady-state, not
silence-by-default)". Two things it does not say, both of which the double must decide before a
single line of it runs:

**(a) An opcode class with NO step of its kind ever scripted.** The contract covers an
*exhausted* class (steady state) but not an empty one — there is no "last step of its kind" to
repeat. F2's own `contracts/mock-wire.md` does state its equivalent ("an exhausted **or unset**
script behaves as `Respond` with `delay_us == TRUNK_T_turn_min_us`"), so the gap is specific to
this contract rather than a shared convention a reader could carry across. It is reachable by any
`CoreEngine` test whose script covers some opcodes and not others — e.g. a discovery script with
an `IdentifyStep` and a `DescChunkStep`, polled `GET_STATUS` by the superframe scheduler.

**(b) `SilenceStep` and `ErrorStep` name no opcode.** The other seven kinds map 1:1 onto an
opcode class (`IdentifyStep` → `IDENTIFY`, `StatusStep` → `GET_STATUS`, …), so "per opcode class"
locates them exactly. These two answer *any* opcode, so per-class cursors alone do not say which
class consumes one, nor whether a consumed one becomes that class's steady state. Four opcodes
(`PING`, `SET_BYPASS`, `BP_POWER`, `BP_ROUTE`) have no step kind at all, so they can only ever be
answered by one of these two or by (a)'s default.

**Options — (a):** (i) `ErrorResp` with `ERR_UNKNOWN_OPCODE` (0x01); (ii) silence, i.e. let the
driving `Master` time out; (iii) a named fault, refusing the request as a script bug; (iv) some
per-class "empty" answer (an all-zero `StatusBlock`, an empty `ReadDescResp`, …).
**Options — (b):** (1) wildcards: the first request of ANY class that reaches the step in script
order consumes it, exclusively, and it becomes that class's steady state; (2) a separate global
"fault queue" consulted before every class's own cursor; (3) refuse them unless the script's
remaining steps are all of one class, i.e. make the author disambiguate.

**Recommended:** (a)(i) and (b)(1).

(a)(i): silence is the one behaviour `SilenceStep` exists to express, and (ii) would make an
*unscripted* class indistinguishable on the wire from a deliberately mute node — a test whose
script forgot a kind would then read as a timeout test that passes for the wrong reason. (iii) is
wrong because an unscripted opcode is not necessarily an error in the *test*: `CoreEngine`
legitimately polls opcodes a focused script does not care about, and a fault would make every
such case unwritable. (iv) invents wire content no artefact names. `ERR_UNKNOWN_OPCODE` is also
what a real node answers for an opcode it does not implement (`docs/protocol-l3.md` §3.1), so a
`CoreEngine` reading it is exercising a path it must handle anyway. **One exception, on the
protocol's own terms:** `GET_EVENT` is *not* given this default — §3.1/§3.4 define `NONE` (0x00)
as the answer to a `GET_EVENT` on an empty queue, so it is the one opcode with a protocol-stated
"nothing to report" response, and an unscripted event queue is simply empty. (This also makes
`EventStep`'s own steady state fall out of the queue being drained, which is the contract's
stated exception to the last-step-repeats rule.)

(b)(1): it is the reading that keeps "in order" meaning what it says — `{StatusStep S,
SilenceStep}` answers `S` and then goes quiet, which is how a fault is written into a sequence.
(2) inverts that: a wildcard anywhere in the script would pre-empt the first request whatever its
position, so the same script would answer silence *first*. (3) costs expressiveness for no
safety: the contract's own step table is a flat per-address array, not a per-class one. Making a
consumed wildcard the steady state of the class that took it is the contract's exhaustion rule
applied unchanged — and applying that rule PER CLASS (rather than once for the whole script) is
what stops one class going quiet from silencing every other class's answers too.

**Implemented as recommended in T012** (`tests/support/mock_l3_node.cpp`: `take_step()` for (b),
`answer()`'s `step == nullptr && cls != OpClass::Event` arm for (a), `build_event()` for the
`GET_EVENT` exception). Pinned by `tests/unit/test_mock_l3_node.cpp`: "an opcode class with no
step ever scripted answers ERROR/ERR_UNKNOWN_OPCODE, never silence" (three sections: a class the
script never mentions, an opcode no step kind can answer at all, a node with no script), "steps
are consumed in order PER OPCODE CLASS…" (both interrogation orders) and "EventStep's steady
state is no event…". A ruling for (a)(ii)/(iii) replaces that first case and the `answer()` arm;
a ruling for (b)(2)/(3) replaces `take_step()`. `contracts/mock-l3-node.md` is a human-ruling
artefact and is **not** edited here.

**Also implemented, as the safe default #683's own acceptance criterion names** (not a separate
question, recorded here so a reader finds both in one place): a `READ_DESC` whose `offset` is at
or past `DescChunkStep::blob_len` is answered with a **zero-length chunk**, never an invented
error response — the contract says `DescChunkStep` "answers every READ_DESC against this blob,
honouring the request's own offset/max_len" and stops there. **Ruling: pending** on this too.
Pinned by "an offset at the end of the blob answers a zero-length chunk, never an over-read".

**Ruling:** PENDING — human (contract text;
`specs/003-host-core-engine/contracts/mock-l3-node.md`, its step table against "steps consumed in
order per opcode class" and the exhausted-script sentence).

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-01 "MockWire (T010) design
choices…" entry, item (2) (F2's own wildcard-ordering question, ruled 2026-09-03 — the closest
precedent, for a byte-level double with a different script shape), and the 2026-09-15 "A
`Kind::Babble` step in the 0xFF wildcard script" entry (the same class of question: a step kind
whose scope the contract leaves unstated).

## 2026-09-23 — MockL3Node: a consumed wildcard is the whole NODE's disposition, not one class's

**Context:** the same dispatch unit (T012/T013, #683/#684), correcting the entry immediately
above after the red-team pass on PR #793 exhibited the cost its own reasoning did not weigh.

That entry recommends (a)(i) — a class with no step of its kind answers `ERR_UNKNOWN_OPCODE` —
and (b)(1) — `SilenceStep`/`ErrorStep` are wildcards, consumed exclusively by the first class
that reaches them. **Taken together those two produce a node scripted `{SilenceStep}` that
answers a real `ERROR` frame to seven of the eight opcode classes**, because the wildcard is
consumed by whichever class arrives first and every other class then falls to (a)(i). The entry
argues one direction of the error only ("(ii) would make an *unscripted* class indistinguishable
on the wire from a deliberately mute node"); the reverse — a *deliberately mute* node
indistinguishable from a live one — is the same confusion pointing the other way, and it lands on
the one thing the double exists to measure. `contracts/mock-l3-node.md` gives `SilenceStep` as
"node/backplane does not answer at all (timeout)", with no opcode named, so the implemented
reading also diverged from the contract's plain words.

**Options:** (A) keep (a)(i) unchanged and document the `{SilenceStep × 8}` idiom — one wildcard
per `OpClass` — as the way to write a mute node; (B) take (a)(ii), silence, for every unset
class; (C) a class with no step of its **own kind** falls back to the last wildcard this node has
consumed, if any, and only a class with neither answers `ERR_UNKNOWN_OPCODE`.

**Recommended and implemented: (C).** (A) leaves the natural script reading a trap, and pins a
workaround no artefact names. (B) is what the entry above rejects, for the reason it gives: a
script that simply forgot a kind would read as a timeout test passing for the wrong reason. (C)
keeps that rejection intact — with no wildcard anywhere in the script, an unscripted class still
answers `ERR_UNKNOWN_OPCODE`, loudly — while making the two class-less kinds mean what their own
contract text says: a wildcard names no opcode, so consuming one is a statement about the node.
The consumption rule of (b)(1) is **unchanged**: a wildcard is still taken, in script order, by
the first class that reaches it, so `{StatusStep S, SilenceStep}` still answers `S` and then goes
quiet. A class **with** steps of its own kind never reaches the fallback, so this is a default for
the unscripted, never an override of the scripted — the property the entry above calls "what
stops one class going quiet from silencing every other class's answers too" still holds for every
class the script mentions. `GET_EVENT`'s §3.4 `NONE` default is unchanged for a node that has
consumed no wildcard, and a mute node is now mute to `GET_EVENT` as well, which is what a node
that "does not answer at all" does.

**Implemented in T012** (`tests/support/mock_l3_node.cpp`: `NodeState::last_wildcard`, set in
`take_step()` and consulted in `answer()` before the `ERR_UNKNOWN_OPCODE` arm). Pinned by three
cases in `tests/unit/test_mock_l3_node.cpp`: "a node scripted with one SilenceStep is mute to
EVERY opcode class…" (four classes through a real `Master`, `bytes_scheduled() == 0`), "an
ErrorStep node answers EVERY opcode class with the step's own code…" and "a consumed wildcard
never hijacks a class that has a step of its own kind…". The existing case "an opcode class with
no step ever scripted answers ERROR/ERR_UNKNOWN_OPCODE, never silence" is unchanged and still
passes — none of its three scripts contains a wildcard.

**Also implemented, not a ruling question** (recorded so a reader finds the double's behaviour in
one place): two answers whose wire windows overlap — two requests in flight at once, which trunk
§3 does not permit — are a **named refusal** (`enqueue_frame()`), not two frames merged
byte-by-byte into a stream no `Deframer` can read. And a retry (same L2 seq, `ctrl.retry` set) is
answered from a per-node single-frame replay buffer and consumes no step: that one is not an
ambiguity at all but `docs/trunk-link-layer.md` §7 stated outright, and the first implementation
simply missed it.

**Ruling:** PENDING — human, together with the entry above (same contract text;
`specs/003-host-core-engine/contracts/mock-l3-node.md`). A ruling for (A) or (B) replaces
`answer()`'s fallback arm and the three cases above, nothing else.

**Amends:** none. **Supersedes:** the (a) half of the 2026-09-23 "MockL3Node: an opcode class
with no step ever scripted, and how SilenceStep/ErrorStep are targeted" entry immediately above —
its (b) half (wildcard consumption order) stands unchanged, as does its `READ_DESC`
zero-length-chunk note. **Related:** the 2026-09-01 "MockWire (T010) design choices…" entry,
item (2).

---

## 2026-09-24 — #66 (T048) AC2: `stage_quality`'s clang-tidy branch is unreachable from a dispatch job, and is gated nowhere in CI

**Context:** #66 (T048) AC2 asks that `./pipeline.sh quality` pass "on a machine with
`clang-format` and `clang-tidy` present and `build/native/compile_commands.json` generated —
neither the clang-format nor the clang-tidy branch in `stage_quality` is silently skipped". The
dispatch job satisfies the *preconditions* but cannot reach the *branch*, and neither can CI.
This is a recurring-process question, **not** a blocker on T048: the clang-tidy run itself was
done interactively by the maintainer at `072be3a` and pasted on #66 (9 sources, exit 0, no
output), and that is the same tree this task's branch carries. What follows is about who can
produce that evidence next time, and whether anything gates it.

**Measured this run, on `task/66` at `072be3a` (tree identical to `main`):**

1. **The preconditions hold here.** With `build/native` present, `./pipeline.sh quality` printed
   `quality: clang-tidy not run on CI (opt-in: OMGP_CLANG_TIDY=1; unpinned, cache-dependent
   build tree)`. That is the `tidy_ready == 1` arm of `pipeline.sh:207` — it is printed **only**
   when `command -v clang-tidy` succeeds *and* `build/native/compile_commands.json` exists
   (`pipeline.sh:199`). *Demonstrated by execution*, and discriminating: the other arm
   (`pipeline.sh:210`, "needs clang-tidy on PATH and a cmake build tree") is what a missing
   binary or missing build tree prints, and it is what this same command printed **before** the
   `build` stage ran. So clang-tidy is installed on the dispatch runner; only the opt-in is
   missing.
2. **The opt-in is refused by the allow-list.** `OMGP_CLANG_TIDY=1 ./pipeline.sh quality` and
   `env OMGP_CLANG_TIDY=1 ./pipeline.sh quality` were both denied — *demonstrated by the two
   denials in this run*. `agent-dispatch.yml:178` grants exactly `Bash(./pipeline.sh*)` and
   `Bash(PATH=/usr/bin:/bin ./pipeline.sh*)`; a bare `./pipeline.sh*` prefix does not admit any
   `VAR=`- or `env`-prefixed invocation, which is the same wall #62 hit for `PATH=` on
   2026-09-15 and #58 hit for `tools/mutate.sh` on 2026-09-12. The bare binary is not granted
   either, so `clang-tidy` cannot be invoked directly, and `find … -exec clang-tidy` is refused
   as an executing `find`.
3. **Nothing in CI sets `OMGP_CLANG_TIDY`.** `grep -rn OMGP_CLANG_TIDY .github/ tools/ docs/
   specs/` matches only `tools/refimpl/test_quality_stage.py` (lines 88, 242, 245–246), which
   *tests* the flag's two behaviours in a fake tree — it does not run clang-tidy over this
   repo's sources. *Demonstrated by that grep over the current tree*; this is a statement about
   the repo's present contents, a control, not a guarantee. Consequence, *proved by
   construction* from `pipeline.sh:204`: on every CI job (`GITHUB_ACTIONS` set, flag unset) the
   clang-tidy branch is skipped, so **no automated run anywhere — CI or dispatch — has ever
   analysed `core/ link/ l3/` with clang-tidy.** Every clang-tidy result this repo holds is a
   human's local transcript. `pipeline.sh:197` already says as much for the pre-#135 state
   ("Pinning it and making it a CI gate is a separate decision"); this entry is that decision
   coming due, now that a task's acceptance criterion depends on it.

**Why the workaround used here does not generalise.** T048 closed because the maintainer ran the
command by hand and pasted it. That works when the task's diff is empty and a human is already
in the loop. It does not work for the next `link/`- or `core/`-touching PR, where a clang-tidy
finding would be introduced by the diff and nothing would notice: the criterion would be
discharged, if at all, by a transcript nobody is obliged to produce.

**Options.**

- **A. Grant the literal prefix** `Bash(OMGP_CLANG_TIDY=1 ./pipeline.sh*)` in
  `agent-dispatch.yml`, alongside the `PATH=` grant #617 added for #62. Cheapest; an exact
  literal, not a pattern over the env value (the `gh pr edit*` lesson). Lets a dispatch job
  produce the transcript itself. Yields a **transcript, not a gate** — the same trade the #62
  entry weighed for its option D.
- **B. Run it as a CI gate:** set `OMGP_CLANG_TIDY=1` on the native job's `pipeline.sh`
  invocation, after `build` has produced `compile_commands.json` in the same job. This is the
  durable answer, and it is what makes AC2-shaped criteria self-discharging in future. It
  requires **pinning clang-tidy** the way `tools/requirements.txt` pins `clang-format==23.1.1`
  — without a pin the gate reds whenever the runner image's analyser moves, which is exactly
  the failure mode the `clang-format` pin exists to prevent. A pin is a toolchain decision,
  GOVERNANCE §1, human ruling.
- **C. Status quo** — a human pastes the run per task, as on #66. No artefact change; the gap
  in (3) stays open and unlabelled.

**Recommendation: B, with A as the cheap unblocker in the meantime** — the same shape as the
#62 entry's "B over D" reasoning: A yields a transcript per dispatch, B yields a standing gate.
They are not exclusive; A alone does not close (3). If only one is taken, take B. Not
implemented here: both are workflow/toolchain edits, which `agents MUST NOT` make unattended
(`docs/OPERATING-POLICY.md` §2) and which #66 puts explicitly out of scope.

**Ruling:** PENDING — human (workflow allow-list edit and/or a clang-tidy pin; GOVERNANCE §1,
"New dependency / toolchain bump").

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-15 "#62 (T044) AC2,
corroborated by execution…" entry (same allow-list wall, `PATH=` instead of `OMGP_CLANG_TIDY=`;
its option D is this entry's option A in another guise) and the 2026-09-12 entry "T040's 'local
mutation run': an empty diff scope discharges it, and the criterion is the defect" (#58 — the
same shape again: an acceptance criterion whose tool, `tools/mutate.sh`, is outside the dispatch
allow-list).

---

## 2026-09-27 — `LifecycleEvent::module_event_detail` (data-model.md §7) is a borrow that §8a's deferred delivery outlives; where do the detail bytes live?

**Context:** `specs/003-host-core-engine/data-model.md` §7 fixes
`LifecycleEvent::module_event_detail` as `const uint8_t*` + `uint8_t len` — the shape of
`l3::Bytes` (`l3/l3_types.hpp:47-50`), which is what `l3::GetEventResp::detail`
(`l3/l3_types.hpp:101-105`) is: a non-owning view into the transaction's receive buffer. §8a then
makes `LifecycleEvent` a queued value: `run_superframe()` pushes onto
`Ring<LifecycleEvent, LIMIT_max_nodes>` and only `CoreEngine::drain_callbacks()` delivers it,
arbitrarily later — that deferral is exactly what makes spec FR-021 ("the scheduler proceeds
regardless of how long the application takes") true by construction. The two sections are not
jointly satisfiable for `ModuleEvent` as written: an event enqueued holding the decoder's view is
drained after later superframes have reused that buffer. Demonstrated adversarially on PR #821
(red-team round 1 at `eb396a8`) with a reproducer built from the shipped `LifecycleEvent` and
`Ring` alone: ASan reported `heap-use-after-free` on the drained `module_event_detail`. No
protocol violation is needed — a module that reports a `GET_EVENT` detail payload every superframe
is the whole trigger. Neither section says who owns the bytes, so `core/` cannot settle it: T011
(#682) declares types only and has no engine, and §7's field shape is normative.

**Not implemented here.** T011 ships the §7 shape unchanged; PR #821 adds the labelled lifetime
precondition to `core/core_types.hpp` (the `LIFETIME of module_event_detail` block above
`struct LifecycleEvent`) stating that the enqueuer must already own the bytes past drain, and that
the pointer is valid only for the duration of the `on_lifecycle` call. That is an **assumed**
precondition on T015, not a property the compiler or any test checks: nothing in `core/` copies
detail bytes today.

**Options.**

- **A. An engine-owned detail arena alongside the §8a rings.** `CoreEngine` keeps a
  fixed-capacity byte arena (no allocation, CLAUDE.md rule 5); enqueue copies the decoded detail
  into it and rewrites `module_event_detail` to point there; `drain_callbacks()` releases the span
  after the callback returns. Keeps §7's field shape and `sizeof(LifecycleEvent)` exactly as the
  normative artefact has it; costs one copy per drained event and one arena-full policy (drop the
  detail, or drop the event — itself a sub-question, and the drop wants counting the way §8a
  counts `dropped_deliveries_`).
- **B. An inline fixed detail array in `LifecycleEvent`.** `uint8_t module_event_detail[K]` with
  `K` a generated bound. Self-contained, no arena and no release step, safe by construction rather
  than by precondition — but it amends §7, and it inflates every queued event by `K` bytes across
  a `LIMIT_max_nodes`-entry ring whether or not that event is a `ModuleEvent`. There is no
  `detail`-specific limit symbol in `protocol/omgp-protocol.yaml` today, so `K` is itself a
  protocol edit or an unpinned literal — the latter against CLAUDE.md rule 4's spirit.
- **C. Deliver `ModuleEvent` details out of band.** Keep the queued event metadata-only
  (`event_type`, `remaining`, `len`) and let the application re-read the detail. Cheapest struct,
  but the bytes are gone by then — `GET_EVENT` is consuming, so this loses data and breaks spec
  FR-022's report content. Recorded to be rejected explicitly, not because it is close.
- **D. Status quo + precondition only** (what #821 ships): the header states the obligation and
  T015 is trusted to meet it. The hole is then one review away from real code, with no mechanism
  behind it.

**Recommendation: A**, with the arena-full policy ruled at the same time (recommend: deliver the
event with `module_event_detail = nullptr`, `len = 0`, and count the truncation separately from
`dropped_deliveries_` — a dropped detail is not a dropped notice). A keeps the normative §7 shape,
keeps the ring element small, and turns the precondition #821 documents into something
`tests/unit/test_core_callback_queue.cpp` (T014) can actually assert: enqueue a detail, overwrite
the receive buffer, drain, compare bytes. B is the only option that is safe with no precondition
at all, and is the right answer if a `detail` limit symbol is added to the YAML for other reasons;
it should not be adopted just to close this.

**Ruling:** PENDING — human, with T015 (#684): this is a `data-model.md` §7/§8a amendment plus,
under option B, a `protocol/omgp-protocol.yaml` limit — both human-ruling artefacts
(`docs/OPERATING-POLICY.md` §2, §3). T011 is unblocked meanwhile because no code reads the field
yet and the safe default (the labelled precondition) costs nothing to replace.

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-21 "`BP_SLOT_MAP` wire format
(R-01): reconciling the cap with F10's `max_l3_payload` split" entry (same pattern — a data-model
shape whose bound lives in the YAML, not in `core/`).

---

## 2026-09-27 — `core/`'s `-fno-rtti` (CLAUDE.md rule 5) and the native preset's UBSan `vptr` check are mutually exclusive once `core/` has a polymorphic class

**Context:** `core/CMakeLists.txt`'s T001 note (#672) planned for T015 to attach
`-fno-exceptions -fno-rtti` to `omgp_core` when its first source landed, "the same
INTERFACE-then-STATIC path `link/CMakeLists.txt` took", making CLAUDE.md rule 5's "no exceptions,
no RTTI" compiler-enforced for `core/`. That works for `link/` because none of its `-fno-rtti`
translation units defines the key function of a class a *test* TU instantiates. `core/`'s first
class breaks it: `CoreEngine` derives from `link::HealthListener` (`research.md` R-03 —
"`CoreEngine` *is* the `link::HealthListener`"), so it is polymorphic, and its key function
`on_notice()` is defined in `core/core_engine.cpp`. Under `-fno-rtti` that TU emits no typeinfo,
while the native preset compiles every test TU with RTTI on **and** with `-fsanitize=undefined`,
which includes `-fsanitize=vptr` — a check that needs the dynamic type's typeinfo. Every test
binary that constructs a `CoreEngine` therefore fails to link:

```
/usr/bin/ld: CMakeFiles/test_core_callback_queue.dir/tests/unit/test_core_callback_queue.cpp.o:
  (.data.rel+0x1f8): undefined reference to `typeinfo for omgp::core::CoreEngine'
```

Attribution is **demonstrated**, not inferred: with `-fno-rtti` kept on `omgp_core`, adding
`-fno-sanitize=vptr` to the `test_core_callback_queue` target alone made the identical build link
(measured on the PR for #685/#686, then reverted — that flag is not in the tree). Nothing else
changed between the red and the green build.

**Not implemented here.** T015 ships `-fno-exceptions` only, and `core/CMakeLists.txt` carries the
finding at its `target_compile_options` line. What enforces the no-RTTI half today is
`tools/check_embedded.py`'s `dynamic_cast`/`typeid` findings over `core/` — a source-level grep,
run on every path including the bootstrap one. Labelled per CLAUDE.md rule 11: no-RTTI in `core/`
is a **control over the repo's current contents, not a compiler guarantee**. The second leg the
T001 note assumes — the ESP-IDF component's own `-fno-rtti` on the Xtensa build — does not exist
yet either: `esp32-host/components/omgp_core/CMakeLists.txt` is T003 (#674), still open, so
`core/` is compiled by no `-fno-rtti` toolchain at all at this head.

**Options.**

- **A. Status quo (what this task ships): `-fno-exceptions` only, no-RTTI by static check.** Keeps
  UBSan's `vptr` check intact on the one binary that exercises the polymorphic class it exists to
  check, and keeps every future `core/` test binary flag-free. Costs the compiler-level guarantee,
  leaving a grep.
- **B. Keep `-fno-rtti`; disable `vptr` per test binary.** One `-fno-sanitize=vptr` on every test
  target that touches `core/`. Restores the compile-time guarantee for `core/` and loses a real
  sanitizer check on `CoreEngine` — and the exception spreads to every later `core/` test, each of
  which must remember it or go red. Rejected here: a sanitizer check on new portable code is worth
  more than a flag whose clause is already grep-enforced, and CLAUDE.md rule 10's "no new
  sanitizer findings" reads oddly next to switching a sanitizer off to keep a flag.
- **C. Close it on the target build instead.** Land T003 (#674) so
  `esp32-host/components/omgp_core` compiles `core/` with `-fno-exceptions -fno-rtti` under the
  pinned `espressif/idf:v5.3` toolchain, where nothing is RTTI-enabled and no sanitizer runs, and
  treat the target build as where rule 5's no-RTTI clause is *compiled*. Orthogonal to A/B and
  compatible with either; the only option that gives a real toolchain guarantee without touching
  the native preset. Not this task's file (out of scope in #686).
- **D. Make `CoreEngine` non-polymorphic** — hold a small adapter that implements
  `link::HealthListener` and forwards. Removes the tension at its root, and contradicts
  `research.md` R-03 outright; recorded to be rejected explicitly, not because it is close.

**Recommendation: A now, plus C as soon as #674 lands** — after which the claim becomes "enforced
by the toolchain that ships, checked statically everywhere else", which is what rule 5 is actually
about. B stays available if a human would rather have the native flag; it should be a deliberate
ruling, not a default, because it is a sanitizer-coverage decision.

**Ruling:** PENDING — human. A is a build-definition choice (`docs/GOVERNANCE.md` §3 rates
`core/CMakeLists.txt` T2) and B would narrow a sanitizer, which `docs/OPERATING-POLICY.md` §2 puts
outside what an agent may do unattended. Work is unblocked meanwhile: A is green end to end and
gives up no check that exists at this head.

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-24 "#66 (T048) AC2:
`stage_quality`'s clang-tidy branch is unreachable from a dispatch job" entry (same shape — a rule
whose only enforcement turns out to be a static check, with the compiler-level half missing) and
the 2026-09-27 "`LifecycleEvent::module_event_detail` … where do the detail bytes live?" entry
above (the other `core/` precondition this dispatch unit leaves labelled rather than mechanised).

## 2026-09-27 — `drain_callbacks()`: data-model.md §8a fixes FIFO *within* each pending ring and nothing across the two, and says nothing about re-entry

**Context:** `specs/003-host-core-engine/data-model.md` §8a defines two pending-delivery rings and
`contracts/core-cpp.md` §Engine defines `drain_callbacks(max_deliveries)` as "at most
`max_deliveries` queued CoreCallbacks calls". Neither artefact answers two questions a bounded
drain forces:

1. **Cross-ring order.** T015's first implementation drained the whole lifecycle ring before
   looking at the param-result ring. Demonstrated adversarially on PR #835 (red-team round 1 at
   `daaca86`) and now reproduced as a committed unit case ("a bounded drain serves both rings, so
   neither stream starves under a steady arrival rate",
   `tests/unit/test_core_callback_queue.cpp`): with one arrival per ring per superframe and a host
   calling `drain_callbacks(1)` per superframe to bound its own callback latency, the param-result
   ring is reached **never** — the red-team's 400-tick run measured `lifecycle=400 param=0
   dropped=272`. The loss is then invisible, because §8a specifies ONE `dropped_deliveries_`
   counter for both rings; and per research.md R-10 a `ParamRequestId` is released only when its
   result is delivered, so a permanently starved result ring is the mechanism by which T027's
   `get_param` id pool would wedge.
2. **Re-entry.** Nothing forbids an application calling `drain_callbacks()` from inside a
   callback. As first written each nested call delivered one more item and recursed again:
   measured depth 64 for 64 queued items, ~63 bytes of stack per level on the native ASan build,
   i.e. ~8 KB at the rings' real `LIMIT_max_nodes` capacity — survivable on the host, larger than
   a default IDF task stack on the ESP32-S3 (that target consequence is **inferred**, not
   measured: `core/` is not compiled in the esp32 build yet, T003/#674).

**Implemented here (safe defaults, per CLAUDE.md's "proceed only if a safe default exists"):** the
two rings are served in **alternation**, with the next ring carried across calls, so each stream
stays within one delivery of the other and neither starves; and `drain_callbacks()` carries a
**re-entrancy latch** — a nested call delivers nothing and returns, leaving the items queued for
the drain in progress or the next top-level call, which bounds stack depth by construction. Both
are documented at the call site and in `core/core_engine.hpp`, and both are demonstrated by named
cases in `tests/unit/test_core_callback_queue.cpp`.

**Options a human may prefer instead.**

- **A. Alternation (shipped).** Neither stream starves; the cost is that the cross-ring
  interleaving is now a fairness property, not a priority — a node going OFFLINE can be delivered
  one slot later than under strict lifecycle-first.
- **B. Strict lifecycle priority with a separate drop counter per ring.** Keeps urgency ordering
  and makes the starvation *observable* instead of preventing it. Not taken unattended: §8a states
  a single counter, and widening it is a data-model change, which `docs/OPERATING-POLICY.md` §3
  puts behind a human ruling.
- **C. A per-ring share of `max_deliveries`** (e.g. half each). Equivalent fairness, but it breaks
  the "at most `max_deliveries`" arithmetic T014 asserts whenever one ring is short. Rejected as
  the more complex form of A.
- **D. Re-entry allowed with a depth cap** instead of the latch. A cap is another constant with no
  spec symbol behind it; the latch needs none and loses nothing (no delivery is dropped, only
  deferred).

**Recommendation: A plus the latch (as shipped), ratified or replaced by a human when §8a is next
touched.** If B is preferred it should land as a data-model.md edit first (the counter split), not
as an implementation choice.

**Ruling:** PENDING — human. Nothing is blocked meanwhile: A is green end to end, and the cases
that pin both behaviours are committed, so a later reversal is visible as a test change rather
than a silent drift.

**Amends:** none. **Supersedes:** none. **Related:** the 2026-09-27
"`LifecycleEvent::module_event_detail` …" entry above (the other §8a question this dispatch unit
leaves to a human).

---

## 2026-09-27 — `core/`'s `-fno-rtti`: option C's leg now exists (T003/#674), so what enforces CLAUDE.md rule 5 for `core/` has changed

**Context:** the 2026-09-27 entry "`core/`'s `-fno-rtti` … and the native preset's UBSan `vptr`
check are mutually exclusive" above records that the second leg of its recommendation —
"the ESP-IDF component's own `-fno-rtti` on the Xtensa build" — "does not exist yet:
`esp32-host/components/omgp_core/CMakeLists.txt` is T003 (#674), still open, so `core/` is
compiled by no `-fno-rtti` toolchain at all at this head." That clause is now out of date: T003
landed and `esp32-host/components/omgp_core/CMakeLists.txt` compiles `core/` under the pinned
`espressif/idf:v5.3` toolchain. Recorded here rather than by editing that entry, per this file's
append-only rule.

**What changed, labelled (CLAUDE.md rule 11).** `core/core_engine.cpp` is now compiled
`-fno-exceptions -fno-rtti` by `xtensa-esp32s3-elf-g++` — *demonstrated*, by that compile line in
`esp32-host/build/compile_commands.json` on a green `./pipeline.sh esp32`, and by the negative
control (component renamed aside → configure fails with "Failed to resolve component
'omgp_core'"). Two things it is *not*:

- It is not this one `target_compile_options` line's doing. ESP-IDF v5.3 already carries
  `-fno-exceptions -fno-rtti` in its global C++ flags (`CONFIG_COMPILER_CXX_EXCEPTIONS` /
  `_CXX_RTTI` default off) and CMake deduplicates the component's identical copies away. What the
  explicit flags buy is that `core/` keeps them if that project-wide default ever changes, since
  target options are appended after the global block — *demonstrated* for the ordering (a probe
  `-fno-threadsafe-statics` landed after them, then reverted), *inferred* for the consequence.
- It is not a link-time guarantee. Nothing in `app_main()` references a `core/` symbol, so every
  member of `libomgp_core.a` is dropped: `omgp-host.map` mentions `omgp_core` exactly twice, both
  `LOAD esp-idf/omgp_core/libomgp_core.a` — the state `tools/refimpl/test_esp32_link_smoke.py`
  measured for `omgp_link`'s own T003 stub. T045 (#716)'s `core_smoke.cpp` closes that; `-fno-rtti`
  acts at compile time, so the flag claim above does not wait on it.

The claim about `core/` and rule 5 therefore becomes: **compiled `-fno-exceptions -fno-rtti` by the
toolchain that ships to hardware; checked statically everywhere else** by
`tools/check_embedded.py`'s `dynamic_cast`/`typeid` findings over `core/`. The native preset still
compiles `core/` with RTTI on (`-fno-exceptions` only), which is what the prior entry's option A
shipped.

**Recommendation:** none new — this is the "plus C as soon as #674 lands" half of the prior entry's
recommendation, now done. A human ruling is still owed there, and it is now narrower: only whether
the *native* preset should also carry `-fno-rtti` at the cost of UBSan's `vptr` check on
`CoreEngine` (option B). Nothing here argues for it.

**Ruling:** n/a — this entry records an implementation fact, not a decision. The prior entry's
**Ruling: PENDING — human** stands unchanged.

**Amends:** the 2026-09-27 "`core/`'s `-fno-rtti` … mutually exclusive" entry above, in its factual
clause only ("does not exist yet"). **Supersedes:** none — that entry's options, recommendation and
pending ruling are untouched. **Related:** `core/CMakeLists.txt`'s `target_compile_options` note,
which still reads "T003 (#674), still open, so today (a) is the whole of it"; a task touching that
file should bring it into line with this entry.

## 2026-09-27 — T051: the integer `byte_time_us()` model — 86 µs against a true 86.8 µs at the fallback rate

**Context:** `link/link_types.hpp` computes byte time as `10000000u / bit_rate` in whole
microseconds. Trunk §9 gives the two bit rates (1 000 000 and 115 200) and §4 gives the
"≤ ~1.4 ms" frame bound, but neither a byte-time value nor an arithmetic type — the integer model
is this feature's own choice (`specs/002-trunk-link-layer/spec.md` "Assumptions", *Frame
transmission time model*; FR-012). At the reference rate it is exact (10 µs). At the fallback rate
it truncates 86.8055… µs to 86 µs, 0.93 % short, and that shortfall appears in two different
shapes:

- **Single-byte terms, where it does not compound.** `Master::frame_arriving`'s cadence hold and
  the drain loops' `byte_end_us = start_us + byte_time_us(...)` (`link/master.cpp`,
  `link/responder.cpp`) take each byte's START from the wire and only its END from the model, so
  the error is 0.8 µs per byte and never accumulates. Against `T_gap` (50 µs) — the idle the gap
  rule requires after that recorded end — 0.8 µs is not material.
- **Multiplied terms, where it compounds by `kMaxWire`.** `max_frame_us()` is
  142 × 86 = 12 212 µs against a true 12 326.4 µs (`link/master.cpp`, `link/responder.cpp`), and
  `kOutcomeWindowUs` is 2 × 142 × 86 + `T_resp` = 24 624 µs against a true 24 852.8 µs
  (`link/health.cpp`) — 114.4 µs short per worst-case frame the term bounds.

spec.md's justification for the model is "about 1 % short over a worst-case frame, well inside the
`T_turn`/`T_resp` margins". The percentage is right; **"well inside the margins" is the clause that
does not survive the multiply** — 114.4 µs exceeds `T_turn_max` (100 µs) and is 57 % of `T_resp`
(200 µs). Whether that matters is a question about what each term guards rather than about the
margins, and neither term is a `T_turn` or `T_resp` deadline:

- `max_frame_us()` is a *cap* on a courtesy hold, and `master.cpp`'s argument for it is that "no
  legitimate response can outlast the cap … it closes ≥ 2 byte times before it (SC-008's
  achievable maximum is 140 wire bytes)". That argument survives the truncation, with a much
  thinner margin than the comment's "2 byte times" suggests: 140 true byte times is 12 152.8 µs
  against a modelled cap of 12 212 µs, so the real slack is **59 µs, not 172 µs** — the integer
  model spends two thirds of it. A 142-byte frame does exceed the cap in true time, but only a
  station transmitting one can produce that, which is exactly the case the cap exists to cut
  short, so firing early there is the safe direction.
- `kOutcomeWindowUs` is a write-off window whose own comment records that erring long is the
  harmless direction; being 229 µs short of a 24.9 ms bound is inside its own stated tolerance.

So nothing here says the model is wrong. It says the *justification* recorded in spec.md is
narrower than the sentence claims, that the 59 µs figure is the one the cap's safety actually rests
on, and that both are what an implementer should read rather than "well inside the margins".

**What no test in this repository can tell you** (CLAUDE.md rule 11): the engines and the test
wires call the *same* `byte_time_us`. `MockWire`, `MockL3Node` and the `test_link_*` suites
schedule byte arrivals from it (`tests/support/mock_wire.cpp`, `tests/support/mock_l3_node.cpp`),
so the model is self-consistent and the 0.93 % divergence is invisible **by construction**, not
merely untested. It is observable only against a real UART — Rev A hardware, or a wire model that
keeps sub-microsecond time. Every timing property this feature's tests establish is therefore a
property of the model, not of 8N1 at 115 200 baud.

**Recommendation:** keep the integer model, and keep it as the single place to refine — one
`constexpr` function that every producer and consumer of a byte time calls, with no byte-time
literal anywhere else (*demonstrated*: no occurrence of `86` as a value in `link/` or
`tests/support/`; `tasks.md` Notes already lists 86 among the derived constants review must
catch). If Rev A measurements call for sub-microsecond accuracy, the change is that one function's
unit and return type — tenths of a microsecond, or a fixed-point µs — and the `≈ 24.6 ms` /
`142 × byte time` expressions follow automatically; it is not a new constant and not a second
model. Explicitly **not** recommended under this task: amending spec.md's margin sentence. That is
a Spec Kit artefact and the correction is a human's to make; this entry is the record.

**Ruling:** pending — human. Two decisions are owed: whether the integer model stands for Rev A,
and whether spec.md's "well inside the `T_turn`/`T_resp` margins" clause is amended to the
narrower claim above.
**Supersedes:** none. **Related:** the two 2026-09-06 entries on `Master::set_bit_rate`
(`bps == 0`, then `byte_time_us(bps) == 0`) — those govern the model's *precondition*, that a byte
must take at least 1 µs, which is a different question from its accuracy at a rate trunk §9 does
define; both are also still `Ruling: pending`.

## 2026-09-27 — T051: reduced-rate polling reads "once per ten superframe periods" as 10 × `T_poll` of wall clock since the node's own last poll

**Context:** trunk §7 says a SUSPECT node is "polled once per 10 superframes"; FR-020 renders
that as due for polling "only once per ten superframe periods" (`10 × T_poll`, from the generated
symbol) — the quoted wording is FR-020's, not §7's. The link layer has no superframe — superframe
composition belongs to F3
(`spec.md` "Assumptions", *Scope boundary*) — so `HealthTracker::poll_due` implements the sentence
as a wall-clock period: `link/link_types.hpp` defines
`kSuspectPollPeriod_us = 10ull * TRUNK_T_poll_us` (20 000 µs) and `link/health.cpp` returns
`elapsed_us(now_us, r.last_poll_us) >= kSuspectPollPeriod_us`. Three consequences of that reading,
none of them stated by trunk §7:

1. The period runs from **that node's own last poll**, not from a superframe boundary.
   `mark_polled` is the sole writer of `HealthRecord::last_poll_us` (`link/health.cpp`), so "ten
   superframe periods" is measured between two polls of the one address. Pinned by
   `tests/unit/test_link_health.cpp` "an aliasing non-node address never reads or writes a live
   record" (a `mark_polled` for another address does not move this one's stamp).
2. It is a **period, not a count**. The ratio is ten only for a scheduler whose superframes are
   exactly `T_poll` apart. One that skips superframes, runs them closer together than `T_poll`, or
   stretches them yields some other ratio — see the next entry, where at the fallback rate it
   becomes ≈ 1.15.
3. A record that reaches SUSPECT having never been marked polled carries `last_poll_us = 0`
   (`link/health.hpp`), and `elapsed_us(now_us, 0) == now_us`, so its first reduced-rate poll is
   due immediately rather than one period in. *Derived by inspection, not demonstrated by a test.*
   Not reachable for a node that reached SUSPECT the ordinary way (three failed polls means it was
   polled), which is why F3 calling `mark_polled` for every poll it issues is load-bearing rather
   than bookkeeping — an obligation the interface note's "What F3/F4 need" lists the call under but
   does not spell out as a precondition.

**Recommendation:** keep the clock rule for this feature — `poll_due` receives `now_us` and the
tracker owns no schedule, so a true superframe count is not expressible at this layer — and leave
F3 free to replace it with an actual count if that proves more faithful to §7, exactly as
`spec.md` "Assumptions" reserves. Whichever survives, the threshold **10** stays a single symbol:
today `kSuspectPollPeriod_us`, derived from `TRUNK_T_poll_us` and never a typed 20 000; under a
count, one named superframe-count constant and not a literal in the scheduler.

**Ruling:** pending — human (including whether the answer is "F3's choice", in which case this
entry is what F3 inherits). Nothing in this feature depends on the outcome beyond that constant's
definition site.
**Supersedes:** none. **Related:** the next entry (the same constant at the fallback rate), and the
2026-09-13 F4 ruling's "Recorded, not ruled" note that on a fault clear every frozen address falls
due at once — the same "period from the node's last poll" reading seen from the other side.

## 2026-09-27 — T051: `kSuspectPollPeriod_us` does not scale with the rate in use, while data-model §7 says the superframe does

**Context:** `kSuspectPollPeriod_us` is `constexpr` — 10 × `TRUNK_T_poll_us` = 20 000 µs at every
bit rate (`link/link_types.hpp`). `data-model.md` §7, carrying the F4 ruling of 2026-09-06
("`T_poll` and the §6 budget derive from the rate in use") and its 2026-09-13/14 refinements, says
a transaction issued at the fallback rate takes ≈ 8.7× as long and "the superframe that issues it
is stretched accordingly", and places that stretch outside this layer: "implemented where the
scheduler consumes the probe's `bit_rate` and `bit_rate()` (F3), not in this tracker". The SUSPECT
period was not carried along. After a fallback-rate clear — `bit_rate` = 115 200, `fault` false,
so `poll_due` is live again and SUSPECT addresses exist by construction (the fault was declared
because every enrolled node went silent) — the two readings diverge:

- a stretched superframe is ≈ (1 000 000 / 115 200) × 2 000 µs ≈ 17 361 µs, so ten of them are
  ≈ 173.6 ms;
- `poll_due` returns true at 20 000 µs, which falls inside the **second** stretched superframe.

At the fallback rate the tracker therefore offers a SUSPECT node roughly once per 1.15 superframes
where trunk §7 asks for once per ten: the reduction is not 10×, it is ~1.15×, and it is nearly
absent in the degraded-bus case that §7's rule — "polled once per 10 superframes", its own words
(`docs/trunk-link-layer.md:71`) — most plausibly exists for. The term "reduced-rate" used in this
entry is this feature's, not `docs/trunk-link-layer.md`'s: it is
`specs/002-trunk-link-layer/spec.md:679`'s ("Reduced-rate polling counts superframe periods from
the node's last poll") and the pinning test's (`tests/unit/test_link_health.cpp:346`), while
`docs/trunk-link-layer.md` does not use it at all (`grep -in reduc docs/trunk-link-layer.md`
returns no hit; the three hits of `grep -rniE reduc link/` are the verb *reduces*, about
collapsing a bit rate to one bit, not this term).
**Labelled (CLAUDE.md rule 11):** *derived by arithmetic* from `kSuspectPollPeriod_us`,
`TRUNK_T_poll_us` and data-model §7's stretch factor. **Not** demonstrated by a test, and not
demonstrable at this layer: `poll_due` takes a wall-clock `now_us` and `HealthTracker` has no
notion of a superframe at all, so the divergence can only be observed in an F3 scheduler that
actually stretches. The existing pins (`tests/unit/test_link_health.cpp` "poll_due for a SUSPECT
node follows the 10x T_poll reduced-rate rule" and "an aliasing non-node address never reads or
writes a live record"; `tests/unit/test_link_busfault.cpp`) assert the constant against
`10ull * TRUNK_T_poll_us`
computed independently — that is the behaviour described here, not a contradiction of it, and
nothing in this entry asks for any of them to change.

**Recommendation:** resolve it in F3, not here. (a) The scheduler already holds `bit_rate()` and is
where data-model §7 places §7's stretch, so it should express the SUSPECT period in the same units
as the rest of its schedule — a count of its own superframes — which makes this divergence
structurally impossible and folds into the previous entry's "actual superframe count" option.
Rejected alternative (b): make the period a function of `bit_rate()` inside `HealthTracker`. It
would put a second, partial copy of the superframe model in the layer data-model §7 says does not
hold it, and it would still be wrong for any scheduler whose period is not `T_poll` — the same
defect one rate over. Either way the threshold 10 stays one symbol.

**Ruling:** pending — human. Until it is ruled, the behaviour to assume at the fallback rate is
the constant's, 20 ms, and not ten superframes; no code changes under this entry.
**Supersedes:** none. **Related:** the previous entry (the clock-based reading this is a
consequence of), and the 2026-09-13 F4 ruling, whose refinements carried the rate-scaled
superframe into trunk §7 and data-model §7 without reaching this constant.

---

## 2026-09-28 — T017-T023 (#688): spec FR-008 keys the descriptor cache on a field `IDENTIFY` does not carry

**Context:** `specs/003-host-core-engine/spec.md` FR-008 requires the engine to "cache descriptors
keyed by the pair (MODEL_ID, descriptor CRC)" and to "skip the descriptor read for a node whose
IDENTIFY response's MODEL_ID and CRC match an existing cache entry"; `data-model.md` §5 repeats the
key as the full `l3::ModelIdRec` triple plus the CRC, and `tasks.md` T021 as
`(model_vendor, model_hw_rev, model_fw_rev, desc_crc)`. **`IDENTIFY`'s response has no MODEL_ID.**
`protocol/omgp-protocol.yaml` `l3_payloads.IDENTIFY.response` is `major, minor, module_type,
desc_len, desc_crc` (`docs/protocol-l3.md` §3.1), and `MODEL_ID` is a descriptor TLV record
(§4.1) — knowable only *after* the read the cache exists to avoid. The named key is therefore
unreachable at the moment the lookup has to happen. CLAUDE.md rule 1 puts the YAML above the plan,
so the wire is what it is and the feature artefacts are what is wrong.

**Options:** (a) key the lookup on the identity `IdentifyResp` does carry —
`(module_type, desc_len, desc_crc)` — and record the MODEL_ID triple on the entry once the blob is
read, so `data-model.md` §5's key is still populated and still describes the entry, just not the
lookup; (b) add `MODEL_ID` to `IDENTIFY`'s response in the YAML (a protocol change: T3, human, and
it widens a message every node must emit for a host-side cache's convenience); (c) drop the cache
short-circuit and read every descriptor fresh, abandoning FR-008 and SC-004.

**Recommendation:** (a), implemented in this dispatch unit and labelled at
`core/core_types.hpp`'s `NodeRecord::module_type` and at `CoreEngine::on_identify()`. What it costs,
stated rather than claimed away (CLAUDE.md rule 11): the lookup is a CRC-16 match within one
`module_type` and one exact `desc_len`, so a false hit needs two *different* descriptors of
identical length and module type colliding on CRC-16 — it is a narrowing of FR-008's key, not an
equivalent of it, and the residual risk is the CRC's, which is the same CRC `IDENTIFY` already asks
the host to trust for the read's own integrity. (b) remains the only way to get FR-008's literal
key and is the right answer if a collision is ever judged unacceptable.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** the
2026-08-28 ruling that fixed `IDENTIFY`'s response layout (provisional there, and unchanged since).

---

## 2026-09-28 — T017-T023 (#688): FR-005's budget, taken literally, livelocks discovery on the spec's own 3-backplane rig

**Context:** `spec.md` FR-005 requires that "a superframe's total scheduled traffic MUST NOT exceed
its period" and FR-027 that the remaining demand budget be computed from the *measured* duration of
that superframe's own traffic, while FR-003/FR-028 make the status polls and the enrolment probe
unconditional. On SC-001's own rig — 3 backplanes at `TRUNK_bit_rate` — the three mandatory status
polls measure ≈ 350-400 µs each against a `TRUNK_T_poll_us` of 2000, and a single `READ_DESC` chunk
at the R-09 size (`LIMIT_max_l3_payload - 3` = 56 bytes of payload) costs ≈ 900 µs. `data-model.md`
§9's own seed for a target never yet measured is "the worst-case wire time at the rate
`Master::bit_rate()` currently reports", which at `link::kMaxWire` is ≈ 2.8 ms — larger than the
whole period. Admitting a demand item only when its estimate fits what is left therefore admits
**nothing, ever**: no node is ever measured, so no node's estimate ever shrinks. That is a
livelock, not slow progress — discovery never starts. Separately, an enrolment probe to a silent
address costs trunk §7's full retry set (≈ 1.1 ms) and cannot be both unconditional and inside a
budget the polls have already spent.

**Options:** (a) admit the first demand item of each superframe whatever the estimate says, and
apply the budget to every later one — a progress guarantee, at the cost of one item's overrun in
the worst case; (b) seed an unmeasured target with something smaller than `kMaxWire` (e.g. the
actual encoded request size plus a full-frame response), which removes the livelock for ordinary
messages but not for the case §9's seed exists to cover; (c) treat FR-005 as binding only on the
*sum of estimates at admission* and let measurement overrun it silently, which is what a naive
implementation does by accident and reports nothing.

**Recommendation:** (a), implemented in this dispatch unit and labelled at
`CoreEngine::admit_demand()` and in `core/core_engine.hpp`'s `run_superframe()` note; the enrolment
probe is likewise issued outside the budget, which trunk §7 already contemplates ("the superframe
that issues it stretches accordingly"). Both are DIVERGENCES from FR-005's literal wording and are
recorded as such rather than presented as compliance. (b) is a reasonable refinement to land with
T028/T029 (#699/#700), which own the budget proper; it reduces how often (a) is reached but does
not remove the need for it, since a target whose first transaction is a full-size descriptor chunk
still overruns whatever it was seeded with.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** the
2026-09-21 "#110 F2c" ruling that produced FR-027/FR-028 (measured cost, unconditional polls).

---

## 2026-09-28 — T017-T023 (#688): SC-005's "any clock granularity" and FR-027's measured budget cannot both hold

**Context:** `spec.md` SC-005 requires "the same sequence of operations and the same end state
regardless of how quickly the simulated clock is advanced between steps". FR-027 requires each
superframe's demand budget to be computed from the *measured* duration of that superframe's own
traffic. A caller that advances the clock in coarser steps measures every transaction as taking
longer (it observes completion at the next step boundary, not at the byte boundary), so it admits
fewer demand items per superframe — and an item deferred to the next superframe lands *after* that
superframe's mandatory status polls, which changes the sequence of operations, not merely its
timing. The two requirements are in direct tension, and no implementation can satisfy both.

**Options:** (a) read SC-005 as a statement about the *caller's cadence* at a fixed wire model —
the engine must not depend on how many times it is called or on elapsed time between calls, only
on its `now_us` argument — and test it over granularities that do not move the wire's own event
instants; (b) quantise measured durations to some unit, which invents a value no artefact fixes and
merely moves the boundary; (c) weaken FR-027 back to an assumed bound, which the 2026-09-21 "#110
F2c" ruling explicitly rejected.

**Recommendation:** (a). `tests/unit/test_core_discovery.cpp`'s `[clock-granularity]` case
therefore compares full transcripts across steps that all divide one byte time (10, 5, 2 and 1 µs
at `TRUNK_bit_rate`), and says in the file what that establishes and what it does not: it
discriminates a scheduler that reads call counts or inter-call elapsed time from one that reads
only `now_us`; it is not a demonstration of SC-005 at every cadence, because under FR-027 that
property is not true. Amending SC-005's wording to match is a spec edit and a human's.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** the previous
entry (the same budget, the other half of its consequences).

---

## 2026-09-28 — T017-T023 (#688): R-06's shared node-id pool versus F12's adopted per-backplane quota

**Context:** `specs/003-host-core-engine/research.md` R-06 decides that node ids are assigned
"first-fit from one shared free pool (`ADDR_module_min..ADDR_module_max`)" and explicitly rejects a
per-backplane block, having found that 112 ids across 15 backplanes does not divide into blocks
large enough for a single 16-slot FX backplane. The ADOPTED ruling of 2026-09-06 (this file, "#110
F12") says "the host allocates node ids from a fixed per-backplane quota". The two are each
self-consistent and produce different id sequences. The 2026-09-22 ruling amended F12's
slot-cap half and left its quota sentence untouched; #154, the limit-symbol issue F12 was tracked
under, is closed.

**Options:** (a) implement R-06 (shared pool, first-fit, canonical order) and treat F12's quota
sentence as superseded in substance by R-06's own analysis, which F12 predates and which was
accepted with `specs/003-host-core-engine/` in PR #725; (b) implement a per-backplane quota and
amend R-06; (c) block the story.

**Recommendation:** (a), implemented in this dispatch unit at `CoreEngine::reconcile_slot_map()`,
because R-06 gives a reason F12 does not answer and `tasks.md` T018 states it as the task. The
choice is deliberately **not** load-bearing for the tests: `tests/unit/test_core_discovery.cpp`
asserts the count, distinctness, range and stability of the assigned ids and never their literal
values, exactly as #688's own acceptance criteria require, so a later ruling for (b) changes
`core/core_engine.cpp` and leaves the test file alone.

**Ruling:** pending — human. This entry asks for the contradiction to be closed in one direction
or the other, not for the code to change today. **Amends:** none. **Supersedes:** none.
**Related:** 2026-09-06 "#110 F12"; the 2026-09-22 ruling that amended its slot-cap half.

---

## 2026-09-28 — T017-T023 (#688): with the descriptor cache full there is nowhere to reassemble a fresh descriptor

**Context:** `data-model.md` §5 says a full descriptor cache "refuses new entries and every
subsequent unique descriptor is read fresh rather than cached — a graceful degradation, not a
crash". In `core/` a cache entry IS the reassembly buffer: `DescriptorCacheEntry::blob` is the only
`LIMIT_max_descriptor_bytes` store the engine owns, and a per-node staging area would be
`LIMIT_max_nodes` × 2048 = 256 KB of fixed allocation on a device whose whole cache is already 64
KB. So "read fresh rather than cached" has nowhere to put the bytes.

**Options:** (a) with no entry free, leave the node in `Identifying` and retry it later, when a
freed entry (`refcount == 0`) may exist — no descriptor is ever reported that was not read, and a
rig with more than 32 distinct descriptors and no churn leaves some nodes undiscovered; (b) carry
one scratch buffer and serialise uncached reads through it — 2 KB more, and one node at a time;
(c) evict a `refcount == 0` entry that is complete, which the implementation already does at claim
time, and accept that a rig with more than 32 *live* distinct descriptors thrashes.

**Recommendation:** (a) for this story, implemented and labelled at `CoreEngine::on_identify()`,
with (c) already in place as the ordinary path. (b) is the honest fix if a rig with more than 32
distinct live descriptors is ever a real target; nothing in `docs/omgp-spec-v0.7.md` §5 suggests
one is, and R-12 chose 32 as "generous against realistic rigs".

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** R-12
(descriptor cache capacity).

---

## 2026-09-28 — T017-T023 (#688): `CoreStatus::NoFreeNodeId` has no shape `LifecycleEvent` can carry

**Context:** `contracts/core-cpp.md` §Node-ID assignment and `tasks.md` T018 both require
`CoreStatus::NoFreeNodeId` to be "enqueued onto `pending_lifecycle_`" when R-06's pool is
exhausted, "rather than failing silently". `data-model.md` §7's `LifecycleKind` list has no member
for it and `LifecycleEvent` has no field that can carry a `CoreStatus` — and the finding is about a
*slot*, which by definition has no node id to name it by, while `LifecycleEvent::node_id` is the
only identifier the struct carries.

**Options:** (a) append `LifecycleKind::NodeIdPoolExhausted` and a `slot` field, reporting
`node_id` = the backplane address and `slot` = the slot that got nothing; (b) report it as a
`CoreStatus` return from `reconcile_slot_map()`, which has no caller able to act on it (the caller
is `run_superframe()`, not the application); (c) count it in a counter with an accessor, like
`dropped_deliveries()`.

**Recommendation:** (a), implemented in this dispatch unit. The enumerator is appended after every
existing member so no existing value moves, and `slot` is documented as meaningful only for
`NodeRemoved` and `NodeIdPoolExhausted`. Both are additions to `data-model.md` §7, which a human
should fold into that artefact (or reject) — the code says so at each field.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** R-06.

---

## 2026-09-28 — T017 (#688): `MockL3Node` cannot script one SLOT's silence, so User Story 1 AS3 is scripted the way trunk §8 says a backplane behaves

**Context:** #688's acceptance criteria ask for "one slot's module scripted `SilenceStep` for
`IDENTIFY`". `tests/support/mock_l3_node.hpp`'s `set_script()` takes a trunk address
(`node < kAddrCount`), not a slot, and `SilenceStep` is a node-wide wildcard: a `SilenceStep` in a
backplane's script silences that backplane's status polls and slot maps too, which is the
"backplane went away" scenario and not AS3's. `contracts/mock-l3-node.md`'s own sentence "one
script per simulated trunk address (backplane or, via its owning backplane's bridging, one of its
slots)" describes a per-slot capability T012 did not build, and extending the double is #683's,
which is closed.

**Options:** (a) script the unanswering module the way `docs/trunk-link-layer.md` §8 says a real
backplane presents one — the backplane answers `ERR_UNKNOWN_TARGET` on its behalf, which §8 in fact
*requires* ("MUST begin its response within T_turn ... otherwise `ERR_BUSY` ... or
`ERR_UNKNOWN_TARGET` for a slot with no live module ... MUST NOT stall the trunk"), so a
trunk-level timeout from a slot is behaviour §8 forbids; (b) extend `MockL3Node` with per-slot
scripts (a #683 reopening, and a test-support change inside a story that is out of scope for it);
(c) drop AS3's per-slot half.

**Recommendation:** (a), implemented in `tests/unit/test_core_discovery.cpp` and stated in its
header. Everything AS3 asks to be *observed* is asserted unchanged — the unanswering node stays
`Identifying`, the other eleven reach `Discovered`, its id is never released, and it is retried at
distinct superframes — and a genuine trunk-level timeout is exercised separately by a backplane
scripted `{SilenceStep}`. (b) is worth doing when a later story needs a slot to misbehave
differently from its backplane; note that `contracts/mock-l3-node.md`'s sentence above should be
corrected either way, since it currently describes a capability that does not exist.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** the
2026-09-23 "`MockL3Node`: an opcode class with no step ever scripted" entry (the wildcard
consumption rules this reading depends on).

---

## 2026-09-28 — T018 (#689): nothing fixes how OFTEN R-06's pool-exhaustion outcome is reported

**Context:** `research.md` R-06 says pool exhaustion "is reported through the lifecycle callback as
a discovery failure for that slot"; `contracts/core-cpp.md` and `tasks.md` T018 say it is "enqueued
onto `pending_lifecycle_` ... rather than failing silently". None of the three says whether a
STANDING shortage is reported once per transition or once per `BP_SLOT_MAP` that re-observes it —
and the two readings are not equivalent, because `data-model.md` §8a's pending ring holds
`LIMIT_max_nodes` items and is drop-NEWEST. Level-triggered reporting on an over-full rig (two
backplanes at `LIMIT_bp_slot_map_max_slots` = 464 occupied slots against 112 ids) enqueues hundreds
of notices for one unchanged condition per sweep, and the ring then refuses the genuine
`NodeRemoved`/`NodeDiscovered` behind them — spec FR-017's presence reporting stops for good.
Reported by the red-team pass on PR #871 (finding 1) against the level-triggered first
implementation.

**Options:** (a) edge-triggered per slot — report the transition into the shortage once, re-report
only after that slot is assigned an id, empties, or leaves `slot_count`; (b) level-triggered, as
first implemented; (c) edge-triggered per BACKPLANE, naming the first unassignable slot, which
reports less but loses R-06's own "for that slot" granularity.

**Recommendation:** (a), implemented (`BackplaneRecord::exhaustion_reported`, one bit per slot).
It keeps R-06's per-slot granularity, bounds the notice stream by the number of real transitions —
the same bound `NodeRemoved` already has — and leaves the ASSIGNMENT decision untouched: every
slot is still reconsidered on every sweep, only the notice is deduplicated. What this does NOT
establish: an over-full rig whose transitions in one undrained window exceed 128 still loses the
surplus to §8a's drop-newest rule, exactly as a rig with that many presence changes would;
`dropped_deliveries()` counts them. `BackplaneRecord` gains a field data-model.md §4 does not
list, which a human should fold into that artefact (or reject).

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** R-06, the
2026-09-28 "`CoreStatus::NoFreeNodeId` has no shape `LifecycleEvent` can carry" entry.

---

## 2026-09-28 — T019/T020 (#690, #691): the IDENTIFY scan's order is fixed by no artefact, and a fixed start starves

**Context:** `spec.md` FR-006 requires every assigned-but-unidentified node to be identified and
FR-019/SC-001 require the resulting transcript to be reproducible, but no artefact fixes the ORDER
the scan visits ids in. The first implementation scanned `ADDR_module_min` upward on every demand
slot, which is reproducible but not fair: `data-model.md` §2 keeps a node in `Identifying` until it
answers with an identity, so the lowest such id takes every demand slot for ever. Measured on the
PR #871 branch before the fix: one slot answering trunk §8's `ERR_UNKNOWN_TARGET` at
`ADDR_module_min` took all 264 IDENTIFY requests of 90 superframes, and four honest modules on
another backplane were never identified at all — i.e. User Story 1 AS3's "blocks no other slot or
backplane" held only because AS3's own rig gives the unanswering module the HIGHEST id.

**Options:** (a) rotate the scan's start past each id it issues for (round robin over the id
space); (b) keep the fixed start and skip a node after N unanswered attempts, which contradicts
AS3's "retried rather than abandoned"; (c) keep the fixed start and accept the starvation as a
property of a rig with a permanently-failing low id.

**Recommendation:** (a), implemented (`CoreEngine::identify_cursor_`). Reproducibility is
preserved: the cursor advances only when a request is issued, so the order stays a pure function of
the engine's own state sequence and not of the caller's cadence — demonstrated by the existing
determinism cases (AS2/SC-001/SC-005), which compare whole transcripts between runs and are
unchanged. Demonstrated by "AS3: an unanswering module at the LOWEST node id blocks no other slot
either" in `tests/unit/test_core_discovery.cpp`.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** R-07 (demand
scheduling order), FR-019.

## 2026-09-28 — T022 (#693): nothing bounds a descriptor read whose chunks are refused for ever, and R-07's order makes it starve everything else

**Context:** `research.md` R-07 fixes the order of the three demand rings (event drains, then
descriptor chunks, then parameter operations), and `core/`'s IDENTIFY scan sits after the chunk
ring for the stated reason that finishing a read already in flight releases a node to `Discovered`
while starting another identity does not. `trunk-link-layer.md` §8 REQUIRES a backplane to answer
`ERR_BUSY` rather than stall the trunk when its module bus is not ready (CLAUDE.md rule 6), and
§10.5 records that a persistent busy is unbounded at L2 — so a spec-conformant rig may refuse a
`READ_DESC` for ever. `protocol-l3.md` and `spec.md` say nothing about how often such a read may be
retried, and the refusal is not an error the node can be failed on: AS3 requires it to be retried
rather than abandoned. Measured on the PR #871 branch before the fix: one backplane answering
`ERR_BUSY` to every `READ_DESC` took 893 of 893 demand items over 301 superframes (a refused chunk
is re-queued for the same offset, keeping the ring non-empty, and a busy superframe admits only one
demand item), so 0 of 4 honest modules on another backplane were ever identified — User Story 1
AS3's "does not block the discovery of any other slot or backplane", violated outright.

**Options:** (a) keep R-07's order exactly and accept that a permanently-refused read starves the
rig; (b) abandon the read after N refusals, which contradicts AS3's "retried rather than
abandoned"; (c) keep the read alive but DEPRIORITISE it — a node whose last chunk made no progress
loses its place in the chunk ring and is retried after the IDENTIFY scan instead, at most once per
superframe, from a rotating cursor; (d) bound re-pushes per node per superframe without reordering,
which the measurement above rules out (the one demand item a busy superframe admits still goes to
the chunk ring first).

**Recommendation:** (c), implemented (`NodeRecord::desc_stalled_superframe`,
`CoreEngine::desc_retry_cursor_`). It is a stated DIVERGENCE from R-07's fixed order, narrow by
construction: R-07 orders the three rings and this is not a fourth ring but the same descriptor work
deprioritised for as long as it is making no progress — the flag is cleared by the first chunk that
adds a byte and by any return through IDENTIFY, so a healthy read is scheduled exactly as before
(demonstrated by the unchanged AS1/AS2/SC-001 whole-transcript cases). Idempotence carries the
retry: the node keeps its cache entry and resumes at `entry->received` (CLAUDE.md rule 2).
Demonstrated by "trunk §8: a backplane answering `ERR_BUSY` to every `READ_DESC` blocks no other
slot's discovery" in `tests/unit/test_core_discovery.cpp`, which fails at 0 of 4 modules discovered
without it. What it does NOT settle, and is the reason this entry exists: whether a rig that refuses
a descriptor for ever should eventually be REPORTED (a lifecycle notice for a node stuck in
`ReadingDescriptor`) rather than only retried quietly — there is no `LifecycleKind` for it and this
change adds none.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** R-07 (demand
scheduling order), R-09 (chunked READ_DESC), trunk §8/§10.5, User Story 1 AS3, and the 2026-09-28
IDENTIFY-scan-order entry above (same class of gap, different pass).

## 2026-09-28 — T022 (#693): deprioritising a stalled `READ_DESC` behind the IDENTIFY scan means never, because that scan never empties

**Context:** the entry above ("nothing bounds a descriptor read whose chunks are refused for ever")
adopted option (c): a node whose last chunk made no progress loses its place in the chunk ring and is
"retried after the IDENTIFY scan instead". That description is what this entry supersedes. The
IDENTIFY scan includes nodes already in `DiscoveryState::Identifying` — deliberately, because
`spec.md` User Story 1 AS3 requires a module that does not answer to be RETRIED rather than
abandoned, and `data-model.md` §2 keeps such a node in `Identifying` for ever. So the scan always has
a candidate whenever any slot answers trunk §8's `ERR_UNKNOWN_TARGET` (or times out), it returns from
`issue_demand()` on every call, and a pass placed after it is not merely late but unreachable.
Measured on the PR #871 branch at `5fcbf5a`, with a busy backplane plus one unanswering slot in the
same rig: `READ_DESC` 3 → 3 over a further 20 superframes while IDENTIFY kept rising, and a module
that drew a single `ERR_BUSY` chunk stayed in `ReadingDescriptor` for ever. The starvation was not
fixed, only reversed: before, a refused read starved IDENTIFY; after, an unidentified slot starved
the refused read. AS3 is the criterion on BOTH sides — "does not block the discovery of any other
slot or backplane" is symmetric, and each pass can have work for ever, so no fixed order between them
can satisfy it.

**Options:** (a) keep the fixed order and accept that whichever pass is second starves whenever the
first has permanent work — ruled out by the measurement, in both directions; (b) bound the IDENTIFY
scan's attempts per node per superframe the way the retry already bounds itself, which makes the
retry reachable but leaves the schedule's fairness resting on two independent bounds rather than on
the order itself, and still gives the scan every demand item of every superframe in which any node
has not yet had its attempt; (c) ALTERNATE the two passes by superframe parity, so each runs first in
every second superframe; (d) merge the two into one cursor over a combined candidate set, which
couples two different retry policies (one per superframe per node, versus one per demand item) into a
single loop.

**Recommendation:** (c), implemented (`CoreEngine::scan_identify()` and
`CoreEngine::retry_stalled_desc()`, ordered by `superframe_ & 1`). It bounds the harm by construction
rather than by a second policy constant: neither pass can be held off for more than one superframe
however the other behaves, whatever either's internal bound is. The per-node once-per-superframe
bound on the retry (`NodeRecord::desc_stalled_superframe`) and the rotating cursors of both passes
are unchanged. Reproducibility is preserved (FR-019/SC-001): the parity is read from `superframe_`,
which is the plan's own number — no wall clock, no call count. A healthy rig is scheduled exactly as
before, by construction: with no stalled node `retry_stalled_desc()` returns "nothing to do" without
touching any state, so swapping its position changes no transcript — demonstrated by the unchanged
AS1/AS2/SC-001/SC-005 whole-transcript cases. Demonstrated by "AS3: a stalled `READ_DESC` is still
retried while another slot never answers IDENTIFY" and "AS3: one transient `ERR_BUSY` chunk does not
lose a module when another slot never answers IDENTIFY" in `tests/unit/test_core_discovery.cpp`, both
written before the fix and both RED at `5fcbf5a` (`3 > 3` and `2 == 3`). What this entry does NOT
settle is unchanged from the entry it supersedes: whether a read refused for ever should eventually
be REPORTED rather than only retried quietly — there is still no `LifecycleKind` for a node stuck in
`ReadingDescriptor`.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** the 2026-09-28 entry "T022 (#693):
nothing bounds a descriptor read whose chunks are refused for ever, and R-07's order makes it starve
everything else" — its option (c) is adopted as before, but "after the IDENTIFY scan" is replaced by
"alternating with the IDENTIFY scan". **Related:** R-07 (demand scheduling order), R-09 (chunked
`READ_DESC`), trunk §8/§10.5, User Story 1 AS3, and the 2026-09-28 IDENTIFY-scan-order entry.

## 2026-10-07 — PR #871 (#688): `deep-verify-mutate` ran out of its 45-minute budget on a `core/`-only diff; three cuts, none to the gate

**Context:** PR #871's `deep-verify-mutate` run at `f7a2b99` was cancelled at the job's 45-minute
budget (`timeout-minutes`, from `agent-config.yml` on the default branch) before reaching the
survivor gate: 2m40s of instrumented build, then 42 minutes of `test_core_discovery` under the
runner on GitHub's 4 cores. The same oracle locally, 12 cores: 23m16s. Three causes, each measured
below, each cut without touching a `[policy]` constant (`timeout_ms`, `max_unlabelled_survivors`,
the mutator set) or the merge in `tools/mutate_report.py` that is the gate:

1. **The runner executed every scope dir's mutants, not the changed dir's.** `phase2_config`
   emitted one `includePaths` regex per `scope_dirs` entry — the gap the 2026-09-15 entry names and
   #596/#599/#601 file — and the oracle binaries link every scope library, so this `core/`-only
   diff executed 1592 mutants, 1144 of them `l3/` and `link/` ones the merge then discarded.
   Narrowed to the changed (or attested) dirs: 448 mutants, 6m56s, every in-scope verdict
   identical but three Killed→Timeout flips (both are kills) per
   `tools/mutate_diff_reports.py --scope-dirs core` — **demonstrated**. Pinned without Mull by
   `test_mutate_phase2_config_narrows_to_the_changed_dirs` and
   `test_mutate_phase2_config_of_an_attestation_is_the_attested_dirs` (`tools/refimpl/
   test_tooling.py`); a dir the filter misses still fails closed by `mutate_report.py`'s
   per-changed-dir rule, unchanged.
2. **A killed mutant ran the whole binary.** Kills are exit-status and Catch2 keeps going after a
   failure, so a mutant that stops discovery failed the cold-boot case in its first second and then
   ran every stall-horizon case (`kStallHorizonSuperframes` = 90) to its step budget: 77 of the
   448 `core/` mutants hit the 20 s `timeout_ms` that way — an **estimated** 1540 s of the run's
   ~2580 s CPU (77 × 20 s against 371 × the 2.8 s instrumented baseline). A scan of all 77 outside
   Mull, 12 at a time with Catch2 per-case shards: 65 finish in 23–59 s and 12 pass 60 s; the one
   of the 12 inspected case by case (`core_engine.cpp:594:79` `cxx_ne_to_eq`) is 65 bounded cases
   summing past 60 s, the slowest 19.5 s, and the other 11 are **assumed** the same shape — no
   infinite loop was found. `mutate.sh` now passes Catch2 `--abort` through the runner to the
   oracle (`mull-runner` hands trailing arguments to the test program: a bogus flag fails its
   baseline run, measured on 0.34.0). By construction a survivor is a run with no failure, as is
   the baseline, and `--abort` leaves both alone, so the flag can only shorten a kill; measured:
   6m56s → 1m56s, the same 44 survivors, 75 of the 77 Timeouts now Killed and no other difference
   (`mutate_diff_reports.py`) — **demonstrated**.
3. **The test rig's step budget was `target` superframes' worth, spent in full on a stall.**
   `run_to_superframe()` stepped `target × kStepsPerSuperframeBound × calls_per_byte_time` times
   before `FAIL()`, so a stalled engine cost one AS3 case 1.7–19 s at -O0. `run_until()` replaces
   it and fails at the stall — one per-superframe bound of steps in which no superframe opens —
   or at a superframe horizon, finite by construction (every step returns, counts toward the
   bound, or opens one of `horizon` + 1 superframes); the two 400000-step waits use it too. All 65
   cases still pass (1069615 assertions; the two `REQUIRE`s those waits ended with are now the
   helper's horizon). After cut 2 the remaining Timeouts went from 2 to 1.

End to end at `f7a2b99` plus these changes, 12 cores: `tools/mutate.sh --diff origin/main` in
254 s wall including the instrumented build, `test_core_discovery` 1m36.8s (was 23m16s),
`mutants=398 killed=373 survived=25 labelled[equivalent=25] unlabelled=0`, no stale label, PASS.
(398 rather than the 439 of the 2026-10-01 local runs: those ran in a tree whose
`core_engine.cpp` carried CRLF endings, so `git diff -U0 origin/main` marked every line changed
and gated 41 mutants on lines the PR does not touch — a superset, never a miss; `main` already
holds `core_engine.cpp` at 209 lines.) The CI time is **assumed** from these, ~3× at 4 cores and
well inside 45 minutes; it is to be read from the run, not from here.

Not done, because each needs a ruling: sharding the job across runners, lowering `timeout_ms`,
trimming the mutator set for the PR gate. #601's reporter half — the survivor/label scan still
covers every scope dir — is untouched too.

**Recommendation:** accept the three cuts as tooling and test changes under the standing rulings
(2026-08-29 triage gate, 2026-09-14 run-time path filters); close #596 and #599 with the PR and
leave #601 open for its reporter half.

**Ruling:** pending — human. **Amends:** `specs/001-protocol-foundation/contracts/tooling.md`
step 3 and `research.md` trap (5) in place — both said every scope-dir mutant runs. **Supersedes:**
none; the 2026-09-15 entry's "left for an issue" is done here. **Related:** #140/#153 (gate
budgets), #596, #599, #601, PR #593, PR #871.

## 2026-10-07 — The operation transcript records requests ISSUED, not `Master::begin` calls attempted

**Context:** tasks.md T023 (`specs/003-host-core-engine/`) says "one line per
`Master::begin` call: superframe number, opcode, dst, node_id" and fixes those four fields
and no fifth. It does not say what a *refused* call is. `link::Master::begin` can return
`Busy` (a transaction is already open, trunk §3), `PayloadTooLong` or `ReservedAddress`
(`link/master.hpp:66`), and `CoreEngine::begin_request()` can also refuse before reaching
`Master` at all, when its own L3 encoder rejects the request. Issue #694's enriched
acceptance criteria read the task text literally and required a line for every call
including the refused ones ("the record is of calls made"); the shipped code records only
accepted calls (`core/core_engine.cpp`, the sink invoked after `master_.begin() == Ok`), and
`tests/unit/test_core_discovery.cpp`'s `begin_request: a request the link refuses
(transaction open) is not recorded as issued` pins that. The repository owner's audit of
#694 against `main` (904acdf, 2026-10-07) called this out as "a decision, not a bug" and
asked for it to be settled either way.

**Recommendation:** record accepted calls only — reconcile the criterion to the shipped
behaviour rather than widen the record. Two reasons, both load-bearing rather than
aesthetic. (1) A `TranscriptEntry` carries no `Status`, so a refused line is
indistinguishable from an issued one; a reader comparing two transcripts could no longer
tell "this request went out" from "this request did not", which weakens the very comparison
the transcript exists for (spec SC-001/AS2). Distinguishing them means a fifth field, and
that is a tasks.md amendment, not a quiet addition here. (2) Whether a call is refused
depends on wire state at the instant of the call, and the caller chooses how often
`run_superframe()` is called — so a transcript that recorded refusals would vary with
clock-advance granularity, which spec SC-005 denies. Measured for reason (2), not argued: a
recorder emitting per transmission rather than per accepted transaction was patched into
`run_superframe()` and failed SC-005 immediately — the step-size criterion this reason rests
on — alongside AS1 and the new trunk §7 retry case (2 lines where 1 was expected). AS2 did
not fail and could not: it replays one script at one cadence twice, so a per-transmission
recorder adds the same extra lines to both transcripts; reason (1) is an argument from the
four-field entry rather than from that run. A `begin()` the `Master` ACCEPTS but defers to
honour `T_gap` is recorded, at the accepting call — it is an issued transaction (`busy()`
is already true).

**Ruling:** accepted calls only — taken 2026-10-07 under the owner's explicit delegation on
#694 ("Either reconcile the AC to the shipped, tested behaviour (accepted calls only) or add
the refused-call line and change that test — a decision"), which is the human ruling this
entry would otherwise be waiting for. Recorded in
`specs/003-host-core-engine/contracts/core-cpp.md` §"Operation transcript" rule 2 as the
transcript's contract, and pinned by the two refusal cases in
`tests/unit/test_core_discovery.cpp` (`Busy` and the encoder's payload limit), both of which
now assert the transcript is untouched rather than only the engine's outstanding-transaction
state. No `core/` behaviour changed under this ruling.
**Supersedes:** none — first entry on the transcript's contract. **Related:** #694 (T023),
#688 (T017), tasks.md T023, `contracts/core-cpp.md`.

## 2026-10-08 — T027 (#698): `CoreStatus` has no value for a `SetParam` the protocol cannot carry

**Context:** `protocol/omgp-protocol.yaml` gives `SET_PARAM`'s request value `max: 4095`
(`LIMIT_param_value_max`), and `l3::encode_set_param` refuses above it with
`Status::OutOfRange` (`l3/l3_payload.cpp:206`). T027's issue body (#698) asks that "a value above
4095 is rejected at the API boundary; nothing enqueued, nothing on the wire". But
`contracts/core-cpp.md`'s `CoreStatus` block — `Ok`, `NoFreeNodeId`, `QueueFull`,
`NotDiscovered`, `RequestIdReused` — has no value that says so, and `set_param()` returns
`CoreStatus`. *Verified by reading both artefacts at 20440ac.*

**The three options.** (a) Queue it anyway and let the encoder refuse it at issue time. The only
report channel there is FR-023's `ParamSetFailed`, delivered through `drain_callbacks()`
superframes later — and a `Set` carries no `ParamRequestId` (data-model.md §6), so the
application learns that *a* set failed with a reason it must map back to its own call by
`param_id` alone. For a caller error detectable synchronously that is a worse answer than a
return value, and it spends a demand slot and a wire transaction to deliver it. (b) Clamp to
`LIMIT_param_value_max`. Rejected outright: it writes a parameter value the caller did not ask
for, and L3 sets are absolute (CLAUDE.md rule 2), so the clamped value would be the module's
new state with nothing reported. (c) Add a `CoreStatus` value and refuse at the boundary.

**What was done:** (c). `CoreStatus::InvalidValue` is added to `core/core_types.hpp` and to
`contracts/core-cpp.md`'s block in the same change, each citing this entry; `set_param()`
checks `value > LIMIT_param_value_max` after the `NotDiscovered` check and before touching the
ring. Demonstrated by `set_param: a value the protocol cannot carry is refused at the API
boundary, not queued to fail later` in `tests/unit/test_core_params.cpp`, whose second section
accepts `LIMIT_param_value_max` itself so the bound is not off by one; the bound is the
generated symbol, never the literal 4095 (CLAUDE.md rule 4), so a YAML change moves both.

**What this does NOT settle.** `GET_PARAM` carries no value, so it needs no such check, and
`scope` is NOT validated here: protocol-l3 §7 gives module scope `0xFF` and channel scopes, but
no artefact in this repository enumerates the legal set for a given module — the descriptor
does, per parameter, and reading it to validate at the API boundary is work no task owns. An
out-of-range `scope` is therefore passed through to the module, which answers
`ERR_UNKNOWN_TARGET` (0x03, the YAML's own "unknown param/channel"), and that answer reaches
the application as
FR-023's report. Stated as the **assumed** division of labour, not a demonstrated one. Nor does
this entry settle whether `InvalidValue` should also cover a `param_id` above
`LIMIT_max_params` (256 — every `uint8_t` is inside it today, so the check would be
unreachable and is not written; *proved by construction* while that limit holds).

**Recommendation:** ratify (c). The alternative that keeps the contract's five statuses is (a),
which converts a synchronous caller error into an asynchronous, uncorrelated report.

**Ruling:** pending — human. **Amends:** `specs/003-host-core-engine/contracts/core-cpp.md`'s
`CoreStatus` block in place, with a dated marker. **Supersedes:** none. **Related:** #697, #698,
spec FR-023/FR-024, R-10, protocol-l3 §7.

## 2026-10-08 — T028/T029 (#699, #700): the fair share, the demotion threshold and the demoted-item rotation are all undefined

**Context:** FR-028 demotes a target that "consistently exceed[s] their fair share of the
superframe budget", and `research.md` R-11 says "more than a configured number of consecutive
superframes". Neither the share, the threshold, nor the rotation is defined anywhere this
implementation could read it:

- **The share.** The only definition in any artefact is `research.md`'s and `tasks.md`'s
  identical parenthetical, "the remaining demand budget divided by the number of targets
  currently competing for it". `data-model.md` §9 is silent; `spec.md` FR-028 says only "fair
  share". Neither says what a competing target is, nor when the divisor is sampled.
- **The threshold.** No constant exists in `protocol/omgp-protocol.yaml`, the generated header,
  `data-model.md` or `research.md`. *Verified by grep.*
- **The rotation.** `tasks.md` says a demoted target's item "is skipped to the back of that ring
  for this superframe"; nothing bounds that, so a ring whose every item is demoted would rotate
  for ever.

**What the measurements showed, and why the literal reading was not taken.** On the SC-001
benchmark rig (3 backplanes, 12 modules, all Discovered), measured at this head:

| quantity | measured |
|---|---|
| an honest `GET_STATUS` round trip | 380-400 us |
| `budget_.remaining_us` after the three mandatory polls | ~420 us of the 2000 us period |
| one node's `READ_DESC` (56 payload bytes) | ~760 us |
| one node's `SET_PARAM` (4 payload bytes) | ~390 us |

Taken literally, "remaining demand budget / competing targets" is ~420/12 = **35 us** whenever a
twelve-node burst is queued — below *every* transaction this trunk can perform, so every target
overruns and the whole rig is demoted for being busy. That is not a tuning problem: the mandatory
polls (FR-002) legitimately consume most of the period, so any share computed from what they
leave, divided among queued targets, is smaller than a single transaction.

**What was done.**

1. **The share is `period_us / (enrolled + 1)`** — the targets a superframe must serve, being one
   status poll per enrolled backplane (FR-002) plus the demand slot (FR-004). On the benchmark rig
   that is 500 us: an honest poll (380-400) is inside it and an expensive one (530, measured) is
   not. It depends on enrolment alone, so it does not move with what is queued or with the order
   this superframe's traffic went out in — which SC-005's determinism needs, and which the
   literal reading would not give. *Demonstrated* by `FR-027: the fair share is derived from the
   period and the enrolled count...` and by SC-007's case in
   `tests/unit/test_core_scheduler.cpp`.
2. **Only a backplane's own `GET_STATUS` is charged**, and node-level demotion is not set at all.
   Two reasons, both measured: the two poll kinds carry different payloads, so a backplane
   charged for `GET_STATUS` and `BP_SLOT_MAP` alike alternates over and under any single share
   and `consecutive_overrun_superframes` never accumulates — it measures superframe parity, not
   the backplane; and a node's demand transactions are not comparable to each other at all
   (READ_DESC ~760 us against SET_PARAM ~390 us), so charging them against one share demotes
   every node that is merely reading a descriptor. SC-007, the only acceptance scenario for
   demotion, is a backplane case. The `NodeRecord` fields stay and `target_demoted()` still
   honours `nodes_[].demoted`, so a node demoted by any later task is respected by the rotation.
   A standing overrun therefore takes `2 x kDemoteAfterOverrunSuperframes` superframes to demote,
   because `GET_STATUS` is issued on alternate superframes — the "bounded number of superframes"
   SC-007 asks for, *demonstrated* at 6 on the benchmark rig.
3. **`kDemoteAfterOverrunSuperframes = 3`**, a `core/` constant and not a YAML limit: it is a
   scheduling policy with no protocol meaning — nothing on the wire depends on it and no other
   implementation has to agree about it, so CLAUDE.md rule 1 does not reach it and rule 4's "no
   restated spec constants" does not either. Three by analogy with trunk §7's
   `TRUNK_suspect_after_failures`.
4. **The rotation makes at most one pass** and serves the original head when every item is
   demoted. FR-028 demotes PRIORITY; a ring that served nobody would be starvation, which is the
   thing demotion exists to avoid. Bounded by construction (the pass count is the size read once).

**What this does NOT settle.** Whether the share should adapt to what a superframe actually
served rather than to enrolment (it would then move with the traffic, and SC-005's determinism
case is what makes that a real cost, not a hypothetical one); whether node-level demotion should
exist at all, and if so against what per-opcode baseline; and whether the threshold belongs in
`agent-config.yml`-style configuration rather than in `core/`. Each needs an artefact, not a
code change.

**Recommendation:** ratify 1-4 as the implementation's own definitions, and record the share and
the threshold in `data-model.md` §9 so the next reader finds them where they are looked for.

**Ruling:** pending — human. **Amends:** none (the artefacts are silent rather than wrong).
**Supersedes:** none. **Related:** #696, #699, #700, spec FR-027/FR-028, SC-005, SC-007, R-07,
R-11, `tasks.md` T028/T029.

## 2026-10-08 — T025 (#696): `MockL3Node` cannot express "#110 F2c"'s padded `ERROR.detail`, so SC-007's cost is a delay

**Context:** the ADOPTED 2026-09-06 entry "#110 F2c" names "the padded `ERROR.detail`
amplification" as how a backplane's answers come to cost several times an honest poll's, and
SC-007's demotion scenario is built on it. `MockL3Node` cannot produce that standing condition:
`build_error()` encodes an empty detail (`tests/support/mock_l3_node.cpp`), an `ErrorStep` is a
WILDCARD consumed by the first request of any class rather than a class's steady state
(`contracts/mock-l3-node.md`), and a `StatusBlock`'s encoding is fixed — so there is no way to
make one backplane's every status poll expensive by padding. *Verified by reading the double and
its contract.*

**The two options.** (a) Extend the double to pad a payload. It would then have to build that
answer itself rather than through the real codecs, which is the one thing its own file header
forbids ("Real codecs only"), and a padded `StatusBlock` is not a thing the codec can encode at
all. (b) Give the double a per-address answer DELAY, so a backplane's answer is protocol-legal
and simply late.

**What was done:** (b). `MockL3Node::set_answer_delay(addr, extra_us)` adds to trunk §9's
turnaround at the one place an answer's start instant is computed; every answer is still built by
the real codecs and every byte is unchanged. The host measures elapsed time, so what reaches
FR-027's budget is the same kind of fact either way — a target that costs more than its share.
The delay is kept inside `T_resp` so the answer still ARRIVES: an expensive answer, not a lost
one, which is what keeps SC-007 distinct from a timeout case.

**Recommendation:** ratify (b), and amend `contracts/mock-l3-node.md` with the new helper if the
double's contract is to stay complete — not done here, since the contract is T012's.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #696, T012,
the 2026-09-06 "#110 F2c" entry, spec SC-007.

## 2026-10-08 — T028 (#699): node-level demotion IS charged after all, against the same share

**Supersedes** this same day's "T028/T029 (#699, #700): the fair share, the demotion threshold and
the demoted-item rotation are all undefined", point 2 only. Points 1, 3 and 4 of that entry (the
share, the threshold, the rotation bound) stand unchanged and are still pending — human.

**Context:** that entry's point 2 reduced FR-028 to its backplane half — only a backplane's own
`GET_STATUS` was charged against the fair share, and nothing set `nodes_[].demoted`. The reason
given was comparability: MEASURED on the benchmark rig, one node's `READ_DESC` costs ~760 us
against a `SET_PARAM`'s ~390, so charging both against one 500 us share demotes a node for merely
reading a descriptor. The reduction was disclosed, but it diverges from artefacts that say the
opposite in three places — spec FR-028 ("a node, **or** of the modules behind a backplane"),
`tasks.md` T028 ("per backplane/node", and "or of a demoted node itself") and SC-007 ("a backplane
**or node** whose transactions cost several times an honest transaction's duration"). A pending
recommendation is not a ruling, so the code could not stand on it.

**What was done:** the node half is implemented. `account_overrun()` charges a node for its own
DEMAND transactions — `EventDrain`, `ReadDesc`, `ParamSet`, `ParamGet` — against the same
`fair_share_us()` a backplane's poll is charged against, and demotes or clears through the same
`set_demoted()`. `IDENTIFY`, `BP_SLOT_MAP` and the enrolment probe stay charged to nobody: the
probe because FR-003 makes it unconditional, `BP_SLOT_MAP` for the measured parity reason the
superseded entry gave (which was about the BACKPLANE and still holds), and `IDENTIFY` because a
node not yet Discovered has no demand item to deprioritise. Charged at most ONCE per node per
superframe (`NodeRecord::overrun_charged_superframe`), which is what keeps the counter beside it
counting superframes and not transactions — the budget can admit two demand items in one
superframe and both may belong to the same node.

**The comparability cost, restated as what it actually is.** A node whose descriptor runs to more
than two chunks will be demoted while reading it, and that is now accepted rather than avoided: it
genuinely is consuming more than its share, FR-028's remedy is to reduce demand PRIORITY, and
`rotate_past_demoted()` still serves a demoted item — last, never not at all — with the demotion
clearing on the node's next transaction inside the share. The honest-rig control holds:
`FR-027: the fair share is derived from the period and the enrolled count, so a healthy rig
demotes nothing` and the whole US1 discovery suite are green with the node half live, so on the
rigs this repo exercises the churn the superseded entry feared does not occur. That is a control
on those rigs' descriptor sizes, not a guarantee for every rig (CLAUDE.md rule 11).

*Demonstrated by* `FR-028: a node whose own demand transactions consistently exceed the share is
demoted in its own right` in `tests/unit/test_core_scheduler.cpp` — the node's measured cost is
asserted over the share, `LifecycleKind::Demoted` is delivered with `demoted_is_backplane ==
false`, every enrolled backplane keeps its three status polls throughout (FR-002), and
`DemotionCleared` follows once the cost returns to normal.

**What this does NOT settle.** Whether a node's share should be per-opcode-class rather than one
number — the question the superseded entry raised, which this change answers with "one number,
and accept the descriptor-read case" rather than resolves. An artefact-level answer would be a
per-class baseline in `data-model.md` §9.

**Recommendation:** ratify, and record in `data-model.md` §9 both the share and which transaction
kinds each target is charged for, so the next reader does not have to read `account_overrun()` to
find out.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** point 2 of the 2026-10-08
"T028/T029 (#699, #700)" entry. **Related:** #696, #699, #700, PR #907 red-team finding 2, spec
FR-028, SC-007, `tasks.md` T028.

## 2026-10-08 — T028 (#699): a node's demotion counter counts charged TRANSACTIONS, not consecutive superframes

**Supersedes** one claim of this same day's "T028 (#699): node-level demotion IS charged after
all, against the same share" — its sentence "Charged at most ONCE per node per superframe
(`NodeRecord::overrun_charged_superframe`), which is what keeps the counter beside it counting
superframes and not transactions — the budget can admit two demand items in one superframe and
both may belong to the same node." The marker and the reason for it stand; the clause after the
dash does not, and the rest of that entry is unaffected.

**Context:** `research.md` R-11 says a target is demoted after "more than a configured number of
**consecutive superframes**" over its share, and spec FR-028 says "**consistently** exceed". The
backplane arm of `account_overrun()` satisfies that reading: every enrolled backplane answers a
`GET_STATUS` on alternate superframes (trunk §6), so its counter advances or resets on a fixed
cadence and a standing overrun demotes in `2 x kDemoteAfterOverrunSuperframes` superframes.

The node arm does not, and `overrun_charged_superframe` does not make it. A node is charged only
when it COMPLETES a demand transaction, and `set_demoted()` is reached from nowhere else, so a
superframe in which the node has no demand item neither advances nor resets
`consecutive_overrun_superframes`. `overrun_charged_superframe` bounds the charge to one per
superframe — its own reason, so that one superframe cannot advance the counter twice — and says
nothing about consecutiveness. For a node the threshold therefore counts consecutive CHARGED
TRANSACTIONS, however far apart they fall: three `SET_PARAM`s over the share at superframes
1 000, 2 800 000 and 5 600 000 demote the node exactly as three in six superframes do, on
evidence spanning ~3 hours of uptime at `T_poll` = 2 ms. *Verified by reading*
`account_overrun()` and `set_demoted()`, and *demonstrated by* the case `FR-028: a node's overrun
counter advances once per CHARGED TRANSACTION, however far apart in time, and only another
charged transaction clears it` in `tests/unit/test_core_scheduler.cpp`, whose three charges are
asserted to be spread over more superframes than the threshold.

**The second half of the same asymmetry:** the clear is transaction-driven too. A node demoted
and then quiet keeps `demoted` for the process lifetime — only another charged transaction
reaches `set_demoted()`'s not-over branch, and only an emptying slot (FR-010) resets the record.
Harmless in the scheduler, since demotion reduces demand PRIORITY and a node with no demand item
has none to reduce; visible to an application reading the lifecycle stream, which sees a
`Demoted` with no matching `DemotionCleared`. Asserted as present behaviour in the case's first
SECTION, so a later decision to age the flag out fails a test rather than passing silently.

**What was done:** nothing in the mechanism. The two comments that claimed the counter counts
superframes (`core/core_types.hpp` on the field, `core/core_engine.cpp` in the node arm) now say
what it counts and name this entry; the behaviour is pinned by the case above rather than left to
a comment. Matching R-11 literally would need either a per-superframe charge for every enrolled
node (a measurement for a node with no transaction that superframe — there is none to make) or an
aging rule that decays the counter over idle superframes with a configured horizon. Both change
what FR-028 means, so both are artefact decisions.

**Recommendation:** rule on one of three. (a) Ratify as-is and amend R-11 to say "consecutive
charged transactions" for the node arm — the smallest change, and what the code now documents.
(b) Add an aging rule: `consecutive_overrun_superframes` decays to 0 after N idle superframes,
with N recorded in `data-model.md` §9 beside the threshold. (c) Charge a node per superframe it
is served in rather than per transaction — which, given `overrun_charged_superframe`, is already
what happens, so it is a third option only if the share itself becomes per-superframe. (a) is
recommended: FR-028's own word is "consistently", which a count of charged transactions
satisfies, and (b)'s horizon is one more undefined constant.

**Ruling:** pending — human. **Amends:** none (R-11 is wrong about the node arm rather than
silent; the amendment is what (a) proposes). **Supersedes:** the one quoted clause of the
2026-10-08 "T028 (#699): node-level demotion IS charged after all" entry. **Related:** #696,
#699, PR #907 review round 2 finding 1, spec FR-028, SC-007, R-11, `tasks.md` T028.

## 2026-10-08 — T028 (#699): the fair share needs a FLOOR, because a quotient of the period demotes a healthy rig for its size

**Supersedes** the second sentence of point 1 of this same day's "T028/T029 (#699, #700): the
fair share, the demotion threshold and the demoted-item rotation are all undefined" entry — "On
the benchmark rig that is 500 us: an honest poll (380-400) is inside it and an expensive one
(530, measured) is not." That is true of the benchmark rig's THREE backplanes and of no larger
rig. The share is now `period_us / (enrolled + 1)` **floored at 450 us**; the rest of that
entry's point 1, and points 2-4, are unaffected.

**Context:** `period_us / (enrolled + 1)` shrinks with enrolment while a transaction's cost does
not — an honest `GET_STATUS` round trip costs what it costs whatever else is enrolled.
protocol-l3 §2 makes `ADDR_backplane_min..ADDR_backplane_max` (0x01..0x0F) **fifteen** legal
backplanes, so the unfloored quotient crosses an honest poll's cost between four enrolled and
five. MEASURED at this head, on honest rigs with no expensive answer scripted anywhere:

| enrolled backplanes | unfloored share | worst honest poll | backplanes demoted |
|---|---|---|---|
| 3 | 500 us | 400 us | 0 |
| 4 | 400 us | 400 us | 0 |
| 5 | 333 us | 400 us | 5 |
| 6 | 285 us | 400 us | 6 |
| 15 | 125 us | 410 us | 15 |

Every one of those backplanes answered normally. The consequences are worse than a spurious
report: with every target demoted, `rotate_past_demoted()` finds nothing servable and serves the
head, so FR-028's demand-priority ordering is a no-op exactly on the rigs large enough to need
it, and SC-007's `Demoted` stops distinguishing an expensive backplane from any backplane. This
is the same failure mode the entry above rejects the artefacts' literal share for ("below *every*
transaction this trunk can perform, so every target overruns and the whole rig is demoted for
being busy") — the replacement had it too, two backplanes later. *Found by* red team round 3 on
PR #907 (ATTACK A1), *reproduced by* the case `FR-027/FR-028: a wholly HONEST rig demotes no
backplane at any legal enrolled count`, which was RED at `daaec39` for 5, 6, 9 and 15 enrolled
and green for 3 and 4.

**What was done:** `kMinFairShareUs = 450` in `core/core_engine.cpp`, a floor under the quotient.
The quotient still falls with enrolment until the floor binds (500 at three enrolled, 450 at
four, the floor from five to fifteen), so the share is still a share and the enumeration bound
is still observable — `FR-028: the fair share counts every enrolled backplane, including the
last address` still reads a strictly smaller share at four than at three.

**What is honest about 450 and what is not.** It is CALIBRATED, not derived: MEASURED, an honest
poll costs 340-410 us (the spread is `BP_SLOT_MAP`'s payload against `GET_STATUS`'s, and the slot
count) and SC-007's protocol-legal expensive answer costs 530, so the floor has to sit between
them and 450 is the midpoint. No spec symbol lands in that window — `T_resp + T_turn + T_gap` is
270, and one worst-case frame each way is 2910, larger than the whole period. The window is as
narrow as it is because `MockL3Node`'s expensive answer is only ~1.3x an honest one (a
turnaround delay bounded by `T_resp`, per this day's "`MockL3Node` cannot express '#110 F2c''s
padded `ERROR.detail`" entry) where SC-007's own wording is "several times an honest
transaction's duration". Both sides are therefore pinned by cases rather than argued: the honest
case above fails if an honest poll ever reaches the floor, and SC-007's case fails if an
expensive one does not exceed the share. A drift in either cost turns a case red rather than
quietly stopping the share from discriminating.

**Also corrected in code, and NOT a question:** a transaction that never answered is no longer
charged. FR-028 demotes on "measured transaction durations"; what elapses on a failure is
`link::Master`'s retry and timeout window (trunk §7, MEASURED ~1270 us against a 500 us share),
so three silent transactions demoted the target and reported a budget overrun for a trunk fault,
on top of the SUSPECT/OFFLINE transitions `health_` already reports for the same silence. The
charge now sits below `complete_request()`'s `!answered` branch. *Found by* red team round 3
(ATTACK A2), *demonstrated by* `FR-028: a transaction that never ANSWERS is a trunk fault, not a
budget overrun`. Recorded here only because it narrows what point 2 of the entry above means by
"charged", not because anything is undecided.

**What this does NOT settle.** Whether the share should scale with the WIRE RATE. At
`TRUNK_bit_rate_fallback` an honest round trip is ~3100 us — longer than the whole `T_poll`
period — so at the fallback rate every transaction exceeds every share and the whole rig demotes,
floor or no floor. That is pre-existing and unchanged by this entry, and it is a property of an
absolute share rather than of the floor: a share expressed in microseconds cannot be right at two
rates that differ by 8.7x (trunk §7). No test covers it, because nothing in US2 drives the
scheduler at the fallback rate.

**Recommendation:** rule on one of three. (a) Ratify the floor and record both it and the share
in `data-model.md` §9 beside the threshold — the smallest change, and what the code now
documents. (b) Define the share in units of a transaction rather than of the period — "a target
is demoted when its measured cost exceeds N times the cheapest honest transaction measured on
this trunk" — which is SC-007's own wording, needs no calibrated constant and is rate-independent,
but needs `MockL3Node` to be able to script an answer several times an honest one before any case
can discriminate N. (c) Scale the share with `master_.bit_rate()`. (a) is recommended now and
(b) as the follow-up it implies, because (b) changes what FR-028 measures and (c) alone leaves
the calibration problem where it is.

**Ruling:** pending — human. **Amends:** none (FR-028 says "fair share" and no artefact defines
it; the floor is this implementation's choice, like the share it floors). **Supersedes:** the
second sentence of point 1 of the 2026-10-08 "T028/T029 (#699, #700): the fair share, the
demotion threshold and the demoted-item rotation are all undefined" entry. **Related:** #699,
#700, PR #907 red team round 3 findings 1 and 2, spec FR-027/FR-028, SC-007, R-11, `tasks.md`
T028.

---

## 2026-11-23 — T039 (#710): WHOSE events a status poll's `event_pending` count is, when only backplanes are polled

**Context:** FR-015 makes "a nonzero `event_pending` count" the trigger for draining a node's
queued events, and FR-002 requires the engine to collect that count "for every node it reports
on". Three facts in the artefacts do not meet:

- `protocol-l3` §3.3's status block carries exactly ONE `event_pending` byte, for the node that
  answered. There is no per-slot count and no per-slot event mask anywhere in the v1 wire
  format.
- `protocol-l3` §3.1 addresses `GET_STATUS` to any node, but trunk §6's superframe — and FR-002
  itself — give a status poll to every enrolled BACKPLANE and to no module. `CoreEngine` has
  never issued a `GET_STATUS` to a module id, and no task in `tasks.md` adds one.
- `EventDrainItem` (`data-model.md` §6) names a MODULE: `core/`'s event ring is indexed into the
  `NodeRecord` table, and T029's drain loop drops an item whose `node_id` is not a Discovered
  module. So a backplane address cannot be the subject of an event drain even in principle.

Read together, the only count the host can actually observe is a BACKPLANE's, and the only thing
it can drain is a MODULE. Nothing in the artefacts bridges the two. The nearest statement is the
2026-09-03 "Bridged replies after ERR_BUSY" entry, which already assumes the bridge-side reading:
"a backplane that answers event reads from its own prefetch cache (which the `event_pending`
status summary already gestures at)". The hardware side agrees — `docs/omgp-spec-v0.7.md` A12's
IRQ# is an SMBALERT-style per-module alert line the backplane aggregates — but IRQ# sampling,
per-slot masking and backplane event caching are all F4/firmware matters, not L3 ones.

**What T039 implemented, and what it costs.** A backplane's count is read as a SUMMARY over the
modules it bridges for: a `GET_STATUS` answer with `event_pending > 0` enqueues ONE
`EventDrainItem` for the next Discovered module behind that backplane in rotation
(`BackplaneRecord::event_sweep_next_id`), and WHICH module actually had events is resolved by
asking them over successive polls — a module with nothing queued answers `EVT_NONE` (§3.4), which
terminates its own drain with nothing delivered and nothing re-queued. A poll naming a module id
directly (no path produces one today) enqueues for that module alone, so a later story that polls
modules needs no change here.

Bounded and idempotent: at most one item per node at a time (`NodeRecord::event_drain_pending`),
at most one `GET_EVENT` per node per superframe turn (FR-025), one sweep step per status poll, and
`GET_EVENT` is the protocol's own drain-one-repeat-until-empty operation (CLAUDE.md rule 2). The
cost of the missing attribution is one `GET_EVENT` per poll that reports a count — paid in demand
slots only, never in a status poll's or the enrolment probe's place (FR-028) — plus up to k polls
before the module that actually holds an event is the one asked, where k is the number of
Discovered modules behind that backplane.

**Why one per poll and not one per sibling** (this is the measured half, not a reading). The first
implementation enqueued an item for every Discovered module on every poll that reported a count.
Because events are drained ahead of the other demand kinds (FR-020), that lets a backplane
reporting a standing count it cannot justify hold its own slots out of discovery: on a 16-slot
rig, 5 of 16 modules discovered in 400 superframes and 980 `GET_EVENT`s issued, against 16 of 16
and no `GET_EVENT` for the same rig reporting no events — the pathology
`NodeRecord::desc_stalled_superframe` already records for `READ_DESC`, and what US1 AS3 ("does not
block the discovery of any other slot or backplane") and SC-006 forbid. With one sweep step per
poll the same two arms read 16 of 16 and 16 of 16, with 198 `GET_EVENT`s in the reporting arm —
*demonstrated by* `SC-006/US1 AS3: a backplane's standing event_pending does not delay the
discovery of the modules behind it`, which fails on the every-sibling form. Note that the reading
ITSELF is unchanged by this and still wants a ruling; the rotation only bounds its cost.

**Alternatives considered.** (a) Treat the count as the polled node's own and enqueue only when
the polled id is a module — rejected: nothing in production ever polls a module, so FR-015 would
be dead code and US4 unimplementable without a second scheduler change no task owns. (b) Add
module-level `GET_STATUS` polling to the superframe — rejected as speculative scope: it changes
FR-002's own traffic, costs one transaction per module per period, and belongs to a human ruling
on the superframe plan, not to T039. (c) Wait for a per-slot event mask in `BP_SLOT_MAP` or a new
backplane opcode — the cleanest answer and a T3 protocol change (rule 1), outside this task.

**Recommendation:** ratify (the implemented reading) by stating in `protocol-l3` §3.3 that a
BACKPLANE's `event_pending` is a summary count over the modules it bridges for, with no per-slot
attribution in v1, and in `spec.md` FR-002/FR-015 that the host resolves attribution by draining
each Discovered module behind a reporting backplane. If per-slot attribution is wanted instead,
(c) is the shape to rule on — a slot bitmap alongside `BP_SLOT_MAP`'s own, which would make the
fan-out above exact and is a YAML + docs change in one commit.

**Also recorded, and NOT questions** (both are this implementation's choices where the artefacts
are silent, in the shape `kMinFairShareUs` and `kDemoteAfterOverrunSuperframes` already took):

1. **FR-026's "configured budget"** is `kEventRateWindowSuperframes = 8` (the window, derived
   from `TRUNK_T_poll_us`, never restated in microseconds) and `kEventRateBudgetPerWindow = 4`
   events, both in `core/core_types.hpp` and both read from there by
   `tests/unit/test_core_events.cpp` rather than restated as literals. No YAML symbol names an
   event-rate budget and none should: it is a host policy with no wire meaning. Reasoning and the
   two cases that pin either side of it are at the declaration.
2. **`NodeRecord::event_drain_pending`** is a new field, not a `data-model.md` §3 one, appended
   for the reason given at its declaration: FR-015's trigger is a LEVEL re-observed by every
   poll, and without the flag one item per poll would fill §6's drop-newest ring and then refuse
   the re-enqueue of a node that really does have a backlog.

**Ruling:** human, 2026-12-22: **ratify the fan-out** (recommendation above). The `docs/protocol-l3.md` §3.3 sentence is the maintainer's to add. See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 7. **Amends:** nothing yet; the recommendation above would amend
`protocol-l3` §3.3 and `spec.md` FR-002/FR-015, both human-ruling artefacts. **Supersedes:**
none. **Related:** #709, #710, the 2026-09-03 "Bridged replies after ERR_BUSY" entry (same
prefetch-cache reading), 2026-09-06 "#110 F6", spec FR-002/FR-015/FR-025/FR-026, SC-002, SC-006,
`data-model.md` §3/§6, R-07's 2026-09-21 correction, `tasks.md` T039.

---

## 2026-11-23 — T039 (#710): an UNALLOCATED event type never reaches `core/` — the L3 codec refuses it

**Context:** CLAUDE.md rule 7 and `protocol-l3` §4.2 require unknown event types to be IGNORED,
and #710's own acceptance criteria asked for one step more than that: that "any unallocated code"
arrive at the application "as a plain `ModuleEvent` carrying the type verbatim". It cannot, and
the obstacle is one layer below `core/`: `l3::decode_get_event_resp` returns `OutOfRange` for any
`event_type` outside §3.4's own set (`l3/l3_payload.cpp`'s `valid_event()` — the allocated codes
plus `EVT_USER_DEFINED_MIN..MAX`), and `l3::encode_get_event_resp` refuses to build one, so
`MockL3Node` cannot even script such an answer. An unallocated `0x05..0xEF` code is therefore
dropped by the codec and `core/` sees an undecodable answer, which it ignores.

**Why T039 left it there.** Ignoring is exactly what rule 7 mandates ("unknown event types are
ignored"), nothing crashes, over-reads or hangs, and the node stays enrolled — *demonstrated by*
`CLAUDE.md rule 7: a reserved or user-defined event type is passed through uninterpreted`, whose
own section asserts both codec refusals so that a later widening of the codec shows up as that
file's business too. Delivering such a code verbatim would mean widening an `l3/` codec and its
golden vectors and Python reference — F1 ground truth, named Out of scope on #710, and arguably a
rule-1 question about what `events:` in the YAML means.

**What is genuinely undecided.** Whether a strictly forward-compatible host should distinguish
"an event type I do not know" (deliver it, let the application decide) from "a malformed GET_EVENT
answer" (ignore it). Today both are the same outcome. The reserved and user-defined codes the
codec DOES accept — `EVT_PARAM_CHANGED_LOCALLY` and the whole `0xF0..0xFF` range — are already
delivered verbatim with no per-type branch, so the question only bites for codes the YAML has not
allocated at all.

**Recommendation:** leave the codec as it is for v1 and record the narrowing in `protocol-l3`
§3.4 ("a host MAY ignore an event type outside this set; the codecs refuse it"), OR — if
forward compatibility is to be strict — widen `valid_event()` to accept any code and let the
consumer decide, with the golden vector and Python reference moved in the same commit. The first
is recommended: an unallocated code on a v1 wire is a protocol violation, and the second spends a
T3 change on a case no conforming module can produce.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #709, #710,
CLAUDE.md rule 7, `protocol-l3` §3.4/§4.2, `l3/l3_payload.cpp` `valid_event()`,
`protocol/omgp-protocol.yaml` `events:`.

---

## 2026-11-23 — T039 (#710): FR-025's K=1, SC-002's bound and FR-026's rate budget cannot all hold for a backlog of five events or more

**Context:** raised by the red-team pass on PR #952 (finding 2) and re-measured here. Three
requirements meet at one number and disagree:

- **FR-025** paces a node at one drained event per its own superframe turn (K=1). On a settled
  one-module rig that is one event per status-poll period of its backplane — **measured 1900 µs**
  per event at this head.
- **SC-002** bounds delivery at "that node's backplane's poll period + two superframe periods" =
  `4 × TRUNK_T_poll_us` = **8000 µs**. At 1900 µs per event only the first FOUR of a node's queued
  events can ever meet it; the fifth lands at 9420 µs by K=1 alone.
- **FR-026**'s budget, as this task configured it (`kEventRateBudgetPerWindow = 4` per
  `kEventRateWindowSuperframes = 8`), then reports the FIFTH drain in a window as a flood:
  `LifecycleKind::NodeEventFault`, after which the node is not drained for the rest of a window,
  which pushes the sixth event to 26520 µs.

Measured at this head (a scratch case, run and then deleted — it cannot be committed without
asserting a spec breach as expected behaviour): six events queued on one module, each truthfully
reporting its own `remaining_count` (5,4,3,2,1,0), status block reporting 6. All six are delivered
(FR-015/FR-016 hold), `GET_EVENT` issued 17 times, `NodeEventFault` reported once, deliveries at
+1900, +3760, +5660, +7520, **+9420**, **+26520** µs against an 8000 µs bound.

**What this is and is not.** Not a defect in the detection or drain code: every individual
requirement is implemented as written, and the arithmetic above follows from FR-025 and SC-002
alone for events 5 and beyond. What belongs to this task is the CONSTANT: with K=1 capping a
node at ~4 drains per `kEventRateWindowUs`, any budget low enough for FR-026's defence to be
reachable at all is also low enough to fault an honest module with budget+1 genuinely queued
events — `note_event_drained()` counts drained events and has no way to tell a finite backlog from
an unbounded flood (by construction: it reads neither `remaining_count` nor any finiteness
signal). So no choice of the two constants fixes this; raising the budget above the achievable
per-window rate would instead make FR-026 unreachable and is refused by
`FR-026: an over-budget node is reported NodeEventFault and stops being drained`.

**Alternatives considered.** (a) Raise `kEventRateBudgetPerWindow` — rejected above: unreachable
defence, and it only moves where the honest backlog is faulted. (b) Charge the budget only while
the node's reported `remaining_count` is NOT decreasing, so that a decrementing backlog is never a
flood — plausible, and it makes the defence depend on a field FR-025 calls advisory and #110 F6
says must size and bound nothing; a ruling, not an implementation detail. (c) Amend SC-002 to
bound the FIRST event of a backlog rather than every event, which is what K=1 plus the bound can
actually deliver. (d) Amend FR-026 to be a defence against a node that answers every `GET_EVENT`
with another event for ever (unbounded), measured over a long window rather than a rate.

**Recommendation:** (c) + (d) together — amend SC-002 to bound the first delivery of a backlog
(every event, for backlogs within the window the bound can serve) and restate FR-026 as an
unbounded-stream defence, then re-derive the two constants from the amended text. Until then the
constants stay as they are, the behaviour above is the behaviour, and this PR should not be read
as evidence that SC-002 holds for backlogs of five or more.

**Ruling:** pending — human. **Amends:** nothing yet; the recommendation would amend `spec.md`
SC-002 and FR-026, both human-ruling artefacts. **Supersedes:** none. **Related:** #709, #710, PR
#952 red-team finding 2, spec FR-015/FR-016/FR-025/FR-026, SC-002, SC-006, R-07's 2026-09-21
correction, the 2026-11-23 "WHOSE events a status poll's `event_pending` count is" entry,
`tasks.md` T039/T040.

## 2026-11-24 — T039 (#710): PROPOSED ruling on the entry above — amend SC-002 to bound the first delivery, restate FR-026 as an unbounded-stream defence

**Status: PROPOSED, awaiting human ratification.** This entry was drafted by an agent at the
maintainer's request, from the recommendation already recorded in the 2026-11-23 entry above; it
is not itself a ruling. It becomes one when a human marks it so (a later dated entry that
references this one, or the same decision stated on PR #952). Until then the 2026-11-23 entry's
"Ruling: pending — human" stands, the constants stay as they are, and `spec.md` is unchanged.

**Proposed ruling: alternatives (c) + (d) of the 2026-11-23 entry, together.**
1. **SC-002** is amended to bound the FIRST delivery of a backlog by the node's backplane's
   status-poll period, and to bound EVERY event only for a backlog the bound can serve with one
   GET_EVENT per node per superframe turn (FR-025's K = 1). That is what K = 1 plus the bound can
   actually deliver; the current text promises more.
2. **FR-026** is restated as a defence against a node that answers every GET_EVENT with another
   event without end — an unbounded stream measured over a window long enough that a finite honest
   backlog cannot fill it — not as a rate that an honest backlog of budget+1 can exceed.
3. **`kEventRateBudgetPerWindow` and `kEventRateWindowSuperframes` are re-derived** from the
   amended text in a later task, with the test file's SC-002/FR-026 cases updated in the same
   commit as the constants (tests first, CLAUDE.md rule 8).

**Why not the others (restated from the 2026-11-23 entry, not re-argued).** (a) raising the budget
makes FR-026 unreachable and only moves where an honest backlog is faulted; (b) charging only while
`remaining_count` is not decreasing makes the defence depend on a field FR-025 calls advisory and
#110 F6 says must size and bound nothing.

**What this does not establish (CLAUDE.md rule 11).** Nothing here changes behaviour: the six-event
measurement in the 2026-11-23 entry (deliveries at +1900 … +9420, +26520 µs against an 8000 µs bound)
remains the behaviour at this head, demonstrated by that entry's scratch run. The proposal is
ASSUMED to resolve the conflict; no amended text exists yet to test it against.

**Merge position.** PR #952 may merge with this entry PROPOSED, because the constants and behaviour
are unchanged and disclosed. It must not be read as evidence that SC-002 holds for a backlog of five
or more events. **Amends:** nothing until ratified; on ratification, `spec.md` SC-002 and FR-026
(human-ruling artefacts — the amendment is human-authored or human-ratified). **Supersedes:** none.
**Related:** the 2026-11-23 entry above, #709, #710, PR #952, spec FR-015/FR-016/FR-025/FR-026,
SC-002, SC-006, `tasks.md` T039/T040.

## 2026-11-24 — T039 (#710): PROPOSED ruling — FR-020's event priority gets a floor, so no steady event source can starve discovery

**Status: PROPOSED, awaiting human ratification.** Drafted by an agent at the maintainer's request
after PR #952's round-5 red team and review. It is not a ruling and amends nothing until a human
marks it so (a later dated entry that references this one, or the same decision on PR #952).
`spec.md` is unchanged.

**The problem, as measured at `479bf34` (red team, ASan/UBSan, logged on #952).** FR-020 says event
drains go ahead of descriptor-chunk reads and parameter sets; R-07 also puts the IDENTIFY scan after
them. Read literally that is a strict priority, and a strict priority lets any steady source of
events take every demand slot for ever. Two sources of it exist: (1) attribution PROBES — a
backplane whose count is never justified queues one per poll (bounded since `479bf34` by the
speculative-item alternation); (2) an endless HONEST backlog — two modules each answering every
GET_EVENT with another event (`remaining_count > 0`), which `479bf34` deliberately leaves at full
priority and which the red team shows starves ALL discovery. Any bound that is local to probes, or
to one backplane, leaves (2). The rule that closes both is a floor on the non-event side.

**Proposed rule (amends FR-020; R-07's order is otherwise unchanged).** In every superframe that has
any non-event demand work pending (an IDENTIFY, a descriptor chunk, a parameter operation), at least
every SECOND superframe's demand phase serves that work first, whatever the event ring holds;
events keep FR-020's priority in the superframes between. Equivalently: the alternation `479bf34`
applies to speculative items is applied to the event ring as a whole. Event items skipped by the
floor are rotated, not dropped (the debt is kept, as for a faulted node).

**What it costs, stated.** Event drains get at most one demand phase in two while non-event work is
waiting, so a backlog's per-event latency can double in a superframe that has competing work — still
bounded by FR-025's K = 1 and by the amended SC-002 of the 2026-11-24 entry above, and it does not
apply when no non-event work is pending. FR-020's own justification (a parameter-set or descriptor
burst must not push an event past SC-002's bound) still holds for the amended SC-002, because a
single burst is finite; it was never true for an unbounded one.

**Alternatives.** (a) Leave FR-020 strict and bound each source — rejected: every new source needs
its own bound, and the red team has now found two. (b) A larger floor (one in N, N > 2) — a
tuning choice for a later task once the amended SC-002 exists; two matches the alternation already
used between the IDENTIFY scan and the stalled-read retry. (c) A floor for discovery only, not for
descriptor/parameter work — rejected as inconsistent: a parameter burst has the same starvation
shape in the other direction, though it is finite.

**What this does not establish (CLAUDE.md rule 11).** That the floor closes the red team's finding 1
is ASSUMED until a two-module endless-backlog case is written first (rule 8) and run — none exists
yet. That the doubling is the only latency effect is ASSUMED. Nothing here changes behaviour until
ratified.

**Amends:** on ratification, `spec.md` FR-020 (a human-ruling artefact — human-authored or
human-ratified). **Supersedes:** none. **Related:** the 2026-11-24 SC-002/FR-026 entry, #709, #710,
PR #952 rounds 4-5, spec FR-015/FR-020/FR-025/FR-026, R-07.

## 2026-11-24 — T039 (#710): RATIFIED — the FR-020 floor proposed in the entry above

**Ruling: RATIFIED by the maintainer, in session ("Assume ratified"), 2026-11-24.** The rule is the
one in the PROPOSED entry above, unchanged: while non-event demand work (IDENTIFY, descriptor chunk,
parameter operation) is pending, at least every second superframe's demand phase serves it first;
events keep FR-020's priority in the superframes between; skipped event items keep their place.
**Not done by this entry:** `specs/003-host-core-engine/spec.md` FR-020 and the SC-002/FR-026 text
are human-ruling artefacts and have NOT been edited by an agent — a human-authored amendment is
still owed. **Implementation:** PR #952, tests first. **Supersedes:** the "PROPOSED" status of the
entry above; **amends:** nothing in this file's history.

## 2026-11-24 — T039 (#710): PROPOSED ruling — FR-026's flood fault must not depend on the drain rate the floor allows

**Status: PROPOSED, awaiting human ratification.** Drafted by an agent at the maintainer's request
after PR #952's round-6 review `[HIGH]` finding 1. Not a ruling; `spec.md` FR-026 and SC-002 are
unchanged by it. (`spec.md` FR-020 WAS amended in the same change, because that ruling is ratified —
see the RATIFIED entry above.)

**The finding, with its labels (CLAUDE.md rule 11).** FR-025's K = 1 caps a node at one drain per
superframe; the ratified FR-020 floor skips the event ring in the superframe after one that issued an
event drain whenever non-event work is pending. Composed: one drain per TWO superframes while the
floor is engaged. `kEventRateBudgetPerWindow` is 4 per `kEventRateWindowSuperframes` = 8 — the same
4 per 8 — and the fault needs a STRICT excess (`note_event_drained()` returns at `<=`;
`roll_event_window()` judges `>`). So a node can never exceed the budget while the floor is engaged,
and FR-026's fault never fires in exactly the flood-plus-discovery rig the floor exists for (a
flooder A beside a module B that never answers IDENTIFY keeps the floor engaged for ever).
**Proved by construction** from those sites; the reviewer's ~8.4-superframes-per-window pacing
(a phase accident could admit a fifth drain) is ASSUMED, not measured here. **No committed case
observes `NodeEventFault` with the floor engaged.**

**Why changing the constants does not fix it.** Any budget at or below the floor-limited rate faults
an HONEST node with budget+1 queued events, because the rate is the same for an honest backlog and a
flood — the false positive the 2026-11-23 entry records. The rate is the wrong signal: with K = 1
and the floor it measures the scheduler, not the node.

**Proposed ruling: the flood fault is raised by a run, not a rate (alternative (d) of the 2026-11-23
entry, specified).** A node is faulted when it answers N consecutive GET_EVENTs each with
`remaining_count > 0` — a stream that, from an honest module, must end because its queue is finite.
The count resets when the node answers with `remaining_count == 0` or `EVT_NONE`, or leaves
Discovered. It is independent of how many superframes separate the drains, so the floor cannot
disarm it; a flooder is faulted after N drains (about 2N superframes under the floor). The rate
budget and window are then retired for FR-026 (or kept as a second, coarser signal — a ruling).
N must exceed the deepest honest queue; **no limit in `protocol/omgp-protocol.yaml` bounds a
module's event queue depth**, so N is a NEW constant that needs a human value (the test mock's
capacity, `MockL3Node::kEventQueueCapacity`, is a fixture, not a spec figure) — or a protocol limit
added by the protocol owner, which this entry does not do.

**What this does not establish.** That a run-length fault never faults an honest module is ASSUMED
until N is ruled against a stated maximum queue depth. That `remaining_count` is trustworthy is not
assumed: a node that lies low (always 0) is not a flood by this signal and is already bounded by K = 1
and the floor. **Tests first (rule 8) when ratified:** a flooder beside a never-identifying module
with the floor engaged must raise exactly one `NodeEventFault` — a case that fails at this head.

**Amends:** on ratification, `spec.md` FR-026 and SC-002 (the 2026-11-24 SC-002/FR-026 entry's
proposal; this entry specifies FR-026's signal). **Supersedes:** none. **Related:** the 2026-11-23 and
2026-11-24 entries above, #709, #710, PR #952 round 6, FR-020, FR-025, FR-026, SC-002.

## 2026-11-24 — T039 (#710): RATIFIED — FR-026's flood fault is a run of 256 "more" answers; the rate budget is retired

**Ruling: RATIFIED by the maintainer in session ("Accept", to the recommendations made on the PROPOSED
entry "FR-026's flood fault must not depend on the drain rate the floor allows" above).** That entry's
proposal stands as specified, with these values:

1. **N = 256**, derived and not chosen: `remaining_count` and `event_pending` are `u8`
   (protocol-l3 §3.1/§3.3), so an honest module cannot announce more than 255 queued events and a run
   of 256 consecutive GET_EVENT answers each reporting `remaining_count > 0` cannot come from a
   finite queue alone. It is written in code as `UINT8_MAX + 1`, never as a literal. The 256th such
   answer faults the node (`LifecycleKind::NodeEventFault`, once per episode); it is then not
   drained.
2. **The run resets** on an answer with `remaining_count == 0`, on `EVT_NONE`, and when the node
   (re)enters Discovered or its slot is cleared.
3. **The rate budget is retired for FR-026.** `kEventRateBudgetPerWindow` and the per-window drain
   count that only judged it are removed. The fault's time HOLD is kept — a faulted node is skipped for
   one full window and then `NodeEventFaultCleared` is reported — under honest names
   (`kEventFaultHoldSuperframes` / `kEventFaultHoldUs`, the same 8 superframes), not a new constant.
4. **Detection time accepted:** a flooder is faulted after 256 drains, which the floor spaces two
   superframes apart: 2 x 256 = 512 superframes. A superframe is `TRUNK_T_poll_us` = 2000 us in the
   generated header (and the existing hold is defined as superframes x that symbol), so about
   1.02 s — DERIVED from those two values, not measured end to end by a committed case.

**Revisit down, not up.** If the protocol owner adds a module event-queue-depth limit symbol to
`protocol/omgp-protocol.yaml` (this entry does not touch the YAML), N should become that limit + 1,
generated. 256 is the safe default until then.

**Does not establish (rule 11).** That N faults no honest module is ASSUMED beyond the wire bound: a
module whose events ARRIVE as fast as they are served would, by definition, be indistinguishable from a
flood and be faulted. **Amends:** `spec.md` FR-026 (edited in the same change); SC-002's amendment
(the 2026-11-24 SC-002/FR-026 entry) is still only PROPOSED and is not edited. **Supersedes:** none.
**Related:** the PROPOSED entry above, #709, #710, PR #952 round 6 finding 1.

## 2026-11-25 — T039 (#710): RATIFIED — FR-026's hold must scale with its run trigger (hold = 512 superframes); SC-006 amended

**Ruling: RATIFIED by the maintainer in session ("1", to the recommendation made when the red team's
round-9 `[HIGH]` was reported: scale the hold, amend SC-006).** This entry corrects the 2026-11-24
"RATIFIED — FR-026's flood fault is a run of 256" entry's item 3, which kept the hold at 8 superframes.

**What was measured (demonstrated by a committed case at `f87fef7`, red team round 9).** The case
`FR-026: a flooder is faulted by its run of 'more' answers, at the 256th …` drives a module that
answers `remaining_count > 0` for ever: in 600 superframes it was drained 302 times, faulted once, and
the hold suppressed about 4 of those 302 drains. Steady state is arithmetic from two constants: detection
needs 256 consecutive "more" answers, which the FR-020 floor spaces one per two superframes = 512
superframes; the hold then suppresses 8. 8 / (512 + 8) = **1.5 %** of the flooder's event-priority share
removed; it keeps 98.5 % for ever. Under the retired rate budget the fault fired on the 5th drain and the
same 8-superframe hold removed roughly 44 %.

**My miss (stated, not excused).** When the trigger went from 5 drains to 256 (a 51x slowdown of
detection) the hold was carried over unexamined — item 3 of the ratified entry says "the same 8
superframes, not a new constant" and the code comment said "kept so the hold is unchanged". A hold is
only meaningful RELATIVE to its trigger; holding it fixed while multiplying the trigger by 51 reduced the
defence to decoration. SC-006, which this branch did not amend, also still says a flooder is "reported
faulted … rather than continuing to consume event-priority share" and names a "delivery rate … budget"
that no longer exists, so it was false at that head.

**Ruling.**
1. **Hold = 512 superframes**, written as `kEventFaultHoldSuperframes = 2 x kEventRunFaultThreshold`
   (the "2" is the FR-020 floor's drain spacing: one event drain per two superframes while non-event
   work is pending, FR-020 as amended 2026-11-24). Derived, not chosen: it is the time the node took to
   earn the fault, so a node that keeps flooding spends about as long held as it spent being detected,
   i.e. about 50 % duty (512 held / 1024 per cycle), against 1.5 % before. At `TRUNK_T_poll_us` that is
   about 1.02 s held (DERIVED from the symbol, not measured end to end).
2. The hold's mechanics are unchanged: measured from `NodeRecord::event_fault_start_us` through the
   injected Clock, then `NodeEventFaultCleared`, draining resumes on the node's next turn, the run
   restarts from zero.
3. **SC-006 is amended** (`spec.md`): "…its own backlog is drained no faster than one event per its own
   superframe turn (FR-025), and once its run of consecutive 'more' answers reaches FR-026's threshold it
   is reported faulted and not drained for FR-026's hold, so it stops consuming event-priority share for
   that hold." The "delivery rate exceeds budget" wording is removed.
4. FR-026's own text gains the hold length (512 superframes) so the constant is specified, not only coded.

**Does not establish (rule 11).** That 50 % is the right duty cycle is a judgement (the symmetric
choice: hold = detection time), not a derived necessity; a longer hold lowers a flooder's share further
and delays an honest-but-bursty node's recovery by the same amount (ASSUMED acceptable: such a node is
already indistinguishable from a flood by the 256-run). A node that floods only a little over 256 answers
per episode and resets its run in between evades the fault entirely (red team round 9 MEDIUM, accepted by
the 2026-11-24 ruling, unchanged here). **Tests first (rule 8):** a flooder with the floor engaged must
lose about half its drains to the hold over a long horizon, and the fault must release at exactly 512
superframes — both fail at `f87fef7`. **Amends:** `spec.md` FR-026 and SC-006. SC-002's amendment is still
only PROPOSED and is not edited. **Supersedes:** item 3 of the 2026-11-24 RATIFIED FR-026 entry (hold
"the same 8 superframes"). **Related:** #709, #710, PR #952 round 9 red team, FR-020, FR-025, FR-026,
SC-006.

## 2026-11-26 — T039 (#710): RATIFIED — SC-002 bounds the first delivery of a backlog; later events are served at FR-025's K = 1

**Status: RATIFIED by the maintainer** on PR #952 ("Yes", 2026-11-26) after the agent's
recommendation to ratify the 2026-11-24 PROPOSED entry "amend SC-002 to bound the first delivery,
restate FR-026 as an unbounded-stream defence" **as proposed**. **Supersedes:** the "Ruling: pending —
human" of the 2026-11-23 entry "FR-025's K=1, SC-002's bound and FR-026's rate budget cannot all hold
for a backlog of five events or more" and the SC-002 half of the 2026-11-24 PROPOSED entry; its FR-026
half was ratified separately (2026-11-24 RATIFIED, N = 256) and amended again by the 2026-11-25 hold entry.

**Ruling.** SC-002 bounds the FIRST event of a node's backlog by the backplane's status-poll period
plus two superframe periods. Every event of a backlog is bounded the same way only while the backlog is
one the engine can serve at K = 1 inside that period (at most four events, as measured: the fifth of a
six-event backlog arrived at +9420 µs against the 8000 µs bound); a longer backlog is delivered one
event per superframe turn and its later events are outside the criterion. **Amends:** `spec.md` SC-002
(edited in the same change) and the two "SC-002's amendment is PROPOSED" notes in FR-026 and FR-020.

**What this does not establish (CLAUDE.md rule 11).** (1) It does not bound a FIRST delivery behind one
of several reporting backplanes whose attribution must be guessed by a probe (2026-11-23 attribution
entry, still ruling-pending); `spec.md` SC-002 says so. (2) No test asserts the amended SC-002 as
such: the test file's SC-002 cases remain an oracle for backlogs up to four events, by construction of
their scripts, and nothing asserts "the fifth event is late" as expected behaviour. (3) The arithmetic
(four events) is the 2026-11-23 scratch measurement, not a committed case.

## 2026-11-26 — T039 (#710): CORRECTION to the RATIFIED SC-002 entry above — the guaranteed backlog is TWO events, four only in the best phase

Found by PR #952's round-14 red team. The ratified principle stands (SC-002 bounds the first
delivery; later events only while K = 1 can serve them inside the bound). What is corrected is a
NUMBER the agent wrote into that entry and into `spec.md` SC-002: "at most four events". Four was the
2026-11-23 scratch run's best phase (event occurring just before its STATUS poll; detection ~0). SC-002
is a "never exceeds" criterion, so the figure must hold in the worst phase: detection can cost one
poll period (4000 us), leaving 4000 us at K = 1's ~1875 us per event, i.e. TWO events (DERIVED from
SC-002's own decomposition and the measured pacing; not executed). **Amends:** `spec.md` SC-002
(edited in the same change) now says two in the worst phase, up to four in the best; the SC-002 cases'
header comment likewise. **Supersedes:** the "(at most four events)" figure of the entry above,
nothing else. **Not established:** no committed case sweeps the arm phase, so neither figure is
asserted by a test (owed: a phase-swept case, tracked as a follow-up).

---

## 2026-11-24 — T030 (#701): `ParamResult::reason` has no encoding for a failure that carries no L3 error code

**Context:** spec FR-023 requires that a `SET_PARAM`/`GET_PARAM` failure reach the application
"naming the operation and the reason", and names routes to one that carry no error response at
all: exhaustion of the link layer's own retry, and — this task's addition, from CLAUDE.md rule 7
— an answer that cannot be read as an answer to the request that was sent (undecodable, an
unexpected opcode, an `ERROR` whose code this protocol version does not allocate, or a
`GET_PARAM` response echoing a parameter or scope nobody asked about). `data-model.md` §8
L169-171 says `ParamResult::reason` carries "a protocol-l3 §3.1 error code, or a
link/transaction-level failure (contracts/core-cpp.md)" and defers that second encoding to
`contracts/core-cpp.md`, which never defines it. `LifecycleEvent::failed_reason` (§7) has the
same gap, since `ParamSetFailed` reports the same two failure classes. So there was no
representable value for "this operation failed and no module said why", and `reason` is a
`uint8_t` with no room for a tag bit.

**What was done:** `kParamFailureNoErrorCode = 0x00` in `core/core_types.hpp`, ONE named
constant for every failure with no L3 code of its own. `0x00` is the value
`protocol/omgp-protocol.yaml`'s `error_codes` block leaves unallocated (the codes run
`0x01`-`0x06`).

**What makes it distinguishable from a module's own code, and what that does NOT establish**
(CLAUDE.md rule 11). Proved BY CONSTRUCTION, on two independent legs: a `static_assert` in
`core_types.hpp` reads the generated `ERROR_CODES` table and fails the build if a future YAML
allocates `0x00`; and `l3::decode_error_resp` range-checks a received code against that same
table, so an `ERROR` carrying `0x00` is refused by the codec and can never be reported up to the
application as a module's own code. DEMONSTRATED BY the case `FR-023: a Get whose transaction
never answers is delivered as a not-ok result, not left pending for ever`, which pins the value
and its inequality with two allocated codes. What this does NOT establish is that an application
can tell the failure classes above apart from one another: they all arrive as this single value,
and only `ParamSetFailed`'s presence (versus a `ParamResult`) distinguishes a Set's failure from
a Get's. That was a deliberate choice over several constants, because the artefacts define no
vocabulary to name them in and FR-023 asks for the operation and A reason, not for a taxonomy.

**Recommendation:** rule on one of three. (a) Ratify `0x00` and record it in `data-model.md` §8
beside the `reason` field — the smallest change, and what the code now documents. (b) Allocate a
distinct non-protocol range (e.g. `0xF0`-`0xFF`) in `core_types.hpp` and give those classes their
own constants, which costs nothing on the wire (these values never leave the host) and makes
"never answered" distinguishable from "answered unreadably" — worth doing if an application is
expected to act differently on the two, and nothing in User Story 2 says it is. (c) Carry the
distinction in a separate field rather than in `reason`, which widens `ParamResult` and
`LifecycleEvent` for a case no requirement names. (a) is recommended now, with (b) as the
follow-up if a host-side consumer ever needs the split.

**Ruling:** pending — human. **Amends:** none (`data-model.md` §8 defers this encoding and
`contracts/core-cpp.md` does not define it; the constant is this implementation's choice).
**Related:** #701, `tasks.md` T030, spec FR-023/FR-024, `data-model.md` §7/§8,
`contracts/core-cpp.md`, `protocol/omgp-protocol.yaml` `error_codes`.

## 2026-11-24 — T030 (#701): a `ParamResult` the §8a ring refuses retires its `ParamRequestId` for ever

**Context:** found while implementing T030, and NOT a question T030 has to answer to land — the
behaviour below is `data-model.md` §8a's own, applied literally. Two rules meet badly.
`data-model.md` §8a is drop-NEWEST: a full pending-delivery ring refuses the arriving delivery,
counts it in `dropped_deliveries_`, and never evicts a queued one. `research.md` R-10 releases a
`ParamRequestId` when its result is DELIVERED, and `drain_callbacks()` is the only release point.
A `GET_PARAM` outcome the ring refuses is therefore never delivered, so its id is never released:
it is retired for the life of the engine. `LIMIT_max_nodes` (128) such refusals leave `get_param()`
answering `CoreStatus::RequestIdReused` for ever, on a rig that is otherwise healthy. Nothing in
spec FR-023/FR-024, §8 or §8a addresses the interaction; `contracts/core-cpp.md` does not either.

**Reachability, stated precisely** (CLAUDE.md rule 11). This needs an application that calls
`get_param()` and does not call `drain_callbacks()` often enough, 128 times over — so it is a
consequence of an application-side fault, not of a trunk or module one, and it degrades quietly
where that fault is otherwise merely latency. DEMONSTRATED only to the first step: the case
`data-model.md §8a: a full result ring refuses the NEWEST arrival and counts it` shows the refusal
and the count; nothing drives it 128 times, and nothing asserts the id's fate either way.

**What was done:** nothing. The literal §8a behaviour is what T030 implements, with the
consequence labelled at the enqueue site in `core/core_engine.cpp`.

**Recommendation:** release the request id when `enqueue_param_result()` REFUSES the delivery.
The request is over at that point — the outcome is lost and counted, and no queued record
references the id — so reusing it cannot alias a live request, which is the whole property R-10
exists for. It makes R-10's rule "released when its result is delivered, or when that delivery
is refused", needs one case (fill the ring, complete a Get, show the id comes back) and turns a
permanent degradation into a counted loss. The alternative — leave it — is defensible only if a
host that drops 128 deliveries is considered already broken, which is a judgement for a human.

**Ruling:** pending — human. **Amends:** none (neither §8a nor R-10 addresses the interaction).
**Related:** #701, `tasks.md` T030, `data-model.md` §8/§8a, `research.md` R-10, spec FR-024.

## 2026-11-24 — T030 (#701): does an `ERROR` carry flags bit0 (response) as well as bit1 (error)?

**Context:** raised by the red team on PR #973 (round 3, follow-up 2), and a genuine artefact
ambiguity rather than a defect in either reading. `docs/protocol-l3.md` §3 defines the flags byte
as "bit0: response, bit1: error, bits 2–7 reserved". §3.1's `ERROR` row reads "`0x7F` | ERROR |
N→H | flags.error set" — it names bit1 and says NOTHING about bit0, and `l3/l3_header.cpp` does
not require bit0 on an `ERROR` either (direction is not an L3 header property). The reference
implementation and the golden vectors do pin it: `tools/refimpl/genvectors.py:29` encodes every
`ERROR` as `ERRF = FLAG_response | FLAG_error`, and `tools/refimpl/test_canonical.py:28`'s
canonical `ERROR` carries both bits. So the only machine-readable artefacts say BOTH bits, while
the prose says only bit1 — and the prose is the authoritative document.

**Why it matters, precisely.** `CoreEngine::param_answer_payload()` requires bit0 on every answer
(the hole closed at `68a0309`: without it, a request's own bytes echoing a `param_id`/`scope` are
delivered as that request's value). Under that rule an `ERROR` whose flags are bit1 ALONE — which
§3.1's prose permits — is refused, and the module's own error code is replaced by
`kParamFailureNoErrorCode`. FR-023 still holds: the failure IS reported, under the one constant.
What is lost is the REASON, which FR-023 asks to be carried. DEMONSTRATED by the existing case
`CLAUDE.md rule 7: ... a message with the response flag CLEAR is not an answer, whatever its
opcode`, whose third message is exactly this `ERROR` and asserts `kParamFailureNoErrorCode`.

**What was done:** nothing changed — the strict reading is kept as the safe default, for two
reasons. The golden vectors are immutable evidence and they encode bit0 on every `ERROR`, so no
conforming node built against them emits the bit1-only form; and relaxing bit0 generally would
re-open the request-bytes-as-an-answer hole, which is a correctness loss against a documentation
loss. Only an `ERROR` that disagrees with the vectors is affected, and only in its reason field.

**Recommendation:** amend `docs/protocol-l3.md` §3.1 to state that `ERROR`, being an N→H
*response*, carries flags bit0 as well as bit1 — making the vectors' two-bit encoding normative
and the current code right by the document. Alternatives: (b) exempt `OP_ERROR` alone from the
bit0 check, since opcode `0x7F` is N→H only and so can never be a host request's bytes — this
preserves the module's code under the prose's literal reading and costs one branch, but makes the
host accept a form the vectors never produce; (c) police neither bit, which is the pre-`68a0309`
hole and is rejected. (a) is recommended: it is a documentation change that matches every
existing artefact, and a protocol-prose change is a human ruling by policy either way.

**Ruling:** human, 2026-12-22: **option (a)**, `ERROR` carries bit0 as well as bit1; `docs/protocol-l3.md` §3.1 amended by the maintainer (#999). See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 11. **Amends:** proposes `docs/protocol-l3.md` §3.1 (human-authored;
agents do not edit the three authoritative documents). **Related:** #701, `tasks.md` T030, spec
FR-023, `docs/protocol-l3.md` §3/§3.1, `tools/refimpl/genvectors.py`, `tests/vectors/`.

## 2026-11-24 — T030 (#701): what does a response carrying the REQUEST's own opcode with flags bit1 set contain?

**Context:** raised by the red team on PR #973 (round 4, F2), and the mirror of the entry above —
the same artefact gap seen from the other side. `docs/protocol-l3.md` §3.1 defines the answers to
`SET_PARAM`/`GET_PARAM` as an empty acceptance and an echoed reading respectively, and failures as
`ERROR`. It defines NO message carrying the request's own opcode with flags bit1 (error) set, so
when a module sends one — `OP_SET_PARAM`, flags `response|error` — the document says nothing about
what its payload holds. A module can put a well-formed `ERROR` body there: the red team's
reproducer is exactly `OP_SET_PARAM | response|error` carrying `ERR_BUSY`, which CLAUDE.md golden
rule 6 makes the bridge's standard refusal.

**Why it matters, precisely.** `CoreEngine::param_answer_payload()` treats the error bit on an
own-opcode response as the module declaring the operation failed (correct: reading it as §3.1's
acceptance would report a refused write as having been made — the hole closed at `7ce625a`), and
reports `kParamFailureNoErrorCode`. FR-023 holds: the failure IS reported. What is lost is the
REASON, and for a bridge answering `ERR_BUSY` that is the one reason a host most wants.
DEMONSTRATED by the case `a response with the ERROR flag SET is a failure, whatever its own opcode
says` in `tests/unit/test_core_params.cpp`, which now pins both halves: the own-opcode form
carrying an `ERROR` body reports `kParamFailureNoErrorCode`, and the conforming `OP_ERROR` form
delivers `ERR_BUSY`.

**What was done:** the behaviour was left as it is; the inline rationale at the branch was
corrected, because it had claimed the module "named none" — false for this shape. Reading byte 0
of an undefined payload as an error code was rejected as a guess that MISREPORTS on the Get side:
a `GET_PARAM` response body begins with `param_id`, so a `param_id` colliding with an allocated
code (`ERR_BUSY` is `0x04`) would be delivered as a reason the module never stated — fabricating
the reason FR-023 asks to be carried, which is worse than withholding it.

**Recommendation:** amend `docs/protocol-l3.md` §3.1 to state that a failure is an `ERROR`, and
that a response carrying the request's own opcode with flags bit1 set is MALFORMED — the host
reports the failure with no code and does not interpret the payload. That is what the code does
and it costs no branch. Alternatives: (b) define the payload of such a response to BE an `ERROR`
body and read the code from it — this recovers the `ERR_BUSY` case, but it is a protocol addition
(YAML + docs, a human ruling) and needs the Get-side collision ruled on, since `param_id` and
`code` would then occupy the same byte; (c) read the code only where the opcode's own response
body is defined EMPTY (`SET_PARAM`), which has no collision but makes the rule opcode-dependent
and is stated nowhere. (a) is recommended: it makes the current, conservative behaviour right by
the document and leaves the conforming `ERROR` route — which already carries the code — as the
only way to name one.

**Ruling:** human, 2026-12-22: **option (a)**, such a response is MALFORMED; `docs/protocol-l3.md` §3.1 amended by the maintainer (#992). See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 11. **Amends:** proposes `docs/protocol-l3.md` §3.1 (human-authored;
agents do not edit the three authoritative documents). **Related:** #701, `tasks.md` T030, spec
FR-023, CLAUDE.md golden rule 6, `docs/protocol-l3.md` §3/§3.1, and the bit0 entry immediately
above, which this one mirrors.

## 2026-12-19 — T030 (#701): `ParamOpItem` carries a `retired` flag that `data-model.md` §6 does not list

**Context:** raised while fixing the red team's and review's rounds 6/7 finding F1 on PR #973 (the
drop-report carry-over withholding the demand phase's discovery passes). The fix rotates an
unreportable dropped item to the back of the parameter ring instead of returning
`Resume::Refused`, so `issue_demand()` still reaches the descriptor-recovery sweep,
`retry_stalled_desc()` and `scan_identify()` (User Story 1 AS3) and a queued operation for a
HEALTHY node behind it is still issued (round 6, F2).

**Why a flag is needed, precisely.** spec FR-010 returns a departed module's node id to the pool
the moment its slot reports empty, and `reconcile_slot_map()` assigns the lowest free id to the
next newly occupied slot. So once the discovery passes run again — which is the whole point of the
fix — a module plugged into ANOTHER slot can be handed the very id a parked item names, and a
rotation-only fix issues that item to it: a `SET_PARAM` the new module never asked for.
DEMONSTRATED, not argued: with `item.retired` dropped from the drain loop's test (built, run,
reverted — not pushed), `User Story 1 AS3: an unreportable dropped operation does not stop the
engine discovering another slot` fails two assertions — the parked item leaves the ring
(`param_queued` 0, not 1) and one report of 128 is lost — and is the only case in all 27 binaries
to fail. `ParamOpItem::retired` marks an operation this engine has already given up on, so it is
in the ring for its report alone and is never issued however the rig changes around its node id.

**The gap.** `data-model.md` §6's struct listing (`specs/003-host-core-engine/data-model.md:137`)
does not have the field, and agents do not edit Spec Kit artefacts outside the Spec Kit workflow
(CLAUDE.md working agreements). The same gap already stands for `LifecycleEvent::slot`, which §7's
listing does not have either, so this is the second instance of one pattern rather than a new
kind of divergence. No memory is spent: `ParamOpItem`'s seven bytes already pad to eight.

**Recommendation:** amend `data-model.md` §6 to list `bool retired` with the one-line rationale
above, and §7 to list `slot`, resolving both instances together — the listings are descriptive of
the host-core's own types, carry no protocol semantics and no wire format, and
`protocol/omgp-protocol.yaml` is untouched either way. Alternatives: (b) keep the flag out of the
struct and hold unreportable items in a second ring of their own — lossless and needs no flag, but
costs `LIMIT_max_nodes` more `ParamOpItem`s of static RAM on a target where the first ring is
already sized for the worst case, to solve a bookkeeping problem one existing pad byte solves;
(c) purge the parameter ring of an id's items when `reconcile_slot_map()` RE-ASSIGNS that id,
which needs no flag but loses a report whenever the shared §8a ring is full at that instant —
re-opening, on a narrower path, the FR-023 silence round 3 closed. (a) is recommended.

**Ruling:** pending — human. **Amends:** proposes `specs/003-host-core-engine/data-model.md` §6
and §7 (Spec Kit artefacts; agents do not edit them outside the Spec Kit workflow).
**Related:** #701, `tasks.md` T030, spec FR-005/FR-010/FR-023/FR-028, User Story 1 AS3,
`core/core_types.hpp` (`ParamOpItem`, `LifecycleEvent::slot`), `CoreEngine::drain_params()`.

## 2026-12-19 — T042 (#713): `link::Notice::ALERT` has no `LifecycleKind`, so `core/` forwards it as nothing

**Context:** raised while implementing `CoreEngine::on_notice()` (research.md R-03), the one edge
through which every trunk node-health and bus-level transition reaches the host core.
`link/link_types.hpp:99-107` has seven `Notice` values; `data-model.md` §7's `LifecycleKind` list
allocates a kind for six of them — `Backplane{Suspect,Offline,Recovered}` for the per-node three
and `BusFault`/`BusRecovered` for two of the bus-level three — and `ENROLLED` is deliberately not
an event at all (it is `BackplaneRecord::enrolled`, §4, read through `backplane_enrolled()`).
`ALERT` is the one left over.

**The gap.** `link/health.cpp:685-686` raises `ALERT` in the same breath as `BUS_FAULT`, with the
comment "FR-024: one system alert per episode" — F2's own FR-024, a system-level alert surfaced to
the user, not spec 003's. There is no kind it can become. The only candidate, `BusFault`, has just
been delivered for the same episode, and spec US5 AS6 ("told, distinct from any single node's own
transition") together with SC-006's exactly-once rule both forbid delivering it twice.

**What this change does.** `on_notice()` has an explicit `case link::Notice::ALERT:` that returns
having reported nothing, with the reasoning at the call site, so the outcome is a decision and not
a fall-through. Pinned by `R-03: every link::Notice reaches exactly one bounded core-side outcome`
in `tests/unit/test_core_lifecycle.cpp`, which drives all seven values and asserts `BusFault` is
delivered exactly once across a `BUS_FAULT` followed by an `ALERT`.

**Recommendation:** leave it as is for v1, and record in `data-model.md` §7 that `ALERT` is
intentionally not represented because it duplicates `BusFault`'s episode. Alternatives: (b) append
a `BusAlert` kind and forward it — honest 1:1 forwarding, but it gives the application a second
event per fault episode with no information the first lacked, and appending an enumerator to §7 is
a human ruling on the data model; (c) surface it only when F5's CLI or a future UI story needs a
user-facing alert channel distinct from the lifecycle stream, which is where the spec's own
"system alert" actually belongs — the strongest option if `ALERT` is ever meant to reach a person
rather than a program, and it can be taken later without changing anything landed here. (a) is
recommended now; (c) is the one to revisit when a UI consumer exists.

**Ruling:** pending — human. **Amends:** proposes `specs/003-host-core-engine/data-model.md` §7
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#713, `tasks.md` T042, spec US5 AS6 / FR-022 / SC-006, `link/link_types.hpp:99-107`,
`link/health.cpp:685-686`, `link/health.hpp:21-23`.

## 2026-12-19 — T043 (#714): which module-addressed answers count as a liveness failure

**Context:** raised while implementing R-03's derived module liveness. R-03 says a module's
liveness is derived from "consecutive failed or absent answers to a module-addressed request" and
does not say which answers are failed. A module address never appears at L2 (trunk §5), so
`link::HealthTracker` cannot answer this and the host must decide.

**The gap, and why it is not free.** trunk §8 requires a backplane to answer within `T_turn`
"with the module's reply if it is ready, otherwise `ERR_BUSY` ... or `ERR_UNKNOWN_TARGET` for a
slot with no live module", and "MUST NOT stall the trunk" (CLAUDE.md rule 6). So a hung module
behind a HEALTHY backplane normally produces an L3 `ERROR`, not an L2 timeout — which means
counting only absent answers would leave the commonest shape of the AS4 scenario undetected,
while counting every error code would report a loaded-but-healthy rig's modules unreachable on
the `ERR_BUSY` trunk §8 mandates.

**What this change does.** Exactly two outcomes count as a failure: a transaction that got no
answer at all (`link::Master`'s own retry exhaustion, trunk §7), and an answered transaction whose
response is `ERROR` carrying `ERR_UNKNOWN_TARGET` — the one code that is the backplane reporting
on the MODULE's state rather than on its own or on the request's. Every other answer, `ERR_BUSY`
included, resets the count and recovers a module that was unreachable. Pinned by `US5 AS4: a
module-addressed ERR_BUSY is a valid answer, not a failed transaction (trunk §8)` and the two
`NodeSuspect`/`NodeRecovered` cases in `tests/unit/test_core_lifecycle.cpp`.

**The consequence this does NOT solve.** A backplane answering `ERR_BUSY` for ever keeps a dead
module's liveness fresh, and nothing here bounds that: trunk §10.5 leaves persistent busy open at
L2 and the host-side `ERR_BUSY` budget is #157 / the 2026-09-06 "#110 F1b" entry, neither of which
this task may decide.

**Recommendation:** amend `research.md` R-03 (or spec FR-022) to state the two-outcome rule above
explicitly, so the next implementer does not re-derive it from trunk §8. Alternatives: (b) count
every `ERROR` as a failure — simplest to state, but it reports modules unreachable for the answer
trunk §8 mandates and for a module's own legitimate `ERR_NOT_PERMITTED`/`ERR_BAD_PAYLOAD`
refusals, which are positive evidence of life; (c) count `ERR_BUSY` towards a SEPARATE budget with
its own reported outcome, which is the right shape but is #157's story and needs a bound no
document gives. (a) is recommended; (c) stays queued behind #157.

**Ruling:** pending — human. **Amends:** proposes `specs/003-host-core-engine/research.md` R-03
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#714, `tasks.md` T043, spec US5 AS4/AS5 / FR-022, `docs/trunk-link-layer.md` §7/§8/§10.5,
CLAUDE.md golden rules 2 and 6, #157, the 2026-09-06 "#110 F1b" entry.

## 2026-12-19 — T043 (#714), review round 1: `ERR_UNKNOWN_TARGET` is "unknown param/channel", so the two-outcome rule above is wrong for parameter operations

**Supersedes** the 2026-12-19 "T043 (#714): which module-addressed answers count as a liveness
failure" entry above (append-only: that entry stands as the record of what was first implemented;
this one is what PR #1064's review round 1 replaced it with). It does not supersede its
**Recommendation** that R-03 or FR-022 state the rule explicitly — that recommendation now applies
to the three-outcome rule below.

**The defect in the superseded rule.** It treated an answered `ERROR`/`ERR_UNKNOWN_TARGET` as the
backplane disowning the slot *whatever opcode was asked*. But `protocol/omgp-protocol.yaml`'s
`error_codes` table defines `ERR_UNKNOWN_TARGET: 0x03` as **"unknown param/channel"**, and
`docs/protocol-l3.md` §3.1's table says the same — so for a `SET_PARAM`/`GET_PARAM` it is equally
the answer a LIVE module gives for a parameter it never declared. `core/` validates neither
`param_id` nor `scope` against the descriptor (`param_target_ready()` tests `in_use` and
`DiscoveryState::Discovered` only), so an application calling `get_param(node, 99, 0)` three times
on a healthy module reached `NodeSuspect` and then `NodeOffline` for a module that answered every
single request. trunk §8 offers `ERR_UNKNOWN_TARGET` only as an **example** of what a bridge may
answer on a module's behalf ("the answer set is not closed to two elements"), which does not make
that its exclusive meaning.

**A second defect of the same shape.** The rule also made every non-failure *positive evidence of
life*, `ERR_BUSY` included, which **cleared a delivered `NodeOffline` and reported
`NodeRecovered`** on an answer the module never gave: trunk §8 makes `ERR_BUSY` precisely the
answer a backplane returns *instead of* reaching the module. The superseded entry disclosed only
the other half of this (an unbounded `ERR_BUSY` keeping a count fresh); reversing an already
delivered `NodeOffline` is separable from that open question and is a false positive on US5 AS5's
own guarantee.

**What this change does.** Three outcomes, not two (`CoreEngine::ModuleEvidence`):
- **`Unreachable`** — no answer at all (`link::Master` retry exhaustion, trunk §7), or
  `ERROR`/`ERR_UNKNOWN_TARGET` to a request that names **no parameter and no channel**
  (`IDENTIFY`, `READ_DESC`, `GET_EVENT`), where trunk §8's "a slot with no live module" is the
  only reading left.
- **`Alive`** — any non-`ERROR` answer (only the module can produce an `IdentifyResp`, a
  descriptor chunk or a parameter value), or an `ERROR` carrying any code other than `ERR_BUSY`
  and `ERR_UNKNOWN_TARGET`, which is the module itself refusing the request.
- **`Inconclusive`** — advances nothing and clears nothing: `ERR_BUSY`, an unreadable answer, and
  `ERR_UNKNOWN_TARGET` to a `SET_PARAM`/`GET_PARAM`. The failing request still reaches the
  application through `on_param_result` (FR-023/FR-024), which is where it learns it asked for
  something the module does not have.

**Recommendation:** (a) adopt the three-outcome rule and state it in `research.md` R-03 or spec
FR-022. Alternatives: (b) resolve the parameter ambiguity at source instead — validate `param_id`
and `scope` against the cached descriptor in `get_param()`/`set_param()` and refuse an undeclared
pair before it reaches the wire, after which `0x03` to a parameter operation IS unambiguous; this
is the stronger answer and is also a user-visible API change belonging to T027's story, not this
one. (c) give the protocol a distinct "no live module in that slot" error code, which removes the
ambiguity everywhere but is a YAML + `docs/protocol-l3.md` change and therefore a human ruling
(CLAUDE.md golden rule 1). (a) now; (b) is the one to revisit when parameter validation lands,
and it would let the `ParamSet`/`ParamGet` arm of `classify_module_answer()` become `Unreachable`.

**Ruling:** human, 2026-12-22: **ratified as built** (#1065; all liveness paths gate on `Discovered`). See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 1. **Amends:** proposes `specs/003-host-core-engine/research.md` R-03
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#714, PR #1064 review round 1, `tasks.md` T043, spec US5 AS4/AS5 / FR-022 / FR-023 / FR-024,
`protocol/omgp-protocol.yaml` `error_codes`, `docs/protocol-l3.md` §3.1,
`docs/trunk-link-layer.md` §8/§10.5, CLAUDE.md golden rules 1/6/11, #157, the 2026-09-06
"#110 F1b" entry, and the superseded entry above.

## 2026-12-19 — T042/T043 (#713/#714), review round 1: how a module the CASCADE degraded gets back to live

**Context:** raised by PR #1064's review round 1. R-03's cascade degrades every module behind a
`SUSPECT`/`OFFLINE` backplane "immediately, independent of its own `consecutive_failures`". As
first implemented, nothing cascaded back: recovery was produced only by `note_module_outcome()`,
i.e. by a module-addressed transaction concluding — and `core/` issues none of its own once a
module's discovery and demand work are done. A module whose backplane went quiet and then came
back was therefore left reported `NodeOffline` **indefinitely**, until the application happened to
submit a parameter operation. Spec US5 AS5 and the story's own title ("the application always
knows which nodes are live") are not met by that.

**The tension.** R-03 says a module "recovers only when both its backplane and its own polling say
so", which reads as forbidding a cascade back — but for a module the cascade degraded, its own
polling never said anything bad in the first place, so there is nothing for it to retract.

**What this change does.** `link::Notice::RECOVERED` for a backplane restores (and reports
`NodeRecovered` for) exactly those modules behind it whose own `consecutive_failures` never
reached `TRUNK_suspect_after_failures` — read as "its backplane now says so, and its own polling
never said otherwise". A module that condemned itself answers for itself, exactly as before.
`BUS_RECOVERED` still restores nothing: trunk §7 clears a declared bus fault on one address
answering, which says nothing about the other fourteen, and each backplane's own `RECOVERED`
follows for the ones that really came back.

**Recommendation:** (a) adopt the above and state it in R-03 beside the cascade sentence.
Alternatives: (b) issue a liveness re-probe (a module-addressed `GET_STATUS` or `IDENTIFY`) for
every module in `suspect_or_worse` and recover only on its answer — strictly more honest, since it
asks the module rather than inferring, and strictly more expensive: it is new scheduled traffic in
a superframe plan whose budget FR-004/FR-005 already bound, and it needs a rate no document gives.
(c) leave the module unreachable until the application asks — rejected: it makes the lifecycle
stream's accuracy depend on application traffic, which is the opposite of US5. (b) is the one to
revisit if a module-addressed health poll is ever added; it would subsume this rule entirely.

**Ruling:** pending — human. **Amends:** proposes `specs/003-host-core-engine/research.md` R-03
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#713, #714, PR #1064 review round 1, `tasks.md` T042/T043, spec US5 AS5 / FR-022,
`docs/trunk-link-layer.md` §7, `CoreEngine::restore_nodes_behind()`.

## 2026-12-19 — T043 (#714), review round 1: liveness events for a node no presence event ever announced

**Context:** raised by PR #1064's review round 1 (both reviewers; one routed it blocking, one a
follow-up). As first implemented, derived module liveness was applied to every `in_use` node,
which includes the discovery `IDENTIFY`/`READ_DESC` issued **before** `NodeDiscovered` is ever
delivered. A slot reported occupied whose module never answers — the shape
`tests/unit/test_core_discovery.cpp`'s header note 1 scripts, a backplane answering
`ERR_UNKNOWN_TARGET` for its slot for ever — therefore produced `NodeSuspect`, and after the
dwell `NodeOffline`, for a node id the application had never been told existed.

**The gap.** Spec US5 AS4 is scoped to "an **enrolled** module" and AS1 makes `NodeDiscovered` the
first thing an application hears about a node, but `data-model.md` §7 does not state an ordering
between the presence kinds and the health kinds, so neither reading is written down.

**What this change does.** Both liveness paths — `note_module_outcome()` from a concluded
transaction and `degrade_nodes_behind()` from a backplane notice — skip a node that is not
`DiscoveryState::Discovered`. Discovery retries for such a slot are untouched; they are simply not
liveness evidence. The effect is that no health event can precede the presence event for its node.

**Recommendation:** (a) adopt it and state in `data-model.md` §7 that a health kind is delivered
only for a node already announced by `NodeDiscovered`/`NodeRediscovered`. Alternatives: (b) report
liveness for an undiscovered slot as well and state in §7 that health events may precede presence
events — defensible (an application arguably wants to know a slot is occupied but dead), but it
needs its own kind or its own presence event first, since `NodeSuspect` for an id the application
cannot name is not actionable; (c) deliver a presence event at slot-occupancy time instead, which
US5 AS1 explicitly rejects ("fully identified and described"). (a) now; (b) is the one to revisit
if an operator-facing "occupied but never answered" signal is ever wanted, which is closer to F5's
CLI story than to this one.

**Ruling:** pending — human. **Amends:** proposes `specs/003-host-core-engine/data-model.md` §7
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#714, PR #1064 review round 1, `tasks.md` T043, spec US5 AS1/AS4 / FR-017 / FR-022,
`tests/unit/test_core_discovery.cpp` header note 1.

## 2026-12-20 — T042/T043 (#712), review round 3: what an UNANSWERED module-addressed transaction proves, and whether the cascade's restore clears the module's own run

**Context:** raised by PR #1064's round-3 reviewers as two findings with one root. Both concern
`NodeRecord::consecutive_failures` — the run of failed module-addressed transactions
`restore_nodes_behind()` reads to tell a module the cascade degraded from one that condemned
itself. Appended beside the 2026-12-19 T042/T043 entry above, whose ruling is still pending and
which this entry does not reopen.

**The two findings.** (1) An unanswered module-addressed transaction was classified
`ModuleEvidence::Unreachable`, so a backplane's own L2 silence advanced the counters of the
modules behind it; three parameter operations across one trunk outage therefore disqualified a
module from the restore and left it reported `NodeOffline` indefinitely. (2) The restore cleared
the run (`consecutive_failures = 0`), so a module answering trunk §8's "a slot with no live
module" for ever was reported `NodeRecovered` once per backplane flap and `NodeOffline` never —
trunk §7 makes a marginal backplane flap, and each flap wiped the evidence.

**The gap.** `docs/trunk-link-layer.md` §8 says what a backplane MUST answer for a slot it cannot
reach (`ERR_BUSY`, or `ERR_UNKNOWN_TARGET` for a slot with no live module) and §5 keeps modules
off the trunk entirely, so a bridged transaction answered by nothing at all is the backplane
failing. No document says so in those words, and none says whether a module the cascade reports
live is owed a fresh run of §7's three failures.

**What this change does.** (1) An unanswered module-addressed transaction is `Inconclusive`:
`health_.on_result()` has already charged that failure to the trunk address, where it counts
towards the backplane's own `SUSPECT`, and charging it again to the module makes one failure
condemn two parties. The counter therefore holds the module's own polling and nothing else.
(2) The restore leaves the counter alone. The module has answered nothing, so it has earned no
reset; the part-finished run is the evidence the next episode needs. The cost is stated: a module
whose run was part-finished when its backplane blipped is re-condemned after the remainder of §7's
three failures rather than after a fresh three — the lesser error, since those remaining failures
are its own and nothing has retracted them.

**Recommendation:** (a) adopt both and state in R-03 that only an ANSWER bridged back from a slot
is evidence about that slot, in either direction. Alternatives for (2): (b) clear the run on
restore — rejected, demonstrated to make a permanently dead module unreportable; (c) keep the run
but re-report `NodeSuspect` on restore when it is already part-finished — rejected as noise, since
the module's own next failure reports it anyway. If the 2026-12-19 entry's alternative (b) (a
module-addressed liveness re-probe) is ever ruled in it subsumes (2) entirely: the restore would
then rest on an answer and the Alive path's reset would be the only one.

**Ruling:** human, 2026-12-22: **part (2) ratified as built** (#1068; the cascade's restore leaves the module's own `consecutive_failures` alone). See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 1. **Amends:** proposes `specs/003-host-core-engine/research.md` R-03
(Spec Kit artefact; agents do not edit them outside the Spec Kit workflow). **Related:** #712,
#713, #714, PR #1064 review round 3 and red team round 3 (ATK-2/ATK-8), the 2026-12-19
T042/T043 entry above, spec US5 AS4/AS5 / FR-022, `docs/trunk-link-layer.md` §5/§7/§8,
`CoreEngine::complete_request()` and `CoreEngine::restore_nodes_behind()`.

## 2026-12-20 — T042/T043 (#712), red team round 4: an unanswered bridged transaction belongs to the slot when the BRIDGE's own answers bracket it

**Supersedes** part (1) of the 2026-12-20 "what an UNANSWERED module-addressed transaction proves"
entry above (red team round 4 on PR #1064); part (2) of that entry — the restore leaving
`consecutive_failures` alone — is unchanged and is not reopened here. Appended, never edited: the
superseded reading stays as the record of what round 3 decided and why.

**What round 3's reading cost, which round 3 did not state.** "An unanswered module-addressed
transaction is `Inconclusive`, because `health_.on_result()` has already charged it to the trunk
address" is true of the charge being MADE and false of it SURVIVING. `link::HealthTracker` declares
on three CONSECUTIVE failures and any `ok` resets the run (`link/health.cpp`, trunk §7), so a
backplane that keeps answering its own status polls and answers nothing at all for its slot has that
charge wiped every superframe, while the module's own counter — after round 3 — never advanced at
all. Measured on the production path: 4782 module-addressed transactions observed to go unanswered,
across 20× the OFFLINE dwell, produced no `BackplaneSuspect`, no `NodeSuspect` and no `NodeOffline`,
with `consecutive_failures` at 0 (red team round 4, ATK-A; the same through the application's own
`GET_PARAM` traffic, ATK-B). The module is reported live for ever, which leaves spec US5 AS4 ("the
application is told of each transition") unmet in a reachable configuration. Round 3 was right that
charging one silence to two parties is wrong; charging it to neither is the opposite error.

**The gap, restated.** `docs/trunk-link-layer.md` §8 fixes what a working bridge MUST answer for a
slot it cannot reach and forbids it to stall the trunk; §5 keeps modules off the trunk. Neither
section says which party owns a bridged transaction that nothing answered — and the host's own
observation is that it depends on whether the bridge was answering for itself at the time, which no
document discusses.

**What this change does.** A module-addressed transaction that nothing answered is classified
`Inconclusive` and DEFERRED, not discarded. It becomes that module's failure only when the
backplane's own answers BRACKET it: its last own-behalf transaction (status poll, slot map or
enrolment probe) had answered when the silence occurred, and its next own-behalf transaction answers
too (`BackplaneRecord::own_transaction_answered`, `NodeRecord::silence_unattributed`,
`CoreEngine::settle_bridged_silence()`). Inside that bracket trunk §8 leaves nothing else it can be:
a bridge that demonstrably answers for itself and still produces nothing for its slot has a slot
that produced nothing to bridge. A silence with a failure of the backplane's own on either side
stays with the trunk address, where the tracker's run really is accumulating — so round 3's finding
(a trunk outage's silence condemning the modules behind it and disqualifying them from the restore)
stays closed.

**The cost of THIS reading, stated.** (i) At most one silence is remembered per bracket window: a
second unanswered transaction of the same module before its backplane's next own-behalf outcome is
folded into the first. It under-charges, never over-charges, and on a rig polled once per superframe
(FR-002) every silence gets a window of its own. (ii) The first unanswered bridged transaction of a
trunk outage, if it concludes before any own-behalf transaction of that outage, does set the flag —
and is then dropped by the failing poll that follows, which is why the round-3 case still asserts a
counter of exactly 0 across the outage. (iii) A bridge that answers for itself but never for a
healthy module is charged to the module rather than to itself; the host cannot distinguish those
two, §8 makes it the bridge's obligation either way, and a module nothing can reach is unreachable
to the application whichever party is at fault.

**Recommendation:** (a) adopt, and amend R-03 to say that a bridged transaction NOTHING answered is
evidence about the slot exactly when the backplane's own answers bracket it and about the trunk
address otherwise — replacing the "only an ANSWER bridged back from a slot is evidence" wording the
superseded entry proposed, which this round shows is too strong. Alternatives: (b) charge every
unanswered bridged transaction to the module unconditionally — rejected, it is round 3's finding;
(c) leave it charged to neither and add an engine-issued liveness re-probe for a module with no
recent evidence (the 2026-12-19 T042/T043 entry's alternative (b)) — not rejected, and strictly
better if ruled in, but it is new scheduled traffic and a spec question (FR-002 polls backplanes
only), so it is not taken unattended here.

**Ruling:** human, 2026-12-22: **charge exactly one party** (#1074): a bridged silence is settled to the module when the bridge's own answers bracket it, otherwise to the backplane, never both. #1075 needs one pinning case, no ruling. See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 3. **Amends:** proposes `specs/003-host-core-engine/research.md` R-03 and
the matching §7 wording in `quickstart.md` (Spec Kit artefacts; agents do not edit them outside the
Spec Kit workflow). **Related:** #712, #713, #714, PR #1064 red team round 4 (ATK-A/ATK-B), the
superseded 2026-12-20 entry and the 2026-12-19 T042/T043 entry above, spec US5 AS4/AS5 / FR-022,
`docs/trunk-link-layer.md` §5/§7/§8, `CoreEngine::complete_request()` and
`CoreEngine::settle_bridged_silence()`.

## 2026-12-20 — T032 (#703): `stage_refimpl` cannot pass on a host whose git sets `safe.bareRepository = explicit`

**Context.** The first `./pipeline.sh` of the T032/#703 US2 checkpoint failed in `stage_refimpl`
with `2 failed, 560 passed`: `tools/refimpl/test_metrics_ledger.py`'s
`test_absent_branch_is_created_from_main_and_pushed` and `test_second_runner_appends_and_fast_forwards`.
Both fail at the same shape — a `git -C <fixture bare repo> show|log` the test runs with
`check=True` — and at no assertion about the ledger's behaviour.

**Cause, demonstrated by execution.** Re-running that exact command by hand prints
`fatal: cannot use bare repository '<tmp>/origin.git' (safe.bareRepository is 'explicit')` and
exits 128. `git config --global --list` on this dispatch image prints exactly one line:
`safe.barerepository=explicit`. The same command under `git -c safe.bareRepository=all` prints
`two`, `one`, `seed` — the three commit subjects the second test asserts — so the ledger script
is doing the right thing and it is only the fixture's *reads of* the bare repo that git refuses.
Git's documented escape hatch for `explicit` is naming the repository with `--git-dir`, which the
fixture does not use.

**Not repo content (demonstrated).** Neither `tools/refimpl/test_metrics_ledger.py` nor
`tools/metrics-ledger.sh` has changed since 2026-08-29 (`4347e96`), long before the T024
checkpoint, and CI's runners carry no such global setting — which is why `main` is green there
and red here. *Claim label:* that CI sets no such config is read from the absence of any
`safe.bareRepository` in `.github/workflows/**` plus `main` being green, i.e. assumed, not
demonstrated against a live runner's `git config --global --list`.

**What was done on this branch.** Nothing to the tests and nothing to `pipeline.sh`'s stage
definitions. The green full-pipeline run cited on PR for #703 was taken with this host's global
setting temporarily flipped to `all` and flipped back to `explicit` afterwards; that is disclosed
in the PR body rather than presented as a clean-host run.

**Question.** Should the repo be immune to the host's `safe.bareRepository` policy, and if so
where — in the fixture, in the stage, or nowhere?

**Options.** (a) The fixture names the repository explicitly (`git --git-dir=<bare> …` in
`test_metrics_ledger.py`'s three helper call sites) — behaviour-identical, asserts exactly what it
asserts today, and is what git means by "explicit". It is still an edit to test content, so an
agent should not make it unasked. (b) `stage_refimpl` exports
`GIT_CONFIG_COUNT`/`GIT_CONFIG_KEY_0=safe.bareRepository`/`VALUE_0=all` for its subprocesses —
pipeline definition, T2 — but that hides a host policy from the tests and would also mask a real
misconfiguration in a contributor's own clone. (c) Treat it as environmental and record it in
CLAUDE.md's "Build & test" section so the next agent does not re-diagnose it. (d) Nothing: every
dispatch on this image keeps reporting a red `refimpl` it cannot fix.

**Recommended:** (a), optionally with (c) alongside. Not recommended: (b), for the masking reason
above, and (d), because the failure is indistinguishable at a glance from a real ledger
regression — this entry exists so the next run does not have to find that out again.

**Ruling:** pending — human (test content; GOVERNANCE §1's "Weakening/removing any test" row is
not engaged by (a), which weakens nothing, but the file is an existing test an agent does not
rewrite unasked).

**Amends:** none. **Supersedes:** none. **Related:** #703, `tools/refimpl/test_metrics_ledger.py`,
`tools/metrics-ledger.sh`, `pipeline.sh`'s `stage_refimpl`, and the 2026-09-15 "#62 (T044) AC2"
entry — the same shape of finding, a dispatch host's own configuration rather than the repo
deciding what a pipeline stage can prove.

## 2026-12-20 — T034-T036 (#704-#707): the shapes User Story 3 needed that `data-model.md` §6 and `contracts/core-cpp.md` do not give

**Context.** `contracts/core-cpp.md` §Engine fixes `select_channel()`'s signature and its refusal
contract ("refused (`CoreStatus`, nothing changes) if a switch is already outstanding for this
node ... the second request is refused, not silently queued behind the first") and says the
accepted request is "queued as a demand item". `data-model.md` §6 lists THREE demand item kinds
(`EventDrainItem`, `DescChunkItem`, `ParamOpItem`, matching `research.md` R-07's three rings) and
no channel-switch kind, and its `CoreStatus` block has no status meaning "a switch is already
outstanding". So the contract requires a refusal the vocabulary cannot express and a queued item
the data model does not declare. Four concrete gaps, all settled on this branch and all recorded
here rather than presented as artefact-derived:

1. **The refusal's status.** Added `CoreStatus::SwitchOutstanding`, appended after `InvalidValue`
   so no enumerator's value moves — the same precedent, and the same recording, as `InvalidValue`
   itself (2026-10-07 entry). `QueueFull` is about a FIFO with no room and this ring may well be
   empty; `NotDiscovered` is about the target and this one IS Discovered. Either would tell the
   caller to retry for the wrong reason.
2. **A FOURTH demand ring.** `ChannelSwitchItem { node_id, channel }` in `core_types.hpp`, with its
   own `Ring<…, LIMIT_max_nodes>`. The alternative was no ring: scanning
   `NodeRecord::switch_outstanding` in `issue_demand()` the way the IDENTIFY scan and the
   stalled-chunk retry are scanned. Rejected because those two carry rotating cursors precisely
   because they can have work for ever, while a channel switch is a bounded application request that
   FIFO order serves exactly — and a scan would need either a fourth cursor or an extra `NodeRecord`
   flag to distinguish a switch already issued from one not yet issued, which is the state a ring
   already carries.
3. **Where it is drained.** AHEAD of all three of R-07's rings, before the FR-020 floor is
   consulted. FR-020 orders only the three and is silent on a switch, so this is a choice, argued
   rather than derived: a switch is a direct application request whose own FR-012 window is already
   running (every superframe it waits is settle budget spent) and which runs with the path muted
   (`docs/omgp-spec-v0.7.md` §7), and this ring cannot hold the demand phase the way the event ring
   can — one item per node, nothing re-queues it, and there is no re-issue policy at all
   (`protocol-l3` §3.2). A pending switch is therefore deliberately NOT counted in
   `non_event_demand_pending()`: it is served before the event ring regardless, and counting it
   would defer events for work that is not competing with them. *Claim label:* the cannot-starve
   half is **proved by construction** from the no-re-queue property; the latency argument for
   putting it first is **assumed**, with no case measuring a switch's latency against the
   alternative orders.
4. **A descriptor with no SWITCHING record.** `descriptor_settle_ms()` answers 0, so such a node's
   switch times out at the next superframe rather than never. `protocol-l3` §4.1 makes the record
   required and `l3::validate_descriptor` enforces that, so this is the answer for a blob that
   reached the cache anyway; a module declaring no switching time is one this host waits no time
   for, never one it waits for ever (FR-013's own point). Pinned by `FR-012: a descriptor with no
   SWITCHING record …` in `tests/unit/test_core_channel.cpp`.

**Options.** (a) Ratify all four as they stand and amend `data-model.md` §6, its `CoreStatus`
block and `research.md` R-07's "three rings" in one human-authored edit. (b) Ratify 1 and 4 and
rule differently on 2/3 — a scan instead of a ring, or the switch drained after the event ring —
either of which is a `core/` change of about the same size as this one. (c) Rule that a channel
switch is not a demand item at all and is issued from the status-poll phase, which FR-002's "every
enrolled backplane's status poll precedes every other transaction" forbids as written.

**Recommended:** (a). Nothing here changes a wire format, a timing symbol or a vector; all four are
host-side scheduling and vocabulary, which `CLAUDE.md` rule 1 leaves to this layer. The one that
most deserves a second opinion is 3, because it is the only one with no falsifier.

**Ruling:** human, 2026-12-22, gap 3: **option (a), ratify the order as built** (#1112). See the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 5. Previously pending — human (Spec Kit artefacts; agents do not edit `specs/**` outside the Spec Kit
workflow, and `data-model.md`/`research.md` are where three of these four belong).

**Amends:** none. **Supersedes:** none. **Related:** #704, #705, #706, #707, the 2026-10-07
`InvalidValue` entry (same precedent), the 2026-09-28 `NodeIdPoolExhausted` / `LifecycleEvent::slot`
entry (same shape: a §7/§6 struct that could not carry an outcome the contract demanded),
`specs/003-host-core-engine/contracts/core-cpp.md` §Engine, `data-model.md` §6, `research.md` R-07.

## 2026-12-20 — T035/T036 (#706/#707): the parts of `protocol-l3` §3.2/§3.4's host rules this layer cannot keep, and what it does instead

**Context.** §3.4's host rule for `CHANNEL_SETTLED` has two halves — "accept a CHANNEL_SETTLED
event only for the channel currently outstanding a switch on that node, **and cross-check it
against the node's own most recent GET_STATUS `active_channel` before un-muting**" (the 2026-09-06
"#110 F9" ruling). §3.2 says the host times a switch out with the descriptor's declared switching
time but says nothing about what the host does when the module ANSWERS the `SELECT_CHANNEL` with an
`ERROR`. Three readings were needed:

1. **The `active_channel` cross-check is not available here, and is not implemented.** This feature
   gives a status poll to every enrolled BACKPLANE and to no module (FR-002, `issue_next()`), so no
   module status block ever reaches `CoreEngine` and `NodeRecord` holds no `active_channel` to
   cross-check against. §3.4 scopes the check to "before un-muting", which is L4's step: trunk §7
   leaves the audio-path consequences there, and #706's own Out of scope says the same. So the
   engine keeps the FIRST half (the settle must name the channel asked for) and reports
   `ChannelSettled`; whoever un-mutes owes the second half. *Claim label:* that no module status
   block reaches this engine is **proved by construction** from `issue_next()`'s poll phase, which
   addresses `GET_STATUS` to backplane addresses only.
2. **`CHANNEL_SETTLED`'s `seq` byte is not checked.** §3.4 defines the detail as `u8 channel,
   u8 seq`, the `seq` echoing the causing request's own. `l3_seq_` is one counter shared by every
   request this engine issues and has moved on by the time any settle is drained, and no per-node
   record of the switch's `seq` exists. Checking the channel alone is sufficient *because* at most
   one switch is outstanding per node (the refusal above): §3.4 gives the reason for `seq` as "a
   host that issued several channel switches in quick succession", which this engine cannot do. The
   residue, stated rather than guarded: a duplicated settle for the SAME channel, arriving while a
   later switch to that same channel is outstanding, is accepted as that later switch's completion.
3. **An `ERROR` answer to `SELECT_CHANNEL` leaves the switch OUTSTANDING.** The module refusing the
   switch (`ERR_UNKNOWN_TARGET` for a channel it does not declare) or trunk §8's bridged `ERR_BUSY`
   reports nothing at the transaction; FR-013's deadline is then the single route by which the
   application learns the switch did not happen. One report per request on every path, rather than
   two report shapes for one outcome — and `data-model.md` §7 has no "switch refused" kind to use as
   the second. The cost, stated: the application waits out the declared window for an answer the
   module already gave, and the node's one switch slot is held for that long.

**Options.** For 1: (a) leave it with L4, as here; (b) have the engine poll a module's `GET_STATUS`
after a settle, which costs a demand item per switch and contradicts FR-002's backplane-only poll
plan; (c) add `active_channel` to the data model and fill it from a future per-module poll. For 2:
(a) as here; (b) record the issuing `seq` in `NodeRecord` and match both bytes — one byte of state,
and the only behaviour it changes is the residue above. For 3: (a) as here; (b) clear the switch and
report `ChannelSwitchTimedOut` at once, which names a refusal a timeout at an instant that is not
one; (c) add a `ChannelSwitchRefused` kind to `data-model.md` §7 and report the error code.

**Recommended:** 1(a), 2(b), 3(c). 2(b) and 3(c) are both small and both close a stated residue;
neither was taken here because 2 changes behaviour no case pins while needing no artefact change,
and 3 needs a `data-model.md` §7 amendment, which is human-owned.

**Ruling:** pending — human (`docs/protocol-l3.md` §3.2/§3.4 and `data-model.md` §7 are
human-ruling artefacts; this entry proposes no edit to either).

**Amends:** none. **Supersedes:** none. **Related:** #706, #707, the 2026-09-06 "#110 F9" ruling,
`docs/protocol-l3.md` §3.2/§3.3/§3.4, `data-model.md` §7, `CoreEngine::settle_matches()`,
`CoreEngine::tick_switch_timeouts()` and `complete_request()`'s `TxKind::SelectChannel` arm.

## 2026-12-20 — T034/T035 (#705/#706), review round 2 on PR #1085: when FR-012's declared switching window STARTS

**Context.** `protocol-l3` §3.2 and spec FR-012 fix the LENGTH of a channel switch's timeout — "the
host uses the descriptor's declared switching time as its timeout" — and neither names the instant
it starts from. Three instants are available to this engine: the `select_channel()` call that
accepts the request, the superframe whose demand phase puts the `SELECT_CHANNEL` on the wire, and
the module's own acceptance answer (§3.2's empty payload, which FR-011 calls the acceptance).

T034 took the first. Review round 2 on PR #1085 showed what that costs: the sweep runs at
`open_superframe()`, **ahead of** the demand phase, so a request still queued when its window
elapses is reported `ChannelSwitchTimedOut` and then dropped unsent by
`drain_channel_switches()` — an answer, but never a switch. For a module declaring `settle_ms` 0
(§3.2's "instant DSP module") or carrying no `SWITCHING` record that is *every* switch: the feature
cannot work for such a module at all. The same window also let the channel ring hold two items for
one node, which is fixed separately and by construction (`CoreEngine::forget_queued_switch()`,
`core_types.hpp`'s `ChannelSwitchItem` block).

**Taken here: the second.** `select_channel()` arms nothing and leaves
`NodeRecord::switch_deadline_us` at `kSwitchDeadlineUnarmed`, an instant the sweep's own comparison
can never reach; `drain_channel_switches()` arms it from that superframe's injected `now_us` at the
instant the request goes on the wire. Reading the clock in `select_channel()` was also the one place
this engine read time outside a superframe's own `now_us` argument (CLAUDE.md rule 3).

**Options.** (a) Arm at acceptance, as T034 did — rejected above. (b) Arm at issuance, as here: the
module gets at least its whole declared window, and the only time charged to it that is not its own
is the `SELECT_CHANNEL` transaction's wire time. (c) Arm at the module's acceptance ANSWER, which is
FR-011's own word for acceptance and the strictest read of §3.2 — it needs a second arming site in
`complete_request()`'s `TxKind::SelectChannel` arm *and* one in the `!answered` branch, because a
switch whose transaction fails outright would otherwise stay outstanding with no deadline at all and
never be answered. (d) Two deadlines — one for acceptance-to-issuance, one for the module's window —
which is a second field and a second report shape for what FR-013 makes one answer.

**Residue, stated rather than guarded:** an accepted switch whose request never reaches the wire is
not answered at all. Reachable only while no demand traffic is issued (a declared bus fault, trunk
§7) — the item keeps its place and goes out when the fault clears, the same disposition the other
three rings have under one. The drain's other drop routes cannot leave a switch unanswered: a
released record has `switch_outstanding` false (FR-010, with its own `NodeRemoved`), and nothing in
this engine moves a node out of `Discovered` without resetting its record. That last is a **control
on the current contents of `core/core_engine.cpp`** — every `discovery = Identifying` store there is
on a node in `Undiscovered`, `Identifying` or `ReadingDescriptor` — not a guarantee.

**Recommended:** (b), as taken — with (c) as the better answer if `complete_request()` is to own the
switch's whole lifecycle, and worth a ruling because it is one transaction's wire time in the only
direction that favours the module.

**Ruling:** pending — human (`docs/protocol-l3.md` §3.2 and spec FR-012 are human-ruling artefacts;
this entry proposes no edit to either).

**Amends:** none — it REFINES, without superseding, the 2026-12-20 T034-T036 entry above, whose
reading that a descriptor with no `SWITCHING` record reads as `settle_ms` 0 still holds, now
measured from the wire. **Supersedes:** none. **Related:** #705, #706, PR #1085 review round 2,
`docs/protocol-l3.md` §3.2, spec FR-011/FR-012/FR-013, `CoreEngine::select_channel()`,
`CoreEngine::drain_channel_switches()`, `CoreEngine::tick_switch_timeouts()`.

---

## 2026-12-20 — T040 (#711): a checkpoint's `UNIT_TEST_FLOOR` clause can have nothing left to raise

**Context.** Every phase checkpoint in `specs/003-host-core-engine/tasks.md` (T024, T032, T037,
T040, T044, T049) carries the clause "raise `UNIT_TEST_FLOOR`", and `docs/ADDING-AN-OPCODE.md` §6
states the convention as "raise it to the new executed count minus slack, never lower it". At the
T040/#711 US4 checkpoint that clause had an empty delta. `stage_unit` printed
`unit: executed 6831191 check(s) (ctest path)` over 30 binaries — the same total over the same
binaries that the T037/#708 raise already measured — so the floor is already at total − 5 and the
only honest action was to leave it at `6831186`.

**Cause, demonstrated.** Dispatch order, not a gap in US4's tests. `tests/unit/test_core_events.cpp`
(1847534 checks, 29 cases) landed on `main` via PR #952 — T038/#709 write-first, T039/#710
implementation — *before* the US2 checkpoint (T032/#703) took its measurement, so US4's checks were
ratcheted in two checkpoints early; the T032 entry in `pipeline.sh` records exactly that
("two of its four new binaries … are US4's and US5's write-first suites, which landed on main ahead
of this checkpoint"). Between `87577cc`, the commit that set 6831186, and T040's base,
`git diff --name-status 87577cc..HEAD` names one file — 46 lines of prose in this feature's
`tasks.md` — and `git diff 87577cc..HEAD -- tests/ core/ link/ l3/ CMakeLists.txt protocol/ tools/`
is empty, so the count is unchanged *by construction* and the measurement only confirms it.

**Why this is the same shape as the 2026-09-12 mutation ruling.** That ruling held that a checkpoint
"must not demand diff-scoped mutation evidence from a diff that contains no in-scope source, because
the only run it can produce is vacuous", and located the defect in the criterion rather than in the
PR. A floor-raise clause on a checkpoint whose base is byte-identical to the previous checkpoint's
is the same vacuity in the other gate: there is no number to move, and an agent asked to "raise" it
has exactly two outs — report the clause discharged with no change (what T040 did, with the
evidence above and the one-above-total falsifier to show the gate is still live), or manufacture a
raise, which means shaving the documented slack. The second is the hazard worth naming: `6831187`
through `6831191` are all "raises" that pass today and are all a silent narrowing of the margin the
slack rule exists to hold. Nothing in `pipeline.sh` or `ADDING-AN-OPCODE.md` currently forbids it.

**Question.** Should a checkpoint whose executed-check total is unchanged record that as a
*discharged* clause, and should the slack ever be narrowed to produce a nominal raise?

**Options.** (a) Restate the clause in `ADDING-AN-OPCODE.md` §6 and in the checkpoint task lines as
"**re-measure** `UNIT_TEST_FLOOR` and raise it to the new total minus slack **if the total moved**",
making the no-op outcome a first-class pass and the slack explicitly not a source of raises — the
slack's definition is unchanged, only the direction to the reader. (b) Leave the wording and rely on
each checkpoint's note, as T040 did; costs the next agent the same re-derivation and leaves the
shave-the-slack route unnamed. (c) Add a mechanical guard — `stage_unit` fails when
`UNIT_TEST_FLOOR` is within 5 of the total but not equal to total − 5 — which catches the shave but
is a new gate on an owner-gated constant and would need its own ruling. (d) Sequence the backlog so
a story's write-first suite cannot merge before the preceding checkpoint measures; that is a
dispatch-ordering change, far wider than this clause, and it does not help the five raises already
taken.

**Recommended:** (a), and explicitly not (b). (c) is defensible but is a second gate for a failure
mode that (a) makes unattractive; (d) is out of proportion. No option here touches the floor's
current value, the slack, or any test.

**Ruling:** pending — human (`pipeline.sh` is a GOVERNANCE §3 T2 trigger and CODEOWNERS-owned under
"Tier 2 — toolchain pinning & pipeline definition"; `docs/ADDING-AN-OPCODE.md` §6 is the convention
this would reword, and an agent does not reword a convention it executes).

**Amends:** none. **Supersedes:** none. **Related:** #711, #708, #703, #402 (a `mutate` stage), #146,
the 2026-09-12 entry "T040's 'local mutation run': an empty diff scope discharges it, and the
criterion is the defect" (the same shape in the mutation gate), `pipeline.sh`'s `UNIT_TEST_FLOOR`
comment block, `docs/ADDING-AN-OPCODE.md` §6, `specs/003-host-core-engine/tasks.md` T040.

---

## 2026-12-20 — #1098 split: the model pin is made falsifiable now; moving agent-dispatch to claude-opus-5-5 is human-push work

**Context.** #1098 asks for one loop — the `implement` job of `.github/workflows/agent-dispatch.yml`,
both its `agent` step (`:177`) and its #361 no-op retry twin `agent_retry` (`:232`) — to run
`claude-opus-5-5`, re-splitting the 2026-09-11 "every Claude loop runs claude-opus-5" ruling for that
loop alone. The maintainer's direction on the issue is "Approved", then "Approved for agent delivery,
remove the need for human", then — after `ready-gate` refused the release twice because
`docs/DEFINITION-OF-READY.md` makes T3 undispatchable — "Split the story".

Two findings shaped the split.

1. **The pinning test could not see the difference.** `test_every_agent_loop_runs_on_opus` asserted
   `"--model claude-opus-5" in args` (`test_workflow_scripts.py:268`), a **substring** test that
   `--model claude-opus-5-5` also satisfies. Demonstrated, not argued: with the old assertion and the
   new one run against the same three hand-mutated ids at `agent-dispatch.yml:177`
   (`claude-opus-5-5`, `claude-opus-5-5-x`, `claude-opus-51`), the old assertion returns PASS on all
   three and the new one fails on all three. So the test would not have gone red before the move,
   would not have caught a half-applied one — the first step moved and the retry twin left behind,
   which `agent-dispatch.yml:220-224` exists to prevent — and silently accepted any future
   `claude-opus-5*` id. That gap existed on `main` independently of whether the model moves, so it is
   repaired first and separately (#1099, this commit).

2. **An agent cannot enact the workflow half at all.** The GitHub App the agent loops push with has
   no `workflows` permission. Observed, not assumed — the push of a commit carrying the two
   `--model` lines was refused by the remote:
   `refusing to allow a GitHub App to create or update workflow '.github/workflows/agent-dispatch.yml'
   without 'workflows' permission`. This is a **mechanical** floor under the policy one: T3 workflow
   work is not merely *ruled* human (GOVERNANCE §1, `risk-score.yml:74`), it is unpushable by any
   agent regardless of labels, and "remove the need for human" cannot be honoured for a
   `.github/workflows/` edit. Worth knowing before a future story tries again.

**Ruling:** the split stands, in two parts.
- **#1099 — enacted here.** `test_every_agent_loop_runs_on_opus` compares the `--model` token
  exactly, against a per-workflow expectation (`MODEL_BY_WORKFLOW`, empty today) with
  `MODEL_DEFAULT = "claude-opus-5"`. Every sweep property is kept: the `*.yml` glob rather than a
  literal list, the named `LOOPS` floor `swept >= len(LOOPS)`, and exactly-one-`--model`. Green
  against `main`'s 13 unchanged steps; a loop that moves is now a one-line expectation change, and
  one that moves *without* that change is a failing suite.
- **#1101 — pending, human.** The two `--model claude-opus-5-5` lines, the `review-fix.yml:306`
  comment that still reads "like every agent loop" and would then contradict the code (an explicit
  AC of the precedent #362), the `MODEL_BY_WORKFLOW` entry, and an entry here amending — **not**
  superseding — the 2026-09-11 ruling, whose other nine loops are unchanged. Authorised by the
  maintainer direction quoted above; **not enacted**, because of finding 2. The change is authored
  and verified locally (the test red before it, green after, both half-application mutants killed);
  what is missing is a human push.

**Assumption, not a verified fact** (carried forward from the 2026-08-31 entry's own discipline,
CLAUDE.md rule 11): that `claude-opus-5-5` is available to the `CLAUDE_CODE_OAUTH_TOKEN`
subscription. Nothing in this repo demonstrates it — unlike claude-opus-5, which the judgement loops
have run on since 2026-08-31. Falsified by the post-merge check #362 specified: the first
`agent-dispatch` run after #1101 merges shows `claude-opus-5-5` in its `modelUsage`, and the next
`claude-review` run still shows `claude-opus-5`. If the id is not available, the symptom lands in the
`implement` loop — the one whose failures are already the expensive ones — so that check is the
revert trigger, and the revert is two lines plus the `MODEL_BY_WORKFLOW` entry.

**Amends:** none yet. The 2026-09-11 "Model tiers: the implementation loops move to claude-opus-5
too" entry stands exactly as made; #1101's own entry will amend its agent-dispatch half.
**Supersedes:** none. **Related:** #1098, #1099, #1101, #362 (the precedent, closed 2026-09-11),
#365 (`.claude/settings.json`'s `"model": "sonnet"`, closed without action and out of scope),
`docs/GOVERNANCE.md` §1/§3, `docs/DEFINITION-OF-READY.md`, `test_every_agent_loop_runs_on_opus`.

---

## 2026-12-20 — Model tiers: agent-dispatch's `implement` loop moves to claude-opus-5-5

**Context.** The second half of the #1098 split (#1101). The 2026-12-20 "#1098 split" entry above
records why the half is separate: the pinning test is made falsifiable first (#1099), and the
workflow edit is human-push work because the agent App has no `workflows` permission.

**Ruling:** the `implement` job of `.github/workflows/agent-dispatch.yml` — and only that loop —
runs `claude-opus-5-5`. Both its `agent` step and its #361 retry twin `agent_retry` carry
`--model claude-opus-5-5`; the two read the same prompt precisely so they cannot diverge
(`agent-dispatch.yml:220-224`), so they cannot differ in model either. The other nine Claude loops —
the other eleven `claude-code-action` steps — stay on `claude-opus-5`. Authorised by the maintainer
direction recorded on #1098: "Approved" and then, after `ready-gate` refused T3 dispatch,
"Split the story" (2026-12-20). The human push of this change is the second gate and is not
enacted by this entry.

**Enacted by:** `MODEL_BY_WORKFLOW = {"agent-dispatch.yml": "claude-opus-5-5"}` in
`tools/refimpl/test_workflow_scripts.py` (one table entry; the comparison is unchanged), the two
`--model` lines, and the `review-fix.yml` comment that read "like every agent loop" and would
otherwise contradict the code. **Demonstrated, by `test_every_agent_loop_runs_on_opus`:** red
against `main`'s workflows with the new expectation in place, naming the workflow and the id it
found (`'agent-dispatch.yml', 'Claude Code — implement task', "model is 'claude-opus-5', expected
'claude-opus-5-5'"`), green after the two lines. That test also fails if only one of the two steps
moves, since each is compared to the same expectation.

**Assumption, not a verified fact** (CLAUDE.md rule 11): that `claude-opus-5-5` is available to the
`CLAUDE_CODE_OAUTH_TOKEN` subscription. Nothing in this repo demonstrates it; claude-opus-5, by
contrast, has run in the judgement loops since 2026-08-31. **Falsified by** the post-merge check,
which is not a merge blocker: the first `agent-dispatch` run after merge shows `claude-opus-5-5` in
its `modelUsage`, and the next `claude-review` run still shows `claude-opus-5`. If the id is
unavailable the failure lands in the `implement` loop, so that check is the revert trigger; the
revert is the two lines plus the table entry.

**Not decided here:** the other nine loops; `ci-failure-router` auto-fix and `review-fix`
(implementation loops, but not `implement`); `.claude/settings.json`'s `"model": "sonnet"`
(#365); any `claude_args` flag other than `--model`; any "latest model" indirection — pinned
literals are what keep the split a reviewable diff (2026-08-31 entry).

**Amends:** the 2026-09-11 "Model tiers: the implementation loops move to claude-opus-5 too" entry
— its agent-dispatch half only; its other nine loops stand unchanged. **Supersedes:** none.
**Related:** #1098, #1099, #1101, #362, `docs/GOVERNANCE.md` §1/§3,
`test_every_agent_loop_runs_on_opus`.

---

## 2026-12-20 — Maintainer rulings on seven pending entries (backlog-triage session of 2026-12-20)

**Context:** the backlog was triaged in session on 2026-12-20 down to the items that affect a user
of the system (group issues #1112–#1116 and the ruled host stories #157–#161). The maintainer then
ruled, one question at a time, on the pending entries that blocked those items. Each ruling is
recorded here rather than by editing the entry it rules (this file is append-only). In every case
the option taken is the one the entry itself recommended. **This is not a sweep:** entries not
named below keep their pending line.

1. **2026-12-20 "T035/T036 (#706/#707): the parts of `protocol-l3` §3.2/§3.4's host rules this
   layer cannot keep, and what it does instead", reading 3** — **Ruling:** option (c). An `ERROR`
   answer to `SELECT_CHANNEL` clears the outstanding switch and is reported at once as a new
   `ChannelSwitchRefused` lifecycle kind carrying the error code. The `data-model.md` §7 amendment
   that adds the kind is ratified by this ruling; it lands in the PR that implements it.
2. **The same entry, reading 2** — **Ruling:** option (b). The engine records the issuing L3 `seq`
   of a node's outstanding `SELECT_CHANNEL` and accepts a `CHANNEL_SETTLED` only when both the
   channel and the `seq` byte match. **Reading 1** (the `active_channel` cross-check) is **not**
   ruled here and stays pending.
3. **2026-11-24 "T030 (#701): a `ParamResult` the §8a ring refuses retires its `ParamRequestId`
   for ever"** — **Ruling:** the recommendation is adopted. A `ParamRequestId` is released when its
   result is delivered **or when that delivery is refused** by the §8a ring. `research.md` R-10's
   release rule is amended to say so in the implementing PR.
4. **2026-12-19 "T042/T043 (#713/#714), review round 1: how a module the CASCADE degraded gets back
   to live"** — **Ruling:** option (a). A backplane's `RECOVERED` restores, and reports
   `NodeRecovered` for, the modules behind it whose own `consecutive_failures` never reached
   `TRUNK_suspect_after_failures`. This is the behaviour on `main`; `research.md` R-03 is to state
   it beside the cascade sentence. Option (b), a module-addressed re-probe, is the one to revisit
   if a module health poll is ever added.
5. **2026-11-23 "T039 (#710): an UNALLOCATED event type never reaches `core/` — the L3 codec
   refuses it"** — **Ruling:** the first recommendation. The codec is left as it is for v1: event
   types `0x05`–`0xEF` are refused and do not reach the application. No codec, Python reference or
   golden vector changes. `docs/protocol-l3.md` §3.4 is to record the narrowing ("a host MAY ignore
   an event type outside this set; the codecs refuse it"); that edit is human-ruling-artefact work
   and rides with the #155 document amendments.
6. **2026-09-03 "Persistent ERR_BUSY: no bound anywhere detects a wedged bridge" — the layering
   consequence its 2026-09-06 ruling line left open** ("where the busy-count lives … is a design
   ruling owed before #157/T039 is written") — **Ruling:** host-core counts. `core/` already reads
   L3 answers, so it counts consecutive `ERR_BUSY` answers to one request and passes a busy/not-busy
   hint to the link layer's health tracker. `link/` stays payload-blind; no carve-out to the
   L2/L3 opacity invariant is granted. This closes the fourth dependency bullet of #157.
7. **Direction, not an entry:** the maintainer directed that #155 (the 2026-09-06 #110 document
   amendments) and #156 (`docs/THREAT-MODEL.md`) be drafted in session as pull requests for
   maintainer review and merge, and that each item ruled above be split out of its group issue
   into its own story written against `docs/DEFINITION-OF-READY.md`. Release (`ready`/`queued`)
   stays the maintainer's.

**Ruling:** human, 2026-12-20, in session (one-at-a-time question and answer). **Claim label
(CLAUDE.md rule 11):** these are decisions, not demonstrations — nothing here is enacted in code,
and none of the artefact amendments named in items 1, 3, 4 and 5 has landed with this entry.

**Amends:** none. **Supersedes:** none. **Rules:** the entries named in items 1–6, to the extent
stated. **Related:** #1112, #1113, #1114, #1116, #155, #156, #157.

---

## 2026-12-20 — #155: the 2026-09-06 #110 document amendments are enacted; trunk §6's poll regime is ruled

**Context.** #155 is the document half of the #110 rulings of 2026-09-06 (entries "#110 F1" to
"#110 F11" above). It sat unreleased as T3 human-directed work; the maintainer directed in session
on 2026-12-20 that it be drafted as a pull request for maintainer review and merge. This entry
records what that PR enacts, one new ruling it needed, and where it departs from #155's own text.

**Enacted, each with its `(Amended …, #110 F<n>)` marker:**
- `docs/trunk-link-layer.md` — §3 babble containment (F4); §5 receiver rule (F5); §6 status-poll
  capacity and staleness (F2(b)); §7 definition of a failed transaction and the 8-answer `ERR_BUSY`
  budget (F1(b)); §8 mandatory slot recovery (F1(a)), unforwardable module message (F10), per-slot
  IRQ# (F11); §10.5 marked ruled.
- `docs/protocol-l3.md` — §2 receiver rule (F5); §3 reserved flag bits (residue, FR-012); §3.1
  `READ_DESC` response rule (F8); §3.4 drain policy (F6) and the unallocated-event-type narrowing
  (ruling 2026-12-20, item 5 of the rulings entry above); §4 host admission rules (F7(4), F8);
  §4.1 the cache is not a trust boundary (F3); §6 open question 4 marked ruled.
- `docs/omgp-spec-v0.7.md` — §8 preset recall deadline and partial-completion report (F1(c)); §16
  rail approval and the eFuse (F3, F7(5)); §18 class wins (F7(3)); §28 slot recovery and per-slot
  IRQ# (F1(a), F11).

**New ruling this PR needed — trunk §6.** F2(b) says status polls are "round-robin with a stated
staleness bound". Host-core as built (spec 003 FR-002) polls every enrolled backplane every
superframe. #110's arithmetic gives 480 µs per status poll and 380 µs per probe at the reference
rate, so poll-all fits only up to 3 backplanes in a 2 ms superframe. **Ruling:** human, 2026-12-20,
in session — every enrolled backplane is polled each superframe while that fits (P = 3 at the
reference rate); above P, polls rotate, P per superframe, and each backplane is polled at least
every ⌈N / P⌉ superframes. The options not taken: always round-robin (contradicts the engine even
on a small rig) and keep poll-all with a 3-backplane cap (the specification's own example rig has
4 to 5). Host-core implements the first regime only; the rotation is tracked in #1127 and is a
recorded divergence until it lands (CLAUDE.md rule 11).

**Departures from #155's own text, stated rather than silent:**
1. *F4 is not re-amended.* Trunk §7, `specs/002-trunk-link-layer/data-model.md` §7 and
   `contracts/link-cpp.md` were amended on 2026-09-13, and that ruling withdrew F4's "re-probes the
   reference rate on a fixed cadence" and "returns when a quorum answers" clauses. So no
   `T_rate_reprobe` symbol is introduced and neither `specs/002` file is touched. Only F4's §3
   babble-containment sentence was still missing; it is added here.
2. *No per-finding entries are added.* #155's acceptance asks for "one dated entry per finding".
   Those entries already exist, dated 2026-09-06, directly above the backplane-class entry; adding
   twelve more would duplicate them. This single entry records the enactment instead.
3. *F9 is not touched.* `protocol-l3.md` §3.4 already carries the `CHANNEL_SETTLED` detail and host
   rule (landed with #154).
4. *Two values are left as named gaps, not invented:* the `ERR_BUSY` back-off base and ceiling
   (trunk §7) and the descriptor read attempt budget (protocol §4). Each needs a symbol in
   `protocol/omgp-protocol.yaml`, tracked in #1128.

**Claim label (CLAUDE.md rule 11).** This PR changes prose only. No test, scenario or pipeline run
demonstrates anything about it, and a green pipeline is not evidence for the amendments. Several of
them state behaviour no code implements yet: the round-robin regime (#1127), the `ERR_BUSY` budget
(#157), the receiver rule (#158), the integrity pass (#160), the read budget (#161), and every
backplane-side rule, for which no backplane firmware exists. `protocol-l3.md` §4.1's "rail approval
is re-derived from a descriptor read at this insertion" also sits beside spec 003 FR-008, which
skips the descriptor read on a cache hit; host-core makes no power decision today, so nothing
conflicts yet, but the first power-policy story must reconcile the two.

**Ruling:** human — the F-rulings 2026-09-06 (via #110); the §6 regime and the direction to draft,
2026-12-20, in session. **Amends:** none. **Supersedes:** none. **Related:** #110, #154, #155, #156,
#157, #158, #160, #161, #1127, #1128.

---

## 2026-12-20 — Maintainer rulings: where a host-side FAULT lives, and persistent ERR_BUSY reaches OFFLINE

**Context.** Both were raised by the review of PR #1130 (the #155 document amendments) and filed as
#1136 and #1132. Stories #157 and #161 were released the same day and both depend on the answers.

1. **#1136 — "the host marks the node `FAULT`" named no host-side state.** Trunk §8, spec §28 and
   protocol §3.4 use the phrase; the link health states are UNENROLLED, ENROLLED, SUSPECT and
   OFFLINE, and the only `FAULT` in the YAML is a module's self-reported status-block state.
   **Options:** (a) a per-node fault condition kept in host-core and reported to the application as
   a lifecycle event naming its cause, as host-core already does for an event flood
   (`NodeEventFault`); (b) a fifth state in the link health tracker; (c) treat a faulted node as
   OFFLINE. **Ruling:** (a). Not (b): most causes are known only from a payload, which `link/` never
   reads. Not (c): the application could not tell a misbehaving node from a silent one.
2. **#1132 — persistent `ERR_BUSY` reached SUSPECT but never OFFLINE.** The 8-answer budget makes
   three exhaustions a SUSPECT node, but §7's node-dead rule is "1 s in SUSPECT without a valid
   response" and a busy answer is a valid response, so a node answering only busy stayed SUSPECT for
   ever while §10.5 was marked ruled. **Options:** (a) once a request's budget is exhausted, further
   busy answers to it are not valid responses for the 1 s rule; (b) leave the node SUSPECT, backed
   off and reported, for the application to act on. **Ruling:** (a). A single busy answer, and every
   busy answer inside the budget, stays valid.

**Enacted in the same PR:** `docs/trunk-link-layer.md` §7 gains both rules with their markers, and
§10.5's ruled note is corrected to say the bound now reaches OFFLINE.

**Claim label (CLAUDE.md rule 11).** Decisions, not demonstrations. No code implements either: the
busy-to-OFFLINE rule is added to #157's acceptance criteria, and the fault report's shape (a
lifecycle kind and its cause field) is left to the first story that needs one, #161, within
`data-model.md` §7. `NodeEventFault` is cited as precedent **from reading `core/core_types.hpp`**,
not as a design those stories must copy.

**Ruling:** human, 2026-12-20, in session (question and answer). Both take the recommended option.
**Amends:** the 2026-12-20 "#155: the 2026-09-06 #110 document amendments are enacted" entry — its
trunk §7 text, to the extent stated. **Supersedes:** none. **Related:** #1132, #1136, #1130, #157,
#161, #110 F1(b).

---

## 2026-12-21 — What the T_gap yield costs: the node gives up the last start instant the host's T_resp window accepts

**Context:** #527 implements the 2026-09-14 ruling ("the node yields") as a one-microsecond node-side
margin — the Responder's late transmission waits until strictly after `last activity + T_gap`. The
round-1 red team on PR #1150 observed that the margin is not free: the Master accepts a response
whose opening FLAG **starts** strictly before `request_end + T_resp` (`resp_open_us_ < deadline_`,
`link/master.cpp:617`, with `resp_open_us_` assigned `ByteWire::receive`'s `start_us` — the START
bit instant, `link/byte_wire.hpp` — at `:441`, and `deadline_ = tx_end + TRUNK_T_resp_us` at
`:200`). So the last start instant the host accepts is `request_end + T_resp - 1`. Where the last
byte of other traffic ends at exactly `request_end + T_resp - T_gap - 1`, the node used to key down
on that instant and the host accepted the frame; it now keys down one microsecond later, **on** the
deadline, the host concludes `Timeout`, and trunk §7 retries.

*(The red team's own arithmetic put the loss one byte time earlier — it read `resp_open_us_` as the
FLAG's END instant — so its reproducer's arrangement, last byte ending at `request_end + 139`, is
still accepted with 9 µs to spare at the reference rate. The substance of the finding survives the
correction; the single microsecond it names does not.)*

**Recommendation:** accept the cost, and this entry is the record of it. The reasons: a tie-break
implementable only as a node-side margin must give up the boundary instant by construction — any
margin large enough to vacate the tie removes the instant it vacates; the window lost is one
microsecond of a 200 µs window, reachable only when another station's last byte ends on that one
instant; and trunk §7's retry carries the same `seq`, so the recovery is idempotent (golden rule 2)
and costs one `T_resp` timeout plus one retry. The alternative — shrinking the margin to zero on the
late path when `now + T_gap` would land inside the host's window — is rejected: the node cannot see
the host's `deadline_` (it does not know when the host's own transmission ended relative to the
traffic it saw), so it would have to guess, and guessing restores the collision #527 exists to
remove.

**Enacted in the same PR (#1150):** `tests/unit/test_link_responder.cpp` "the yield gives up exactly
one late-response start instant: the one the host's T_resp window ends on" pins both instants, the
`byte-wire-and-clock.md` late-response bullet states the cost, and `link/responder.hpp`'s
`kGapYieldStepUs` comment names this entry.

**Claim label (CLAUDE.md rule 11).** *Demonstrated:* at this head the node keys down at
`request_end + T_resp` exactly (`request_end=1090`, `noise_end=1239`, `tx=1290`), and with
`link/responder.cpp` reverted to `03fd9c2` under the same test it keys down at `1289` —
`REQUIRE( tx_start == noise_end + T_gap + kGapYieldStepUs )`, `1289 == 1290`, run via
`./pipeline.sh build unit`. So the instant lost is measured, not inferred. *Proved by construction:*
that `request_end + T_resp` is outside the host's acceptance test, from `master.cpp:617`'s strict
`<`. *Assumed:* that one `T_resp` timeout plus a trunk §7 retry is an acceptable recovery for this
arrangement — a maintainer may rule otherwise, in which case #527's margin needs a different shape,
not a different size. *Not examined:* whether any rig-level scenario reaches this arrangement; no
scenario in `tests/scenarios/` places foreign traffic on a single chosen microsecond.

**Ruling:** PENDING — human (accept the cost, or re-shape the margin). **Amends:** the 2026-09-14
entry "T_gap tie-break: ruled, the node yields" — it states the rule and the capped-path carve-out
but not this cost. **Supersedes:** none. **Related:** #527, #528, PR #1150.

---

## 2026-12-21 — Correction: what the T_gap yield costs is one POLL INTERVAL, not one microsecond

**Context:** the entry above ("What the T_gap yield costs", same date) offers a maintainer three
reasons to accept the cost, one of which reads: "the window lost is one microsecond of a 200 µs
window, **reachable only when another station's last byte ends on that one instant**". The red team
on PR #1150 @`7790448` (finding 1) showed that clause is false, and it is corrected here rather than
edited there (entries are append-only). The same clause appeared in
`tests/unit/test_link_responder.cpp` and in the `specs/002-trunk-link-layer/contracts/`
`byte-wire-and-clock.md` bullet; both are corrected in the same commit, and the test case the entry
cites is renamed so its "exactly one" is scoped to the grid it polls on — "the yield gives up the
last late-response start instant the host's T_resp window accepts (one-microsecond poll grid)".

**What is actually true.** The Responder keys down at a `poll()` instant, not at a microsecond.
Where the node's poll grid **contains** `last activity + T_gap` — the instant the pre-#527 engine
keyed down on — the yield pushes the key-down to the *next* poll, so the delay is one poll interval
and the losing traffic-end instant is `deadline − T_gap − poll interval`. The named microsecond
(`request_end + T_resp − T_gap − 1`) is the special case of a one-microsecond grid, which only a
per-microsecond test loop produces. Where the grid **misses** `last activity + T_gap` nothing is
given up: the first poll at or past `last activity + T_gap` is then the same poll this engine picks,
so both forms of the expression make, or both miss, the host's deadline. The reachable set is
therefore "one poll interval of delay, on a grid containing that instant", bounded in traffic-end
terms by `T_resp − T_gap − T_turn_max` (= 50 µs at the generated values), since outside that span
the response is not on the late path at all.

**Recommendation:** accept the cost as corrected, and state it in these terms wherever it is
recorded. The reasons for accepting it are unchanged in kind but weaker in degree, and a maintainer
should rule on the corrected figure rather than the original: one poll interval of delay, on one
traffic-end arrangement per poll phase, recovered by a trunk §7 retry with the same `seq` (golden
rule 2) at a cost of one `T_resp` timeout. The alternative the entry above rejects — shrinking the
margin when `now + T_gap` would land inside the host's window — is rejected for the same reason (the
node cannot see the host's `deadline_`), and this correction does not change that. What it does
change is the weight of the "one microsecond of 200 µs" argument: on a 10 µs poll grid it is 10 µs
of 200, and on a slower poll loop proportionally more.

**Claim label (CLAUDE.md rule 11).** *Demonstrated:* `tests/unit/test_link_responder.cpp` "on a
coarser poll grid the yield costs one POLL INTERVAL …" is green at this head for poll steps 1, 2, 5
and 10 µs — in each the node keys down exactly on `deadline` (`request_end=1090`, `deadline=1290`;
`noise_end` 1239, 1238, 1235 and 1230 respectively). *Measured A/B, not inferred:* with
`link::kGapYieldStepUs` forced to 0 (the pre-#527 expression) and nothing else changed, the same
case keys down at 1289, 1288, 1285 and 1280 — all strictly inside `deadline_` — so all four
arrangements were delivered before #527 and are timed out now, which is what refutes the "one
instant" clause. Both runs via `./pipeline.sh build unit` on the review-fix runner. *Proved by
construction:* that a grid missing `last activity + T_gap` gives up nothing, from the engine's
single expression (`want_us = last_activity + T_gap [+ step]`, `link/responder.cpp`) and the
deferral's "transmit at the first poll at or past `want_us`". *Not examined:* poll grids coarser
than `T_gap` itself, and whether any rig-level scenario reaches any of these arrangements
(unchanged from the entry above — no scenario in `tests/scenarios/` places foreign traffic on a
chosen instant).

**Ruling:** PENDING — human (the entry above's ruling, taken on the corrected figure). **Amends:**
none. **Supersedes:** the one quoted clause of the 2026-12-21 entry "What the T_gap yield costs" —
its "reachable only when another station's last byte ends on that one instant"; the rest of that
entry, including its arithmetic for the one-microsecond grid, stands. **Related:** #527, #528,
PR #1150.

---

## 2026-12-21 — #158: a response discarded by the receiver rule cannot be retried at L2 with the same sequence

**Context.** #158 implements the trunk §5 / protocol-l3 §2 receiver rule (#110 F5, ruled
2026-09-06) in host-core. One of its acceptance criteria says a discarded response "does not complete
the transaction (it proceeds to timeout per trunk §7, retry reusing the same L2 sequence)". Another
says no file under `link/` changes. Both cannot hold. `link::Master` accepts an answer whose L2
`src`, `dst` and `seq` match the open transaction and reports `MasterEvent::Answered`; by then the
transaction is closed at L2. Only host-core can read the L3 `node_id`, so the discard happens after
that, and there is no open L2 transaction left to retry with the same sequence.

**What was done (safe default).** Host-core treats a discarded response exactly as a transaction
that timed out. The health tracker records a failed transaction for the answering address, never a
success, so three in a row reach `SUSPECT` on trunk §7's ordinary path. Nothing in the response is
read or attributed to anyone, and the work it carried is handled as any failed transaction's is.
The trunk §5 text that was ruled says only "discarded and counted", and this satisfies it.
Demonstrated by `#158 receiver rule: a backplane answering ONLY with foreign ids reaches SUSPECT
after TRUNK_suspect_after_failures discarded answers ...` in `tests/unit/test_core_response_filter.cpp`.

**What is not done.** The same-sequence L2 retry. With it, a forged answer to a request the real node
would have answered could still be followed, within the same transaction, by the real answer.
Without it, that transaction fails, and what becomes of the work it carried is each transaction
kind's own failure handling (`core/core_engine.cpp`, the `!answered` branch of
`complete_request()`) — not a uniform re-issue. A parameter operation is reported FAILED to the
application (spec FR-023); it is not re-issued, and what makes that safe is the application being
told, not idempotency. A descriptor chunk is re-queued at the same offset, so the read resumes
rather than restarting. A status poll, a slot-map read, a probe or an identify is reached again by
the next superframe's own scan. For those re-issued kinds, idempotency (CLAUDE.md rule 2) is why a
repeat costs one transaction and not correctness.

**Options.** (a) Accept the safe default: a discard is a failed transaction, with no L2 retry.
(b) Give `link::Master` a way for its owner to reject an answer it has accepted, for example a
"not this answer" call that resumes waiting until `T_resp` and then retries with the same sequence.
That is a `link/` change with its own contract and tests.

**Recommendation:** (a). The forged-answer case is a misbehaving backplane, which the threat model
places inside the trust boundary (`docs/THREAT-MODEL.md`), and (b) adds a payload-dependent path to
an L2 engine that is opaque to payloads by architecture invariant.

**Ruling:** pending — human. **Amends:** none. **Related:** #158, #110 F5, trunk §5, §7.

---

## 2026-12-21 — #158: the receiver rule is scoped by the answering frame, not by the L3 direction bit

**Context.** #158 carries the acceptance row `- [ ] Responses only: a frame without FLAG_response
is not subject to the check; the host's own requests are unaffected`. Read as written, that scopes
the receiver rule on the L3 `flags` byte's bit0, and the first implementation did exactly that:
`screen_response()` returned "not this rule's to judge" for any header with `FLAG_response` clear
(`a57adc3`..`d862254`). Red team round 2 showed that is a hole, and `8f55284` removed the gate, so
at this head **the row as written is not met**: a header with bit0 clear *is* judged on its
`node_id` and discarded. The row's second clause is met — the host's own requests never reach
`screen_response()`, which `complete_request()` calls only for a `MasterEvent::Answered`.

The ambiguity is between the row and the ruled spec text. trunk §5 (`docs/trunk-link-layer.md:58`,
amended 2026-09-06 #110 F5) conditions the rule on the answering frame — "applied where the L3
header is read, against the L2 `src` the link layer reports for the answer" — and names no L3 flag.
protocol-l3 §2 likewise defines `node_id` without scoping the rule by direction. So the row adds a
condition the ruled text does not state, and the two readings differ on exactly the frames a
hostile backplane controls.

**Why the gate is a hole.** The L3 `flags` byte sits inside a payload L2 never interprets
(trunk §4); `link::Master` accepts an answer on L2 fields alone (`link/master.cpp`: `f.response &&
f.src == dst_ && f.dst == host_addr_ && f.seq == seq_`) and copies the payload opaquely. A station
answering a request the host addressed to it therefore picks bit0 freely. With the gate, clearing
that one bit turned the rule off for every forged `node_id`: the answer was not discarded, not
counted, credited to the forging `src` as a healthy answer (so three in a row never reached
`SUSPECT`), and acted on in full. Demonstrated by the RED commit `7541ad6` — three assertions
failing in its `L3 flags 0` row only, its `L3 flags 1` row and the acceptable-id control beside it
passing before the fix as after it.

**What was done.** The `FLAG_response` test was removed from `screen_response()`
(`core/core_engine.cpp`), so the rule judges every `Answered` event on its `node_id` and the
answering `src` alone. The sole exemption is a buffer shorter than `l3::HEADER_LEN`, which carries
no `node_id` byte. The unit case that had pinned the exemption was replaced, in the same commit,
by one asserting the discard over **both** values of the `flags` byte with every other input held
fixed (`tests/unit/test_core_response_filter.cpp`, "the L3 response flag does NOT exempt an answer
from the rule ..."), plus an acceptable-id control; the property oracle lost the same exemption
(`tests/property/test_core_response_filter_property.cpp`, the arbitrary-bytes case). Per-transaction
L3 direction checks are unchanged and still run after the id is judged (`param_answer_payload()`).

**Options.** (a) Treat the row's first clause as superseded by trunk §5: the rule's scope is "every
answer L2 reports", and a frame "without FLAG_response" means one L2 never reported as an answer,
not one whose payload has bit0 clear. (b) Restore the gate and meet the row literally, accepting
that one attacker-chosen payload bit disables the rule. (c) Keep the gate but require bit0 only
for *acceptance*, i.e. treat a cleared bit as itself a discard — a third behaviour, not in the row.

**Recommendation:** (a). It is what the ruled trunk §5 text says, it is the only reading under which
the rule constrains an attacker, and (b) reintroduces a demonstrated hole. If (a) is ruled, #158's
row should be reworded to say "an event L2 did not report as an answer is not screened".

**Claim label (CLAUDE.md rule 11).** That the gate is removed and the row unmet as written is read
off `core/core_engine.cpp` at this head. That nothing conforming depended on the gate is
demonstrated by the `unit` stage at `8f55284` (all 32 binaries green with it gone), not proved by
construction. Whether the host must *also* reject an answer whose bit0 is clear (option (c)) is
**not examined** — no case in the tree asserts either way.

**Ruling:** pending — human. **Amends:** none. **Related:** #158, #110 F5, trunk §5, protocol-l3 §2,
the 2026-12-21 "#158: a response discarded by the receiver rule cannot be retried at L2" entry
above (the sibling divergence in the same PR).

---

## 2026-12-21 — #161, red team round 1 on PR #1168: a node whose READ_DESC answers were VALID but busy is never read again, and trunk §7 promises it recovers

**Context:** raised by the red-team review of PR #1168 (#161, the READ_DESC response rule and the
§4 read budget), routed BLOCKING there. The two authoritative documents disagree on their face
about one node: an otherwise honest module behind a bridge whose module bus is not ready.

- `docs/protocol-l3.md` §4 "Read budget" (#110 F8, value ruled 2026-12-20 #1128): "The host has a
  fixed attempt budget per descriptor read. When it is exhausted the node enters a
  `descriptor-unreadable` state, is reported, and is not read again until it is physically
  re-attached … 128 `READ_DESC` requests per read: a full 2048-byte descriptor needs 37 at the
  largest trunk chunk and 74 at the module-bus chunk size, so 128 leaves margin for retries."
- `docs/trunk-link-layer.md` §8 MANDATES `ERR_BUSY` from a bridge whose module bus is not ready
  (CLAUDE.md rule 6 makes it the required answer rather than a stall), and §7 — as amended
  2026-12-20 (#1132) — says of a node that answers nothing but busy: "Such a node recovers as any
  OFFLINE node does, on its first valid response."

**The conflict.** A refused `READ_DESC` stalls the read and is retried through
`resume_desc_read()`, so 128 mandated `ERR_BUSY` answers spend the whole budget and the node
enters `DiscoveryState::DescriptorUnreadable` permanently — §4's own rule. Nothing then reopens
the read: §4 says a physical re-attach, and only a new `NodeRecord` (R-06) is one. So the
"recovery on first valid response" §7 promises does not reach the discovery path, and because
every module-addressed pass in `core/core_engine.cpp` is gated on `Discovered`, the node draws no
further trunk traffic of its own at all. Its backplane keeps its §6 poll and its §7 health; the
node keeps neither, exactly as while it was `Identifying`.

Read strictly, the two sentences are about different axes — §7's is about the L2 health states
(UNENROLLED/ENROLLED/SUSPECT/OFFLINE, which the 2026-12-20 #1136 ruling holds separate from
host-side conditions), §4's about the descriptor read — and on that reading nothing diverges.
Read as an operator would, a rig in which a module is health-ENROLLED, answering perfectly, and
permanently undiscovered until someone unplugs it is the outcome §7's sentence was written to
prevent. Neither reading is written down.

**What PR #1168 does, and why.** It follows §4 literally: every `READ_DESC` request begun is
charged, refusals included, which is the only reading that makes §4's "margin for retries"
parenthetical mean anything (37 honest requests + 91 of margin, and an L2 retry of the same seq is
below `begin_request()` and never charged). That is the document's own words, so it is the safe
default CLAUDE.md's working agreement requires, not a speculative choice. It is pinned by
`tests/unit/test_core_descriptor_read.cpp` "#161 (protocol-l3 §4): READ_DESC refused ERR_BUSY for
ever spends the same budget…" — **demonstrated by that named test**, which is also what makes the
consequence visible rather than theoretical.

**Recommendation:** (a) keep §4 as written and charge every request — the current behaviour — and
add to trunk §7 that its recovery sentence is about the L2 health states only, a node's discovery
being governed by §4. Lowest-risk: it changes no code and weakens no defence. Alternatives, both
needing a protocol/document change an agent may not make: (b) charge only FAULTED answers (§3.1
violations, over-long or empty chunks, CRC mismatch), leaving mandated `ERR_BUSY` out of the
budget — a one-line change in `begin_desc_chunk()`, but it contradicts §4's request count and its
"margin for retries", and leaves a persistently busy bridge's read bounded only by
`desc_stalled_superframe`'s one-attempt-per-superframe pacing; (c) keep charging every request but
let a valid non-busy answer clear `DescriptorUnreadable` and reset `desc_requests` — literally what
§7 asks, but it contradicts §4's "not read again until it is physically re-attached", and since a
`DescriptorUnreadable` node is never addressed again there is no answer left to clear it with
unless discovery is also restarted, which would restore the unbounded read §4 exists to bound.
If (b) or (c) is ruled, `protocol/omgp-protocol.yaml` and §4 move with it.

**Claim label (CLAUDE.md rule 11).** The behaviour is demonstrated by the named test above. The
"no further trunk traffic for the node" half is **proved by construction from the current contents
of `core/core_engine.cpp`** — the `Discovered` gates in `issue_demand()`,
`sweep_one_module_for_events()`, `degrade_nodes_behind()` and `restore_nodes_behind()` — a control,
not a language guarantee. That the two documents are in tension is a reading of their text, not a
measurement. No claim is made about which reading a maintainer intends.

**Ruling:** pending — human. Agents must not edit `docs/protocol-l3.md`,
`docs/trunk-link-layer.md` or `protocol/omgp-protocol.yaml` (OPERATING-POLICY §2), so (b) and (c)
are human-ratified changes. **Amends:** none. **Supersedes:** none. **Related:** #161, PR #1168
red team round 1, #1132, #1136, #1128, #110 F1(b)/F8, `docs/protocol-l3.md` §4,
`docs/trunk-link-layer.md` §7/§8, `specs/003-host-core-engine/data-model.md` §2.

---

## 2026-12-21 — Maintainer ruling: the §4 descriptor read budget charges every READ_DESC request, mandated ERR_BUSY included

**Context.** Answers the 2026-12-21 entry above, "#161, red team round 1 on PR #1168: a node whose
READ_DESC answers were VALID but busy is never read again, and trunk §7 promises it recovers",
which recorded the question with options (a)/(b)/(c) and recommended (a).

**Ruling: (a)** — the recommended option, taken as recommended. Maintainer on PR #1168,
2026-12-21, quoted: "the protocol-l3 §4 descriptor budget counts **every** `READ_DESC` request,
including those refused with `ERR_BUSY`, as this PR implements and as §4's text says ('128 leaves
margin for retries'). Persistent busy is bounded first by #157's back-off and trunk §7's
SUSPECT → OFFLINE; re-seating the module recovers a descriptor-unreadable node. The honest-module
cases in #1171 (small chunks, a faulty twin) stay open as separate work."

**What follows.** Nothing in code: PR #1168's accounting already is the ruled behaviour, so no
`core/`, test, YAML or `docs/` change is required by this ruling, and options (b) and (c) are
declined. Trunk §7's "recovers as any OFFLINE node does, on its first valid response" is thereby
ruled to be about the L2 health states, not about the descriptor read; whether §7 should say so in
its own words is a `docs/trunk-link-layer.md` amendment only a human may make (OPERATING-POLICY §2)
and is not claimed to be done here. The bound on a persistently busy bridge named by the ruling —
#157's back-off and §7's SUSPECT → OFFLINE — is **not examined** by this entry; #157 is open work.

**Claim label (CLAUDE.md rule 11).** This is a decision, not a demonstration; the quotation is
copied verbatim from the PR comment. That the implementation matches the ruling is **demonstrated
by** `tests/unit/test_core_descriptor_read.cpp` "#161 (protocol-l3 §4): READ_DESC refused ERR_BUSY
for ever spends the same budget…", green in the `unit` stage of CI run `50712944808` at
PR #1168's `5e9c9ff` and locally on the merged tree.

**Ruling:** human, 2026-12-21, in a PR #1168 comment. **Amends:** none. **Supersedes:** the
`Ruling: pending — human` line of the 2026-12-21 "#161, red team round 1 on PR #1168" entry above;
that entry's text otherwise stands as the record of the question. **Related:** #161, #1171, #157,
#1132, #1136, #1128, #110 F8, PR #1168, `docs/protocol-l3.md` §4,
`docs/trunk-link-layer.md` §7/§8.

---

## 2026-12-21 — #157, red team round 1 on PR #1228: is an answer the L3 codecs reject a "valid response" for trunk §7?

**Context.** trunk §7 keys every recovery on a *valid response* — "Such a node recovers as any
OFFLINE node does, on its first valid response" — and §6 enrols on the same words, but neither
defines the term at the L3-decode level, and §7's list of **failed transactions** is closed: "a
timeout, a CRC failure, or exhaustion of the `ERR_BUSY` budget". That leaves a third kind of
outcome undescribed: a frame L2 accepted (CRC good, inside `T_resp`) whose L3 node id passes the
§5 receiver rule (#158) but whose message or `ERROR` body the codecs reject — a buffer shorter
than a header, a `payload_len` that does not match the frame, an `OP_ERROR` with no error body.
A merely buggy module produces these; so does a hostile one.

As first implemented on PR #1228, `account_busy()` read such a frame as a valid non-busy answer
and took the reset branch, wiping every busy count, the back-off interval and the `exhausted`
flag; `complete_request()` scored it a health **success**. A wedged bridge emitting one such frame
per budget window was therefore immune to §7-as-amended (#110 F1(b), #1132): never backed off,
never charged a failed transaction, never SUSPECT, never OFFLINE.

**Options.**

- **(a)** An undecodable answer is **neither** a valid response nor a failed transaction: it
  resets no busy count, ends no back-off, emits no `NodeBusyBackoffCleared`, and neither advances
  nor clears the health tracker's failure run. The §7 clauses it rests on are the two already
  quoted — the closed failed-transaction list, and "valid response" read as excluding bytes the
  codecs reject. Identical in shape to the treatment #1132 already rules for a busy past an
  exhausted budget.
- **(b)** An undecodable answer is a **failed transaction** (a fourth entry in §7's list). Bounds
  a garbage-only node as well as a busy one, but adds a failure cause §7 does not name, and would
  charge a backplane for a payload it merely bridged.
- **(c)** Leave it a valid response (the behaviour as first implemented). Rejected: it makes
  §7-as-amended evadable, and contradicts the word "valid" in §7 and §6.

**Recommendation: (a)** — the narrowest reading consistent with both §7 clauses, and the one that
adds no accounting the document does not already contain. **Taken**, as the safe default
CLAUDE.md's working agreements allow: it is a strict narrowing of what counts as recovery
evidence, so it can only make a node's health worse-or-equal, never launder a fault.

**What is NOT decided here, and stays open.** Under (a) a node that answers *nothing but*
undecodable frames is still never declared SUSPECT — it is scored neither way for ever, where on
`main` before PR #1228 such a frame was scored a success and likewise never produced a transition.
Bounding an undecodable-only node is option (b)'s territory and is **not examined**: it needs a
human ruling amending §7's failed-transaction list, which agents may not edit (OPERATING-POLICY
§2).

**Claim label (CLAUDE.md rule 11).** That the implementation takes (a) is **demonstrated by** the
five `#157 (trunk §7)` / `(CLAUDE.md rule 7)` cases added to
`tests/unit/test_core_busy_budget.cpp` on PR #1228 — four of them red at `2cb14a1` and green after
the fix, the fifth (an unknown opcode still decodes, so it *does* reset) green both before and
after, as the control that rule 7's forward compatibility is untouched. The claim that (a) can
only make health worse-or-equal is **argued by construction** from the two call sites changed
(`account_busy()` returns without writing, and the health branch omits one `on_result()` call),
not separately tested. The residual gap in the paragraph above is **assumed**, from reading
`link/health.cpp`'s `apply_result()`, not demonstrated by a test.

**Ruling:** pending — human; proceeding on (a) as the safe default. **Amends:** none.
**Supersedes:** none. **Related:** #157, #158, #1132, #1128, #110 F1(b), PR #1228 red team round
1, `docs/trunk-link-layer.md` §6/§7/§8, `tests/unit/test_core_busy_budget.cpp`, and the
"Maintainer rulings on #157" entry below, whose "15 cases" count this entry's five cases raise
to 20 (that entry otherwise stands; nothing in it is superseded).

---

## 2026-12-21 — Maintainer rulings on #157: "the same request" for the trunk §7 ERR_BUSY budget, and what resets it

**Context.** #157 (trunk §7's host-side `ERR_BUSY` budget, #110 F1b; values ruled 2026-12-20 in
#1128) could not be implemented as written. Its enrichment comment on #157 showed that nothing
defines "the same request" (every issue increments the L3 seq, so no two issues are byte-identical,
and a status poll is rebuilt each superframe) and that the reset rule was open (#1148, folded into
#157, as was #1149).

**Rulings.** Maintainer on #157, 2026-12-21, quoted:

> 2. **"The same request" (trunk §7, #1149):** an idempotent re-issue with the **same opcode and
>    payload** to the same node is the same request, whatever its L2/L3 seq. A request with a
>    different opcode or payload starts its own count (this issue's first criterion stands). So a
>    bridge answering busy forever to a re-issued status poll or `READ_DESC` does reach
>    `busy_budget`, and the 2026-12-20 "persistent busy reaches OFFLINE" ruling can fire.
> 3. **Reset rule (#1148):** any valid non-`ERR_BUSY` answer from the node, to any request, resets
>    the count to 0 and the interval to `busy_backoff_base_ms`, leaves back-off if entered, and
>    emits the one "left" report (as this issue's criteria state).

The same session also ruled a test-design question on PR #1228 (asked and answered in the session,
not on GitHub): #1168's "READ_DESC refused ERR_BUSY for ever spends the same budget" case
**pre-spends** the node's per-attach `READ_DESC` budget, so that its tail runs through the back-off
within `tools/mutate.cfg`'s per-run timeout, rather than raising that timeout or changing either
budget's behaviour.

**Implementation choices NOT ruled (awaiting ratification).** The enrichment also asked what the
back-off gates and how a busy maps onto `link::HealthTracker`. Neither was ruled. PR #1228 chose
the following and says so in its body:

- **What the back-off gates.** While backed off, the node gets no host-initiated request: status
  poll, IDENTIFY, stalled-`READ_DESC` retry or event drain. Application parameter and channel
  requests are not held; a busy answer to one is reported to the application at once.
- **How a busy maps onto health.** No `link/` contract change: a busy inside the budget is reported
  as a valid response, an exhaustion as one failure, and a busy after an exhaustion makes no call.
  This is applied to the trunk address only for its own requests; a bridged busy charges the module
  (`ModuleEvidence::Unreachable`), not the backplane.

**Consequence, stated.** Under rulings 2/3 together with the 2026-12-21 ruling "the §4 descriptor
read budget charges every READ_DESC request, mandated ERR_BUSY included" (above), a module that
answers `READ_DESC` busy forever reaches DescriptorUnreadable after about two minutes (128 requests,
~1 s apart at `TRUNK_busy_backoff_ceiling_ms`), not within a second.

**Claim label (CLAUDE.md rule 11).** The rulings are decisions; the quotation is copied verbatim
from the #157 comment of 2026-12-21. That the implementation matches them is **demonstrated by**
`tests/unit/test_core_busy_budget.cpp` (15 cases, PR #1228), locally green; not yet on `main`. The
two-minute figure is **measured** in the #1228 test rig (one request per ~1.01 s), not derived from
a document. The unruled choices above are **assumed** acceptable until ratified.

**Ruling:** human, 2026-12-21, rulings 2 and 3 in a #157 comment; the pre-spend choice in the
maintainer-directed session. **Amends:** none. **Supersedes:** none (#157's question was raised in
its enrichment comment, not in an entry here). **Related:** #157, #1148, #1149, #1128, #1132,
#1168, PR #1228, #110 F1b, `docs/trunk-link-layer.md` §7/§8, `docs/protocol-l3.md` §4,
`specs/003-host-core-engine/data-model.md` §3/§4/§7.

---

## 2026-12-21 — #157, red team round 2 on PR #1228: "the codecs reject it" is the wrong test for trunk §7's "valid response"

**Supersedes** this file's earlier 2026-12-21 entry *"#157, red team round 1 on PR #1228: is an
answer the L3 codecs reject a 'valid response' for trunk §7?"* **in its definition of the class
only.** That entry's question, its three options, its recommendation **(a)** and its still-open
residue all stand unchanged; what this entry replaces is the phrase "whose message or `ERROR` body
the codecs reject", which turned out to name a strictly larger class than the one §7 is about.

**Context.** Round 1 implemented (a) by asking `l3::decode_error_resp()` whether an `OP_ERROR`
answer was readable. That codec is deliberately strict — it is closed over the generated
`ERROR_CODES` table, and it caps the detail at `limits.error_detail_max` (4) — which is right for
an SDK caller that must name the code it hands on, and wrong as §7's oracle, because §7 asks only
whether the node *answered*. Red team round 2 found both halves of the consequence:

1. An `OP_ERROR` whose body is structurally perfect but whose code is merely **unallocated** — the
   first value a future revision of `error_codes:` assigns — was scored "no answer at all". A node
   driven SUSPECT by three timeouts that then answered *every* status poll promptly with such a
   code stayed SUSPECT and was declared OFFLINE at the dwell. That is a regression against `main`
   (where the health result was unconditional) and against CLAUDE.md rule 7, whose
   unknown-is-ignored rule covers an unknown error code exactly as it covers an unknown opcode.
2. An **`ERR_BUSY` whose detail exceeds four bytes** took the same path, so `is_busy` was never
   consulted: no count, no back-off, no failed transaction, for ever. Any node could step outside
   #157's whole bound by appending five bytes.

**What this entry decides.** The class that is "neither a valid response nor a failed transaction"
is **the answers of which no reader can make an L3 message at all**: a buffer shorter than a header,
a `payload_len` that does not match the frame, an `OP_ERROR` with no body to hold a code. An
`ERROR` whose code this build does not allocate, and an `ERROR` whose detail runs past
`limits.error_detail_max`, are **answers** — they decode as far as §7 needs, because protocol-l3
§3.1 puts the error code in byte 0 of the body and the code byte alone settles both questions
`account_busy()` asks ("did it answer" and "did it say busy").

**Why this is a narrowing and not a new ruling.** Option (a) was taken as a safe default because it
"only narrows what counts as recovery evidence". Reading the *strict codec's* rejection as (a)'s
class exceeded that: it narrowed recovery evidence past the point where a conforming future node
could recover at all (1), and it simultaneously *widened* the escape from §7's bound (2). Both are
outside what a safe default may do, so no further ruling is required to correct them — the correct
reading of (a) is the one above.

**Still open, unchanged.** A node that answers *nothing but* unreadable frames is still never
declared SUSPECT; bounding it is option (b)'s territory and needs a human amendment to §7's closed
failed-transaction list.

**Claim label (CLAUDE.md rule 11).** That the implementation now treats both shapes as answers is
**demonstrated by** four cases added to `tests/unit/test_core_busy_budget.cpp` on PR #1228 — "an
ERROR carrying a code this build does not allocate is a valid non-busy answer", "a SUSPECT node that
answers every poll with a future error code recovers ... and never reaches OFFLINE", "an `ERR_BUSY`
whose detail exceeds `LIMIT_error_detail_max` ... is counted, backed off, and reaches SUSPECT", and
a CONTROL sending the byte-identical frame with an **allocated** code (`ERR_INTERNAL`). Three of the
four were red at `a5e315c` (11 assertions) and are green after the fix; the CONTROL was green before
and after, which is what makes the other three evidence about the code byte rather than about the
frame shape. That the earlier entry's five cases plus these four bring
`tests/unit/test_core_busy_budget.cpp` to **24** cases is **demonstrated by** the `unit` stage's own
count. That the rig-level consequence holds is **not demonstrated**: `f01d-busy-oversized-detail.yaml`
is lint-only, as `f01b`/`f01c` say of themselves. That `l3::decode_error_resp()` itself is correct
and unchanged is **by construction** — nothing in `l3/` was touched.

**Ruling:** pending — human, as a correction to the reading of this file's round-1 entry, not a new
question. **Amends:** none. **Supersedes:** the 2026-12-21 "red team round 1 on PR #1228" entry's
*definition* of the undecodable class (only). **Related:** #157, #1132, #1128, #110 F1(b), PR #1228
red team round 2 findings 1 and 2, `docs/trunk-link-layer.md` §6/§7, `docs/protocol-l3.md` §3.1 and
§4, `protocol/omgp-protocol.yaml` `error_codes:`/`limits.error_detail_max`,
`specs/003-host-core-engine/data-model.md` §3.

---

## 2026-12-21 — Maintainer ruling: an unreadable answer is neither a valid response nor a failed transaction for trunk §7 (option (a))

**Context.** Answers the two 2026-12-21 entries above, "#157, red team round 1 on PR #1228: is an
answer the L3 codecs reject a 'valid response' for trunk §7?" (the question, options (a)/(b)/(c),
recommendation (a)) and "#157, red team round 2 on PR #1228: 'the codecs reject it' is the wrong
test for trunk §7's 'valid response'" (which narrowed (a)'s class). Both were left
`Ruling: pending — human`, with the implementation proceeding on (a) as the safe default.

**Ruling: (a)**, the recommended option. Maintainer in the maintainer-directed Claude Code session,
2026-12-21, after merging PR #1228: "a", answering the question as put to them: is a reply the
protocol decoders reject a "valid response" for trunk §7, with options (a) neither valid nor a
failure, (b) a failed transaction, (c) valid.

**What (a) covers.** The class as the round-2 entry defines it, which is what PR #1228 merged: an
answer from which no reader can make an L3 message (a buffer shorter than a header, a `payload_len`
that does not match the frame, an `OP_ERROR` with no body to hold a code). Such an answer neither
resets the ERR_BUSY budget nor scores the node either way. An `ERROR` whose code this build does
not allocate, or whose detail runs past `limits.error_detail_max`, is an answer, read by its code
byte (protocol-l3 §3.1).

**What follows.** Nothing in code: the merged implementation already is the ruled behaviour.
Options (b) and (c) are declined **as the answer to this question**.

**Still open, not ruled.** A node that answers *nothing but* unreadable frames is never declared
SUSPECT under (a). Bounding it would need §7's closed failed-transaction list amended
(`docs/trunk-link-layer.md`, a human-only edit, OPERATING-POLICY §2). The ruling did not address
it, and this entry does not claim it is settled.

**Claim label (CLAUDE.md rule 11).** This is a decision, not a demonstration; the quoted answer is
the maintainer's whole reply. That the merged implementation matches (a) as narrowed is
**demonstrated by** the `tests/unit/test_core_busy_budget.cpp` cases the two entries above name,
green in PR #1228's `native` CI job at its merged head. That nothing else changes is **by
construction**: this entry edits no code, test, YAML or `docs/` spec document.

**Ruling:** human, 2026-12-21, in the session. **Amends:** none. **Supersedes:** the
`Ruling: pending — human` lines of the two 2026-12-21 "#157, red team round 1/round 2 on PR #1228"
entries above; their text otherwise stands as the record of the question. **Related:** #157,
PR #1228, #1132, #1128, #110 F1(b), `docs/trunk-link-layer.md` §7, `docs/protocol-l3.md` §3.1.

---

## 2026-12-21 — #160: the node state after a descriptor fails the referential-integrity pass has no spec name

**Context.** `docs/protocol-l3.md` §4 "Host admission rules" (amended 2026-09-06, #110 F7(4); text
landed by #155) says that before admitting a descriptor the host "runs a second pass over it and
**rejects** one in which a `PARAM_ENUM` names a `param_id` no `PARAM` declares, or a `PARAM` is
scoped to a channel no `CHANNEL.index` declares". Its neighbour rule, "Read budget", names its
end state (`descriptor-unreadable`). This one does not: §4 says the descriptor is rejected but not
what state the node is in afterwards. #160's acceptance criterion says to take the name from #155's
§4 amendment, or, if #155 does not name it, to file an entry here rather than invent one. CLAUDE.md
forbids inventing synonyms for spec concepts. `docs/trunk-link-layer.md` §7's `SUSPECT`/`OFFLINE` are
health states and do not apply (the 2026-12-20 #1136 ruling keeps host-side conditions out of them).

**Options.**
(a) `DescriptorRejected` / `descriptor-rejected`: §4's own verb ("rejects"), in the same shape as
    §4's `descriptor-unreadable` and #161's `DiscoveryState::DescriptorUnreadable`.
(b) Reuse `DescriptorUnreadable`, with a cause field. This conflates two different conditions. The
    descriptor WAS read, completely and CRC-correct; its content was refused. An application could
    then not tell a bridge that never delivered the bytes from a module that serves a malformed
    descriptor.
(c) A generic `Faulted` discovery state covering both. This is broader than anything §4 rules, and
    it would rename #161's ruled state.

**Recommendation:** (a). The node-side lifecycle mirrors `descriptor-unreadable` exactly: reported
once per attach, no `SET_PARAM`/`SELECT_CHANNEL`/`READ_DESC` while in it, and cleared only by a
physical re-attach, which permits exactly one further read-and-admit attempt. Only the cause differs.

**Safe default taken (PR for #160, branch `task/160`).** Option (a) is used as the identifier:
`DiscoveryState::DescriptorRejected`, `LifecycleKind::NodeDescriptorRejected` (carrying
`LifecycleEvent::rejected_status`, which is `DanglingParamEnum` or `DanglingParamScope`). Each name
is an APPENDED enumerator in `core/core_types.hpp`, so a ruling that picks another name is a
rename with no wire, YAML or vector impact. The two verdict names (`AdmissionStatus::
DanglingParamEnum`, `DanglingParamScope`) are the examples #160's own acceptance criteria give.
They sit in a separate enum, distinct from `l3::Status` by construction.

**Claim label (CLAUDE.md rule 11).** That the name is unruled is read off the text: `docs/protocol-l3.md`
§4 at `ba39dcc` contains "rejects" and no state name. It is a question of vocabulary and implies no
behaviour. The behaviour is **demonstrated by** `tests/unit/test_core_descriptor_admission.cpp`.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #160, #155,
#161, #110 F7(4), #1136, `docs/protocol-l3.md` §4.

---

## 2026-12-21 — Maintainer ruling: the state after a descriptor fails the referential-integrity pass is `DescriptorRejected` (option (a))

**Context.** Answers the 2026-12-21 entry above, "#160: the node state after a descriptor fails the
referential-integrity pass has no spec name". That entry recorded options (a) `DescriptorRejected`,
(b) reuse `DescriptorUnreadable` with a cause field, and (c) a generic `Faulted` state, recommended
(a), and took (a) as the safe default.

**Ruling: (a)**, the recommended option. Maintainer in the maintainer-directed Claude Code session,
2026-12-21: "yes", answering "Should I keep `DescriptorRejected` as the state's name and record that
ruling in the #160 PR?"

**What follows.** Nothing in code: the branch already uses `DiscoveryState::DescriptorRejected` and
`LifecycleKind::NodeDescriptorRejected`, so no rename is needed. Options (b) and (c) are declined.

**Also ruled the same day, on #160** (recorded here because this entry is #160's): the tooling test
`tools/refimpl/test_core_link_sets.py::test_only_catch_binaries_reach_core_today` becomes an exact
allow-list of `fuzz_descriptor` (option (a) of the #160 comment of 2026-12-21). That is the human
instruction naming the assertion that OPERATING-POLICY §2 requires.

**Claim label (CLAUDE.md rule 11).** These are decisions, not demonstrations; each quoted answer is
the maintainer's whole reply. That the code matches is **demonstrated by**
`tests/unit/test_core_descriptor_admission.cpp`. That the allow-list still fails for any other
target is **by construction**: the assertion compares the list for equality.

**Ruling:** human, 2026-12-21, in the session. **Amends:** none. **Supersedes:** the
`Ruling: pending — human` line of the 2026-12-21 "#160: the node state ..." entry above; its text
otherwise stands. **Related:** #160, #161, #110 F7(4), `docs/protocol-l3.md` §4.

---

## 2026-12-21 — T048 (#719): which mutation is quickstart 003 §4's SC-007 discriminating check?

**Context.** Found while executing `specs/003-host-core-engine/quickstart.md` §4 for T048. The
SC-007 discriminating check reads, in full (`quickstart.md:70-74`): "hardcode the worst-case-bound
estimate instead of using `last_measured_duration_us` → the demotion never fires (or fires against
the wrong target), and the transcript assertion naming which backplane got demoted, and by which
superframe, fails." Two places in `core/core_engine.cpp` fit the mutation's wording, and **neither
produces the predicted consequence in full**:

- (a) `cost_estimate()` (`:717`), the only function that chooses between `last_measured_duration_us`
  and the worst-case bound. Hardcoding the bound there fails 4 cases in `test_core_discovery` and
  6 in `test_core_scheduler` (budget-admission and ring-order). **The SC-007 case
  (`test_core_scheduler.cpp:817`) still passes**, because demotion never reads `cost_estimate()` —
  so under (a) neither clause of the predicted consequence holds.
- (b) the backplane demotion comparison in `account_overrun()` (`:1333`, `over = duration_us >
  share`). Replacing `duration_us` with the worst-case bound makes the comparison a constant (R-11's
  fixed bound, 2910 µs on this rig) against a 500 µs share, so every status poll overruns and every
  enrolled backplane is demoted; `test_core_scheduler`, `test_core_events`, `test_core_lifecycle`
  and `test_core_channel` all go red. The SC-007 case fails at its healthy-rig **precondition**,
  `REQUIRE(Bk::backplane(rig.engine(), expensive).demoted == false)` (`:838`), and a Catch2
  `REQUIRE` aborts the case — so none of the assertions §4's second clause names is ever evaluated:
  neither the "by which superframe" bound `CHECK(demoted_at - from <= 6u)` (`:852`), nor the "which
  backplane" identity `CHECK(ev->node_id == expensive)` / `CHECK(ev->demoted_is_backplane == true)`
  (`:857-858`), nor the per-superframe poll transcript in the `SECTION` at `:860`. The honest-rig
  case fails at `:952`/`:956` for the same reason. So (b) does demote the wrong targets, but the
  failure signature §4 predicts for it is not the one observed.

**Recommendation:** (b) is the site the first clause describes — the only one whose mutation makes
the demotion misfire — but **both clauses of §4's prediction need amending, not just the site**: a
human who rules "(b)" and renames the function alone leaves §4 asserting a failure signature that
still cannot be observed, because under (b) the case dies at its precondition before reaching the
transcript assertions. §4's existing name `last_measured_duration_us` is **not** wrong in value: at
`:1333` the local `duration_us` is the value stored one statement earlier (`:1780`) as that same
backplane's `last_measured_duration_us` — the same `backplane_index(tx_addr_)`, and `:1912` is the
only `account_overrun()` call site — so the two quantities are identical at the comparison. The
narrower true statement is that the comparison reads the local rather than the field.

**Safe default taken:** none needed. T048 records the outcomes of both readings and changes no
code and no quickstart text. The correction is tracked in #1293.

**Claim label (CLAUDE.md rule 11).** The per-reading outcomes above are **demonstrated** at
`b5b3354` by `./pipeline.sh build unit` under each mutation in turn, each followed by a revert
whose completeness is shown by an empty `git status --porcelain`; the failing-case counts and line
numbers are from those runs. That the SC-007 case passes under (a) is demonstrated by its title
being absent from that run's failure output. That demotion never reads `cost_estimate()`, and that
`duration_us` equals `last_measured_duration_us` at `:1333`, are **by construction** from the
current source — a control on today's code, not a guarantee.

**Ruling:** human, 2026-12-22, in the maintainer-directed session: **(b)**, the backplane demotion comparison in `account_overrun()` ("use the demotion comparison"); quickstart §4 corrected accordingly (#1293). **Amends:** none. **Supersedes:** none. **Related:** #719, #1293,
spec SC-007/FR-027/FR-028, research.md R-11.

## 2026-12-22 — T049 (#720): `core/` does nothing with IDENTIFY's `major`, so protocol-l3 §4.2's major-mismatch refusal is unimplemented and unspecified for feature 003

**Context:** `docs/protocol-l3.md` §4.2 says a **major** mismatch makes the host "refuse normal
operation, module stays discoverable (IDENTIFY always works) so the host can report 'module
requires newer host'". `protocol/omgp-protocol.yaml` carries the protocol's own `major: 1`, and
the IDENTIFY response carries `u8 major, u8 minor` (protocol-l3 §3.1). `specs/003-host-core-engine/`
states no version requirement: `spec.md` FR-006 has the host learn "module type, descriptor
length and descriptor CRC" from IDENTIFY, and `data-model.md` contains neither `major`, `minor`
nor `version` (grep). `core/` reads neither field: a grep for `major`/`minor` over `core/` finds
only comments (`core/core_types.hpp`'s `NodeRecord` note names them as fields IdentifyResp
carries). So a module answering `major = 2` is read, cached and Discovered like any other, and
parameter, channel and event traffic flows to it. Raised on #691 (T020) during enrichment and
recorded nowhere until now. *Claim label:* the absence is by construction from the current
`core/` source and the 003 artefacts (grep) — a property of the repo's contents today, not a
guarantee.

**Question.** Does feature 003 owe §4.2's refusal, and if so what is its observable shape: a node
state (analogous to the ruled `DescriptorRejected`, 2026-12-21), a `LifecycleKind`, or a
`CoreStatus` refusal on parameter/channel operations aimed at such a node? And is "refuse normal
operation" met by not reading the descriptor at all, or only by refusing demand traffic after it?

**Recommendation:** a follow-up story, no change here: after IDENTIFY, a `major` other than the
generated header's protocol major moves the node to a named terminal state (no `READ_DESC`, no
demand traffic, still visited by the IDENTIFY scan so a re-attach with compatible firmware
recovers) and emits one lifecycle report, mirroring the `DescriptorRejected` ruling's shape;
`minor` stays ignored, which §4.2 already permits. Until ruled, today's behaviour (accept any
major) is the de-facto default, and it is NOT safe by construction — a future major may redefine
an opcode this host already sends — so the ruling should precede any v2 module work.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #691,
`docs/protocol-l3.md` §3.1/§4.2, spec FR-006, `data-model.md` §3, the 2026-12-21
`DescriptorRejected` ruling.

## 2026-12-22 — T049 (#720): `contracts/core-cpp.md` defines `RequestIdReused` as the situation `QueueFull` already names; the code distinguishes them differently

**Context:** `specs/003-host-core-engine/contracts/core-cpp.md`'s `CoreStatus` block says
`QueueFull` is "a demand-item ring (R-07) had no room" and `RequestIdReused` is "GetParam called
with the parameter FIFO already at capacity (R-10)" — one situation, two enumerators. The
implementation separates them by a different criterion: `CoreEngine::get_param()` in
`core/core_engine.cpp` tests `param_queue_.full()` before `claim_request_id()`, so it returns
`QueueFull` when the parameter ring is full and `RequestIdReused` only when the ring has room but
every `ParamRequestId` is still held by an operation whose result is undelivered — the state
`core/core_engine.hpp`'s `get_param()` note describes. The order is deliberate: claiming an id
the ring then refuses would leak it. Raised on #697/#698 ("worth a `docs/OPEN-QUESTIONS.md` entry
or a one-line contract fix; I did not file either") and recorded nowhere until now; the
2026-11-24 entry "a `ParamResult` the §8a ring refuses retires its `ParamRequestId` for ever"
concerns id RELEASE, not this definitional overlap. *Claim label:* the code's split is by
construction from the current source; that `tests/unit/test_core_params.cpp` reaches
`RequestIdReused` is as that header note states, not re-verified for this entry.

**Recommendation:** amend the contract comment to the implemented meaning — `RequestIdReused`:
"every `ParamRequestId` is held by an operation whose result is not yet delivered (or refused);
the ring may have room" — and leave the code alone. A Spec Kit artefact edit, so a human's.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #697, #698,
#701, `research.md` R-07/R-10, `data-model.md` §8a, the 2026-11-24 #701 entry.

## 2026-12-22 — T049 (#720): trunk §6 issues the enrolment probe AFTER demand slots; spec FR-004 and `contracts/core-cpp.md` put it BEFORE them; the code follows trunk §6

**Context:** `docs/trunk-link-layer.md` §6 orders each superframe "1. status poll … 2. Demand
slots … 3. One enrolment probe". `specs/003-host-core-engine/spec.md` FR-004 says "After a
superframe's status polls and enrolment probe, the engine MUST schedule pending demand traffic",
and `contracts/core-cpp.md`'s `run_superframe()` comment lists the status polls "and one
enrolment probe … then demand items". `core/` implements trunk §6's order — `CoreEngine` runs
`Phase::Demand` ("trunk §6 part 2") before `Phase::Probe` ("trunk §6 part 3") in
`core/core_engine.cpp`, and `core/core_engine.hpp`'s `run_superframe()` note states that order —
which is what CLAUDE.md's "the documents win" requires. So the code follows the governing
document, and the feature's own spec and contract describe an order it does not have. Raised on
#700 (T029) during enrichment ("a human ruling … is requested") and recorded nowhere until now;
the 2026-12-20 "#155" entry rules §6's poll regime, not the probe's place. *Claim label:* the
implemented order is by construction from the current source. No test pins it: a grep of
`tests/unit/` for a probe/PING ordered before or after a demand opcode finds nothing — a control
on today's tests, not a guarantee.

**What the orders differ on.** FR-003's one probe per superframe holds under either, since the
probe is issued outside the demand budget (2026-09-28 entry "FR-005's budget, taken literally,
livelocks discovery", option (a)). What differs is what the probe's time displaces: issued first,
it is spent before any demand item is admitted; issued last, it follows whatever demand the
superframe carried and lengthens that superframe instead. Which of these the budget arithmetic
in `core/` charges is not re-derived for this entry.

**Recommendation:** keep trunk §6's order (the code as it is) and amend FR-004 and the
`contracts/core-cpp.md` comment to "status polls, then demand traffic within the remaining
budget, then the enrolment probe". Optionally pin the order with one scheduler case, as a
separate test-first task. The alternative — amending trunk §6 to the spec's order — is a change
to a protocol document and T3.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none. **Related:** #700,
`docs/trunk-link-layer.md` §6, spec FR-003/FR-004/FR-005, `contracts/core-cpp.md`
`run_superframe()`, the 2026-09-28 FR-005 entry, the 2026-12-20 #155 entry.
---

## 2026-12-22 — Maintainer rulings: the host validates a descriptor before admitting it (#1257), and a `PARAM_ENUM` must label an ENUM param (#1259)

**Context.** protocol-l3 §4 "Host admission rules" names two checks before a descriptor is admitted:
referential integrity (#160) and the read budget. It does not say the host runs the streaming
validator (`l3::validate_descriptor`, #154) on what it reads, and on `main` the engine did not. A
CRC-correct blob with a missing required record, a duplicate `param_id`, bad UTF-8 or an out-of-range
field was cached and the node marked `Discovered` (#1257). A `PARAM_ENUM` too short to decode passed
the referential pass unchecked, carrying a dangling `param_id` with it (#1266). Separately, §4.1 lists
`PARAM_ENUM` (0x21) as "for enum params", but neither check required the labelled `PARAM`'s `kind` to
be ENUM (#1259).

**Rulings.** Maintainer in the maintainer-directed Claude Code session, 2026-12-21, answering:
- **#1257:** "Release as ready (Recommended)". The option read: "Treat a failed validation like the
  #160 rejection: enter DescriptorRejected, report it once, and don't cache the descriptor."
- **#1259:** "Reject it (Recommended)". The option read: "Treat it like a dangling reference:
  DescriptorRejected."
- **Tests:** two existing tests whose premise the first ruling removes are converted to rejection
  tests, and the engine's now-unreachable fallbacks stay ("Convert to rejection tests (Recommended)").
  The tests tuned to the old fixture size are re-derived ("Yes, re-derive them (Recommended)").

**What follows in code.** The engine runs `l3::validate_descriptor` first and rejects a refused blob
as `AdmissionStatus::FailsValidation`. `admit_descriptor` returns `ParamEnumNotEnum` for a label on a
declared non-ENUM param. Both use #160's `DescriptorRejected` path unchanged.

**Proposed amendment (human-only edit, OPERATING-POLICY §2).** Append to protocol-l3 §4 "Host admission
rules", under **Referential integrity**:

> Before the referential-integrity pass, the host validates the descriptor as the streaming validator
> does (required records, record shapes and ranges, uniqueness, UTF-8) and rejects one that fails. A
> `PARAM_ENUM` must name a `PARAM` whose `kind` is ENUM; a label on a param of any other kind is
> rejected like a dangling reference.

**Claim label (CLAUDE.md rule 11).** The rulings are decisions. The behaviour is **demonstrated by**
`tests/unit/test_core_descriptor_admission.cpp`: the #1257 engine case covers four invalid blobs, each
REQUIREing the validator's refusal, and there are #1259 cases at both pass and engine level. The
converted cases in `test_core_channel.cpp` (FR-012) and `test_core_discovery.cpp` (no MODEL_ID) show
the two premises now reject. The claim that the missing-MODEL_ID and missing-SWITCHING fallbacks are
unreachable for a cached blob is **by construction**: both records are required, and only a blob the
validator accepts is cached.

**Ruling:** human, 2026-12-21, in the session. **Amends:** none (the `docs/protocol-l3.md` §4 edit
above is proposed, not made). **Supersedes:** none. **Related:** #1257, #1259, #1266, #160, #154,
#110 F7(4), `docs/protocol-l3.md` §4, §4.1.

---

## 2026-12-22 — A module advertising `desc_len = 0` is no longer admissible (#1257, applying the 2026-12-21 ruling)

**Context.** `core/core_engine.cpp`'s `on_identify()` carried a carve-out predating #1257: a module
advertising `desc_len = 0` had its cache entry marked complete and attached on the IDENTIFY answer
itself, with no READ_DESC and so no `l3::validate_descriptor`. The carve-out's comment read
"protocol-l3 §4 does not require any record", which is not what §4.1 says: ten record types are
`required: true` in `protocol/omgp-protocol.yaml`, and `l3::validate_descriptor` over zero bytes
returns `MissingRequired`. The red-team and review passes on PR #1327 both found it.

**What was decided, and by what.** Not a new ruling: the maintainer ruling of 2026-12-21 reads "the
engine runs `l3::validate_descriptor` on **every** descriptor before admitting it", and an empty blob
is a descriptor. Applying the existing ruling, rather than carving an exception out of it, is the
safe default CLAUDE.md's working agreements ask for. `on_desc_chunk()`'s admission tail became
`CoreEngine::finish_descriptor()`, the only site that sets `DescriptorCacheEntry::complete`; both
completion paths call it, so a `desc_len = 0` module is now rejected `FailsValidation` like any other
blob missing required records.

**Consequence a human may want to rule on.** A module that serves no descriptor at all is now
*never* usable: it reaches `DescriptorRejected`, draws no further trunk traffic, and only a
re-attach clears it. If a conforming module is ever meant to be admissible with an empty descriptor,
that is a protocol-l3 §4.1 change (the required set), not a host-side exception — raise it as an
issue. **Recommended answer:** keep the rejection. §4.1's required set is what the host's channel,
param and switching logic reads; a module carrying none of it has nothing the host can drive.

**Claim label (CLAUDE.md rule 11).** "The validator runs on every descriptor" is **by construction
from this repo's current contents** — one `complete = true` site, which validates first — a control,
not a language guarantee. The behaviour is **demonstrated by** the named test
`tests/unit/test_core_descriptor_admission.cpp` "#1257: a module advertising desc_len 0 is rejected
FailsValidation …", and by the converted SECTION "an empty descriptor is rejected on arrival, never
cached (#1257)" in `tests/unit/test_core_discovery.cpp`; both fail without the fix.
`tests/scenarios/f7-descriptor-invalid.yaml` states the same outcome at rig level and is lint-only
until F4's runner exists — **not evidence**.

**Ruling:** none needed (application of the 2026-12-21 ruling); the consequence above is flagged for
a human. **Amends:** none. **Supersedes:** none — it narrows the claim in the entry above, which is
now true as written. **Related:** #1257, #1266, #160, `docs/protocol-l3.md` §4, §4.1,
`protocol/omgp-protocol.yaml` tlv_types.

## 2026-12-22 — Maintainer rulings on the f3-core backlog (#1112–#1116, #1322, #1341, #1343, #1348)

Answered by the maintainer in session on 2026-12-22, one question at a time, each against a
recommended option. Pending fields of the entries named below are filled in place and point here.
Each item names the issue that carries the work. Claim label (CLAUDE.md rule 11): the "already
fixed" readings in item 1 are from the enrichment of #1114, read from the code at `4de685e`; they
are not demonstrated by a run recorded here.

1. **#1065, #1068 — ratified as built.** Liveness events gate on `Discovered`; the cascade's restore
   leaves the module's own `consecutive_failures` alone. Record-only.
2. **#1071 — which bridged `ERROR` codes prove a module alive.** Only codes that show the module
   parsed the request: `ERR_BAD_PAYLOAD`, `ERR_UNKNOWN_OPCODE`, `ERR_NOT_PERMITTED`. `ERR_INTERNAL`,
   and any code the YAML does not define, are neutral (no evidence either way). `ERR_BUSY` and
   `ERR_UNKNOWN_TARGET` keep their existing treatment.
3. **#1074 — a bridged silence is charged to exactly one party**: the module when the bridge's own
   answers bracket it, otherwise the backplane, never both.
4. **#1067 — demand for a module that is, or is behind a backplane that is, SUSPECT/OFFLINE is held
   and rotated past**, as FR-028 demotion rotates past: never dropped, served after
   `NodeRecovered`, and a ring whose every target is unreachable still terminates in one pass.
5. **#1112, gap 3 — option (a):** channel switches stay drained ahead of the three rings and the
   FR-020 floor; the worst-case event delay is measured and pinned.
6. **#1113 — released as written.** #1048's question is split out as #1348.
7. **#1116 R1 — ratify the fan-out:** a backplane's `event_pending` is a summary over the modules it
   bridges for, with no per-slot attribution in v1. The `protocol-l3` §3.3 sentence is
   maintainer-authored.
8. **#1116 R2 — FR-026 keeps N = 256.** An honest queue deeper than `remaining_count`'s `u8`
   saturation is faulted and released after the hold; accepted and to be documented at FR-026.
9. **#1116 R3 — FR-026's hold is keyed to (backplane, slot)**, so a slot flap cannot shed it. A
   different module placed in the held slot inherits the remainder of the hold (accepted). #1347.
10. **#1115 A (#996) — option (a):** `LifecycleEvent` gains a fixed-size `failed_scope` field.
11. **#1115 B (#999) and C (#992) — option (a) for both:** `ERROR` carries bit0 and bit1; a
    request-opcode response with the error flag set is MALFORMED (failure, no code, payload not
    interpreted). Both are `docs/protocol-l3.md` §3.1 amendments by the maintainer; no C++ change.
12. **#1115 D (#1062) — option (a):** a queued parameter report carries the enrolment generation; a
    report whose node id was re-assigned is suppressed and counted, never silently dropped.
13. **#1115 E (#975) — no ruling owed;** scope decision: the responding-`node_id` check covers
    GET/SET answers, `IDENTIFY` and `BP_SLOT_MAP` in one story.
14. **#1322 — demotion on a windowed count** (N overruns within the last M superframes). The
    maintainer authorises rewriting the case "FR-028: the overrun counter is CONSECUTIVE — an
    intermittent overrun never demotes" to the windowed rule, and amending `research.md` R-11's
    mechanism clause to match its rationale clause.
15. **#1348 (§8a) — reserve headroom:** one lifecycle ring stays, but module events cannot fill the
    last slots, which are reserved for health and presence notices.
16. **#1341 — admit unknown MODULE_TYPE and PARAM.kind codes** (rule 7); the `protocol-l3`
    §4.1/§4.2 wording is maintainer-authored. **#1343 — reject per cache entry.** **#1331 — carry
    the validator's report in `NodeDescriptorRejected`.**

**Ruling:** human, 2026-12-22 (this entry is the record). **Amends:** none by itself; each item's
amendments ride with the PR that implements it. **Supersedes:** none. **Related:** #1112, #1113,
#1114, #1115, #1116, #1322, #1331, #1341, #1343, #1347, #1348.

---

## 2026-12-22 — #1343 CONFIRMED: `reject_descriptor()`'s sweep keys on a triple the forging module chooses, so a co-keyed module can deny an honest one

**Context.** #1343 asked whether cross-node rejection poisoning via a forged descriptor cache key is
real. It is. The key and the residual this entry closes are **not restated here**: the
2026-09-28 entry *"T017-T023 (#688): spec FR-008 keys the descriptor cache on a field `IDENTIFY`
does not carry"* is where `(module_type, desc_len, desc_crc)` was adopted (its option (a)), where
the fields' provenance is established, and where the residual is already named — *"the residual
risk is the CRC's, which is the same CRC `IDENTIFY` already asks the host to trust for the read's
own integrity"*. That entry stands unedited; what follows is the consequence it left unquantified.

What #1343 adds is the *blast radius*. `core/core_engine.cpp`'s `reject_descriptor()` moves *every*
node in `ReadingDescriptor` whose key matches the entry's to `DescriptorRejected`, so a CRC hit is
not merely a false cache hit for the node that caused it — it is a verdict about one module's bytes
delivered to a second, honest module (and `IDENTIFY`'s answer, protocol-l3 §3.1, is authored by the
module: `docs/THREAT-MODEL.md` §3). The 2026-09-28 entry weighed the CRC residual as an *accident*
between two honest descriptors; mounted deliberately it is cheap. The only thing in front of the
path is the content-CRC comparison in `on_desc_chunk()`:
`l3::descriptor_crc(entry->blob, entry->len) != entry->desc_crc` discards the entry before
`finish_descriptor()` can reject it, and that is a 16-bit check over bytes the forging module picks
itself. An exhaustive search over three PARAM `name` bytes — 94³ = 830 584 candidates, and neither
`l3::validate_descriptor()` nor `admit_descriptor()` constrains a name beyond UTF-8 — finds a
collision in milliseconds, after which the comparison passes and the honest module is denied.

**The question for a human.** What is the correct scope of a descriptor rejection when the cache
key is attacker-chosen? Candidate answers:

- **(a) Per-node reassembly.** Give each node in `ReadingDescriptor` its own buffer and share by key
  only once an entry is complete and admitted. Closes the whole class — a module can then only harm
  itself — but costs RAM on the ESP32-S3 target (`DescriptorCacheEntry::blob` is
  `LIMIT_max_descriptor_bytes` = 2048 bytes per entry), which is why the buffer is shared at all.
- **(b) Reject only the node that completed the read.** Cheap, but it does not close the class: in
  the rig below the honest module supplied chunk 0 of the refused splice and would still be left
  reading a buffer another module wrote into, and a forging module can arrange to be the waiter
  rather than the claimant.
- **(c) Accept the denial as a documented residual risk** in `docs/THREAT-MODEL.md`, alongside #110
  F3's already-accepted descriptor inheritance.

**Recommended answer: (a).** The 2026-12-21 ruling on #160 made `DescriptorRejected` terminal until
re-attach, so this is a permanent denial of service against an honest module, mounted by any module
that can be plugged into a second backplane. (b) narrows the blast radius without closing it and
would leave the next red-team pass re-finding the same class; (c) accepts a denial qualitatively
worse than F3's inheritance, because inheritance at least leaves the honest module working. Note
that the "reject per entry" shape #1343's own hypothesis assumed does **not** close this variant:
here the forger and the honest module are readers of *the same* entry.

**Why nothing was changed here.** #1343 is a confirm-or-refute task; (a) changes the core's memory
model on the embedded path (CLAUDE.md rule 5) and is a maintainer's call, not a safe default an
agent may pick. A follow-up issue is proposed on PR #1359 for whichever answer is ruled.

**Claim label (CLAUDE.md rule 11).** The denial is **demonstrated by the named test**
`tests/unit/test_core_descriptor_admission.cpp` "#1343 CONFIRMED: a co-keyed module serving refused
bytes whose CRC-16 EQUALS the honest descriptor's …": the honest node ends `DescriptorRejected`
with `rejected_status == DanglingParamScope`, is never reported `NodeDiscovered`, and `set_param()`
on it fails. That the *non*-colliding rig is safe is **demonstrated by** the sibling case "#1343: a
co-keyed module serving refused same-length bytes whose CRC-16 DIFFERS …"; the two cases differ
only in whether the forged bytes' CRC-16 equals the advertised one, so the comparison is shown to
be the pivot — a **control on the current contents of the repo**, not a guarantee.
**ASSUMED, not demonstrated:** that the denial is equally reachable in the other identification
order and with the collision placed in chunk 0 — nothing in `reject_descriptor()` distinguishes
them, but only one row was built.

**Ruling:** partial — the maintainer's 2026-12-22 entry above (item 16) rules "**#1343 — reject per
cache entry**". That narrows `reject_descriptor()`'s sweep from the
`(module_type, desc_len, desc_crc)` key to the entry, which closes the poisoning of a co-keyed node
reading some *other* entry; it does **not** close the variant recorded here, because the forger and
the honest module are readers of *the same* entry (that is what the `ERR_BUSY` stall arranges). The
question above — (a) per-node reassembly versus (b)/(c) — therefore stays open for the colliding
case, and the CONFIRMED test named above is the characterisation to invert when it is answered.
**Amends:** none. **Supersedes:** none; it answers as CONFIRMED the residual the 2026-12-21 #160
entry left assumed, and quantifies — without editing — the CRC residual the 2026-09-28
`T017-T023 (#688)` FR-008 cache-key entry recorded when it adopted this key.
**Related:** the 2026-09-28 entry *"T017-T023 (#688): spec FR-008 keys the descriptor cache on a
field `IDENTIFY` does not carry"* (#688, the key's origin — read it first), #1343, #1327, #160,
#110 F3, `docs/THREAT-MODEL.md` §3, §5, `docs/protocol-l3.md` §3.1 (the IDENTIFY response layout),
§4, §4.1 (PARAM).

---

## 2026-12-26 — Model tiers: agent-dispatch's `implement` loop moves to claude-opus-5-6

**Ruling:** the `implement` job of `.github/workflows/agent-dispatch.yml` — and only that loop —
runs `claude-opus-5-6`, in both its `agent` step and its retry twin `agent_retry`. The other nine
Claude loops stay on `claude-opus-5`. Authorised by the maintainer in session, 2026-12-26: "Also
update to opus 5.6 for dev agents". "Dev agents" is read as the `implement` loop, the loop the
2026-12-20 ruling singled out; that reading is the session's, not the maintainer's words.

**Demonstrated by `test_every_agent_loop_runs_on_opus`:** red with the new expectation against the
old workflow, green after the two `--model` lines. It compares every Claude step's exact id, so it
also fails if only one of the two steps moves.

**Assumed, not demonstrated** (CLAUDE.md rule 11): that `claude-opus-5-6` is available to the
`CLAUDE_CODE_OAUTH_TOKEN` subscription. **Falsified by** the first `agent-dispatch` run after merge
that picks an issue: its `modelUsage` must show `claude-opus-5-6`. If it does not, revert the two
lines and the table entry.

**Amends:** the 2026-12-20 "Model tiers: agent-dispatch's `implement` loop moves to
claude-opus-5-5" entry — the model id only. **Supersedes:** none.
**Related:** #1098, #1101, `docs/GOVERNANCE.md` §1/§3.

---

## 2026-12-26 — review-followups files only `[HIGH]` follow-ups (#1489)

**Context:** between 2026-12-12 and 2026-12-26 the repo gained 394 issues, 365 of them opened by
`github-actions[bot]`. The maintainer had the unplanned ones closed on 2026-12-26 ("Clean up
backlog") and approved this fix the same day ("Yes", to building #1489).

**Ruling:** `review-followups.yml` files a follow-up as a `task` issue only when it is tagged
`[HIGH]`. `[MEDIUM]`, `[LOW]` and untagged bullets are not filed; they stay in the verdict comment
on the PR. The separate summary comment #1489 proposed is not built, because the verdict comment
already lists every bullet with its severity.

**Demonstrated by** `tests/workflows/review_followups_harness.js` (red before the workflow edit).
**Accepted cost:** a real defect tagged below `[HIGH]`, or not tagged, no longer gets a ticket; a
person has to read it on the PR. That includes a finding the round budget moved out of blocking.
A `[HIGH]` or `[CRITICAL]` tag misplaced in the title still counts as `[HIGH]`.
**Not changed here:** the reviewer prompts in `claude-review.yml` and `red-team.yml` still say that
`[MEDIUM]` and untagged bullets are filed. #1489 puts prompt changes out of scope; #1509 tracks them.

**Amends:** the 2026-09-12 "#134 guardrail 2 was never implemented" entry — its MEDIUM+ threshold
and its untagged-counts-as-MEDIUM judgement. **Supersedes:** none.
**Related:** #134, #951, #1489, `docs/GOVERNANCE.md` §4.

---

## 2026-12-23 — Maintainer rulings on the review follow-ups (#1111, #1362–#1364, #1369, #1390, #1407, #1425, #1426, #1448)

Answered by the maintainer in session on 2026-12-23, one question at a time, each against a
recommended option, after the backlog clean-up of the same day. Each item names the issue that
carries the work. Claim label (CLAUDE.md rule 11): the facts each question rested on are as
the named issue states them; none is demonstrated by a run recorded here.

1. **#1425 — correct as built.** A module that answers `ERR_INTERNAL` to every module-addressed
   request is reported `NodeOffline` when the SUSPECT dwell expires. Under the 2026-12-22 ruling,
   item 2, `ERR_INTERNAL` is neutral: it neither advances nor clears a trunk §7 run, and it does
   not stop the time-based dwell. A module that only ever reports an internal fault is not
   usable, and OFFLINE is the report the application needs. Record-only.
2. **#1390 — the ruling wins over `docs/trunk-link-layer.md` §8's "Unforwardable module message"
   bullet.** `ERR_INTERNAL` stays neutral with no carve-out, even though in that one case the
   module did answer. The trunk document is amended by the maintainer to say that this
   `ERR_INTERNAL` carries no liveness evidence (a protected document; agents propose, the
   maintainer applies).
3. **#1407 — SC-002 gains an exception for a queued channel-switch burst.** The ratified
   switch-ring order (2026-12-22 ruling, item 5: #1112 gap 3, option (a)) can delay an event's
   first delivery past SC-002's bound. `specs/003-host-core-engine/spec.md` SC-002 says so, and
   names #1112 as the place the worst case is measured.
4. **#1369 — `docs/protocol-l3.md` §4.1 gets the unlisted-value wording too.** The 2026-12-22
   ruling, item 16, named §4.1 and §4.2; only §4.2 was amended. The `MODULE_TYPE` and
   `PARAM.kind` rows are amended by the maintainer to match.
5. **#1362 — the answer given rests on a false premise, so #1362 stays open.** The maintainer
   answered "covered by #1361's per-entry fix": once rejection is per entry, a module that picks
   refused bytes whose CRC-16 equals an honest module's descriptor can reject only its own entry.
   That is not so for this variant. The 2026-12-22 "#1343 CONFIRMED" entry and the test it names
   show the forger and the honest module reading the SAME entry, so a per-entry rejection still
   reaches the honest one. #1361 still closes the other case (a co-keyed node reading a different
   entry). How to close this one is not ruled: that entry's options (a), (b) and (c) stay PENDING.
6. **#1363 — P for #1127 is (b), a floor of 3.** At least three round-robin status polls are
   admitted per superframe above the per-superframe capacity, more when the budget allows.
   Rejected: (a), seeding the estimate from a status poll's size, and (c), a fixed P per bit
   rate in the protocol YAML.
7. **#1111 — an agent diagnoses why `risk-score` fails at startup and opens a fix PR.** The fix
   touches a workflow, so the maintainer reviews and merges it.
8. **#1426 and the attest-mode overrun — cap attest mode.** A diff that changes only tests of a
   mutation-scope directory runs, in attest mode, only the changed test binaries as its oracle,
   so it fits `deep_verify_timeout_minutes`. Rejected: raising the timeout, and splitting the
   slow binaries alone. This amends how the 2026-09-14 "Option A — attest, never" ruling (#146)
   is carried out, not what it decides: attest mode still reports and still never gates.
9. **#1448 — raise `main`'s `UNIT_TEST_FLOOR` now** to what `main` executes. PRs keep
   ratcheting it as they do today; no automatic ratchet check.
10. **#1364 — protect `specs/**/spec.md` and `specs/**/contracts/` as T3.** Both get a
    CODEOWNERS entry and a `risk-score` T3 path rule.

**Ruling:** human, 2026-12-23 (this entry is the record), except item 5, which is PENDING.
**Amends:** the 2026-09-14 "Option A — attest, never" ruling (#146), in how it is carried out
(item 8); SC-002 in `specs/003-host-core-engine/spec.md` (item 3). **Supersedes:** none; in
particular the 2026-12-22 "#1343 CONFIRMED" entry's partial ruling stands. **Related:** #1112,
#1127, #1343, #1361, and the 2026-12-22 "Maintainer rulings on the f3-core backlog" entry.
**Since then:** #1111 was fixed on 2026-12-26 by a repository Actions policy, not by a PR (item 7).

---

## 2026-12-23 — #1355 criterion 3 names `get_param()`; only `set_param()` captures the generation

**Context:** #1355's acceptance criterion 3 reads "`set_param()`/`get_param()` record the target's
current generation on the queued item". The implementation captures it in `set_param()` only
(`core/core_engine.cpp:3250`); `get_param()` leaves `ParamOpItem::enrol_generation` at 0, and
`core/core_types.hpp:643` documents the field "Set only". The Get arm was written first and then
removed in `1474815`: nothing reads it, because a Get's outcome is a `ParamResult` naming a
`ParamRequestId`, not a node (`report_param_dropped()` branches on `Kind::Get` into
`pending_param_results_` before any `LifecycleEvent` is built, `core/core_engine.cpp:2795`), and
the diff-scoped mutation gate flagged the write as untested dead code — no mutant of it could be
killed, because no observable behaviour depends on it. The issue's own Get-arm criterion agrees:
a Get result is delivered under its request id and is never suppressed. So criterion 3 is, as
worded, literally unmet, by one clause, and the deviation is deliberate. Raised by review on
PR #1455 at `e74053d` as a BLOCKING [LOW]; the reviewer explicitly did not ask for the dead write
back. The 2026-12-22 ruling this story implements (item 12, `#1115 D (#1062)`) says only "a queued
parameter report carries the enrolment generation" — it does not name either call site, so the
ruling does not decide this.
**Recommendation:** accept the deviation and read criterion 3's Get clause as satisfied by the Get
arm's own criterion — pinned today by `tests/unit/test_core_params.cpp`, "#1355: a Get result is
never suppressed — it names a request id, not a node — and its id is released". Do NOT restore a
write nothing reads: by CLAUDE.md rule 5 it costs a byte of the 128-entry parameter ring for no
behaviour, and by rule 8 it is code no test can pin. If a future story gives a Get outcome a
node-named report, the capture belongs in that story, with the test that reads it.
**Ruling:** pending — human, with PR #1455. (Amend criterion 3's wording, or rule the capture back
in and name the test that would observe it.)
**Amends:** none. **Supersedes:** none — it records a divergence from an issue's acceptance
criteria, not from a ruling. **Related:** #1355, #1062, #1115, the 2026-12-22 f3-core rulings
item 12, `specs/003-host-core-engine/data-model.md` §6.

---

## 2026-12-26 — #1426: a slow test binary is mutated in shards; an attestation has a time budget

**Context:** Mull runs each unmutated test binary once under `tools/mutate.cfg`'s `timeout_ms`
(20 s, T3). `test_core_events`, `test_core_lifecycle` and `test_core_scheduler` outgrew that on CI,
so `deep-verify-mutate` went red on PRs #1374 and #1482 for want of a report. On #1371, a test-only
diff, the attestation ran until the job's 45-minute limit cancelled it.

**What was built:** `tools/mutate.sh` runs a binary measured above an eighth of `timeout_ms` as
several Catch2 shards, in declaration order, each with its own warmup and report. `timeout_ms` is
unchanged. Item 8 of the 2026-12-23 "Maintainer rulings on the review follow-ups" entry is
implemented: an attestation runs only the changed test binaries.

**Two things the ruling did not decide.** (1) The shards also apply to a GATING run. Item 8 rejected
splitting the slow binaries as the only fix and decided attest mode alone, but #1374 and #1482 are
gating runs. A gating run executes every shard of a binary before it may stop. (2) An attestation
has 20 minutes (`OMGP_MUTATE_ATTEST_BUDGET_S`): no shard starts after that, one still running is
ended, and the run prints what it did not run and which directories it did not attest. An
attestation never gates on a finding, so running out of time leaves its trend figures incomplete and
the check green. It cannot turn a gating run green, because a gating run does not read the budget
(**by construction**). On #1371 the third of ten shards alone ran for 34 minutes until the job was
cancelled, so attesting `core/` whole will usually be partial.

**Claim labels:** shards cover every case, stop at one per case and fail when one cannot run:
**demonstrated by** the `test_mutate_*shard*` cases in `tools/refimpl/test_tooling.py`, with the
runner shimmed. That the three binaries fit on CI is **not demonstrated** until #1374 and #1482 run.

**Ruling:** PENDING for both: shards on the gating path, and the time budget. **Amends:** none.
**Supersedes:** none. **Related:** #1426, #146, #1371, #1374, #1482.

---

## 2026-12-23 — #1127: how host-core derives trunk §6's P, and four readings the round-robin needed

**Context:** #1127 implements trunk §6's second status-poll regime (ruled 2026-12-20, the "#155 …
trunk §6's poll regime is ruled" entry; spec 003 FR-002/FR-028/SC-003/SC-007 amended 2026-12-22 by
PR #1360). The ruling and the amendment fix the behaviour; they do not say how P is computed, and
#1127's enrichment comment asked for that to be ruled ((a) a status-poll-shaped figure, (b) a
floor of 3, (c) a fixed P per rate). The maintainer released the issue on 2026-12-22 with "both
blockers … cleared", and the issue body's Out-of-scope section allows a poll-specific figure "scoped
to the poll-capacity calculation". The agent took (a) as the safe default. It is recorded here so
the reading is visible and can be overruled. *Claim labels (CLAUDE.md rule 11):* each item says
whether it is by construction or demonstrated, and by which test.

1. **P derivation — (a), nominal, at the rate in use.** `status_poll_capacity()` in
   `core/core_engine.cpp` computes trunk §6's own construction from generated symbols. A status poll
   is an unstuffed GET_STATUS request frame, plus `T_turn_max`, plus the unstuffed response frame
   (PAYLOAD_INFO `resp_max`), plus `T_gap`. A probe is an unstuffed PING frame, plus `T_resp`, plus
   `T_gap`. P is the largest count with P polls and the probe ≤ `T_poll`. At `TRUNK_bit_rate` this
   gives 480 µs, 380 µs and P = 3, *demonstrated* by `#1127/trunk §6: this suite's P oracle
   reproduces the document's own figures` against a test-side oracle (`tests/support/
   trunk6_capacity.hpp`). It is a NOMINAL figure, not FR-027's measurement: a P that moved with each
   measured answer would make ⌈N / P⌉ a property of the traffic rather than of the scheduler.
   FR-027's measured budget still governs demand traffic. The conservative seed in
   `cost_estimate()` is untouched, as #1127 required. **Not covered:** a BP_SLOT_MAP answer longer
   than GET_STATUS's 7-byte payload (a backplane of more than 24 slots) costs more than the figure,
   so that superframe runs past the nominal mandatory time.
2. **P is never below one.** At `TRUNK_bit_rate_fallback` the count is zero (§6: "a single status
   poll already exceeds T_poll"). A superframe still carries one poll; otherwise no backplane is
   polled at that rate. *Demonstrated* by the fallback-rate `[rotation]` case.
3. **The fair-share floor scales with the rate.** `fair_share_us()` now divides by
   min(enrolled, P) + 1, as #1127 asked. That alone still demotes every backplane at the fallback
   rate (measured: 2470 / 2570 µs against a 1000 µs quotient), which #1127's rate-sensitivity
   criterion forbids. So `kMinFairShareUs` (450, calibrated at the reference rate) is scaled by
   byte_time(rate in use) / byte_time(`TRUNK_bit_rate`), giving 3870 µs at the fallback rate. This
   answers the 2026-10-08 entry's open "should the share scale with the wire rate". At the reference
   rate the floor no longer binds at any enrolment (the quotient bottoms out at 500 µs), *by
   construction* while P = 3 there. The demotion algorithm itself (counter, threshold, #1322) is
   untouched.
4. **A SUSPECT backplane due for its trunk §7 poll takes a slot in that superframe.** #1127's
   criterion says that, with N = 4 and one SUSPECT, "the three healthy backplanes are each polled
   every superframe". Its regime-2 criterion and FR-002 as amended say "at most P per superframe".
   Both cannot hold in the one superframe in ten where the SUSPECT poll is due, because that would
   be four polls. The cap wins, since it is the ruled §6 rule. In that superframe one healthy
   backplane slips one superframe, still inside its ⌈N / P⌉ window. In the other nine the SUSPECT
   backplane takes no slot. *Demonstrated* by `#1127/trunk §7: a SUSPECT backplane takes a rotation
   slot only in a superframe it is actually polled in`.
5. **GET_STATUS / BP_SLOT_MAP alternate per backplane, seeded from parity.** A backplane's first
   poll takes the superframe's parity, as before. Every later poll is the other opcode. A rig polled
   every superframe therefore issues the same opcodes in the same superframes as before. A SUSPECT
   backplane, previously polled on one parity for ever (10 superframes apart), now alternates.
   *Demonstrated* at N = 4, 6, 15 by the alternation `[rotation]` case.

**Recommendation:** ratify 1–5 as built, and record the P derivation in `specs/003-host-core-
engine/data-model.md` §9 and `research.md` R-11 (Spec Kit artefacts, so a human's edit). If (b) or
(c) is preferred instead, only `status_poll_capacity()` changes; the rotation does not.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none; item 3 answers the
2026-10-08 fair-share entry's rate question without editing it. **Related:** #1127, #1360, #110
F2(b)/F2(c), #1322, the 2026-12-20 #155 entry, the 2026-10-08 fair-share entries,
`docs/trunk-link-layer.md` §6, §7, spec FR-002, FR-027, FR-028.

---

## 2026-12-23 — #1127: the round-robin regime has landed, so two implementation-status notes now read backwards

**Context:** the red-team pass on PR #1482 (at `cdff468`) found that `docs/trunk-link-layer.md` §6's
*Implementation status* paragraph still says host-core "implements the first regime only … the
round-robin regime is document text the engine does not yet implement". At this head that is false:
`core/core_engine.cpp`'s `status_poll_capacity()` and the Poll phase of `issue_next()` implement the
second regime. The same stale fact appears twice more: `docs/THREAT-MODEL.md` §6 lists "the
round-robin status-poll regime of trunk §6 (§4.4) — #1127" among controls "not yet implemented", and
the 2026-12-20 #155 entry above ends "Host-core implements the first regime only; the rotation is
tracked in #1127 and is a recorded divergence until it lands". The divergence rule 11 recorded has
not disappeared — it has **inverted**: the documents now understate the engine instead of overstating
it.

**Why this entry and not an edit.** `docs/OPERATING-POLICY.md` §2 forbids an agent editing the
specification, `protocol-l3.md` or `trunk-link-layer.md` "ever — these are human-ruling artefacts;
propose changes via issue", and every commit that has ever touched `trunk-link-layer.md` or
`THREAT-MODEL.md` is the maintainer's (`git log --format='%an' -- docs/THREAT-MODEL.md` → one
commit, `Craig`). So the agent changed neither file and recorded the inversion here, where appending
is permitted. **No issue carries this proposal**: `gh issue create` is denied in both this branch's
sandboxes (attempted again in the review-fix pass at `b8de859`), so the verbatim replacement text
below, plus PR #1482's description, is the whole of the proposal — the wording "proposed the edits as
an issue" that stood here until the review-fix pass overstated that and is corrected, on this branch,
before it ever reached `main`. This entry supersedes the 2026-12-20 #155 entry's
"implements the first regime only" sentence as a statement of fact about the repository; it rules
nothing and amends no document.

**Proposed replacement for the last sentence of `docs/trunk-link-layer.md` §6** (a human's edit):

> *Implementation status (CLAUDE.md rule 11):* host-core implements both regimes — at N ≤ P it
> polls every enrolled backplane every superframe, above P the status polls rotate, P per
> superframe, from a cursor that persists across superframes (#1127). The ⌈N / P⌉ window is
> *demonstrated* at N = 4, 5, 8 and 15, at every window offset, by the `[rotation]` cases in
> `tests/unit/test_core_scheduler.cpp`; it is not proved for every N, nor for every interleaving of
> SUSPECT and `ERR_BUSY` back-off states. P itself is a nominal figure derived from this section's
> own construction at the rate in use, not FR-027's measurement (2026-12-23 entry, item 1), and the
> staleness bound assumes superframes do not overrun T_poll — which is assumed, not enforced, and
> which a `BP_SLOT_MAP` answer from a backplane of more than 24 slots exceeds (same entry, item 1,
> "Not covered").

**Proposed edit to `docs/THREAT-MODEL.md` §6** (a human's edit): drop the bullet "the round-robin
status-poll regime of trunk §6 (§4.4) — #1127;" — the regime is code at `cdff468`, so §4.4's
"Bounded, not removed: trunk §6" is now a control the engine enforces, with the bound as stated
above. The other four bullets are unaffected: #157, #158, #160, #161 and every backplane-side rule
are still document text only.

**Claim labels (CLAUDE.md rule 11).** That the engine implements the second regime is *demonstrated*
by the `[rotation]` cases named above, which fail against `7cb2f0d` and pass at this head. That the
two document sentences are false at this head follows by inspection of those two files at `cdff468` —
a fact about the repository's current contents, not a property. Nothing in this entry changes any
behaviour, test, threshold or bound.

**Ruling:** pending — human (the two document edits). **Amends:** none. **Supersedes:** the
2026-12-20 #155 entry's "Host-core implements the first regime only … a recorded divergence until it
lands" sentence, as a fact; that entry's §6 ruling itself stands unchanged. **Related:** #1127,
PR #1482, #155, #156, #110 F2(b), `docs/trunk-link-layer.md` §6, `docs/THREAT-MODEL.md` §6,
`docs/OPERATING-POLICY.md` §2.

---

## 2026-12-23 — #1127: trunk §6's staleness bound counts only the superframes a backplane is DUE in

**Context:** the red-team pass on PR #1482 (at `b8de859`) measured that above P a backplane which
trunk §7 leaves *not due* — inside an `ERR_BUSY` back-off, or a SUSPECT backplane between its §7
polls — takes no rotation slot and the cursor moves past it, so once it is due again it waits for its
turn in the ring. Its status staleness is therefore *(the hold) + (up to ⌈N / P⌉ superframes)*, where
§6's "Above P" bullet states the bound as "⌈N / P⌉ × T_poll — 10 ms for the 15-address maximum",
with no exception for a backplane §7 is holding. At N = 15 the composed figure reaches 10 superframes
(20 ms) against the document's 10 ms.

**What is pre-existing and what this feature added.** Labelled per CLAUDE.md rule 11.

- *Pre-existing, by construction from code this PR does not touch:* read unconditionally, §6's bound
  is already false on `main`, at **every** N including N ≤ P where the rotation changes nothing.
  `link/link_types.hpp:58` sets `kSuspectPollPeriod_us = 10 × T_poll`, and `health_.poll_due()`
  (`link/health.cpp`, unchanged by #1127) is what makes a backplane due, so a SUSPECT backplane's
  status is 10 superframes stale at N = 3, where §6's bound is 1 superframe. `ERR_BUSY`'s base
  back-off (§7, `TRUNK_busy_backoff_base_ms = 20`) is likewise 10 superframes. The suite asserts this
  cadence directly (`#1127/trunk §7: a SUSPECT backplane takes a rotation slot only in a superframe
  it is actually polled in` requires consecutive polls ≥ `kSuspectPollPeriod_us` apart).
- *Added by #1127, by construction from the Poll phase of `issue_next()`:* above P the wait after the
  hold ends is up to ⌈N / P⌉ superframes instead of the 1 superframe the poll-every-backplane regime
  took — up to 4 extra superframes (8 ms) at N = 15, and none at N ≤ P. The bound on that tail is
  *demonstrated* at N = 4 by `#1127/trunk §7: a backplane inside its ERR_BUSY back-off consumes no
  rotation slot …` and at the 15-address maximum by `#1127/trunk §6+§7: at the 15-backplane maximum
  the hold a trunk §7 back-off puts on one backplane adds at most one ceil(N/P) window to ITS OWN
  staleness …`, added in the review-fix pass at `b8de859` precisely because no case combined the
  maximum N with a held backplane.

**Why the engine was not changed instead.** Removing the tail means letting a backplane that has just
become due jump a backplane whose turn it is — a staleness-ordered scheduler, not the "round-robin,
P per superframe" §6 describes and the 2026-12-20 ruling fixed. The one-line alternative (leave the
cursor on the not-due address rather than advancing past it) *starves the rest of the ring*: a
backplane held for ever would pin the rotation's start point, and the same P addresses after it would
take every slot. So the engine keeps the ruled regime, and it is the document sentence that needs the
exception. No code, test, threshold or bound is changed by this entry.

**Proposed amendment to the second bullet of `docs/trunk-link-layer.md` §6** (a human's edit; agents
may not edit that file — `docs/OPERATING-POLICY.md` §2):

> - **Above P**, status polls are issued round-robin, P per superframe, and every enrolled backplane
>   that is due is polled at least once every ⌈N / P⌉ superframes. The **staleness bound** on a
>   backplane's status and `event_pending` count is ⌈N / P⌉ × T_poll — 10 ms for the 15-address
>   maximum at the reference rate — measured from the superframe in which the backplane is next due.
>   A backplane §7 is holding (inside an `ERR_BUSY` back-off, or SUSPECT between its §7 polls) is not
>   due, takes no slot, and its status may be as stale as that hold plus one ⌈N / P⌉ window; §7's
>   cadences, not this bound, govern how often it is polled.

**Recommendation:** ratify the amendment as worded, or rule that §6's bound is to be read as applying
to due backplanes only (same effect, no document edit). Either way the engine stands as built. If
instead the composed figure is to be bounded at ⌈N / P⌉ outright, that is a new scheduling rule, not
a bug fix, and needs its own issue — the rotation would have to be re-derived around staleness order.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** none; it is the exception the
2026-12-20 #155 entry's §6 ruling left unstated, and it does not disturb the 2026-12-23 entries
above. **Related:** #1127, PR #1482 (red-team finding 2 at `b8de859`), #155, #157 (`ERR_BUSY`
back-off), #110 F2(b), `docs/trunk-link-layer.md` §6, §7, spec FR-002, SC-003.

---

## 2026-12-26 — #1127: §6's staleness bound names *status*, which §6's own alternation refreshes at half the poll rate

**Context:** the red-team pass on PR #1482 (at `6e2cbab`) measured that above P a backplane's
**status and `event_pending`** refresh every **2 × ⌈N / P⌉ superframes** — 20 ms at N = 15 — on a
fully healthy rig with no trunk §7 hold of any kind, where `docs/trunk-link-layer.md` §6's second
bullet states "the **staleness bound** on a backplane's status and `event_pending` count is
⌈N / P⌉ × T_poll — 10 ms for the 15-address maximum at the reference rate". The factor is **two**,
and it is not the §7 composition the 2026-12-23 entry above records: it is present with every
backplane due in every superframe.

**Why.** §6 step 1 defines a status poll as "GET_STATUS or BP_SLOT_MAP **alternating**", and the
status block §6's bound names travels only in the GET_STATUS response
(`protocol/omgp-protocol.yaml`, `PAYLOAD_INFO`: the `GET_STATUS` response carries `state`,
`fault_code`, `uptime_s` and `event_pending`; `BP_SLOT_MAP`'s response is `slot_count` + `bitmaps`
and carries no status block at all). So a backplane's status arrives on every *second* poll of its
own, whatever the regime, and the POLL period §6's first clause bounds at ⌈N / P⌉ superframes is
half the STATUS period its second clause bounds at ⌈N / P⌉ × T_poll. **The two clauses of that
bullet are jointly unsatisfiable for any schedule that keeps BP_SLOT_MAP in the rotation.** Labelled
per CLAUDE.md rule 11: *by construction* from the generated `PAYLOAD_INFO` table and §6's own two
sentences, and *demonstrated* at N = 2, 4, 6 and 15 by `#1127/trunk §6: a backplane's STATUS and
event_pending refresh every 2 x ceil(N/P) superframes — TWICE the figure §6's staleness sentence
states` (`tests/unit/test_core_scheduler.cpp`). Written first in its failing form — with ⌈N / P⌉ in
place of 2 × ⌈N / P⌉ it fails at N = 15 — then committed in the form the engine satisfies.

**What is pre-existing and what #1127 added.**

- *Pre-existing, by construction from code #1127 does not touch:* at every N, on `main`, a healthy
  backplane is polled every superframe and its status arrives every **second** superframe, i.e.
  2 × T_poll where §6's bound at N ≤ P is 1 × T_poll. The withdrawn pre-#110 sentence in §6 ("an
  event is host-visible within … ≤ 2 × T_poll") is exactly that figure, so the alternation factor
  was in the document's own arithmetic before the two-regime rule replaced it. `main`'s absolute
  figure is 4 ms, comfortably inside 10 ms, which is why nothing measured it until now.
- *Added by #1127, by construction from the Poll phase of `issue_next()`:* the factor now multiplies
  ⌈N / P⌉ rather than 1. The formula ⌈N / P⌉ × T_poll is therefore exceeded by the factor 2 at
  **every** N, as it already was on `main`; the document's absolute **10 ms** figure is first
  exceeded at **N = 7** (12 ms), reaching **20 ms at N = 15** — at N ≤ 6 the status period is 8 ms
  or less. Per-backplane alternation (#1127) is not the cause: global superframe parity gave half
  the rig *no GET_STATUS at all* above P, which is strictly worse.
- *Also affected, and not previously disclosed:* `sc002_bound_us()`
  (`tests/unit/test_core_events.cpp`) is `(2⌈N / P⌉ + 2) × T_poll`, exactly twice §6's amended
  latency sentence (`docs/trunk-link-layer.md:76`, "(⌈N / P⌉ + 1) × T_poll"), for this same reason
  and at every N including N ≤ P, where it is the pre-existing 4 × T_poll. It is a faithful
  derivation of **SC-002's** own formula ("that module's backplane's status-poll period plus two
  superframe periods"), *not* of §6's latency sentence; PR #1482's description said otherwise and is
  corrected on that branch.

**Why the engine was not changed instead.** Meeting §6's figure means taking BP_SLOT_MAP out of the
status-poll rotation entirely — interleaving it at any cadence leaves one ⌈N / P⌉ gap in the
GET_STATUS series, so no partial measure helps — and giving slot-map refresh a cadence of its own.
§6 defines no such cadence, spec 003 asks for none, and the 2026-12-20 ruling fixed the rotation as
"round-robin, P per superframe". Inventing one would be speculative implementation of unspecified
behaviour (CLAUDE.md working agreements), and it would also change `main`'s transcript at N ≤ P,
which #1127 is required to leave byte-for-byte alone. No code, test, threshold or bound is changed
by this entry; the quantity is now measured where it was not measured before.

**Proposed amendment to the second bullet and the latency sentence of `docs/trunk-link-layer.md` §6**
(a human's edit; agents may not edit that file — `docs/OPERATING-POLICY.md` §2). This supersedes the
replacement text proposed in the 2026-12-23 entry above, which kept the 10 ms figure and is
therefore still false at `6e2cbab`; it folds that entry's §7 clause in unchanged:

> - **Above P**, status polls are issued round-robin, P per superframe, and every enrolled backplane
>   that is due is polled at least once every ⌈N / P⌉ superframes. Because step 1 alternates
>   GET_STATUS with BP_SLOT_MAP and only GET_STATUS carries the status block, the **staleness
>   bound** on a backplane's status and `event_pending` count is 2 × ⌈N / P⌉ × T_poll — 20 ms for
>   the 15-address maximum at the reference rate, 4 ms at N ≤ P — measured from the superframe in
>   which the backplane is next due. A backplane §7 is holding (inside an `ERR_BUSY` back-off, or
>   SUSPECT between its §7 polls) is not due, takes no slot, and its status may be as stale as that
>   hold plus one such window; §7's cadences, not this bound, govern how often it is polled.
>
> Worst-case control latency is then calculable from N: an event on a module is host-visible within
> (backplane module-poll period) + (2 × ⌈N / P⌉ + 1) × T_poll, plus the wait for a demand slot …

**Recommendation:** ratify the amendment as worded. The alternative — holding §6's 10 ms and moving
BP_SLOT_MAP to a discovery cadence of its own — is a new scheduling rule, needs its own issue and
its own ruling on how often a slot map must be re-read, and would be the better answer if a 20 ms
`event_pending` latency at the 15-address maximum is judged too slow for FR-015/SC-002. That is a
product judgement, not a defect in this implementation. Either way the engine stands as built, and
`sc002_bound_us()` tracks whichever figure is ratified.

**Ruling:** pending — human. **Amends:** none. **Supersedes:** the proposed §6 replacement text in
the 2026-12-23 entry "#1127: trunk §6's staleness bound counts only the superframes a backplane is
DUE in" (that entry's analysis stands; only its 10 ms figure is replaced). **Related:** #1127, PR
#1482 (red-team findings 1 and 2 at `6e2cbab`), #155, #1360, #110 F2(b),
`docs/trunk-link-layer.md` §6 step 1 and §6 "Status-poll capacity and staleness", spec FR-002,
FR-015, SC-002.

---

## 2026-12-22 — Does §8a count a module health report CANCELLED before it is delivered? (#1113/#1061, red team round 2)

**Context:** #1066 makes a `NodeSuspect`/`NodeOffline`/`NodeRecovered` the full §8a lifecycle ring
cannot take *owed* rather than lost, so `offer_node_health()` pushes it only into a ring with room
and none of §8a's three drop counters moves for it (`core/core_engine.cpp`,
`dropped_lifecycle_deliveries()`). A later transition of the same module can **cancel** an owed
report instead of letting it land, because `report_node_health()` reports the difference between
what the application has been told and the currently latched state — a report the state has moved
past is simply never offered again. Three shapes exist: an owed `NodeSuspect` cancelled by the
module recovering (the episode that opens and closes entirely while the ring is full), an owed
`NodeOffline` cancelled by the module recovering mid-episode, and an owed `NodeRecovered` cancelled
by a fresh degrade. At this head all three are reported nowhere **and counted nowhere**, which the
red team (round 2, finding 1, reproducers `ATK-1`/`ATK-5`) read against
`dropped_lifecycle_deliveries()`'s own words — "a delivery the application will never get" — and
against the PR's claim that exactly one such case existed. The claim was false: it is a class. What
the counter semantics should be for that class is the question, and neither
`docs/omgp-spec-v0.7.md` FR-021/FR-022 nor `docs/trunk-link-layer.md` §7 says.

**Recommendation (taken as the safe default, and implemented):** count **nothing** for a cancelled
health report, and say so as a class rather than as an exception. Reasons, each labelled: (a) the
convergence that stands in place of a count — once the ring has room, what the application has been
told equals what the engine has latched, for every module that stays in use — holds **by
construction** of `report_node_health()`'s difference reporting plus `reoffer_node_health()`'s
`told == latched` skip guard, and is **demonstrated** by the two `... CANCELLED by ...` cases in
`tests/unit/test_core_lifecycle.cpp`; (b) a count here would be non-actionable: §8a's stated purpose
is to let an application "decide what to re-read", and module health has no read-back accessor at
all — `CoreEngine` exposes `discovery_state()`, `node_in_use()` and `backplane_enrolled()`, never
suspect/offline — so the callback stream the owe mechanism already repairs is the only channel
(**by construction** of the current public interface of `core/core_engine.hpp`, a control rather
than a language guarantee); (c) the alternative, counting at the moment of cancellation, is exact
and implementable (the owed set is three bits of `(reported_suspect, reported_offline)` against
`(suspect_or_worse, offline)`; the count is the bits lost across a latch change) but is new
accounting semantics beyond #1113's acceptance criteria, so implementing it here would be
speculative under CLAUDE.md's working agreements. **Accepted cost, stated rather than hidden:** an
application cannot learn that an intermediate transition happened at all, so a diagnostic log kept
from the callback stream under-reports outages during a full-ring spell. The previous head
(`ae07a74`) did move the counter for one of these shapes, but as part of the per-offer over-count
that red team round 1 found and that `eea71ad` fixed — it was never a per-cancellation count.

**Ruling:** pending — human. A maintainer who prefers option (c) can have it without disturbing the
owe mechanism: the two cases named above are the falsifiers, and they assert the count is
*unmoved*, so flipping the ruling means changing those assertions in the same commit as the code.
**Amends:** `specs/003-host-core-engine/data-model.md` §8a and `contracts/core-cpp.md` (both in the
same commit), `core/core_engine.hpp`'s `dropped_lifecycle_deliveries()` contract.
**Supersedes:** none — the superseded text is this PR's own, quoted here verbatim as it stood at
`eea71ad`: "The one health report not owed this way is the episode that opens and closes entirely
while the ring is full: nothing is reported for it and nothing is counted, because the
application's view of that module never diverged." **Related:** #1113, #1061, #1066, #1348.

---

## 2026-12-22 — #1112, gap 3 applied: the switch-ring order ratified as built, and the falsifier it lacked

**Context.** The 2026-12-20 entry "T034-T036 (#704-#707): the shapes User Story 3 needed that
`data-model.md` §6 and `contracts/core-cpp.md` do not give", gap 3, put the channel-switch ring
ahead of R-07's three rings and outside the FR-020 floor, and called itself "the only one with no
falsifier". The 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 5, ruled
option (a): ratify the order as built, measure and pin the worst-case event delay. This entry
records that application; it changes no file under `core/`.

**The measurement.** `tests/unit/test_core_events.cpp` "#1112 gap 3, ruled (a): an event waits
behind EVERY queued channel switch ...": one module with one event armed beside N other Discovered
modules whose switches are queued at the same instant; superframes counted from the event
backplane's first STATUS poll after the arm to that node's GET_EVENT.

| N queued switches | superframes waited | armed -> delivered (simulated) | SC-002 bound |
|---|---|---|---|
| 0 (control) | 0 | 3390 us | 8000 us |
| 12 (reference rig) | 3 | 13970 us | 8000 us |
| 111 (largest reachable) | 111 | 514680 us | 8000 us |

**Consequences a human should see.**

1. **SC-002 is exceeded under a switch burst, already at N = 12.** That is the cost the ruling
   accepted; the case pins the superframe counts and reports, without asserting, the simulated
   time. SC-002 as written (spec.md, amended 2026-11-26) carries no exception for a burst of
   channel switches. Amending it is a human-ruling edit to `spec.md` and is NOT made here.
   **Recommended:** a one-line SC-002 note that the bound holds "in the absence of queued channel
   switches", citing this entry, so the spec and the ratified behaviour agree.
2. **N = `LIMIT_max_nodes` (128), which #1112's criterion named, is not reachable** through the
   API: `select_channel()` takes only a Discovered node with no switch outstanding, and the
   generated module window `ADDR_module_min..ADDR_module_max` holds 112 ids, one of them the
   event's own node. The case measures N = 111 instead and `static_assert`s the inequality, so
   the case must be revisited if the window ever grows to the ring's capacity. Safe default: the
   largest burst the engine can actually be driven to.
3. **`tests/scenarios/SCHEMA.md` does not exist at this head** (CLAUDE.md names it), so no
   rig-level burst scenario was added — there is no schema to say whether N queued switches plus
   a pending event can be expressed. Scenarios are lint-only until F4's runner exists in any case.

**Claim labels (CLAUDE.md rule 11).**
- "Every queued switch reaches the wire before a concurrently pending event, and the event drains
  in the superframe after the last switch" — **demonstrated by** the named case at N = 12 and
  N = 111, on this rig. Its falsifier was run: with `drain_channel_switches()` moved after the
  event ring in `issue_demand()` (local, not committed), the case printed "delay 0" at both N with
  3 of 12 and 0 of 111 switches ahead of the drain, and all four per-N checks failed.
- The superframe counts (3, 111) — **demonstrated** on this rig only. How many switches fit in a
  superframe is `admit_demand()`'s budget arithmetic, which depends on the number of enrolled
  backplanes and measured costs; that N = 111 costs one superframe per switch because the polls of
  8 backplanes leave only the first-item exception is **inferred** from the counts, not traced.
- "The switch ring cannot starve the event ring indefinitely" — **by construction from core/'s
  current contents** (one item per node, never re-queued, never re-issued), as the 2026-12-20
  entry labelled it; the case shows the event draining right after a finite burst, which is
  consistent with but does not prove it.
- `LIMIT_max_nodes` unreachable — **by construction** from the generated constants (asserted at
  compile time in the case) plus `select_channel()`'s admission test, a property of the repo's
  current contents.

**Artefacts updated with the ruling** (it authorised them): `specs/003-host-core-engine/data-model.md`
§6 and `research.md` R-07, each with an amendment marker citing the ruling.

**Ruling:** human, 2026-12-22 (the rulings entry above, item 5); this entry applies it. Item 1's
SC-002 note is a recommendation only. **Amends:** none. **Supersedes:** none — it supplies the
falsifier the 2026-12-20 T034-T036 entry's gap 3 lacked. **Related:** #1112, #1090, #1127,
spec FR-020 (floor), FR-015, SC-002.

---

## 2026-12-22 — #1112 correction: N = 111 is the largest burst for OTHER nodes, not the largest the API admits

**Context.** The entry above ("#1112, gap 3 applied") describes N = 111 as "largest reachable" in
its table and, in consequence 2, as "the largest burst the engine can actually be driven to". That
is an overclaim, raised in review of PR #1371 and confirmed here by reading the code: the whole of
`select_channel()`'s admission test (`core/core_engine.cpp`, `param_target_ready()` then
`switch_outstanding`) excludes neither a node with an event pending nor the event's own node. All
112 ids in the module window `ADDR_module_min..ADDR_module_max` are therefore admissible at once,
so **N = 112 is reachable**, and PR #1371's red team REPORTS that burst costing 112 superframes on
a scratch harness — one more than the 111 pinned there. The pinned case asserts NO delay-equals-N
relation to extrapolate from: it pins 3 at N = 12 and 111 at N = 111.

**What stands unchanged.** The measurement, the pinned superframe counts (0, 3, 111), the simulated
times (3390 / 13970 / 514680 us), the `static_assert`, and the ruling itself. N = `LIMIT_max_nodes`
(128) remains unreachable — the window holds 112 ids, fewer than the ring's slots. The case's own
comment was already accurate ("the worst case this engine can be driven to is every OTHER module
id"); only the prose promoting that design choice into an API limit was wrong.

**Correction.** Read the entry above with N = 111 as *the largest burst of switches queued for
other nodes*, and its ratified worst-case cost as a bound on that shape, not on every reachable
burst. `specs/003-host-core-engine/data-model.md` §6 and `research.md` R-07 are corrected in the
same PR to say so and to name the reachable 112. No test, pin or `core/` file changes.

**Claim labels (CLAUDE.md rule 11).** "All 112 module ids are admissible to `select_channel()`" —
**by construction from `core/`'s current contents** (the two-check admission test read at
56863d9), a control rather than a guarantee; no test exercises N = 112, so "costs 112 superframes"
is **reported by PR #1371's red team** on a scratch harness, not measured here and not pinned by
any committed case. It is NOT inferred from a delay-equals-N relation: the pinned case has no such
relation to infer from, since it pins 3 at N = 12.

**Ruling:** none required — this records a factual correction to an agent-written entry, not a new
decision; the 2026-12-22 maintainer ruling (item 5) is untouched. **Amends:** the entry above,
"#1112, gap 3 applied" (its table row and consequence 2), by this appended correction rather than
by editing it. **Supersedes:** none. **Related:** #1112, PR #1371, spec SC-002.

---

## 2026-12-22 — #1112 second correction: the pinned case's own name and comment carried the overclaim the entry above said they did not

**Context.** The entry above ("#1112 correction") states that "the case's own comment was already
accurate ... only the prose promoting that design choice into an API limit was wrong". That
statement is itself wrong, raised by both the review and the red team of PR #1371 at head
`66e266a` and confirmed here by reading the file. At that head
`tests/unit/test_core_events.cpp` carried the overclaim in two places the correction did not touch:

- the TEST_CASE identity string — "the burst delay measured at N = 12 and at **the largest
  reachable N**" — the one string every reader, every `ctest -R`/Catch2 filter and both amended
  `specs/` artefacts reach the pinned case by; and
- the in-body comment "— one of which is the event's own node. So **the worst case this engine can
  be driven to** is every OTHER module id", which states the API-limit reading in terms.

**What changed.** `tests/unit/test_core_events.cpp` only, and in prose only — no assertion, pinned
number, `static_assert`, rig or `core/` file changes, and `UNIT_TEST_FLOOR` is unaffected (no check
is added or removed):

- the case name's tail now reads "at N = 111, the largest burst queued for OTHER nodes"; the
  `"#1112 gap 3, ruled (a): ..."` prefix that `data-model.md` §6 and `research.md` R-07 cite is
  deliberately unchanged;
- the comment now says N = 111 is this case's design choice and that N = 112 — the event's own node
  included — is reachable, with the reachability labelled *by construction from `core/`'s current
  contents* and the 112-superframe figure labelled as *reported by PR #1371's red team on a scratch
  harness, not re-run and not pinned here*;
- `kLargest`/`kLargestDelay` are renamed `kOtherNodes`/`kOtherNodesDelay`, so the identifier does
  not carry the claim either;
- the comment calling `drain_sf == last_switch_sf + 1` "a structural consequence" is corrected: it
  is a measurement at the two pinned N. PR #1371's red team reports the drain landing in the SAME
  superframe as the last switch at N = 1, 4, 5 and 16, so the "+1" does not generalise. The
  assertion is retained unchanged — it is pinned at N = 12 and N = 111, where it was measured.

**Claim labels (CLAUDE.md rule 11).** "N = 112 is reachable" — **by construction from `core/`'s
current contents** (`select_channel()`'s two-check admission test), a control, not a guarantee.
"N = 112 costs 112 superframes" and "the +1 relation fails at N = 1, 4, 5 and 16" (those four
sampled N only, none of them 12 — NOT every N <= 16: at N = 12 the "+1" holds and is pinned and
passing here) — **reported by the
adversarial review of PR #1371**, each from a scratch harness that `#include`s this test file; NOT
re-measured in that PR and NOT pinned by any committed case. Everything the committed case asserts
is unchanged and remains **demonstrated by** that case at N = 0, 12 and 111.

**Ruling:** none required — a factual correction to agent-written prose, as the entry above was;
the 2026-12-22 maintainer ruling (item 5) and every pinned number stay untouched. **Amends:** the
entry above, "#1112 correction" (its "What stands unchanged" paragraph: the sentence absolving the
case's own comment, and its "No test, pin or `core/` file changes" — a test file's prose does change
here), by this appended correction rather than by editing it. **Supersedes:** none. **Related:**
#1112, PR #1371, spec SC-002.

---

## 2026-12-26 — #1112: the N = 111 burst delay is 54 superframes since #1127, not 111

**Context:** the three #1112 entries above give the delay behind a burst of 111 switches as 111
superframes (514680 us), measured on 2026-12-22. #1127 then landed: a superframe polls at most
P = 3 backplanes instead of all of them. On the merged tree the pinned case failed with `54 == 111`.

**Measured 2026-12-26 on the merged tree, the same in three runs:** N = 111 waits 54 superframes
(169790 us); N = 12 is unchanged at 3 (13970 us). All 111 switches still go out before the event,
so the ruled order (option (a)) holds and its accepted cost is lower. The pin is now 54. The figure
of 112 superframes for N = 112 predates #1127 and has not been measured again.

**Claim labels:** both delays and the order are **demonstrated by** `#1112 gap 3, ruled (a): ...`.
That #1127 is the cause is **inferred** from the counts, not traced.

**Ruling:** 54 accepted as the pinned delay at N = 111 (maintainer, 2026-12-26, in session; the case
asks for a human when a pin changes). **Amends:** the figures for N = 111 in the three #1112 entries
above. **Supersedes:** none. **Related:** #1112, #1127, #1407.

---

## 2026-12-26 — #1347: ruling R3 (2026-12-22) implemented — FR-026's hold is keyed to (backplane, slot)

**The ruling recorded here** is the maintainer's, given in session on 2026-12-22 (#1116 R3; item 9 of
the 2026-12-22 entry "Maintainer rulings on the f3-core backlog"): FR-026's event-flood hold is keyed
to **(backplane, slot)**, not to the node id FR-010 recycles, so a slot flap cannot shed it. A
different module placed in the held slot inherits the remainder of the hold; that cost is accepted.

**Evidence**, all in `tests/unit/test_core_events.cpp`, each failing before the change except the last:

- *The hold survives a flap, by both release paths* (slot reported empty; `slot_count` shrunk past
  it) — `FR-026/#1347: a slot flap does not shed the hold …`, end to end over the mock link.
- *The key, both halves* — `FR-026/#1347: the hold is keyed to (backplane, slot) …`.
- *One clear per episode* — `FR-026/#1347: NodeEventFaultCleared is reported once per fault episode …`.
- *The run still ends at (re)discovery* — `FR-026/FR-010/#1347: only the hold survives a flap …`. It
  passed before the change too: it pins what the ruling leaves alone.

`tests/scenarios/f06-flap-sheds-hold.yaml` is shape-checked only until F4's runner exists.

**Two choices the ruling does not make**, both made on what this entry takes to be a safe default:

1. *Which node the clear names.* FR-026 requires the clear to be reported, and after a flap the id the
   fault named may belong to another module. A clear names the id the held slot has when the hold ends.
   If the slot is **empty** at that instant no id names it, so the report carries the backplane address
   in `node_id` and the slot in `slot` — the shape `NodeIdPoolExhausted` already uses. Alternatives:
   name the original id (it can clear a fault some other module is really in), or report nothing (an
   episode that never ends for the application).
2. *Where a vacant slot's hold is kept.* One `uint64_t` per representable slot in `BackplaneRecord`,
   8 × 232 × 15 = 27,840 bytes of fixed storage. A small shared table would take a few KB, but is safe
   only under an argument that it cannot overflow, about a defence against the peer filling it. If that
   RAM is wanted back on the ESP32-S3, the table is the alternative to rule for.

**Not closed, deliberately:** a module that answers `remaining_count == 0` once per 255 answers is still
never faulted (accepted at round 9 of PR #952), and one whose slot flaps before its 256th answer still
restarts its run, because FR-026 ends the run at (re)discovery and the ruling moves only the hold.

**Recommendation:** ratify both choices as built.
**Ruling:** the key — human, 2026-12-22 (R3). Choices 1 and 2 — pending, human. **Amends:** none.
**Supersedes:** none. **Related:** #1347, #1116, #1017, PR #952, spec FR-010, FR-015, FR-026, SC-006.

---

## 2026-12-26 — #1347 (review-fix): FR-026 still reads "per node", and a RELOCATED flooder sheds the hold

Raised by the red-team pass on PR #1515 at `08b358d`, finding 1, routed BLOCKING there as a spec
divergence. Two things are owed; both are the maintainer's, so nothing is resolved here.

**A. FR-026's wording against the ruled key.** `specs/003-host-core-engine/spec.md` FR-026 reads "The
engine MUST track, **per node** … and MUST NOT have further events drained from it until the fault's
hold has run out". Ruling R3 (2026-12-22, item 9 of the f3-core rulings) keys that hold to
**(backplane, slot)** instead, and #1515 implements exactly that. So the normative sentence and the
implementation now describe different keys, and the entry above records "**Amends:** none", which
understates it: R3 does amend FR-026's key. FR-026's own text is maintainer-authored — every commit
that has touched it is the maintainer's (`git log -- specs/003-host-core-engine/spec.md`), and
OPERATING-POLICY §3 keeps spec rulings with the human — so this entry proposes the wording and does
not apply it. **Proposed amendment**, to replace "per node" in FR-026's first clause and to be
inserted after its "(re)discovery" sentence:

> The engine MUST track, per node, its run of consecutive GET_EVENT answers … a node whose run reaches
> N MUST be reported … faulted … and MUST NOT have further events drained from it until the fault's
> hold has run out. **The hold is keyed to the (backplane, slot) the fault was earned in, not to the
> node ID FR-010 recycles: it outlives the emptying of that slot and passes to whatever module the
> backplane next reports there, with the remainder of its original duration** (ruling R3, maintainer,
> 2026-12-22, #1116; `docs/OPEN-QUESTIONS.md` 2026-12-22 "Maintainer rulings on the f3-core backlog",
> item 9). **A module its backplane reports in a different slot therefore carries no hold.**

**B. The residue that key leaves: relocation, not just an empty slot.** R3's purpose is that "a slot
flap cannot shed it". An emptied slot and a shrunk `slot_count` cannot (demonstrated at the entry
above). Being reported **one slot over on the same backplane** can, and costs the peer less: one
`BP_SLOT_MAP`, no empty poll, and `BP_SLOT_MAP` occupancy is whatever the backplane writes
(`docs/THREAT-MODEL.md` §4.2, "a backplane fabricates modules within its node-ID quota … accepted
risk, named" — which names the fabrication, not this consequence of it). The host cannot distinguish
"the module was moved" from "the backplane renumbered it".

- *Demonstrated* by `FR-026/#1347: the key's RESIDUE — a flooder its backplane reports one slot over
  is NOT held …` (`tests/unit/test_core_events.cpp`): after one slot map the same node ID is back,
  `event_faulted` is false and `event_fault_start_us` is 0 — 0 of the 1,024,000 us hold elapsed — and
  the hold it left behind ends on the slot it left, naming the backplane. The case passes at
  `08b358d` too: it pins ruled behaviour, it does not report a regression.
- *Derived, not measured* (from FR-025's K = 1, FR-020's floor of one drain per two superframes and
  FR-026's 512-superframe hold): re-earning the fault takes 256–512 superframes, so a flooder that
  relocates on each fault is held for about one poll per cycle instead of 512 superframes. FR-025
  still bounds it to one drain per its own superframe turn, so **SC-006's bound itself is unaffected**
  — what the relocating flooder evades is only SC-006's additional clause, "it stops consuming
  event-priority share for that hold".

**Options for B:** (a) accept and name it — the residue is listed in #1515's "Still open, deliberately"
and in the amendment proposed above, and `THREAT-MODEL` §4.2's accepted risk is extended to cover it;
(b) rule a key a slot map cannot rename — e.g. the hold follows the module's identity
(`module_type`/serial from its descriptor) rather than its slot, which reopens what happens when the
descriptor is unread, and would change the "a different module in the held slot inherits the
remainder" cost R3 accepted; (c) hold the backplane rather than the module once a relocation pattern
repeats, which is a new mechanism and a new story, not an amendment.

**Recommendation:** (a) for B — the mechanism in (b) rests on identity the host only has after a
descriptor read, and (c) is a new defence that needs its own story and its own budget argument — plus
A's wording amendment so that the normative text and the code state the same key. If (b) is ruled
instead, the RESIDUE case above is the assertion that must change with it.
**Ruling:** A and B — pending, human. **Amends:** nothing yet; A proposes an amendment to spec FR-026.
**Supersedes:** nothing. It corrects the reading of the "**Amends:** none" line in the entry above
(R3 does bear on FR-026's text) without editing it. **Related:** #1347, #1116, PR #1515, spec FR-026,
FR-010, FR-020, FR-025, SC-006, `docs/THREAT-MODEL.md` §4.2.

---

## 2026-12-26 — Maintainer rulings on eight open design choices (#1322, #1347, #1362, #1363, #1431, #1461, #1470, #1511)

Accepted by the maintainer in session on 2026-12-26, each as recommended: items 1-7 as one list,
item 8 on its own. Claim label (CLAUDE.md rule 11): the facts each question rested on are as the named issue or entry states them;
none is demonstrated by a run recorded here.

1. **#1363 — P stays as #1127 built it; the floor of 3 is withdrawn.** P is trunk §6's own figure,
   the largest count of status polls that fits T_poll with the probe, and never below one: 3 at the
   reference rate and 1 at the fallback rate. The 2026-12-23 ruling (item 6) asked for a floor of 3
   and rejected this derivation. #1127 landed after it with the rejected one. Accepted cost: slower
   polling at the fallback rate, where §6 says one status poll already exceeds T_poll.
2. **#1362 — one module fills a descriptor cache entry at a time.** A module whose key matches an
   entry another module is still reading waits, and does not contribute chunks to it. If the read
   completes and is admitted, the waiter shares the entry. If it is rejected or abandoned, only the
   module that read it is affected, and a waiter then reads the descriptor itself. This is neither
   (a), (b) nor (c) of the 2026-12-22 "#1343 CONFIRMED" entry: it needs no per-node buffer.
   Accepted cost: a stalling module delays its twin, bounded by protocol-l3 §4's read budget. The
   same story carries #1361 (reject per entry) and #1171 (a twin's read budget).
3. **#1322 — the demotion clear is windowed too.** A demotion clears when fewer than N = 3 of the
   last M = 5 charges are over the fair share. Accepted cost: a target recovering from a standing
   overrun is held for three honest charges instead of one, and the test section `one charged
   transaction back inside the share clears it` changes to say so. A node's window keeps counting
   charged transactions, not superframes.
4. **#1347 — the event-flood hold is accepted as built.** A clear for an empty slot names the
   backplane address and the slot; the hold is stored per slot (8 bytes × 232 slots × 15
   backplanes = 27,840 bytes). A flooder that its
   backplane reports in a different slot carries no hold; that is accepted. FR-026 in
   `specs/003-host-core-engine/spec.md` is amended in this entry's PR with the key and the
   different-slot case.
5. **#1431 — after a refused channel switch, pending events go before that module's next switch.**
   This bounds the refill of the switch ring. A burst of switches for different modules keeps the
   order ruled on 2026-12-22 (item 5). Accepted cost: a retry after a refusal is slightly slower.
6. **#1461 — a health report for a module waits until its presence has been reported.** If the
   delivery ring refuses a presence notice, the engine keeps it owed and offers it again, and that
   module's health reports follow it. Accepted cost: some health news arrives later.
7. **#1470 — a queued Get is refused at issue, as a Set is, when its node ID now belongs to another
   enrolment.** `get_param()` captures the enrolment generation too, and the failure is reported
   under the caller's `ParamRequestId`. This answers the 2026-12-23 entry "#1355 criterion 3 names
   `get_param()`; only `set_param()` captures the generation": the capture now has a reader.
   Accepted cost: the application must ask again.
8. **#1511 — discovery gets a floor against parameter traffic.** While a discovery pass and the
   parameter ring both have work, they take turns at the first demand slot non-event work gets, so
   discovery has it at least every second time and neither waits for the other to finish. It uses
   FR-020's alternating shape for a different pair: FR-020 protects all non-event work against
   events, and this divides that work's share. With events pending too, both turns come half as
   often. R-07's ring order is otherwise unchanged. Accepted cost: a parameter batch finishes later
   while a module is being found. No figure is ruled here: one descriptor can take 74 chunk reads
   (`protocol/omgp-protocol.yaml`), so the story must measure the delay on both sides.

**Ruling:** human, 2026-12-26 (this entry is the record). **Amends:** spec FR-026 (item 4).
**Supersedes:** item 6 of the 2026-12-23 "Maintainer rulings on the review follow-ups" entry (item 1
here); the PENDING rulings of the 2026-12-22 "#1343 CONFIRMED" entry and the 2026-12-23 #1355
`get_param()` entry; item 1 of the 2026-12-23 "#1127: how host-core derives trunk §6's P" entry,
whose items 2-5 stay PENDING except that P is never below one. **Related:** #1112, #1127, #1171,
#1343, #1355, #1361, FR-020, R-07, and the 2026-12-26 entries for #1322 and #1347 (PRs #1514 and
#1515).

---

## 2026-12-26 — #1322: the demotion window's numbers, and two things the windowed-count ruling leaves open

**Context:** item 14 of the 2026-12-22 "Maintainer rulings on the f3-core backlog" entry decides
FR-028 demotion on "a windowed count (N overruns within the last M superframes)". It gives no
numbers, and says nothing about how a demotion clears or about the node arm, whose charges have no
superframe cadence.

**What was built:** N = 3 (`kDemoteAfterOverrunSuperframes`, unchanged) of the last M = 5
(`kDemoteWindowCharges`) charge events, in `core/core_engine.cpp`. They are engine policy and not
YAML limits for the reason the 2026-10-08 threshold entry gives: nothing on the wire depends on
them. Keeping N = 3 means a standing overrun demotes on the same charge as before. M = 5 is the
smallest window that catches strict alternation, and the smallest is wanted because a longer one
demotes for overruns further apart. The window advances on every charge and no clear resets it.

**What it does not close:** a target over its share fewer than three times in every five charges
is never demoted, **by construction**. The rule is a bound on density, not on every adversary.

**Claim labels:** the issue's adaptive oscillator is demoted on its fourth status poll, eight
superframes in, where the consecutive rule never demoted it: **demonstrated by** `FR-028/SC-007: a
backplane that answers honestly just before each run would demote it is demoted and reported all
the same`. M is pinned from both sides: `FR-028: the overrun count is WINDOWED` fails at M = 4 and
`FR-028: the demotion window is bounded` at M = 6 (both run). All are in
`tests/unit/test_core_scheduler.cpp`.

**Question 1 — should the clear be windowed too?** It is as before: one charge inside the share
clears. So the oscillator is demoted and cleared in turn, 19 times each in 120 superframes, and the
application receives a `Demoted`/`DemotionCleared` pair every six superframes. **Recommendation:**
yes, clear when fewer than N of the last M charges are over share, which uses the same state and no
new constant. For the oscillator that means one report and a demotion that stands. The cost is that
a target recovering from a standing overrun is held for three honest charges instead of one, and
that the section `one charged transaction back inside the share clears it` of `FR-028: a node's
overrun counter advances once per CHARGED TRANSACTION` has to change: it queues exactly one honest
transaction. That assertion is not in item 14's authorisation, so the clear was left alone.

**Question 2 — should the node arm's window ever count superframes?** A node's window is its last
five charged demand transactions, however far apart, where a backplane's is ten superframes. This
is the asymmetry of the 2026-10-08 "T028 (#699): a node's demotion counter counts charged
TRANSACTIONS" entry, carried over unchanged. The window does lengthen what a node is remembered
for: two overrunning descriptor chunks stay in it for the next three charges, where one honest
answer used to erase them (read from `account_overrun()`, not demonstrated by a run).
**Recommendation:** no; rule it with that entry, whose option (a) covers this too.

**Ruling:** PENDING — human, for both questions. **Amends:** none by itself; the R-11 and
`data-model.md` §9 amendments item 14 authorises ride with this entry's PR. **Supersedes:** none.
**Related:** #1322, #699, PR #1297, item 14 of the 2026-12-22 f3-core rulings, the 2026-10-08
entries named above, spec FR-028, SC-007, R-11.

---

## 2026-12-27 — A `PARAM_ENUM` on a `PARAM` of UNALLOCATED kind: #1259's rejection and §4.2's admission are in tension (#1341, #1259)

**Context.** Two maintainer rulings one day apart point opposite ways for one input: a descriptor
whose `PARAM` carries a `kind` code this build does not know, labelled by a `PARAM_ENUM`.

- **#1259 (ruling 2026-12-21, the entry above):** "A `PARAM_ENUM` must name a `PARAM` whose `kind`
  is ENUM; a label on a param of any other kind is rejected like a dangling reference."
  `admit_descriptor` returns `ParamEnumNotEnum`.
- **#1341 (ruling 2026-12-22, item 16), as amended into `docs/protocol-l3.md` §4.2 "Unallocated
  enum codes":** "a `PARAM.kind` value this host does not know is **not** a fault … the descriptor
  is admitted … a parameter of unknown kind is exposed to the application with its raw `kind` code
  and given no kind-specific behaviour. Every other admission check still applies."

On `main` the question did not arise: the `PARAM` failed the code-set check, did not decode, and so
declared nothing — the verdict was `DanglingParamEnum`. #1341 makes the `PARAM` decode, so the
label now resolves, and the two rulings meet. Raised by the red-team pass on PR #1524 (finding 1,
@`7510b79`); that PR's first head answered it the other way, in a test comment, which CLAUDE.md's
working agreements do not allow — hence this entry.

**The two readings.**

- *Reject (`ParamEnumNotEnum`).* "Every other admission check still applies", and #1259's check is
  one of them. An unknown kind is not ENUM, so the label is wrong.
- *Admit, label ignored.* The condition `kind != KIND_ENUM` reads an unallocated code and decides
  from it, which is the "kind-specific behaviour" §4.2 withholds: it treats "unknown" as "known
  not-enum". A module from a newer build that allocates an enum-like kind and labels it the way
  §4.1 record 0x21 intends is then refused **wholesale** — the module never appears — which is the
  one outcome §4.2 was amended to prevent, and the opposite shape to CLAUDE.md rule 7 ("unknown
  event types are ignored", not escalated). "Every other admission check" is then read as every
  check whose trigger is not the unallocated code itself.

**Recommendation, and what is built pending the ruling: admit, the label carrying no meaning.**
§4.2 is the later text, is the more specific one (it is about exactly this field), and is in an
authoritative document, where #1259's wording is a *proposed* §4 amendment this repo has not made.
CLAUDE.md's "the documents win" therefore settles it as a safe default. Concretely,
`admit_descriptor` exempts from the #1259 check a `PARAM` whose `kind` is no code in
`PARAM_KIND_CODES`; a label on a **known** non-ENUM kind still rejects, and a label naming no
declared `PARAM` is still `DanglingParamEnum`.

**What the recommendation costs if the maintainer rules the other way.** A descriptor this build
admits would then be refused. Nothing is cached across the change (admission runs on every read),
and the reverse edit is the one condition. No wire format, no opcode and no golden vector depends
on it.

**Claim labels (CLAUDE.md rule 11).** The behaviour is **demonstrated by**
`tests/unit/test_core_descriptor_admission.cpp`, "#1341: a PARAM_ENUM labelling a PARAM of unknown
kind is admitted …" (three unknown kinds, both record orders, at pass and at rig level) and, for
the unchanged half, "#1259: a PARAM_ENUM labelling a declared PARAM whose kind is not ENUM is
rejected ParamEnumNotEnum — every non-ENUM kind" and the `DanglingParamEnum` cases. That no other
site in `core/` decides anything from `PARAM.kind` is a **control on the current contents of the
repo** (grep at this head), not a guarantee.

**Ruling:** PENDING — human, on which reading stands. **Amends:** none by itself; the
`core/descriptor_admission.hpp` contract comment and `specs/003-host-core-engine/data-model.md` §7
are brought into line with the recommendation in the PR that carries it. **Supersedes:** none — it
does not overturn the 2026-12-21 #1259 entry or item 16 of 2026-12-22; it reads where they meet.
**Related:** #1341, #1259, #1257, PR #1524, `docs/protocol-l3.md` §4.1 record 0x21 and §4.2,
CLAUDE.md rule 7.

---

## 2026-12-27 — Maintainer rulings on five design choices (#1341, #1356, #1431, #1520, #1521)

Accepted by the maintainer in session on 2026-12-27, each as the maintainer's local agent session
recommended it there. For items 1, 2 and 5 that is also the named issue's or entry's own
recommendation; items 3 and 4 were first proposed in the session. Claim label (CLAUDE.md rule 11):
the facts each question rested on are as the named issue, entry or PR states them; none is
demonstrated by a run recorded here.

1. **#1521 — a module's completed run of undecodable answers is one failed transaction of that
   module's own.** It is scored as an exhausted `ERR_BUSY` budget is (`ModuleEvidence::Unreachable`),
   so a module that answers nothing else reaches `NodeSuspect` and then `NodeOffline`. The run is the
   one trunk §7 "Undecodable answers" defines and #1240 counts per node id. It is never charged to
   the backplane. Accepted cost: a noisy connection could get a good module reported as failing.
   Not built yet: #1521 carries it, after #1240.
2. **#1341 — a `PARAM_ENUM` that labels a `PARAM` of unallocated kind is admitted, and the label
   carries no meaning.** The second reading of the 2026-12-27 entry above stands, as built in
   PR #1524. #1259's rejection still applies to a label on a known kind other than ENUM, and a label
   that names no declared `PARAM` is still `DanglingParamEnum`. Accepted cost: a badly formed
   descriptor of this one shape is not reported.
3. **#1356 — an answer a backplane gives on a module's behalf carries that MODULE's `node_id`.**
   This includes the `ERR_BUSY` and `ERR_UNKNOWN_TARGET` that trunk §8 has it answer. It follows
   protocol-l3 §3, where a response's `node_id` is its source. So the addressee check of PR #1528
   refuses such an answer under the backplane's own address, as a failed transaction. Accepted cost:
   a backplane built the other way is marked as failing after three such answers in a row. Trunk §8
   does not name the field; saying so there is a separate edit for the maintainer.
4. **#1431 — a refused module's next switch waits only for the events queued when it was refused.**
   This is the limit item 5 of the 2026-12-26 "Maintainer rulings on eight open design choices"
   entry did not give. It replaces the 128 event drains PR #1529 first proposed: the output is muted
   during a switch, and the red-team pass on that PR estimated (did not measure) a wait of
   0.2-0.4 s at that limit. Accepted cost: an event that arrives later can go after the retry. This
   does not shorten the extreme case: PR #1529 measured, after the ruling, 0.43 s with an event
   queued for each of 112 modules at the refusal, and 0.79 s if the other 111 also switch.
5. **#1520 — a demotion does not age out on a node that goes quiet.** Such a node stays demoted until
   enough honest charges clear it. Accepted cost: the application can see it as demoted for longer
   than the overrun lasted.

**Ruling:** human, 2026-12-27 (this entry is the record). **Amends:** none. **Supersedes:** the
PENDING ruling of the 2026-12-27 "A `PARAM_ENUM` on a `PARAM` of UNALLOCATED kind" entry; the "Not
covered" paragraph of the #1240 entry that PR #1523 adds, as far as it leaves a module's run without
a ruling. Item 5 answers the question about a quiet node in the #1520 entry that PR #1526 adds,
and rules out the aging rule in option (b) of the 2026-10-08 "T028 (#699): a node's demotion
counter counts charged TRANSACTIONS" entry.
**Related:** #699, #1240, #1259, PRs #1523, #1524, #1526, #1528 and #1529,
`docs/trunk-link-layer.md` §7 and §8, `docs/protocol-l3.md` §3 and §4.2.

---

## 2026-12-27 — #1520: the windowed demotion clear as built, and the quiet demoted node it holds for longer

**Context.** Item 3 of the 2026-12-26 "Maintainer rulings on eight open design choices" entry
decides Question 1 of that day's "#1322: the demotion window's numbers" entry: a demotion clears
when fewer than N = 3 of the last M = 5 charges are over the fair share. Item 3's last line also
fixes this story's treatment of the node arm — a node's window keeps counting charged transactions,
not superframes, which is what was built — but it does **not** close that entry's **Question 2**
(should the node arm's window ever count superframes?). That question remains open and untouched by
this PR: its ruling stands at `PENDING — human` in the #1322 entry, and only Question 1 is
superseded here. This entry records what was built from item 3 and one consequence, since
ruled.

**What was built.** `CoreEngine::set_demoted()` counts the window once and both arms read it. No
constant and no field was added. The window still advances on every charge and nothing resets it.

**What follows from it.**

- A recovering target is held for at most three honest charges in a row, **by construction**: after
  three, only two older outcomes are left in the window. After a standing overrun it is exactly
  three: **demonstrated by** `FR-028: a target recovering from a standing overrun is held for three
  honest charges, and only charges count`.
- The #1322 oscillator is demoted once and stays demoted: **demonstrated by** `FR-028/SC-007: a
  backplane that answers honestly just before each run would demote it is demoted and reported all
  the same`. This holds while a pattern keeps three overruns in every five charges. A pattern that
  puts fewer than three in *every* window of five — the #1322 entry's own wording, not an average
  over a longer run — is still never demoted, **by construction**, so the density hole that entry
  records is unchanged.

**Question — should a demotion age out on a node that goes quiet?** The 2026-10-08 "T028 (#699): a
node's demotion counter counts charged TRANSACTIONS" entry records that a demoted node with no more
demand traffic keeps `demoted`. This change lengthens that: such a node now needs up to three
honest charged transactions to clear, where it needed one. It costs nothing in the scheduler, since
a node with no demand item has no priority to lose, but the application sees a `Demoted` with no
`DemotionCleared`. **Recommendation:** no aging rule; rule it with that entry, whose option (a)
covers it. An aging horizon would be one more undefined constant.

**Ruling:** PENDING — human in this entry, which records the question and a recommendation only; a
decision is never an agent's to write here. The answer is on record in the 2026-12-27 "Maintainer
rulings on five design choices" entry above, item 5: no aging rule, as recommended.
**Amends:** none by itself; the R-11 and
`data-model.md` §9 clear clauses are amended in this entry's PR under item 3. **Supersedes:**
Question 1 of the 2026-12-26 "#1322: the demotion window's numbers" entry, as decided by item 3.
**Related:** #1520, #1322, #699, PR #1519 (the ruling's record), PR #1514, item 3 and item 5 of the
2026-12-26 and 2026-12-27 rulings entries, spec FR-028, SC-007, R-11.

---

## 2026-12-27 — #1352: when an all-unreachable ring may serve its head, and what the hold leaves open

**Context:** item 4 of the 2026-12-22 "Maintainer rulings on the f3-core backlog" entry holds
demand for an unreachable module and rotates past it "as FR-028 demotion rotates past". #1352's
enrichment, released by the maintainer, reads that as including FR-028's fallback: a ring whose
every target is unreachable serves its original head anyway. The policy is recorded at
`specs/003-host-core-engine/research.md` R-07. Two choices the ruling does not state were needed to
build it, and one consequence of the fallback is worth a decision.

**Choice 1: the fallback is spent only as a superframe's FIRST demand item.** Applied literally, the
fallback undoes the hold inside one superframe. The ring `[down, up]` serves `up`, is then `[down]`,
is then a ring whose every target is unreachable, and serves `down` in the same superframe whenever
the module's last healthy measurement still fits. #1352's own criteria forbid that. The rule bounds
unreachable targets to one transaction per superframe across all four rings (by construction:
`CoreEngine::held_as_unreachable()` is asked in each drain, and `demand_issued_` is one flag).

**Choice 2: items passed over keep their order, which `rotate_past_demoted()` did not ensure.** It
sent each leading item to the back, so `[down:a, up, down:b]` became `[up, down:b, down:a]`, and two
writes to one parameter went out in the wrong order. A SET is absolute (CLAUDE.md rule 2), so the
module kept the older value. FR-028 had this for a demoted target since T029. The function is now
`rotate_past_deferred()`, which moves the chosen item forward instead, for both reasons. No existing
case changed.

**Question: should an unreachable module's fallback wait while a DIFFERENT ring holds reachable
work?** It does not today. The fallback is per ring, as the ruling and #1352 word it, and each drain
runs in turn, so an event ring holding only an unreachable module's item spends that superframe's
first demand item before the parameter ring is reached. The case that recurs is a module unreachable
on its own account behind a healthy backplane that keeps reporting `event_pending`: each poll that
reports a count queues one more such item. Behind a down backplane it does not recur, because
nothing reports a count. Each costs up to one retry window, at most one per superframe.
**Recommendation:** leave it until the module-addressed liveness re-probe deferred on 2026-12-20 is
ruled on. Deferring the fallback to every other ring would let a steady parameter stream keep such a
module from ever proving itself live again, and the re-probe is what would remove that cost.

A second effect of the same fallback, stated so that it is not read as a defect: "never dropped"
means never discarded by the engine. A held operation that reaches the fallback while its module is
still down is a real transaction, so it fails and is reported as one (`ParamSetFailed`, or a
`ParamResult` that is not ok).

**Claim labels:** both choices are **demonstrated by** `tests/unit/test_core_scheduler.cpp`,
`#1352: the unreachable fallback is one item per superframe across the rings ...` and `#1352:
rotating past an unreachable target reorders neither ...`. The recurring case in the question is
read from `on_status_block()` and `drain_events()`, not demonstrated by a run.

**Ruling:** PENDING — human, on the question. The two choices are what is built meanwhile.
**Amends:** none by itself; the R-07 amendment rides with this entry's PR. **Supersedes:** none.
**Related:** #1352, #1067, #1114, item 4 of the 2026-12-22 f3-core rulings, spec FR-004, FR-005,
FR-010, FR-028, `research.md` R-03 and R-07.

---

## 2026-12-27 — #1352: the unreachable fallback is asked once per SUPERFRAME, not once per ring

**Context:** the entry immediately above left a question open — "should an unreachable module's
fallback wait while a DIFFERENT ring holds reachable work?" — recommending that it be left until
the deferred liveness re-probe is ruled on. Red team on PR #1527 (round 2, finding 1) showed what
leaving it costs, which that recommendation understated: with the four rings consulted in R-07's
fixed order and each ring answering the fallback for itself, the FIRST all-unreachable ring takes
the superframe's demand slot outright, and a reachable module's item in a later ring is not served
at all — not merely delayed. Measured over 8 consecutive superframes on the benchmark rig: 8
transactions to a module behind an OFFLINE backplane, 0 to the reachable module beside it.

**Resolution, built in the same PR:** the fallback is now asked once per superframe.
`CoreEngine::issue_demand()` runs the whole demand sequence TWICE in a superframe that has issued
nothing. The first pass holds every unreachable target, so all four rings and the descriptor
recovery sweep are offered the slot for a reachable target first; the second pass runs only if the
first neither issued nor refused, with the hold released, and R-07's ring order then picks the one
unreachable item that takes the slot nothing reachable wanted. The bound the entry above states is
unchanged (at most one unreachable transaction per superframe, from the rings and the sweep alike),
and the fallback itself is NOT removed: a module unreachable on its own account still has its own
held item as its only route back (`note_module_outcome()`); it is simply no longer taken ahead of
another module's reachable work.

The recommendation above — that deferring the fallback to every other ring would let a steady
parameter stream keep such a module from ever proving itself live again — stands as a RISK, and is
why the fallback was not instead gated on the module's own arm of `target_unreachable()`. It is
bounded, not removed: the fallback is deferred only while some ring holds work the engine can
actually issue, so the module recovers on the first superframe with nothing reachable to serve.
Whether that bound is tight enough on a busy rig is what the deferred liveness re-probe
(2026-12-20) decides, and this entry does not pre-empt it.

**Claim labels:** the per-superframe behaviour is **demonstrated by**
`tests/unit/test_core_scheduler.cpp`, `#1352/FR-004: a ring whose every target is unreachable does
not take the demand slot a LATER ring's reachable item wants` — four sections (the event ring ahead
of the parameter ring, the channel ring ahead of all three, eight consecutive superframes, and the
fallback still being spent once nothing reachable is left), red at `cd2e4a9` and green at
`512b619`. That the sweep still reaches the fallback per node is **demonstrated by** `issue_demand:
a chunk HELD for an unreachable target does not withhold the recovery sweep ...` (CONTROL 2). The
risk above is **assumed**, not measured.

**Ruling:** PENDING — human, as above. This entry records what was built in answer to the red
team's measurement, which is a defect fix and not a ruling on the question.
**Amends:** `research.md` R-07's 2026-12-27 amendment, in the same PR. **Supersedes:** the
"Question: should an unreachable module's fallback wait while a DIFFERENT ring holds reachable
work?" paragraph of the entry above — the answer built is now "yes, while any ring holds reachable
work the engine can issue". **Related:** #1352, #1067, PR #1527, spec FR-004, FR-005, FR-020,
FR-028, `research.md` R-03 and R-07, CLAUDE.md rule 11.

---

## 2026-12-27 — #1352: one held-back request is let through every 10 rounds, whatever else is waiting

**Context:** the two entries above hold demand for an unreachable module until a superframe has
nothing reachable to send, and leave the resulting wait open as a risk they call "bounded" and
"assumed". Red team on PR #1527 (round 3, finding 1) measured it: with one endless, honest event
backlog on another module, a module whose bridge answered every request had 0 transactions in 200
superframes and `NodeRecovered` was never reported. The wait had no bound. The same rig without the
backlog recovered the module.

**Ruling:** human, 2026-12-27 (accepted by the maintainer in session, in the wording of the
maintainer's local agent session): "Let one held-back request through every 10 rounds. The spec
already polls failing backplanes at that rate (trunk §7: a SUSPECT node is polled once per 10
superframes). Accepted cost: if the module is still dead, that round loses some time waiting for it."

**What was built:** `CoreEngine::issue_unreachable_turn()`, asked before the two passes. When 10
superframes have been counted since the last such turn, one held item takes the superframe's first
demand slot though reachable work is waiting. The two passes, and the fallback when nothing
reachable has work, are unchanged. The number is `link::kSuspectPollPeriod_us / TRUNK_T_poll_us`,
link/'s own symbol for trunk §7's cadence; no protocol value was added.

Choices the ruling does not state, each the smallest found:

1. **Only a module unreachable on its OWN account gets turns.** One behind a SUSPECT or OFFLINE
   backplane does not: that backplane's own polls bring it back (R-03), and a turn would be a retry
   window spent for nothing.
2. **Turns go round the modules in node id order, then round each module's kinds of demand** (channel
   switch; event; descriptor read or parameter operation), so neither a module nor a ring keeps them.
   A module's own items in one ring keep their order.
3. **A fallback transaction does not postpone the next turn.** The fallback serves the first ring's
   head, so counting it would let one module's recurring events use up another module's turns.
4. **The count runs while such a module exists, with or without demand queued.** Demand that arrives
   after a long wait may therefore be served at once. Turns are never closer than 10 superframes.
5. **In a turn, a descriptor read whose last chunk failed is resumed too.** Otherwise one failed turn
   would end that module's turns.

**Claim labels:** that turns are at least 10 superframes apart, that a turn not taken stays due, that
a wrap of the superframe counter cannot reach the count, and that at most one unreachable target is
served per superframe are **by construction** (one saturating counter, restarted only by an issued
turn, taken only as a superframe's first demand item). That such a module is served and recovers
under an endless event backlog is **demonstrated by** `#1352: an endless honest event backlog on
another module does not hold an unreachable module off the trunk for ever`. The bound for N such
modules with demand queued, a turn each within 10 x N superframes and each kind within 30 x N, is
**demonstrated by** `#1352: several unreachable modules take turns ...` for N = 3; for other N it is
argued from the two cursors, not measured. It counts superframes that open while the module's
backplane is up, and no turn is taken during a bus fault (trunk §7). That a turn delays reachable
events or parameter writes by at most one more superframe under FR-020's floor is **demonstrated by**
`#1352/FR-020: turns leave the event floor its alternation ...` for one mix of traffic.

**Not covered:** a module still owed IDENTIFY has no held demand and gets no turn; its place behind
the rings is unchanged. The time one failed turn costs was not measured.

**Amends:** `research.md` R-07's 2026-12-27 amendment, in the same PR. **Supersedes:** the open
question of the two 2026-12-27 #1352 entries above, whose PENDING rulings this answers, and the
second one's statement that the wait is bounded. **Related:** #1352, #1067, PR #1527, the liveness
re-probe deferred on 2026-12-20 (still deferred; this does not decide it), spec FR-004, FR-005,
FR-020, `research.md` R-03 and R-07, trunk §7.

---

## 2026-12-26 — #1240: a node that answers nothing but undecodable frames is bounded; the residue of the three 2026-12-21 #157 entries is answered

**Context.** Three 2026-12-21 entries end on the same open point: "#157, red team round 1 on PR
#1228 ...", "#157, red team round 2 on PR #1228 ..." and "Maintainer ruling: an unreadable answer is
neither a valid response nor a failed transaction for trunk §7 (option (a))". Under option (a) a node
that answers *nothing but* unreadable frames is never declared SUSPECT, and bounding it needed a human
amendment to §7.

**The ruling, already made.** The maintainer ruled on #1240 (2026-12-21) and amended
`docs/trunk-link-layer.md` §7 (2026-12-22, PR #1365). The bullet, quoted:

> **Undecodable answers** *(Amended 2026-12-22, maintainer ruling, #1240)*: an answer from which no
> L3 message can be read is neither a valid response nor, by itself, a failed transaction. However,
> `link_trunk.suspect_after_failures` (3) such answers from the same node in a row, with no readable
> answer between them, count as **one** failed transaction, so a node that answers nothing but
> undecodable frames reaches SUSPECT and then OFFLINE like a silent one.

Option (a) stands for any run shorter than three. The class of undecodable answers is the round-2
entry's, unchanged.

**How it was read where the bullet is silent.** An `ERR_BUSY` is a readable answer and restarts the
run. A timeout, a CRC failure and an answer the §5 receiver rule discards do not: none of them is a
readable answer the host accepted, and each is already its own failed transaction.

**One consequence for bridged answers.** Until now a *bridged* undecodable answer was reported to
`link::HealthTracker` as a success of the backplane's. That defeats the bullet: each one reset the
failures the backplane's own runs had earned, so a backplane garbling everything while one of its
slots was still being asked to IDENTIFY stayed ENROLLED. It is now reported neither way, which is what
§7 ("neither a valid response nor ...") and the 2026-12-21 ruling ("nor scores the node either way")
say of the class. It is still never *charged* to the backplane.

**Ruled since: a readable BRIDGED answer counts as the backplane working.** The red-team pass at
`64991e9` showed that a backplane whose own answers are all undecodable stays ENROLLED if it bridges
one readable answer per run, because that answer resets the failures its runs earned. §7 does not say
whose answer a bridged one is. The maintainer ruled on 2026-12-27 to keep it so: the alternative takes
a backplane offline whose modules still answer. Accepted cost: the fault goes unreported until #1534
adds a warning. **Demonstrated by** "#1240 (ruling 2026-12-27): readable bridged answers keep a
backplane ENROLLED ...".

**Not covered.** A *module* that answers nothing but undecodable frames behind a healthy bridge is
still unbounded (`Inconclusive`): #1521. Whether the divisor deserves its own YAML symbol is #1368;
until then, retuning `suspect_after_failures` also retunes the run length.

**Claim labels (CLAUDE.md rule 11).** SUSPECT on the 9th answer and not the 8th, OFFLINE at the dwell
and not one microsecond earlier, one failure per run, the resets, and the bridged consequence are each
**demonstrated by** a `#1240` case in `tests/unit/test_core_busy_budget.cpp`; one drives the real
scheduler and `link::Master`. That no file under `link/` changed is **by construction** of the diff.
The rig-level outcome in `tests/scenarios/f01f-undecodable-forever.yaml` is **not demonstrated**: that
file is lint-only until F4's runner exists. The gap in #1521 is **assumed**, from reading
`classify_module_answer()`.

**Ruling:** human, 2026-12-21 on #1240 and 2026-12-22 in trunk §7, for the rule itself; the two
readings above are the implementation's, open to correction in review; and human, 2026-12-27, for the
readable bridged answer. **Amends:** none.
**Supersedes:** the "still open" paragraphs of the three 2026-12-21 entries named above, whose text
otherwise stands. **Related:** #1240, #157, #1132, #1368, #1521, PR #1228, PR #1365,
`docs/trunk-link-layer.md` §5/§6/§7/§8, `specs/003-host-core-engine/data-model.md` §3.

---

## 2026-12-27 — Maintainer ruling on #1356: a backplane that misaddresses its answers is not marked as failing

**Context:** item 3 of the 2026-12-27 "Maintainer rulings on five design choices" entry accepts, as a
cost, that a backplane answering for its modules under its own address "is marked as failing after
three such answers in a row". The red team on PR #1528 (at `a6fdcf6`) showed that this holds only when
nothing else is answered in between. In service the backplane's own status polls are, and each one
resets its run of failures (trunk §7), so neither the backplane nor the module is ever reported.

**Choices put to the maintainer:** (a) leave the backplane's state alone and cover the fault with the
warning #1534 plans; (b) stop counting its own polls as proof that it works, so that it is marked;
(c) charge the module.

**Ruling:** human, 2026-12-27: (a). It matches the ruling of the same day on #1240, where a backplane
whose own answers are unreadable is left in its state too. (b) departs from trunk §7, where a valid
response ends the run. (c) blames a module that is not at fault. **Accepted cost:** until #1534, the
application sees each refused Get or Set fail and `misaddressed_answers(src)` rise, and no
`LifecycleEvent` names a device. A module whose `IDENTIFY` answers are refused is not discovered, and
that is not reported either.

**Claim labels:** no report of either party over nine refusals with answered polls between is
**demonstrated by** `#1356: a refused answer is no silence of the module's ...`. Refusals with nothing
answered between them do reach SUSPECT: **demonstrated by** `#1356: refused answers are failed
transactions ...`.

**Amends:** the "Accepted cost" sentence of item 3 of the 2026-12-27 "Maintainer rulings on five design
choices" entry. The rest of item 3 stands. **Supersedes:** none. **Related:** #1356, #1534, #1240,
#1074, PR #1528, `docs/trunk-link-layer.md` §7 and §8, `docs/protocol-l3.md` §3.

---

## 2026-12-26 — #1348: how deep §8a's reserve is, and which kinds may use it

**Context:** the 2026-12-22 entry "Maintainer rulings on the f3-core backlog", item 15, rules that
one lifecycle ring stays but "module events cannot fill the last slots, which are reserved for
health and presence notices". It gives no number and no list of kinds. #1348 recommended both and
asked for them to be confirmed. The implementation takes the list as recommended and a smaller
number.

**Question 1: how many slots?** Implemented: `kLifecycleReserveSlots = LIMIT_max_nodes / 16`, which
is 8 of 128. #1348 recommended `LIMIT_max_nodes / 8` (16). That value breaks two existing cases in
`tests/unit/test_core_discovery.cpp`: `R-06: a standing node-id shortage is reported once per slot,
and the presence events behind it are still delivered` and `reconcile_slot_map: a hostile slot_count
is clamped to LIMIT_bp_slot_map_max_slots and the starved slots are reported with the backplane and
slot`. `NodeIdPoolExhausted` is not a reserved kind, one sweep of a full slot map can owe 232 - 112 =
120 of those notices, and both cases require all 120 from one sweep. A reserve of 16 leaves 112
slots for them (demonstrated: with `/ 8` both cases fail with `112 == 120`, and nothing else in the
suite fails). A reserve of 8 leaves exactly 120, so 8 is the largest depth that keeps those
assertions, and an agent may not weaken them (OPERATING-POLICY §2).

What the depth buys: no run of `ModuleEvent`s, of any length, takes the last 8 slots. That holds by
construction of `CoreEngine::lifecycle_admissible()`, the only test `enqueue_lifecycle()` applies
before it pushes, given that `enqueue_lifecycle()` is the only place `core/` pushes onto that ring
(true of the current contents of `core/`, so a control and not a guarantee). It is demonstrated by
the `#1348: ...` cases in `tests/unit/test_core_callback_queue.cpp` and
`tests/unit/test_core_events.cpp`.

What no depth can buy: "no health notice is ever lost". A mass departure can owe one `NodeRemoved`
per module in a single `run_superframe()`, so more reserved notices than there are free slots still
overflow the ring, and the surplus is counted. `NodeSuspect`, `NodeOffline` and `NodeRecovered` are
the exception, because #1066 re-offers them until they land.

**Question 2: which kinds are reserved?** Implemented as #1348 proposed: the three presence kinds
(FR-017), the eight health and bus kinds (FR-022, R-03), and `NodeEventFault` with
`NodeEventFaultCleared`. The other thirteen kinds are refused inside the reserve, not only
`ModuleEvent`, because the ruling says what the slots are for as well as what may not fill them. The
event-fault pair is the judgement: FR-026 calls the fault "separate from FR-022's health
transitions", so leaving it out is defensible. It is in because a flood would otherwise suppress the
report that it is a flood.

**Recommendation:** ratify both as built. To have 16 slots, a maintainer would also need either to
make `NodeIdPoolExhausted` a reserved kind or to authorise a change to the two cases named above.

**Ruling:** human, 2026-12-27: both ratified as built. The depth is 8 slots, and the event-fault pair is
reserved. The reserve itself was ruled on 2026-12-22.
**Amends:** `specs/003-host-core-engine/data-model.md` §8a and
`specs/003-host-core-engine/contracts/core-cpp.md`, in the same commit as the code. **Supersedes:**
none. **Related:** #1348, #1113, #1066, #1061, #983, #1005, #952, spec FR-016, FR-017, FR-022,
FR-026.

---

## 2026-12-27 — #1431: the yield after a refused channel switch, as applied

**Context:** item 5 of the 2026-12-26 "Maintainer rulings on eight open design choices" entry says
that after a refused channel switch, pending events go before that module's next switch. The
2026-12-22 "#1112, gap 3 applied" entry had called "the switch ring cannot starve the event ring
indefinitely" true by construction. That held for what the ring contains, not for its refill.

Item 4 of the "2026-12-27 — Maintainer rulings on five design choices (#1341, #1356, #1431, #1520,
#1521)" entry says how long it waits: only for the events already queued when the switch was refused.

**What was built.** Every queued event carries a number that counts up. A refusal stores the next
number on the module, so the events with a lower one are exactly those queued at that instant. In
each demand phase the module's next switch is passed over if the event that would go out **in that
phase** is one of them. Otherwise it takes its turn in the ring. While it is queued, each other module
sends at most one switch ahead of it, wherever it stands in the ring. The mark goes when that switch is issued, and when the node id is
released (FR-010).

**Why numbers and not a count of drains.** A count taken at the refusal goes wrong when one of those
events cannot be sent (its node is faulted, backed off or gone): a later event would use up its place,
and the retry would have waited for an event the ruling lets it pass. Only events that can go out are
waited for, because waiting for the others would hold the retry for nothing.

**The yield is to the event and to nothing else.** "The event that would go out in that
phase" includes the FR-020 floor: in the superframe after an event drain the floor defers the event ring
behind the non-event work, so passing the switch over there would let a descriptor chunk, an
`IDENTIFY` or a parameter set precede it — which item 5 does not authorise (it names pending events)
and FR-011's position for the switch ring puts behind it. A floor superframe therefore issues the
switch. The event is not held by that: `event_floor_defers()` is true for exactly one superframe
after a drain, so the event ring still has every second demand phase at worst, which is the floor's
own guarantee. This is the review round 1 red-team finding at `7a8f4f9` (a prior head of PR #1529),
where the yield did not read the floor; **demonstrated by** the case named below.

**Another module goes past a queued retry only once.** Two red-team passes on PR #1529 found the same
hole. A phase that sends another module's switch sends no event, so it brings the retry no nearer, and
a module whose switches keep settling could fill every phase: after 512, neither the retry nor the
event had gone out. At `df77d8a` that took one other module. At `17a2275` it also took FR-028: demotion
moves the retry behind the others in the ring, and the once-only rule looked only at retries it had
already met. The rule now looks at the whole ring first, and holds for every queued retry, with an
event to wait for or without one. Counting each pass-over against the retry was considered and not
taken: one other module's switch would use up the wait for one event, and the retry would then go
before that event, against item 5 of 2026-12-26. A burst of switches for **different** modules keeps
the 2026-12-22 order. The cost: a module's second switch waits until every retry that was queued when
it sent its first has gone.

**The bound on a retry's wait**, from the moment it is accepted: at most one demand item for each event
queued at the refusal, and one for each other module. Each interaction, and what the claim rests on:

| interaction | does the bound hold? | what shows it |
|---|---|---|
| the refused module is demoted | yes | `#1431/FR-028: ...`; the combinations case |
| the event's module is demoted | yes: the event is waited for only while it is the next one out | `#1431: a retry waits for the events queued ...`; the combinations case |
| the other module is demoted | yes | the combinations case |
| a FR-020 floor superframe | yes: the retry does not give way in it | `#1431/FR-020: ...`; the combinations case |
| the event's module is faulted or backed off | yes: its event is not waited for | `#1431: a yielding switch gives way only ...`; the combinations case |
| the budget refuses the event or the retry | yes: it keeps its place, and a superframe's first item always fits | `#1431/FR-005: ...`; the combinations case |
| the refused module is released and enrolled again | the retry is gone, and the new enrolment owes no wait | `#1431/FR-010: ...` |
| another module is released and enrolled again | it may go past once more each time, so the count grows with the enrolments | by construction (the record is reset); no test |
| several retries queued at once | yes, for each of them | the combinations case, up to 3; by construction beyond that |

"The combinations case" is `#1431: the bound on every retry's wait ...`, three cases that together walk
2304 combinations of the rows above except the two on enrolment. A bus fault stops all demand items, so it stops the retry too.

**The refill stays bounded.** Before the change, two modules that answer every switch `ERR_BUSY`, each
retried at once, left a pending event with no GET_EVENT in 64 superframes. An event that arrives
after the refusals can now go after the retries already owed, but each of those is refused with the
event queued, so the module's next one waits for it. While the event is the next one out and can be
sent, it is passed by at most **one switch of each looping module**. The exception is a FR-020 floor
superframe, in which no switch gives way; the floor never holds two superframes in a row. Measured
2026-12-27, with no floor and no demotion, from the poll that reported the event to its GET_EVENT:

| looping modules | switches ahead of the event | superframes | armed to delivered |
|---|---|---|---|
| 2 | 2 | 1 | 8490 us |
| 111 (every other module id) | 111 | 56 | 179840 us |

Both are over SC-002's 8000 us. SC-002 excepts a delivery that waits behind a queued switch burst
(#1407), and a burst of 111 first switches already costs 54 superframes. A demoted module's event also
waits for the others' (FR-028), as before. **One** looping module did not starve the event even before
the change: the engine issues its next item before the application hears of the refusal.

**The retry's longest wait.** Measured 2026-12-27 on a full rig, all 112 modules with an event queued
at the refusal and more arriving without end, from the refused SELECT_CHANNEL to the retry's:

| event answers | event drains waited for | superframes | time |
|---|---|---|---|
| empty | 112 | 56 | 168850 us |
| longest payload | 112 | 112 | 361420 us |
| longest payload, slowest legal start | 112 | 113 | 429190 us |
| the same, and a switch asked of each of the 111 other modules | 112 | 224 | 787400 us |

**Accepted by the maintainer on 2026-12-27** (item 4 of the rulings entry quotes both
figures): with every module's event queued at once, the wait is still about 0.4 s, the size the ruling set out to avoid, and about 0.8 s if every other module is also asked to switch
at that instant. It is now paid only for events that were there first and for one switch of each other
module, and a backlog that never ends no longer adds to it. Link retries were not part of the rig and
would lengthen it.

**What it does not bound.**

1. **With no retry queued, nothing changes.** A module whose switches keep settling is served ahead of
   every event for ever, and ahead of a demoted module's ordinary, never refused, switch for ever.
   Both were there before #1431: on `main` at `c51c124`, a scratch run of 512 demand phases sent
   neither. #1431 neither causes nor closes them.
2. A demoted module's event waits for the others' events (FR-028), however many come, as before.
3. A module's switch that settled or timed out also frees the module for another switch at once,
   and earns no yield. The maintainer confirmed on #1431 that the ruling covers a refused switch
   only. The timeout route was not measured here.
4. A burst of first switches for different modules still goes ahead of every event, as ruled on
   2026-12-22. The pins are unchanged: 3 superframes behind 12 switches, 54 behind 111.

**Claim labels (CLAUDE.md rule 11).** The order, the refill bound, the per-module scope, the wait
for earlier events only, the same-phase issue with no issuable event, the floor superframe's issue ahead of the
non-event rings with its superframe figure (`#1431/FR-020: a retry is not passed over in a floor
superframe ...`), and the clearing on issue and on release are each **demonstrated by** a `#1431:
...` case in that file. That a settled or timed-out switch earns no
yield is **by construction** (one statement sets the mark, in the refusal path) and, for the timeout,
demonstrated by "#1431: the yield is spent when the retry is issued ...". The bound on the
retry's wait is **by construction**, argued at `drain_channel_switches()` in `core/core_engine.hpp`, and
**demonstrated by** the cases in the table above for the combinations they list, not for all. No
rig-level scenario was added: `tests/scenarios/SCHEMA.md` does not exist and scenarios are only linted at this head.

**Ruling:** human, 2026-12-26 ("Maintainer rulings on eight open design choices", item 5) and
2026-12-27 ("Maintainer rulings on five design choices", item 4); this entry applies both. And human,
2026-12-27, on the turns of #1352: in its module's turn a retry still gives way to that module's older
event, so for N unreachable modules it may need 6N turns, where #1352's entry gives 3N for each kind of
demand. Accepted, because it follows item 5: waiting events go first.
**Amends:** the third claim label of the 2026-12-22 "#1112, gap 3 applied" entry, as
stated under Context. **Supersedes:** none. **Related:** #1431, #1112,
#1123, FR-010, FR-011, FR-020, SC-002, R-07.

---

## 2026-12-27 — #1461: the owed presence event as built, and two sentences of `contracts/core-cpp.md` it leaves behind

**Context:** item 6 of the 2026-12-26 "Maintainer rulings on eight open design choices" entry rules
that a module's health reports wait until its presence has been reported, and that a presence notice
the delivery ring refuses is kept owed and offered again. Recommendation (a) of the 2026-12-19 "T043
(#714), review round 1: liveness events for a node no presence event ever announced" entry said "a
node already announced". What was built then tested whether the node had *reached* `Discovered`. It is
read here as "the application has been told", which is what item 6 says.

**What was built.** `CoreEngine::offer_presence()` records whether the ring took the event
(`NodeRecord::presence_owed`). `reoffer_presence()` offers an owed one once per superframe, ahead of
the owed health reports, and `report_node_health()` offers nothing for a node while its presence event
is owed. The four `Discovered` gates are unchanged.

Choices item 6 does not state:

1. **A refused presence event is still counted, once.** The alternative is the health reports' rule,
   which counts nothing. It was not taken because an owed presence event can be lost: if the module
   leaves first, the event is dropped with its record. Not counting it would hide that loss. The cost
   is that `dropped_lifecycle_deliveries()` can count a presence event that arrives later, as it
   already can a `NodeIdPoolExhausted`. The §8a sentence "Drop-newest, and its counting, are
   unchanged for every other kind" stays true.
2. **`NodeRecord::ever_discovered` now means "the application has been told of this id".** It was
   "this id has reached `Discovered`". Otherwise a module whose first presence event was refused, and
   which left and came back, would be announced as `NodeRediscovered` to an application that had never
   heard of it.
3. **An owed presence event does not outlive the module's stay in its slot.** `NodeRemoved` is
   untouched and still reported in every case. So an application can still receive a `NodeRemoved` for
   an id it was not told of, as already ruled.

**Question — may `specs/003-host-core-engine/contracts/core-cpp.md` be amended to match?** Agents do
not edit `contracts/`. Two sentences are affected:

- In the `reconcile_slot_map()` block, "depending on whether this node id has ever reached Discovered
  before" is no longer exact (choice 2). **Recommended wording:** "depending on whether the
  application has been told of this node id before (#1461)".
- In the comment on the per-ring counters, nothing is false, but presence is not mentioned.
  **Recommended addition**, after the sentence on health reports: "A refused presence event
  (`NodeDiscovered`, `NodeRediscovered`) is counted once and is also owed: it is offered again until
  it lands or its module leaves, and a re-offer is never counted (#1461)."

**Not covered.** Only the three health kinds wait. A `ModuleEvent`, a `ChannelSwitch*` report or any
other kind that names the node can still be delivered ahead of its owed presence event. The issue put
those out of scope.

**Claim labels (CLAUDE.md rule 11).** That no health report for a module is enqueued ahead of its
presence event is **by construction** of `report_node_health()`, given that it is the only function
that enqueues those three kinds, which is true of the current contents of `core/` and not a
guarantee. That order, the single count, the kind delivered and the re-offer at both ends of the
module address range are each **demonstrated by** a `#1461: ...` case in
`tests/unit/test_core_lifecycle.cpp`. `tests/scenarios/f3-presence-report-owed.yaml` is lint-only until
F4's runner exists and demonstrates nothing yet.

**Ruling:** PENDING — human, on the two wordings and on choices 1 to 3. The behaviour item 6 rules is
built meanwhile. **Amends:** none by itself; the `data-model.md` §3, §7 and §8a and `research.md` R-04
amendments ride with this entry's PR. **Supersedes:** none. **Related:** #1461, #1066, #1061, #1353,
#1348, #1451, spec US5 AS1/AS4, FR-017, FR-021, FR-022.

---

## 2026-12-27 — #1367: what bounds a node that sends only messages that are not answers

**Context.** `docs/protocol-l3.md` §3.1 (amended 2026-12-22, ruling item 11) says that a message with
flags bit0 clear "is not a response and is not read as an answer", and that a response carrying the
request's own opcode with bit1 set is malformed — "the host treats it as a failed request with no
error code and does not interpret its payload". #1367 applies both rules wherever host-core reads an
answer: such a message resets no `ERR_BUSY` budget, is no valid response, and its payload is not
read. That closes the evasion the issue is about — one such message per budget window no longer hides
a node that is otherwise always busy.

**The question.** Trunk §7 does not name this class. Its "Undecodable answers" bullet covers an
answer "from which no L3 message can be read", and one *can* be read from these. So what, if
anything, bounds a backplane that is ENROLLED and from then on sends **nothing but** such messages?

**Options:** (a) leave it unbounded. (b) Count these messages in §7's undecodable run, so that
`link_trunk.suspect_after_failures` of them in a row are one failed transaction. (c) Make each one a
failed transaction in its own right.

**Default taken: (b)**, as the safe default (CLAUDE.md "proceed only if a safe default exists"), with
the extension of §7's class put for ruling here. (a) was taken in the first cut of PR #1538 and
withdrawn after the red-team round on it: under (a) nothing at all bounded the class, no report
reached L4 (spec FR-022), and one shape **lost a bound it had before #1367** — an `ERR_BUSY` with
bit0 clear used to count against the busy budget, so a node sending only those was backed off and
went OFFLINE. Losing a bound is not a cost this PR may accept on a human's behalf. (c) is the reading
closest to §3.1's own word "failed", but it would be stricter on a node that did send something than
§7 is on pure garbage, and §7's *rate* for an answer the host can make nothing of was ruled only days
earlier (#1240): `suspect_after_failures` in a row are one failed transaction. (b) adopts that rate.

**What (b) costs, stated plainly, because the human is being asked to ratify it:** §7's run now
counts two classes, not one, so `BusyState::undecodable_run` covers both. A ruling for (a) or (c)
would change `account_busy()`'s non-answer arm and the cases named below; a ruling for (b) should add
the class to §7's bullet. Either way the bound exists meanwhile rather than being absent meanwhile.
The two classes keep separate *verdicts* (`NotAnAnswer`/`NotAnAnswerRun` vs
`Undecodable`/`UndecodableRun`) so the distinction survives the ruling; only §7's counter is shared,
and it is shared because two counters can be alternated for ever (an undecodable answer, then a
non-answer, then an undecodable answer …) and neither run would ever complete.

**Readings made where the text is silent**, each open to correction in review:

1. §3.1's "the host treats it as a failed request" is honoured, at the eight sites that have no
   application-visible outcome, as §7's failure accounting at #1240's rate — not as one failed
   transaction per message. The parameter path keeps the application-visible form the sentence's
   "with no error code" names (`param_failure(kParamFailureNoErrorCode)`), unchanged by #1367. This
   is the (b)-vs-(c) question above and the one most in need of a ruling.
2. Such a message is no "readable answer" that ends a run of undecodable ones: §3.1 takes it out of
   the class "answer" altogether, so §7's "with no readable answer between them" is not satisfied by
   one. Under (b) it does not merely fail to end the run — it advances it.
3. An `OP_ERROR` with no body stays in the undecodable class whatever its flags say. Judging the
   flags first would have let a node leave §7's bound by clearing one bit.
4. Bit1 on an opcode that is neither the request's own nor `ERROR` is still an answer. §3.1 does not
   speak of it.
5. The transaction still *happened* at L2. Its duration is still measured and charged to the budget
   (spec FR-027), and a backplane's own such message still closes the bracket round a module's
   silence, exactly as an undecodable one does. `settle_bridged_silence()` is unchanged.
6. An id with no `BusyState` record has no run to count, and such a message is charged neither way
   for it — in particular it must not ENROL an address. This differs from the undecodable arm's
   `Untracked`, whose credit is the inherited weakness #1521 records.

**Claim labels (CLAUDE.md rule 11).** That such a message resets no busy count, ends no back-off,
clears no exhaustion, recovers nobody and is not the undecodable verdict is **demonstrated by** the
`#1367` cases in `tests/unit/test_core_busy_budget.cpp`; so are readings 2, 3 and 6. That a node
sending nothing but these reaches SUSPECT on its 9th and OFFLINE after the dwell — the `ERR_BUSY`
with bit0 clear included — is **demonstrated by** `#1367 ...: a node answering nothing but messages
that are not answers reaches SUSPECT on its 9th and OFFLINE after the dwell ...`, and that
alternating the two classes is bounded by `#1367 ...: alternating an undecodable answer with one that
is not an answer is bounded ...`. That only a node breaking §3.1 can be charged is **by construction**
of `reads_as_answer()`, which is false only for a message lacking bit0 or carrying the request's own
opcode with bit1 — neither of which a conforming answer is. Readings 4 and 5 are **by construction**
of the diff and have no case of their own.

**Ruling:** human, 2026-12-27: (b). Three such messages in a row are one failed transaction, in the same
run as undecodable answers. This holds for a trunk node's own answers. A module's completed run, of
either class, is #1521's. Reading 4 is not ratified: a follow-up issue takes it up.
**Amends:** `docs/trunk-link-layer.md` §7 "Undecodable answers", in the same PR. **Supersedes:** none.
**Related:** #1367, #1240, #1521, #1534, #999, #992, PR #1365, PR #1538,
`docs/trunk-link-layer.md` §7, `docs/protocol-l3.md` §3.1,
`specs/003-host-core-engine/data-model.md` §3.

## 2026-12-28 — the code review's timeout is raised to 45 minutes

**Context:** the 2026-09-14 gate-budgets ruling (#153 items 1-2) set `review_timeout_minutes: 30`. On
2026-12-27 that limit cut 3 of 29 full code reviews, and 2 more finished after 27 and 29 minutes
(**measured**: the durations of the `review` jobs in the last 40 runs of `claude-review`, leaving out
the runs that a new push cancelled earlier). A review that is cut gives no verdict and has to be run
again whole.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent):
`review_timeout_minutes: 45`. The other four budgets stay as ruled on 2026-09-14, and so does the value
an unreadable config falls back to, 30. **Accepted cost:** a stuck review can run 15 minutes longer.
**Amends:** the 2026-09-14 ruling, for this one key. **Supersedes:** none. **Related:** #153,
`docs/GOVERNANCE.md` section 4 "Gate budgets", whose text describes the fallback and stays correct.

---

## 2026-12-27 — #1511: the turns between discovery and the parameter ring as built, what each side waits, and three things left to a human

**Context:** item 8 of the 2026-12-26 "Maintainer rulings on eight open design choices" entry gives
discovery a floor against parameter traffic, option (a) of the three on #1511: (a) turns at the first
demand slot, in the shape of the FR-020 floor; (b) the IDENTIFY scan always ahead of the parameter
ring; (c) a cap of one operation per superframe. The maintainer's comment on the issue adds that "a
discovery pass" means the descriptor recovery sweep, the stalled-read retry and the IDENTIFY scan. The
item rules no figure and asks for the delay on both sides. The 2026-11-24 floor entry had rejected a
floor for discovery alone because a parameter burst is finite. That is true, and the figures below are
what finite meant.

**What was there.** `issue_non_event_demand()` called `drain_params()` before all three passes, and an
operation that was issued, or refused by the budget, ended the call. So no IDENTIFY went out while an
operation was queued, **by construction**.

**What was built.** The three passes and the parameter ring take turns at the first slot the
descriptor chunks leave, one superframe each. The side that leads stays first for that superframe.
Only an issued item counts as a turn, so a refused one is still owed, and a side with nothing to send
gives its turn away. The last turn is remembered as such and not as a superframe number: with events
pending, the FR-020 floor leaves the pair every second superframe, and a rule of the floor's own form
("the superframe after yours") would then never apply.

**What each side waits.** Superframes from the one the slot became occupied in, a backlog of
SET_PARAM for eight other modules, `T_poll` = 2000 us each. **Measured** by `US1 AS3/FR-004/FR-020:
how long a newly occupied slot waits ...` in `tests/unit/test_core_scheduler.cpp`, before at the
commit that added it:

| Descriptor | Backlog | Module `Discovered`: before | now | Last operation sent: before | now | Longest gap between operations: before | now |
|---|---|---|---|---|---|---|---|
| smallest, 2 chunks | 0 | 1 | 1 | - | - | - | - |
| | 1 | 2 | 1 | 0 | 2 | 0 | 2 |
| | 8 | 5 | 1 | 3 | 5 | 1 | 2 |
| | 40 | 21 | 1 | 19 | 21 | 1 | 2 |
| | 128 | 65 | 1 | 63 | 65 | 1 | 2 |
| largest, 2048 bytes, 37 chunks | 0 | 36 | 36 | - | - | - | - |
| | 1 | 37 | 36 | 0 | 37 | 0 | 37 |
| | 8 | 40 | 36 | 3 | 40 | 1 | 37 |
| | 40 | 56 | 36 | 19 | 56 | 1 | 37 |
| | 128 | 100 | 36 | 63 | 100 | 1 | 37 |

The "now" figures are for a turn that falls to discovery at once. If discovery had the last one, the
module waits one superframe more; the same case asserts that bound at every depth. The figures first
filed on #1511 (195, 3197, 4000) are 10 us steps of another harness and not superframes.

**Question 1 — may a descriptor read in progress keep holding the backlog?** Item 8 says that neither
side waits for the other to finish, and also that R-07's ring order is otherwise unchanged. In that
order a chunk goes ahead of the parameter ring, so once a module has answered IDENTIFY its whole
descriptor goes first: 37 superframes (74 ms) above. Two modules that arrive together hold the backlog
twice, with one superframe of operations between their reads (**demonstrated by** `#1511/R-07: ...`).
A module that answers in `module_bus_chunk` pieces needs 74 reads, and `desc_read_attempt_budget` lets
one read take 128; neither delay is measured. Before #1511 the backlog did not meet this, because the
IDENTIFY that starts the read came after it. **Built:** the ring order, as the ruling's list of three
passes reads. **Recommendation:** keep it. Counting a chunk as discovery's turn should bring the gap
down to about 2 superframes and about double the time to discover a module during a burst (an estimate,
not run), and it changes R-07's ring order, which item 8 says it does not.

**Question 2 — the stalled-read retry and the IDENTIFY scan no longer alternate by superframe parity.**
Option (c) of the 2026-09-28 entry "T022 (#693): deprioritising a stalled `READ_DESC` behind the
IDENTIFY scan means never, because that scan never empties" is still pending. It rests on both parities reaching those passes. Turns in every second
superframe have one parity, so one pass got all of them: a module nobody could read got no retry at
all beside one that never answered IDENTIFY (**demonstrated**: `#1511/US1 AS3: with one demand item to
a superframe ...` fails with the parity rule put back). **Built:** the one that did not issue last goes
first, and parity decides only before either has issued. The FR-020 floor could already leave those
passes one parity without any parameter traffic; that follows **by construction** and was not run.
**Recommendation:** ratify, with option (c) read this way.

**Question 3 — `spec.md` FR-020 owes a sentence.** Agents do not edit it. **Recommended wording,**
after the floor's text: "Within the non-event work, while discovery work (an IDENTIFY, or a
descriptor-chunk read that is not already queued) and parameter operations are both pending, they MUST
take turns at the first demand slot that queued descriptor chunks leave, so that neither leads two
such superframes running (#1511)." User Story 1 AS3 could also name a parameter backlog beside a slot
that does not answer.

**Not covered.** A demotion (FR-028) of the new module or of the backlog's targets was not part of the
measurement. The order in the fallback pass and in a turn for an unreachable module (#1352) is the same
between the two, **by construction** of the shared function, and no case runs it with both pending.
`tests/scenarios/f3-param-backlog-discovery.yaml` is lint-only until F4's runner exists.

**Ruling:** human, 2026-12-26 (item 8 of the entry named above) for the turns; PENDING — human, for
questions 1 to 3. **Amends:** none by itself; the `research.md` R-07 and `data-model.md` §6 amendments
ride with this entry's PR. **Supersedes:** none. **Related:** #1511, #1455, #1352, #1322, the two
2026-11-24 FR-020 floor entries, the 2026-09-28 T022 entries, spec US1 AS3, FR-004, FR-020, R-07.

---

## 2026-12-28 — #1511: the turns between discovery and the parameter ring, RATIFIED

**Context:** the 2026-12-27 entry "#1511: the turns between discovery and the parameter ring as built,
what each side waits, and three things left to a human" left three questions pending. The maintainer
answered them in session on 2026-12-28, each as recommended.

1. **A descriptor read in progress keeps holding the parameter backlog.** R-07's ring order stands. The
   wait measured there is accepted: 37 superframes (74 ms) for the largest descriptor at R-09's chunk
   size. The two waits that entry lists as not measured are still not measured.
2. **The stalled-read retry and the IDENTIFY scan alternate by which issued last.** Superframe parity
   decides only before either has issued. Option (c) of the 2026-09-28 entry "T022 (#693):
   deprioritising a stalled `READ_DESC` behind the IDENTIFY scan means never, because that scan never
   empties" is read this way.
3. **`spec.md` FR-020 gains the recommended sentence,** word for word, in this entry's PR. User Story 1
   AS3 is not changed.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent). **Amends:** `spec.md`
FR-020. **Supersedes:** the PENDING status of questions 1 to 3 in the 2026-12-27 entry named above.
**Related:** #1511, #693, FR-020, R-07.

---

## 2026-12-28 — #1521: a module's run of answers that no answer can be read from, as built

**Context.** The 2026-12-26 "#1240: a node that answers nothing but undecodable frames is bounded ..."
entry says under "Not covered" that a *module* which sends nothing else behind a healthy bridge is
still unbounded. This entry records how that was closed. It makes no ruling.

**The rulings applied.** Item 1 of the 2026-12-27 "Maintainer rulings on five design choices" entry:

> a module's completed run of undecodable answers is one failed transaction of that module's own. It
> is scored as an exhausted `ERR_BUSY` budget is (`ModuleEvidence::Unreachable`) [...] It is never
> charged to the backplane. Accepted cost: a noisy connection could get a good module reported as
> failing.

And the 2026-12-27 "#1367: what bounds a node that sends only messages that are not answers" entry,
whose ruling says: "A module's completed run, of either class, is #1521's." The maintainer repeated on
#1521 that the rule should cover both verdicts.

**What was built.** One condition in `CoreEngine::complete_request()`: for a discovered module, the
answer that completes a run (`UndecodableRun` or `NotAnAnswerRun`) is `ModuleEvidence::Unreachable`.
Everything else was there already: the count (#1240, #1367), the thresholds and the dwell (R-03). No
field, constant or event was added.

**What restarts the run**, since the rulings leave it to trunk §7 and to item 2 of the 2026-12-22
"Maintainer rulings on the f3-core backlog" entry:

- Proof of life (that item's allowlist, or any answer that is not an `ERROR`) restarts the run and
  clears the module's failures.
- A neutral readable answer restarts the run and leaves the failures and SUSPECT as they were.
- A timeout or a CRC failure does neither. It is attributed by the bridged-silence rule (item 3 of the
  same 2026-12-22 entry), so the two charges are for different transactions.

**One of #1521's criteria is not met as written.** It says that a neutral readable answer leaves the
busy count, the interval and the exhausted flag unchanged, and names `ERR_INTERNAL`. Under the
2026-12-21 ruling on #157 any valid answer other than `ERR_BUSY` resets all of them, and an `ERR_BUSY`
adds to the count. That ruling is older, is out of #1521's scope, and was left alone. What holds, and
is tested, is that the *unreadable* answers leave all of them unchanged.

**Not covered.** An unreadable bridged answer for an id with no record of its own is still credited to
the backplane as an answer (`BusyVerdict::Untracked`; reading 6 of the #1367 entry calls it the
weakness "#1521 records"). #1521's text does not cover it: with no record there is no module to charge.
No current call site can produce it, which is a control on the contents of `core/` and not a guarantee.

**Claim labels (CLAUDE.md rule 11).** Healthy after the 8th and SUSPECT on the 9th, one failure per
completed run, OFFLINE at the dwell and not one microsecond earlier, both classes and their
alternation, what restarts the run, the backplane neither charged nor credited, and the unchanged
cascade are each **demonstrated by** a `#1521` case in `tests/unit/test_core_evidence.cpp`; one drives
the real scheduler and `link::Master`. That one unreadable answer is counted for one party only is **by
construction**: `account_busy()` advances the run of the id the request named and no other. That no
file under `link/` changed is **by construction** of the diff. The rig-level outcome in
`tests/scenarios/f01h-module-undecodable-forever.yaml` is **not demonstrated**: that file is lint-only
until F4's runner exists.

**Ruling:** human, 2026-12-27, in the two entries named above. **Amends:** none by itself; the
`research.md` R-03 and `data-model.md` §3 amendments ride with this entry's PR. **Supersedes:** the
"Not covered" paragraph of the #1240 entry as far as it says such a module is still unbounded, and
"Not built yet" in item 1 of the "five design choices" entry. **Related:** #1521, #1240, #1367, #1074,
#1350, #157, #1534, `docs/trunk-link-layer.md` §5, §7 and §8, `docs/protocol-l3.md` §3.1, spec FR-022.

---

## 2026-12-28 — #1396: an answer under another request's opcode is not proof that a module is alive

**Context.** The 2026-12-19 entry "T043 (#714), review round 1: `ERR_UNKNOWN_TARGET` is 'unknown
param/channel' ..." lists as `Alive` "any non-`ERROR` answer (only the module can produce an
`IdentifyResp`, a descriptor chunk or a parameter value)". `research.md` R-03 and the #1521 entry above
("or any answer that is not an `ERROR`") repeat it. The reason given holds only for the answer the
request asked for. Nothing compared the two opcodes, so an `IDENTIFY` answer to a `GET_EVENT` revived a
delivered `NodeOffline`. The 2026-12-22 ruling (item 2, #1350) is about `ERROR` codes and does not
speak of this case; item 1, which the 2026-12-19 entry's ruling line points to, speaks of the
`Discovered` gate.

**Question.** What does a module-addressed answer prove when its opcode is neither the request's own
nor `ERROR`?

**Options:** (a) nothing: it advances no failure count and clears none. (b) The module is alive, as
before. (c) It counts as a failed transaction of the module's.

**Recommendation and default taken: (a)**, which is what #1396's acceptance criteria state.
protocol-l3 §3.1 defines each response for its own opcode, so this is no conforming answer to the
request, and CLAUDE.md rule 7 ignores what is not understood. (c) would charge a module for a frame
that names neither party.

**What (a) leaves as it was.** `account_busy()` still takes such an answer as trunk §7's valid
response: it resets the node's `ERR_BUSY` budget, restarts its run of unreadable answers and credits
the backplane. Existing `#157` cases pin that, and #1540 holds the neighbouring question for the
error-flagged shape. A module that sends nothing but such answers is therefore bounded by nothing: it
is never reported SUSPECT. Before this change it was reported live, so no bound is lost. This is
conformance and no control on a hostile backplane, which can forge the right opcode
(`docs/THREAT-MODEL.md` §4.1).

**Claim labels (CLAUDE.md rule 11).** That only the request's own opcode and `ERROR` are evidence,
over all 256 opcode values and all six module-addressed requests, and that a foreign opcode leaves a
delivered `NodeOffline`, the failure count and a held silence as they were, is **demonstrated by** the
two `#1396` cases in `tests/unit/test_core_evidence.cpp`; that it restarts the run of unreadable
answers, by its row in the `#1521 ...: a NEUTRAL readable answer ...` case there.
`tests/scenarios/f3-bridged-opcode-not-alive.yaml` is lint-only until F4's runner exists and
demonstrates nothing yet.

**Ruling:** PENDING — human, on (a). **Amends:** `specs/003-host-core-engine/research.md` R-03, in the
same PR. **Supersedes:** the quoted `Alive` clauses of the 2026-12-19 entry and of the #1521 entry
above, and nothing else in either. **Related:** #1396, #1350, #1367, #1403, #1452, #1521, #1540,
PR #1377, `docs/protocol-l3.md` §3/§3.1, `docs/trunk-link-layer.md` §7/§8.

---

## 2026-12-28 — the "not yet implemented" notes of trunk §6 and THREAT-MODEL §6 are brought up to date

**Context:** the 2026-12-23 entry "#1127: the round-robin regime has landed, so two implementation-status
notes now read backwards" proposed both edits. Since then #157, #158, #160 and #161 have turned out to be
in the same position: the threat model listed them as document text, and `core/` implements them. The
2026-12-28 converge audit (#1551, finding A) found this.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): correct the notes. Only the
statements of what is built change, and no rule, bound or accepted risk. The trunk §6 sentence is a
shortened form of the one proposed on 2026-12-23. **Still open:** the wording of the staleness bound
itself (the 2026-12-23 and 2026-12-26 entries on #1127), which the new sentence points to.

**Added to the threat model's list:** two host-side controls it cites and `core/` does not have, found by the
reviews of this change: the 16-slot cap with its per-backplane node-ID quota (§4.2), and the retired
event-rate budget (§4.5; #1551, finding B). They are disclosed there, not decided.

**Amends:** `docs/trunk-link-layer.md` §6 (last sentence), `docs/THREAT-MODEL.md` §6. **Supersedes:** the
pending status of the entry named above. **Related:** #1551, #1127, #157, #158, #160, #161.

---

## 2026-12-28 — #1511: a turn the budget refuses goes to the other side for that superframe

**Context:** discovery and the parameter ring take turns at the first demand slot the descriptor chunks
leave (the 2026-12-27 and 2026-12-28 "#1511: the turns between discovery and the parameter ring ..." entries). As
built, a leader whose item did not fit in the superframe's budget ended the demand phase, and the turn
stayed owed. The first item of a superframe is never refused, so this needs something ahead of the pair
in every superframe. A channel switch is that.

**Measured** over 40 superframes with a switch, queued parameter operations and one module that was
never identified, and so is costed at the unmeasured estimate: 0 operations sent, against 40 on the code
before #1511. The review of that PR had suspected it, without a reproducer. Nothing is lost: the
operations go once the switches stop.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): when the side whose turn
it is cannot be fitted in, the other side may go instead. The turn stays owed, as before.
**Demonstrated by** `#1511: a turn the budget refuses goes to the other side for that superframe, and is
still owed`, in both directions.

**Not covered.** While a switch takes the first item of every superframe, a side that never fits behind
it still gets nothing. For a new module that was so before #1511 too (0 IDENTIFYs in the same 40
superframes, **measured**). The maintainer was told and left it: it ends when the switches do.

**Amends:** the 2026-12-27 "#1511 ... as built" entry, for the refused turn; `spec.md` FR-020, with the
wording the maintainer approved in session on the same day; `research.md` R-07 and `data-model.md` §6. All
in this entry's PR. **Supersedes:** none. **Related:** #1511, #1548, FR-020, R-07.

---

## 2026-12-28 — #1362: one filler per descriptor cache entry, as built, and a filler that may be sent nothing

**Context:** item 2 of the 2026-12-26 "Maintainer rulings on eight open design choices" entry rules
that one module fills a descriptor cache entry at a time. It left two things to settle: what the
existing tests of the old behaviour may become, and what a waiter does when the module it waits on
can be sent nothing.

**On the tests:** answered by the maintainer on #1362 itself, in its "Amended 2026-12-27
(maintainer)" section, which carries the wording. Cited here, not restated: recording a decision is
the maintainer's act and not an agent's (`docs/GOVERNANCE.md` §1), so this entry asks only the
question below. *(Restated here when first written in #1550; moved back to the issue in review-fix 1
of that PR, which found the transcription was a ruling recorded by an agent.)*

**What was built:** a cache entry records the node that claimed it (`DescriptorCacheEntry::
filler_node`). Only that node is sent `READ_DESC` for it and only its answers are written to it. A
rejected or abandoned read affects that node alone, and its waiters start again from `IDENTIFY`. The
outcomes are tabled in `specs/003-host-core-engine/data-model.md` §5.

**What the accepted cost comes to.** A twin that answers `ERR_BUSY` for ever holds an honest module for
**116 s** (measured 2026-12-28 in a scratch run: 61,164 superframes until the honest module was
`Discovered`). The twin's 128 requests take that long because trunk §7 spaces them out. Several such
modules on one key can hold it one after another, so their waits add up (argued, not measured).

**Question — is a waiter also held while the backplane of the module it waits on is SUSPECT or
OFFLINE?** The ruling bounds the wait by protocol-l3 §4's read budget. Since #1352, demand for a module
behind such a backplane is held while anything reachable has work, so it may be sent nothing, its
budget does not move, and the wait would have no bound.

**Options:** (a) treat that read as abandoned: the waiter reads the descriptor itself. (b) Keep
waiting. (c) Give the wait a time limit of its own.

**Default taken: (b)** — the safe default, because it is the ruling read to the letter: it ends a
wait on a read that is *rejected or abandoned*, and an outage is neither. `core/` therefore does
nothing about an unreachable filler, and the waiter goes on waiting. In the test rig that costs 127
superframes, against 3 under (a), where the entry is handed over as soon as the filler's backplane
goes SUSPECT. **Recommended answer: (a)**, and only when the waiter's own backplane is up — if both
are down neither can read, and freeing the entry would only lose the bytes read so far; its cost is
that a read a short outage would merely have paused is made again by another module. (c) needs a
number no document gives. *(The first head of #1550 implemented (a); review-fix 1 dropped it for (b),
because a recommendation in this file is not a ruling and `core/` may not run ahead of one.)*

**Claim labels (CLAUDE.md rule 11).** That only the filler is sent `READ_DESC` for an entry and that
only its answers are written is **by construction** of `resume_desc_read()`, the chunk ring's check and
`on_desc_chunk()`, given that they are the only places `core/` does either (true of its current
contents, not a guarantee). Each outcome in the table is **demonstrated by** a `#1362` or `#1343` case
in `tests/unit/test_core_descriptor_admission.cpp` or `test_core_discovery.cpp`, except a full chunk
ring with a waiter present, which is by construction of the same path. That the waiter waits through
its filler's outage and reads only once the filler's budget is spent is **demonstrated by** `#1362: a
waiter waits out the outage of its filler's backplane ...` and, at the seam, `#1362: a waiter goes on
waiting while its filler's backplane is down ...`. Of the two figures above, 127 was measured in that
first rig and 3 on the earlier head of #1550 that carried (a), which this tree does not. That (b) has
no bound under endless reachable work is **argued** from #1352's hold, not demonstrated.
`tests/scenarios/f7-descriptor-cokeyed-forger.yaml` is lint-only until F4's runner exists and
demonstrates nothing yet.

**Ruling:** PENDING — human, on (a), (b) or (c). The question about the tests was answered on #1362.
**Amends:** none. **Supersedes:** the PENDING status that item 5 of the 2026-12-23 "Maintainer rulings
on the review follow-ups" entry left on the 2026-12-22 "#1343 CONFIRMED" entry, which the 2026-12-26
ruling answered. **Related:** #1362, #1361, #1171, #1343, #1352, #160, #161, #110 F3,
`docs/protocol-l3.md` §4, `docs/THREAT-MODEL.md` §3 and §5, `docs/trunk-link-layer.md` §7 and §8.

---

## 2026-12-28 — #1362: a waiter reads for itself when its filler's backplane is down, RATIFIED

**Context:** the 2026-12-28 entry "#1362: one filler per descriptor cache entry, as built, and a filler
that may be sent nothing" asked whether a waiter also waits while the backplane of the module it waits
on is SUSPECT or OFFLINE, and took (b), keep waiting, as its default.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): **option (a)**, as that
entry recommends. The read counts as abandoned: the entry is freed and the waiter starts again from
`IDENTIFY`. This holds only while the waiter's own backplane is up. If both are down it waits on and
the bytes read so far are kept. **Accepted cost:** a read that a short outage would only have paused is
made again.

**Accepted with it, in session on the same day,** after the red team's reproducer on #1550: the read goes
to whichever co-keyed module identifies next. If the backplane of an honest module drops out for a
moment while a co-keyed module answers `ERR_BUSY` for ever, that module takes the read over, and the
honest one waits until its budget is spent. **Measured** by the red team: 79,191 superframes, about 150 s.
Giving the read back when the backplane returns was considered and not taken: it needs both faults at
once, and the wait ends. **Demonstrated by** `#1362: a filler whose backplane flickers can end up waiting
on a busy twin, and only as long as the twin's read budget lasts`, with the budget nearly spent by hand.

**The entry named above describes a head this PR no longer has:** the two cases its claim labels cite for
the waiter that keeps waiting pinned (b), and were replaced by the ones below.

**What was built:** `filler_unreachable()` and its use in `resume_desc_read()`, as at the first head of
#1550 (`f1cd386`). An incomplete entry that names no filler ends the wait too; no path in `core/`
leaves one (a control on its current contents, not a guarantee). **Demonstrated by** the cases `#1362: a
waiter does not wait out the outage of its filler's backplane` and `#1362: a waiter abandons the read
of a filler whose backplane is down, unless its own is down too`. The accepted wait behind a filler
that answers `ERR_BUSY` for ever is unchanged: its backplane is up.

**Amends:** `data-model.md` section 5, in this entry's PR. **Supersedes:** the "Default taken" and the
PENDING status of the entry named above. **Related:** #1362, #1352, `docs/protocol-l3.md` section 4.

---

## 2026-12-28 — the `unit` stage warns when `UNIT_TEST_FLOOR` lags the executed count by more than 500

**Context:** the floor in `pipeline.sh` is raised by hand to the total minus 5, and exists to catch tests
going missing. Nothing checked that it was raised, so it could not see a loss smaller than its own lag.
The 2026-12-28 continuous-improvement report (#1552, item A1) counts heads that stood 28,356, 43,424 and
472,831 checks above their floor, and proposes a failure on CI.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): a **warning**, on CI too,
and not a failure. `pipeline.sh` is an owned path, so a failure would send every change that adds many
tests to the maintainer and stop `agent-merge` from merging it; #1396's PR, merged the same day, added
about 26,600 checks and left the floor alone for that reason. **Accepted cost:** someone has to notice
the warning and raise the number. **The figure 500 is the agent's,** from the report's "a few hundred,
not 5". The floor is still moved by hand only, and a count below it still fails.

**Demonstrated by** `test_a_floor_left_far_below_the_count_is_reported`, on both of the stage's paths.
**Amends:** none. **Supersedes:** none. **Related:** #1552, #1396, #50, #133.

---

## 2026-12-28 — #1351: one bridged silence, one party, as built

**Context:** item 3 of the 2026-12-22 "Maintainer rulings on the f3-core backlog" entry: a bridged silence
is charged to the module when the bridge's own answers bracket it, otherwise to the backplane, never to
both. On `main` it was charged to the trunk address when it happened, and again to the module when the
backplane next answered. **Measured** on `main`, with parameter traffic to three silent modules behind one
backplane that answered every poll: with 7 or more backplanes enrolled it was reported SUSPECT (2 to 5
times in 60 superframes), and with 6 or fewer it was not. A silent transaction takes most of a superframe,
so three of them fall between two polls only when trunk §6's round-robin polls each backplane every third
superframe or less often. The issue expected it within one superframe; that does not happen.

**Built:** a discovered module's silence that starts after its backplane answered for itself is held. The
backplane's next own outcome decides it. Four choices the ruling leaves open:

1. **If that outcome is a failure, the trunk address is charged for each silence held**, not for the
   failure alone. Its run then stands where it did before this change, so `BackplaneSuspect` comes at most
   one own outcome later than before, not up to two failures later.
2. **An outcome trunk §7 calls neither an answer nor a failure decides nothing:** the silence waits for
   the next. (An answer nothing can be read from, or a busy after an exhausted budget.) Read as an answer,
   it would have moved the charge for a garbling backplane to its modules. Read as a failure, a bridge that
   garbles every other poll would have hidden a dead module for ever.
3. **An own outcome that completes a failed transaction (an exhausted busy budget, a completed unreadable
   run) counts as a failure here too.** Before, it settled the silence against the module.
4. **A slot whose module was never discovered is unchanged:** its silence is charged to the trunk address,
   at once. No liveness is reported for such a module (US5 AS1), so there is no module to charge.

**Ruled in session, 2026-12-28 (human; recorded by the agent), on the red team's finding on #1561:** an
answer the receiver rule discards (#158: an L3 `node_id` that is not the backplane's own nor one of its
slots') is no silence. It is charged to the backplane alone, at once, like an answer refused for coming
from the wrong module (ruled 2026-12-27, #1356). **Accepted cost:** when the backplane's own polls are
answered in between they clear the charge, so in a small rig nobody is reported. The warning for that is
#1534's. **Demonstrated by** `#1351/#158: an answer the receiver rule discards ...`.

**What (4) leaves:** three slots that report occupied and never answer IDENTIFY can still have a backplane
that answers its own polls reported SUSPECT. **Argued from the code, not measured.** One party is charged,
so the invariant holds, but it is the wrong one by the ruling's own reasoning.

**Demonstrated by** the `#1351` cases in `test_core_lifecycle.cpp` and `test_core_evidence.cpp`, and #1075's
order (SUSPECT, then REMOVED) by `#1075/US5 AS4: ...`.
**Ruling:** pending — human, on 1 to 4. The recommendation is what is built. **Amends:** `research.md` R-03
and `quickstart.md` §7, as the 2026-12-22 entry names. **Supersedes:** none. **Related:** #1074, #1075,
#1114, #1240, #1367, #1521.

---

## 2026-12-28 — #1558: one backplane is given at most 16 node ids

**Context:** a backplane reports its own slot occupancy, so it can report modules that are not there
(`docs/THREAT-MODEL.md` §4.2). host-core gave an id to every slot claimed, up to the 232 the wire format
carries, from one pool of 112. One faulty or hostile backplane could take them all, and no module on
another backplane could then be used.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): the host gives node ids to
at most `limits.max_slots_per_backplane` (16) slots of one backplane. Not taken: a fixed share for each
backplane (112 ids over 15 backplanes is 7 each, too few for a full 16-slot one), and accepting the risk.

**Built:** the bound counts ids held, not slot numbers. An occupied slot past it is reported as
`NodeIdPoolExhausted`, once, like a slot the pool had no id for, and gets an id when one of the 16 empties.

**Costs, told to the maintainer:** a future backplane with more than 16 filled slots has the rest unused
until this is raised, and seven backplanes that each claim 16 still spend the pool.

**Amends:** the 2026-09-22 ruling on item 2 of the `BP_SLOT_MAP` entry, which made 16 guidance only. A
backplane may still **report** up to 232 slots; the wire format does not change. It is **given ids** for 16.
Also `research.md` R-06, and `spec.md` FR-009 and `docs/THREAT-MODEL.md` §4.2 and §6 in wording the
maintainer approved in session on the same day. **Settles** the 2026-09-28 "R-06's shared node-id pool versus F12's adopted
per-backplane quota" entry: ids stay in one shared pool, with this bound as the quota.
**Demonstrated by** `#1558: one backplane is given node ids for at most LIMIT_max_slots_per_backplane
slots ...`. **Supersedes:** none. **Related:** #1551, #110 F12, #154.

---

## 2026-12-28 — #1351: the four choices in "one bridged silence, one party, as built", RATIFIED

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): choices 1 to 4 of the
2026-12-28 "#1351: one bridged silence, one party, as built" entry are accepted as built. That includes
what choice 4 leaves: three slots that report occupied and never answer IDENTIFY can still have a
backplane that answers its own polls reported SUSPECT.
**Amends:** the pending status of that entry. **Supersedes:** none. **Related:** #1351, #1561.

---

## 2026-12-28 — #1530: a GET_EVENT answer is accepted only from the module that was asked

A backplane could answer one module's `GET_EVENT` under another slot's `node_id`, or under its own. The
receiver rule (#158) accepts both ids. The event was then delivered as the asked module's, and a
`CHANNEL_SETTLED` could complete a switch that module had not finished.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): refuse such an answer, as
#1356 does for the other four kinds. It is a failed transaction of the backplane's, is counted in
`misaddressed_answers()`, and nothing in it is read.

**Cost, told to the maintainer:** a refused event is lost, because reading an event removes it from the
module (protocol-l3 §3.1).

**Amends:** item 13 of the 2026-12-22 "Maintainer rulings on the f3-core backlog" entry, which named
GET/SET, `IDENTIFY` and `BP_SLOT_MAP`. `GET_STATUS`, `READ_DESC` and `SELECT_CHANNEL` stay unchecked.
**Demonstrated by** `#1530: a GET_EVENT answer under another id than the module asked is refused ...`.
**Supersedes:** none. **Related:** #1356, #1534, #158.

---

## 2026-12-28 — #1540: the error flag under an opcode nobody asked about is malformed too

protocol-l3 §3.1 ruled on the error flag for `ERROR` and for the request's own opcode, and was silent on
any other opcode. The host read such a response as a valid answer, so one per budget window cleared an
always-busy node's `ERR_BUSY` back-off and its `exhausted` flag, and the node was never marked as failing.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent), with this sentence for §3.1:
"A response with bit1 set whose opcode is neither `ERROR` nor the request's own is malformed in the same
way." It therefore counts in trunk §7's run with the other messages no answer may be read from (#1367).

**Cost, told to the maintainer:** a device that already sends such replies would be reported as failing.

**Also ruled in the same answer (#1558):** §3.1 and `protocol/omgp-protocol.yaml` now say "The host gives
node IDs to at most `limits.max_slots_per_backplane` (16) slots of one backplane; it reports the others
and leaves them unused." The behaviour is that of the "#1558: one backplane is given at most 16 node ids"
entry; only the two protocol files had not said it.

**Demonstrated by** the "MALFORMED: another opcode ..." rows of the `#1367` cases in
`tests/unit/test_core_busy_budget.cpp`. **Amends:** item 11 of the 2026-12-22 "Maintainer rulings on the
f3-core backlog" entry, by adding the third shape. **Supersedes:** none. **Related:** #1367, #1240, #999.

---

## 2026-12-28 — #1566: a response to a question the host did not ask is not an answer

A node that answers `ERR_BUSY` to everything could send one well-formed response under another opcode per
budget window. `account_busy()` read it as a valid answer and wiped the busy count, the back-off and the
`exhausted` flag, so the node was never marked as failing. #1540 closed the same route for the error flag.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): do not count it as an answer,
with this sentence for protocol-l3 §3.1: "A response whose opcode is neither `ERROR` nor the request's own
is not read as an answer." It therefore counts in trunk §7's run with the other messages no answer may be
read from (#1367): three in a row, in any mix, are one failed transaction. Not taken: ignoring it outright (a
node sending nothing else would never be reported), and leaving it.

**Costs, told to the maintainer:** a device that already sends stray responses would be reported as failing,
and a faulty one can still clear its record with a properly formed answer.

**Amends:** the 2026-12-21 reset rule (#1148): "any valid non-`ERR_BUSY` answer from the node, to any request"
means the answer to whichever request the host made, not a response to one it did not make.
**Does not rule on** the pending 2026-12-28 "#1396: an answer under another request's opcode ..." entry: whether
one such answer proves the module alive is still open there, with option (a) in the code.
**Supersedes**, because this change makes them false:
- in that #1396 entry, the paragraph "What (a) leaves as it was". Such an answer now resets no `ERR_BUSY`
  budget, advances the run of unreadable answers instead of restarting it, and does not credit the backplane.
  A module that sends nothing else reaches SUSPECT. The `#157` case that pinned the old reading is the one
  inverted here;
- in the same entry's claim labels, "that it restarts the run of unreadable answers" and the row cited for it
  in the `#1521 ...: a NEUTRAL readable answer ...` case, which is gone;
- in the 2026-12-21 "#157, red team round 1 on PR #1228" entry, the control "an unknown opcode still decodes, so it *does* reset". Rule 7's
  forward compatibility now means only that such a message is ignored as an answer and never fatal.

**Demonstrated by** the two `#1566 (ruling 2026-12-28): ...` cases, in `tests/unit/test_core_busy_budget.cpp`
and `tests/unit/test_core_evidence.cpp`. **Related:** #1540, #1396, #1367, #157, #1521.

---

## 2026-12-28 — #1535: a module's next switch gives way to one event and to a waiting demoted switch

Channel switches go ahead of events in the demand order, and a demoted module's switch goes behind the
others' (FR-028). #1431 bounded the case where a switch is **refused**. This is the rest: modules whose
switches end some other way, with an application that asks again at once.

**Ruling:** human, 2026-12-28 (maintainer, in session; recorded by the agent): after each finished switch, one
waiting event and one waiting switch of a demoted module go before that module's next. Not taken: events only
(the demoted module could still wait for ever), and leaving it.

**What the evidence turned out to be.** The issue names switches that keep *settling*. Its run cleared the
switch through the test seam. On the full rig (2026-12-28, 200 superframes, one event and one demoted
module's switch waiting) settling switches starved neither: a `CHANNEL_SETTLED` is read by an event drain, so
the event ring moves with each. Switches that **time out** starved both, for all 200, with 2 modules at a
declared window of 0 or 1 ms, and with 8 at 5 ms; at 20 and 100 ms, with up to 13 modules, neither was starved.

**What was built.**
- A module's next switch is passed over while an event would go out in this demand phase and none has been
  drained since that module's last switch was sent. A drain while the switch was outstanding counts, so a
  switch that settled costs its successor nothing here. After a refusal the 2026-12-27 rule applies instead,
  because it says that no later event holds a retry.
- #1431's once-only rule now protects every queued switch and not only a retry: no module sends a second
  switch ahead of one that was queued when it sent its first. A demoted module's switch can therefore still be
  passed **once** by each other module, which is a little less than the ruling's words and keeps FR-028.
- Neither applies across an unreachable module's turn (#1352), and a FR-020 floor superframe still sends the
  switch, as for a retry.

**Claim labels (CLAUDE.md rule 11).** That both waits end is **by construction** from the two rules (argued at
`drain_channel_switches()` in `core/core_engine.hpp`) and **demonstrated by** `#1535: modules whose switches keep
TIMING OUT ...` for the arms it lists; the details by `#1535: after a switch that ended with no event drained
...`, both in `tests/unit/test_core_events.cpp`. `tests/scenarios/f3-switch-timeouts-event.yaml` is lint-only
until F4's runner exists.

**Cost:** after a timeout, the next switch waits for one event transaction if one is waiting. And a retry held
behind a demoted module's switch can wait for one event more than #1431's bound, queued after its refusal,
because that switch gives way to it. One and not one per module (by construction; `drain_channel_switches()`).
**Not bounded, as before:** a demoted module's *event* waits for the others' events (FR-028).
**Supersedes:** in the 2026-12-27 "#1431: the yield after a refused channel switch, as applied" entry, items 1 and
3 of "What it does not bound", the claim label that a settled or timed-out switch earns no yield, and "The
bound on a retry's wait", which is now one event longer in the case under Cost.
**Related:** #1431, #1352, #1112, FR-011, FR-020, FR-028.

---

## 2026-12-29 — #1571: a module's next switch also gives way to one item of the work that is not an event

Channel switches go ahead of all other demand work. #1431 and #1535 made a module's next switch give way to an
event. Nothing made it give way to an `IDENTIFY`, a descriptor chunk or a parameter operation, and the FR-020
floor protects those from events only.

**Ruling:** human, 2026-12-29 (maintainer, in session; recorded by the agent): after a finished switch, one
waiting item of other work also goes before that module's next switch. Not taken: discovery only (parameter
operations could still wait for ever), and leaving it.

**What was found while building it.** The issue names switches that keep timing out. Measured on the full rig
(2026-12-29, 64 superframes, the application asking again at once):

| looping modules | new module identified | parameter operation sent |
|---|---|---|
| 1, 4 (0 ms window) and 8 (5 ms), timing out | never | with 1 only |
| 8, **settling** | never | never |
| 1, 4 answering `ERR_BUSY` | yes | at once with 1, after 29 superframes with 4 |

So switches that settle blocked this work as well, which #1535 found them not to do to events.

**What was built.**
- A module's next switch is passed over while such an item can go out and none has since that module's last
  switch was sent. One that went out while the switch was outstanding counts.
- A **refused** switch is a finished one, so a retry gives way too. This is the agent's reading of the ruling.
- The item goes ahead of the event ring in that demand phase: a waiting event goes first only if the switch owes
  one a turn (#1535). The maintainer approved this as text on 2026-12-29: FR-020's "After a channel switch"
  amendment. Which item goes is #1511's order, unchanged.
- If none can be sent, or the next one does not fit in what is left of the superframe's budget, the switch goes
  out in the same phase. An item that did not fit is still owed: the next superframe's first item always fits.
  (The first version ended the phase there, and one operation dearer than the rest of the superframe halved a
  looping module's switches: red team on PR #1572, `#1571: an operation too dear ...`.) No other module's first switch gives way.
- Not in an unreachable module's turn (#1352). A switch that waits for an event, or behind an older switch,
  does not ask for such an item.

**Claim labels (CLAUDE.md rule 11).** That one item goes between two switches of a module, if one can and fits, is **by
construction** (argued at `drain_channel_switches()` in `core/core_engine.hpp`) and **demonstrated by** `#1571:
modules that are asked for another switch the moment one ends ...` for the arms it lists; the details by
`#1571: a module's next switch gives way to one waiting item ...`, both in `tests/unit/test_core_events.cpp`.
`tests/scenarios/f3-switch-loop-discovery.yaml` is lint-only until F4's runner exists.

**Cost, measured** (400 superframes, 1, 4 and 8 modules whose switches settle after 0.2, 5 or 20 ms and are asked
again at once): with nothing else waiting, none. Beside a parameter ring kept full, the mean wait of a switch
for the wire grew by at most 396 us (from 2649 to 3045 us, 4 modules) and fewer switches went out (347 for 400);
the longest wait was unchanged at 4 and 8 modules and went from 1950 to 2230 us with 1. A retry's wait and an
event's wait each grow by at most one such item, FR-020 floor superframes apart (by construction; `#1431: the bound on every retry's wait ...`
checks the retry's for what it lists).
**Not bounded:** how long one new module takes. N looping modules leave one item for every N switches at worst.
**Supersedes:** in the 2026-12-27 "#1431: the yield after a refused channel switch, as applied" entry and in the
2026-12-28 "#1535" entry, what says that non-event work never goes ahead of a waiting switch, that a FR-020 floor
superframe always sends the switch, and "The bound on a retry's wait", which is now one item longer.
**Related:** #1535, #1431, #1511, #1352, FR-004, FR-006, FR-011, FR-020.

## 2026-12-29 — #1573: a module that answers IDENTIFY with another major version is refused, RULED

**Ruling (maintainer, 2026-12-29), option 1 of three:** refuse it, tell the application once, send it nothing
further, and keep asking who is there, so that a replacement module still works. A different `minor` changes
nothing. Not taken: accept it with a warning; leave it until a version 2 exists.
**Answers:** the 2026-12-22 entry "T049 (#720): `core/` does nothing with IDENTIFY's `major` ...", whose ruling was
pending.

**What was built.** `DiscoveryState::VersionMismatch` and one `NodeVersionMismatch` report per attach, carrying the
major (`data-model.md` §2, §7). These details are the agent's choice, not the maintainer's words:
- Both names, and the major in the report, so the application can tell a newer module from an older one.
- **Any** other major is refused, lower ones too: protocol-l3 §4.2 says "mismatch".
- Nothing else in that answer is used, so it is not this attach's first `desc_crc` and cannot hit the cache.
- The module is asked again every `TRUNK_busy_backoff_ceiling_ms` (1 s), answered or not. Asked every superframe,
  as a silent module is, it would take demand slots from the others for ever.
- A report the full lifecycle ring refused is made again on the next such answer.

**Claim labels (CLAUDE.md rule 11).** That such a module gets no `READ_DESC` and no demand traffic is **by
construction** (every other module-addressed pass is gated on `Discovered` or `ReadingDescriptor`) and
**demonstrated by** `#1573: a module answering another major is not discovered ...`; the rest by the other `#1573:`
cases in `tests/unit/test_core_descriptor_admission.cpp`. `tests/scenarios/f7-version-mismatch.yaml` is lint-only
until F4's runner exists.
**Not covered:** a module whose IDENTIFY carries the host's major but whose descriptor's `PROTOCOL` record carries
another. It is still admitted. The ruling is about IDENTIFY.
**Related:** #720, #1136, #160, #161, FR-006, protocol-l3 §3.1 and §4.2.

## 2026-12-29 — #1534: a backplane that counts as working but whose answers cannot be used is reported, RULED

**Ruling (maintainer, 2026-12-29), option 1 of three:** warn the application after three such answers in a row, and
report once when a good one arrives. Told to the maintainer: a backplane that keeps switching between good and bad can
cause repeated warnings. Not taken: warn only after a full second; only keep a counter. The rulings of 2026-12-27
(#1240, #1356) and 2026-12-28 (#1351) had already settled that the application is told and no health state changes.

**What was built.** `BackplaneAnswerFault` and `BackplaneAnswerFaultCleared`, naming the backplane
(`data-model.md` §4, §7). "Three" is `TRUNK_suspect_after_failures`. These details are the agent's choice, not the
maintainer's words:
- "In a row" is counted per request: `GET_STATUS`, `BP_SLOT_MAP`, and each module's. A good status answer says nothing
  about a slot map nobody can read, nor about the id used for a module, and trunk §6 sends one between almost any two
  others. With one shared count the cases #1356 and #1351 name would never be reported.
- The backplane's own two counts add up, so one that garbles both is reported at its third answer, not its fifth. It
  is over when both requests have been answered usably.
- A message whose header is right but whose status or slot-map payload does not decode counts as unusable. Trunk §7
  still takes it for a valid response.
- An `ERROR` is a usable answer. A backplane that refuses every `BP_SLOT_MAP` is not reported by this.
- Only an enrolled address is reported, and a request that gets no answer counts neither way.
- Neither kind may use the ring's reserve (§8a). A report there was no room for is made at that address's next outcome.

**Claim labels (CLAUDE.md rule 11).** That no health state changes with either report is **by construction**
(`note_answer_fault()` writes only its own counts and the ring); the rest is **demonstrated by** the `#1534:` cases in
`tests/unit/test_core_busy_budget.cpp`. `tests/scenarios/f09-backplane-own-answers-unusable.yaml` is lint-only until
F4's runner exists.
**Consequences:** a backplane that garbles everything is reported by this before its `BackplaneSuspect`. A warning about
one module's answers stays open while nobody asks that module anything, because nothing has shown it is over.
**Not covered:** a wrong id on the kinds protocol-l3 §3's check leaves out (`GET_STATUS`, `READ_DESC`,
`SELECT_CHANNEL`), which the host still reads; such an answer does not end a warning either. How often a backplane that
alternates on purpose can be reported: at most one pair of reports for every four of its answers.
**Closes the accepted cost** in the 2026-12-27 entries on #1240 and #1356 and the 2026-12-28 entry on #1351, whose text
otherwise stands. **Supersedes:** none.
**Related:** #1534, #1240, #1356, #1351, #1530, #1521, trunk §5, §6, §7, protocol-l3 §3.

## 2026-12-29 — #1575: a descriptor that names another major version than the IDENTIFY answer is rejected, RULED

**Ruling (maintainer, 2026-12-29), option 1 of two:** reject it as a bad descriptor. The application is told once,
with the reason, and the module is not read again until it is plugged in again. Told to the maintainer: if a one-off
fault in the module caused it, someone must re-plug the module. Not taken: treat it as `VersionMismatch` (#1573),
which would recover by itself but read the whole descriptor again every second.
**Answers:** "Not covered" in the 2026-12-29 entry on #1573.

**What was built.** `AdmissionStatus::OtherProtocolMajor`, carried by the existing `NodeDescriptorRejected` report
(`data-model.md` §2, §7). These details are the agent's choice, not the maintainer's words:
- The name, and that **any** other major is refused, lower ones too, as for IDENTIFY.
- The version is looked at before the other descriptor checks. They apply this major's rules, which another major may
  have changed, so a missing record or a dangling reference would be reported in place of the real cause.
- The report does not carry the major the descriptor named.
- A `PROTOCOL` record that does not decode names no version. It stays `FailsValidation`, as before.

**Claim labels (CLAUDE.md rule 11).** That such a module gets no demand traffic and no second read is **by
construction**, for the reasons at `reject_descriptor()` in `core/core_engine.cpp`, and **demonstrated by** the `#1575:`
cases in `tests/unit/test_core_descriptor_admission.cpp`. That a later cache hit cannot bring one in is **by
construction**: the one site that marks an entry complete is behind this check.
`tests/scenarios/f7-descriptor-other-major.yaml` is lint-only until F4's runner exists.
**Consequence:** protocol-l3 §4.2 says a module of another major "stays discoverable". This one was asked `IDENTIFY` and
answered with the host's major; it is not asked again while it stays plugged in.
**Supersedes:** none.
**Related:** #1573, #1257, #1331, #160, FR-006, protocol-l3 §4.1 and §4.2.
