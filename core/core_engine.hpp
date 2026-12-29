// OMGP host-core — CoreEngine: the portable, MCU-independent scheduler that the ESP32-S3
// firmware and F4's virtual rig both drive through the same code (docs/omgp-spec-v0.7.md §30
// "MCU Independence and OMGP Core", §39 "Software Architecture").
//
// At T015 this is a SKELETON. It owns its collaborators, declares its fixed-size state, and
// implements exactly one piece of real behaviour: the pending-delivery rings and
// drain_callbacks() (data-model.md §8a), which is what makes spec FR-021 — "the scheduler
// proceeds regardless of how long the application takes" — true by construction rather than by
// convention. Everything else here is construction, declarations, and empty or trivially
// returning bodies; the scheduling itself arrives with T019/T029, discovery with T018/T020-T022,
// the parameter/channel API with T027, and the on_notice() body with T042. (T042/T043 have since
// landed: on_notice() forwards every link::Notice and cascades it onto the modules behind that
// backplane, and NodeRecord's liveness fields are derived from module-addressed outcomes — see
// on_notice() and note_module_outcome() below.)
//
// trunk §6: run_superframe() is one superframe, called once per TRUNK_T_poll_us of simulated
// time by the caller's own loop — this engine owns no clock of its own and reads no wall clock
// (CLAUDE.md rule 3); time arrives as the now_us parameter and through the injected Clock.
// trunk §7's retry, timeout and health rules stay inside link::Master and link::HealthTracker,
// which this engine owns and never reaches past: core/ never sees a frame byte.
// protocol-l3 §3 is the message vocabulary the later stories encode; nothing here interprets a
// payload.
//
// Contract: specs/003-host-core-engine/contracts/core-cpp.md §Engine (the public API and the
// private member list below are that section's, verbatim in shape).
// Data model: data-model.md §3 (NodeRecord table), §4 (BackplaneRecord table), §5 (descriptor
// cache), §6 (demand rings), §8a (pending-delivery rings), §9 (SuperframeBudget).
// research.md: R-02 (dependency surface), R-03 (this engine IS the link::HealthListener), R-04
// (function-pointer-plus-context callbacks, no std::function), R-07 (three demand rings), R-12
// (descriptor-cache capacity).
// Makes tests/unit/test_core_callback_queue.cpp (T014, #685) pass.
//
// DEPENDENCY SURFACE (research.md R-02, a STATED divergence from CLAUDE.md's literal
// "OMGPTransport" wording, already ruled in the artefacts and not re-litigated here): core/
// includes link/master.hpp, link/health.hpp, link/clock.hpp and link/link_types.hpp directly,
// because transport/ is empty and F2's own contracts/link-cpp.md "What F3/F4 need" names those
// types as this feature's interface. link::ByteWire reaches the constructor below through
// link/master.hpp, never by including link/byte_wire.hpp here. Nothing from link/responder.hpp,
// link/frame.hpp, sim/, cli/, transport/ or a platform header.
//
// Embedded path (CLAUDE.md rule 5): C++17, no exceptions, no RTTI, no heap — every table is an
// inline fixed-size array, sized by a generated symbol, and nothing is constructed after init.
#pragma once

#include "core/core_types.hpp"
#include "l3/l3_types.hpp"
#include "link/clock.hpp"
#include "link/health.hpp"
#include "link/link_types.hpp"
#include "link/master.hpp"
#include "omgp_protocol.h"

#include <cstddef>
#include <cstdint>

namespace omgp {
namespace core {

// trunk §7's SUSPECT cadence ("polled once per 10 superframes"), as a COUNT of superframes: how
// many a module unreachable on its own account waits between turns of its held demand (#1352,
// maintainer ruling 2026-12-27). Derived from link/'s own symbol for that cadence, never restated.
constexpr uint8_t kUnreachableTurnSuperframes =
    static_cast<uint8_t>(link::kSuspectPollPeriod_us / TRUNK_T_poll_us);

// One line of the operation transcript (tasks.md T023): the superframe this request belonged
// to, and the request itself as it went to link::Master::begin — the L3 opcode (protocol-l3
// §3.1), the trunk address the frame was addressed to (trunk §5: a backplane, always, since
// module ids never appear as L2 addresses) and the L3 node id inside it (the backplane's own
// address for a backplane-targeted message, a module's id for a bridged one, §8).
struct TranscriptEntry {
    uint32_t superframe;
    uint8_t opcode;
    uint8_t dst;
    uint8_t node_id;
};

// The transcript sink: a plain function pointer plus one opaque context, the same shape R-04
// chose for CoreCallbacks and for the same reasons (no std::function, no virtual, nothing to
// construct). Installed only through CoreEngineTestSeam — there is no public setter, because
// this is a test instrument and not part of the application-facing API.
using TranscriptFn = void (*)(void* ctx, const TranscriptEntry& entry);

// The test-only enqueue seam, DECLARED here and never defined in core/: at T015 no production
// path enqueues onto the §8a rings yet (the real producers are T018/T020-T022/T027/T042), so
// T014's test is the only thing that can load them. tests/unit/test_core_callback_queue.cpp
// supplies the definition. Chosen over a public enqueue method, and over a gated one, for two
// reasons: a friend declaration emits no code at all, so it costs the production build nothing
// whether or not anyone defines this type (tasks.md T023's "gated so it costs nothing when
// unused", achieved by construction rather than by an #ifdef the two build paths would both have
// to set); and it cannot be reached by an application that has not itself defined
// omgp::core::CoreEngineTestSeam, which a public method could not claim. It is deliberately not
// a general enqueue API and must not grow into one.
struct CoreEngineTestSeam;

class CoreEngine final : public link::HealthListener { // R-03: this engine IS the health listener
  public:
    // wire/host_addr construct the link::Master this engine owns internally (R-02); callbacks is
    // copied by value (R-04) and its ctx must outlive every call below. `clock` is the injected
    // monotonic time source (CLAUDE.md rule 3), shared with the owned link::HealthTracker.
    CoreEngine(link::ByteWire& wire, Clock& clock, uint8_t host_addr, CoreCallbacks callbacks);

    // One step of the superframe scheduler (spec FR-001/FR-002/FR-003/FR-004, trunk §6):
    // drains link::Master's receive path, applies whatever transaction just concluded, and —
    // if the wire is free — issues the next request this superframe's plan calls for, in
    // trunk §6's order: the superframe's status polls (every enrolled backplane at N <= P, P of
    // them round-robin above P — #1127; GET_STATUS and BP_SLOT_MAP alternating per backplane),
    // then demand items up to the superframe budget, then exactly one enrolment probe. It
    // invokes NO callback, directly or transitively (spec FR-021): outcomes are enqueued onto
    // the §8a rings below, and only drain_callbacks() calls back.
    //
    // ONE link::Master::begin() PER CALL, at most, and that is not an implementation detail:
    // link::Master runs one transaction at a time (trunk §3) and this engine owns no way to
    // move time — the injected Clock is a reader (CLAUDE.md rule 3), so a transaction begun at
    // `now_us` cannot also complete at `now_us`. A superframe's plan therefore SPANS calls, and
    // the superframe counter advances when the previous plan is exhausted, not on a `now_us`
    // boundary. That is contracts/core-cpp.md's own "the caller decides cadence, this engine
    // only assumes it is called often enough that no superframe is skipped", made concrete: the
    // caller drives this once per TRUNK_T_poll_us of simulated time (or faster — a faster
    // cadence issues the same requests in the same order, which is what spec SC-005 asks for),
    // and each plan's scheduled traffic is held inside one TRUNK_T_poll_us by the budget below.
    //
    // WHAT THE BUDGET DOES AND DOES NOT BOUND (CLAUDE.md rule 11). The demand-traffic budget
    // (spec FR-004/FR-005/FR-027) is debited by the MEASURED duration of this superframe's own
    // transactions, and a demand item is admitted only while its own estimate still fits — with
    // one stated exception, the first demand item of a superframe, which is admitted whatever
    // the estimate says. Without that exception a rig whose mandatory status polls alone
    // approach TRUNK_T_poll_us (three backplanes at the reference rate already spend over half
    // of it) admits NO demand item, ever, and discovery never progresses — a livelock, not slow
    // progress. The status polls (FR-002) and the enrolment probe (FR-003) are unconditional
    // and outside the budget entirely (FR-028), so a superframe whose probe times out on a
    // silent address overruns TRUNK_T_poll_us; trunk §7 contemplates exactly that ("the
    // superframe that issues it stretches accordingly"). Both are DIVERGENCES from FR-005's
    // literal "total scheduled traffic MUST NOT exceed its period", recorded with their
    // reasoning in docs/OPEN-QUESTIONS.md (2026-09-28).
    void run_superframe(uint64_t now_us);

    // research.md R-06 / contracts/core-cpp.md §Node-ID assignment. Called once per BP_SLOT_MAP
    // response — by run_superframe() on the real path, and directly by tests that want to hand
    // the engine a response the wire cannot carry.
    //
    // Reconciles against `resp.occupied` as ABSOLUTE state, per the human ruling of 2026-09-22
    // (docs/OPEN-QUESTIONS.md, item 3): `changed` is a drain-on-send delta a lost response can
    // silently drop, so it is a hint and never the trigger. A slot newly occupied relative to
    // this backplane's own record gets the first free id in ADDR_module_min..ADDR_module_max
    // (ascending slot index within this response, ascending backplane address across them);
    // a slot newly unoccupied has its id released to the pool, its NodeRecord cleared, its
    // DescriptorCacheEntry refcount decremented and LifecycleKind::NodeRemoved enqueued —
    // whether or not it had reached Discovered. Pool exhaustion, or a backplane that already
    // holds LIMIT_max_slots_per_backplane ids (#1558), enqueues
    // LifecycleKind::NodeIdPoolExhausted for that slot and never wraps onto a live id —
    // EDGE-triggered, once per transition into the shortage per slot, never once per sweep that
    // re-observes the same standing shortage (BackplaneRecord::exhaustion_reported; a repeat per
    // sweep would fill §8a's drop-newest ring with one unchanged condition and refuse the
    // presence events behind it). The slot is reconsidered on every sweep either way, and a slot
    // that empties, is assigned an id, or leaves slot_count is reported again if it later
    // transitions back into the shortage. A slot whose notice the ring itself REFUSED does not
    // count as reported, so it is re-offered on the next sweep rather than lost for ever.
    // Nothing is reported as NodeDiscovered here: that fires on reaching Discovered (T022).
    //
    // One thing outlives the cleared NodeRecord besides the id's own history: an FR-026 event-flood
    // hold, which is keyed to (backplane, slot) and passes to whatever module next fills the slot
    // (#1347; ruling R3, docs/OPEN-QUESTIONS.md 2026-12-22 f3-core rulings, item 9).
    //
    // TOTAL for any input (spec FR-030's forward-compatibility rule, CLAUDE.md rule 7): a
    // slot_count above LIMIT_bp_slot_map_max_slots, a bitmap shorter than slot_count implies,
    // and bits set at or past slot_count are each ignored by bound rather than followed into an
    // out-of-range table write. The wire path cannot deliver the first of those —
    // l3::decode_bp_slot_map_resp refuses it (l3/l3_payload.cpp) — so this bound is this
    // engine's own, independent of the codec's, and is exercised by a direct call.
    void reconcile_slot_map(uint8_t backplane_addr, const l3::BpSlotMapResp& resp, uint64_t now_us);

