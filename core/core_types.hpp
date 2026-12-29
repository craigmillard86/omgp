// OMGP host-core — shared value types every other core/ component builds on.
// protocol-l3 §2 (the host maps (backplane, slot) -> node ID; NodeRecord/BackplaneRecord are
// that map's tables), §3 (status/error vocabulary ParamResult::reason carries), §4 (descriptor
// TLV bytes DescriptorCacheEntry::blob holds verbatim); trunk §6 (superframe period, the
// SuperframeBudget), §7 (SUSPECT/OFFLINE thresholds NodeRecord's liveness fields mirror at
// module level, research.md R-03).
// Embedded path (CLAUDE.md rule 5): C++17, no exceptions, no RTTI, no heap, no OS.
// Declarations only — this header holds no engine, no scheduling and no codec; the one piece
// of behaviour is Ring<T, N>, the fixed-capacity container the demand rings (data-model.md §6)
// and the pending-delivery rings (§8a) are declared in terms of.
// Spec: specs/003-host-core-engine/data-model.md §1-9 and §8a;
//       specs/003-host-core-engine/contracts/core-cpp.md "Types".
#pragma once

#include "descriptor_admission.hpp"
#include "l3/l3_types.hpp"
#include "omgp_protocol.h"

#include <cstddef>
#include <cstdint>

