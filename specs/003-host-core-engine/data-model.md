# Data Model: Host-Core Control Engine

Entity shapes for `core/`. Embedded path (CLAUDE.md rule 5): fixed-size, no heap after init,
no exceptions, no RTTI. Every constant cited by generated symbol (rule 4); no restated
literals. `research.md` decisions are cited as `R-NN`.

## 1. Constants (all generated; never restated)

| Symbol | Value | Used for |
|---|---|---|
| `LIMIT_max_nodes` | 128 | node table size (R-05) |
| `ADDR_module_min` / `ADDR_module_max` | 0x10 / 0x7F | node table index range, id-pool bounds |
| `ADDR_backplane_min` / `ADDR_backplane_max` | 0x01 / 0x0F | backplane table (reuses `link/`'s `kAddrCount`-shaped range) |
| `LIMIT_max_l3_payload` | 59 (was 64 — F10, `docs/OPEN-QUESTIONS.md` "#110 rulings", 2026-09-21) | per-message payload cap; bounds `BP_SLOT_MAP` bitmap sizes (R-01) and `READ_DESC` chunk size (R-09) |
| `LIMIT_max_l3_message` | 64 | trunk-frame budget (F10) — L2 code's own bound, distinct from `LIMIT_max_l3_payload` above |
| `LIMIT_bp_slot_map_max_slots` | 232 (was 248 — recomputed against the corrected `LIMIT_max_l3_payload`, R-01) | `BP_SLOT_MAP`'s own wire-protocol slot-count ceiling; added by #676/T005, generated since |
| `LIMIT_max_descriptor_bytes` | 2048 | descriptor cache entry capacity |
| `TRUNK_T_poll_us` | 2000 | superframe period (R-11) |
| `TRUNK_suspect_after_failures` | 3 | reused for module-level liveness counting (R-03) |
| `TRUNK_offline_after_suspect_ms` | 1000 | reused for module-level liveness aging (R-03) |

## 2. Discovery state (per module)

```cpp
enum class DiscoveryState : uint8_t {
    Undiscovered, Identifying, ReadingDescriptor, Discovered,
    DescriptorUnreadable, // #161 amendment, below
    DescriptorRejected,   // #160 amendment, below
    VersionMismatch,      // #1573 amendment, below
};
```

`Undiscovered`: node id assigned (R-06), nothing read yet. `Identifying`: `IDENTIFY` in flight
or its result (MODEL_ID + CRC) known but not yet checked against the descriptor cache.
`ReadingDescriptor`: cache miss; `READ_DESC` chunks (R-09) in flight, `bytes_received <
desc_len`. `Discovered`: descriptor known (fresh read or cache hit, SC-004), channel/parameter
operations and status polling begin.

*(Amended 2026-12-21, #161; protocol-l3 §3.1 READ_DESC response rule and §4 "Read budget",
#110 F8.)* `DescriptorUnreadable`: the node spent `LIMIT_desc_read_attempt_budget` `READ_DESC`
requests on this attach without completing its descriptor, or an `IDENTIFY` answered a
`desc_crc` different from the first one of this attach. No further `IDENTIFY` or `READ_DESC` is
sent until the slot is vacated and re-occupied (R-06 resets the record). A `READ_DESC` answer that
does not echo the requested offset, or is empty while bytes remain, abandons the read (back to
`Identifying`); every request still counts against the budget. It is a host-side condition in the
2026-12-20 sense (#1136), not a fifth link health state: the link layer's four states are
untouched, and the node's backplane keeps its trunk §6 status poll and its §7 health. The node
itself draws no further trunk traffic, because every module-addressed pass is gated on
`Discovered` and it never reached it — the same silence it had while `Identifying`, now terminal
for this attach. Whether trunk §7's "recovers … on its first valid response" ought to reopen the
read for a node whose `READ_DESC` answers were *valid but busy* (trunk §8's mandated `ERR_BUSY`)
is a conflict between that sentence and §4's "not read again until it is physically re-attached";
it is recorded in `docs/OPEN-QUESTIONS.md` (2026-12-21, #161) and is not decided here.

*(Amended 2026-12-21, #160; protocol-l3 §4 "Host admission rules", #110 F7(4); name ruled
2026-12-21 in `docs/OPEN-QUESTIONS.md`.)* `DescriptorRejected`: the node's descriptor was read
completely and passed its CRC check, but failed the referential-integrity pass
(`core/descriptor_admission.hpp`): a `PARAM_ENUM.param_id` or a `PARAM.scope` names something
the descriptor does not declare. The node that served those bytes, and no other, enters this state
and is reported once (`NodeDescriptorRejected`, §7); a node that was waiting on its read makes its
own (§5). The entry is freed, never cached, so a re-attach
reads and checks the descriptor again. As with `DescriptorUnreadable`, nothing further is sent
to the node until the slot is vacated and re-occupied; only the cause differs. *(Who is rejected was
amended 2026-12-28, #1362: `docs/OPEN-QUESTIONS.md` 2026-12-26 "Maintainer rulings on eight open
design choices", item 2. Before, every node reading the entry was.)*

*(Amended 2026-12-22, #1257 and #1259; maintainer rulings 2026-12-21 in `docs/OPEN-QUESTIONS.md`.)*
Two more causes enter the same state through the same path. (1) Before the referential-integrity
pass, the engine runs `l3::validate_descriptor`; a blob it refuses (a missing required record, a
duplicate key, invalid UTF-8, an out-of-range field, a record too short to decode) is rejected as
`FailsValidation`. (2) A `PARAM_ENUM` naming a declared `PARAM` whose `kind` is not ENUM is
rejected as `ParamEnumNotEnum`.

Both run in `CoreEngine::finish_descriptor()`, the only site that marks a cache entry complete. A
module advertising `desc_len = 0` reaches it from `on_identify()` without a single READ_DESC and is
rejected `FailsValidation` there, since zero bytes carry none of protocol-l3 §4.1's required
records: the ruling is "every descriptor", so there is no empty-descriptor exception (#1257,
`docs/OPEN-QUESTIONS.md` 2026-12-22).

*(Amended 2026-12-27, #1341.)* Cause (2) reads a `kind` code, so `protocol-l3` §4.2 "Unallocated
enum codes" bounds it: a `PARAM` whose `kind` is a code this build does not know is exempt, and its
`PARAM_ENUM` labels are ignored rather than rejected — refusing them would be kind-specific
behaviour taken from an unallocated code. A label on a **known** non-ENUM kind is still
`ParamEnumNotEnum`, and one naming no declared `PARAM` is still `DanglingParamEnum`. Which reading
of #1259 ∩ §4.2 stands is PENDING (`docs/OPEN-QUESTIONS.md` 2026-12-27).

*(Amended 2026-12-29, #1573; protocol-l3 §4.2, maintainer ruling 2026-12-29.)* `VersionMismatch`: the
module's `IDENTIFY` answer carried a `major` other than the host's. Nothing else in that answer is
used, and the module is sent no `READ_DESC` and no demand traffic. It is reported once per attach
(`NodeVersionMismatch`, §7). Unlike the two states above it does not wait for a re-attach: the module
is asked `IDENTIFY` again every `TRUNK_busy_backoff_ceiling_ms`, answered or not, and an answer with
the host's `major` takes it into discovery. A due re-check is non-event demand work like any other
`IDENTIFY` (§6). A different `minor` changes nothing.

*(Amended 2026-12-29, #1575; protocol-l3 §4.2, maintainer ruling 2026-12-29.)* A module whose `IDENTIFY`
answer carried the host's `major` but whose descriptor's `PROTOCOL` record names another contradicts
itself. It enters `DescriptorRejected`, not `VersionMismatch`, with the verdict `OtherProtocolMajor`: it is
reported once and not asked again until it is re-attached. The check runs in
`CoreEngine::finish_descriptor()` before the two above, so the version is the reported cause even when
the descriptor also breaks this major's rules. A `PROTOCOL` record that does not decode names no version
and is `FailsValidation`. A different `minor` changes nothing.

## 3. Node record (module)

Fixed table, `LIMIT_max_nodes` entries, indexed by `node_id - ADDR_module_min` (R-05):

```cpp
struct NodeRecord {
    bool in_use = false;              // this index currently assigned to a slot (R-06)
    uint8_t backplane_addr = 0;       // owning backplane's trunk address (0 = none)
    uint8_t slot = 0;                 // slot index within that backplane's BP_SLOT_MAP
    DiscoveryState discovery = DiscoveryState::Undiscovered;
    uint16_t model_vendor = 0, model_hw_rev = 0, model_fw_rev = 0;  // ModelIdRec, once known
    uint16_t desc_crc = 0;            // IdentifyResp::desc_crc, once known
    const DescriptorCacheEntry* descriptor = nullptr;  // set once Discovered (cache hit or fresh read)
    // Liveness (R-03): independent of link::HealthTracker, which never sees module ids.
    uint8_t consecutive_failures = 0; // status-poll / demand-item failures since last success
    uint64_t suspect_since_us = 0;    // set when consecutive_failures reaches TRUNK_suspect_after_failures
    bool suspect_or_worse = false;    // true once SUSPECT; cleared by a valid answer
    bool offline = false;             // true once TRUNK_offline_after_suspect_ms elapses in SUSPECT
    // Channel-switch (spec User Story 3):
    bool switch_outstanding = false;
    uint8_t switch_channel = 0;
    uint64_t switch_deadline_us = 0;  // set from the descriptor's SwitchingRec::settle_ms
    uint64_t switch_yields_to_before = 0;  // after a REFUSED switch: this module's next switch
                                      // gives way to the events queued before this order (§6).
                                      // Cleared when that switch is issued and by the record
                                      // reset (FR-010).
    uint64_t switch_sent_before = 0;  // this module's last switch was sent after every switch with
                                      // a lower order was accepted (§6)
                                      // (Amended 2026-12-27, #1431: OPEN-QUESTIONS 2026-12-26 "Maintainer rulings on eight open design choices", item 5, and 2026-12-27 "Maintainer rulings on five design choices", item 4.)
    uint64_t switch_sent_in_turn = 0; // the engine's count of event drains when this module's last
                                      // switch was sent (§6; added 2026-12-28, #1535)
    uint64_t switch_sent_in_work_turn = 0; // the same for the demand work that is neither an event
                                      // nor a switch (§6; added 2026-12-29, #1571)
    // Event-rate / flood defence (spec FR-025/FR-026, research.md R-07 correction):
    uint8_t events_drained_this_window = 0;  // count within event_rate_window_start_us
    uint64_t event_rate_window_start_us = 0;
    bool event_faulted = false;       // true once the rate budget is exceeded; stops draining
    // Transaction cost / demotion (spec FR-027/FR-028, research.md R-11 correction):
    uint64_t last_measured_duration_us = 0;  // 0 = never measured; seeded conservatively on use
    uint8_t consecutive_overrun_superframes = 0;
    bool demoted = false;             // demand items drop to the back of their FIFO (R-07)
    uint8_t enrol_generation = 0;     // which enrolment of this id: advanced on every slot
                                      // assignment (skipping 0), KEPT across the record reset
                                      // like ever_discovered. (Amended 2026-12-22, #1355: OPEN-QUESTIONS 2026-12-22 f3-core rulings, item 12.)
    bool ever_discovered = false;     // the application has been TOLD of this id at least once: set
                                      // when the §8a ring accepts a presence event for it, KEPT
                                      // across the record reset; splits NodeDiscovered from
                                      // NodeRediscovered (§7)
    bool presence_owed = false;       // the ring refused this module's presence event; it is
                                      // re-offered, and its health reports wait for it (§7, §8a)
                                      // (Amended 2026-12-27, #1461: OPEN-QUESTIONS 2026-12-26 "Maintainer rulings on eight open design choices", item 6.)
    uint8_t refused_id_run = 0;       // #1534 (added 2026-12-29): §4, "Answer fault"
    uint64_t version_recheck_us = 0;  // VersionMismatch: when IDENTIFY is next sent (§2)
    bool version_mismatch_reported = false; // the §8a ring accepted this attach's one
                                      // NodeVersionMismatch; a refused one is made again on the
                                      // next such answer (both added 2026-12-29, #1573)
    // trunk §7 ERR_BUSY budget (#157, amended 2026-12-21): see BusyState below.
    BusyState busy{};
};
```

A node degrades to unreachable immediately when `backplane_addr`'s own `link::HealthTracker`
state is SUSPECT/OFFLINE or the trunk is `bus_fault()` (R-03), independent of
`consecutive_failures` — reported once as its own lifecycle event, not conflated with the
backplane's own forwarded notice. `event_faulted` and `demoted` are independent flags: a
flooding node is not necessarily an expensive one, and vice versa; each has its own lifecycle
report (§7).

`BusyState` (#157, amended 2026-12-21; trunk §7, values ruled 2026-12-20 #1128): per node id,
busy answers are counted per request, where the same request is the same opcode and payload
(ruling 2026-12-21). It is held by `NodeRecord` for a module and by `BackplaneRecord` for a
backplane's own requests:

```cpp
struct BusyRequestCount { bool used; uint8_t opcode; uint8_t payload_len;
                          uint16_t payload_crc; uint8_t count; };
inline constexpr size_t kBusyRequestSlots = 4;   // assumed sufficient; lowest count gives way
struct BusyState {
    BusyRequestCount requests[kBusyRequestSlots] = {};
    bool backoff = false;     // backed off: no host-initiated request is issued to the node
    bool exhausted = false;   // a budget was spent and no valid answer has come since
    uint32_t interval_us = 0; // TRUNK_busy_backoff_base_ms, doubling, capped at the ceiling
    uint64_t until_us = 0;    // back-off holds while now < until_us
    uint8_t undecodable_run = 0; // consecutive undecodable answers (amended 2026-12-26, #1240);
                                 // one failed transaction at TRUNK_suspect_after_failures
};
```

Any valid non-busy answer from the node resets the whole `BusyState` (ruling 2026-12-21). *Valid*
means an L3 message can be made of the answer at all: a buffer shorter than a header, a
`payload_len` that does not match the frame, or an `OP_ERROR` with no body to hold an error code
resets no busy count and ends no back-off, and by itself is scored as neither a valid response nor a
failed transaction for health (red team round 1 on PR #1228; docs/OPEN-QUESTIONS.md 2026-12-21,
option (a), ruled the same day).

A **run** of them is bounded (trunk §7 "Undecodable answers", amended 2026-12-22, #1240). Each one
advances `undecodable_run`; at `TRUNK_suspect_after_failures` the run is **one** failed transaction
and starts again from 0, so a backplane that answers nothing else is SUSPECT on its 9th answer (3
runs of 3) and OFFLINE `TRUNK_offline_after_suspect_ms` later. The run is reset by any answer an L3
message can be read from: a valid non-busy one, with the rest of the state, and an `ERR_BUSY`, which
resets the run and nothing else. A timeout or a CRC failure is not an answer and does not reset it;
it is charged as its own failed transaction, as before. The charge reaches `link::HealthTracker`
only for a backplane's own requests, as an exhausted busy budget's does. A **bridged** undecodable
answer charges the backplane nothing and is not a valid response of the backplane's either. By
itself it says nothing about the module (`Inconclusive`); the one that completes the module's run is
**one** failed transaction of the module's own (`Unreachable`: one `consecutive_failures`), so a
module that answers nothing else is SUSPECT on its 9th answer and OFFLINE
`TRUNK_offline_after_suspect_ms` later, behind a backplane that stays ENROLLED (amended 2026-12-28,
#1521; ruling 2026-12-27, docs/OPEN-QUESTIONS.md "Maintainer rulings on five design choices", item 1).

A message that decodes but **is not an answer** (amended 2026-12-27, #1367; protocol-l3 §3.1
"Response and error flags", ruling 2026-12-22 item 11) is a third class: one with flags bit0 clear,
one carrying the request's own opcode with bit1 set, or one under an opcode that is neither the
request's own nor `ERROR`, whatever bit1 says (amended 2026-12-28, #1540 and #1566). It is not a valid answer, so it resets no
busy count, ends no back-off and clears no exhaustion, and by itself it is scored as neither a valid
response nor a failed transaction, bridged or not. `account_busy()` gives it its own verdict
(`NotAnAnswer`), since an L3 message can be read from it — but it advances §7's
run (`undecodable_run`), because no answer was read out of either class:
`TRUNK_suspect_after_failures` of them in a row, of either class and in any order, are **one** failed
transaction (`NotAnAnswerRun`), so a trunk node whose own answers are nothing but these reaches SUSPECT and then
OFFLINE like a garbling one, and so does a module behind a bridge (#1521). One run for both, since two could be alternated for ever. An `OP_ERROR`
with no body is undecodable whatever its flags say. §7 names the class since the
ruling of 2026-12-27 (docs/OPEN-QUESTIONS.md, #1367).

Narrower than "the codecs accept it", deliberately (red team round 2; the second 2026-12-21 entry).
`l3::decode_error_resp()` is closed over the generated `ERROR_CODES` table and caps the detail at
`limits.error_detail_max`, so it is not the oracle here. Three shapes are therefore **valid answers**
that reset the state or, for `ERR_BUSY`, count against the budget:

- an answer carrying an **opcode** this build does not know (CLAUDE.md rule 7);
- an `ERROR` carrying an **error code** this build does not allocate — a future code, ignored as
  such, not evidence that the node failed to answer;
- an `ERROR` whose **detail** runs past `limits.error_detail_max` — including an `ERR_BUSY`, which
  is counted exactly as a bare one is, so the §7 bound cannot be evaded by appending bytes.

protocol-l3 §3.1 puts the error code in byte 0 of the body, so that one byte — read only after its
length is checked — settles both questions the accounting asks: did the node answer, and did it say
busy.

## 4. Backplane record

Fixed table, `ADDR_backplane_max - ADDR_backplane_min + 1` (15) entries, indexed by
`addr - ADDR_backplane_min` — mirrors `link/`'s own backplane addressing, kept separate from
`link::HealthTracker`'s own record (that one is L2's; this is discovery's):

```cpp
struct BackplaneRecord {
    bool enrolled = false;               // link::Notice::ENROLLED seen for this address
    uint8_t slot_count = 0;              // from the last BP_SLOT_MAP response (R-01)
    uint8_t node_id_by_slot[232] = {};   // slot -> module node id (0 = unassigned); sized to
                                          // LIMIT_bp_slot_map_max_slots (232, R-01 correction
                                          // 2026-09-21), not slot_count, so a backplane cannot
                                          // overrun this table by lying about its own
                                          // slot_count (bounds-checked on every write)
    // Transaction cost / demotion for this backplane's OWN status poll (spec FR-027/FR-028,
    // R-11 correction) — separate from any NodeRecord's own fields: a backplane's status poll
    // and its modules' demand traffic are measured and demoted independently, since a slow
    // module bus does not necessarily mean a slow backplane-level poll itself.
    uint64_t last_measured_duration_us = 0;
    uint8_t consecutive_overrun_superframes = 0;
    bool demoted = false;   // demotes only this backplane's MODULES' demand-item priority
                             // (R-07); the backplane's own status poll (FR-002) and the
                             // enrolment probe (FR-003) are never affected — see FR-028
    BusyState busy{};       // #157 (amended 2026-12-21): the backplane's OWN requests' ERR_BUSY
                             // budget (§3); a bridged busy charges the module, not this
    uint8_t status_fault_run = 0;       // #1534 (added 2026-12-29), below
    uint8_t slot_map_fault_run = 0;
    bool answer_fault_reported = false; // BackplaneAnswerFault told, its end not yet
};
```

*(Amended 2026-12-29, #1534; maintainer ruling 2026-12-29.)* **Answer fault.** An enrolled backplane can
count as working (trunk §7) while the host can use none of its own answers, or while it answers for a
module under an id the host refuses. Its health state does not change; the application is told by
`BackplaneAnswerFault` (§7). Three counts, each up to `TRUNK_suspect_after_failures`:

- `status_fault_run` and `slot_map_fault_run`: its answers to its own `GET_STATUS` and `BP_SLOT_MAP`
  that the host refused, could not read, or whose payload does not decode, since the last usable
  answer to that same request. An `ERROR` is a usable answer.
- `NodeRecord::refused_id_run` (§3), per module: answers given for that module and refused for their
  `node_id` (trunk §5, protocol-l3 §3), since the last readable one under the module's own id.

The fault starts when the first two add up to `TRUNK_suspect_after_failures`, or one module's count
reaches it. It is over when both of the first two are 0 and no module behind the backplane holds a full
count. A request that gets no answer changes no count. A report the §8a ring has no room for is made at
that address's next outcome, if it still holds.

## 5. Descriptor cache

Keyed by `(model_vendor, model_hw_rev, model_fw_rev, desc_crc)` — the full `ModelIdRec` triple
plus the descriptor CRC (spec FR-008; `l3::ModelIdRec` has three `u16` fields, not one scalar).
Fixed-capacity table, 32 entries (R-12) — generous against realistic rigs with many identical
modules; a full one refuses new entries and every subsequent unique descriptor is read fresh
rather than cached, a graceful degradation, not a crash:

```cpp
struct DescriptorCacheEntry {
    bool in_use = false;
    uint8_t filler_node = 0;                            // the one node whose READ_DESC answers fill
                                                        // this entry; 0 = none (free or complete)
                                                        // (Amended 2026-12-28, #1362, see below)
    uint16_t model_vendor = 0, model_hw_rev = 0, model_fw_rev = 0, desc_crc = 0;
    uint16_t len = 0;                                   // <= LIMIT_max_descriptor_bytes
    uint8_t blob[LIMIT_max_descriptor_bytes];            // raw TLV bytes, l3::RecordCursor over it
    uint32_t refcount = 0;                               // nodes currently pointing at this entry:
                                                           // incremented when a NodeRecord::descriptor
                                                           // is set to this entry (a fresh read's own
                                                           // completion, or a cache hit), decremented
                                                           // when that NodeRecord's slot is freed
                                                           // (reconcile_slot_map, R-06) — an entry with
                                                           // refcount == 0 is eligible for reuse by a
                                                           // later miss, never reclaimed while any node
                                                           // still points at it
};
```

*(Amended 2026-12-28, #1362: maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on eight open design choices", item 2.)* An entry that is `in_use` and not yet complete is
the reassembly buffer of a read in progress, and **one node fills it**: `filler_node`, recorded when
`on_identify()` claims the entry. The key a lookup can use before the read, `(module_type, desc_len,
desc_crc)`, is what a module claims about itself, so another node whose key matches may hold
different bytes. Such a node **waits**. It stays in `ReadingDescriptor`, is sent no `READ_DESC`,
spends none of protocol-l3 §4's read budget and contributes no chunk. The read then ends in one of
these ways:

| The filler's read | The filler | A waiter |
|---|---|---|
| admitted | `Discovered` | `Discovered` on the same entry, having read nothing (SC-004) |
| rejected (§2) | `DescriptorRejected`, reported once | back to `Identifying`, then its own read |
| abandoned: a wrong offset, an empty or over-long chunk, a content-CRC mismatch, a full chunk ring | back to `Identifying` | the same |
| read budget spent (§2) | `DescriptorUnreadable`, reported once | the same |
| its slot is vacated (FR-010) | its record is reset | the same |
| its backplane is SUSPECT or OFFLINE, and the waiter's is not | starts again when it can be reached: it shares the next read, or waits on it | back to `Identifying`, then its own read |

In every row but the first the entry is freed. Of several waiters the first to identify again fills
the next read and the others wait on it. The wait is bounded by the filler's read budget, which is
per attach and is not reset by going back through `IDENTIFY`. The last row is there because a module
behind a down backplane may be sent nothing (R-07's #1352 amendment), so its budget may not move.

## 6. Demand items (R-07)

Three fixed-capacity ring buffers (`LIMIT_max_nodes` entries each), drained in this fixed
order every superframe after status polls and the enrolment probe (spec FR-020, R-07) — plus a
fourth, drained ahead of all three (amended 2026-12-22, #1112; see the note after the block):

```cpp
struct EventDrainItem { uint8_t node_id; uint64_t order; };  // GET_EVENT to node_id; repeated while event_pending > 0.
                                 // `order` counts events as they are queued (added 2026-12-27, #1431)

struct DescChunkItem { uint8_t node_id; uint16_t offset; };  // next READ_DESC chunk (R-09)

struct ParamOpItem {
    uint8_t node_id;
    enum class Kind : uint8_t { Set, Get } kind;
    uint8_t param_id, scope;
    uint16_t value;        // Set only
    ParamRequestId request_id;  // Get only (R-10); Set carries none — fire-and-forget except
                                 // for its own failure report (FR-023)
    uint8_t enrol_generation;   // both kinds: the target's NodeRecord::enrol_generation when
                                 // accepted; an item whose id has another one is not issued.
                                 // (Amended 2026-12-22, #1355: OPEN-QUESTIONS 2026-12-22 f3-core rulings, item 12.
                                 // Amended 2026-12-26, #1470: was "Set only"; OPEN-QUESTIONS 2026-12-26
                                 // rulings on eight open design choices, item 7.)
};
```

*(Amended 2026-12-22, #1112: maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on the f3-core backlog", item 5 — gap 3 of the 2026-12-20 entry "T034-T036 (#704-#707):
the shapes User Story 3 needed that `data-model.md` §6 and `contracts/core-cpp.md` do not give",
option (a), ratify the order as built.)* The engine has **four** demand rings, not three. The
fourth carries the accepted channel switch (spec FR-011, `contracts/core-cpp.md` §Engine
`select_channel()`), also `LIMIT_max_nodes` deep and holding at most one item per node:

```cpp
struct ChannelSwitchItem { uint8_t node_id; uint8_t channel; uint64_t order; };
                                 // SELECT_CHANNEL; absolute channel index (rule 2). `order` counts
                                 // switches as they are accepted (added 2026-12-27, #1431)
```

Drain order every superframe's demand phase: **channel switches first**, then the FR-020 floor
arbitration, then event drains, descriptor chunks and parameter operations as above. The channel
ring is not subject to the FR-020 floor and a pending switch does not count as non-event demand
work, so a burst of queued switches is served ahead of every pending event. The cost was measured
and accepted with the ruling: `tests/unit/test_core_events.cpp` "#1112 gap 3, ruled (a): ..."
pins the event's delay at 3 superframes behind 12 switches and 54 behind 111 (the largest burst
of switches queued for OTHER nodes — `select_channel()` also admits the event's own node, so a
burst of 112 is reachable, and PR #1371's red team REPORTED it at 112 superframes on a
scratch harness before #1127 — not pinned by any committed case, and not an extrapolation from the
pins). The second pin was 111 until #1127 capped the status polls of a superframe at P. Both are
longer than SC-002's period, and SC-002 excepts exactly this case (amended 2026-12-23, #1407); the
same amendment is recorded at `research.md` R-07.

*(Amended 2026-12-27, #1431: maintainer rulings in `docs/OPEN-QUESTIONS.md`: 2026-12-26 "Maintainer
rulings on eight open design choices", item 5, and 2026-12-27 "Maintainer rulings on five design
choices", item 4.)* One exception to "channel switches first": after a module's switch is
**refused** (an `ERROR` answer, #1123), its next switch waits for the events that were already queued
at the refusal, and for no later one. In each demand phase it is passed over if the event that would
go out next is one of those. It is not passed over when no event was queued at the refusal, when those
left cannot be issued (the node is faulted, backed off, has had its turn or is held as unreachable,
#1352), when a later event would go out ahead of them (FR-028), or when the FR-020 floor defers the event ring. Non-event work
precedes a queued retry at most once (#1571, below). While the retry is queued, wherever FR-028 has put it in the ring, each other
module sends at most one switch ahead of it, but for a turn. The retry therefore waits, while its module
is reachable, for at most one demand item for each event queued at the refusal, one for each other
module, one more event when it is held behind a demoted module's own switch (#1535), one item of non-event
work (#1571), and the turns of
unreachable modules (at most one in 10 superframes, #1352); a module enrolled
again counts as another one. A retry whose own module is unreachable is held like any other item of
that module, and holds no other module's switch back. In a turn it gives way only to its own module's
event. After a switch that settled or timed out the module's next one waits
for no particular event, but gives way to one if none has been drained since the last was sent, by the same
"would go out next" test and not in a turn; and no module sends a second switch ahead of any switch that
was queued when it sent its first, so a demoted module's is passed at most once by each other module
*(Amended 2026-12-28, #1535: maintainer ruling, `docs/OPEN-QUESTIONS.md` "#1535: ...")*. After any switch,
refused or not, the module's next one also gives way to one item of non-event work (an IDENTIFY, a descriptor
chunk or a parameter operation) if one can go out and none has since the last was sent; that item then goes
ahead of the event ring. An item that does not fit in what is left of the superframe's budget leaves the slot
to the switch and is still owed. Not in a turn, and not for a switch that waits for an event or behind an older switch
*(Amended 2026-12-29, #1571: maintainer ruling, `docs/OPEN-QUESTIONS.md` "#1571: ...")*. Which case or argument each part rests on is tabled in the 2026-12-27
"#1431: the yield after a refused channel switch, as applied" entry of `docs/OPEN-QUESTIONS.md`. The
pins above (3 and 54) are unchanged.

*(Amended 2026-12-27, #1511: maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on eight open design choices", item 8.)* The parameter ring is not always last. The discovery
work that has no ring (the descriptor recovery sweep, the stalled-read retry and the IDENTIFY scan)
takes turns with it at the first demand slot the descriptor chunks leave: while both have something to
send, neither leads two such superframes running. *(Amended 2026-12-28, #1511: `docs/OPEN-QUESTIONS.md`
"#1511: a turn the budget refuses goes to the other side for that superframe".)* A side whose item does
not fit in what is left of the budget gives the slot to the other for that superframe and is still owed
its turn. The other three rings keep their places. State:

```cpp
bool discovery_leads;       // in this superframe; fixed when it opens
bool discovery_leads_next;  // in the next one: set by the superframe's first issued item of the two
bool lead_taken;            // whether either has issued in this superframe yet
enum class DiscoveryPass : uint8_t { None, Retry, Identify } last_discovery_pass;
                            // the retry and the IDENTIFY scan alternate: the one that did not issue
                            // last goes first; before either has, the superframe's parity decides
```

What each side waits was measured and is recorded at `research.md` R-07.

## 7. Lifecycle event (spec FR-016/017/022/026/028, callback R-04)

One discriminated struct, not a class hierarchy (matches `link::Notice` + `addr`):

```cpp
enum class LifecycleKind : uint8_t {
    NodeDiscovered, NodeRemoved, NodeRediscovered,          // presence: NodeRemoved fires on
                                                             // BP_SLOT_MAP occupancy loss;
                                                             // NodeDiscovered/NodeRediscovered
                                                             // fire on reaching Discovered
                                                             // (spec US5 AS1: "fully
                                                             // identified and described", not
                                                             // merely present)
    NodeSuspect, NodeOffline, NodeRecovered,                // module liveness, derived (R-03)
    BackplaneSuspect, BackplaneOffline, BackplaneRecovered, // forwarded link::Notice (R-03)
    BusFault, BusRecovered,                                 // forwarded link::Notice (bus-level, addr = 0)
    ChannelSettled, ChannelSwitchTimedOut,                  // spec User Story 3
    ModuleEvent,                                            // a drained l3::GetEventResp
    ParamSetFailed,                                         // spec FR-023 (Set only; Get failure is a ParamResult, R-10)
    NodeEventFault, NodeEventFaultCleared,                  // spec FR-026: a node's event-delivery
                                                             // rate exceeded budget / recovered
                                                             // (research.md R-07 correction)
    Demoted, DemotionCleared,                               // spec FR-028: a node's, or a
                                                             // backplane's own modules',
                                                             // demand-traffic priority reduced /
                                                             // restored (research.md R-11
                                                             // correction) — never the backplane's
                                                             // own status poll or the enrolment
                                                             // probe, which demotion never touches
    ChannelSwitchRefused,                                   // AMENDED 2026-12-20 (issue #1123),
                                                             // ratified by docs/OPEN-QUESTIONS.md
                                                             // 2026-12-20 "Maintainer rulings on
                                                             // seven pending entries", item 1,
                                                             // option (c): spec User Story 3 — an
                                                             // ERROR answer to SELECT_CHANNEL
                                                             // (module refusal, or trunk §8's
                                                             // bridged ERR_BUSY) clears the
                                                             // outstanding switch and is reported
                                                             // at once, carrying the error code
    // (NodeIdPoolExhausted: core_types.hpp, recorded in OPEN-QUESTIONS 2026-09-28.)
    NodeDescriptorUnreadable, NodeDescriptorChanged,        // #161 (amended 2026-12-21): a node
                                                             // entered DescriptorUnreadable (§2),
                                                             // budget spent / desc_crc changed
                                                             // without re-insertion; once per
                                                             // entry
    NodeBusyBackoff, NodeBusyBackoffCleared,                // #157 (amended 2026-12-21): trunk
                                                             // §7 — a node's ERR_BUSY budget
                                                             // was spent and it is backed off /
                                                             // a valid non-busy answer ended the
                                                             // back-off; once per episode.
                                                             // node_id: module id, or the
                                                             // backplane's trunk address
    NodeDescriptorRejected,                                 // #160 (amended 2026-12-21): a
                                                             // node entered DescriptorRejected
                                                             // (§2); once per attach; carries
                                                             // rejected_status
    NodeVersionMismatch,                                    // #1573 (amended 2026-12-29): a
                                                             // node entered VersionMismatch (§2);
                                                             // once per attach; carries
                                                             // identified_major
    BackplaneAnswerFault, BackplaneAnswerFaultCleared,      // #1534 (amended 2026-12-29): a
                                                             // backplane's answers cannot be used
                                                             // / can again (§4); once per episode;
                                                             // node_id: its trunk address; no
                                                             // health state changes
};

struct LifecycleEvent {
    LifecycleKind kind;
    uint8_t node_id;              // module or backplane trunk address; 0 for BusFault/BusRecovered
    // Payload, meaningful only for the matching kind:
    uint8_t module_event_type = 0, module_event_remaining = 0;  // ModuleEvent
    const uint8_t* module_event_detail = nullptr; uint8_t module_event_detail_len = 0;
    uint8_t failed_param_id = 0, failed_reason = 0;              // ParamSetFailed
    uint8_t failed_scope = 0;            // ParamSetFailed: the scope the Set was issued or
                                         // queued for (0xFF = module, else a channel; always
                                         // written, no sentinel). (Amended 2026-12-22, #996:
                                         // OPEN-QUESTIONS 2026-12-22 f3-core rulings, item 10.)
    uint8_t failed_generation = 0;       // ParamSetFailed: the enrolment the Set was accepted
                                         // for. If node_id is held by a DIFFERENT enrolment at
                                         // delivery, the report is suppressed and counted
                                         // (suppressed_param_reports()), not delivered; an id
                                         // that is merely unassigned is still delivered.
                                         // (Amended 2026-12-22, #1355: OPEN-QUESTIONS 2026-12-22 f3-core rulings, item 12.)
    bool demoted_is_backplane = false;  // Demoted/DemotionCleared: node_id names a module, or
                                         // (this true) a backplane whose MODULES were demoted
    AdmissionStatus rejected_status = AdmissionStatus::Ok;  // NodeDescriptorRejected: which
                                         // reference dangled (never Ok on that kind; #160), a
                                         // label on a non-ENUM param (#1259), the streaming
                                         // validator's refusal, FailsValidation (#1257), or
                                         // another major, OtherProtocolMajor (#1575)
    l3::Status rejected_l3_status = l3::Status::Ok;  // FailsValidation ONLY: the validator's
    uint8_t rejected_record_type = 0;    // own DescriptorReport (status, offending record type,
    uint16_t rejected_offset = 0;        // its byte offset; for MissingRequired the ABSENT type
                                         // and the blob length, for BlobTooLarge both 0). "No
                                         // detail" (Ok, 0, 0) on every other verdict and kind.
                                         // (Amended 2026-12-22, #1331.)
    uint8_t identified_major = 0;        // NodeVersionMismatch: the major the module answered
                                         // (added 2026-12-29, #1573)
};
```

**Presence precedes health** *(Amended 2026-12-22, #1353, recording #1065: maintainer ruling
2026-12-22, `docs/OPEN-QUESTIONS.md` 2026-12-22 "Maintainer rulings on the f3-core backlog", item 1, which ratified the behaviour on `main`)*: the three derived module-liveness
kinds `NodeSuspect`, `NodeOffline` and `NodeRecovered` are delivered **only** for a node that has
already reached `Discovered` (§2) — the one transition on which `NodeDiscovered` or
`NodeRediscovered` is *offered* to the application. A slot that is occupied but not yet
`Discovered` is reported no liveness at all, whether the liveness would arise
from the module's own polling, from its backplane's cascade, or from a settled bridged silence.
What makes it true is a `Discovered` gate in four of the **five** transition paths that reach
`report_node_health()`, the one function that enqueues those kinds: `complete_request()` and
`settle_bridged_silence()` (both through `note_module_outcome()`), `degrade_nodes_behind()` (through
`degrade_node()`) and `restore_nodes_behind()`. The fifth is treated in the paragraph after this one;
it has no such gate.
Two of the four gates are observable, and each is pinned by a named case
that fails when its gate is removed: `US5 AS1/AS4: no liveness is reported for a module the
application was never told was discovered` (`tests/unit/test_core_lifecycle.cpp`, the module's own
polling) and `US5 AS1/AS4 (#1353): a backplane outage reports no liveness for a module behind it the
application was never told was discovered` (the cascade). The other two are redundant under the
engine's current transitions: `suspect_or_worse` and `silence_unattributed` are only ever set on a
`Discovered` node, and `Discovered` is left only through a full `NodeRecord` reset that clears both.
Removing either gate changes no outcome the suite observes (demonstrated by the #1353 gate-removal
runs: with either gate deleted all 35 unit binaries stayed green). That is a control on the current
transitions, not a guarantee, and both gates stay as defence in depth.

The fifth path has no `Discovered` gate, and there the claim rests on that same control rather than
on a gate. `tick_node_liveness()` — trunk §7's SUSPECT -> OFFLINE dwell, run straight from
`open_superframe()`, not from any of the four — filters on `in_use`, `suspect_or_worse` and
`offline` and never reads `discovery`; for a module condemned by its **own** polling it is the only
producer of the `NodeOffline` transition, since `degrade_node()` reports that kind only under the
cascade's `to_offline`. So for that one transition the "**only**" above is held up by the
`suspect_or_worse` invariant of the previous paragraph — which this section labels a control on the
current transitions and not a guarantee — and not by a test of `discovery` (by construction of that
function and of its single call site). A gate of its own was declined (#1462).

*(Amended 2026-12-27, #1461.)* The five paths meet in one place. `report_node_health()` is called by
`restore_nodes_behind()`, `degrade_node()`, `note_module_outcome()` and `tick_node_liveness()` for a
transition, and by `reoffer_node_health()` once per superframe for what is still owed (§8a). It is
the only function that names the three kinds to an enqueue. That is true of the current contents of
`core/`, not of the language; `grep -n "report_node_health(" core/core_engine.cpp` re-derives it.

**The application is told of presence before health** *(Amended 2026-12-27, #1461: maintainer ruling
2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on eight open design choices", item 6)*.
The four gates test the *state*, and a node can be `Discovered` before the application has heard so:
§8a's ring may refuse its `NodeDiscovered`/`NodeRediscovered`. Such an event is **owed**
(`NodeRecord::presence_owed`). It is offered again once per superframe until it lands, ahead of any
owed health report, and `report_node_health()` offers nothing for that node until it has. So while a
module stays in its slot, no `NodeSuspect`, `NodeOffline` or `NodeRecovered` for it is enqueued ahead
of its presence event: by construction of `report_node_health()`, given that it is the one function
above, and because the ring is a FIFO. It is demonstrated by the `#1461: ...` cases in
`tests/unit/test_core_lifecycle.cpp`. Held health reports are not lost; they follow in trunk §7's
order, or are cancelled as §8a describes.

- **Which presence kind.** The split follows what the application has been *told*: the first presence
  event it receives for a node id is `NodeDiscovered`, and any later one is `NodeRediscovered`.
  `NodeRecord::ever_discovered` is therefore set when the ring accepts the event, not when the node
  reaches `Discovered`. The two differ only after a refusal.
- **Departure.** An owed presence event goes with the module's record, because delivering it later
  would announce a module that is no longer there. `NodeRemoved` is unchanged: it is reported whether
  or not the application was told of the module, so it can still arrive for an id with no presence
  event ahead of it.
- **Not covered.** Only the three health kinds wait. A `ModuleEvent`, or any other kind that names the
  node, can still be delivered ahead of an owed presence event.

## 8. Parameter request result (R-10)

```cpp
using ParamRequestId = uint8_t;  // opaque; scoped to outstanding requests, reused once its
                                 // result is delivered OR once that delivery is refused by the
                                 // §8a ring

struct ParamResult {
    bool ok;
    uint16_t value = 0;     // meaningful only if ok
    uint8_t reason = 0;     // meaningful only if !ok (protocol-l3.md §3.1 error codes, or a
                             // link/transaction-level failure — see contracts/core-cpp.md)
};
```

*(Amended 2026-12-21, #1125: maintainer ruling 2026-12-20, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on seven pending entries", item 3 — an id is also released when the §8a ring refuses its
result's delivery, so the result is lost and the id was never going to come back otherwise. The
same amendment is recorded at `research.md` R-10.)*

## 8a. Pending-delivery queues (spec FR-021, R-04 correction)

Two fixed-capacity rings, `LIMIT_max_nodes` entries each — `run_superframe()` enqueues onto
these; only `CoreEngine::drain_callbacks()` (caller-invoked, never called from inside
`run_superframe()`) actually calls `CoreCallbacks::on_lifecycle`/`on_param_result`. This is
what makes "the scheduler proceeds regardless of how long the application takes" true by
construction, not by convention (R-04):

```cpp
struct ParamResultDelivery { ParamRequestId id; ParamResult result; };

// Ring<LifecycleEvent, LIMIT_max_nodes> pending_lifecycle_;
// Ring<ParamResultDelivery, LIMIT_max_nodes> pending_param_results_;
// uint32_t dropped_deliveries_ = 0;  // enqueue onto a full ring refuses (drop-newest) and
                                       // counts here rather than silently reordering or
                                       // evicting an older, possibly more urgent, notice
// uint32_t dropped_lifecycle_deliveries_ = 0;     // #1061: the same refusals, split by
// uint32_t dropped_param_result_deliveries_ = 0;  // ring; the two always sum to the total
```

*(Amended 2026-12-26, #1348: maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on the f3-core backlog", item 15.)* **The lifecycle ring's reserve.** The last
`kLifecycleReserveSlots` slots of `pending_lifecycle_` (`LIMIT_max_nodes / 16`, 8 of 128) accept
only the *reserved* kinds:

- presence: `NodeDiscovered`, `NodeRemoved`, `NodeRediscovered` (spec FR-017);
- health and bus state: `NodeSuspect`, `NodeOffline`, `NodeRecovered`, `BackplaneSuspect`,
  `BackplaneOffline`, `BackplaneRecovered`, `BusFault`, `BusRecovered` (FR-022, R-03);
- the event fault: `NodeEventFault`, `NodeEventFaultCleared` (FR-026), so that a flood cannot
  suppress the report that it is a flood.

Every other kind, `ModuleEvent` included, is refused once the ring holds
`LIMIT_max_nodes - kLifecycleReserveSlots` notices, whatever their kinds. For those kinds, "a full
ring" and "no room" in this document and in the comments that cite it mean that limit. The rest of
the rule is unchanged: the refusal is of the newest and is counted, nothing is evicted, and delivery
stays in enqueue order, so the reserve is room and not priority. Reserved kinds may fill the whole
ring. `pending_param_results_` has no reserve. A `ParamSetFailed` for a queued Set whose node has
left is carried over, not counted, when this limit leaves no room for it (§6, FR-023).

What this gives is that no run of module events, however long, takes the last
`kLifecycleReserveSlots` slots. It does not give "no health notice is ever lost": more reserved
notices than the ring has free slots still overflow it, and the surplus is counted. The depth and
the event-fault classification were ratified on 2026-12-27 (`docs/OPEN-QUESTIONS.md` 2026-12-26,
#1348).

*(Amended 2026-12-22, #1113.)* **Per-stream counts (#1061).** Every refusal increments
`dropped_deliveries_` and exactly one of the two per-stream counts, so an application can tell a
lost lifecycle notice from a lost parameter result; `dropped_deliveries()` keeps its meaning (the
total). All three are read-only accessors of the same name. **Owed health reports (#1066).** A
module's `NodeSuspect`, `NodeOffline` or `NodeRecovered` that the lifecycle ring has no room for is
*owed*, not dropped — the engine records per node what the application has been told and re-offers
the difference once per superframe, in trunk §7's order (`NodeRecovered` for an episode the
application was told of, then `NodeSuspect`, then `NodeOffline`). These three kinds are therefore
offered **only into a ring with room**, so none of the three counters ever moves for them: a counter
that moved for a notice still on its way would be a false report of loss. So the application never
receives `NodeOffline` for a module whose `NodeSuspect` it did not receive. *(Amended again
2026-12-22, red team round 2.)* A later transition of the same module may **cancel** an owed report
rather than let it land — the engine converges what the application has been told towards the
latched state, so a report the state has moved past is never offered again. A cancelled report is
reported nowhere and counted nowhere, and that is a **class**, not a single case: an owed
`NodeSuspect` or `NodeOffline` cancelled by the module recovering (an episode that opened and
closed entirely while the ring was full is one shape of this) and an owed `NodeRecovered` cancelled
by a fresh degrade. What the application loses is the knowledge that an intermediate transition
happened; what it never loses, for a module that stays in use, is agreement about the module's
*current* state — which is why no count is raised: module health is readable through the callback
stream alone, so a count here would name nothing the application could re-read. Recorded in
docs/OPEN-QUESTIONS.md (2026-12-22) as a ruling a maintainer may overturn. Drop-newest, and its
counting, are unchanged for every other kind, this backplane's own
`BackplaneSuspect`/`BackplaneOffline` and a departing module's `NodeRemoved` included.

*(Amended 2026-12-27, #1461: maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md` "Maintainer
rulings on eight open design choices", item 6.)* **Owed presence events.** A `NodeDiscovered` or
`NodeRediscovered` the lifecycle ring refuses is counted, as any other kind is, **and** is owed: it is
offered again once per superframe until it lands or the module leaves its slot (§7). It is counted
once, at the refusal. A re-offer is made only into a ring with room, so it never counts. This is
`NodeIdPoolExhausted`'s rule rather than the health reports': an owed presence event can still be
lost, when the module leaves first, and is then already counted. So for these two kinds a count means
"refused", and the event may still arrive.

## 9. Superframe budget state (R-11)

```cpp
struct SuperframeBudget {
    uint64_t period_us;        // TRUNK_T_poll_us, read from the generated header once
    uint64_t remaining_us;     // reset to period_us at the start of every superframe
};
```

Debited by each scheduled transaction's cost estimate: that target's own
`last_measured_duration_us` (§3, §4) once one exists, or the worst-case wire time at the rate
`Master::bit_rate()` currently reports (the same reasoning `link/health.cpp`'s
`kOutcomeWindowUs` already applies at L2) as the seed for a target never yet measured — never a
fixed per-item cost, and never the worst-case bound once a real measurement exists (R-11,
corrected 2026-09-21 per spec FR-027). The actual elapsed time of every completed transaction
(via `Clock`) then updates that target's `last_measured_duration_us` for the next superframe
that schedules it.

**The demotion window** *(added 2026-12-26, #1322: maintainer ruling 2026-12-22,
`docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 14)*. FR-028's
"consistently" is a windowed count: a target is demoted when at least **N = 3** of its last
**M = 5** charge events measured over its fair share. Both numbers are scheduling policy of this
engine (`kDemoteAfterOverrunSuperframes` and `kDemoteWindowCharges` in `core/core_engine.cpp`),
not protocol limits.

- **Charge event.** One completed, *answered* transaction of the target's own, compared with the
  fair share. For a backplane that is its `GET_STATUS`, on alternate polls of its own (trunk §6;
  per-backplane alternation since #1127), so a standing overrun demotes within 2 × N of that
  backplane's own polls. In superframes that is 2 × N while the enrolled count is at most the
  per-superframe status-poll capacity P, and 2 × N × ⌈enrolled / P⌉ above it, because each
  backplane's turn then recurs only every ⌈enrolled / P⌉ superframes (`core/core_engine.cpp`'s
  `issue_next()` rotation note; at the 15 backplanes protocol-l3 §2 allows and P = 3 that is 30
  superframes, not 6). For a node it is a completed demand
  transaction, at most one per superframe, however far apart they fall — the node arm's window is
  not a window of superframes (`docs/OPEN-QUESTIONS.md` 2026-10-08, pending). An unanswered
  transaction is no charge event and leaves the window as it was.
- **State.** `uint8_t overrun_history` on both the node record (§3) and the backplane record (§4):
  the last eight outcomes, newest in bit 0, 1 = over share. The test counts the low M bits.
- **Demote.** Tested on an overrunning charge only; an honest charge never demotes.
- **Clear** *(amended 2026-12-27, #1520: maintainer ruling 2026-12-26, `docs/OPEN-QUESTIONS.md`
  "Maintainer rulings on eight open design choices", item 3; one honest charge used to clear)*.
  `demoted` clears when **fewer than N of the last M** charges are over the share, tested on an
  honest charge only, since an overrunning one can never lower the count. A target that keeps
  oscillating therefore stays demoted, and is reported once, while N of its last M charges are
  over. The accepted cost is that a target recovering from a standing overrun is held for three
  honest charges, and no target for more than three in a row. The clear does **not** reset
  `overrun_history`, which advances on every charge event whatever `demoted` is: a history an
  honest answer could wipe is the consecutive rule again. `consecutive_overrun_superframes` does
  reset, on every honest charge, whether or not the demotion clears.
- **`consecutive_overrun_superframes`** keeps its meaning — the length of the current unbroken run
  of overrunning charges — and no longer decides demotion.

What this bounds is density, in both directions and by construction of the count: a target over
its share fewer than N times in every M charges is not demoted, and one demoted stays so exactly
while its last M charges hold at least N overruns.

## 10. `BP_SLOT_MAP` response payload (R-01, new protocol addition)

```
u8    slot_count
bytes occupied [ceil(slot_count/8)]   // bit i = slot i occupied
bytes changed  [ceil(slot_count/8)]   // bit i = slot i changed since the last response
```

`l3::BpSlotMapResp` (`l3_types.hpp`), `encode_bp_slot_map_resp` / `decode_bp_slot_map_resp`
(`l3_payload.hpp`), a golden vector `msg_bp_slot_map_resp_full_occupancy`
(`slot_count = 232`, every bit set, exercising `LIMIT_bp_slot_map_max_slots` — the largest
`slot_count` before exceeding `LIMIT_max_l3_payload`). Implemented in #676/T005-T010.