    // Invokes at most `max_deliveries` queued CoreCallbacks calls (default: everything currently
    // pending). The ONLY place either callback is ever invoked — never from run_superframe()
    // (contracts/core-cpp.md §Engine; data-model.md §8a; R-04). Call it as often as the
    // application wants delivery latency to be low; skipping it for several superframes just
    // lets the pending rings fill (and, once full, refuse the newest arrival and count it —
    // never silently evict an older notice).
    //
    // `max_deliveries` is ONE budget spent across both pending rings, which are served in
    // alternation: a bounded drain never empties one ring before looking at the other, so neither
    // the lifecycle stream nor the parameter-result stream can starve while the other is served
    // (§8a fixes FIFO within each ring and nothing across the two — do not build on which ring a
    // given call starts with). A delivery whose CoreCallbacks pointer is null is consumed and
    // charged to the budget like any other.
    //
    // NOT re-entrant: called from inside a callback it delivers nothing and returns immediately —
    // the items stay queued for the drain already in progress, or for the next top-level call.
    // That is a bound on stack depth, not a convenience: recursing once per queued item would
    // cost up to LIMIT_max_nodes frames in one call on a target with a fixed task stack.
    void drain_callbacks(size_t max_deliveries = SIZE_MAX);

    // Read-only introspection for tests and for a host application that wants a snapshot beyond
    // the callback stream (not a substitute for it — spec User Story 5 is push-based). Both are
    // bounds-safe for ANY uint8_t: an id outside ADDR_module_min..ADDR_module_max names no table
    // entry and reads as "not in use, not yet discovered" rather than indexing past the table.
    DiscoveryState discovery_state(uint8_t node_id) const;
    bool node_in_use(uint8_t node_id) const;

    // Whether `addr` is an enrolled backplane (data-model.md §4's BackplaneRecord::enrolled,
    // set from link::Notice::ENROLLED — R-03). Joins the read-only introspection group above
    // for the same reason dropped_deliveries() did: enrolment is the precondition for every
    // status poll this engine issues (FR-002) and is otherwise observable only as an absence in
    // the transcript. Bounds-safe for ANY uint8_t: an address outside
    // ADDR_backplane_min..ADDR_backplane_max names no record and reads false.
    bool backplane_enrolled(uint8_t addr) const;

    // data-model.md §8a: how many deliveries have been REFUSED for want of room in their pending
    // ring since construction. The lifecycle ring keeps its last kLifecycleReserveSlots slots for
    // presence, health and event-fault notices (#1348), so any other kind is refused, and counted
    // here, before that ring is full. §8a lists the counter as engine state with no reader; this
    // accessor joins the read-only introspection group above so the drop-newest rule is observable
    // at all (ruling recorded in PR for #685/#686). Never decreases; saturating behaviour past
    // UINT32_MAX is not modelled, and at one drop per superframe that is ~99 days of wrap-free
    // counting — stated, not enforced.
    uint32_t dropped_deliveries() const;
    // #1061: the same refusals split by stream, so an application that sees dropped_deliveries()
    // move can tell a lost lifecycle notice (presence, health, module event, ...) from a lost
    // parameter result and decide what to re-read. dropped_deliveries() keeps its meaning — the
    // total across both rings — and equals the sum of these two (by construction: every refusal
    // increments the total and exactly one of these, in enqueue_lifecycle() /
    // enqueue_param_result(); demonstrated by `#1061: a refused lifecycle push and a refused
    // param-result push are counted separately ...`). Never decrease; same wrap note as above.
    // A module's NodeSuspect/NodeOffline/NodeRecovered moves NONE of the three, EVER — by
    // construction: offer_node_health() is the only push site for those kinds and it never pushes
    // into a full ring, so no refusal of theirs reaches the counting in enqueue_lifecycle()
    // (#1066). Not an exception to "count what the application will never get" but a different
    // guarantee in its place: what the ring has no room for is OWED and re-offered once per
    // superframe until it lands, and when a later transition CANCELS an owed report instead
    // (report_node_health() converges what the application has been told towards the latched
    // state, so a report the state has moved past is never offered again) the application is left
    // with no stale view to re-read — which is the only thing it could act on, since module health
    // is readable through this callback stream alone. Cancellation is a CLASS, not one case: an
    // owed NodeSuspect or NodeOffline cancelled by the module recovering, and an owed
    // NodeRecovered cancelled by a fresh degrade. None is reported and none is counted, so an
    // application cannot learn that an intermediate transition happened at all; what it is never
    // left with is disagreement about the module's current state. Scope of that convergence: a
    // module that stays in use — a departure enqueues NodeRemoved once, drop-newest, like any
    // other kind. The QUESTION, and this recommendation, are recorded in docs/OPEN-QUESTIONS.md
    // (2026-12-22, red team round 2); its ruling is PENDING a maintainer, not given.
    // Demonstrated by `#1066/#1061: an owed health report is never counted as a lost delivery ...`
    // and the two `... CANCELLED by ...` cases beside it.
    // A refused presence event (NodeDiscovered, NodeRediscovered) IS counted, once, although it too
    // is owed and offered again (#1461): it can still be lost, if its module leaves first. So it
    // may be counted here and arrive later. Demonstrated by `#1461: a presence event the full §8a
    // ring refuses is re-offered until it lands, once, and counted once`.
    uint32_t dropped_lifecycle_deliveries() const;
    uint32_t dropped_param_result_deliveries() const;
    // #1355 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on the
    // f3-core backlog", item 12): ParamSetFailed reports NOT delivered because their node id had
    // been re-assigned to a different module by the time they were drained (FR-010), so
    // delivering them would blame the wrong module. Counted here, apart from
    // dropped_deliveries(), so a suppression is never confused with a §8a ring refusal. Never
    // decreases; saturates at UINT32_MAX.
    uint32_t suppressed_param_reports() const;

    // --- parameters (spec FR-023/FR-024, R-10) ----------------------------------------------

    // Queues a parameter set for `node_id` and does NOTHING else: no transport I/O happens here
    // (spec FR-024's "returns immediately" — demonstrated by `get_param: the request id is
    // returned by the call itself…` in tests/unit/test_core_params.cpp, which takes MockL3Node's
    // request count either side of the call). The operation's own failure, once issued, is
    // reported as LifecycleKind::ParamSetFailed through drain_callbacks() (spec FR-023); this
    // return value is only about whether it was accepted for scheduling.
    //
    // Refusals, each leaving the queue exactly as it was: NotDiscovered (the id is outside
    // ADDR_module_min..ADDR_module_max, or names a node that has not reached Discovered),
    // InvalidValue (above LIMIT_param_value_max), QueueFull (the R-07 ring is at capacity —
    // refused, never a silent drop, which is what keeps FR-023's "never dropped" true before
    // the operation has reached the wire at all).
    CoreStatus set_param(uint8_t node_id, uint8_t param_id, uint8_t scope, uint16_t value);

    // Queues a parameter get and hands back its correlation tag through `out_id` on Ok (R-10).
    // The value, or its failure, arrives later through CoreCallbacks::on_param_result tagged
    // with that same id. `out_id` is written ONLY on Ok: a refusal leaves the caller's variable
    // untouched and claims no id, because an id claimed and then abandoned is one the pool
    // never gets back — ids are released on delivery (drain_callbacks()), nowhere else.
    //
    // Refusals: NotDiscovered and QueueFull as above, plus RequestIdReused when every id in the
    // pool is outstanding. The pool is the ring's own capacity, so that is reachable only once
    // items have LEFT the ring with their results still undelivered — the state T029's drain
    // loop creates, and which tests/unit/test_core_params.cpp reaches through the seam.
    CoreStatus get_param(uint8_t node_id, uint8_t param_id, uint8_t scope, ParamRequestId& out_id);

    // trunk §5 / protocol-l3 §2 receiver rule (#110 F5, #158): how many responses this engine
    // DISCARDED because their L3 node_id was neither the answering L2 `src` itself nor a node id
    // assigned to a slot of that `src`, keyed by the offending `src`. Zero for any address with
    // no entry (every uint8_t is accepted, CLAUDE.md rule 7). A discard whose `src` has no entry
    // in the per-address table is counted by discarded_responses_unattributed() instead, never
    // dropped.
    uint32_t discarded_responses(uint8_t src) const;
    uint32_t discarded_responses_unattributed() const;

    // protocol-l3 §3 addressee rule (#1356): how many answers to a GET_PARAM, SET_PARAM, IDENTIFY,
    // BP_SLOT_MAP or GET_EVENT (#1530) this engine REFUSED because their node_id (the response's
    // source) was not the node the request was addressed to, keyed by the answering `src`. Counts
    // only answers the receiver rule above let through, so no answer is in both counters. Total for
    // any uint8_t in the same way, with the same bus-level counter for a `src` that has no entry.
    uint32_t misaddressed_answers(uint8_t src) const;
    uint32_t misaddressed_answers_unattributed() const;

    // --- channel switching (spec FR-011/FR-012/FR-013, protocol-l3 §3.2) --------------------

    // Requests a channel switch on `node_id` and does NOTHING else: the request is queued as a
    // demand item (data-model.md §6's ChannelSwitchItem) and goes out in a later superframe's
    // demand phase, so no transport I/O happens here. `channel` is the ABSOLUTE channel index
    // (CLAUDE.md rule 2; protocol/omgp-protocol.yaml puts no `max` on SELECT_CHANNEL's u8, and
    // LIMIT_max_channels is 256, so every uint8_t is an expressible index — an index this module
    // does not declare is refused by the MODULE, as ERR_UNKNOWN_TARGET, not here).
    //
    // ACCEPT-THEN-SETTLE (protocol-l3 §3.2, spec FR-011). The module's answer to the SELECT_CHANNEL
    // is an empty payload meaning ACCEPTED, never completion; completion arrives later as a drained
    // CHANNEL_SETTLED event and is reported as LifecycleKind::ChannelSettled. §3.2's own timeout —
    // "the host uses the descriptor's declared switching time as its timeout" — is NOT applied from
    // this call: the window is the MODULE's, so NodeRecord::switch_deadline_us stays
    // kSwitchDeadlineUnarmed until the request reaches the wire, where
    // drain_channel_switches() sets it to that superframe's own now_us plus this module's SWITCHING
    // record's settle_ms (FR-012). A switch still outstanding when it elapses is reported as
    // LifecycleKind::ChannelSwitchTimedOut (FR-013, run_superframe()). Consequently an accepted
    // switch is never reported timed out before the module has been sent it. A SELECT_CHANNEL
    // answered with an ERROR instead of the acceptance (the module refusing the channel, or trunk
    // §8's bridged ERR_BUSY) ends the switch at that answer, reported as
    // LifecycleKind::ChannelSwitchRefused with the error code (issue #1123; docs/OPEN-QUESTIONS.md
    // 2026-12-20 rulings, item 1).
    // No outcome is a retry: §3.2 and docs/omgp-spec-v0.7.md §7 give the host no re-issue
    // policy, and L2's own retry (trunk §7) is for transport failure, which a module that answered
    // and then failed to settle is not.
    //
    // Refusals, each leaving the ring and the node's record exactly as they were: NotDiscovered
    // (the id is outside ADDR_module_min..ADDR_module_max, or names a node that has not reached
    // Discovered — a module's channels are what its descriptor declares, so there is nothing to
    // switch before it is read), SwitchOutstanding (a switch is already outstanding for this node;
    // the second request is refused, never queued behind the first), QueueFull (the §6 ring is at
    // capacity).
    //
    // IDEMPOTENT (CLAUDE.md rule 2): the queued item carries the absolute index the caller passed
    // and no path here reads the current channel to compute it, so the same selection twice — or an
    // L2 replay of the identical request — leaves the same observable state as one.
    CoreStatus select_channel(uint8_t node_id, uint8_t channel);

