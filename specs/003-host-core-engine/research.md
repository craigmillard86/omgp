# Phase 0 Research: Host-Core Control Engine

Each decision: **Decision**, **Rationale**, **Alternatives considered**. Numbered R-01..R-12
(R-12 appended after `/speckit-analyze` finding I2), referenced from `plan.md`,
`data-model.md` and `contracts/`.

## R-01: `BP_SLOT_MAP`'s wire format is undefined — this feature must define it

**Context**: `protocol/omgp-protocol.yaml` has `BP_SLOT_MAP: {opaque: true}` — "format not yet
defined... v1 codecs pass it through as opaque bytes" (`docs/protocol-l3.md` §3.1, §6 open
question). This feature's User Story 1 and FR-009/FR-010 require reading occupied slots and
presence changes from exactly this opcode — there is no way to build discovery without a
concrete byte layout.

**Decision**: define `BP_SLOT_MAP`'s response payload now, as part of this feature, since the
prose description already in `docs/protocol-l3.md` §3.1 ("occupied slots, presence changes
since last poll") fully determines the shape — only the byte layout is missing:

```
u8    slot_count                      (number of physical slot positions this backplane has)
bytes occupied  [ceil(slot_count/8)]  (bit i set = slot i physically occupied)
bytes changed   [ceil(slot_count/8)]  (bit i set = slot i's occupancy changed since the
                                        backplane's last BP_SLOT_MAP response)
```

`slot_count` up to 255 covers every backplane class in Spec §5 (reference FX: 8-16; reference
preamp: up to 4) with headroom; both bitmaps together are at most 1 + 32 + 32 = 65 bytes for a
255-slot backplane, comfortably under `LIMIT_max_l3_payload` (**pre-F10 figure: 64 bytes,
`slot_count` up to 248 — superseded, see the F10 Correction below; current values are 59 bytes
and 232**) — flagged as a real bound, not assumed unlimited (see Complexity Tracking in
`plan.md`). `changed` lets the engine trust one poll's delta instead of diffing two full
bitmaps itself.

**Correction (2026-09-22, `docs/OPEN-QUESTIONS.md` idempotency ruling, PR #773).** The
paragraph above originally claimed this matches an `idempotent: true` flag (re-reading is
always safe, current + since-last-poll state, not a queue that drains). That was wrong: a
backplane advances its own "last-reported" reference the moment it *sends* a `BP_SLOT_MAP`
response, not when that response is acknowledged received, so a lost response permanently
loses that delta on a later, independently-sequenced poll — the same drain-on-send property
`GET_EVENT` already has. `BP_SLOT_MAP` is flagged `idempotent: false` with a `GET_EVENT`-style
qualifier (replay-safe via L2 seq replay buffer only). `occupied` is still a trustworthy
snapshot on every read; only `changed` is a best-effort hint, and `core/` discovery logic
(R-03) must be built to treat it that way rather than as a guaranteed diff.

This is a protocol change (`protocol/omgp-protocol.yaml` `l3_payloads.BP_SLOT_MAP`, a
`docs/protocol-l3.md` §3.1 table update, `python tools/codegen.py`, an `l3` codec pair
`encode_bp_slot_map_resp`/`decode_bp_slot_map_resp` and its own golden vector) — CLAUDE.md
golden rule 1 ("edit the YAML, run codegen, update the affected docs table in the same
commit") applies, and it is recorded in `docs/OPEN-QUESTIONS.md` per the working agreement.
The wire format, the `bp_slot_map_max_slots` cap, and the idempotency flag are all ADOPTED
rulings (human, 2026-09-22) — see the Corrections above and `docs/OPEN-QUESTIONS.md` for the
recorded reasoning. It is `tasks.md`'s first task, ahead of anything that reads it.

**Alternatives considered**: (a) a flat list of occupied slot numbers (`u8 count, u8[count]
slots`) — cannot express "changed" without the host keeping its own previous bitmap and
diffing, which duplicates exactly the information the backplane already has; (b) per-slot TLV
records mirroring the descriptor format — no other opcode in v1 uses TLV outside the
descriptor itself, and a fixed bitmap is simpler for firmware to produce from GPIO presence
lines without new machinery.

**Correction (2026-09-21, implemented in #676).** `LIMIT_max_l3_payload` split into
`max_l3_message` (64, unchanged) and a smaller `max_l3_payload` (59 — 64 minus the 5-byte L3
header) — `docs/OPEN-QUESTIONS.md` "#110 rulings", F10. Recomputed against 59, the largest
`slot_count` whose two bitmaps still fit is **232**, not 248 (`1 + 2×29 = 59`; 233 needs
`1 + 2×30 = 61 > 59`). `contracts/bp-slot-map.md`'s cap, `data-model.md`'s constants table and
golden-vector description, and `tasks.md`'s T005/T006/T009 task text all carried the original
248/249 figures and have been corrected to 232/233 in place — the reasoning above (255 covers
every reference backplane class with headroom; the binding constraint is the payload limit, not
the field width) is otherwise unchanged. Reconciliation recorded in `docs/OPEN-QUESTIONS.md`
2026-09-21 "BP_SLOT_MAP wire format (R-01)".

## R-02: `core/`'s dependency surface is `Master` + `HealthTracker` + `Clock`, not a literal `OMGPTransport` wrapper class

**Context**: CLAUDE.md's architecture invariants say "`core/` depends only on `OMGPTransport`
and `Clock` interfaces," naming a `transport/` directory holding "OMGPTransport interface +
Virtual/UDP implementations." But `specs/002-trunk-link-layer/contracts/link-cpp.md`'s own
"What F3/F4 need" section — written specifically for this feature — states plainly: "F3
(scheduler): `Master::begin/poll/feed`, `HealthTracker::poll_due/next_probe/on_result/
tick/mark_polled`, `HealthListener`, `Clock`." `link/README.md` independently identifies "The
trunk's `OMGPTransport` (Spec §42) ... the `Master` engine over a [byte-wire]" — i.e. for the
trunk case, `OMGPTransport`'s *role* is realised by `Master` itself, not a separate wrapper
type. `transport/` is empty (`.gitkeep` only); nothing has built a distinct wrapper class
there, and `tests/unit/test_link_loop.cpp` already exercises exactly the pattern link-cpp.md
describes: a real `Master` and `HealthTracker` driven together over one wire.

**Decision — a stated divergence from CLAUDE.md's literal wording, not a silent one**: `core/`
includes `link/master.hpp`, `link/health.hpp`, `link/clock.hpp`, `link/link_types.hpp`
directly, plus `l3/` (message and descriptor codecs) and the generated protocol header.
`core/` does **not** include `link/responder.hpp` (that is the node side — F4's virtual
modules), `link/frame.hpp`, `link/byte_wire.hpp`, or anything from `sim/`, `cli/`, or a
platform header — the ports-and-adapters *intent* (core/ never sees wire bytes, never touches
a platform header, is swappable onto a different wire) is honoured; the swap point the
codebase actually built is `ByteWire` (one layer below `Master`, per F2's own research.md
R-01), not a `Message`-level `OMGPTransport` wrapper one layer above it. `transport/` stays
empty for this feature; nothing here needs it, and F4's `VirtualTransport` is the next thing
that would populate it (per `speckit-prompts.md`'s F4 description, "a `VirtualTransport`
binding host-core to the rig") — bit-for-bit the same `Master`/`HealthTracker`/`Clock` code F3
builds against, over F4's own `ByteWire` implementation instead of a real one.

**Alternatives considered**: (a) build a literal `OMGPTransport` abstract class in `transport/`
now, with `core/` depending only on it — rejected for this feature: it would need to expose
not just send/receive but `HealthListener`-shaped notifications and multiple concurrently
tracked traffic classes (status polls, enrolment probes, demand items), which is not what the
Spec §42 sketch describes ("Production embedded code may use an equivalent C/C++ interface...
architectural, not a requirement to use C++ virtual methods literally") and would duplicate
`Master`+`HealthTracker`'s own public API behind a second layer of indirection for no test or
portability benefit this feature needs — `ByteWire` already is that swap point. (b) Read
CLAUDE.md literally and block on building the wrapper first — rejected as scope creep onto a
feature (`transport/`) nothing has claimed and F2's own contract explicitly didn't need.

## R-03: Backplane health (forwarded) and module liveness (derived) are two different signals

**Context**: `link/health.hpp`'s `HealthTracker` is a fixed 16-entry table keyed by **trunk
address** (`kAddrCount`, `ADDR_backplane_min..max` plus host) — it tracks the 15 possible
*backplanes*, never individual modules. Module addresses (`ADDR_module_min..max`, 112 of them)
never appear as L2 trunk addresses at all (`docs/trunk-link-layer.md` §5: "frames for modules
are addressed to their backplane, which bridges by L3 node ID"). So "SUSPECT, OFFLINE,
RECOVERED, bus-fault/bus-recovered" (spec FR-022, clarified with the user) can only ever be a
literal forward of `HealthTracker`'s own notices for a *backplane* — there is no L2 signal for
an individual module going quiet.

**Decision**: `core/` implements `link::HealthListener` itself and translates its `on_notice`
calls 1:1 into the engine's own lifecycle callback (backplane-addressed events). Separately,
`core/` derives **module**-level liveness purely from its own observations at the L3 level —
consecutive failed or absent answers to a module-addressed request (a status poll, or any
demand item) — using the *same* generated threshold symbols `HealthTracker` uses
(`TRUNK_suspect_after_failures`, `TRUNK_offline_after_suspect_ms`) for consistency of meaning,
but counted independently per module in `core/`'s own node table (CLAUDE.md rule 4: symbols,
not new magic numbers). A module's liveness state also degrades immediately, without waiting
out its own counter, when its backplane itself goes SUSPECT/OFFLINE/BUS_FAULT — a node behind
an unreachable backplane cannot be answering regardless of its own counter — and recovers only
when both its backplane and its own polling say so.

**A bridged silence is charged to exactly one party** *(Amended 2026-12-28, #1351: maintainer ruling
2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 3)*: a
transaction to a discovered module that nothing answered is evidence about the **slot** exactly when
the backplane's own answers stand on both sides of it, and about the **trunk address** otherwise,
never about both. It is therefore held until the backplane's next own outcome. An answer makes it the
module's failure. A failure makes it the trunk address's, which is charged for each silence held since
it last answered. An outcome trunk §7 calls neither leaves it held.

**Cascade restore** *(Amended 2026-12-21, #1126: maintainer ruling 2026-12-20, `docs/OPEN-QUESTIONS.md`
"Maintainer rulings on seven pending entries", item 4, option (a), which ruled the behaviour on
`main`)*: a backplane's `RECOVERED` notice restores, and reports `NodeRecovered` for, **only** those
discovered modules behind it that (i) are still `suspect_or_worse` — i.e. have an open episode, a
`NodeSuspect` the application was told about and no `NodeRecovered` since — **and** (ii) whose own
`consecutive_failures` stands below `TRUNK_suspect_after_failures` when the notice arrives. Both are
necessary and neither is sufficient: a module with no open episode is reported nothing, because a
`NodeRecovered` closes an episode rather than announcing health (the monotone pairing stated at
`CoreEngine::degrade_node()`, and SC-006's once-per-transition rule); and a module whose counter
stands at or past the threshold condemned itself by its own polling, so it recovers only on its own
answer, not on its backplane's. Condition (ii) is read at the notice, not historically — the engine
keeps the counter's current value and no history of it, and an answer clears the run — so a module
whose own run reached the threshold, was then closed by an answer, and was then degraded purely by
the cascade *is* restored; only a run still open at the notice bars the restore. `BUS_RECOVERED`
alone restores no module, because trunk §7 clears a bus fault on the first valid answer from one
address, which says nothing about the others; each backplane's own `RECOVERED` does the restore. A
module-addressed liveness re-probe (the ruled entry's option (b)) was rejected for now.

**A backplane blip launders no module failure** *(Amended 2026-12-22, #1353, recording #1068:
maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` 2026-12-22 "Maintainer rulings on the f3-core backlog", item 1, which ratified the behaviour on `main` and settles part (2) of
the 2026-12-20 "review round 3" entry)*: `restore_nodes_behind()` leaves a restored module's
`consecutive_failures` **untouched**. It clears `suspect_or_worse`, `offline` and `suspect_since_us`
only, because the module has answered nothing, and only an answer (the `Alive` path of
`note_module_outcome()`) clears a trunk §7 run. The accepted cost: a module part-way through its own
failure run when its backplane blips is re-condemned by the **remainder** of trunk §7's
`TRUNK_suspect_after_failures` failures, not by a fresh run. What that buys, and why it was ratified
rather than merely tolerated: with the counter cleared on every `RECOVERED`, a marginal backplane
flapping under trunk §7 would let a module that answers §8's "no live module" for ever be reported
`NodeRecovered` once per flap and `NodeOffline` never, leaving US5 AS4's "told of each transition"
unmet. Pinned by two cases in `tests/unit/test_core_lifecycle.cpp`, both of which fail when the
restore clears the counter: `US5 AS5: a module the cascade restored keeps its OWN part-finished run
— a backplane blip launders no module failure` (which supersedes its own round-2 form, commit
`8675b7b`, which asserted the opposite) and `US5 AS4/AS5: a flapping backplane never launders a dead
module — it is re-condemned and reported NodeOffline, not reported live once per flap`.

**Which bridged `ERROR` codes are proof of life** *(Amended 2026-12-22, #1350: maintainer ruling
2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 2)*: a
module-addressed answer that carries the request's own opcode is the module's own and is proof of
life; one under any other opcode but `ERROR` answers some other request and is neutral *(Amended
2026-12-28, #1396; `docs/OPEN-QUESTIONS.md` 2026-12-28, pending)*, and joins the run below of
messages no answer can be read from *(Amended 2026-12-28, #1566, maintainer ruling)*. Of the `ERROR` codes, **only**
`ERR_BAD_PAYLOAD`, `ERR_UNKNOWN_OPCODE` and `ERR_NOT_PERMITTED` are: each shows the module parsed
the request. `ERR_INTERNAL` is neutral (no evidence either way), because
trunk §8 lets a backplane answer "the applicable protocol error ... on the module's behalf" and an
internal fault is one a bridge can report as readily as a module. A code the YAML does not allocate
is neutral too (the codec refuses it, rule 7), and a code allocated later is neutral by default
until a ruling lists it. `ERR_BUSY` stays neutral and `ERR_UNKNOWN_TARGET` keeps its per-opcode
reading, both unchanged. A neutral `ERROR` neither advances nor clears the module's trunk §7 run
of failures. A response under an opcode the host did not ask for clears nothing either, but a completed
run of them (below) advances it (#1566).
Pinned by `tests/unit/test_core_evidence.cpp` (its own binary; the file header says why).

**A module's run of answers that no answer can be read from** *(Amended 2026-12-28, #1521:
maintainer rulings 2026-12-27, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on five design choices",
item 1, and the #1367 entry)*: "failed or absent" above includes such a run. The run is the one trunk
§7 "Undecodable answers" defines, counted per node id (data-model.md §3): `TRUNK_suspect_after_failures`
undecodable answers, or messages protocol-l3 §3.1 does not allow to be read as an answer, in a row and
in any mix. A completed run is **one** failed transaction of the **module's** own, as an exhausted
`ERR_BUSY` budget is, and is never charged to the backplane. So a module that sends nothing else is
`NodeSuspect` on its 9th such message and `NodeOffline` `TRUNK_offline_after_suspect_ms` later. An
unfinished run is no evidence. Any readable answer, a neutral `ERROR` included, restarts **this** run; only
proof of life also clears the failures already counted. A timeout or a CRC failure does not restart it,
and is attributed as before. Accepted cost: the host cannot tell a garbling module from a garbling connection, so a good
module can be reported as failing. Pinned by the `#1521` cases in `tests/unit/test_core_evidence.cpp`.

**Alternatives considered**: (a) give `core/` its own address-keyed health table but reuse
`HealthTracker`'s exact state machine as a library over the module ID space too — rejected:
`HealthTracker` is hard-sized to `kAddrCount` (16) and is L2's own type, tied to `next_probe()`
rotation semantics (enrolment rotation, alternating-rate re-probe) that make no sense at the
module layer (modules are never probed directly at L2; the host learns about them only via
messages bridged through their backplane). (b) don't derive module liveness at all, relying
solely on BP_SLOT_MAP presence — rejected: a module can sit in an occupied slot and simply stop
answering (a hung module MCU) without its slot ever reporting empty, which is exactly the gap
the FR-022 clarification exists to close.

## R-04: Callback interface — function-pointer-plus-context, no `std::function`

**Decision**: one struct of plain function pointers plus one opaque context pointer, passed
once at construction (per the user's plan instruction: "no `std::function` in `core/`,
function-pointer-plus-context style" — a portability constraint stricter than `link/`'s own
`HealthListener`, which uses a virtual interface; `core/`'s embedded-path constraints in
CLAUDE.md rule 5 permit virtual dispatch, but this feature's own plan input is more specific
than the baseline and is followed here):

```cpp
struct CoreCallbacks {
    void* ctx;
    void (*on_lifecycle)(void* ctx, LifecycleEvent ev);
    void (*on_param_result)(void* ctx, ParamRequestId id, ParamResult result);
};
```

Every outcome this feature reports — discovery/removal, backplane health forwarded (R-03),
derived module liveness, channel-switch completion/timeout, drained module events, failed
parameter operations — is one `LifecycleEvent` variant (a tagged union / discriminated struct,
not a class hierarchy, matching `link/link_types.hpp`'s own `Notice`-plus-`addr` pattern);
`GetParam`'s asynchronous result (spec FR-024) is the one outcome that also needs a
caller-supplied correlation tag, so it gets its own narrow callback rather than being folded
into `LifecycleEvent`'s node-keyed shape. Two function pointers, not one router function with
a kind tag in the payload, because the two shapes genuinely differ (node-keyed vs.
request-keyed) and a caller only wanting one is not forced to switch on the other's cases.

**Alternatives considered**: (a) one `on_event` callback for everything, `GetParam` results
included, tagged by a `kind` enum — rejected: conflates two independent identities (a node ID,
a request ID) into one payload shape for no benefit, and callers of one almost never want the
other. (b) a virtual `CoreListener` interface like `HealthListener` — rejected per the explicit
plan instruction; also, unlike `HealthListener` (one listener, injected once, link-internal), a
host application is exactly the audience a v-table adds needless coupling for on a
resource-constrained target.

**Correction (`/speckit-analyze`, finding I1): the shape above is not enough on its own.**
Spec FR-021 (clarified with the user) requires delivery to be "queued and drained
independently of how long the application takes to process any one of them" — a slow
`on_lifecycle`/`on_param_result` call must never stall `run_superframe()`. A bare struct of
function pointers, called inline the moment `CoreEngine` decides an outcome occurred, does not
give that guarantee by itself — nothing so far decouples *detecting* an outcome from
*invoking* the callback for it. `CoreEngine` therefore owns two small fixed-capacity rings
(`Ring<LifecycleEvent, LIMIT_max_nodes>` and `Ring<ParamResultDelivery, LIMIT_max_nodes>`,
`ParamResultDelivery` = `{ParamRequestId id; ParamResult result;}`) and a new public method:

```cpp
// Invokes at most `max_deliveries` queued callbacks (drain_callbacks() with the default
// drains everything currently pending). Never called from inside run_superframe() — the
// caller decides when application code runs, exactly as it decides superframe cadence
// (spec FR-018). This is what makes "the scheduler proceeds regardless of how long the
// application takes" true BY CONSTRUCTION: run_superframe() enqueues only, and physically
// cannot invoke a callback itself, so nothing application-side is ever on its call stack.
void drain_callbacks(size_t max_deliveries = SIZE_MAX);
```

A full ring on enqueue refuses the newest item (mirrors R-07's `CoreStatus::QueueFull`
philosophy: fail closed and count it, never silently reorder or evict an older, possibly
more urgent, notice) and increments a `dropped_deliveries` counter `drain_callbacks` cannot
see or un-drop — a real, stated loss under sustained application-side neglect, not hidden.
*(Amended 2026-12-27, #1461: maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on eight open design choices", item 6.)* Two groups of kinds are not simply lost on a
refusal. A module's health reports (R-03, #1066) and its presence events (#1461) are owed and offered
again once per superframe, and the health reports wait for the presence event. `data-model.md` §7 and
§8a state both rules and what each counts.

**Alternatives considered (this correction)**: (a) drain automatically at the end of
`run_superframe()` — rejected: still puts an unbounded number of application callbacks on
`run_superframe()`'s own call stack before it can return, which delays the *caller's* ability
to start the next superframe exactly as much as calling back inline would; the guarantee has
to come from the caller choosing when `drain_callbacks()` runs, not from where inside this
engine the call happens to sit. (b) one unbounded ring, no `QueueFull`-style refusal — rejected:
an application that never calls `drain_callbacks()` would then grow the ring without bound,
which is a heap-free feature's version of an allocation.

## R-05: Node table sizing and indexing

**Decision**: a fixed array of `LIMIT_max_nodes` (128) entries, indexed by `node_id -
ADDR_module_min` (matching the user's plan instruction literally: "Fixed-size tables for nodes
(`limits.max_nodes`)"). Only `ADDR_module_min..ADDR_module_max` (112 of the 128 slots) are
reachable node ids; the remaining 16 index positions are permanently unused headroom rather
than a second, smaller bound to keep in sync with the generated symbol — one constant, one
table size, matching `link/health.cpp`'s own `is_node_addr()` guard-not-modulo pattern (never
alias an out-of-range id onto a real record).

**Alternatives considered**: size the table at exactly 112 (`ADDR_module_max -
ADDR_module_min + 1`) — rejected: two symbols to keep in step (`LIMIT_max_nodes` and the
addressing range) where the plan input names one; the 16 extra entries cost 16 ×
`sizeof(NodeRecord)` of statically-allocated headroom, immaterial against the embedded budget
this feature targets (no dynamic allocation either way).

## R-06: Node-ID assignment — first-fit from a shared free pool, not a fixed per-backplane arithmetic formula

**Context**: `docs/protocol-l3.md` §2 says only "the host maps `(backplane, slot) → node ID`,"
without a formula. The spec's own drafting (`/speckit-specify`) assumed a closed-form function
of backplane identity and slot number; planning found this does not fit the numbers. The
module address space is 112 addresses (`ADDR_module_min..max`) across up to 15 backplanes —
evenly divided, ~7 addresses each — while a single reference FX backplane alone may have 8-16
physical positions (Spec §5). A fixed per-backplane block sized to the worst case (16) fits
only 7 backplanes total; sized to the average (7) it is too small for a single large FX
backplane coexisting with anything else.

**Decision — corrects the spec's drafting-time assumption, noted there**: node IDs are
assigned first-fit from one shared free pool (`ADDR_module_min..ADDR_module_max`), in a
canonical order — ascending backplane address, then ascending slot index within a backplane's
`BP_SLOT_MAP` — whenever a slot is newly observed occupied. An id, once assigned, is stable for
as long as that slot stays continuously occupied (FR-009); freed back to the pool when the slot
empties (FR-010); reproducible for a given scripted scenario (FR-019) because the assignment
order is a pure function of the sequence of BP_SLOT_MAP observations, which a scripted scenario
fixes. Pool exhaustion (more concurrently occupied slots than free ids — the theoretical
worst case above) is reported through the lifecycle callback as a discovery failure for that
slot, not a crash or a wraparound reuse of a live id.

**At most `LIMIT_max_slots_per_backplane` (16) ids for one backplane** *(Amended 2026-12-28, #1558:
maintainer ruling, `docs/OPEN-QUESTIONS.md` "#1558: one backplane is given at most 16 node ids")*: a
backplane reports its own occupancy, so without a bound one of them could claim every id. An occupied
slot past the bound gets no id and is reported like one the pool had none for. The bound counts ids
held, not slot numbers, so slot 20 of a large backplane is usable while fewer than 16 are filled.

**Alternatives considered**: (a) the original fixed-block formula — rejected, shown above not
to fit the protocol's own stated slot-count range. (b) size blocks per backplane *class*
(FX vs. preamp) from Spec §5's numbers — rejected: nothing in the wire protocol (not even the
new `BP_SLOT_MAP` payload from R-01) identifies a backplane's *class*, only its `slot_count`;
inferring a block size from `slot_count` at discovery time collapses to the free-pool
allocator's own first-fit behaviour, without the fixed-formula's reproducibility benefit
first-fit already provides via canonical ordering.

## R-07: Demand-item scheduling — a small per-kind FIFO, drained event-first

**Decision**: three FIFOs (parameter operations, descriptor-chunk reads, event drains), each a
fixed-capacity ring sized generously against the 40-item burst the spec's SC-003 names (128
entries — `LIMIT_max_nodes`, reused rather than inventing a new bound — is enough for one
pending item per node plus headroom). Each superframe's demand budget is spent by draining the
event FIFO first, then the descriptor-chunk FIFO, then the parameter FIFO, one item at a time,
re-checking the remaining budget after every item, stopping the moment an item would not fit
(FR-005's carry-over) — implementing the spec's clarified priority (FR-020) directly as queue
order, not a weighted scheduler.

**Alternatives considered**: one combined FIFO with a priority field sorted on push — rejected:
three fixed-capacity rings emptied in a fixed order is simpler, allocates nothing, and gives
the same observable order for this feature's three kinds without a per-item comparison.

**Correction (2026-09-21, spec FR-025/FR-026): event-first priority alone does not bound a
single node's own backlog.** Issue #159 (`docs/OPEN-QUESTIONS.md` "#110 F6", human-ruled
2026-09-06) found the gap this decision as first drafted did not close: nothing stopped one
node's `event_pending` count from keeping the event FIFO occupied with that same node's own
backlog, superframe after superframe, ahead of every other node's events — "drained event-first"
bounds demand *kinds* against each other, not one node's own repeated re-queueing against the
rest of the event FIFO. Two additions: (a) a node's event drain is capped at one `GetEventResp`
per its own superframe turn (K=1) — the rest of that node's backlog re-queues behind every
*other* node's own pending event, not behind the same node's own next event; `remaining_count`
is read from the response only to decide whether to re-queue, never to size a loop or a buffer
(the flooding vector #159 names — an unbounded loop trusting a module-authored count). (b) each
node's event-delivery rate is tracked (a rolling count over a window of superframes); a node
whose rate exceeds a configured budget is reported faulted (a new `LifecycleKind`, distinct
from FR-022's health transitions since this is a *behavioural* fault, not a connectivity one)
and stops being drained until its rate falls back within budget — so a module that answers
every poll but floods events cannot be caught by `HealthTracker`'s own SUSPECT/OFFLINE logic
(R-03), which sees only poll success/failure, and needed this separate mechanism.

**Alternatives considered (this correction)**: (a) an unbounded per-node cap, relying solely on
the overall superframe time budget (R-11) to eventually stop a flood — rejected: the time
budget bounds *total* superframe cost, but with events draining first (FR-020) a flooding
node's own backlog can still consume the *entire* event-priority share of every superframe
indefinitely, which is exactly what starves every other node's events past the SC-002 bound;
K=1 bounds it per node directly, independent of how the overall time budget is spent. (b) a
fixed global event-rate cap with no per-node attribution — rejected: it cannot distinguish one
flooding node from a rig-wide burst of legitimate events (e.g. every node reporting a fault at
once), and would throttle the legitimate case identically to the malicious one.

**Amendment (2026-12-22, #1112): four rings, not three, and the fourth is drained first.**
Maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core
backlog", item 5 — gap 3 of the 2026-12-20 entry "T034-T036 (#704-#707): the shapes User Story 3
needed that `data-model.md` §6 and `contracts/core-cpp.md` do not give", option (a), ratify the
order as built. User Story 3 added a channel-switch FIFO (`ChannelSwitchItem`, `data-model.md`
§6), `LIMIT_max_nodes` deep, at most one item per node. Each superframe's demand phase is now
drained in this order: **channel switches**, then the FR-020 floor arbitration (2026-11-24,
ratified), then event drains, descriptor chunks and parameter operations as decided above. The
switch ring sits outside the floor and a pending switch is not counted as non-event demand work.
Rationale as recorded in the 2026-12-20 entry: a switch is an application request whose own FR-012
window runs once it is on the wire, and the ring cannot hold the demand phase the way the event
ring can (one item per node, never re-queued, never re-issued — protocol-l3 §3.2). Accepted cost,
**demonstrated** by `tests/unit/test_core_events.cpp` "#1112 gap 3, ruled (a): ...": an event
waits behind every queued switch — 3 superframes behind 12, 54 behind 111 (the largest burst of
switches queued for OTHER nodes; `N = LIMIT_max_nodes` is not reachable because the module address
window holds 112 ids, but 112 IS reachable — `select_channel()`'s admission test does not exclude
a node with an event pending, so the event's own node may also hold a switch, a burst PR #1371's
red team REPORTED at 112 superframes on a scratch harness before #1127 — not pinned by any
committed case, and not an extrapolation from the pins). That is 13970 us and 169790 us of
simulated time against SC-002's 8000 us (111 superframes and 514680 us for the second until #1127
capped the status polls of a superframe at P). SC-002 excepts a delivery behind a queued switch burst (amended 2026-12-23, #1407).

**Amendment (2026-12-27, #1431): a refused module's next switch yields to pending events.**
Maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on eight open design
choices", item 5. "The ring cannot hold the demand phase" above is true of what the ring holds at
one instant, not of its refill: a refusal clears the switch at once (#1123), so an application that
retries on every `ERR_BUSY` can keep the ring non-empty. **Demonstrated** before the change: two
modules retried this way left a pending event with no GET_EVENT for 64 superframes. After a refusal,
that module's next switch now waits for the events that were already queued at the refusal, and for no
later one (maintainer ruling 2026-12-27, "Maintainer rulings on five design choices", item 4;
`data-model.md` §6). It waits for non-event work at most once (#1571, below): otherwise, in a superframe where the FR-020 floor defers
the event ring, the switch goes out. Switches for other modules keep the order above, except that a
module sends at most one switch ahead of a queued retry. Accepted costs: a retry after a refusal is slower,
by at most one demand item for each event queued at the refusal and one for each other module
(**measured** at the worst, 112 events queued on a full rig: 113 superframes, 429190 us;
224 and 787400 us if all 111 other modules are also asked to switch; both accepted by the maintainer,
2026-12-27), and an event
that arrives after the refusal can go after the retry (**measured**: 1 superframe behind 2 looping
modules, 56 behind 111, with no floor and no demotion). With no retry queued, #1535's rule (next) applies.

**Amendment (2026-12-28, #1535): a module's next switch also gives way after one that was not refused.**
Maintainer ruling 2026-12-28, `docs/OPEN-QUESTIONS.md` "#1535: ...". Modules whose switches keep **timing
out** could keep the ring non-empty as well. **Demonstrated** before the change: 2 such modules with a
declared window of 0 ms, or 8 with 5 ms, left an event and a demoted module's switch unsent for 200
superframes. A module's next switch now gives way to one event if none has been drained since its last
switch was sent, and no module goes past any one queued switch twice, a retry or not. A switch that settles
pays nothing for the first rule: its `CHANNEL_SETTLED` was itself read by an event drain, which is also why
settling switches never starved an event.

**Amendment (2026-12-29, #1571): a module's next switch also gives way to one item of non-event work.**
Maintainer ruling 2026-12-29, `docs/OPEN-QUESTIONS.md` "#1571: ...". The FR-020 floor protects discovery and
the parameter ring from events, and nothing protected them from switches. **Demonstrated** before the change,
with an application that asks again at once: one module whose switches time out (0 ms window) kept a new
module from being identified for 64 superframes, and 8 whose switches settle did the same and stopped a
parameter operation too. After any switch, refused or not, the next one now gives way to one such item if none
has gone since. **Measured** cost, 1, 4 and 8 modules whose switches settle, asked again at once beside a full
parameter ring: the mean wait for the wire grew by at most 396 us (15 %), and nothing with that ring empty.

With #1352's hold (below) the same rules read what can go out in that pass. A retry gives way only to an
event that is not held, and a retry held with its unreachable module holds no other module back. In a
fallback or a turn it can still give way, in a turn only to its own module's event, so no turn is lost.
The wait above then counts only while the retry's module is reachable, plus the turns of unreachable
modules, at most one in 10 superframes. **By construction**; **demonstrated by** the `#1431/#1352: ...`
cases for what they list.

**Amendment (2026-12-27, #1352): demand for an unreachable target is held and rotated past.**
Maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core
backlog", item 4. In every one of the four rings, an item whose target is unreachable loses its
PLACE, exactly as a demoted target's does (FR-028) — never its turn, and it is never dropped. Every
item for a reachable target goes ahead of it, a demoted one included, and it is served once
`NodeRecovered` closes the episode. A target is unreachable while either of R-03's two signals says
so:

- the module's own `suspect_or_worse`, whichever of its own polling or its backplane's cascade set
  it; or
- its backplane's `link::HealthTracker` state being SUSPECT or OFFLINE. The cascade marks
  Discovered modules only, so this is the one signal for a node whose descriptor is still being read.

A ring whose every target is unreachable makes one pass and serves its original head, as FR-028's
all-demoted ring does. That and the turn below are the only routes back for a module unreachable on
its own account, which recovers only by answering a module-addressed request (R-03). It is served
only as a superframe's first demand item, so all four rings together spend at most one trunk §7
retry window per superframe on unreachable targets. Items passed over keep their order among
themselves, so two writes to one parameter are never swapped. FR-002's status poll and FR-003's
enrolment probe are not demand items and are untouched, and FR-010 remains the only drop.

That fallback is asked once per SUPERFRAME and not once per ring (amended 2026-12-27 by the same
issue, red team PR #1527 round 2, finding 1). The rings are consulted in a fixed order, so a ring
that answered for itself handed the superframe's slot to whichever all-unreachable ring came first
and left a reachable module's item in a later ring unserved for the whole outage.
`CoreEngine::issue_demand()` therefore makes TWO passes over the demand sequence in a superframe
that has issued nothing: the first holds every unreachable target, so all four rings and the
recovery sweep are offered the slot for a reachable target; the second runs only if the first
neither issued nor refused, with the hold released, and the ring order then decides which single
unreachable item takes the slot. A pass the BUDGET refused is not a superframe with nothing
reachable to do, so it ends the phase as before. The two discovery passes are not re-run on the
fallback pass: neither consults the hold, and the recovery sweep changes the node state they read.

The hold does not last for ever for a module unreachable on its own account (maintainer ruling
2026-12-27, "Let one held-back request through every 10 rounds"; red team PR #1527 round 3, finding
1). While reachable work never ends the fallback is never reached, and nothing else addresses such a
module. So once 10 superframes have been counted since the last such turn — trunk §7's own SUSPECT
cadence — one of its held items takes the superframe's first demand slot, ahead of reachable work
(`CoreEngine::issue_unreachable_turn()`). Turns go round the modules in node id order and round each
module's kinds of demand, so with N such modules each has one within 10 x N superframes. A module
behind a SUSPECT or OFFLINE backplane gets none: the backplane's own polls bring it back. The
accepted cost is the retry window of a turn whose module is still dead.

The descriptor recovery sweep — which is not a ring, and serves a node left in `ReadingDescriptor`
with nothing queued at all — holds the same way, per node: it passes over a node whose demand is
held and serves every other one regardless (red team PR #1527, finding 1). Holding is never applied
by withholding a pass, because a pass withheld strands the nodes it was the only route for, which is
User Story 1 AS3's "does not block the discovery of any other slot or backplane".

**Amendment (2026-12-27, #1511): discovery and the parameter ring take turns.** Maintainer ruling
2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on eight open design choices", item 8. The
discovery work that has no ring (the descriptor recovery sweep, the stalled-read retry and the
IDENTIFY scan) came after the parameter ring, so a newly occupied slot waited for the whole backlog:
**measured**, 65 superframes to `Discovered` behind a full ring, against 1 with none queued. While
both have something to send they now take turns at the first demand slot the descriptor chunks leave,
one superframe each, and the one that leads stays first for the rest of that superframe. A turn counts
only once an item is issued, so one the budget refused is still owed; a side with nothing to send, or
(amended 2026-12-28, #1511: `docs/OPEN-QUESTIONS.md` "#1511: a turn the budget refuses goes to the
other side for that superframe") with nothing that fits in what is left of the budget, gives the slot to the
other. With events pending the pair divides the FR-020 floor's share, so each
leads every fourth superframe. The channel-switch ring, the floor, the event ring and the
descriptor-chunk ring keep the order above. The fallback pass and the turn for an unreachable module
(#1352) use the same order between the two.

Accepted cost: the backlog waits. A read in progress is in the chunk ring, ahead of the parameter
ring as before, so one new module holds the backlog for its IDENTIFY and its whole descriptor.
**Measured** by the `US1 AS3/FR-004/FR-020: how long a newly occupied slot waits ...` and
`#1511/R-07: ...` cases of `tests/unit/test_core_scheduler.cpp`: 2 superframes for the smallest
descriptor, 37 for the largest at R-09's chunk size, with one superframe of operations between two
modules' reads. A module that answers with `module_bus_chunk` bytes needs 74 reads for the largest;
that delay is not measured.

The stalled-read retry and the IDENTIFY scan alternate by which of them issued last. They did so by
superframe parity, which no longer works: turns that fall in every second superframe all have one
parity, and gave every one of them to the same pass (**demonstrated by** `#1511/US1 AS3: with one
demand item to a superframe ...`).

## R-08: Test double — this feature builds its own message-level `MockTransport`

**Context**: the roadmap (`speckit-prompts.md`, F3's own plan line) says "unit tests with
`MockTransport` from F2." F2, as actually delivered, built `MockWire` — a byte-level scripted
transport for `link/`'s own unit tests (`tests/support/mock_wire.hpp`) — and no message-level
double. There is no `MockTransport` anywhere in the tree.

**Decision — a stated correction to the roadmap's assumption, not a silent gap**: this feature
builds its own `tests/support/mock_l3_node.hpp` (naming it distinctly from the roadmap's
`MockTransport` to avoid implying it is F2's own artifact): a scripted, in-memory node that
answers `Master::begin`/`poll` transactions at the L3-decoded level — script entries are typed
L3 responses (an `IdentifyResp`, a `ReadDescResp` chunk, a `StatusBlock`, an `ErrorResp`, or
silence/corruption), not raw bytes, since `core/` never sees raw bytes either. It is driven
through the *real* `Master` and `HealthTracker` (R-02) over a `FakeClock` and a trivial
in-memory `ByteWire`, exactly mirroring `test_link_loop.cpp`'s own "real engines over
`MockWire`" pattern one layer up — this is also exactly "the first end-to-end tests may stub a
minimal in-memory responder" the plan input names; full rig scenarios (many nodes, fault
injection, the real virtual backplane bridging model) stay F4's, per the plan input and the
original roadmap.

**Alternatives considered**: wait and treat this as a blocking dependency on amending F2 —
rejected: F2 is merged and out of scope to reopen for a test-infrastructure gap; building the
one message-level double this feature itself needs, in its own `tests/support/`, is a smaller
and more honest fix than either blocking or silently building byte-level test doubles that
duplicate `MockWire`.

## R-09: Descriptor-chunk read size

**Decision**: request `max_len` bytes per `READ_DESC` chunk — the largest that fits
`ReadDescResp` (`u16 offset, u8 len, u8[len] bytes` = 3 + len bytes) inside
`LIMIT_max_l3_payload`, matching the existing recorded default in `docs/OPEN-QUESTIONS.md`
("READ_DESC len ≤ max_len") rather than introducing a second one. A full
`LIMIT_max_descriptor_bytes` (2048) descriptor takes at most `ceil(2048 / max_len)` chunk
reads; each is one demand item (R-07), so a large descriptor may legitimately span several
superframes — exactly what User Story 1's Acceptance Scenario 1 and the "budgeted demand slots
with carry-over" scheduling already account for.

**Correction (2026-09-21, F10, `docs/OPEN-QUESTIONS.md` "#110 rulings").**
`LIMIT_max_l3_payload` moved from 64 to 59 (the trunk-frame budget, now `max_l3_message`,
stayed 64; `max_l3_payload` is what's left after the 5-byte L3 header). `max_len` is therefore
**56** (59 − 3), not the original 61, and a full descriptor takes at most 37 chunk reads, not
34. The literal numbers above are deliberately left as the formula, not restated as a number,
to avoid this drifting stale again; T021/T022 (READ_DESC chunking, not yet implemented) must
read `max_len` from `LIMIT_max_l3_payload - 3` at build time, never a literal 56 or 61.

**Alternatives considered**: the module-bus chunk size (`LIMIT_module_bus_chunk` = 28) —
rejected: that bound is the module bus's own SMBus block-size constraint
(`docs/protocol-l3.md` §4: "fits one SMBus block with headers"), explicitly distinct from the
trunk's own larger allowance ("the trunk may use larger chunks") — using the smaller bound
would triple the chunk count for no correctness benefit.

## R-10: `GetParam` correlation tag

**Decision**: `GetParam(node_id, param_id, scope)` returns a caller-visible `ParamRequestId`
(an opaque small integer, assigned by `core/` when the request is queued) immediately; the
later `on_param_result` callback (R-04) carries that same id back. `ParamRequestId` is scoped
to outstanding requests only — reused once its result has been delivered, or once that
delivery has been refused by the full §8a ring *(Amended 2026-12-21, #1125: maintainer ruling
2026-12-20, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on seven pending entries", item 3)* —
not a monotonically increasing global counter, keeping it a `uint8_t` sized against the parameter
FIFO's own fixed capacity (R-07) rather than an unbounded value.

**Alternatives considered**: key by `(node_id, param_id)` instead of an opaque id — rejected:
two outstanding `GetParam` calls for the same `(node_id, param_id)` pair (a legitimate,
if unusual, caller pattern — nothing in this feature's scope forbids it) would be
indistinguishable to the caller on delivery.

## R-11: Superframe budget accounting

**Decision**: the budget is tracked in simulated microseconds (matching the plan input
literally and `Clock`'s own unit), not "items" or "bytes" — `TRUNK_T_poll_us` (2000) per
superframe, debited by each transaction's own worst-case time bound (the same
`byte_time_us(rate) × wire length` reasoning `link/health.cpp`'s `kOutcomeWindowUs` already
uses, at the rate `Master` reports via `bit_rate()`), so a scheduling decision never depends on
how long a transaction *actually* took (which is not knowable in advance) — only on its
worst-case bound, matching FR-005's "never exceed its period" as a guarantee, not a statistical
average.

**Alternatives considered**: a fixed item-count budget (e.g. "N demand items per superframe") —
rejected: item cost varies enormously by kind (an event drain's `GetEventResp` vs. a full
`ReadDescResp` chunk) and by the rate in use (a fallback-rate transaction is ≈8.7× a
reference-rate one, per `docs/trunk-link-layer.md` §7), so a fixed count either wastes budget
at the reference rate or overruns it at the fallback rate.

**Correction (2026-09-21, spec FR-027/FR-028): the worst-case bound above is now the *seed*
for an unmeasured target, not the standing rule.** Issue #162 (`docs/OPEN-QUESTIONS.md` "#110
F2c", human-ruled 2026-09-06) measured the worst-case-bound approach against the real frame
encoder and found it wrong in both directions at once: it *wastes* budget against well-behaved
traffic (an honest status poll measured at 480 µs, budgeted at its worst-case bound regardless),
and it still *under-reads* a legally-formed but expensive one (one `ERROR` response padded with
`0x7E` detail bytes measured at 1580 µs — 3.3× the honest poll, and the ruling's own bound is
derived from what the frame encoder actually produces, which a fixed worst-case constant does
not distinguish from the honest case at admission time). The fix: each backplane's and each
node's own most recently *measured* transaction duration (taken via `Clock`, transmit start to
terminal `Master` event) becomes that target's cost estimate for the *next* superframe that
transacts with it — the worst-case bound above is retained only as the seed value for a target
never yet measured, not discarded (R-11's original reasoning — a fixed count either wastes or
overruns depending on the rate in use — is exactly why a *single* static number was already the
wrong shape, before #162 ever surfaced it). A backplane's own status poll (FR-002) and the
enrolment probe (FR-003) stay unconditional regardless of what they cost — demotion (FR-028)
acts only on *demand-traffic* priority for the offending target, never on the mandatory traffic,
so #162's "demotes a node that consistently overruns its share" is realised without contradicting
FR-002's own "every superframe, every enrolled backplane" guarantee. "Consistently" is a rolling
window (mirrors R-07's event-rate tracking, same shape): a target whose measured cost exceeds a
computed fair share (the remaining demand budget divided by the number of targets currently
competing for it) a configured number of times within its last few charges — N overruns within
the last M, not N in a row (`data-model.md` §9) — is demoted *(Amended 2026-12-26, #1322:
maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core
backlog", item 14. This clause read "for more than a configured number of consecutive
superframes", which a target answering honestly once in every three polls evaded for ever and
which contradicted alternative (c) below)* —
its own demand items drop to the back of their FIFO (R-07) until fewer than N of its last M
charges exceed the share *(Amended 2026-12-27, #1520: maintainer ruling 2026-12-26,
`docs/OPEN-QUESTIONS.md` "Maintainer rulings on eight open design choices", item 3. This clause
read "until its measured cost returns to normal", which one honest charge satisfied)* — and the
demotion itself is one `LifecycleEvent`, so the application is told, not left
to infer it from slower service.

**Alternatives considered (this correction)**: (a) keep the worst-case bound and add demotion
only — rejected: it does not close #162's own first half (budget wasted against well-behaved
traffic is precision lost, not safety lost, but the ruling names both), and a target could still
be flagged for "overrunning" a bound that was never an honest estimate of its real cost. (b)
measure but never seed (start every target at zero / unknown) — rejected: a target's first-ever
transaction would then be admitted with no budget check at all, which is worse than a
conservative worst-case guess for something never observed. (c) a decaying average over many
samples instead of "most recent measurement" — rejected as unnecessary complexity for a v1
defensive mechanism: the *most recent* measurement is already what "this target's current
behaviour" means for a scheduler deciding the *next* superframe, and a multi-sample average adds
state and a tuning parameter (the decay rate) for a difference that only matters if a target's
cost is itself oscillating superframe-to-superframe, which the rolling demotion window (not the
estimate itself) is what actually needs to tolerate.

## R-12: Descriptor cache capacity

**Decision**: 32 entries (`LIMIT_max_nodes` / 4) — generous against realistic rigs with many
identical modules (a 12-module success benchmark, spec SC-001, needs at most 12 distinct
descriptors and typically far fewer), while bounded rather than sized 1:1 with the node table.
A full cache refuses new entries (`data-model.md` §5); every subsequent unique descriptor is
read fresh rather than cached — graceful degradation, not a crash, and not silently unbounded.

**Alternatives considered**: size 1:1 with `LIMIT_max_nodes` (128) — rejected: wastes
`(128 - 32) × LIMIT_max_descriptor_bytes` (up to ~196 KB) of static allocation against a
target this feature has no evidence needs it; the realistic case (many nodes, few distinct
models) is exactly what a smaller, shared cache is for.