namespace omgp {
namespace core {

// --- Guards on the YAML-editable operands these tables are sized and indexed by -------------
// Same shape as link/link_types.hpp:43/:52 one layer down: a protocol edit that breaks a
// structural assumption fails the build HERE, with a message naming what it broke, rather
// than as an out-of-range table access at some unrelated call site.

// data-model.md §3 / research.md R-05: NodeRecord tables are indexed by
// `node_id - ADDR_module_min`, so the whole module address range must fit inside a
// LIMIT_max_nodes-entry table. Widening the address range past the table size in the YAML
// must fail here, not as an out-of-bounds write the first time the widened id is assigned.
static_assert(ADDR_module_max >= ADDR_module_min,
              "ADDR_module_min..ADDR_module_max must not be inverted or the node index wraps");
static_assert(static_cast<size_t>(ADDR_module_max) - static_cast<size_t>(ADDR_module_min) + 1 <=
                  static_cast<size_t>(LIMIT_max_nodes),
              "LIMIT_max_nodes must cover ADDR_module_min..ADDR_module_max: the node table is "
              "indexed by node_id - ADDR_module_min (data-model.md §3, R-05)");

// data-model.md §8/§8a: ParamRequestId is a uint8_t (§8) whose id space is scoped to the
// parameter FIFO's own fixed capacity, and §8a fixes that capacity at LIMIT_max_nodes. Raising
// max_nodes past what a uint8_t can express in the YAML would alias request ids across FIFO
// slots — a ParamResult delivered against the wrong outstanding request — with no out-of-range
// access anywhere to catch it. It must fail here instead.
static_assert(LIMIT_max_nodes <= UINT8_MAX,
              "ParamRequestId is uint8_t and its id space is the parameter FIFO's capacity: "
              "LIMIT_max_nodes must fit a uint8_t or request ids alias (data-model.md §8, §8a; "
              "research.md R-10)");

// data-model.md §4: BackplaneRecord tables are sized
// `ADDR_backplane_max - ADDR_backplane_min + 1` and indexed by `addr - ADDR_backplane_min`.
// An inverted range would wrap that subtraction into a huge size_t table size.
static_assert(ADDR_backplane_max >= ADDR_backplane_min,
              "ADDR_backplane_min..ADDR_backplane_max must not be inverted or the backplane "
              "table size wraps (data-model.md §4)");

// data-model.md §3 / §4: two tables reserve 0 as their "empty" sentinel — NodeRecord's
// `backplane_addr` (0 = none) and BackplaneRecord's `node_id_by_slot` (0 = unassigned). That is
// sound only while no reachable address is 0. Lowering either YAML minimum to 0x00 would make a
// real address indistinguishable from "empty" while every other assert here still passed, so
// the sentinel's precondition is pinned rather than left as a property of the current YAML.
static_assert(ADDR_backplane_min > 0,
              "NodeRecord::backplane_addr uses 0 as its 'no owning backplane' sentinel: "
              "ADDR_backplane_min must stay nonzero (data-model.md §3)");
static_assert(ADDR_module_min > 0,
              "BackplaneRecord::node_id_by_slot uses 0 as its 'unassigned slot' sentinel: "
              "ADDR_module_min must stay nonzero (data-model.md §4)");

// data-model.md §4: node_id_by_slot is sized LIMIT_bp_slot_map_max_slots and indexed by a slot
// number that can only reach the host inside BP_SLOT_MAP's own uint8_t slot_count field (§10,
// research.md R-01). This assert guards ADDRESSABILITY, not overrun: raising the YAML cap past
// what a uint8_t can express would leave the table's upper entries unnameable by any slot_count
// the wire can carry, and would make l3's own `slot_count > LIMIT_bp_slot_map_max_slots` cap
// check (l3/l3_payload.hpp, R-01) vacuous — every slot_count would pass it.
// Overrun is the OTHER direction, and this assert does not address it: a slot_count ABOVE the
// cap is reachable whenever the cap is below UINT8_MAX, as it is today. What stops that write is
// the decode-side cap check above plus the per-write bound on node_id_by_slot below — not this
// header, which only fixes the size.
static_assert(LIMIT_bp_slot_map_max_slots > 0 && LIMIT_bp_slot_map_max_slots <= UINT8_MAX,
              "LIMIT_bp_slot_map_max_slots must be a nonzero value a uint8_t slot_count can "
              "express (data-model.md §4, §10; research.md R-01)");

// data-model.md §5: DescriptorCacheEntry::len (uint16_t) must be able to hold any length
// blob[LIMIT_max_descriptor_bytes] can contain.
static_assert(LIMIT_max_descriptor_bytes <= UINT16_MAX,
              "DescriptorCacheEntry::len is uint16_t: LIMIT_max_descriptor_bytes must fit it "
              "(data-model.md §5)");

// --- Derived module liveness (spec FR-022, research.md R-03) -------------------------------
// trunk §7 gives a node 3 consecutive failed transactions before SUSPECT and 1 s in SUSPECT before
// OFFLINE. link::HealthTracker applies that to TRUNK addresses only — 15 backplanes and the host
// (link/health.hpp's 16-entry table) — because a module address never appears at L2 at all
// (trunk §5: "frames for modules are addressed to their backplane, which bridges by L3 node ID").
// R-03 therefore derives module liveness in core/, counted per module in NodeRecord (§3), reusing
// THESE SAME symbols "for consistency of meaning": the failure count is
// TRUNK_suspect_after_failures, read where it is compared, and the dwell is the symbol below.
//
// Microseconds, because every clock reading in this engine is in microseconds and the YAML's own
// symbol is in milliseconds — the identical conversion link/health.cpp:25 makes for
// kOfflineThresholdUs one layer down, and the reason this is a named constant rather than an
// expression repeated at each comparison (CLAUDE.md rule 4: the symbol, never the number).
constexpr uint64_t kUsPerMs = 1000; // literal-ok: unit conversion, not a protocol value
constexpr uint64_t kModuleOfflineAfterSuspectUs =
    static_cast<uint64_t>(TRUNK_offline_after_suspect_ms) * kUsPerMs;

// NodeRecord::switch_deadline_us for a channel switch that has been ACCEPTED but not yet put on
// the wire: FR-012's window is the module's own declared switching time and has not started. An
// instant CoreEngine::tick_switch_timeouts() can never reach, so the exemption needs no second
// flag and no second test — `now_us < switch_deadline_us` is true for every reading a uint64_t
// microsecond clock can hold. Not a reachable armed deadline either: arming computes
// `now_us + settle_ms * kUsPerMs` with settle_ms capped at LIMIT_switching_settle_ms_max (5000 ms),
// so reaching it would need a clock within 5 s of UINT64_MAX — ~585,000 years of monotonic
// microseconds (ARGUED from the arithmetic, not measured). The figure was "65 s" until review
// round 3 on PR #1085: that is uint16_t's own range in milliseconds, not the cap this sentence
// names. Conservative in the safe direction either way — a narrower margin, same conclusion.
constexpr uint64_t kSwitchDeadlineUnarmed = UINT64_MAX;

// --- Event flood fault (spec FR-026, research.md R-07 correction) --------------------------
// FR-026 says a node over "a configured budget" is faulted, and names neither a window nor a
// count. Ruled 2026-11-24 (docs/OPEN-QUESTIONS.md "RATIFIED — FR-026's flood fault is a run of 256
// 'more' answers"): the signal is a RUN, not a rate. A rate is the wrong measure — with FR-025's
// K = 1 and the FR-020 floor it measures the scheduler, not the node, and a budget at or below the
// rate the scheduler allows faults an honest node with budget + 1 queued events while one above it
// can never fire (the 2026-11-23 and 2026-11-24 entries record the collision and the measurement).
//
// N: a node is faulted on its N-th consecutive GET_EVENT answer that reports remaining_count > 0.
// remaining_count and event_pending are u8 on the wire (protocol-l3 §3.1/§3.3), so an honest module
// can announce at most UINT8_MAX queued events and a run of UINT8_MAX + 1 such answers cannot come
// from a finite queue alone; it needs events arriving as fast as they are served, which is a flood.
// Derived from the wire type, not chosen — CLAUDE.md rule 4's reading — and it is a HOST policy
// value with no wire meaning, so rule 1 does not reach it. If the protocol owner adds a module
// event-queue-depth limit to protocol/omgp-protocol.yaml, this becomes that limit + 1, generated.
constexpr uint16_t kEventRunFaultThreshold = static_cast<uint16_t>(UINT8_MAX) + 1u;

// The fault's HOLD: a faulted node is not drained for one full window of SIMULATED time, measured
// from NodeRecord::event_fault_start_us through the injected Clock only (CLAUDE.md rule 3), and
// derived from trunk §6's superframe period rather than restated in microseconds (rule 4). At its
// end the fault is cleared (LifecycleKind::NodeEventFaultCleared) and draining resumes on the
// node's next turn; a node that is still flooding earns a new fault after another N answers.
//
// The length is 2 x N superframes = 512 (docs/OPEN-QUESTIONS.md 2026-11-25, RATIFIED). The "2" is
// the FR-020 floor's drain spacing (one event drain per two superframes while non-event work is
// pending), so 2 x N is exactly the time the node took to EARN the fault: a node that keeps
// flooding spends about as long held as it spent being detected, about 50 % duty. The hold is only
// meaningful relative to its trigger; at the 8 superframes the retired rate window had it removed 8
// / 520 = 1.5 % of a flooder's share (red team round 9 [HIGH]).
constexpr uint32_t kEventFaultHoldSuperframes = 2u * static_cast<uint32_t>(kEventRunFaultThreshold);
constexpr uint64_t kEventFaultHoldUs =
    static_cast<uint64_t>(kEventFaultHoldSuperframes) * static_cast<uint64_t>(TRUNK_T_poll_us);

// protocol-l3 §3.1/§3.4: a GET_EVENT response is `u8 event_type, u8 remaining_count, u8[] detail`,
// so the longest detail an L3 payload can carry is what is left of LIMIT_max_l3_payload after
// that two-byte head. Derived from the symbol, never restated (rule 4) — the same shape
// core_engine.cpp's kDescChunkMax takes for READ_DESC. It sizes the engine-owned detail arena
// that LifecycleEvent::module_event_detail points into (see the LIFETIME block below).
constexpr uint8_t kMaxEventDetailBytes = static_cast<uint8_t>(LIMIT_max_l3_payload - 2);

// --- §Types (contracts/core-cpp.md) --------------------------------------------------------

// Result of the CoreEngine operations that can be refused at admission time. Errors by return
// value; Ok == 0. Separate vocabulary from omgp::link::Status and omgp::l3::Status — those are
// L2 and codec outcomes; this one is the host-core's own.
enum class CoreStatus : uint8_t {
    Ok = 0,
    NoFreeNodeId,    // research.md R-06 id pool exhausted for a newly-occupied slot
    QueueFull,       // a demand-item ring (R-07) had no room; the caller's operation was
                     // refused, nothing partially queued
    NotDiscovered,   // a parameter/channel operation named a node_id not yet Discovered
    RequestIdReused, // GetParam called with the parameter FIFO already at capacity (R-10)
    // A SetParam value the protocol cannot carry (above LIMIT_param_value_max, the YAML's own
    // `max` on SET_PARAM's u16 value). Refused at the API boundary with nothing queued: an item
    // queued with such a value could only fail where l3::encode_set_param refuses it, at issue
    // time, and the sole report channel there is FR-023's ParamSetFailed — a report about the
    // caller's own programming error, delivered superframes later. NOT in
    // contracts/core-cpp.md's CoreStatus block before 2026-10-07; added there in the same
    // change, with the reasoning in docs/OPEN-QUESTIONS.md (2026-10-07).
    InvalidValue,
    // A channel switch asked for while one is already outstanding for that node.
    // contracts/core-cpp.md §Engine requires select_channel() to refuse such a request —
    // "refused (CoreStatus, nothing changes) if a switch is already outstanding for this node ...
    // the second request is refused, not silently queued behind the first" — and the block above
    // had no status that says so: QueueFull is about a FIFO with no room (this ring may well be
    // empty), NotDiscovered is about the target (this one IS Discovered), and either would tell
    // the caller to retry for the wrong reason. APPENDED after every existing member, so no
    // enumerator's value moves. Added by T034 on the same precedent as InvalidValue above, and
    // recorded the same way in docs/OPEN-QUESTIONS.md (2026-12-20).
    SwitchOutstanding,
};

// --- §2 Discovery state (per module) -------------------------------------------------------

// Undiscovered: node id assigned (R-06), nothing read yet. Identifying: IDENTIFY in flight, or
// its result (MODEL_ID + CRC) known but not yet checked against the descriptor cache.
// ReadingDescriptor: cache miss; READ_DESC chunks (R-09) in flight, bytes_received < desc_len.
// Discovered: descriptor known (fresh read or cache hit); channel/parameter operations and
// status polling begin.
// DescriptorUnreadable (#161; protocol-l3 §4 "Read budget", #110 F8): the node spent its READ_DESC
// budget for this attach, or its desc_crc changed without a re-insertion. It is not read again
// until it is physically re-attached. APPENDED, so no existing enumerator's value moves.
// DescriptorRejected (#160; protocol-l3 §4 "Referential integrity", #110 F7(4)): the descriptor
// read at this attach was served whole and CRC-correct, but the referential-integrity pass
// (core/descriptor_admission.hpp) rejected it. Like DescriptorUnreadable it is a host-side
// condition, not a trunk §7 health state (ruling 2026-12-20, #1136), and it ends only at a physical
// re-attach. §4 says the host "rejects" the descriptor but names no node state: the NAME is this
// story's recommendation, recorded for a ruling in docs/OPEN-QUESTIONS.md (2026-12-21, #160), not
// a spec term. APPENDED.
// VersionMismatch (#1573; protocol-l3 §4.2, maintainer ruling 2026-12-29): the module's IDENTIFY
// answer carried a major other than PROTOCOL_MAJOR. Host-side like the two above, but NOT ended
// only by a re-attach: the module is asked IDENTIFY again every kVersionRecheckUs, and an answer
// with this host's major takes it on into discovery. The NAME is the agent's. APPENDED.
enum class DiscoveryState : uint8_t {
    Undiscovered,
    Identifying,
    ReadingDescriptor,
    Discovered,
    DescriptorUnreadable,
    DescriptorRejected,
    VersionMismatch,
};

struct DescriptorCacheEntry; // §5, below — NodeRecord holds a pointer to one

// --- trunk §7 ERR_BUSY budget (#157, #110 F1b) ------------------------------------------------
//
// TRUNK_busy_budget consecutive ERR_BUSY answers to ONE request count as one failed transaction,
// after which the host backs that node off exponentially (TRUNK_busy_backoff_base_ms doubling to
// TRUNK_busy_backoff_ceiling_ms) and reports it. Rulings 2026-12-21 (#157): "the same request" is
// the same opcode and payload to the same node, whatever its seq; any valid non-ERR_BUSY answer
// from the node resets every count and the interval, and leaves back-off.
struct BusyRequestCount {
    bool used;
    uint8_t opcode;
    uint8_t payload_len;
    uint16_t payload_crc; // CRC-16/CCITT-FALSE of the request payload (l3::descriptor_crc)
    uint8_t count;        // consecutive ERR_BUSY answers to this request since its last reset
};
// Distinct requests whose busy counts one node keeps at once. A capacity, not a protocol value: the
// requests this engine re-issues to one node are its status poll and slot map (backplane) or its
// IDENTIFY / READ_DESC / GET_EVENT / one parameter or channel operation (module). When all are in
// use the LOWEST count is replaced, so a request that keeps being refused keeps its count.
inline constexpr size_t kBusyRequestSlots = 4;
struct BusyState {
    BusyRequestCount requests[kBusyRequestSlots] = {};
    bool backoff = false;   // entered on a budget exhaustion; left on a valid non-busy answer
    bool exhausted = false; // a budget was exhausted since the last valid non-busy answer
    uint32_t interval_us = 0;
    uint64_t until_us = 0; // while backoff: no host-initiated request to this node before this
    // trunk §7 "Undecodable answers" (amended 2026-12-22, #1240): consecutive answers from this
    // node of which no L3 message can be read, with no readable answer between them. Reset by any
    // readable answer, ERR_BUSY included, and on reaching TRUNK_suspect_after_failures, which is
    // one failed transaction. Not by a timeout or a CRC failure: those are not answers.
    //
    // Also counts, in the same run, a message protocol-l3 §3.1 does not let the host read as an
    // answer (#1367; red team BLOCKING-02/03 on PR #1538): no answer was read out of either class,
    // and separate runs could be alternated for ever. §7 names both classes
    // since the ruling of 2026-12-27 (docs/OPEN-QUESTIONS.md, #1367). The name is kept
    // rather than churned across #1240's cases and comments.
    uint8_t undecodable_run = 0;
};
static_assert(TRUNK_suspect_after_failures > 0 && TRUNK_suspect_after_failures <= UINT8_MAX,
              "BusyState::undecodable_run is uint8_t and is compared with "
              "TRUNK_suspect_after_failures: past UINT8_MAX it would wrap and never reach it "
              "(trunk §7, #1240)");

// How often a module in VersionMismatch is asked IDENTIFY again (#1573). Not a protocol value of
// its own: trunk §7's back-off ceiling, the longest that section lets this host leave a node
// unasked.
constexpr uint64_t kVersionRecheckUs =
    static_cast<uint64_t>(TRUNK_busy_backoff_ceiling_ms) * kUsPerMs;

// --- §3 Node record (module) ---------------------------------------------------------------

// Fixed table, LIMIT_max_nodes entries, indexed by `node_id - ADDR_module_min` (R-05). The 16
// index positions no module address reaches are deliberate headroom, not a second bound to
// keep in step with the generated symbol.
struct NodeRecord {
    bool in_use = false;        // this index currently assigned to a slot (R-06)
    uint8_t backplane_addr = 0; // owning backplane's trunk address (0 = none)
    uint8_t slot = 0;           // slot index within that backplane's BP_SLOT_MAP
    DiscoveryState discovery = DiscoveryState::Undiscovered;
    // l3::ModelIdRec's three u16 fields, once known (protocol-l3 §4.1); part of the descriptor
    // cache key (§5, spec FR-008) — held as plain integers so core/ needs no l3/ include here.
    // Read from the descriptor's own MODEL_ID record once the blob is in hand, NOT from
    // IdentifyResp: protocol-l3 §3.1's IDENTIFY response carries `major, minor, module_type,
    // desc_len, desc_crc` and no MODEL_ID at all, so spec FR-008's "the IDENTIFY response's
    // MODEL_ID" names a field the wire does not have (recorded in docs/OPEN-QUESTIONS.md,
    // 2026-09-28, with the cache-key narrowing T021 implements).
    uint16_t model_vendor = 0, model_hw_rev = 0, model_fw_rev = 0;
    // The three IdentifyResp fields the cache lookup CAN be keyed on (spec FR-006: "learning
    // its module type, descriptor length and descriptor CRC"). §3's own table predates T020 and
    // lists only desc_crc; module_type and desc_len are added here because FR-006 requires them
    // to be learned and T021's lookup key is exactly this triple (see the note above).
    uint8_t module_type = 0;
    uint16_t desc_len = 0;
    uint16_t desc_crc = 0;                            // IdentifyResp::desc_crc, once known
    const DescriptorCacheEntry* descriptor = nullptr; // set once Discovered (hit or fresh read)
    // Whether the APPLICATION has ever been told of this node id, for the NodeDiscovered /
    // NodeRediscovered split (§7, contracts/core-cpp.md §Node-ID assignment): set when the §8a ring
    // ACCEPTS a presence event for it, so the first one the application receives is always
    // NodeDiscovered, even after an earlier one was refused and its module left (#1461).
    // Deliberately NOT cleared when the slot frees: it is a question about the id's whole history,
    // which is what makes a re-inserted module's second arrival a NodeRediscovered rather than a
    // second NodeDiscovered.
    bool ever_discovered = false;
    // #1461 (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
    // design choices", item 6): this module reached Discovered and the §8a ring REFUSED its
    // presence event. The event is re-offered every superframe until it lands, and the module's
    // health reports wait for it (CoreEngine::report_node_health()). Reset with the record: a
    // presence event delivered after its module left would announce a module that is not there.
    bool presence_owed = false;
    // #1355 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on the
    // f3-core backlog", item 12): which enrolment of this node id this record is. Advanced every
    // time the id is ASSIGNED to a slot, and kept across the record resets exactly as
    // ever_discovered is, because it too is a question about the id's history. A parameter
    // report carries the generation its operation was accepted for, so one that would name a
    // later enrolment of the same id is suppressed rather than mis-attributed. Never 0 once
    // assigned (0 is "never assigned"); wraps after 255 re-assignments, a bound stated in the
    // PR for #1355, not enforced.
    uint8_t enrol_generation = 0;
    // Liveness (R-03): independent of link::HealthTracker, which never sees module ids. The
    // thresholds are trunk §7's own, reused one layer up at module level.
    uint8_t consecutive_failures = 0; // status-poll / demand-item failures since last success
    uint64_t suspect_since_us = 0;    // set when consecutive_failures reaches
                                      // TRUNK_suspect_after_failures
    bool suspect_or_worse = false;    // true once SUSPECT; cleared by a valid answer
    bool offline = false;             // true once TRUNK_offline_after_suspect_ms elapses in
                                      // SUSPECT
    // #1066: what the APPLICATION has been told of the two latches above — set only when the §8a
    // ring ACCEPTED the NodeSuspect / NodeOffline, cleared only when it accepted the NodeRecovered
    // (CoreEngine::report_node_health()). A difference from the latches is a report still OWED
    // and is re-offered every superframe until the ring has room, so a transition the full ring
    // refused is neither latched as delivered nor lost (spec FR-022). Reset with the record, so a
    // departed module owes nothing (its NodeRemoved closes it, FR-010). NOT a data-model.md §3
    // field, for the same reason silence_unattributed below is not: §3 holds the liveness state,
    // and this records only how far its §8a delivery has got.
    bool reported_suspect = false;
    bool reported_offline = false;
    // One module-addressed transaction of this node's went UNANSWERED while its backplane's own
    // last own-behalf transaction (status poll, slot map or enrolment probe) had answered — a
    // silence whose party is not yet decided. It becomes this module's failure only when the
    // backplane answers for ITSELF again (trunk §8 leaves a working bridge no way to produce
    // nothing for its slot while producing answers for itself), and is dropped if the backplane's
    // own next transaction fails instead: the silence was then plausibly the trunk address's, which
    // is charged for it (BackplaneRecord::held_silences). NOT a data-model.md §3 field: §3 derives
    // module liveness from "failed or absent answers" without saying which party an absent one
    // belongs to, which is the question this flag defers (docs/OPEN-QUESTIONS.md 2026-12-20).
    bool silence_unattributed = false;
    // #1534: how many answers its backplane has given for this module under an id the host refused
    // (trunk §5, protocol-l3 §3), with none under its own id between, up to
    // TRUNK_suspect_after_failures. The BACKPLANE's fault, kept per module because its answers for
    // another module say nothing about this one's. NOT a health count: see answer_fault_reported.
    uint8_t refused_id_run = 0;
    // The superframe in which this node's last READ_DESC made NO progress — an ERROR answer
    // (trunk §8's mandated ERR_BUSY, above all), an undecodable one, an answer for an offset that
    // does not continue the reassembly, or a trunk-level timeout. Non-zero means "stalled", and 0
    // is therefore also "making progress": cleared by the first chunk that adds a byte and by any
    // return through IDENTIFY. Superframe numbering starts at 1, so 0 is never a real superframe.
    //
    // A stalled node loses its PLACE in issue_demand()'s schedule, not its retry: its chunk-ring
    // item is dropped and it is retried by retry_stalled_desc() instead, at most once per
    // superframe, in a pass that alternates with the IDENTIFY scan (neither pass ever empties, so
    // a fixed order between them starves one of them — see issue_discovery()).
    // Load-bearing, not a refinement. A failed chunk is RE-QUEUED for the same offset (READ_DESC
    // is idempotent, CLAUDE.md rule 2), so a node whose read is refused for ever — trunk §8's
    // MANDATED ERR_BUSY, which §10.5 leaves unbounded at L2 — keeps that ring permanently
    // non-empty; and since the ring is drained before the IDENTIFY scan while a busy superframe
    // admits only one demand item, it would take that item every superframe and no other node
    // would ever be identified (User Story 1 AS3: a slot whose module does not answer "does not
    // block the discovery of any other slot or backplane"). Dropping the item abandons nothing:
    // the node stays in ReadingDescriptor and is resumed at the bytes its cache entry already
    // holds. A stated divergence from R-07's ring order (docs/OPEN-QUESTIONS.md, 2026-09-28).
    uint32_t desc_stalled_superframe = 0;
    // protocol-l3 §4 "Read budget" (#161, #110 F8): READ_DESC requests this engine has begun for
    // this node since it was attached, against LIMIT_desc_read_attempt_budget. One per
    // begin_request(), so an L2 retry of the same seq (trunk §7, below begin_request()) is never
    // counted. Reset only with the record itself, i.e. on a physical attach or detach (R-06).
    uint16_t desc_requests = 0;
    // protocol-l3 §4: the desc_crc the first IDENTIFY answer of this attach carried. A later
    // IDENTIFY with a different one, and no re-insertion between, is a fault signal.
    bool attach_crc_known = false;
    uint16_t attach_crc = 0;
    // #1573 (protocol-l3 §4.2): while in VersionMismatch, when this module is next asked IDENTIFY,
    // and whether the §8a ring has ACCEPTED this attach's one NodeVersionMismatch. A refused
    // report is made again on the next such answer.
    uint64_t version_recheck_us = 0;
    bool version_mismatch_reported = false;
    BusyState busy{}; // trunk §7 ERR_BUSY budget for this module's node id (#157)
    // Channel-switch (spec User Story 3). `switch_outstanding`/`switch_channel` are set by
    // CoreEngine::select_channel() at ACCEPTANCE — spec FR-011 makes the outstanding request the
    // thing being tracked, and it is outstanding from the API call on. One per node, never a
    // table: at most one switch is outstanding per node (contracts/core-cpp.md's refusal contract,
    // CoreStatus::SwitchOutstanding above), so the record IS the pending state. Cleared by exactly
    // three things, each exactly once: a drained CHANNEL_SETTLED for `switch_channel` carrying
    // `switch_seq`, once the request is issued (T036, protocol-l3 §3.4's host rule, #1124), an
    // ERROR answer to the SELECT_CHANNEL itself (issue #1123,
    // ruling 2026-12-20 item 1: reported as LifecycleKind::ChannelSwitchRefused), and the deadline
    // elapsing (T035, FR-013).
    //
    // `switch_deadline_us` is NOT armed at acceptance. FR-012's timeout is the module's own
    // declared switching time (protocol-l3 §3.2, §4.1's SWITCHING record), which is the time the
    // MODULE asked for — so it starts when the module has the request, not when the application
    // made it. Until then the field holds kSwitchDeadlineUnarmed and
    // CoreEngine::drain_channel_switches() arms it from the superframe's own now_us at the instant
    // the request goes on the wire (CLAUDE.md rule 3: an injected reading, never a clock of this
    // engine's own). Arming it at the API call instead spent the module's window on the demand
    // ring: a module declaring settle_ms 0 (§3.2's "instant DSP module") had its switch reported
    // timed out and then DROPPED UNSENT, because the sweep in open_superframe() runs ahead of the
    // demand phase (review round 2 on PR #1085; pinned by `FR-012: settle_ms = 0 times out at the
    // next superframe — never 'never', and never before the module has been SENT the switch`).
    bool switch_outstanding = false;
    uint8_t switch_channel = 0;
    uint64_t switch_deadline_us = kSwitchDeadlineUnarmed;
    // Issue #1124 (ruling 2026-12-20, docs/OPEN-QUESTIONS.md item 2, option (b) of reading 2):
    // whether the outstanding switch's SELECT_CHANNEL has reached the wire, and the L3 `seq` it
    // carried when it did. protocol-l3 §3.4's CHANNEL_SETTLED echoes that `seq` as its second
    // detail byte, and CoreEngine::settle_matches() accepts a settle only when the switch is
    // issued AND both the channel and the `seq` byte match. Fixed storage in the record (rule 5).
    bool switch_issued = false;
    uint8_t switch_seq = 0;
    // #1431: this module's next switch gives way to the queued events OLDER than this, by
    // EventDrainItem::order. Set by CoreEngine::on_select_channel_answer() on a REFUSED switch, to
    // the order the next event will get, so it names exactly the events queued at that instant
    // (ruling 2026-12-27, "Maintainer rulings on five design choices", item 4). 0 means that the
    // last switch was not refused.
    // Cleared when that next switch is issued. A settled or timed-out switch leaves it 0. Per
    // enrolment: the record reset on a slot's release and assignment clears it (FR-010).
    uint64_t switch_yields_to_before = 0;
    // #1431: this module's last switch went on the wire after every switch with a lower
    // ChannelSwitchItem::order was accepted. 0 for none yet. It answers whether this module has
    // already gone past a switch that is still waiting.
    uint64_t switch_sent_before = 0;
    // #1535: CoreEngine::event_turn_ when this module's last switch went on the wire, 0 for none
    // yet. While the two are equal no event has been drained since, and this module's next switch
    // gives way to one, unless the last was refused, which has the rule above instead.
    uint64_t switch_sent_in_turn = 0;
    // #1571: the same for CoreEngine::other_work_turn_, the demand work that is neither an event
    // nor a switch. After a refusal too.
    uint64_t switch_sent_in_work_turn = 0;
    // Event-rate / flood defence (spec FR-025/FR-026, research.md R-07 correction):
    // FR-025's K = 1: the superframe in which this node's last GET_EVENT was ISSUED, 0 for
    // never. The same once-per-superframe-per-node marker desc_stalled_superframe above is,
    // and for the same reason — "per superframe turn" is a property of the plan's number, not
    // of a count or a clock reading (CLAUDE.md rule 3). Added by T029.
    uint32_t event_drained_superframe = 0;
    // FR-026: consecutive GET_EVENT answers from this node that reported remaining_count > 0
    // (reset by an answer that did not, by EVT_NONE, and on (re)entering Discovered). uint16_t
    // because kEventRunFaultThreshold is UINT8_MAX + 1.
    uint16_t event_more_run = 0;
    // The hold — the next two fields, not the run above — outlives this record: it belongs to the
    // slot (#1347, ruling R3; BackplaneRecord::event_hold_until_us), so a module assigned to a slot
    // whose hold is still running starts out faulted, whatever module it is.
    uint64_t event_fault_start_us = 0; // when event_faulted was set; the hold is measured from here
    bool event_faulted = false; // true from the N-th consecutive "more" answer until the hold ends
    // Whether this node already has an EventDrainItem queued, or a GET_EVENT outstanding for it.
    // NOT a data-model.md §3 field: added by T039 because FR-015's own trigger is a LEVEL — "any
    // node whose most recent status poll reported a nonzero event_pending count" — and a level
    // re-observed by every poll of that node's backplane would push one item per poll into §6's
    // ring until it refused, which is drop-NEWEST and would then refuse the re-enqueue of a node
    // that really does have a backlog. The alternative, scanning the ring for an existing item on
    // every enqueue decision, is LIMIT_max_nodes comparisons per candidate node per poll; this is
    // one bool. Set when an item is queued, cleared when that item leaves the ring (issued,
    // dropped) and when the GET_EVENT it became concludes — so the only thing it can over-report
    // is a drain that is genuinely still in flight.
    bool event_drain_pending = false;
    // Transaction cost / demotion (spec FR-027/FR-028, research.md R-11 correction):
    uint64_t last_measured_duration_us = 0; // 0 = never measured; seeded conservatively on use
    uint8_t consecutive_overrun_superframes = 0;
    // The superframe this node was last charged against its fair share in, 0 for never — the
    // same once-per-superframe-per-node marker event_drained_superframe and
    // desc_stalled_superframe above are. It bounds the GRANULARITY of the charge and nothing
    // more: the budget can admit two demand items in one superframe and both may belong to the
    // same node, and a counter advanced twice would reach the threshold in two superframes
    // while claiming three. It does NOT make the counter above a count of consecutive
    // SUPERFRAMES — a node is charged only when it completes a demand transaction, so a
    // superframe in which it has no demand item neither advances nor resets the counter or the
    // window below, and for a node both therefore count CHARGED TRANSACTIONS however far apart
    // they fall. A backplane's GET_STATUS recurs on alternate superframes, so its charges do
    // keep a cadence; the asymmetry and the artefact-level options are in
    // docs/OPEN-QUESTIONS.md 2026-10-08. Added by T028.
    uint32_t overrun_charged_superframe = 0;
    // The outcomes of this node's last eight charge events, newest in bit 0, 1 = over its fair
    // share. FR-028's demotion test counts the low kDemoteWindowCharges bits (core_engine.cpp),
    // as ruled 2026-12-22: N overruns within the last M, not N in a row. Advanced by every charge
    // and never reset by a clear, unlike the counter above — a history an honest answer could
    // wipe is one an oscillating target could evade (issue #1322). 0 = never over share, which is
    // also the right reading of "never charged". Specified in data-model.md §9; not in §3's
    // listing.
    uint8_t overrun_history = 0;
    bool demoted = false; // demand items drop to the back of their FIFO (R-07)
};

// §3: a node degrades to unreachable immediately when its backplane_addr's own
// link::HealthTracker state is SUSPECT/OFFLINE or the trunk is bus_fault() (R-03), independent
// of consecutive_failures — reported once as its own lifecycle event, not conflated with the
// backplane's own forwarded notice. event_faulted and demoted are independent flags: a
// flooding node is not necessarily an expensive one, and vice versa; each has its own
// lifecycle report (§7).

// --- §4 Backplane record -------------------------------------------------------------------

// Fixed table, ADDR_backplane_max - ADDR_backplane_min + 1 entries, indexed by
// `addr - ADDR_backplane_min` — mirrors link/'s own backplane addressing (trunk §5), kept
// separate from link::HealthTracker's own record: that one is L2's, this is discovery's.
struct BackplaneRecord {
    bool enrolled = false;  // link::Notice::ENROLLED seen for this address
    BusyState busy{};       // trunk §7 ERR_BUSY budget for this backplane's own address (#157)
    uint8_t slot_count = 0; // from the last BP_SLOT_MAP response (R-01)
    // slot -> module node id (0 = unassigned). Sized to LIMIT_bp_slot_map_max_slots, NOT to
    // slot_count, so a backplane cannot overrun this table by lying about its own slot_count
    // (bounds-checked on every write, by whichever code writes it — this header only fixes
    // the size).
    uint8_t node_id_by_slot[LIMIT_bp_slot_map_max_slots] = {};
    // One bit per slot: whether "this slot is occupied and no free node id could be assigned to
    // it" (R-06 exhaustion) has already been REPORTED as LifecycleKind::NodeIdPoolExhausted.
    // Makes that report EDGE-triggered — once per transition INTO the shortage for a given slot,
    // not once per BP_SLOT_MAP that re-observes it. A standing id shortage is re-observed by
    // every later sweep unchanged, and §8a's ring is drop-NEWEST: level-triggered reporting fills
    // it with repeats of one unchanged condition and then refuses the genuine NodeRemoved /
    // NodeDiscovered behind them. Cleared the moment the slot is assigned an id, reports
    // unoccupied, or falls outside slot_count, so a fresh transition is reported again.
    // Set only when the enqueue SUCCEEDED: the bit means "the application has been told", and a
    // rig with more unassignable slots than the ring holds has some notices refused on a sweep —
    // those are re-offered by the next sweep rather than lost for ever.
    // Sized to LIMIT_bp_slot_map_max_slots like node_id_by_slot above, never to a peer's
    // slot_count. NOT a data-model.md §4 field — added with LifecycleKind::NodeIdPoolExhausted,
    // which cannot be reported at a bounded rate without it (docs/OPEN-QUESTIONS.md 2026-09-28).
    uint8_t exhaustion_reported[(LIMIT_bp_slot_map_max_slots + 7) / 8] = {};
    // FR-026's event-flood hold for a slot that is VACANT: the instant it ends, 0 for none (an end
    // is never 0: it is a fault's start plus kEventFaultHoldUs). Ruling R3 (maintainer 2026-12-22,
    // docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core backlog", item 9; #1347) keys the
    // hold to (backplane, slot), and NodeRecord is keyed to the node id FR-010 recycles — so
    // reconcile_slot_map() moves a held module's hold HERE when its slot is released and back into
    // the slot's next NodeRecord when an id is assigned to it. A hold therefore lives in exactly
    // one of the two places, which is what makes its clear report once per episode by construction.
    // One entry per representable slot rather than a small shared table: a table needs an argument
    // that it cannot overflow, and this is a defence against the peer that would be filling it. It
    // costs 8 x 232 bytes a backplane. NOT a data-model.md §4 field.
    uint64_t event_hold_until_us[LIMIT_bp_slot_map_max_slots] = {};
    // Some entry above may be nonzero. Pure optimisation, as bridged_silence_outstanding below is:
    // it spares tick_event_fault_holds() the walk on a healthy rig. May read true with nothing
    // left (the slot was re-occupied) — that costs one idle walk, never a wrong report.
    bool event_hold_vacant = false;
    // Where this backplane's next event-attribution sweep step resumes: the module id to start
    // looking from, never a slot index. v1 carries no per-slot event attribution on the wire, so
    // a backplane's nonzero `event_pending` is resolved by asking the modules behind it
    // (docs/OPEN-QUESTIONS.md 2026-11-23) — and this field is what makes that ONE module per poll
    // that reports a count, in rotation, instead of every sibling at once. NOT a data-model.md §4
    // field, added for a measured reason: events are drained ahead of IDENTIFY and READ_DESC
    // (FR-020), so a sweep of every sibling per poll lets one backplane's standing count hold its
    // own slots' discovery indefinitely — 5 of 16 modules discovered in 400 superframes where a
    // backplane reporting no events gets all 16. Pinned by `SC-006/US1 AS3: a backplane's standing
    // event_pending does not delay the discovery of the modules behind it`, which fails without
    // it. The same shape desc_stalled_superframe takes for the descriptor ring (core_engine.cpp).
    uint8_t event_sweep_next_id = ADDR_module_min;
    // Transaction cost / demotion for this backplane's OWN status poll (spec FR-027/FR-028,
    // R-11 correction) — separate from any NodeRecord's own fields: a backplane's status poll
    // and its modules' demand traffic are measured and demoted independently, since a slow
    // module bus does not necessarily mean a slow backplane-level poll itself.
    uint64_t last_measured_duration_us = 0;
    // Whether this backplane's most recent OWN-BEHALF transaction answered — its status poll
    // (FR-002), its slot map or its enrolment probe (FR-003), i.e. every transaction to this trunk
    // address whose L3 node id is the address itself rather than one of its modules (trunk §5/§8).
    // Read together with NodeRecord::silence_unattributed to decide whose failure an unanswered
    // BRIDGED transaction was; false initially, so nothing is charged to a module behind a
    // backplane that has never answered anything. NOT a data-model.md §4 field — added with the
    // bracketing rule complete_request() states.
    bool own_transaction_answered = false;
    // At least one module behind this backplane holds a silence_unattributed flag, so this
    // backplane's next own-behalf outcome has that silence to settle. Pure optimisation: it keeps
    // the settle path O(1) on the polls of a healthy rig instead of walking the module table on
    // every poll. May read true with nothing left to settle (a flag cleared by a module's own
    // answer, or by its record being reset) — that costs one idle walk, never a wrong charge.
    bool bridged_silence_outstanding = false;
    // How many silences of its modules' are held for that outcome and have been charged to nobody
    // yet (#1351), up to the TRUNK_suspect_after_failures that would declare SUSPECT. Charged to
    // this trunk address if that outcome is a failure, forgotten at any valid response from it
    // (trunk §7). NOT a data-model.md §4 field — with the two flags above, the state of the
    // bracketing rule, whose result §3's consecutive_failures and link::HealthTracker hold.
    uint8_t held_silences = 0;
    // trunk §6 GET_STATUS/BP_SLOT_MAP alternation, PER BACKPLANE (#1127): whether this backplane
    // has had a status poll yet, and whether its last one was BP_SLOT_MAP. Its first poll takes
    // the superframe's parity; every later one is the other opcode. NOT a data-model.md §4 field —
    // added because under trunk §6's round-robin a backplane's turns can all fall on superframes
    // of one parity, and the superframe-parity rule it replaces then never sends it BP_SLOT_MAP.
    bool polled_before = false;
    bool last_poll_slot_map = false;
    // #1534 (maintainer ruling 2026-12-29): how many answers to its own GET_STATUS, and to its own
    // BP_SLOT_MAP, the host could not use, with no usable one to that request between; each up to
    // TRUNK_suspect_after_failures. Two counts, because a good answer to one request does not
    // supply what the other asked for. Neither is a health count (trunk §7).
    uint8_t status_fault_run = 0;
    uint8_t slot_map_fault_run = 0;
    // The application has been told of these, or of a module's refused_id_run, by
    // BackplaneAnswerFault, and not yet that it is over (CoreEngine::note_answer_fault()).
    // mutant-ok(equivalent, cxx_init_const): a bool reads 42's low bit, 0 (assumed).
    bool answer_fault_reported = false;
    uint8_t consecutive_overrun_superframes = 0;
    // This backplane's own demotion window, exactly as NodeRecord::overrun_history: one bit per
    // charged GET_STATUS, so one per alternate superframe (trunk §6) while it answers.
    uint8_t overrun_history = 0;
    bool demoted = false; // demotes only this backplane's MODULES' demand-item priority
                          // (R-07); the backplane's own status poll (FR-002) and the
                          // enrolment probe (FR-003) are never affected — see FR-028
};

// --- §5 Descriptor cache -------------------------------------------------------------------

// Keyed by (model_vendor, model_hw_rev, model_fw_rev, desc_crc) — the full l3::ModelIdRec
// triple plus the descriptor CRC (spec FR-008). The table is fixed-capacity (32 entries,
// R-12); a full one refuses new entries and every subsequent unique descriptor is read fresh
// rather than cached — graceful degradation, not a crash.
struct DescriptorCacheEntry {
    bool in_use = false;
    // The node id of the ONE module whose READ_DESC answers fill this entry; 0, which is no
    // module's id (trunk §5), for none. Maintainer ruling 2026-12-26 (docs/OPEN-QUESTIONS.md
    // "Maintainer rulings on eight open design choices", item 2; #1362): one module fills an entry
    // at a time, and every other node whose key matches waits and contributes no chunk. Set where
    // the entry is claimed for a read (CoreEngine::on_identify()), cleared when that read completes
    // or the entry is freed.
    // A RECORD of who claimed, not a comparison: the key is the module's own claim (docs/
    // THREAT-MODEL.md §3), so any number of nodes can match it, and one node id matches this.
    uint8_t filler_node = 0;
    uint16_t model_vendor = 0, model_hw_rev = 0, model_fw_rev = 0, desc_crc = 0;
    // The other two thirds of the lookup key T021 can actually form from an IdentifyResp
    // (see NodeRecord's note above): §5's own key is the MODEL_ID triple plus the CRC, and
    // the triple is only knowable after the blob has been read.
    uint8_t module_type = 0;
    // false while this entry is being FILLED by a chunked READ_DESC (R-09): claimed, keyed,
    // `len` set from IdentifyResp::desc_len, `received` climbing towards it. A lookup only ever
    // hits a complete entry; an incomplete one is filler_node's reassembly buffer, which is why
    // core/ needs no separate per-node staging area (128 x LIMIT_max_descriptor_bytes of it).
    bool complete = false;
    uint16_t received = 0;                      // bytes reassembled so far; <= len
    uint16_t len = 0;                           // <= LIMIT_max_descriptor_bytes
    uint8_t blob[LIMIT_max_descriptor_bytes]{}; // raw TLV bytes (protocol-l3 §4), read back
                                                // with an l3::RecordCursor over it
    // Nodes currently pointing at this entry: incremented when a NodeRecord::descriptor is set
    // to this entry (a fresh read's own completion, or a cache hit), decremented when that
    // NodeRecord's slot is freed (reconcile_slot_map, R-06). An entry is never reclaimed while any
    // node still points at it — but refcount == 0 is NOT by itself "nobody points at it": a node
    // whose read is still in flight points at this entry by KEY and holds no count, because the
    // count is taken where a NodeRecord::descriptor is set and only a complete entry gets that far.
    // CoreEngine::claim_descriptor() therefore checks both, and prefers a never-used entry to
    // either.
    uint32_t refcount = 0;
};

// --- §8 Parameter request result (R-10) ----------------------------------------------------
// Declared ahead of §6 because ParamOpItem carries a ParamRequestId.

// Opaque; scoped to outstanding requests only and reused once its result has been delivered, or
// once that delivery has been refused by the full §8a ring (amended by maintainer ruling
// 2026-12-20, docs/OPEN-QUESTIONS.md "Maintainer rulings on seven pending entries" item 3; a
// refused delivery loses the result, so the id is released rather than held for ever) — NOT a
// monotonically increasing global counter, which is why it stays a uint8_t sized against the
// parameter FIFO's own fixed capacity rather than an unbounded value (R-10).
using ParamRequestId = uint8_t;

struct ParamResult {
    bool ok = false;
    uint16_t value = 0; // meaningful only if ok
    uint8_t reason = 0; // meaningful only if !ok: a protocol-l3 §3.1 error code, or a
                        // link/transaction-level failure (contracts/core-cpp.md)
};

// The `reason` a ParamResult, and the `failed_reason` a LifecycleKind::ParamSetFailed (§7),
// carries for a failure that has NO protocol-l3 §3.1 error code of its own. Two kinds of
// failure reach it: the transaction never answered at all (link::Master spent trunk §7's
// retries and gave up), and the answer could not be read as an answer to the request that was
// sent — undecodable, an unexpected opcode, an ERROR whose code this protocol version does not
// allocate, or a GET_PARAM response echoing a parameter or scope nobody asked about (CLAUDE.md
// rule 7: such an answer is refused, never followed).
//
// WHY 0x00, and what is and is not established about it (CLAUDE.md rule 11).
// data-model.md §8 says `reason` carries "a protocol-l3 §3.1 error code, or a
// link/transaction-level failure" and defers the second encoding to contracts/core-cpp.md,
// which never defines it; this constant is therefore T030's own choice, recorded with its
// alternatives in docs/OPEN-QUESTIONS.md (2026-11-24) for ruling. 0x00 is the value
// `protocol/omgp-protocol.yaml`'s `error_codes` block leaves unallocated, which is what makes
// it distinguishable from every code a module can report — PROVED BY CONSTRUCTION, twice over:
// the static_assert below fails the build if a future YAML allocates it, and
// l3::decode_error_resp refuses any code outside the generated ERROR_CODES table, so no
// decoded ERROR can ever carry this value up to the application.
constexpr uint8_t kParamFailureNoErrorCode = 0x00;

// Whether `code` is one of the protocol's own error codes, read from the generated table rather
// than from a restated list (CLAUDE.md rule 1). constexpr so the assert below is a build-time
// fact and not a run-time check nobody runs.
constexpr bool is_l3_error_code(uint8_t code) {
    for (size_t i = 0; i < sizeof ERROR_CODES / sizeof ERROR_CODES[0]; ++i) {
        if (ERROR_CODES[i] == code) {
            return true;
        }
    }
    return false;
}
static_assert(!is_l3_error_code(kParamFailureNoErrorCode),
              "kParamFailureNoErrorCode must stay unallocated in the YAML's error_codes block: "
              "a transaction-level failure that equals a module's own error code would make the "
              "two indistinguishable to the application (data-model.md §8, spec FR-023)");

// --- §6 Demand items (R-07) ----------------------------------------------------------------
// Three fixed-capacity rings (LIMIT_max_nodes entries each), drained in this fixed order every
// superframe after the status polls and the enrolment probe (spec FR-020, R-07).

// GET_EVENT to node_id; re-queued while the node still reports events pending, capped at one
// drain per its own superframe turn (spec FR-025, R-07 correction).
struct EventDrainItem {
    uint8_t node_id = 0;
    // #1431: when this event was queued, counted in events queued by this engine. An item that is
    // rotated keeps it. 64 bits, so that it never wraps: a refusal's mark may be read much later.
    uint64_t order = 0;
};

// SELECT_CHANNEL to node_id (spec FR-011, protocol-l3 §3.1/§3.2), queued by
// CoreEngine::select_channel() and issued as a demand item. An item leaves the ring only by being
// issued or by being dropped — because its node went away under it, or because the switch it
// belongs to is no longer outstanding.
//
// THIS RING NEVER HOLDS TWO ITEMS FOR THE SAME NODE, and that is true BY CONSTRUCTION rather than
// by the refusal alone: select_channel() is the only writer, and it forgets any item still queued
// for that node before pushing (CoreEngine::forget_queued_switch()). The refusal
// (CoreStatus::SwitchOutstanding) is not sufficient on its own — a switch can stop being
// outstanding while its request is still queued (its node released and re-enrolled; before #1124
// also a CHANNEL_SETTLED drained before its demand slot came round, which settle_matches() now
// refuses for an unissued switch), and the next request for that
// node is then accepted while the stale item is still in the ring. Left there, the drain would
// peek the STALE item, find the record outstanding for the NEW request and put a SUPERSEDED
// channel on the wire — the module moved to a channel nobody asked for, while the live request is
// answered by a settle that then fails settle_matches() (review round 2 on PR #1085; pinned by
// `AS3/FR-011: a request whose switch was cleared while it waited cannot put a SUPERSEDED channel
// on the wire`).
//
// A FOURTH demand ring, where data-model.md §6 and research.md R-07 name three. The alternative
// considered was no ring at all, scanning NodeRecord::switch_outstanding in issue_demand() the way
// the IDENTIFY scan and the stalled-chunk retry are scanned (core_engine.cpp) — rejected because
// those two passes have a rotating cursor precisely because they can have work for ever, whereas a
// channel switch is a bounded, application-initiated request that FIFO order serves exactly: a
// scan would need either a fourth cursor or an extra NodeRecord flag to tell a switch that has been
// issued from one that has not, which is the state a ring already carries. contracts/core-cpp.md
// §Engine's own wording for select_channel() is "accepted immediately (queued as a demand item)",
// which this satisfies literally. Recorded as a divergence from §6/R-07's count, for ruling, in
// docs/OPEN-QUESTIONS.md (2026-12-20).
struct ChannelSwitchItem {
    uint8_t node_id = 0;
    // The ABSOLUTE channel index asked for (CLAUDE.md rule 2: never a delta, never "the next
    // one"), carried so the request encodes from the item rather than being recomputed from state
    // that may have moved while it waited.
    uint8_t channel = 0;
    // #1431: when this switch was accepted, counted in switches accepted by this engine. 64 bits,
    // so that it never wraps.
    uint64_t order = 0;
};

// Next READ_DESC chunk for node_id, starting at offset (R-09).
struct DescChunkItem {
    uint8_t node_id = 0;
    uint16_t offset = 0;
};

struct ParamOpItem {
    uint8_t node_id = 0;
    enum class Kind : uint8_t { Set, Get };
    Kind kind = Kind::Set;
    uint8_t param_id = 0, scope = 0;
    uint16_t value = 0;            // Set only
    ParamRequestId request_id = 0; // Get only (R-10); a Set carries none — fire-and-forget
                                   // except for its own failure report (spec FR-023)
    // RING BOOKKEEPING, not part of the operation: set when CoreEngine has given this operation
    // up (its node left the rig, FR-010) but the §8a ring its report belongs on had no room for
    // it. The item then stays in the ring for its report alone, and a retired item is never
    // issued however the rig changes around it — which matters because FR-010 returns a departed
    // module's node id to the pool at once, so a module plugged into another slot can be handed
    // the very id this item names and would otherwise be sent a SET_PARAM nobody asked it for.
    // No spare byte is spent: the struct's seven bytes already pad to eight.
    //
    // NOT in data-model.md §6's struct listing, which agents do not edit (the same gap
    // LifecycleEvent::slot already stands in for §7). Recorded for ruling in
    // docs/OPEN-QUESTIONS.md (2026-12-19).
    bool retired = false;
    // #1355/#1470: the target's NodeRecord::enrol_generation when the operation was accepted.
    // Read at issue for both kinds (drain_params() refuses an item whose id now has another one),
    // and again at delivery for a Set's failure report, which names a node where a Get's does not.
    uint8_t enrol_generation = 0;
};

// --- §7 Lifecycle event --------------------------------------------------------------------
// One discriminated struct, not a class hierarchy — matching link::Notice + addr one layer
// down (spec FR-016/FR-017/FR-022/FR-026/FR-028; callback R-04).

enum class LifecycleKind : uint8_t {
    // Presence: NodeRemoved fires on BP_SLOT_MAP occupancy loss; NodeDiscovered and
    // NodeRediscovered fire on reaching DiscoveryState::Discovered (spec US5 AS1: "fully
    // identified and described", not merely present).
    NodeDiscovered,
    NodeRemoved,
    NodeRediscovered,
    // Module liveness, derived (R-03).
    NodeSuspect,
    NodeOffline,
    NodeRecovered,
    // Forwarded link::Notice (R-03).
    BackplaneSuspect,
    BackplaneOffline,
    BackplaneRecovered,
    // Forwarded link::Notice, bus-level (node_id = 0).
    BusFault,
    BusRecovered,
    // Spec User Story 3.
    ChannelSettled,
    ChannelSwitchTimedOut,
    // A drained l3::GetEventResp.
    ModuleEvent,
    // Spec FR-023 (Set only; a Get failure is a ParamResult, R-10).
    ParamSetFailed,
    // Spec FR-026: a node's event-delivery rate exceeded budget / recovered
    // (research.md R-07 correction). The clear is reported once per fault EPISODE, naming the node
    // id the held slot has when the hold ends — after a slot flap that may not be the id the fault
    // named (#1347, ruling R3). If the slot is empty at that instant no node id names it, so
    // `node_id` carries the BACKPLANE address and `slot` the slot, as for NodeIdPoolExhausted.
    NodeEventFault,
    NodeEventFaultCleared,
    // Spec FR-028: a node's, or a backplane's own modules', demand-traffic priority reduced /
    // restored (research.md R-11 correction) — never the backplane's own status poll or the
    // enrolment probe, which demotion never touches.
    Demoted,
    DemotionCleared,
    // research.md R-06 pool exhaustion: a slot reported occupied that no free node id in
    // ADDR_module_min..ADDR_module_max could be assigned to. contracts/core-cpp.md and
    // tasks.md T018 both say `CoreStatus::NoFreeNodeId` is "enqueued onto pending_lifecycle_",
    // but data-model.md §7's LifecycleKind list (and therefore LifecycleEvent) has no member
    // that can carry a CoreStatus — so the outcome had no representable shape. APPENDED here,
    // after every existing member, so no enumerator's value moves. `node_id` carries the
    // BACKPLANE address and `slot` the slot that went unassigned: the slot has no node id, which
    // is the whole finding. Recorded in docs/OPEN-QUESTIONS.md (2026-09-28).
    NodeIdPoolExhausted,
    // Spec User Story 3 / protocol-l3 §3.2, §3.1: the module answered a node's SELECT_CHANNEL with
    // an ERROR — it refused the channel, or trunk §8's backplane answered ERR_BUSY on its behalf.
    // The switch is cleared and reported AT ONCE, never left for FR-013's deadline to name a
    // timeout (docs/OPEN-QUESTIONS.md 2026-12-20 "Maintainer rulings on seven pending entries",
    // item 1, option (c); data-model.md §7 amended under that ruling). `node_id` names the module,
    // `refused_channel` the channel asked for and `refused_error` the ERROR's own code. APPENDED
    // after every existing member, as NodeIdPoolExhausted was, so no enumerator's value moves.
    ChannelSwitchRefused,
    // #161 (protocol-l3 §4 "Read budget", §3.1 READ_DESC response rule; #110 F8): a node entered
    // DiscoveryState::DescriptorUnreadable, reported once per entry. Unreadable: its READ_DESC
    // budget (LIMIT_desc_read_attempt_budget) ran out. Changed: an IDENTIFY answered a desc_crc
    // different from the one recorded at this attach, with no re-insertion between ("itself a
    // fault signal, not a cue to re-read"). Host-side faults in the 2026-12-20 sense (#1136):
    // conditions host-core keeps and reports, not link-layer health states. APPENDED.
    NodeDescriptorUnreadable,
    NodeDescriptorChanged,
    // trunk §7 (#157, #110 F1b): a node's ERR_BUSY budget for one request was exhausted and the
    // host backed it off / the node gave a valid non-busy answer and the back-off ended. Each is
    // reported once per episode. `node_id` is the module id or the backplane's trunk address.
    // APPENDED, so no enumerator's value moves.
    NodeBusyBackoff,
    NodeBusyBackoffCleared,
    // #160 (protocol-l3 §4 "Referential integrity", #110 F7(4)): a node entered
    // DiscoveryState::DescriptorRejected, reported once per attach. LifecycleEvent::rejected_status
    // names which reference dangled. A host-side fault in the 2026-12-20 sense (#1136). APPENDED.
    NodeDescriptorRejected,
    // #1573 (protocol-l3 §4.2, maintainer ruling 2026-12-29): a node entered
    // DiscoveryState::VersionMismatch, reported once per attach. LifecycleEvent::identified_major
    // is the major it answered. A host-side fault in the 2026-12-20 sense (#1136). APPENDED.
    NodeVersionMismatch,
    // #1534 (maintainer ruling 2026-12-29): TRUNK_suspect_after_failures answers in a row from an
    // enrolled backplane that the host could not use, though the backplane may count as working:
    // its own GET_STATUS / BP_SLOT_MAP answers could not be read, or it answered under an id the
    // host refuses. / Usable answers came again. Once each per episode; `node_id` is its trunk
    // address. No health state changes with either. APPENDED.
    BackplaneAnswerFault,
    BackplaneAnswerFaultCleared,
};

// --- §8a's reserve (#1348; maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer
// rulings on the f3-core backlog", item 15) -------------------------------------------------
// One ring carries every lifecycle kind, and a chatty module's events could fill it before the
// notice that a module has gone away. The ring's last kLifecycleReserveSlots slots are therefore
// refused to every kind for which this returns false (CoreEngine::lifecycle_admissible()).
//
// Reserved: presence (spec FR-017), health and bus state (FR-022, research.md R-03), and the event
// fault with its clearing. The fault is a judgement: FR-026 calls it separate from FR-022's health
// transitions, but a flood must not suppress the report that it is a flood (#1348 names it among
// the notices crowded out).
//
// No default label, so under -Wall -Werror a kind appended without being classified here does not
// compile. The return after the switch is reached only by a value that names no enumerator.
constexpr bool reserved_lifecycle_kind(LifecycleKind kind) {
    switch (kind) {
    case LifecycleKind::NodeDiscovered:
    case LifecycleKind::NodeRemoved:
    case LifecycleKind::NodeRediscovered:
    case LifecycleKind::NodeSuspect:
    case LifecycleKind::NodeOffline:
    case LifecycleKind::NodeRecovered:
    case LifecycleKind::BackplaneSuspect:
    case LifecycleKind::BackplaneOffline:
    case LifecycleKind::BackplaneRecovered:
    case LifecycleKind::BusFault:
    case LifecycleKind::BusRecovered:
    case LifecycleKind::NodeEventFault:
    case LifecycleKind::NodeEventFaultCleared:
        return true;
    case LifecycleKind::ChannelSettled:
    case LifecycleKind::ChannelSwitchTimedOut:
    case LifecycleKind::ModuleEvent:
    case LifecycleKind::ParamSetFailed:
    case LifecycleKind::Demoted:
    case LifecycleKind::DemotionCleared:
    case LifecycleKind::NodeIdPoolExhausted:
    case LifecycleKind::ChannelSwitchRefused:
    case LifecycleKind::NodeDescriptorUnreadable:
    case LifecycleKind::NodeDescriptorChanged:
    case LifecycleKind::NodeBusyBackoff:
    case LifecycleKind::NodeBusyBackoffCleared:
    case LifecycleKind::NodeDescriptorRejected:
    case LifecycleKind::NodeVersionMismatch:
    case LifecycleKind::BackplaneAnswerFault:
    case LifecycleKind::BackplaneAnswerFaultCleared:
        return false;
    }
    return false;
}

// How many slots that is. Host-core delivery policy with no wire meaning, so it is not a YAML limit
// (CLAUDE.md rule 1), and it is a fraction of LIMIT_max_nodes so it tracks the ring it divides.
//
// A sixteenth (8 of 128) rather than the eighth #1348 suggested: R-06's exhaustion notices are not
// reserved, one sweep could owe LIMIT_bp_slot_map_max_slots less the 112-id pool = 120 of them, and
// 8 is the deepest reserve that left room for them all. Since #1558 (one backplane is given at most
// 16 ids) one sweep can owe 216, so no reserve leaves room; the ones refused are offered again by
// the next sweep (BackplaneRecord::exhaustion_reported). The value was ratified on 2026-12-27;
// docs/OPEN-QUESTIONS.md 2026-12-26 (#1348) records that, and what no depth can buy: a burst of
// reserved notices still overflows the ring.
constexpr size_t kLifecycleReserveSlots =
    static_cast<size_t>(LIMIT_max_nodes) / 16u; // literal-ok: a fraction, not a protocol value
static_assert(kLifecycleReserveSlots > 0,
              "an empty reserve lets module events fill the lifecycle ring (data-model.md §8a)");
static_assert(kLifecycleReserveSlots < static_cast<size_t>(LIMIT_max_nodes),
              "a reserve as deep as the ring would refuse every module event (spec FR-016)");

// LIFETIME of module_event_detail (ASSUMED here, not established by this header — this file
// declares the shape data-model.md §7 fixes and owns no bytes). The field is a NON-OWNING view,
// the same shape as l3::Bytes (l3/l3_types.hpp:47), which is what l3::GetEventResp::detail is:
// a view into the transaction's receive buffer. §8a queues LifecycleEvent and delivers it only
// from drain_callbacks(), arbitrarily later (FR-021) — so an event enqueued with the decoder's
// view still in this field would be drained after that buffer had been reused. The contract
// whoever enqueues (CoreEngine, T015) must therefore meet is:
//   * on enqueue, module_event_detail must already point into storage the ENGINE owns and keeps
//     valid until drain_callbacks() has delivered this event — never into the receive buffer the
//     l3 decoder handed back;
//   * on delivery, the pointer is valid for the duration of the on_lifecycle call only; a
//     callback that needs the bytes afterwards copies them.
// Where that engine-owned storage lives is not settled by §7 or §8a and is not decided here —
// docs/OPEN-QUESTIONS.md, 2026-09-27 entry, recommends an owned detail arena alongside the §8a
// rings, for ruling with T015 (#684). T039 implemented that recommendation: CoreEngine owns the
// arena (core/core_engine.hpp's event_detail_) and copies the decoder's bytes into it before the
// enqueue, with the "no live pending event's bytes are overwritten" argument stated there and
// exercised by `FR-016: detail is delivered verbatim and survives to drain_callbacks()`. It
// remains a precondition on every OTHER enqueuer rather than a property this header establishes:
// the field is still a raw non-owning pointer and nothing here can make the compiler check it.
struct LifecycleEvent {
    LifecycleKind kind = LifecycleKind::NodeDiscovered;
    uint8_t node_id = 0; // module or backplane trunk address; 0 for BusFault/BusRecovered
    // Payload, meaningful only for the matching kind:
    uint8_t module_event_type = 0, module_event_remaining = 0; // ModuleEvent
    // Non-owning view; see the LIFETIME block above this struct.
    const uint8_t* module_event_detail = nullptr;
    uint8_t module_event_detail_len = 0;
    uint8_t failed_param_id = 0, failed_reason = 0; // ParamSetFailed
    // ParamSetFailed: the scope the failed Set was issued (or queued) for, the wire width of
    // protocol-l3 §3.1 SET_PARAM's `scope` (0xFF = module, else a channel index; 0 is a valid
    // channel, so there is no sentinel and both report sites always write it). Meaningless for
    // every other kind. data-model.md §7 lists it (#996/#1354; maintainer ruling 2026-12-22,
    // docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core backlog", item 10).
    uint8_t failed_scope = 0;
    // ParamSetFailed: the enrolment generation of node_id the failed Set was accepted for
    // (#1355). drain_callbacks() suppresses and counts the report if node_id is held by a
    // different enrolment by then. Meaningless for every other kind.
    uint8_t failed_generation = 0;
    // The slot within node_id's backplane, for the two presence outcomes that are about a SLOT
    // rather than only about an id: NodeRemoved (which slot emptied) and NodeIdPoolExhausted
    // (which slot got no id at all, and so has no id to name it by). Also NodeEventFaultCleared
    // when node_id is a backplane address (the hold ended on an empty slot). Meaningless for every
    // other kind. Not a data-model.md §7 field — added with NodeIdPoolExhausted, which cannot
    // be reported at all without it (see the enumerator's own note).
    uint8_t slot = 0;
    // ChannelSwitchRefused: the channel the refused SELECT_CHANNEL asked for, and the protocol-l3
    // §3.1 error code its ERROR answer carried (e.g. ERR_UNKNOWN_TARGET, or trunk §8's bridged
    // ERR_BUSY). Meaningless for every other kind. Not data-model.md §7 struct fields — added with
    // ChannelSwitchRefused, which the 2026-12-20 ruling makes "carry the error code", in the same
    // way `slot` was added with NodeIdPoolExhausted.
    uint8_t refused_channel = 0;
    uint8_t refused_error = 0;
    // Demoted/DemotionCleared: node_id names a module, or (this true) a backplane whose MODULES
    // were demoted.
    bool demoted_is_backplane = false;
    // NodeDescriptorRejected: the referential-integrity pass's verdict (never Ok on that kind).
    // Meaningless for every other kind. data-model.md §7 lists it (#160, 2026-12-21); it was
    // added with NodeDescriptorRejected, as `slot` and `refused_error` were added with theirs.
    AdmissionStatus rejected_status = AdmissionStatus::Ok;
    // NodeDescriptorRejected with rejected_status == FailsValidation ONLY (#1331): the streaming
    // validator's own l3::DescriptorReport — its status, the offending record type and that
    // record's byte offset in the blob (protocol-l3 §4.1; data-model.md §7) — so a module that
    // never appears can be diagnosed from the callback alone. Every other kind and every other
    // verdict carries the "no detail" values below. Two shapes come straight from
    // l3_descriptor.cpp and are reported as they are, not reinterpreted: for MissingRequired the
    // type is the required record that is ABSENT and the offset is the blob length; for
    // BlobTooLarge both are 0.
    l3::Status rejected_l3_status = l3::Status::Ok;
    uint8_t rejected_record_type = 0;
    uint16_t rejected_offset = 0;
    // NodeVersionMismatch: the major the module's IDENTIFY answer carried, so the application can
    // tell a module that needs a newer host from one that is older than it. Meaningless for every
    // other kind.
    uint8_t identified_major = 0;
};

// --- §8a Pending-delivery element ----------------------------------------------------------

// One queued on_param_result call (spec FR-021, R-04 correction): run_superframe() enqueues,
// only CoreEngine::drain_callbacks() dequeues and calls back.
struct ParamResultDelivery {
    ParamRequestId id = 0;
    ParamResult result;
};

// --- Ring<T, N> ----------------------------------------------------------------------------

// Fixed-capacity FIFO over exactly N inline T slots: no pointer, no allocator, no growth, and
// nothing to construct after init (CLAUDE.md rule 5). It is the container behind both the
// three demand rings (§6, R-07) and the two pending-delivery rings (§8a, R-04 correction).
//
// The contract it serves is drop-newest (§8a): push() onto a full ring refuses the NEWEST item
// and leaves every queued item untouched, rather than evicting an older — and possibly more
// urgent — notice or silently reordering the queue. COUNTING such a refusal
// (CoreEngine::dropped_deliveries_) belongs to CoreEngine, not here: this container reports the
// refusal to its caller and keeps no statistics of its own.
//
// Behaviour is exercised by tests/unit/test_core_types.cpp, which is also core/'s mutation
// oracle (T011, ruling 2026-09-27 on issue #682): FIFO order, drop-newest on a full ring, pop on
// empty, the size/empty/full/capacity accessors, wraparound, and — at run time, via
// HEAP_FREE_SCOPE (tests/support/heap_guard.hpp) — that no operation reaches the allocator.
// Only `capacity()` and the nonzero-N precondition below are compile-time facts. T014's
// tests/unit/test_core_callback_queue.cpp exercises CoreEngine::drain_callbacks() and
// dropped_deliveries_ on top of this container, not the container itself.
template <typename T, size_t N> class Ring {
  public:
    static_assert(N > 0, "Ring capacity must be nonzero: a zero-length ring can never accept "
                         "an item and its modular index is undefined");

    // Appends `item` at the back. Returns false and changes nothing when already full.
    bool push(const T& item) {
        if (count_ == N) {
            return false;
        }
        storage_[(head_ + count_) % N] = item;
        ++count_;
        return true;
    }

    // Removes the front (oldest) item into `out`. Returns false and leaves `out` untouched
    // when empty.
    bool pop(T& out) {
        if (count_ == 0) {
            return false;
        }
        out = storage_[head_];
        head_ = (head_ + 1) % N;
        --count_;
        return true;
    }

    // The i-th item from the front, in insertion order; i < size(). Read-only and index-safe
    // by its own bound: an out-of-range index returns the front rather than reading past the
    // buffer, because its callers inspect the head of a ring they are mid-pass over
    // (CoreEngine::rotate_past_deferred(), drain_events() and drain_params()) and must not be
    // able to turn a counting slip into an out-of-bounds read. Added by T029; no mutation, so
    // it cannot reorder a FIFO.
    const T& at(size_t i) const {
        return storage_[(head_ + (i < count_ ? i : 0)) % N];
    }

    // Moves the i-th item from the front to place `to`, at the front unless given; every other item
    // keeps its order. No-op when i is `to` or nearer the front, or out of range. The items it
    // passes are shifted one place rather than sent to the back one by one, because the latter
    // reorders them against any left behind (#1352).
    void bring_to_front(size_t i, size_t to = 0) {
        // mutant-ok(equivalent, cxx_lt_to_le): i == to would write the item back where it is.
        if (i >= count_ || i < to) {
            return;
        }
        const T item = storage_[(head_ + i) % N];
        for (; i > to; --i) {
            storage_[(head_ + i) % N] = storage_[(head_ + i - 1) % N];
        }
        storage_[(head_ + to) % N] = item;
    }

    size_t size() const {
        return count_;
    }
    bool empty() const {
        return count_ == 0;
    }
    bool full() const {
        return count_ == N;
    }
    static constexpr size_t capacity() {
        return N;
    }

  private:
    T storage_[N]{};
    size_t head_ = 0; // index of the oldest item
    size_t count_ = 0;
};

// --- §9 Superframe budget state (R-11) -----------------------------------------------------

struct SuperframeBudget {
    uint64_t period_us = 0;    // TRUNK_T_poll_us (trunk §6), read from the generated header
                               // once — never restated as a literal
    uint64_t remaining_us = 0; // reset to period_us at the start of every superframe, then
                               // debited by each scheduled transaction's own cost estimate:
                               // that target's last_measured_duration_us (§3, §4) once one
                               // exists, else the worst-case wire time at the rate
                               // link::Master::bit_rate() currently reports — never a fixed
                               // per-item cost, and never the worst-case bound once a real
                               // measurement exists (R-11, corrected per spec FR-027)
};

// --- Callbacks (research.md R-04) ----------------------------------------------------------

// Plain function pointers plus one opaque context, copied by value at CoreEngine construction
// — no std::function, no virtual interface, no template (a portability constraint stricter
// than link/'s own HealthListener, chosen deliberately in R-04). Neither pointer is ever
// invoked from run_superframe(): outcomes are enqueued onto the §8a rings and delivered only
// by CoreEngine::drain_callbacks(), which is what makes "the scheduler proceeds regardless of
// how long the application takes" (spec FR-021) true by construction.
struct CoreCallbacks {
    void* ctx = nullptr;
    void (*on_lifecycle)(void* ctx, LifecycleEvent ev) = nullptr;
    void (*on_param_result)(void* ctx, ParamRequestId id, ParamResult result) = nullptr;
};

} // namespace core
} // namespace omgp