    // link::HealthListener (R-03). The ONE edge through which every trunk node-health and
    // bus-level transition reaches the host core, and a literal 1:1 forward of it: a per-node
    // notice for a backplane address becomes the matching LifecycleKind::Backplane*, and
    // BUS_FAULT/BUS_RECOVERED become the bus-level kinds carrying node_id 0 (data-model.md §7).
    // SUSPECT, OFFLINE and BUS_FAULT also cascade onto the modules behind that backplane
    // (degrade_nodes_behind()), and RECOVERED cascades back for the modules that cascade degraded
    // (restore_nodes_behind()) — spec FR-022 reports each health transition as its OWN event, so
    // the backplane's report and its modules' reports both arrive and neither replaces the other.
    //
    // Calls NO link::HealthTracker method, not even state() or poll_due(): link/health.hpp:25-31
    // puts re-entrancy outside the contract (docs/OPEN-QUESTIONS.md 2026-09-04, still pending), so
    // this reads only this engine's own tables. It invokes no callback either — §8a's rings are
    // the only delivery path and only drain_callbacks() reads them (spec FR-021) — and it is
    // bounded by LIMIT_max_nodes with no transport I/O, which is what keeps it safe to run inside
    // link::Master's own on_result()/tick() without stalling the trunk (CLAUDE.md rule 6).
    //
    // Time, where it needs any, comes from the injected Clock (CLAUDE.md rule 3): the notice
    // carries none, and HealthListener's signature has no now_us to pass one.
    void on_notice(link::Notice notice, uint8_t addr) override;

  private:
    friend struct CoreEngineTestSeam;

    // trunk §5 / protocol-l3 §2 receiver rule (#158). screen_response() is the one place an
    // answered transaction's response is checked: true lets it through to complete_request()'s
    // ordinary path, false means it was discarded and counted against response.src.
    // response_node_id_acceptable() is the rule alone, over this engine's slot table.
    bool screen_response(const link::FrameFields& response);
    bool response_node_id_acceptable(uint8_t src, uint8_t node_id) const;
    // R-10's id pool. One flag per id, indexed by the id itself; the id space IS the parameter
    // ring's capacity (core_types.hpp's static_assert ties ParamRequestId's width to it), so a
    // fixed array is the whole pool and claiming is a first-free scan — no counter that could
    // hand out an id already outstanding, and no allocation (CLAUDE.md rule 5). An id is
    // claimed by get_param() and released when its result is DELIVERED or when that delivery
    // is REFUSED by the full §8a ring (R-10 as ruled 2026-12-20, #1125).
    bool claim_request_id(ParamRequestId& out_id);
    void release_request_id(ParamRequestId id);
    // Shared admission check for both parameter calls: the node must be in use and Discovered.
    bool param_target_ready(uint8_t node_id) const;

    // data-model.md §8a (#1348, maintainer ruling 2026-12-22): whether the lifecycle ring has room
    // for a notice of this kind. A reserved kind may use every slot; any other kind is refused once
    // only the last kLifecycleReserveSlots are free. That a run of module events can never take
    // those slots is proved by construction: enqueue_lifecycle() pushes only what this admits. It
    // rests on enqueue_lifecycle() being core/'s only push onto that ring, which is true of the
    // repo's current contents and not a language guarantee. Demonstrated by the `#1348: ...` cases.
    // NOT claimed: that no health notice is ever lost. A burst of reserved notices still overflows.
    bool lifecycle_admissible(LifecycleKind kind) const;
    // data-model.md §8a: the two enqueue points. Both are drop-NEWEST — a ring with no room for
    // this item refuses it, leaves every queued item untouched, and counts the refusal in
    // dropped_deliveries_ and in that ring's own per-stream count (#1061), rather than evicting an
    // older (possibly more urgent) notice or reordering the queue. "No room" is
    // lifecycle_admissible() for the lifecycle ring and full() for the param-result one.
    // Return false = refused, nothing queued. Private: the application never enqueues; the
    // engine's own producers (T018/T020-T022/T027/T042) and T014's seam do.
    bool enqueue_lifecycle(const LifecycleEvent& ev);
    bool enqueue_param_result(ParamRequestId id, const ParamResult& result);

    // data-model.md §3 / R-05: nodes_ is indexed by `node_id - ADDR_module_min`. Returns
    // kNoNodeIndex for any id outside ADDR_module_min..ADDR_module_max, which is what makes the
    // two public accessors bounds-safe for every uint8_t.
    static constexpr size_t kNoNodeIndex = static_cast<size_t>(-1);
    static size_t node_index(uint8_t node_id);
    // data-model.md §4: backplanes_ is indexed by `addr - ADDR_backplane_min`; kNoNodeIndex for
    // any address outside ADDR_backplane_min..ADDR_backplane_max, same contract as above.
    static size_t backplane_index(uint8_t addr);

    // --- the superframe plan (trunk §6, spec FR-001..FR-005) --------------------------------

    // Where the CURRENT superframe's plan has got to. trunk §6 numbers the three parts; this
    // walks them in that order and never goes backwards within one superframe, which is what
    // makes "every status poll of a superframe precedes every other transaction of that
    // superframe" (FR-002) true by construction rather than by a comparison at the end.
    enum class Phase : uint8_t { Poll, Demand, Probe, Closed };
    // What the transaction currently outstanding at link::Master IS, so its terminal
    // MasterEvent can be attributed. One at a time (trunk §3), so one value, not a table.
    // ParamSet/ParamGet are a queued ParamOpItem's transaction, and the two stay separate values
    // because their ANSWERS differ: a GET_PARAM response carries a value for FR-024's
    // on_param_result, where a SET_PARAM's success is empty and only its failure is reported
    // (FR-023, as a LifecycleKind::ParamSetFailed) — see report_param_outcome().
    // SelectChannel is its own value for the same reason ParamSet and ParamGet are two: its ANSWER
    // means something no other kind's does — §3.2's empty payload is ACCEPTANCE, not completion, so
    // the transaction concluding reports nothing at all (see complete_request()).
    enum class TxKind : uint8_t {
        None,
        StatusPoll,
        SlotMap,
        Probe,
        Identify,
        ReadDesc,
        EventDrain,
        ParamSet,
        ParamGet,
        SelectChannel
    };

    // protocol-l3 §3 addressee rule (#1356), applied after screen_response(): false means the
    // answer to this `kind` of request does not come from tx_node_ and was counted as refused.
    bool screen_addressee(TxKind kind, const link::FrameFields& response);

    void open_superframe(uint64_t now_us);
    // Issues the next request this superframe's plan calls for; false when the plan is spent.
    bool issue_next(uint64_t now_us);
    bool issue_demand(uint64_t now_us);
    // What trying to resume one node's interrupted descriptor read did: nothing that needed the
    // wire (the entry was reclaimed or had already completed, both settled in place), a request
    // issued, or the superframe budget / link::Master refusing — which ends the demand phase.
    enum class Resume { Nothing, Issued, Refused };
    // One pass over the whole demand sequence — the four rings in R-07's order, the descriptor
    // recovery sweep, and the two discovery passes. issue_demand() runs it TWICE in a superframe
    // that has issued nothing: once with every unreachable target held, and, only if that pass
    // neither issued nor refused, once with the hold released so that one unreachable target may
    // take the slot nothing reachable wanted (#1352; red team PR #1527 round 2, finding 1).
    // Refused is kept apart from Nothing for exactly that decision: a pass the BUDGET stopped has
    // not shown that nothing reachable wanted the superframe.
    Resume issue_demand_pass(uint64_t now_us);
    // The part of that pass behind the event ring: descriptor chunks, then parameter operations and
    // issue_discovery(), which take turns at going first (#1511). Apart so that a turn can offer it
    // on its own.
    Resume issue_non_event_demand(uint64_t now_us);
    // The discovery work that has no ring: the recovery sweep, then the two discovery passes.
    Resume issue_discovery(uint64_t now_us);
    // Maintainer ruling 2026-12-27 (#1352): "Let one held-back request through every 10 rounds."
    // Once kUnreachableTurnSuperframes have passed since the last such turn, one held item of one
    // module unreachable on its OWN account takes the superframe's first demand slot though
    // reachable work is waiting. Without it one module with an endless honest event backlog keeps
    // another off the trunk for ever, and nothing but a module-addressed answer recovers it.
    //
    // Whose turn: the next such module, in node id order, that has demand (turn_cursor_), and
    // within it the switch ring, the event ring and everything else each go first in one sweep of
    // the ids out of three (turn_source_). So with N such modules owed demand each has a turn
    // within N turns, and each of its three kinds within 3N: by construction of the two cursors.
    // The exception is a refused switch's retry, which gives a turn to its own module's older event
    // (#1431, drain_channel_switches()).
    // The bound in superframes, 10 x N and 30 x N, is demonstrated by `#1352: several unreachable
    // modules take turns ...` for N = 3; it counts superframes that open with the module's own
    // backplane up, and a bus fault stops all demand (trunk §7) and so any turn.
    //
    // A module behind a down backplane gets none: that backplane's own polls bring it back
    // (restore_nodes_behind()), and a turn would be one certain retry window for nothing.
    Resume issue_unreachable_turn(uint64_t now_us);
    // Counts a superframe towards the next turn. A saturating count of its own, not a difference
    // of superframe_ values, so a wrap of that counter cannot reach it (by construction).
    void tick_unreachable_turn();
    // Resumes `node`'s read at the bytes its cache entry already holds, if it is the entry's
    // filler; a node that waits on another's read issues nothing here (#1362). Shared by
    // issue_demand()'s two resumption passes — the recovery sweep and the stalled-node retry — so
    // that a node resumed by either is resumed identically; the passes differ only in WHICH nodes
    // they offer.
    Resume resume_desc_read(uint8_t node_id, NodeRecord& node, uint64_t now_us);
    // issue_discovery()'s two discovery passes, which ALTERNATE because each can have work for ever
    // and so would starve the other if either were permanently first (see issue_discovery()). Same
    // tri-state as resume_desc_read(): nothing to do, a request issued, or the budget /
    // link::Master refusing — which ends the demand phase for this superframe.
    Resume scan_identify(uint64_t now_us);      // spec FR-006: nodes not yet identified
    Resume retry_stalled_desc(uint64_t now_us); // nodes whose last chunk made no progress
    // One READ_DESC for `node_id` at `offset`, at the R-09 chunk size (protocol-l3 §3.1).
    bool begin_desc_chunk(uint8_t node_id, uint16_t offset, uint64_t now_us);
    // protocol-l3 §4 (#161): true, having moved the node to DescriptorUnreadable and reported it,
    // when its READ_DESC budget for this attach is spent; false (no change) otherwise.
    bool desc_budget_spent(uint8_t node_id, NodeRecord& node);
    // Enters DescriptorUnreadable and reports `why` once. Frees the entry this node is filling, if
    // any, as every other abandoned read does.
    void enter_descriptor_unreadable(uint8_t node_id, NodeRecord& node, LifecycleKind why);
    // protocol-l3 §4 "Host admission rules": `entry` holds every byte its node advertised, so the
    // read is over. Runs l3::validate_descriptor and then the #160 referential pass over it, and
    // either marks it complete and attaches it or rejects it. The ONLY site that sets
    // DescriptorCacheEntry::complete: #1257's ruling is "every descriptor", so both completion
    // paths (on_desc_chunk()'s last chunk, on_identify()'s desc_len == 0 arm) call this.
    void finish_descriptor(DescriptorCacheEntry& entry);
    // protocol-l3 §4 "Referential integrity" (#160): the just-completed `entry` failed the
    // integrity pass with `verdict`. The module that filled it, and no other (#1362), enters
    // DescriptorRejected and is reported once; the entry is freed, never cached, and a node that
    // was waiting on it reads for itself. `detail` is the validator's report on the FailsValidation
    // arm and a default-constructed one ("no detail") on every other (#1331).
    void reject_descriptor(DescriptorCacheEntry& entry, AdmissionStatus verdict,
                           const l3::DescriptorReport& detail);
    // Records the outstanding request's identity for the ERR_BUSY budget (#157).
    void note_request_signature(uint8_t opcode, const uint8_t* payload, uint8_t len);
    // protocol-l3 §3.1 "Response and error flags" (amended 2026-12-22, ruling item 11; #1367):
    // whether a decoded message may be read as an answer to a request of `request_opcode`. False
    // for a message with bit0 clear, which "is not a response"; for one under the request's own
    // opcode with bit1 set, which is malformed and whose payload is not interpreted; and for one
    // under any other opcode but ERROR, which answers a question the host did not ask (#1540,
    // #1566). An ERROR is never refused for LACKING bit1, and the reserved bits are ignored (§3).
    static bool reads_as_answer(const l3::Header& hdr, uint8_t request_opcode);
    // trunk §7 ERR_BUSY budget (#157). What one answered transaction did to its node's budget:
    // NotBusy (not an ERR_BUSY answer), Untracked (no record for that node id), WithinBudget,
    // Exhausted (this busy completed a budget: one failed transaction), AfterExhaustion (a busy
    // since an exhaustion with no valid answer between: not a valid response, ruling
    // 2026-12-20 #1132).
    enum class BusyVerdict : uint8_t {
        NotBusy,
        // An answer L2 accepted that no reader can make an L3 message of: a buffer shorter than a
        // header, a payload_len that does not match, or an OP_ERROR with no body to hold a code.
        // trunk §6/§7 key every recovery on a "valid response" and this is not one, so it resets
        // no busy count and ends no back-off; nor is it, by itself, one of §7's failed
        // transactions, so it is scored as NEITHER. An ERROR whose code is merely unallocated, or
        // whose detail is over-long, IS an answer and is not this (rule 7; red team round 2 on
        // #1228) — see account_busy().
        Undecodable,
        // The Undecodable answer that completed a run of TRUNK_suspect_after_failures answers from
        // this node out of which no answer could be read, with no valid answer between: ONE failed
        // transaction (trunk §7 "Undecodable answers", amended 2026-12-22, #1240) of the node the
        // request named, a module included (#1521), and never of the backplane that bridged it.
        UndecodableRun,
        // A message that DECODES but that protocol-l3 §3.1 does not let the host read as an answer
        // (reads_as_answer(), #1367). No "valid response" either, so it resets no busy count and
        // ends no back-off; nor is it, by itself, a failed transaction. Its own value, and not
        // Undecodable, because an L3 message CAN be read from these bytes — §7's class is
        // "answers from which no L3 message can be read" — but it shares §7's run: no answer was
        // read out of either, and two counters could be alternated (red team BLOCKING-02/03 on
        // PR #1538; extension recorded in docs/OPEN-QUESTIONS.md 2026-12-27, #1367).
        NotAnAnswer,
        // The one that completed a run of TRUNK_suspect_after_failures answers from which no
        // answer was read — of either class, in any order — with no valid answer between: ONE
        // failed transaction (trunk §7, as UndecodableRun).
        NotAnAnswerRun,
        Untracked,
        WithinBudget,
        Exhausted,
        AfterExhaustion
    };
    BusyVerdict account_busy(const link::FrameFields& response, uint64_t now_us);
    BusyState* busy_state(uint8_t node_id);
    // True while `node_id` is backed off. What that actually gates, stated narrowly (rule 11; red
    // team round 2 on #1228 found the wider wording this replaces overstated it): the four call
    // sites in core_engine.cpp — a backplane's status poll / slot map, a module's IDENTIFY, a
    // stalled READ_DESC retry, and an event drain. NOT gated, both deliberately: FR-003's
    // enrolment probe, which is unconditional by spec and is the route back for a node this
    // back-off helped drive OFFLINE; and application parameter/channel requests, which are not
    // held and whose busy answer is reported to the application at once.
    bool busy_backoff_holds(uint8_t node_id, uint64_t now_us) const;
    // Encodes one L3 request (protocol-l3 §3) into request_buf_ and hands it to
    // link::Master::begin() addressed to `dst` (trunk §5). Records the transcript line and the
    // outstanding-transaction state on success; returns false, having changed neither, when the
    // codec or the Master refuses.
    bool begin_request(uint8_t dst, uint8_t node_id, uint8_t opcode, const uint8_t* payload,
                       uint8_t len, TxKind kind, uint64_t now_us);
    // Applies one terminal MasterEvent to whatever begin_request() last sent.
    void complete_request(const link::MasterEvent& ev, uint64_t now_us);
    void on_status_block(const link::MasterEvent& ev, uint64_t now_us);
    void on_slot_map(const link::MasterEvent& ev, uint64_t now_us);
    void on_identify(const link::MasterEvent& ev, uint64_t now_us);
    void on_desc_chunk(const link::MasterEvent& ev, uint64_t now_us);
    // One answered GET_EVENT (spec FR-015/FR-016/FR-025/FR-026, protocol-l3 §3.4): decodes the
    // GetEventResp, delivers it as LifecycleKind::ModuleEvent with its detail copied into this
    // engine's own arena, charges the node's event-rate window, and re-queues the node while it
    // still reports events pending. EVT_NONE, an ERROR answer and an undecodable one each
    // deliver nothing and re-queue nothing (CLAUDE.md rule 7).
    void on_event_drain(const link::MasterEvent& ev, uint64_t now_us);
    // One ANSWERED SELECT_CHANNEL (protocol-l3 §3.2/§3.1, issue #1123). The acceptance (an empty
    // payload) reports nothing — completion is the drained CHANNEL_SETTLED. An ERROR answer, the
    // module refusing the channel or trunk §8's bridged ERR_BUSY, clears the node's outstanding
    // switch and enqueues LifecycleKind::ChannelSwitchRefused with the channel and the error code
    // (docs/OPEN-QUESTIONS.md 2026-12-20 rulings, item 1, option (c)). An answer that does not
    // decode, or an ERROR whose detail does not, is evidence of nothing (CLAUDE.md rule 7) and
    // changes nothing. Never reached for an UNANSWERED one: complete_request() returns first.
    void on_select_channel_answer(const link::MasterEvent& ev);

    // --- event detection and the event flood fault (spec FR-015/FR-026) ---------------------

    // spec FR-015, with the attribution reading on_status_block() states: ONE step of a
    // backplane's event-attribution rotation — queues an EventDrainItem for the next Discovered
    // module behind `backplane_addr` that has none outstanding, and advances
    // BackplaneRecord::event_sweep_next_id past it. One step per poll that reports a count, which
    // is what keeps a count the backplane cannot justify from holding its own slots' discovery;
    // the host-wide bound that keeps B such backplanes from holding EVERY backplane's slots out
    // of discovery is issue_demand()'s FR-020 floor, not anything per backplane (US1 AS3 / SC-006).
    void sweep_one_module_for_events(BackplaneRecord& backplane, uint8_t backplane_addr);
    // spec FR-015: queues one EventDrainItem for `node_id` unless one is already queued or a
    // GET_EVENT for it is outstanding (NodeRecord::event_drain_pending). Idempotent, so a level
    // re-observed by every status poll cannot fill the ring.
    void queue_event_drain(NodeRecord& node, uint8_t node_id);
    // FR-020 floor (docs/OPEN-QUESTIONS.md 2026-11-24, ratified): whether this superframe's demand
    // phase must serve NON-event work first. True when the previous superframe's demand slot went
    // to an event drain AND non-event demand work is pending; see issue_demand().
    bool event_floor_defers(uint64_t now_us) const;
    // Whether any demand work other than an event drain is waiting: a descriptor chunk, a
    // parameter operation, or a node still owed IDENTIFY or a descriptor read.
    bool non_event_demand_pending(uint64_t now_us) const;
    // #1573: whether `node` was refused for its major version and is due another IDENTIFY.
    static bool version_recheck_due(const NodeRecord& node, uint64_t now_us);
    // spec FR-026: records one drained event's answer against this node's run of consecutive
    // "more" answers (`more` = remaining_count > 0) and raises LifecycleKind::NodeEventFault on the
    // answer that makes the run kEventRunFaultThreshold long. An answer that is not "more" resets
    // it.
    void note_event_drained(NodeRecord& node, uint8_t node_id, uint64_t now_us, bool more);
    // spec FR-026: ends a faulted node's hold once kEventFaultHoldUs has elapsed since the fault,
    // reporting LifecycleKind::NodeEventFaultCleared. A node that is not faulted is untouched.
    void release_event_fault_after_hold(NodeRecord& node, uint8_t node_id, uint64_t now_us);
    // Visits every in-use node once per superframe (open_superframe()). The only place a faulted
    // node's recovery can be noticed: while faulted it is drained not at all, so no drain of its
    // own could ever end its hold. Then ends the holds of slots that are vacant (#1347,
    // BackplaneRecord::event_hold_until_us), each reported under its backplane address and slot.
    void tick_event_fault_holds(uint64_t now_us);

    // --- channel switching (spec FR-011/FR-012/FR-013, protocol-l3 §3.2/§3.4) ----------------

    // spec FR-012: the switching time `node`'s own descriptor declares, in milliseconds — the
    // SWITCHING record's `settle_ms` (protocol-l3 §4.1, record 0x11), read from the cached blob
    // with an l3::RecordCursor exactly as on_desc_chunk() reads MODEL_ID. 0 for a node with no
    // descriptor and for a descriptor carrying no SWITCHING record: §4 skips unknown records by
    // length and a MISSING one is not a parse failure, and a module that declares no switching
    // time is one this host waits no time for — never one it waits for ever (FR-013's own point).
    // A STATED reading, recorded in docs/OPEN-QUESTIONS.md (2026-12-20): §4.1 makes the record
    // required, so the validator would have refused such a descriptor, and this is the answer for
    // a blob that reached the cache anyway.
    uint16_t descriptor_settle_ms(const NodeRecord& node) const;
    // Removes every channel_queue_ item for `node_id`, keeping the FIFO order of the rest, and
    // leaves the ring untouched when it holds none. Two callers. drain_channel_switches() removes
    // the item it has issued or dropped, which is not always the head (#1431). select_channel()
    // calls it immediately before it pushes: any item still queued for a node with nothing
    // outstanding belongs to a switch that has already been answered, so issuing it would put a
    // SUPERSEDED channel on the wire (core_types.hpp's ChannelSwitchItem block carries the full
    // argument). One pass over the ring's own length, popping and re-pushing — no allocation, no
    // middle-removal in Ring itself (CLAUDE.md rule 5).
    void forget_queued_switch(uint8_t node_id);
    // spec FR-013: the per-superframe settle-deadline check. Visits every in-use node once from
    // open_superframe() and, for each whose switch is still outstanding at or past its own
    // deadline, clears the switch and enqueues LifecycleKind::ChannelSwitchTimedOut — once,
    // because clearing the flag is what makes a second report unreachable.
    //
    // It has to be a TICK rather than a step of the transaction path, for the same reason
    // tick_node_liveness() and tick_event_fault_holds() are: the module ANSWERED (§3.2's
    // acceptance), so this node's own traffic has already concluded and no outcome of its own
    // could ever notice that its window had run out. It issues no trunk transaction and reads no
    // wall clock — `now_us` is the caller's injected reading (CLAUDE.md rule 3) — so the §6
    // superframe budget it runs inside is untouched by it.
    void tick_switch_timeouts(uint64_t now_us);
    // protocol-l3 §3.4's host rule, applied to one drained event: whether this GET_EVENT answer is
    // a CHANNEL_SETTLED this node has a switch outstanding on, FOR THE CHANNEL asked for AND THE L3
    // SEQ ITS SELECT_CHANNEL CARRIED ON THE WIRE (issue #1124; ruling 2026-12-20, item 2). A settle
    // for any other channel or seq, for a switch whose request has not been issued, or for a node
    // with nothing outstanding, is false — "a stale or duplicated event for a channel the host is
    // no longer waiting on MUST NOT be acted on" — and is delivered as the generic
    // LifecycleKind::ModuleEvent instead, never dropped (rule 7).
    //
    // NOT the §3.3 cross-check against the module's own GET_STATUS `active_channel`: this feature
    // gives a status poll to every enrolled BACKPLANE and to no module (FR-002, issue_next()), so
    // no module status block reaches this engine and there is nothing here to cross-check against.
    // §3.4 puts that check "before un-muting", which is L4's step and not this engine's — trunk §7
    // leaves the audio-path consequences there. Recorded in docs/OPEN-QUESTIONS.md (2026-12-20).
    //
    // TOTAL for any bytes (rule 7): the detail tail is read only through the decoder's own
    // l3::Bytes view and only after its length has been tested, so an event carrying no detail, or
    // one byte, cannot over-read (and, carrying no seq, matches nothing).
    bool settle_matches(const NodeRecord& node, const l3::GetEventResp& resp) const;

    // --- derived module liveness (spec FR-022, research.md R-03) ----------------------------

    // What one concluded module-addressed transaction proves about the MODULE in the slot — which
    // is NOT the same question as what it proves about the backplane that bridged it (trunk §8).
    // Three outcomes, because two would force an answer that proves nothing into one of the two
    // that do: `Alive` is positive evidence (the module answered, including by refusing the
    // request), `Unreachable` is one failed transaction of the module's own (the bridge disowned
    // the slot, a silence the bridge's own answers bracket — settle_bridged_silence() — or trunk
    // §7's counted failures: an exhausted busy budget, or a completed run of answers no answer
    // could be read from, #1521), and `Inconclusive` is the honest third — the bridge answered on
    // the module's behalf, the answer is ambiguous or unreadable without completing such a run, or
    // nothing answered at all AND the bracket is not yet closed. A silence is
    // Inconclusive HERE and decided later, never discarded: trunk §5 puts no module on the trunk,
    // so the party that failed to respond is the trunk address, and only the backplane's own next
    // own-behalf outcome says whether that address was in fact failing (see complete_request()).
    enum class ModuleEvidence : uint8_t { Alive, Unreachable, Inconclusive };

    // R-03: one module-addressed transaction's outcome, applied to that module's OWN liveness.
    // `evidence` is the caller's classification (see classify_module_answer()): `Unreachable`
    // advances NodeRecord::consecutive_failures and enqueues LifecycleKind::NodeSuspect on the
    // TRUNK_suspect_after_failures-th, `Alive` resets the count and enqueues NodeRecovered if this
    // module was unreachable, and `Inconclusive` does neither. The count runs on (saturating) past
    // the threshold while the module stays unreachable — it is the standing record of what this
    // module's own polling has said, which restore_nodes_behind() reads; NodeSuspect stays an edge
    // because the report is gated on the latch, not on the count stopping. Called only for a
    // DISCOVERED node
    // whose L3 node id names a module — a status poll, a slot map and an enrolment probe all carry
    // a BACKPLANE address there (trunk §5/§8), and backplane health is link::HealthTracker's,
    // forwarded, not derived (on_notice()).
    //
    // What recovery here does NOT need is a separate "is its backplane up again?" test: an answer
    // only the module could have produced exists only because that module's backplane bridged it
    // (trunk §8), so `Alive` is evidence about both (proved by construction from the addressing
    // rule). What it DOES need is that `Alive` really is such an answer, which is
    // classify_module_answer()'s whole job — a bridged ERR_BUSY is the bridge answering for a
    // module it never reached, and is not one.
    void note_module_outcome(uint8_t node_id, NodeRecord& node, ModuleEvidence evidence,
                             uint64_t now_us);
    // trunk §7's one time-only module transition (SUSPECT -> OFFLINE), the module-level twin of
    // link::HealthTracker::tick(). Once per superframe from open_superframe(), reading
    // kModuleOfflineAfterSuspectUs against NodeRecord::suspect_since_us. It has to be a tick
    // rather than a step of the failure path: a module that has stopped answering is issued no
    // further request once its discovery and demand work are done, so no outcome of its own could
    // ever notice that its dwell in SUSPECT had run out.
    void tick_node_liveness(uint64_t now_us);
    // R-03's cascade: every in-use module behind `backplane_addr` is unreachable the moment that
    // backplane is, independent of its own consecutive_failures — a node behind an unreachable
    // backplane cannot be answering whatever its own counter says. `addr == kBusAddr` (0, the
    // bus-level notices' own address, trunk §5) means EVERY in-use module, which is what a
    // declared bus fault reports.
    void degrade_nodes_behind(uint8_t backplane_addr, bool to_offline);
    // The cascade's INVERSE, on link::Notice::RECOVERED for that backplane, and spec US5 AS5's
    // only route back for a module that never failed on its own account: this engine issues no
    // module-addressed traffic of its own once a module's discovery and demand work are done, so
    // without this a module degraded purely by its backplane stays reported OFFLINE until the
    // APPLICATION happens to submit a parameter operation. Restores (and reports NodeRecovered
    // for) only the modules behind `backplane_addr` whose own consecutive_failures never reached
    // TRUNK_suspect_after_failures — R-03's "recovers only when both its backplane and its own
    // polling say so", read as: its backplane now says so and its own polling never said
    // otherwise. A module that condemned itself answers for itself.
    void restore_nodes_behind(uint8_t backplane_addr);
    // One module's step of that cascade, and of nothing else. MONOTONE: a healthy module is
    // latched suspect, a suspect one offline, and neither latch is set twice; what is REPORTED is
    // report_node_health()'s, which is what makes the application never see NodeOffline for a
    // module it was never told was suspect — even when the §8a ring refused the NodeSuspect
    // (#1066) — and a standing condition re-observed by a later notice enqueue nothing new.
    void degrade_node(NodeRecord& node, uint8_t node_id, bool to_offline, uint64_t now_us);
    // #1066 / spec FR-022: the ONE place NodeSuspect, NodeOffline and NodeRecovered are enqueued
    // for a module. Brings what the application has been TOLD (NodeRecord::reported_suspect /
    // reported_offline) towards the latched state (suspect_or_worse / offline), one accepted
    // report at a time and in trunk §7's order — NodeRecovered first if an episode the application
    // was told of has closed, then NodeSuspect, then NodeOffline — and stops at the first one the
    // ring cannot take, so that report stays OWED instead of being latched as delivered. Called
    // identically from the transition itself and from the per-superframe re-offer: there is no
    // state in which a report is enqueued one way and not the other. Offers nothing while the
    // node's presence event is owed (#1461), so the application is told of a module before it is
    // told anything about that module's health.
    void report_node_health(NodeRecord& node, uint8_t node_id);
    // The one push site of the three kinds, and the reason an owed report costs no drop count:
    // pushes ONLY into a ring with room, so §8a's counters never move for a notice that is still
    // coming (#1061/#1066; see dropped_lifecycle_deliveries()). False = still owed.
    bool offer_node_health(const LifecycleEvent& ev);
    // Once per superframe from open_superframe(): report_node_health() for every module whose
    // reported state differs from its latched one. A no-op whenever the ring had room for every
    // transition when it happened.
    void reoffer_node_health();
    // Closes the bracket on every deferred module silence behind `backplane_addr` (the flags
    // complete_request() sets), on that backplane's OWN next transaction outcome. `answered` is
    // that outcome: true charges each held silence to its module as `Unreachable` — the bridge
    // answered for itself either side of a silence while producing nothing for its slot, which
    // trunk §8 leaves no room for — and false charges them to the trunk address instead
    // (BackplaneRecord::held_silences), never to both (#1351). Not called for an outcome trunk §7
    // calls neither an answer nor a failure. Also records `answered` as
    // BackplaneRecord::own_transaction_answered, which is the OTHER half of the bracket for the
    // next silence. Takes the record by reference because its caller has already resolved the
    // index; `backplane_addr` is still needed, to select the modules behind it.
    void settle_bridged_silence(uint8_t backplane_addr, BackplaneRecord& backplane, bool answered,
                                uint64_t now_us);
    // What an ANSWERED module-addressed transaction's response proves about the module, judged
    // against the REQUEST it answers (`kind`, `request_opcode`) as well as its own bytes. The three
    // outcomes and their reasons are at the definition; those that matter to a reader here are:
    //
    //   * An answer under any opcode but the request's own or ERROR is evidence of nothing
    //     (protocol-l3 §3/§3.1, #1396).
    //   * ERR_BUSY is never a failure AND never proof of life. trunk §8 makes it the answer a
    //     backplane returns instead of reaching the module, so it is the BRIDGE's answer about
    //     itself. Counting it would report a healthy-but-loaded rig's modules unreachable
    //     (CLAUDE.md rule 6 makes it the correct answer rather than a stall); clearing a delivered
    //     NodeOffline on it would tell the application a dead module is live again.
    //   * ERR_UNKNOWN_TARGET is a failure only for a request that names no parameter and no
    //     channel. protocol/omgp-protocol.yaml defines 0x03 as "unknown param/channel", so a
    //     module answers it itself for a parameter it never declared; trunk §8 ALSO offers it as
    //     the bridge's answer "for a slot with no live module". For IDENTIFY, READ_DESC and
    //     GET_EVENT only the second reading exists.
    //
    // The consequence this leaves open — a bridge answering ERR_BUSY for ever keeps a module's
    // count wherever it stood — is docs/OPEN-QUESTIONS.md's unbounded-busy question (2026-09-06
    // "#110 F1b", trunk §10.5, #157) and is not decided here.
    //
    // TOTAL for any bytes (CLAUDE.md rule 7): nothing here indexes a payload by hand, so an
    // arbitrary message decodes to Inconclusive rather than over-reading.
    ModuleEvidence classify_module_answer(TxKind kind, uint8_t request_opcode, const uint8_t* resp,
                                          size_t len) const;
    // One lifecycle event naming one node and nothing else — the shape every presence and liveness
    // report in this engine takes. Collapses the five-line LifecycleEvent{} + kind + node_id +
    // enqueue sequence the forwarding and cascade paths would otherwise repeat eleven times.
    void report(LifecycleKind kind, uint8_t node_id);
    // #1534 (maintainer ruling 2026-12-29): counts the outstanding transaction's answer towards, or
    // against, its backplane's answer fault, and reports the fault's start and end. `ev` is
    // complete_request()'s copy, wiped if the answer was `refused`. Reads and writes no health
    // state, so it can neither degrade nor recover anyone (by construction).
    void note_answer_fault(TxKind kind, const link::MasterEvent& ev, bool refused);
    // Whether the host can use `response` as an answer to the outstanding request: a readable
    // ERROR, or, for a backplane's own status poll and slot map, a payload that decodes. Total for
    // any bytes: it reads them only through the l3 codecs (CLAUDE.md rule 7).
    bool answer_usable(TxKind kind, const link::FrameFields& response, uint8_t& node_id) const;

    // --- parameter reporting (spec FR-023/FR-024, protocol-l3 §3.1) -------------------------

    // Splits one answer to a parameter request into its payload. protocol-l3 §3/§3.1: an answer
    // is a RESPONSE (flags bit0 set) carrying either that request's own opcode or OP_ERROR.
    // Returns true, with `out_payload` set, only for the former; for everything else it returns
    // false and fills `out_result` with the not-ok ParamResult that answer means — an ERROR's
    // own code, read only through l3::decode_error_resp, and kParamFailureNoErrorCode for an
    // undecodable message, a message that is not a response, an unexpected opcode, or an ERROR
    // whose code this protocol version does not allocate. TOTAL for any bytes: nothing here
    // indexes a payload by hand (R-02 keeps every payload byte behind l3/l3_payload.hpp), so an
    // arbitrary message cannot over-read.
    bool param_answer_payload(const uint8_t* resp, size_t len, uint8_t expect,
                              l3::Bytes& out_payload, ParamResult& out_result) const;
    // The answer to a GET_PARAM for (`param_id`, `scope`) as the ParamResult FR-024 delivers:
    // ok with the value only for a GET_PARAM response whose own param_id and scope MATCH the
    // request (protocol-l3 §3.1 echoes both back), never for an answer to a different question.
    ParamResult decode_get_answer(const uint8_t* resp, size_t len, uint8_t param_id,
                                  uint8_t scope) const;
    // The answer to a SET_PARAM. protocol-l3 §3.1: a success response carries an EMPTY payload
    // (acceptance) and failures arrive as ERROR, so ok means "accepted" and carries no value.
    ParamResult decode_set_answer(const uint8_t* resp, size_t len) const;
    // FR-023/FR-024's single reporting point for a parameter transaction that has concluded,
    // however it concluded: a Get's outcome is always a ParamResult tagged with its request id
    // (R-10, data-model.md §8), a Set's FAILURE is a LifecycleKind::ParamSetFailed naming the
    // parameter and the reason (§7), and a Set's success is silent — a Set carries no request
    // id to tag anything with (§6). Reads the outstanding transaction's own correlation state
    // (tx_param_id_/tx_request_id_ below), so it is called only from complete_request().
    void report_param_outcome(TxKind kind, const ParamResult& result);
    // FR-023/FR-024's report for a queued operation the drain loop DISCARDS before it ever
    // becomes a transaction — its node's slot emptied under it (FR-010), or its request would
    // not encode. Same two shapes as report_param_outcome(), carried by the ITEM rather than by
    // the tx_* state (which belongs to another transaction entirely), and always a failure with
    // kParamFailureNoErrorCode: no node answered, so there is no L3 code to report. The Get arm
    // is also what returns the item's request id to R-10's pool, via its delivery.
    //
    // Returns whether the report was TAKEN. False means the §8a ring it belongs on has no room for
    // it (for a Set's, lifecycle_admissible(ParamSetFailed), which the reserve makes false before
    // the ring is full), and nothing was counted in dropped_deliveries_: a drop burst (one
    // departure strands up to LIMIT_max_nodes items, all discarded inside one run_superframe()
    // call) would otherwise aim more reports at a shared, LIMIT_max_nodes-deep ring than it can
    // hold, and no application drain cadence could create room mid-burst. The caller carries the
    // item over instead.
    bool report_param_dropped(const ParamOpItem& item);

    // --- the descriptor cache (spec FR-008, R-12) -------------------------------------------

    // The entry keyed by (module_type, desc_len, desc_crc), complete or still filling, or null.
    DescriptorCacheEntry* find_descriptor(uint8_t module_type, uint16_t desc_len, uint16_t crc);
    // A never-used entry if there is one, else one no node still points at — by refcount OR by
    // key, see the function's own note — reset and keyed. Null when every entry is spoken for:
    // R-12's graceful degradation, not a crash.
    DescriptorCacheEntry* claim_descriptor(uint8_t module_type, uint16_t desc_len, uint16_t crc);
    // Whether any node is currently READING the descriptor this entry is keyed to, which is the
    // half of "still pointing at it" the refcount cannot see (a reader holds no refcount).
    bool descriptor_has_reader(const DescriptorCacheEntry& entry) const;
    // Resets `entry` and keys it to (module_type, desc_len, crc); returns it. The one place a
    // claim's bookkeeping lives, so both of claim_descriptor()'s passes key an entry identically.
    DescriptorCacheEntry* key_descriptor(DescriptorCacheEntry& entry, uint8_t module_type,
                                         uint16_t desc_len, uint16_t crc);
    // Frees an entry whose read did not end in an admitted descriptor. Every such path comes
    // through here; what becomes of the filler is the caller's business. A node waiting on it finds
    // no entry for its key and starts again from IDENTIFY (resume_desc_read()).
    void discard_descriptor(DescriptorCacheEntry& entry);
    // Discards the entry `node_id` is filling, if it is filling one.
    void abandon_fill(uint8_t node_id);
    // True when `entry`'s filler may be sent nothing however long a waiter waits, so that
    // protocol-l3 §4's budget does not bound the wait: its backplane is SUSPECT or OFFLINE (#1352
    // holds its demand). Also true of an entry with no filler, which this engine does not leave
    // behind (every path that ends a fill completes the entry or discards it; a control on the
    // current contents of core/, not a guarantee), so that no waiter would wait on one for ever.
    bool filler_unreachable(const DescriptorCacheEntry& entry) const;
    // Attaches `entry` to every node still waiting on it, each reaching Discovered and
    // enqueueing its own NodeDiscovered / NodeRediscovered (spec FR-017, data-model.md §7).
    void attach_descriptor(DescriptorCacheEntry& entry);
    void release_descriptor(NodeRecord& node);
    void mark_discovered(NodeRecord& node, uint8_t node_id, const DescriptorCacheEntry& entry);
    // #1461: offers a Discovered node's presence event to the §8a ring and records the answer: an
    // accepted one marks the id as known to the application (NodeRecord::ever_discovered), a
    // refused one is counted and left owed (presence_owed). mark_discovered() makes the first
    // offer, reoffer_presence() every later one.
    void offer_presence(NodeRecord& node, uint8_t node_id);
    // Once per superframe from open_superframe(), ahead of reoffer_node_health(): offers each owed
    // presence event again, and only into a ring with room, so a re-offer is never counted.
    void reoffer_presence();

    // data-model.md §9 / R-11: this target's own measured cost if it has one, else the
    // worst-case wire time at the rate now in use — never a fixed per-item constant.
    uint64_t cost_estimate(uint64_t last_measured_us) const;
    // Whether a demand item costing `estimate` may be scheduled into what is left of this
    // superframe. See run_superframe()'s note for the first-item exception.
    bool admit_demand(uint64_t estimate) const;
    // --- demand drain and demotion (spec FR-004/FR-005/FR-020/FR-025/FR-027/FR-028) -------

    // One pass of one ring, in R-07's order. Each returns the same tri-state the discovery
    // passes use: nothing queued for it, a request issued, or the budget / link::Master
    // refusing — which ends the demand phase and carries every unsent item over.
    Resume drain_events(uint64_t now_us);
    Resume drain_params(uint64_t now_us);
    // The channel-switch ring (data-model.md §6's fourth item kind, core_types.hpp), drained
    // AHEAD of all three of R-07's rings. WHY FIRST, and what that does and does not rest on
    // (CLAUDE.md rule 11): FR-020 orders event drains ahead of parameter sets and descriptor
    // chunks and says nothing about a channel switch, so the position is this engine's choice,
    // argued and not derived. A switch is a direct application request whose latency a player
    // hears (docs/omgp-spec-v0.7.md §7's mute/switch/settle/un-mute sequence runs with the path
    // muted) and whose window is already being spent by FR-012's deadline — every superframe it
    // waits is a superframe of its own settle budget gone.
    //
    // WHAT BOUNDS IT. The ring holds at most one item per node and the ENGINE never re-queues one
    // (no re-issue policy — §3.2): both by construction. That bounds what it holds at one instant,
    // not its REFILL. A refusal clears the switch at once (#1123), so an application that asks
    // again on every ERR_BUSY refills the slot as fast as this drain empties it, and an earlier
    // version of this note was wrong to conclude that the ring cannot starve those behind it.
    // Hence the YIELD (#1431, ruling 2026-12-26, "Maintainer rulings on eight open design choices",
    // item 5): after a refusal, that module's next switch is passed over while the event that would
    // go out in this demand phase (next_event_order(), and not deferred by the FR-020 floor) was
    // already queued at the refusal. A later event does not hold it (ruling 2026-12-27,
    // "Maintainer rulings on five design choices", item 4). With no such
    // event it is not passed over. Any other module's switch goes out ahead of a queued retry at
    // most ONCE, turns apart (#1352): once that module has sent one, its next stays behind
    // (switch_sent_before). Since #1535 that holds for ANY queued switch, not only for a retry.
    //
    // AFTER A SWITCH THAT WAS NOT REFUSED (#1535, ruling 2026-12-28): the module's next one is
    // passed over while an event would go out in this demand phase and none has been drained since
    // the last one was sent. So between two switches of one module at least one event goes, if one
    // can (by construction), FR-020 floor superframes apart. A switch that SETTLED never waits for
    // this: its CHANNEL_SETTLED was read by an event drain. One that TIMED OUT may.
    //
    // AFTER ANY SWITCH, REFUSED OR NOT (#1571, ruling 2026-12-29): the module's next one is passed
    // over while an IDENTIFY, a descriptor chunk or a parameter operation can go out and none has
    // since the last one was sent. So between two switches of one module at least one such item
    // goes, if one can and fits in what is left of the superframe (by construction). One that does
    // not fit leaves the slot to the switch and is still owed, as in #1511's turns. Which one is
    // issue_non_event_demand()'s choice. It goes ahead of the event ring too, because it is what
    // the switch waits for; a switch that waits for an event, or behind an older switch, does not
    // ask for it. Demonstrated by `#1571: modules that are asked for another switch the moment one
    // ends ...`, for the arms it lists. Not in a turn (#1352). NOT claimed: a bound on one module's
    // discovery. With N modules looping it gets one item for every N switches at worst.
    //
    // THE BOUND ON A RETRY'S WAIT, from its acceptance and while its module is reachable: at most
    // one demand item for each event queued at the refusal, one for each other module, ONE event
    // more (#1535, below), ONE item of other work (#1571, below), and the turns of unreachable
    // modules, at most one in 10 superframes
    // (#1352). By construction. While it is queued, a demand phase is a turn, or sends another
    // module's switch (once each), or sends the retry, or finds that the oldest reachable switch
    // gives way and sends the event it gives way to, or sends #1571's one item. One, because it
    // ends every module's wait for such an item, and a module that sends again after it stays
    // behind this retry and asks for nothing. If this retry is held behind an older RETRY,
    // its own refusal came after the older one's, so the event was queued at both. If it is held
    // behind an older switch that was not refused (a demoted module's), that one can give way to an
    // event queued after this refusal. That happens once: the drain ends every module's #1535 wait
    // at once, and a module that sends again after it stays behind this retry. Demonstrated by
    // `#1535: a retry held behind a demoted module's switch ...`. The fallback pass
    // (issue_demand()) is not reached. A phase that sends nothing for want of budget ends the
    // superframe, and the next one's first item always fits. FR-028 changes the order of these and
    // not their number. Checked by `#1431: the bound on every retry's wait ...` and, with turns, by
    // `#1431/#1352: turns add at most themselves ...`, for what they list. A module released and
    // enrolled again counts as another module, each time.
    //
    // WHILE THE RETRY'S OWN MODULE IS UNREACHABLE (#1352) that count stops: the retry is held,
    // holds nobody else back (oldest_queued_switch()), and goes out in a fallback or a turn. In
    // both it still gives way to an event queued at the refusal that would go out in that same
    // pass; in a turn that is its own module's alone, so the turn is spent on that module either
    // way. That costs a retry one more round of its module's three kinds of demand: a turn within
    // 6N turns and not 3N, for N such modules, by construction. A module behind a down backplane
    // gets no turns, so its retry has no bound until the backplane is back.
    //
    // WHAT IS NOT BOUNDED: a demoted module's event waits for the others' events (FR-028), however
    // many come. Until #1535 modules whose switches kept timing out were also served ahead of every
    // event, and of a demoted module's switch, for ever.
    //
    // THE REFILL. A retry that goes ahead of an event is refused with that event queued, so the
    // module's next retry gives way to it. While the event is the next one out and can be sent,
    // each looping module therefore sends at most one switch ahead of it, but for FR-020 floor
    // superframes, in which no switch gives way to an event (measured without the floor, with 2 and
    // with 111 looping modules). At most one of #1571's items goes ahead of it besides, outside
    // those superframes: a module that sends after the event is queued gives way to the event
    // first.
    //
    // #1431's and #1535's yields are to the EVENT. A floor superframe defers the event ring
    // behind the non-event work, so a switch passed over for it there would be overtaken by a
    // descriptor chunk, an IDENTIFY or a parameter set, and #1571 allows that once. Hence the
    // floor is part of the yield's own test, and the retry's wait is bounded in superframes as well
    // as in drains (`#1431/FR-020: a retry is not passed over in a floor superframe ...`).
    //
    // The floor's own inputs are untouched: a pending switch is not counted in
    // non_event_demand_pending(), which would defer events for work the floor does not arbitrate.
    // `other_work_first`, when given, is set if a switch was passed over for #1571's rule; null
    // switches that rule off (a turn, or no such work that can be sent).
    Resume drain_channel_switches(uint64_t now_us, bool* other_work_first);
    // The EventDrainItem::order of the item drain_events() would issue in this pass or turn, budget
    // aside, or UINT64_MAX when there is none: the same order and the same tests, read-only.
    // #1431's yield asks this together, outside a turn, with event_floor_defers(), so a switch
    // never waits for an event that is not going to be sent.
    uint64_t next_event_order(uint64_t now_us) const;
    // The ChannelSwitchItem::order of the oldest queued switch that can still be sent and is not
    // held as unreachable (#1352), or UINT64_MAX when there is none. Read-only, over the whole
    // ring.
    uint64_t oldest_queued_switch() const;
    // Brings to the head of `ring` the first of its `window` leading items whose target is neither
    // demoted (FR-028) nor unreachable (R-07's #1352 amendment); failing that, the first whose
    // target is only demoted; failing that, leaves the head where it is. One pass over the window,
    // so it terminates whatever the ring holds (by construction). Both are PRIORITY, not
    // exclusion: an item passed over keeps its turn and its order among the others passed over,
    // and a ring with nothing better keeps its original head.
    //
    // Called once per iteration of each drain loop, not once per drain: an item the loop drops or
    // steps over would otherwise expose whatever stood behind it. `window` is how many items that
    // loop has not inspected yet, so one it stepped over is not brought forward again.
    //
    // The window starts at place `first`, which is where the choice goes: the switch ring keeps the
    // retries it has passed over in front of it (#1431), and they are not looked at again.
    template <typename Ring_>
    void rotate_past_deferred(Ring_& ring, size_t window, size_t first = 0);
    // True while this node, or the backplane bridging for it, is demoted.
    bool target_demoted(uint8_t node_id) const;
    // True while a demand item for this node would only spend trunk §7's retry window: the node is
    // SUSPECT or OFFLINE itself (R-03), or its backplane is. Total for every uint8_t (rule 7).
    bool target_unreachable(uint8_t node_id) const;
    // The two halves of that answer. The second is true only while the backplane is up: the module
    // no poll of its backplane will bring back, which is the one owed a turn.
    bool bridge_unreachable(const NodeRecord& node) const;
    bool unreachable_on_own_account(uint8_t node_id) const;
    // Whether the item rotate_past_deferred() left at the head must stay in its ring: its target
    // is unreachable — so nothing better is queued in THIS ring — and either this superframe has
    // already issued demand traffic, or issue_demand() is still on its first pass, where every
    // ring and the recovery sweep are offered the slot for a reachable target before any ring's
    // fallback is (red team PR #1527 round 2, finding 1: answering on demand_issued_ alone made
    // the fallback per ring, so the first all-unreachable ring consulted took the slot a later
    // ring's reachable item wanted). During a turn (issue_unreachable_turn()) it is everything but
    // the turn's own module that must stay. An unreachable target is served only as a superframe's
    // FIRST demand item, which bounds an outage to one such transaction per superframe across all
    // four rings and the descriptor recovery sweep, each of which asks this before issuing for such
    // a target.
    // Holding is per TARGET and never per pass: a pass withheld on an unreachable target's account
    // would strand every node it is the only route for (US1 AS3; red team PR #1527, finding 1).
    bool held_as_unreachable(uint8_t node_id) const;
    // spec FR-028's "fair share of the superframe budget": the superframe PERIOD divided by
    // the number of targets a superframe must serve — the status polls it carries (FR-002 as
    // amended: min(enrolled, P), #1127) plus the demand slot (FR-004). Depends on enrolment and
    // the rate in use alone, so
    // it is the same number whatever order this superframe's traffic went out in and whatever
    // cadence the caller used, which SC-005's determinism needs.
    //
    // NOT tasks.md's parenthetical "the remaining demand budget divided by the number of
    // targets currently competing for it": MEASURED on the benchmark rig, three mandatory polls
    // leave ~420 us of the 2000 us period, so that divisor puts the share at ~35 us with twelve
    // targets queued — below every transaction this trunk can perform, which would demote the
    // whole rig for being busy. Argued in docs/OPEN-QUESTIONS.md 2026-10-08, with the numbers.
    //
    // FLOORED at kMinFairShareUs (core_engine.cpp), scaled to the byte time of the rate in use:
    // the quotient shrinks with enrolment and the rate where a transaction's cost does not
    // follow it, so below the floor a HEALTHY rig demotes every backplane for answering
    // normally. Same entry, superseded by the later 2026-10-08 one that records the floor; the
    // rate scaling by docs/OPEN-QUESTIONS.md 2026-12-23 (#1127).
    uint64_t fair_share_us() const;
    // Charges one completed, ANSWERED transaction's measured duration against the share in force
    // for the superframe that issued it, and demotes or recovers the target accordingly. Not
    // called for a transaction that failed: what elapsed then is trunk §7's retry and timeout
    // window, not that target's cost (see complete_request()).
    void account_overrun(uint64_t duration_us, TxKind kind);
    // Records one charge event in the target's window and applies FR-028's rule to it: demoted on
    // N overruns within its last M charges, cleared by an honest charge that leaves fewer
    // than N there (data-model.md §9; N and M are core_engine.cpp's own constants).
    void set_demoted(uint8_t id, bool is_backplane, uint8_t& consecutive, uint8_t& history,
                     bool& demoted, bool over);

    link::Master master_;
    link::HealthTracker health_; // constructed with (clock, *this) — R-03
    Clock& clock_;
    CoreCallbacks callbacks_;

    NodeRecord nodes_[LIMIT_max_nodes];
    BackplaneRecord backplanes_[ADDR_backplane_max - ADDR_backplane_min + 1];
    // R-12's own stated descriptor-cache capacity, not a protocol value: there is no
    // `descriptor_cache_entries` symbol in protocol/omgp-protocol.yaml to reference, and the 32s
    // the generated header does define (TRUNK_escape_xor, TLV_PARAM, OP_BP_SLOT_MAP,
    // ADDR_module_i2c_base) are unrelated coincidences. The suppression has to sit on the line
    // itself — tools/check_embedded.py matches `// literal-ok:` per line, not per block.
    DescriptorCacheEntry descriptors_[32]; // literal-ok: R-12's capacity (see note above)

    // R-07 demand rings, drained in this fixed order once T029 lands the loop:
    Ring<EventDrainItem, LIMIT_max_nodes> event_queue_;
    // The EventDrainItem::order the next queued event gets (#1431). From 1, so that the mark a
    // refusal takes from it is never 0, which means "not refused".
    uint64_t next_event_order_ = 1;
    Ring<DescChunkItem, LIMIT_max_nodes> desc_queue_;
    Ring<ParamOpItem, LIMIT_max_nodes> param_queue_;
    // The fourth demand ring (core_types.hpp's ChannelSwitchItem), drained AHEAD of those three —
    // see drain_channel_switches() for why, and for what bounds it. Sized like the others and for a
    // stronger reason: the ring holds at most one item per node
    // (forget_queued_switch(), called by the only writer before it pushes), and there are fewer
    // module ids than LIMIT_max_nodes entries, so QueueFull is unreachable through this engine's
    // own API — PROVED BY CONSTRUCTION from those two, not a control on the refusal. The status
    // exists because the ring's contract has it.
    Ring<ChannelSwitchItem, LIMIT_max_nodes> channel_queue_;
    uint64_t next_switch_order_ = 0; // the ChannelSwitchItem::order the next one gets (#1431)
    // Advanced by every GET_EVENT that goes on the wire (#1535). From 1, so that a module's mark
    // taken from it is never 0, which means "none".
    uint64_t event_turn_ = 1;
    // The same for every IDENTIFY, READ_DESC and parameter operation (#1571), one sent in an
    // unreachable module's turn included.
    uint64_t other_work_turn_ = 1;

    // R-10's id pool, one flag per ParamRequestId: in use from get_param() until the result is
    // delivered or its delivery refused. Sized by the ring's capacity, which is also the id space
    // (core_types.hpp's static_assert), so every id a first-free scan can return is addressable
    // here.
    bool request_id_used_[LIMIT_max_nodes];

    // The receiver rule's discard counters (#158): one per trunk address 0x00..0x0F (trunk §5) and,
    // as the LAST entry, the bus-level one for a src outside that range. Fixed size, allocated with
    // the engine and never resized (CLAUDE.md rule 5). One array rather than a table plus a
    // separate counter so the index that selects the bus-level entry IS the table's end: no
    // comparison at that edge can then write past it.
    static constexpr size_t kTrunkAddrCount = static_cast<size_t>(ADDR_backplane_max) + 1u;
    uint32_t discarded_responses_[kTrunkAddrCount + 1u] = {};
    // The addressee rule's refusals (#1356), laid out the same way.
    uint32_t misaddressed_answers_[kTrunkAddrCount + 1u] = {};

    // Pending-delivery rings (data-model.md §8a, R-04 correction): run_superframe()'s producers
    // enqueue, drain_callbacks() is the only reader.
    Ring<LifecycleEvent, LIMIT_max_nodes> pending_lifecycle_;
    Ring<ParamResultDelivery, LIMIT_max_nodes> pending_param_results_;
    uint32_t dropped_deliveries_ = 0;
    uint32_t dropped_lifecycle_deliveries_ = 0;    // #1061: the lifecycle ring's share
    uint32_t dropped_param_result_deliveries_ = 0; // #1061: the param-result ring's share
    uint32_t suppressed_param_reports_ = 0;        // #1355
    // #1355: true when ev.node_id is in use by an enrolment other than ev.failed_generation.
    bool reassigned_since(const LifecycleEvent& ev) const;

    // The engine-owned detail arena LifecycleEvent::module_event_detail points into
    // (core/core_types.hpp's LIFETIME block, docs/OPEN-QUESTIONS.md 2026-09-27's recommendation,
    // implemented by T039). l3::GetEventResp::detail is a view into link::Master's receive buffer,
    // valid only until the next poll() (link/master.hpp:16-23), while a queued ModuleEvent is
    // delivered arbitrarily later by drain_callbacks() (FR-021) — so the bytes are COPIED here on
    // enqueue, and only the copy is ever handed to the application.
    //
    // Sized to pending_lifecycle_'s own capacity and handed out round-robin, which is what makes
    // "no live pending event's bytes can be overwritten" true BY CONSTRUCTION rather than by a
    // rate argument: a slot is consumed only by an enqueue that SUCCEEDED, and the bytes are
    // written only when lifecycle_admissible(ModuleEvent) says the enqueue will. For the cursor to
    // return to a slot still held by a pending event, LIMIT_max_nodes ModuleEvents must have been
    // accepted, that event's own included, and since the ring is FIFO and that event is still
    // queued, every later one is queued too — so the ring holds LIMIT_max_nodes events. A
    // ModuleEvent is admitted only below LIMIT_max_nodes - kLifecycleReserveSlots (§8a, #1348), so
    // the write does not happen, and at least kLifecycleReserveSlots arena rows always separate the
    // cursor from the oldest pending event's. The refusal is counted in dropped_deliveries_ like
    // any other (§8a).
    uint8_t event_detail_[LIMIT_max_nodes][kMaxEventDetailBytes] = {};
    size_t event_detail_next_ = 0;
    // drain_callbacks() state, both of them flags rather than anything the application sets:
    // which ring the NEXT delivery comes from (carried across calls — a per-call reset would
    // re-starve the second ring whenever the budget is one), and whether a drain is already in
    // progress on this stack (the re-entrancy latch). Not part of §8a's queue state.
    bool next_is_param_ = false;
    bool draining_ = false;

    SuperframeBudget budget_;

    // --- superframe plan state (trunk §6) ---------------------------------------------------
    // The superframe the plan now being executed IS. Starts at 0 and is incremented by
    // open_superframe(), so the first plan is superframe 1 and 0 means "no plan has ever run" —
    // a distinction the transcript needs, since every line carries a plan's number.
    uint32_t superframe_ = 0;
    bool superframe_open_ = false;
    Phase phase_ = Phase::Closed;
    // trunk §6 round-robin (#1127; spec FR-002 amended 2026-12-22): the backplane address the
    // Poll phase's circular scan STARTS from. Persists across superframes — moved, only when the
    // superframe's P-poll cap binds, to the address after the last one polled — so a rig above P
    // is covered in ⌈N / P⌉ superframes. Fixed-width, never allocated (CLAUDE.md rule 5).
    uint8_t poll_cursor_ = ADDR_backplane_min;
    // This superframe's progress through that scan: addresses examined (0..15) and status polls
    // issued (0..P). Both reset by open_superframe(); poll_cursor_ is not.
    uint8_t poll_scanned_ = 0;
    uint8_t polls_issued_ = 0;
    // Where the IDENTIFY scan (FR-006) starts, as an OFFSET from ADDR_module_min: advanced past
    // each id it issues for, so a node that never answers cannot hold the scan's head and starve
    // every higher id (see issue_demand()). Persists across superframes deliberately — a per-
    // superframe reset would restore exactly the starvation it exists to prevent.
    uint8_t identify_cursor_ = 0;
    // The same, for the stalled-node descriptor retry (retry_stalled_desc()): where that
    // pass starts looking, as an offset from ADDR_module_min, advanced past each id it issues
    // for. Two stalled nodes would otherwise share the fate a single cursor gives them — the
    // lower id taking every retry the budget admits — for the same reason identify_cursor_
    // exists. Persists across superframes, deliberately.
    uint8_t desc_retry_cursor_ = 0;
    // The superframe an event drain was last issued in, 0 for never — the same once-per-superframe
    // marker as event_drained_superframe. It anchors the FR-020 floor: the superframe AFTER one
    // that spent its demand slot on an event serves pending non-event work first (issue_demand()).
    // Anchored to the last drain ISSUED rather than to superframe parity so that the first event
    // after a quiet spell is never delayed — every backplane's GET_STATUS falls on one parity
    // (issue_next()), so parity alone would have cost every first drain a superframe or none.
    uint32_t event_issued_superframe_ = 0;
    // Whose turn it is at the first slot the descriptor chunks leave, discovery's or the parameter
    // ring's (#1511, maintainer ruling 2026-12-26, item 8; issue_non_event_demand()). A record of
    // who had the last turn and not a superframe number like the one above: with events pending the
    // floor leaves this pair every SECOND superframe, where "the one after yours" never comes.
    bool discovery_leads_ = false;      // in this superframe; fixed when it opens
    bool discovery_leads_next_ = false; // in the next one
    bool lead_taken_ = false;           // whether either has issued in this superframe yet
    // The discovery pass that issued last, for the alternation in issue_discovery().
    enum class DiscoveryPass : uint8_t { None, Retry, Identify };
    DiscoveryPass last_discovery_pass_ = DiscoveryPass::None;
    bool probe_issued_ = false;  // this superframe's one enrolment probe (FR-003)
    bool demand_issued_ = false; // whether the first-item exception has been spent
    // True only while issue_demand()'s SECOND pass runs — the one that releases the hold on
    // unreachable targets, reached only when the first pass offered the slot to every ring and to
    // the recovery sweep and none of them had reachable work (#1352). Not reset by
    // open_superframe(): issue_demand() clears it the moment that pass returns, so it is never
    // read outside the pass that set it.
    bool unreachable_fallback_pass_ = false;
    // Superframes opened since held demand last had a turn, while a module was unreachable on its
    // own account; holds at kUnreachableTurnSuperframes, where the turn is due (#1352). Restarted
    // only by a turn that reached the wire, so one that could not be taken stays due.
    uint8_t turn_wait_ = 0;
    // Where the next turn starts looking, as an offset from ADDR_module_min, and which of a
    // module's three kinds of demand goes first there; the second moves on each time the first
    // wraps. Both persist across superframes, as identify_cursor_ does and for its reason.
    uint8_t turn_cursor_ = 0;
    uint8_t turn_source_ = 0;
    // The module whose turn is being taken; 0, which names no module (trunk §5), at all other
    // times. issue_unreachable_turn() clears it before returning.
    uint8_t turn_node_ = 0;
    // The head of the descriptor-chunk queue, popped but not yet admitted by the budget: held
    // HERE rather than pushed back so FR-005's carry-over keeps its FIFO position (a push would
    // send it to the back, behind items queued after it).
    bool desc_held_ = false;
    DescChunkItem desc_hold_{};

    // --- the one outstanding transaction (trunk §3) -----------------------------------------
    TxKind tx_kind_ = TxKind::None;
    uint8_t tx_addr_ = 0;    // trunk address the frame went to (a backplane, §5)
    uint8_t tx_node_ = 0;    // L3 node id inside it (§8: the backplane bridges by node id)
    uint16_t tx_offset_ = 0; // ReadDesc only: the offset this chunk asked for (R-09)
    // trunk §7 ERR_BUSY budget (#157): what identifies the outstanding request as "the same
    // request" (ruling 2026-12-21: opcode and payload, not seq). Set by begin_request().
    uint8_t tx_opcode_ = 0;
    uint8_t tx_payload_len_ = 0;
    uint16_t tx_payload_crc_ = 0;
    uint64_t tx_issued_us_ = 0; // for FR-027's measurement — never a wall clock (rule 3)
    uint8_t l3_seq_ = 0;        // protocol-l3 §3: request/response correlation tag
    // ParamSet/ParamGet only: the operation this transaction carries, kept so its answer can be
    // matched to the request that asked for it (protocol-l3 §3.1 echoes param_id and scope back)
    // and so its outcome can be reported against the right request id (R-10). One transaction at
    // a time (trunk §3), so one set of fields rather than a table; written by drain_params() when
    // the request actually goes out, read by complete_request() when it concludes.
    uint8_t tx_param_id_ = 0;
    uint8_t tx_param_scope_ = 0;
    uint8_t tx_param_generation_ = 0; // #1355
    ParamRequestId tx_request_id_ = 0;
    // The rate this engine last put on the wire, so a probe handed out at the SAME rate does
    // not call link::Master::set_bit_rate() and count a rate change that did not happen.
    uint32_t wire_rate_ = TRUNK_bit_rate;
    uint8_t request_buf_[LIMIT_max_l3_message] = {};

    // The transcript sink (T023). Two null pointers and one null test per begin_request() is
    // the WHOLE cost when nothing is installed — stated precisely rather than as "costs
    // nothing": the branch is emitted, and this is not an #ifdef, deliberately, so the native
    // and ESP-IDF builds compile the identical core/ sources (CLAUDE.md rule 10).
    TranscriptFn transcript_ = nullptr;
    void* transcript_ctx_ = nullptr;
};

} // namespace core
} // namespace omgp
