// OMGP host-core — CoreEngine implementation. See core/core_engine.hpp for the contract, the
// dependency-surface ruling (research.md R-02) and the stated divergences.
// trunk §6: run_superframe() walks one superframe's plan — status polls, demand items, one
// enrolment probe, in that order; trunk §7's retry/timeout/health rules live in link/, which
// this file never reaches past (core/ sees no frame byte). protocol-l3 §3/§3.1 is the message
// vocabulary encoded here; §4 the descriptor TLV bytes the cache holds verbatim.
// Makes tests/unit/test_core_callback_queue.cpp (T014), tests/unit/test_core_discovery.cpp
// (T017) and tests/unit/test_core_params.cpp (T026) pass.
#include "core/core_engine.hpp"

#include "l3/l3_descriptor.hpp"
#include "l3/l3_header.hpp"
#include "l3/l3_payload.hpp"

namespace omgp {
namespace core {
namespace {

// research.md R-09, corrected 2026-09-21: the largest READ_DESC chunk the protocol can carry is
// what is left of LIMIT_max_l3_payload after the response's own `u16 offset, u8 len` head
// (protocol-l3 §3.1). Derived from the symbol, never restated — the number has already moved
// once (61 -> 56) when max_l3_payload split from max_l3_message.
constexpr uint8_t kDescChunkMax = static_cast<uint8_t>(LIMIT_max_l3_payload - 3);

// spec FR-028's "consistently" is a WINDOWED count — N overruns within the last M — by the
// maintainer ruling of 2026-12-22 (docs/OPEN-QUESTIONS.md, "Maintainer rulings on the f3-core
// backlog", item 14; research.md R-11, data-model.md §9). The ruling gives the shape and not the
// numbers, so both are THIS ENGINE's choice, argued in docs/OPEN-QUESTIONS.md (2026-10-08 for N,
// 2026-12-26 for M): core/ constants rather than YAML limits, because this is a scheduling
// policy with no protocol meaning — nothing on the wire depends on it and no other
// implementation has to agree about it (CLAUDE.md rule 1 governs the protocol, not this). Not
// spec symbols, so NOT read from the generated header (rule 4 forbids restating a spec
// constant, which these are not).
//
// N. Three, by analogy with trunk §7's TRUNK_suspect_after_failures: long enough that one
// expensive answer does not deprioritise a target, short enough that a standing overrun is acted
// on within a handful of superframes.
constexpr uint8_t kDemoteAfterOverrunSuperframes = 3;
// M, in CHARGE EVENTS of the target itself (see account_overrun()): a backplane's GET_STATUS on
// alternate superframes, a node's completed demand transactions. Not superframes, for either arm.
// Five is the smallest window that catches strict alternation (over, honest, over, honest, over:
// three in five), and the smallest is wanted because a longer one demotes a target for overruns
// further apart. Four already catches the oscillator of issue #1322, which spends one honest
// answer in three. Pinned from both sides: `FR-028: the overrun count is WINDOWED` fails at four
// and `FR-028: the demotion window is bounded` at six.
constexpr uint8_t kDemoteWindowCharges = 5;
// M > N is what lets the window forgive an honest answer: at M == N the only qualifying window is
// N overruns in a row, which is the consecutive rule the ruling replaced. The upper bound is the
// width of the uint8_t history the window is read from (core_types.hpp's overrun_history).
static_assert(kDemoteWindowCharges > kDemoteAfterOverrunSuperframes && kDemoteWindowCharges <= 8,
              "FR-028: the demotion window is longer than its threshold and fits its history");

// The floor under fair_share_us(), and the same kind of constant as the threshold above: this
// engine's scheduling policy, not a protocol value, so it is not a YAML limit either.
//
// WHY A FLOOR IS NEEDED AT ALL. The share is a quotient of the FIXED period by the enrolled
// count, while a transaction's cost does not fall as more backplanes enrol — an honest
// GET_STATUS round trip costs the same whatever else is on the trunk. protocol-l3 §2 allows 15
// backplanes (ADDR_backplane_min..max), so without a floor the quotient drops below an honest
// poll from five enrolled on, and every HEALTHY backplane is then demoted for answering
// normally: FR-028's demand-priority ordering degenerates to a no-op and SC-007's `Demoted`
// stops distinguishing an expensive backplane from any backplane — on exactly the rigs big
// enough to need both (red team round 3 on PR #907, ATTACK A1).
//
// WHY THIS VALUE. MEASURED at TRUNK_bit_rate on the benchmark rigs: an honest poll costs
// 340-410 us (the spread is the slot map's payload against the status block's), and SC-007's
// protocol-legal expensive answer costs 530. The floor is set between those two — it has to be
// above the first, or honest traffic demotes, and below the second, or nothing demotes at all.
// It is CALIBRATED to measurements rather than derived from a spec symbol, which is a real
// weakness and is why both sides of it are pinned by cases instead of argued here: `FR-027/
// FR-028: a wholly HONEST rig demotes no backplane at any legal enrolled count` fails if an
// honest poll ever reaches it, and `SC-007: an expensive backplane is demoted` fails if an
// expensive one does not exceed it. A drift in either cost turns a case red rather than
// quietly stopping the share from discriminating. Recorded, with the question of whether the
// share should instead scale with the wire rate, in docs/OPEN-QUESTIONS.md (2026-10-08).
//
// SINCE #1127 (trunk §6 round-robin): the share's divisor is the polls a superframe CARRIES,
// min(enrolled, P) + 1, so at TRUNK_bit_rate it bottoms out at period / (P + 1) = 500 us and this
// floor no longer binds at any enrolment there; and fair_share_us() scales it by the byte time
// of the rate in use, which is where it now binds (the fallback rate). The "five enrolled"
// arithmetic above is the pre-#1127 divisor's, kept as the reason the value is what it is.
constexpr uint64_t kMinFairShareUs = 450;

// data-model.md §7: "node_id 0 for BusFault/BusRecovered" — the bus-level sentinel the forwarded
// notices carry, matching link/health.cpp:40's own kBusAddr one layer down (link/health.hpp:21-23:
// every bus-level notice arrives with addr 0). Not a protocol value and not an address: trunk §5
// gives 0 to the host, so it names no backplane and no module, which is exactly what makes it
// usable as "this event is about the trunk, not about a node".
constexpr uint8_t kBusNodeId = 0; // literal-ok: the data model's bus-level sentinel, not an address

// data-model.md §9 / R-11: the conservative seed for a target never yet measured — one
// worst-case frame each way at the rate now in use, plus trunk §9's turnaround and inter-frame
// gap. Deliberately pessimistic: it is what a target costs if it behaves as badly as trunk §4
// allows, and it is replaced by a real measurement the first time that target answers.
uint64_t worst_case_transaction_us(uint32_t bit_rate) {
    const uint64_t frame_us = static_cast<uint64_t>(link::kMaxWire) * link::byte_time_us(bit_rate);
    return 2u * frame_us + TRUNK_T_turn_min_us + TRUNK_T_gap_us;
}

// trunk §5: the backplane address range, 15 addresses — the rotation's modulus (#1127).
constexpr uint8_t kBackplaneAddrs =
    static_cast<uint8_t>(ADDR_backplane_max - ADDR_backplane_min + 1);

// trunk §4: one UNSTUFFED frame carrying an L3 message with `l3_payload` payload bytes — two FLAG
// bytes, the L2 header, the L3 header, the payload and the CRC.
uint64_t unstuffed_frame_bytes(size_t l3_payload) {
    return 2u + link::kHeaderLen + l3::HEADER_LEN + l3_payload + link::kCrcLen;
}

// trunk §6 "Status-poll capacity and staleness" (two-regime rule ruled 2026-12-20; spec FR-002
// amended 2026-12-22; #1127): P is "the largest count for which P status polls and the probe fit
// in T_poll at the rate in use". DERIVED here, never inlined (CLAUDE.md rule 4; §6: "derived from
// frame times at the rate in use, not asserted"), from exactly the quantities §6's own figures
// are built from: a status poll is the GET_STATUS request frame + T_turn_max + the GET_STATUS
// response frame + T_gap, a probe is the PING request frame + T_resp + T_gap, every frame
// unstuffed (§6: "measured against the reference frame encoder"). At TRUNK_bit_rate that is
// §6's 480 us and 380 us and P = 3 — pinned by `#1127/trunk §6: this suite's P oracle reproduces
// the document's own figures` against an oracle of the tests' own, and by every [rotation] case.
//
// A NOMINAL figure, not FR-027's measurement, and deliberately so: P sets how many backplanes
// share the rotation, so it has to be one number per rate for ⌈N / P⌉ to mean anything, where a
// P that moved with each answer's measured cost would make the staleness bound a property of the
// traffic instead of the scheduler. FR-027's measured budget still governs the DEMAND traffic
// that follows the polls. The choice, and what it leaves out — a BP_SLOT_MAP answer longer than
// GET_STATUS's (a backplane of more than 24 slots) costs more than this figure — are recorded in
// docs/OPEN-QUESTIONS.md (2026-12-23, #1127).
//
// NEVER BELOW ONE. At TRUNK_bit_rate_fallback the count is zero — §6: "a single status poll
// already exceeds T_poll and §7 governs" — and a superframe that carried none would leave every
// backplane unpolled at that rate for as long as it is in use; one per superframe is the most §6
// allows that still polls anything. NEVER ABOVE kBackplaneAddrs, which also bounds the loop.
uint8_t status_poll_capacity(uint32_t bit_rate) {
    // mutant-ok(equivalent, cxx_init_const): payload_bounds() overwrites it, and nothing reads it.
    uint8_t resp_min = 0;
    // GET_STATUS's response is fixed-length in the YAML (PAYLOAD_INFO), so payload_bounds()
    // cannot fail for it; LIMIT_max_l3_payload is the bound it would fall back to if it did.
    // mutant-ok(equivalent, cxx_init_const): payload_bounds() overwrites it before it is read.
    uint8_t resp_max = LIMIT_max_l3_payload;
    // mutant-ok(equivalent, cxx_init_const): payload_bounds() overwrites it, and nothing reads it.
    bool opaque = false;
    (void)l3::payload_bounds(OP_GET_STATUS, l3::Dir::Response, resp_min, resp_max, opaque);
    const uint64_t byte_us = link::byte_time_us(bit_rate);
    // Both requests carry an empty payload (PAYLOAD_INFO: GET_STATUS and PING requests are 0..0).
    const uint64_t frames = unstuffed_frame_bytes(0) + unstuffed_frame_bytes(resp_max);
    const uint64_t poll_us = frames * byte_us + TRUNK_T_turn_max_us + TRUNK_T_gap_us;
    // §6's probe cost, the two FIXED terms summed first. trunk §9 has two rates, and
    // link/health.hpp refuses any other; at both, EVERY arithmetic change the label below covers
    // leaves P at 3 and 1, and no sum lands exactly on T_poll:
    //   cxx_mul_to_div      13 / 10 or 13 / 86 bytes -> probe 251 us (ref) / 250 us (fallback).
    //   `-` on T_resp+T_gap 150 us turnaround        -> probe 280 us / 1268 us.
    //   `-` on the frame    250 - 130 = 120 us (ref); 250 - 1118 underflows (fallback), and the
    //                       guard's own sum then wraps back ABOVE T_poll (2120 > 2000), so the
    //                       loop still stops at zero and P is still 1.
    // The order matters, and is why this is not written frame-time-first as §6's prose reads it:
    // with `unstuffed_frame_bytes(0) * byte_us` leftmost, a `-` on T_resp underflows at the
    // reference rate too and the guard wraps back UNDER T_poll, yielding P = 4 — killed today by
    // `#1127/trunk §6 regime 2: above P at most P status polls ...` at N = 4, but a mutant this
    // line's label would have pre-authorised as equivalent (red-team round 4 on #1482;
    // mutate_report.py matches a label by line and mutator NAME, never by column, so one label
    // speaks for every `+` on its line). Arithmetic from the generated constants on 2026-12-26,
    // not a Mull run; a change to a timing constant or a frame length can end it.
    // mutant-ok(equivalent, cxx_mul_to_div, cxx_add_to_sub): the same P at both rates; see above.
    const uint64_t probe_us = TRUNK_T_resp_us + TRUNK_T_gap_us + unstuffed_frame_bytes(0) * byte_us;
    uint8_t p = 0;
    // mutant-ok(equivalent, cxx_lt_to_le): P is 3 or 1, so the 15-address bound is never reached.
    while (p < kBackplaneAddrs &&
           // mutant-ok(equivalent, cxx_le_to_lt): no sum equals T_poll at either rate; see above.
           probe_us + (static_cast<uint64_t>(p) + 1u) * poll_us <= TRUNK_T_poll_us) {
        ++p;
    }
    return p == 0u ? 1u : p;
}

// spec FR-023 / data-model.md §8: a not-ok ParamResult carrying `reason` and no value. One
// constructor for every failure route, so a failure can never be reported with a value left in
// it from anywhere — `value` is meaningful only when ok (§8).
ParamResult param_failure(uint8_t reason) {
    ParamResult r{};
    // `ok` is a bool, and Mull's cxx_assign_const replacement is 42: clang reads a bool back by
    // its low bit, so the mutant stores 42 and every read of `r.ok` still sees false — no
    // assertion on it can tell the two apart. DEMONSTRATED, not assumed, by the run that reports
    // this survivor (CI 45487114015): the `ok.ok = true` stores in decode_get_answer() and
    // decode_set_answer() are changed lines carrying the same mutator and are KILLED, which
    // happens only if 42 read back as a bool is false. Same mutator, same argument, already
    // ratified on link/health.cpp:701 and link/responder.cpp:320.
    // mutant-ok(equivalent, cxx_assign_const): a bool assigned false; 42 reads back false as well.
    r.ok = false;
    r.value = 0;
    r.reason = reason;
    return r;
}

// protocol-l3 §3.1 / data-model.md §10: bit (i % 8) of byte i/8, LSB first, is slot i. Reads
// false for every index the bitmap does not actually cover, which is what makes an over-claimed
// slot_count and a short bitmap harmless rather than an over-read (CLAUDE.md rule 7).
bool slot_bit(const l3::Bytes& bitmap, uint8_t slot) {
    const size_t byte = static_cast<size_t>(slot) / 8u;
    if (bitmap.data == nullptr || byte >= bitmap.len)
        return false;
    return ((bitmap.data[byte] >> (slot % 8u)) & 1u) != 0u;
}

// data-model.md §4 / R-06: BackplaneRecord::exhaustion_reported, bit `slot`. Bounded by the
// record's own array, never by a peer's slot_count — a slot index the array cannot hold reads
// false and writes nothing, the same rule slot_bit() above follows (CLAUDE.md rule 7).
bool exhaustion_reported(const BackplaneRecord& bp, uint8_t slot) {
    const size_t byte = static_cast<size_t>(slot) / 8u;
    // slot < slot_count <= LIMIT_bp_slot_map_max_slots here (reconcile_slot_map() clamps
    // slot_count before any slot is used), so byte never reaches sizeof: the >= / > boundary is
    // not reachable today. A CONTROL on that clamp, not a guarantee (CLAUDE.md rule 11).
    // mutant-ok(equivalent, cxx_ge_to_gt): byte == sizeof is unreachable behind the caller's clamp.
    if (byte >= sizeof bp.exhaustion_reported)
        return false;
    return ((bp.exhaustion_reported[byte] >> (slot % 8u)) & 1u) != 0u;
}

void set_exhaustion_reported(BackplaneRecord& bp, uint8_t slot, bool reported) {
    const size_t byte = static_cast<size_t>(slot) / 8u;
    // mutant-ok(equivalent, cxx_ge_to_gt): byte == sizeof is unreachable; see above.
    if (byte >= sizeof bp.exhaustion_reported)
        return;
    const uint8_t mask = static_cast<uint8_t>(1u << (slot % 8u));
    if (reported) {
        bp.exhaustion_reported[byte] = static_cast<uint8_t>(bp.exhaustion_reported[byte] | mask);
    } else {
        bp.exhaustion_reported[byte] =
            static_cast<uint8_t>(bp.exhaustion_reported[byte] & static_cast<uint8_t>(~mask));
    }
}

// spec FR-026 as ruled 2026-12-22 (R3, #1347): the event-flood hold belongs to (backplane, slot).
// These two are its hand-over around reconcile_slot_map()'s record resets, which are keyed to the
// node id instead: leave_event_hold() before a slot's record is cleared, take_event_hold() once a
// new record has been assigned to it. Both callers index `slot` inside the table's own bound.
void leave_event_hold(BackplaneRecord& bp, size_t slot, const NodeRecord& node) {
    if (node.event_faulted) {
        bp.event_hold_until_us[slot] = node.event_fault_start_us + kEventFaultHoldUs;
        bp.event_hold_vacant = true;
    }
}

void take_event_hold(BackplaneRecord& bp, size_t slot, NodeRecord& node) {
    const uint64_t until = bp.event_hold_until_us[slot];
    if (until == 0) {
        return;
    }
    // The start is restored, not restarted: what is inherited is the REMAINDER of the hold.
    node.event_faulted = true;
    node.event_fault_start_us = until - kEventFaultHoldUs;
    bp.event_hold_until_us[slot] = 0;
}

} // namespace

CoreEngine::CoreEngine(link::ByteWire& wire, Clock& clock, uint8_t host_addr,
                       CoreCallbacks callbacks)
    // R-02: both collaborators are owned BY VALUE — no references, no pointers, no heap.
    // R-03: `*this` is the link::HealthListener the tracker notifies. Legal here: the
    // HealthListener base subobject is fully constructed before any member initialiser runs, and
    // HealthTracker's own constructor does not notify (link/health.cpp).
    : master_(wire, clock, host_addr), health_(clock, *this), clock_(clock), callbacks_(callbacks),
      // Every table's start-of-life value is the default member initialiser declared beside the
      // field in core/core_types.hpp, so these are empty braces rather than positional lists to
      // keep in step with those structs (the idiom link/health.cpp:73-77 uses one layer down).
      nodes_{}, backplanes_{}, descriptors_{}, event_queue_{}, desc_queue_{}, param_queue_{},
      channel_queue_{}, request_id_used_{}, pending_lifecycle_{}, pending_param_results_{},
      budget_{} {
    // Discarded reads of the state this engine declares but does not yet touch — the
    // link/health.cpp:78 idiom, kept for the same reason: a private member nothing in the TU
    // references is what clang's -Wunused-private-field (in -Wall, and this project builds
    // -Werror) reports, and the contract requires these declarations to exist from T015 on.
    // PRECAUTIONARY, not measured: the native build is g++, which has no such warning. Each
    // named consumer is the task that removes its line:
    //   clock_        — T029's superframe cadence bookkeeping (every time this engine reads
    //                   today arrives as run_superframe()'s own now_us argument, rule 3)
    // event_queue_ left this list at T039, which fills it from a status poll's own event_pending
    // count (FR-015, on_status_block()); param_queue_ left it at T027, which fills it from
    // set_param()/get_param().
    (void)clock_;
}

void CoreEngine::run_superframe(uint64_t now_us) {
    // trunk §6, in order. link::Master::poll() is the only receive path
    // (specs/002-trunk-link-layer/data-model.md §4), so it runs first whatever else happens:
    // an outstanding transaction's terminal event must be applied before the plan can move on.
    const link::MasterEvent ev = master_.poll(now_us);
    if (ev.kind != link::MasterEvent::None) {
        complete_request(ev, now_us);
    }
    // trunk §3: one transaction at a time. Nothing else can be issued while one is open — and
    // busy() is already true for a transaction link::Master has merely DEFERRED to satisfy
    // T_gap, which is what keeps this engine from queue-jumping its own inter-frame gap.
    if (master_.busy()) {
        return;
    }
    if (!superframe_open_) {
        open_superframe(now_us);
    }
    if (issue_next(now_us)) {
        return;
    }
    // The plan is spent. The NEXT call opens the next superframe rather than this one doing it
    // and issuing again: one link::Master::begin() per call is what makes the transcript a
    // function of the plan and not of the caller's cadence (spec SC-005).
    // The `x = false` stores below on a bool: Mull's cxx_assign_const writes the constant 42 into
    // the byte, and clang at -O0 — the configuration tools/mutate.sh builds — reads a bool back by
    // its low bit, which for 42 is 0: the value the original stores, so no assertion separates the
    // two. That READING is DEMONSTRATED for this toolchain, not assumed, by two mutation runs
    // already recorded in this file: param_failure() above, where the same mutator on its
    // `ok.ok = true` counterparts is KILLED (CI 45487114015) — which happens only if 42 reads
    // back false — and the switch_issued store below, which SURVIVED a case that would have
    // killed it had 42 read true (CI 50766431325). Both cited from those records, not re-measured
    // here. Every target is a plain `bool` (core/core_types.hpp, core/core_engine.hpp): by
    // construction, not assumed. What the labels still mark `(assumed)` is the step no run can
    // take — an equivalent mutant has, by definition, no run that demonstrates its equivalence at
    // its own line (CLAUDE.md rule 11). This block is the long-form grounding for every `low bit`
    // label in this file (#1277).
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    superframe_open_ = false;
    // phase_ is already Closed at every `return false` of issue_next() — it is set at the top of
    // the probe phase, before anything that can return false — and nothing reads it between here
    // and the next open_superframe(), which sets it again. Proved by reading issue_next(), a
    // structural property of today's code (a control, not a guarantee).
    // mutant-ok(equivalent, cxx_assign_const): a redundant store; phase_ is already Closed.
    phase_ = Phase::Closed;
}

void CoreEngine::open_superframe(uint64_t now_us) {
    ++superframe_;
    superframe_open_ = true;
    phase_ = Phase::Poll;
    // trunk §6 round-robin (#1127): poll_cursor_ is NOT reset here — it persists across
    // superframes, which is what makes the rotation a rotation. Only this superframe's own
    // progress through it starts again.
    poll_scanned_ = 0;
    polls_issued_ = 0;
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    probe_issued_ = false;
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    demand_issued_ = false;
    // #1511: the order issue_non_event_demand() keeps for the whole of this superframe.
    discovery_leads_ = discovery_leads_next_;
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    lead_taken_ = false;
    // data-model.md §9: the period is TRUNK_T_poll_us, read from the generated header and never
    // restated (CLAUDE.md rule 4); the budget is reset to it at the start of every superframe
    // and debited by each transaction's own MEASURED duration as it concludes (FR-027).
    budget_.period_us = TRUNK_T_poll_us;
    budget_.remaining_us = budget_.period_us;
    // trunk §7's one time-only transition (SUSPECT -> OFFLINE). Once per superframe, on the
    // tracker this engine owns; the engine itself never ages anything.
    health_.tick(now_us);
    // trunk §7's one time-only MODULE transition (SUSPECT -> OFFLINE), the twin of the tracker
    // call above one layer up (R-03). Once per superframe, from the injected time source only: a
    // module that has stopped answering is issued no further request once its discovery and demand
    // work are done, so no outcome of its own could ever notice that its dwell had run out.
    tick_node_liveness(now_us);
    // #1461: an owed presence event first, because its module's owed health reports wait for it and
    // then follow in this same superframe if the ring has room for them too.
    reoffer_presence();
    // #1066: any NodeSuspect/NodeOffline/NodeRecovered the full §8a ring refused is re-offered
    // here, once per superframe, after the tick — a transition the tick has just latched was
    // already offered by the tick itself, and is re-offered only if that offer was refused.
    reoffer_node_health();
    // spec FR-026: the one place a faulted node's hold is ENDED (and the fault therefore cleared)
    // — once per superframe, from the injected time source only. It has to be here rather than on
    // the drain path: a faulted node is not drained at all, so no drain of its own could ever
    // notice that its hold had run out.
    tick_event_fault_holds(now_us);
    // spec FR-013 / protocol-l3 §3.2: the one place a channel switch's declared settling time is
    // noticed to have elapsed — once per superframe, from the injected time source only. Here for
    // the same reason as the two ticks above: the module ANSWERED its SELECT_CHANNEL (§3.2's
    // acceptance), so the engine has no further transaction of its own on that node whose outcome
    // could notice the window running out.
    tick_switch_timeouts(now_us);
    // #1352: after the ticks above, so it counts what this superframe's demand phase will see.
    tick_unreachable_turn();
}

bool CoreEngine::issue_next(uint64_t now_us) {
    // trunk §6 part 1, the two status-poll regimes (ruled 2026-12-20; spec FR-002 amended
    // 2026-12-22, #1127): at most P status polls (status_poll_capacity() at the rate in use),
    // taken round-robin from the persistent poll_cursor_ — so at N <= P every enrolled backplane
    // is polled every superframe, and above P each is polled at least once every ⌈N / P⌉
    // superframes. GET_STATUS and BP_SLOT_MAP alternate PER BACKPLANE. Before anything else in
    // this superframe (FR-002).
    //
    // What makes the bound hold, by construction: the scan visits addresses in a fixed circular
    // order starting at poll_cursor_, issues to every due one it reaches until P are issued, and
    // — only when the cap is what stopped it — moves the cursor to the address after the last one
    // polled. A due backplane is therefore never passed over while a slot remains, and the next
    // superframe resumes exactly where this one's cap fell, so N due backplanes are covered in
    // ⌈N / P⌉ superframes. A backplane NOT due (SUSPECT between its trunk §7 polls, backed off,
    // or every address under a bus fault) consumes no slot. When the cap does not bind, every due
    // backplane was polled, nobody is owed a turn, and the cursor stays — so a rig at N <= P keeps
    // the ascending order it always had, and a bus fault (no poll at all) leaves the backplane
    // that was next still next. DEMONSTRATED at N = 1..15 by the [rotation] cases in
    // tests/unit/test_core_scheduler.cpp; not proved here for every interleaving of SUSPECT and
    // back-off states (CLAUDE.md rule 11).
    //
    // A hold and the wait for a turn COMPOSE: a backplane trunk §7 leaves not due is polled within
    // ⌈N / P⌉ superframes of becoming DUE again, not within ⌈N / P⌉ of its last poll — above P that
    // adds up to ⌈N / P⌉ - 1 superframes to its status staleness, which §6's staleness sentence
    // does not state an exception for. Recorded, with the amendment it needs and with what is
    // pre-existing in §7's own cadences, in docs/OPEN-QUESTIONS.md (2026-12-23, "trunk §6's
    // staleness bound counts only the superframes a backplane is DUE in"); not resolved here.
    // DEMONSTRATED at N = 4 and at the 15-address maximum by the two ERR_BUSY [rotation] cases.
    if (phase_ == Phase::Poll) {
        const uint8_t capacity = status_poll_capacity(wire_rate_);
        while (polls_issued_ < capacity && poll_scanned_ < kBackplaneAddrs) {
            const uint8_t addr = static_cast<uint8_t>(
                ADDR_backplane_min +
                (static_cast<unsigned>(poll_cursor_ - ADDR_backplane_min) + poll_scanned_) %
                    kBackplaneAddrs);
            ++poll_scanned_;
            const size_t idx = backplane_index(addr);
            if (idx == kNoNodeIndex || !backplanes_[idx].enrolled) {
                continue;
            }
            // F3 obligation 1 (contracts/core-cpp.md): poll_due() is already false for every
            // address while health_.bus_fault(), so a declared fault silences the whole of this
            // phase without a second test here.
            if (!health_.poll_due(addr, now_us)) {
                continue;
            }
            if (busy_backoff_holds(addr, now_us)) {
                continue; // trunk §7 (#157): backed off; polled again once the interval ends
            }
            // Per-backplane alternation (#1127). Global superframe parity, which this replaced,
            // gives a backplane whose turn recurs every second superframe (N = 6, P = 3) only one
            // of the two opcodes for ever — no BP_SLOT_MAP, so no slot-map discovery, for half the
            // rig. A backplane's FIRST poll still takes the parity, so a rig polled every
            // superframe (N <= P, all due) issues the same opcode in the same superframe as before.
            //
            // THE COST, and §6's second divergence: `state`, `fault_code`, `uptime_s` and
            // `event_pending` ride only in the GET_STATUS response, so alternation refreshes them
            // on every SECOND poll of a backplane — above P that is 2 x ⌈N / P⌉ superframes, 20 ms
            // at N = 15, where §6's staleness sentence states ⌈N / P⌉ x T_poll and "10 ms for the
            // 15-address maximum" for that very quantity. §6 mandates both the alternation (step 1)
            // and the figure, so the two cannot both hold while BP_SLOT_MAP is in the rotation; the
            // factor is 2 on `main` as well (status every 2nd superframe at every N), and this
            // feature carries it into the round-robin rather than introducing it. DEMONSTRATED by
            // `#1127/trunk §6: a backplane's STATUS and event_pending refresh every 2 x ceil(N/P)
            // superframes ...`; recorded, with the amendment §6 needs, in docs/OPEN-QUESTIONS.md
            // (2026-12-26, #1127). Not resolved here: dropping BP_SLOT_MAP from the rotation needs
            // a discovery cadence §6 does not define (CLAUDE.md: nothing speculative).
            BackplaneRecord& bp = backplanes_[idx];
            const bool slot_map =
                bp.polled_before ? !bp.last_poll_slot_map : (superframe_ & 1u) != 0u;
            bp.polled_before = true;
            bp.last_poll_slot_map = slot_map;
            ++polls_issued_;
            if (polls_issued_ == capacity) {
                // The cap binds: the next superframe starts after this backplane (see above).
                poll_cursor_ = static_cast<uint8_t>(
                    ADDR_backplane_min +
                    (static_cast<unsigned>(addr - ADDR_backplane_min) + 1u) % kBackplaneAddrs);
            }
            // F3 obligation 2: exactly once per poll ACTUALLY issued. Called before begin()
            // because begin() cannot fail for a well-formed request to a trunk address — and if
            // it did, the poll is spent either way: the alternative (mark after a successful
            // begin) leaves poll_due() true and re-polls the same address later in the same
            // superframe, which FR-002 reads as one poll per backplane, not one per attempt.
            health_.mark_polled(addr, now_us);
            if (begin_request(addr, addr, slot_map ? OP_BP_SLOT_MAP : OP_GET_STATUS, nullptr, 0,
                              slot_map ? TxKind::SlotMap : TxKind::StatusPoll, now_us)) {
                return true;
            }
        }
        phase_ = Phase::Demand;
    }
    // trunk §6 part 2: demand slots, under the superframe budget (FR-004/FR-005/FR-027).
    if (phase_ == Phase::Demand) {
        if (issue_demand(now_us)) {
            return true;
        }
        phase_ = Phase::Probe;
    }
    // trunk §6 part 3: exactly one enrolment probe (spec FR-003), unconditional (FR-028) and
    // outside the demand budget — see run_superframe()'s note in the header.
    if (phase_ == Phase::Probe) {
        phase_ = Phase::Closed;
        if (!probe_issued_) {
            probe_issued_ = true;
            // F3 obligation 2 again: one next_probe() call per probe issued, never
            // speculatively — so this is called here and its result is used or discarded, never
            // re-requested.
            const link::Probe probe = health_.next_probe(now_us);
            // link/health.hpp: ADDR_host is the "no candidate" sentinel and is never a real
            // target. Checked before the enrolment slot is spent, as the contract requires.
            if (probe.addr != ADDR_host) {
                if (probe.bit_rate != wire_rate_) {
                    // F3 obligation 3's wire half: the probe's own rate goes to the wire in the
                    // same step it is handed out. NOT to health_.set_bit_rate() — that is a rate
                    // SELECTION by the layer above (link/health.hpp), which this feature does
                    // not expose in v1, and calling it here would clear-classify a fault-time
                    // probe's own alternation as a selection.
                    master_.set_bit_rate(probe.bit_rate);
                    wire_rate_ = probe.bit_rate;
                }
                return begin_request(probe.addr, probe.addr, OP_PING, nullptr, 0, TxKind::Probe,
                                     now_us);
            }
        }
    }
    return false;
}

bool CoreEngine::issue_demand(uint64_t now_us) {
    // F3 obligation 1: while a bus fault is declared, probes are the only traffic (trunk §7).
    if (health_.bus_fault()) {
        return false;
    }
    // First of all, the turn a module unreachable on its own account is owed once per 10
    // superframes (ruling 2026-12-27). Everything below holds such a module for as long as anything
    // reachable has work.
    const Resume turn = issue_unreachable_turn(now_us);
    if (turn != Resume::Nothing) {
        return turn == Resume::Issued;
    }
    // TWO passes over the same sequence, differing in one answer: held_as_unreachable()'s
    // (#1352, red team PR #1527 round 2, finding 1). The first holds EVERY unreachable target,
    // so every ring and the recovery sweep alike are offered the slot for a reachable target
    // before any ring's all-unreachable fallback is. Only if that pass issues nothing at all —
    // and refuses nothing, so the budget is not what stopped it — is the second pass run with
    // the hold released, and R-07's ring order then decides which ONE unreachable item takes the
    // superframe's slot. Asking per ring instead, as this did before, hands the slot to whichever
    // all-unreachable ring is consulted first and leaves a reachable module's work in a later ring
    // unserved for the whole outage — `#1352/FR-004: a ring whose every target is unreachable does
    // not take the demand slot a LATER ring's reachable item wants` measures 8 superframes of it.
    //
    // Running the sequence twice repeats no effect: every path that changes state either issues
    // (and returns), drops the item it acted on, or moves a node out of the state that selected it
    // (resume_desc_read()), so the second pass sees what the first left and not the same item
    // again. It is bounded by the same rings and the same id range as the first, so the demand
    // phase stays a bounded pass (R-07), and it runs only in a superframe that would otherwise
    // have issued nothing.
    const Resume first = issue_demand_pass(now_us);
    if (first != Resume::Nothing) {
        return first == Resume::Issued;
    }
    // demand_issued_ is still false here — nothing was issued — so this is the superframe's FIRST
    // demand item, which is the only one an unreachable target may have (research.md R-07).
    unreachable_fallback_pass_ = true;
    const Resume fallback = issue_demand_pass(now_us);
    // Restored for every later call of this superframe and for every later superframe: the flag
    // is this one pass's, and left set it would make the hold itself inert. Killed by the last
    // section of `#1352/FR-004: a ring whose every target is unreachable does not take the demand
    // slot a LATER ring's reachable item wants`, which spends a fallback and then has the hold
    // apply again in a later superframe.
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    unreachable_fallback_pass_ = false;
    return fallback == Resume::Issued;
}

CoreEngine::Resume CoreEngine::issue_unreachable_turn(uint64_t now_us) {
    // Only as the superframe's first demand item: that is what keeps unreachable targets to one
    // transaction per superframe, and what admits the item whatever it costs (admit_demand()).
    if (demand_issued_ || turn_wait_ < kUnreachableTurnSuperframes) {
        return Resume::Nothing;
    }
    constexpr unsigned kPool = ADDR_module_max - ADDR_module_min + 1u; // trunk §5's module ids
    constexpr unsigned kKinds = 3; // the switch ring, the event ring, everything behind them
    // One more look returns to the module this one started at. It is reached only when every kind
    // of every such module answered Nothing, and what answered Nothing has nothing left to send.
    // mutant-ok(equivalent, cxx_lt_to_le): an extra look repeats the first module's (argued).
    for (unsigned n = 0; n < kPool; ++n) {
        const unsigned at = turn_cursor_ + n; // past kPool once this look has wrapped
        const uint8_t node_id = static_cast<uint8_t>(ADDR_module_min + at % kPool);
        if (!unreachable_on_own_account(node_id)) {
            continue;
        }
        turn_node_ = node_id;
        Resume outcome = Resume::Nothing;
        // The extra kind would be the first one again, and only after all three answered Nothing.
        // mutant-ok(equivalent, cxx_lt_to_le): it repeats a kind that had nothing (argued).
        for (unsigned k = 0; k < kKinds && outcome == Resume::Nothing; ++k) {
            switch ((turn_source_ + at / kPool + k) % kKinds) {
            case 0:
                outcome = drain_channel_switches(now_us, nullptr);
                break;
            case 1:
                outcome = drain_events(now_us);
                break;
            default:
                outcome = issue_non_event_demand(now_us);
                break;
            }
        }
        turn_node_ = kBusNodeId;
        if (outcome == Resume::Issued) {
            turn_wait_ = 0;
            turn_source_ = static_cast<uint8_t>((turn_source_ + (at + 1u) / kPool) % kKinds);
            turn_cursor_ = static_cast<uint8_t>((at + 1u) % kPool);
        }
        if (outcome != Resume::Nothing) {
            return outcome; // Refused: nothing was spent, so the turn is still due
        }
    }
    return Resume::Nothing; // no such module, or none with anything queued: the turn stays due
}

void CoreEngine::tick_unreachable_turn() {
    if (turn_wait_ >= kUnreachableTurnSuperframes) {
        return;
    }
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        if (unreachable_on_own_account(id)) {
            ++turn_wait_;
            return;
        }
    }
}

CoreEngine::Resume CoreEngine::issue_demand_pass(uint64_t now_us) {
    // spec FR-011, AHEAD of all three of R-07's rings. The position is argued at
    // drain_channel_switches()' declaration (core_engine.hpp) rather than derived from FR-020,
    // which orders only the three; the short of it is that a switch is an application request whose
    // own FR-012 window is already running. The exception is #1431's (ruling 2026-12-26, item 5):
    // the next switch of a module whose last one was REFUSED is passed over while an event
    // queued before that refusal can be issued, because the application's retries could otherwise
    // refill this ring without end. #1535's is the other: after a switch that was not refused, the
    // next gives way to one event if none has been drained since. #1571's is the third, and is
    // applied just below: after any switch, refused or not, the next gives way to one item of the
    // work that is not an event, if none has gone since. Still called before the floor
    // below is consulted, deliberately: the floor arbitrates between the event ring and the
    // non-event work it can starve, and a switch is neither. The yield itself does read the floor
    // (drain_channel_switches()), so a switch gives way only to an event that is going out in THIS
    // phase.
    // mutant-ok(equivalent, cxx_init_const): a bool reads 42's low bit, 0 (assumed).
    bool other_work_first = false;
    const Resume switch_outcome = drain_channel_switches(now_us, &other_work_first);
    if (switch_outcome != Resume::Nothing) {
        return switch_outcome; // FR-005 on Refused: the budget is spent; every unsent item carries
    }
    if (other_work_first) {
        // #1571 (ruling 2026-12-29): every switch that could go gives way, one of them to a waiting
        // item of the work that is not an event. That goes now, ahead of the event ring, which is
        // not what the switch is waiting for. Work-conserving: if none can be sent, or the one that
        // is next does not fit in what is left of the budget, the switch goes after all. The item
        // is then still owed: no such work has gone, so every switch gives way again, and a
        // superframe's first item always fits (admit_demand()).
        const Resume other = issue_non_event_demand(now_us);
        return other == Resume::Issued ? other : drain_channel_switches(now_us, nullptr);
    }
    // R-07's fixed order is event drains, then descriptor chunks, then parameter operations.
    // FR-020 itself only requires events ahead of the other two and is silent on desc-vs-param,
    // so the order between those two rests on R-07 alone. The IDENTIFY scan below is discovery
    // traffic with no ring of its own (R-07 names three kinds, not four) and sits after the
    // descriptor chunks deliberately: finishing a descriptor read already in flight releases a
    // node to Discovered, while starting another node's identity does not.
    //
    // FR-020 FLOOR (docs/OPEN-QUESTIONS.md 2026-11-24, ratified by the maintainer; spec.md still
    // owes a human-authored amendment). Read as a strict priority, "events first" lets any steady
    // source of events take every demand slot for ever: probes a backplane's unjustified count
    // provokes, or an endless HONEST backlog (remaining_count > 0 on every answer). Both were
    // measured on PR #952 — 5 of 32 and 0 of 4 modules discovered in 400 superframes. So when
    // non-event work is pending, the superframe after one whose slot went to an event serves that
    // work FIRST, which is at least every second superframe's demand phase; events keep FR-020's
    // priority in the superframes between. Work-conserving: if the non-event passes issue nothing
    // the event ring still gets the slot below, so the floor never idles the phase. A skipped event
    // item keeps its place at the head (nothing is popped), so FR-005's carry-over by identity and
    // FR-025's turn order are untouched.
    //
    // Demonstrated by `FR-020 floor: an endless honest event backlog does not starve discovery`
    // (0 of 4 at three and four flooding backplanes before the floor) and `SC-006/US1 AS3:
    // SEVERAL backplanes' ...` (5 of 32 before). NOT demonstrated: a bound in superframes on any
    // one module's discovery under an arbitrary mix — the cases measure a horizon.
    const bool floor = event_floor_defers(now_us);
    if (!floor) {
        const Resume ev_outcome = drain_events(now_us);
        if (ev_outcome != Resume::Nothing) {
            return ev_outcome; // FR-005 on Refused: the budget is spent; every unsent item carries
        }
    }
    const Resume rest = issue_non_event_demand(now_us);
    if (rest != Resume::Nothing || !floor) {
        return rest;
    }
    // The floor deferred the event ring and nothing else could be issued: the slot goes to it.
    return drain_events(now_us);
}

CoreEngine::Resume CoreEngine::issue_non_event_demand(uint64_t now_us) {
    // Iterative, not recursive: the queue holds up to LIMIT_max_nodes items and a stale-item
    // chain must not become that many stack frames on a target with a fixed task stack
    // (CLAUDE.md rule 5's fixed-size reading). Terminates because every pass either returns or
    // consumes one item from a finite ring.
    // FR-028: a demoted target's item loses its PLACE in the ring, not its turn. Only when
    // nothing is already held — an item at the head mid-carry-over keeps the place FR-005 gave
    // it, which is what "carry-over, not truncation" means. That place is not kept for a target
    // that has become unreachable since: its item goes back to the head of the ring, to be rotated
    // past like any other (R-07's #1352 amendment). A turn puts back every other module's too, or
    // the loop below would issue it in place of the turn's own.
    if (desc_held_ && held_as_unreachable(desc_hold_.node_id) && desc_queue_.push(desc_hold_)) {
        desc_queue_.bring_to_front(desc_queue_.size() - 1u);
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        desc_held_ = false;
    }
    for (;;) {
        if (!desc_held_) {
            rotate_past_deferred(desc_queue_, desc_queue_.size());
            if (desc_queue_.empty() || held_as_unreachable(desc_queue_.at(0).node_id)) {
                break; // nothing queued, or only what an outage is holding: on to the next ring
            }
            (void)desc_queue_.pop(desc_hold_);
        }
        desc_held_ = true;
        const size_t idx = node_index(desc_hold_.node_id);
        if (idx == kNoNodeIndex || !nodes_[idx].in_use ||
            nodes_[idx].discovery != DiscoveryState::ReadingDescriptor) {
            // The slot emptied (FR-010) or the read was abandoned while this item waited: drop
            // it rather than addressing a node id that no longer names what queued it.
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            desc_held_ = false;
            continue;
        }
        if (nodes_[idx].desc_stalled_superframe != 0) {
            // This node's last chunk made NO progress (NodeRecord::desc_stalled_superframe): an
            // ERROR answer, an answer for the wrong offset, or a timeout. Such an answer re-queues
            // the same offset, so a node whose READ_DESC is refused for ever — trunk §8's mandated
            // ERR_BUSY above all — keeps this ring permanently non-empty; and because the ring is
            // drained FIRST, it would take the one demand item a busy superframe admits, every
            // superframe, and no other node would ever be identified at all (User Story 1 AS3: a
            // slot whose module does not answer "does not block the discovery of any other slot or
            // backplane"). Measured before this: 893 READ_DESC to one busy backplane in 301
            // superframes, 0 IDENTIFY to the other, 0 of 4 honest modules discovered.
            //
            // So a stalled node loses its PLACE, not its retry: the item is dropped here, and
            // retry_stalled_desc() below retries the node — at most once per superframe, from its
            // own rotating cursor, and alternating with the IDENTIFY scan.
            // Dropping is safe because the item carries nothing the entry does not: the node stays
            // in ReadingDescriptor and is resumed at the bytes already read, and READ_DESC is
            // idempotent (CLAUDE.md rule 2).
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            desc_held_ = false;
            continue;
        }
        NodeRecord& node = nodes_[idx];
        const DescriptorCacheEntry* entry =
            find_descriptor(node.module_type, node.desc_len, node.desc_crc);
        if (entry != nullptr && !entry->complete && entry->filler_node != desc_hold_.node_id) {
            // Left over from a read of this node's that was abandoned, and the node now waits on
            // another's (ruling 2026-12-26, item 2, #1362): it issues no READ_DESC. Dropped like
            // any other stale item, and ahead of the budget check, which is the filler's to meet.
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            desc_held_ = false;
            continue;
        }
        if (desc_budget_spent(desc_hold_.node_id, node)) {
            // protocol-l3 §4: no READ_DESC past the budget. The node has left ReadingDescriptor,
            // so the item names nothing to read and is dropped like any other stale one.
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            desc_held_ = false;
            continue;
        }
        if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
            return Resume::Refused; // FR-005: carries over, keeping its place at the head
        }
        if (begin_desc_chunk(desc_hold_.node_id, desc_hold_.offset, now_us)) {
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            desc_held_ = false;
            ++other_work_turn_; // #1571
            return Resume::Issued;
        }
        return Resume::Refused;
    }
    // R-07's third ring and the discovery passes, after the chunks: a descriptor read already in
    // flight releases a node to Discovered where a parameter set changes nothing another node waits
    // on. Between those two neither is always first (#1511, maintainer ruling 2026-12-26, item 8):
    // a queued operation used to end this call, so a module plugged in during a burst waited for
    // the whole ring, 65 superframes with it full. They take turns instead at the first slot the
    // chunks leave, one superframe each, and the one that leads stays first for that superframe.
    //
    // By construction: open_superframe() gives the lead to whichever did NOT have it last, and only
    // an item that was ISSUED counts as having had it. So a lead the budget refused, or one spent
    // wholly on an event or a chunk, is still owed, and while both have something to send neither
    // leads twice running. Work-conserving: a leader with nothing to send, or with nothing
    // that fits in what is left of the budget, leaves the slot to the other. Until 2026-12-28 a
    // refused leader ended the call, so a channel switch in every superframe beside a module too
    // dear to follow it stopped every parameter operation: `#1511: a turn the budget refuses ...`.
    // A read in progress is in the chunk ring and holds the parameter ring as it always did, so
    // what the backlog waits for is one module's whole descriptor: 37 superframes for the largest,
    // MEASURED by `#1511/R-07: a queued backlog waits for one new module's descriptor at a time
    // ...`.
    bool discovery = discovery_leads_;
    Resume outcome = discovery ? issue_discovery(now_us) : drain_params(now_us);
    if (outcome != Resume::Issued) {
        const Resume other = discovery ? drain_params(now_us) : issue_discovery(now_us);
        if (other != Resume::Nothing) {
            discovery = !discovery;
            outcome = other;
        }
    }
    if (outcome == Resume::Issued) {
        ++other_work_turn_; // #1571: every module's next switch has let such an item go
    }
    if (outcome == Resume::Issued && !lead_taken_) {
        lead_taken_ = true;
        discovery_leads_next_ = !discovery;
    }
    return outcome;
}

CoreEngine::Resume CoreEngine::issue_discovery(uint64_t now_us) {
    // Recovery sweep, reached only with NOTHING in the chunk ring servable this superframe. A node
    // in ReadingDescriptor with nothing queued for it is one whose read was interrupted: the entry
    // it was waiting on was rejected or abandoned, or the node that was filling it had its own slot
    // emptied (FR-010) and the entry went with it. Without this, every node waiting on that
    // entry — a like-for-like backplane's whole complement — would sit in ReadingDescriptor for
    // ever. A node whose entry another node is still filling is passed over here (#1362,
    // resume_desc_read()). It cannot interfere with a healthy read: a reachable item in the ring is
    // brought to the head by rotate_past_deferred() and served by the loop above, which returns
    // rather than reaching here (and while a healthy read is in progress the ring IS non-empty —
    // each answered chunk queues the next). Ascending node id, with no cursor of its own: every
    // node it can serve is one whose LAST chunk made progress (a stalled one is skipped here and
    // retried by retry_stalled_desc()), so no node can hold this sweep's head against the others
    // the way a permanently-failing one could.
    //
    // NOT gated on the ring being empty, deliberately (red team PR #1527, finding 1): the loop
    // above also ends with the ring holding chunks for targets an outage is holding demand for, and
    // a gate would then withhold this sweep from every other node too — the one thing User Story 1
    // AS3 forbids a single unanswering slot or backplane to do. The hold is applied per node
    // instead, just below, which is also where it belongs: the ring's own hold is per item.
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || node.discovery != DiscoveryState::ReadingDescriptor) {
            continue;
        }
        if (node.desc_stalled_superframe != 0 && turn_node_ == kBusNodeId) {
            // retry_stalled_desc()'s business, not this one's — except in a turn, where that pass
            // does not run and a turn that failed would otherwise be the module's last.
            continue;
        }
        if (held_as_unreachable(id)) {
            // R-07's #1352 amendment, as the rings apply it: this pass would address the very
            // target the hold is keeping off the trunk. Held and not excluded — on the fallback
            // pass, with no demand traffic issued anywhere, this node has the superframe's first
            // item, which for a module unreachable on its own account is its only route back
            // (note_module_outcome()).
            continue;
        }
        const Resume outcome = resume_desc_read(id, node, now_us);
        if (outcome != Resume::Nothing) {
            return outcome;
        }
    }
    // The IDENTIFY scan and the stalled-read retry ALTERNATE, and neither is permanently ahead of
    // the other. Fixing an order between them starves whichever comes second, in whichever
    // direction the order is fixed, because BOTH can have work for ever:
    //
    //   * the IDENTIFY scan includes nodes already Identifying (see its own note), and a module
    //     that never answers stays Identifying by design (AS3: retried, never abandoned) — so with
    //     the scan first, a single unanswering slot means the retry pass is never REACHED at all,
    //     and one spec-mandated ERR_BUSY (trunk §8) loses an otherwise-honest module for ever;
    //   * a node whose READ_DESC is refused for ever is stalled again the moment it is retried —
    //     so with the retry always first, it takes the first demand item of every superframe and,
    //     when the budget admits only one, no node is ever identified.
    //
    // Both directions are AS3's own criterion ("does not block the discovery of any other slot or
    // backplane"), so the schedule has to satisfy it both ways. The one that did NOT issue last
    // goes first, so neither is held off for more than one item of the other's. Before either has
    // issued, the superframe's parity decides. Parity alone decided every time until #1511, which
    // needs every superframe to come to this function: parameter operations or events that take
    // every second one leave it superframes of ONE parity, and so the same pass first every time.
    // `#1511/US1 AS3: with one demand item to a superframe, the turns reach every kind of work that
    // never ends` fails on that. Both inputs are the engine's own state, no wall clock and no call
    // count, so the transcript stays a pure function of the plan (FR-019/SC-001).
    //
    // NOT re-run on the fallback pass (#1352): neither pass consults the hold, so neither has
    // anything further to offer a held target — but both act on NODE STATE, and the sweep above
    // changes it (resume_desc_read() sends a node whose entry was reclaimed back to Identifying).
    // Running them again would turn a superframe the first pass closed with nothing into one that
    // issues an IDENTIFY for the node the sweep had just released, which is a second bite at the
    // same demand slot rather than the hold being released. Demonstrated by `issue_demand:
    // IDENTIFY and the stalled-read retry alternate by superframe parity ...`, whose even-
    // superframe retry section asserts that sending a stalled node back to Identifying is ALL
    // such a superframe issues. Nor in a turn, for the first of those reasons: what they issue
    // would be some other node's.
    if (!unreachable_fallback_pass_ && turn_node_ == kBusNodeId) {
        const bool retry_first = last_discovery_pass_ == DiscoveryPass::None
                                     ? (superframe_ & 1u) != 0u
                                     : last_discovery_pass_ == DiscoveryPass::Identify;
        // `pass < 2u` -> `pass <= 2u` adds a third pass, and for pass >= 1 `retry` is
        // !retry_first, so it repeats pass 1's call. That call returned Nothing (anything else
        // returned above) and left nothing a repeat could act on: scan_identify() changes no state
        // when it finds nothing, and retry_stalled_desc() leaves every node it passed over out of
        // ReadingDescriptor or waiting on another's read (#1362), which it would only pass over
        // again. Argued from the two callees, not measured.
        // mutant-ok(equivalent, cxx_lt_to_le): a third pass repeats pass 1, which found nothing.
        for (unsigned pass = 0; pass < 2u; ++pass) {
            const bool retry = ((pass == 0u) == retry_first);
            const Resume outcome = retry ? retry_stalled_desc(now_us) : scan_identify(now_us);
            if (outcome == Resume::Issued) {
                last_discovery_pass_ = retry ? DiscoveryPass::Retry : DiscoveryPass::Identify;
            }
            if (outcome != Resume::Nothing) {
                return outcome;
            }
        }
    }
    return Resume::Nothing;
}

bool CoreEngine::non_event_demand_pending(uint64_t now_us) const {
    if (desc_held_ || !desc_queue_.empty() || !param_queue_.empty()) {
        return true;
    }
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        const NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use) {
            continue;
        }
        // Owed IDENTIFY (Undiscovered, or Identifying: an unanswered module is retried, never
        // abandoned — AS3) or a descriptor read. A module that never answers keeps this true for
        // ever, which is the stated cost: events then get every second superframe's demand phase.
        if (node.discovery == DiscoveryState::Undiscovered ||
            node.discovery == DiscoveryState::Identifying ||
            node.discovery == DiscoveryState::ReadingDescriptor ||
            version_recheck_due(node, now_us)) {
            return true;
        }
    }
    return false;
}

bool CoreEngine::version_recheck_due(const NodeRecord& node, uint64_t now_us) {
    return node.discovery == DiscoveryState::VersionMismatch && now_us >= node.version_recheck_us;
}

bool CoreEngine::event_floor_defers(uint64_t now_us) const {
    return event_issued_superframe_ != 0u && event_issued_superframe_ + 1u == superframe_ &&
           non_event_demand_pending(now_us);
}

CoreEngine::Resume CoreEngine::scan_identify(uint64_t now_us) {
    // spec FR-006: a node id whose module has not yet answered IDENTIFY. Ascending node id, but
    // from a ROTATING start (identify_cursor_, advanced past each id this scan actually issues
    // for) rather than from ADDR_module_min every time. Fairness is load-bearing here, not a
    // refinement: a node stays in Identifying until it answers with an identity, so with a fixed
    // start the lowest such id takes EVERY demand slot of every superframe and no higher id is
    // ever identified — which is exactly what trunk §8's ERR_UNKNOWN_TARGET slot (User Story 1
    // AS3) or a module whose descriptor answer keeps being refused looks like. Measured before
    // this rotation existed: one unanswering module at ADDR_module_min took all 264 IDENTIFY
    // requests of 90 superframes and four honest modules on another backplane were never
    // identified at all. The transcript stays reproducible (FR-019/SC-001): the cursor moves only
    // when a request is issued, so the order remains a pure function of the engine's own state
    // sequence, not of wall-clock or caller cadence.
    // Identifying is included, not only Undiscovered: a module that did not answer is RETRIED,
    // never abandoned (User Story 1 AS3), and data-model.md §2 keeps a node whose IDENTIFY is
    // in flight or unanswered in exactly that state. A module in VersionMismatch is asked too, but
    // only every kVersionRecheckUs (#1573), so it costs the others one item per interval.
    const uint16_t id_pool = static_cast<uint16_t>(ADDR_module_max - ADDR_module_min + 1);
    // n == id_pool would revisit the node n == 0 named, which this loop already passed over as
    // ineligible (an eligible one returned). Argued from the loop body, not measured.
    // mutant-ok(equivalent, cxx_lt_to_le): n == id_pool revisits the n == 0 node, already skipped.
    for (uint16_t n = 0; n < id_pool; ++n) {
        const uint16_t offset = static_cast<uint16_t>((identify_cursor_ + n) % id_pool);
        const uint8_t id = static_cast<uint8_t>(ADDR_module_min + offset);
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use) {
            continue;
        }
        if (node.discovery != DiscoveryState::Undiscovered &&
            node.discovery != DiscoveryState::Identifying && !version_recheck_due(node, now_us)) {
            continue;
        }
        if (busy_backoff_holds(id, now_us)) {
            continue; // trunk §7 (#157): backed off
        }
        if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
            return Resume::Refused;
        }
        if (begin_request(node.backplane_addr, id, OP_IDENTIFY, nullptr, 0, TxKind::Identify,
                          now_us)) {
            identify_cursor_ = static_cast<uint8_t>((offset + 1u) % id_pool);
            // data-model.md §2: Identifying is "IDENTIFY in flight, or its result known but not
            // yet checked against the cache" — entered when the request goes out, left only for
            // ReadingDescriptor or Discovered.
            // A re-check keeps its state (#1573): unanswered, it must not become one that is asked
            // every superframe.
            if (node.discovery == DiscoveryState::VersionMismatch) {
                node.version_recheck_us = now_us + kVersionRecheckUs;
            } else {
                node.discovery = DiscoveryState::Identifying;
            }
            demand_issued_ = true;
            return Resume::Issued;
        }
        return Resume::Refused;
    }
    return Resume::Nothing;
}

CoreEngine::Resume CoreEngine::retry_stalled_desc(uint64_t now_us) {
    // One retry for a node whose descriptor read is STALLED — its last chunk was refused (trunk
    // §8's ERR_BUSY), answered for the wrong offset, or timed out. The chunk ring dropped its item
    // and the recovery sweep skips it, so this is the ONLY pass that can serve such a node; it is
    // a DIVERGENCE from R-07's fixed ring order, stated: R-07 orders the three RINGS, and this is
    // not a fourth ring but the same descriptor work rescheduled against the IDENTIFY scan.
    // At most one retry per superframe per node (desc_stalled_superframe), from a rotating cursor
    // so two stalled nodes take turns, and "retried, not abandoned" (AS3) is what the retry itself
    // is: the node keeps its cache entry and its place, for as long as it keeps answering that way.
    const uint16_t id_pool = static_cast<uint16_t>(ADDR_module_max - ADDR_module_min + 1);
    // As in scan_identify(): n == id_pool revisits the n == 0 node. If resume_desc_read() returned
    // Nothing for it, it has left ReadingDescriptor (Identifying, Discovered or unreadable), so the
    // revisit skips it, or it waits on another node's read (#1362), and the revisit gets the same
    // Nothing. Argued from resume_desc_read(), not measured.
    // mutant-ok(equivalent, cxx_lt_to_le): n == id_pool revisits the n == 0 node, already skipped.
    for (uint16_t n = 0; n < id_pool; ++n) {
        const uint16_t offset = static_cast<uint16_t>((desc_retry_cursor_ + n) % id_pool);
        const uint8_t id = static_cast<uint8_t>(ADDR_module_min + offset);
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || node.discovery != DiscoveryState::ReadingDescriptor) {
            continue;
        }
        if (node.desc_stalled_superframe == 0 || node.desc_stalled_superframe == superframe_) {
            continue; // not stalled at all, or already had this superframe's one attempt
        }
        if (busy_backoff_holds(id, now_us)) {
            // trunk §7 (#157): backed off. The ONLY READ_DESC gate, by construction: a node in
            // ReadingDescriptor is backed off only by busy READ_DESC answers (its IDENTIFY's
            // valid answer reset the budget), each of which stalls it, and only a valid chunk
            // un-stalls it — which also ends the back-off. So the chunk ring and the recovery
            // sweep, which both skip a stalled node, never reach a backed-off one.
            continue;
        }
        const Resume outcome = resume_desc_read(id, node, now_us);
        if (outcome == Resume::Issued) {
            desc_retry_cursor_ = static_cast<uint8_t>((offset + 1u) % id_pool);
            return Resume::Issued;
        }
        if (outcome == Resume::Refused) {
            return Resume::Refused;
        }
    }
    return Resume::Nothing;
}

bool CoreEngine::desc_budget_spent(uint8_t node_id, NodeRecord& node) {
    // protocol-l3 §4 "Read budget" (#110 F8): limits.desc_read_attempt_budget READ_DESC requests
    // per read, and one read per physical attach. Asked only where a READ_DESC is about to be
    // issued, so B requests that between them complete the descriptor never reach it: the node is
    // Discovered first.
    if (node.desc_requests < LIMIT_desc_read_attempt_budget) {
        return false;
    }
    enter_descriptor_unreadable(node_id, node, LifecycleKind::NodeDescriptorUnreadable);
    return true;
}

void CoreEngine::enter_descriptor_unreadable(uint8_t node_id, NodeRecord& node, LifecycleKind why) {
    // protocol-l3 §4: "the node enters a descriptor-unreadable state, is reported, and is not
    // read again until it is physically re-attached". Not a trunk §7 health state (ruling
    // 2026-12-20, #1136): the link layer's four states are untouched, and so is this node's
    // backplane — its §6 status poll and its §7 health carry on. The NODE itself draws no further
    // trunk traffic, because every module-addressed pass is gated on Discovered, which it never
    // reached: demand work (issue_demand()), event drains (sweep_one_module_for_events()) and
    // module liveness (degrade_nodes_behind()) all skip it, exactly as they did while it was
    // Identifying. Whether trunk §7's "recovers ... on its first valid response" ought to reopen
    // the read for a node whose answers were VALID but busy is a conflict between that sentence
    // and §4's "not read again until it is physically re-attached"; it is recorded in
    // docs/OPEN-QUESTIONS.md (2026-12-21, #161) and is NOT decided here.
    // Reported once per entry by construction: both callers act only on a node in Identifying or
    // ReadingDescriptor, and nothing but a new NodeRecord (attach, R-06) ever moves a node out of
    // this state.
    //
    // The read this node was making is abandoned, as on_desc_chunk()'s other aborts abandon theirs.
    // ITS read: an entry another node is filling under the same key is left alone (ruling
    // 2026-12-26, item 2, #1362). Demonstrated by `#1362: a module made unreadable by a changed
    // desc_crc does not take the entry another module is filling under its old key`.
    abandon_fill(node_id);
    node.discovery = DiscoveryState::DescriptorUnreadable;
    LifecycleEvent ev{};
    ev.kind = why;
    ev.node_id = node_id;
    // The state is set whether or not the report is accepted (§8a drop-newest, counted in
    // dropped_deliveries_): the defence must not depend on the application having room.
    (void)enqueue_lifecycle(ev);
}

CoreEngine::Resume CoreEngine::resume_desc_read(uint8_t node_id, NodeRecord& node,
                                                uint64_t now_us) {
    DescriptorCacheEntry* entry = find_descriptor(node.module_type, node.desc_len, node.desc_crc);
    if (entry == nullptr) {
        node.discovery = DiscoveryState::Identifying; // start again from IDENTIFY
        return Resume::Nothing;
    }
    if (entry->complete) {
        mark_discovered(node, node_id, *entry);
        return Resume::Nothing;
    }
    if (entry->filler_node != node_id) {
        // Ruling 2026-12-26 (docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open design
        // choices", item 2; #1362): another node is filling this entry, so this one waits. It is
        // sent nothing and charged nothing (protocol-l3 §4 "Read budget" counts requests, and it
        // makes none), so a faulty twin cannot spend its budget (#1171): by construction of this
        // return, which precedes the budget check and begin_desc_chunk().
        //
        // WHAT BOUNDS THE WAIT is the filler's own budget: LIMIT_desc_read_attempt_budget requests
        // per attach, not reset by going back through IDENTIFY, after which it is
        // DescriptorUnreadable and its entry is free. Demonstrated by `#1362/#1171: while the
        // filler is refused ERR_BUSY for ever ...`. That bounds nothing while the filler may be
        // sent nothing at all, so its read then counts as abandoned (ruling 2026-12-28) — unless
        // this node's backplane is down too, when freeing the entry would only throw away the bytes
        // read so far.
        if (filler_unreachable(*entry) && !bridge_unreachable(node)) {
            discard_descriptor(*entry);
            node.discovery = DiscoveryState::Identifying;
        }
        return Resume::Nothing;
    }
    if (desc_budget_spent(node_id, node)) {
        return Resume::Nothing; // protocol-l3 §4: DescriptorUnreadable now, nothing issued
    }
    if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
        return Resume::Refused;
    }
    // Resumes at what the entry already holds, not from zero: the bytes read so far are still the
    // right bytes, and READ_DESC is idempotent (CLAUDE.md rule 2).
    return begin_desc_chunk(node_id, entry->received, now_us) ? Resume::Issued : Resume::Refused;
}

bool CoreEngine::begin_desc_chunk(uint8_t node_id, uint16_t offset, uint64_t now_us) {
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex) {
        return false;
    }
    // protocol-l3 §3.1: READ_DESC's request is `u16 offset, u8 max_len`. R-09's chunk size.
    l3::ReadDescReq req{};
    req.offset = offset;
    req.max_len = kDescChunkMax;
    uint8_t payload[LIMIT_max_l3_payload] = {};
    // `written` is set by the encoder on Ok, the only branch that reads it, so its initial value
    // is never observed (the encoder's contract, shown by every READ_DESC frame the discovery
    // tests decode; not a guarantee of the encoder).
    // mutant-ok(equivalent, cxx_init_const): overwritten by the encoder before any read.
    size_t written = 0;
    if (l3::encode_read_desc_req(req, payload, sizeof payload, written) != l3::Status::Ok) {
        return false;
    }
    tx_offset_ = offset;
    if (!begin_request(nodes_[idx].backplane_addr, node_id, OP_READ_DESC, payload,
                       static_cast<uint8_t>(written), TxKind::ReadDesc, now_us)) {
        return false;
    }
    // protocol-l3 §4: one READ_DESC request charged against this attach's budget, per
    // begin_request(). link::Master's retries of the same seq happen below that call and never
    // come back through here (trunk §7; "trunk §7: an L2 retry of an already-begun transaction
    // adds no further transcript line" in test_core_discovery.cpp), so they are not charged.
    ++nodes_[idx].desc_requests;
    demand_issued_ = true;
    return true;
}

uint64_t CoreEngine::cost_estimate(uint64_t last_measured_us) const {
    // data-model.md §9 / R-11 as corrected by spec FR-027: a real measurement once one exists,
    // the conservative seed until then — never a fixed per-item cost, and never the worst case
    // once this target has actually been timed.
    return last_measured_us != 0 ? last_measured_us : worst_case_transaction_us(wire_rate_);
}

// --- the demand rings (spec FR-004/FR-005/FR-020/FR-025, R-07) ---------------------------------

bool CoreEngine::target_demoted(uint8_t node_id) const {
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
        return false;
    }
    if (nodes_[idx].demoted) {
        return true;
    }
    // data-model.md §4: a backplane's demotion demotes its MODULES' demand items — a backplane
    // has no demand item of its own, so this is the only place its own flag bites.
    const size_t bp = backplane_index(nodes_[idx].backplane_addr);
    return bp != kNoNodeIndex && backplanes_[bp].demoted;
}

bool CoreEngine::target_unreachable(uint8_t node_id) const {
    // research.md R-07's #1352 amendment, over R-03's two signals. Kept apart from
    // target_demoted(): demotion is about what a target COSTS (FR-028) and is reported as such.
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
        return false;
    }
    // Neither is redundant: degrade_nodes_behind() marks Discovered modules only, so a node still
    // in ReadingDescriptor behind a down backplane carries no flag of its own.
    return nodes_[idx].suspect_or_worse || bridge_unreachable(nodes_[idx]);
}

bool CoreEngine::bridge_unreachable(const NodeRecord& node) const {
    const link::HealthState bridge = health_.state(node.backplane_addr); // trunk §7's own states
    return bridge == link::HealthState::SUSPECT || bridge == link::HealthState::OFFLINE;
}

bool CoreEngine::unreachable_on_own_account(uint8_t node_id) const {
    const NodeRecord& node = nodes_[node_index(node_id)]; // called with module ids only
    return node.in_use && node.suspect_or_worse && !bridge_unreachable(node);
}

bool CoreEngine::held_as_unreachable(uint8_t node_id) const {
    if (turn_node_ != kBusNodeId) {
        return node_id != turn_node_; // a turn is one module's (issue_unreachable_turn())
    }
    if (!target_unreachable(node_id)) {
        return false;
    }
    // Two conditions release the hold, and both are issue_demand()'s: nothing has been issued in
    // this superframe (demand_issued_), and the FALLBACK pass is running — the pass reached only
    // because the first one, which holds every unreachable target, offered the slot to every ring
    // and to the recovery sweep and none of them had reachable work to issue. Asking only the
    // first condition made the fallback per RING (red team PR #1527 round 2, finding 1).
    return demand_issued_ || !unreachable_fallback_pass_;
}

template <typename Ring_>
void CoreEngine::rotate_past_deferred(Ring_& ring, size_t window, size_t first) {
    if (turn_node_ != kBusNodeId) {
        // The turn's own FIRST item, so that its writes keep their order; every other item keeps
        // its place and is held (held_as_unreachable()). `first` is not asked: it is past 0 only
        // once the turn's own switch has given way, and then every other switch is held.
        for (size_t i = 0; i < window; ++i) {
            if (ring.at(i).node_id == turn_node_) {
                ring.bring_to_front(i);
                return;
            }
        }
        return;
    }
    const size_t none = window;
    size_t demoted = none; // the first item whose target is demoted but reachable
    for (size_t i = 0; i < window; ++i) {
        const uint8_t node_id = ring.at(first + i).node_id;
        if (target_unreachable(node_id)) {
            continue;
        }
        if (!target_demoted(node_id)) {
            ring.bring_to_front(first + i, first);
            return;
        }
        if (demoted == none) {
            demoted = i;
        }
    }
    if (demoted != none) {
        ring.bring_to_front(first + demoted, first);
    }
    // Otherwise every target in the window is unreachable and the original head is served anyway,
    // once no demand traffic of ANY ring wants this superframe (held_as_unreachable(), and
    // issue_demand()'s fallback pass is what establishes it). A ring that served nobody would
    // strand a module unreachable on its OWN account: only a module-addressed answer recovers it
    // (note_module_outcome()), and while reachable work never ends nothing but the turn once per 10
    // superframes addresses it (issue_unreachable_turn()).
}

CoreEngine::Resume CoreEngine::drain_events(uint64_t now_us) {
    // A fast path only: with the test removed, an empty ring rotates nothing, runs no pass and
    // returns Nothing from the bottom of the function — the same answer by a longer route.
    // mutant-ok(equivalent, cxx_replace_scalar_call): an empty ring returns Nothing either way.
    if (event_queue_.empty()) {
        return Resume::Nothing;
    }
    // Three reasons an item at the head is passed over rather than issued for, each below: its
    // node is gone (dropped), its node is FR-026-faulted for flooding (rotated), or its node
    // has already had its turn this superframe (rotated, FR-025). A fourth ends the drain: its
    // node is unreachable, and so is every other left (held_as_unreachable()).
    // FR-025's K = 1 per node per superframe TURN, with R-07's correction: the remainder
    // re-queues behind every OTHER node's pending event, not behind this node's own next one.
    // One pass, so a ring holding only nodes that already had their turn ends the phase instead
    // of spinning. `remaining_count` is read nowhere here, which is R-07's "MUST NOT size a
    // buffer or bound a loop" kept by construction rather than by review.
    // The bound is the ring's own length: every pass either returns, drops an item, or re-queues
    // one it has already inspected. A LARGER one is a real difference: `passes - i` is also how
    // many items are still uninspected, and an inflated window lets rotate_past_deferred() bring a
    // faulted node's item back ahead of an unreachable one for ever, killed by the faulted-node
    // section of `#1352/FR-026/FR-010: an item the drain steps over or drops ...`. So is a smaller
    // one (the decrement mutant leaves exactly one pass), killed by `one node's queued events do
    // not delay another node's`.
    const size_t passes = event_queue_.size();
    // mutant-ok(equivalent, cxx_lt_to_le): one extra pass repeats a spent one; see above.
    for (size_t i = 0; i < passes; ++i) {
        // A SECOND bound, as in drain_params() below: `passes` is the ring's own length and the
        // drop path consumes at most one item per pass, so the ring cannot empty before the last
        // pass. Kept because reading a popped item's stale storage through at(0) would address a
        // ghost node rather than fail visibly.
        // mutant-ok(equivalent, cxx_replace_scalar_call): unreachable while passes == size().
        if (event_queue_.empty()) {
            return Resume::Nothing; // every item was dropped by the check below
        }
        rotate_past_deferred(event_queue_, passes - i);
        // Peeked, not popped, for drain_params()'s reason and FR-005's: an item this superframe
        // cannot afford must keep its PLACE in the ring (carry-over BY IDENTITY), and popping it
        // merely to look at it would put it behind every item queued after it. Only the two
        // paths that deliberately move an item — the drop and K = 1's "had its turn" — pop.
        const EventDrainItem item = event_queue_.at(0);
        const size_t idx = node_index(item.node_id);
        if (idx == kNoNodeIndex || !nodes_[idx].in_use ||
            nodes_[idx].discovery != DiscoveryState::Discovered) {
            EventDrainItem dropped{};
            (void)event_queue_.pop(dropped);
            if (idx != kNoNodeIndex) {
                // Nothing of this node's is queued any more; a node still in the table that
                // returns to Discovered is offered again by the next poll that reports a count
                // (FR-015). A node whose record was cleared by reconcile_slot_map() already has
                // the flag false — this is for the one still in the table but out of Discovered.
                // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
                nodes_[idx].event_drain_pending = false;
            }
            continue; // the slot emptied (FR-010), or was never discovered: drop, never address
        }
        NodeRecord& node = nodes_[idx];
        if (node.event_faulted || busy_backoff_holds(item.node_id, now_us)) {
            // trunk §7 (#157): a backed-off node is skipped the same way, and for the same reason.
            // spec FR-026: a node faulted for its run of "more" answers MUST NOT have further
            // events drained from it until the fault's hold has run out. Rotated to the back rather
            // than dropped, exactly as the K = 1 path below does: the backlog is still owed, and
            // the item is served again on the turn after the fault clears. One pass, so a ring
            // holding nothing but faulted nodes ends the phase instead of spinning.
            EventDrainItem skipped{};
            (void)event_queue_.pop(skipped);
            (void)event_queue_.push(skipped);
            continue;
        }
        if (node.event_drained_superframe == superframe_) {
            // Had its turn: this is the ONE reordering FR-025 asks for — the item goes behind
            // every OTHER node's event (R-07's correction), not behind this node's own next one.
            EventDrainItem spent{};
            (void)event_queue_.pop(spent);
            (void)event_queue_.push(spent);
            continue;
        }
        if (held_as_unreachable(item.node_id)) {
            return Resume::Nothing; // held, not refused: the rings behind this one still run
        }
        if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
            return Resume::Refused; // FR-005: carried over at the head, keeping its place
        }
        node.event_drained_superframe = superframe_;
        if (begin_request(node.backplane_addr, item.node_id, OP_GET_EVENT, nullptr, 0,
                          TxKind::EventDrain, now_us)) {
            EventDrainItem issued{};
            (void)event_queue_.pop(issued); // removed only once it is actually on the wire
            // Anchors the FR-020 floor in issue_demand(): the NEXT superframe serves pending
            // non-event work first. Set for every event drain, a continuation of a known backlog
            // included, because the backlog is exactly what the floor exists to bound.
            event_issued_superframe_ = superframe_;
            ++event_turn_; // #1535: every module's next switch has let an event go
            // event_drain_pending stays TRUE across the transaction: the node has no item in the
            // ring any more but a GET_EVENT of its own outstanding, and a status poll landing in
            // between must not queue a second one. complete_request() clears it when the
            // transaction concludes, before on_event_drain() decides whether another is owed.
            // Disarms admit_demand()'s first-item exception for the rest of this superframe.
            // Without it every item looks like the first one, the whole ring is admitted into
            // one superframe, and FR-005's budget bounds nothing at all.
            demand_issued_ = true;
            return Resume::Issued;
        }
        // link::Master refused a well-formed request: this node keeps its turn for a later
        // superframe rather than spending it on a transaction that never happened. The item is
        // still at the head, never having been popped, so only the turn marker is undone.
        //
        // NOT REACHABLE from this engine's own API, which is why the statement carries a label:
        // link::Master::begin() refuses a malformed request or a busy wire, and issue_next()
        // has already tested busy() while begin_request() builds the request from a Discovered
        // node's own record. Kept because "the item keeps its turn" is the correct answer if it
        // ever becomes reachable, and losing a turn silently would be invisible.
        // mutant-ok(equivalent, cxx_assign_const): unreachable branch; see above.
        node.event_drained_superframe = 0u;
        return Resume::Refused;
    }
    return Resume::Nothing;
}

CoreEngine::Resume CoreEngine::drain_params(uint64_t now_us) {
    // mutant-ok(equivalent, cxx_replace_scalar_call): an empty ring returns Nothing either way.
    if (param_queue_.empty()) {
        return Resume::Nothing;
    }
    // As in drain_events(): the bound is the ring's length, and `passes - i` the items still
    // uninspected. An inflated one would let an unreportable item, rotated to the back below, be
    // brought forward again ahead of an unreachable module's; killed by `#1352/FR-023: an
    // operation whose report has nowhere to go does not keep an unreachable module ...`.
    const size_t passes = param_queue_.size();
    // mutant-ok(equivalent, cxx_lt_to_le): one extra pass repeats a spent one; see above.
    for (size_t i = 0; i < passes; ++i) {
        // A SECOND bound, against the count above being wrong rather than against anything this
        // loop can do: `passes` is the ring's own length, so the ring cannot empty before the
        // last pass — at the i-th pass at most i items have gone. Unreachable as written, and
        // kept because reading a popped item's stale storage through at(0) would re-issue a
        // ghost operation rather than fail visibly.
        // mutant-ok(equivalent, cxx_replace_scalar_call): unreachable while passes == size().
        if (param_queue_.empty()) {
            return Resume::Nothing; // every item was dropped by the checks below
        }
        rotate_past_deferred(param_queue_, passes - i);
        // Peeked, not popped: an item this superframe cannot afford must keep its place in the
        // ring (FR-005's carry-over BY IDENTITY), and popping it to look at it would put it
        // behind every item queued after it.
        const ParamOpItem item = param_queue_.at(0);
        const size_t idx = node_index(item.node_id);
        // `retired` FIRST, and before the node is consulted at all: an item this engine has
        // already given up on is in the ring for its report alone, so whatever has since become
        // of its node id — including FR-010 handing that id to a module in another slot — it
        // must not be issued. Without this test the whole fix below would MISADDRESS: the
        // departed slot's id goes back to the pool at once, the next newly occupied slot is
        // assigned the lowest free id, and the parked item would then find a Discovered node at
        // its own id and send that module a SET_PARAM nobody asked it for. Since #1470 the
        // generation test below refuses that item as well; what this one decides alone is an item
        // parked while its OWN enrolment was not Discovered. Demonstrated: with this condition
        // dropped, `#1470: a parked Set is never issued, even to the SAME enrolment once it is
        // Discovered again` fails.
        // The generation LAST (#1470, maintainer ruling 2026-12-26, item 7): the id is assigned and
        // Discovered, but to another enrolment than the one the operation was accepted for (spec
        // FR-009/FR-010), so issuing it would write to, or read, a module nobody asked about.
        // Both kinds: set_param() and get_param() each capture it.
        if (item.retired || idx == kNoNodeIndex || !nodes_[idx].in_use ||
            nodes_[idx].discovery != DiscoveryState::Discovered ||
            nodes_[idx].enrol_generation != item.enrol_generation) {
            // The slot emptied under a queued operation (FR-010): dropped rather than
            // misaddressed — but REPORTED, never dropped in silence. FR-023 owes the
            // application an outcome for every operation the engine accepted, and FR-024 owes
            // this Get's request id back to R-10's pool; both are what report_param_dropped()
            // does. Red team, PR #973 round 3, finding 1.
            //
            // REPORTED FIRST, POPPED ONLY THEN, and the order is the whole point: this loop
            // drops EVERY item a departure stranded in one pass, at no demand-budget cost, so
            // one unplug can aim LIMIT_max_nodes reports at a §8a ring that is LIMIT_max_nodes
            // deep and SHARED with the health stream — which the same departure has already put
            // its own NodeRemoved into. Popping first would hand the surplus to a refused push
            // and lose it, and no application drain cadence could prevent that: the departure
            // event and the whole burst are enqueued by this one run_superframe() call. So the
            // burst is bounded by the room there is: the item stays IN the ring and the next
            // superframe after the application has drained reports it.
            // Red team, PR #973 round 4, finding F1.
            //
            // It keeps its TURN but loses its PLACE, which is FR-028's own treatment of a
            // demoted target in rotate_past_deferred() and NOT admit_demand()'s carry-over below.
            // The difference is what clears the two: a refused budget is the superframe's own
            // and open_superframe() resets it, whereas room on a SHARED §8a ring is freed only
            // by the application calling drain_callbacks(). So this item cannot hold the head of
            // the ring — a parameter operation queued behind it, for a module that is present
            // and answering, would be starved for the whole of an unbounded window (round 6, F2)
            // — and this function must not answer Resume::Refused for it either, because
            // issue_demand() reads that as the DEMAND BUDGET being spent and returns on it,
            // withholding the descriptor-recovery sweep, retry_stalled_desc() and
            // scan_identify() with it. That is User Story 1 AS3 exactly: a module plugged in
            // while one unreportable item was parked would never be identified at all, which is
            // the starvation the rest of this phase is built to avoid (rounds 6 and 7, F1).
            // Rotated instead, the drain runs on, the lower-priority passes stay reachable, and
            // the loop still terminates: `passes` is the ring's length read once, so an
            // all-unreportable ring rotates each item exactly once and comes back to its
            // original head, having reported none of them and lost none either.
            if (!report_param_dropped(item)) {
                ParamOpItem parked{};
                if (!param_queue_.pop(parked)) {
                    // Unreachable while passes <= size(), and for the same reason as the
                    // emptiness test above: defensive, not a known path.
                    // mutant-ok(equivalent, cxx_replace_scalar_call): unreachable; see above.
                    return Resume::Nothing;
                }
                // RETIRED on the way round, which is what makes the rotation safe: from here the
                // item is a pending report and nothing else, and the test at the top of this
                // pass refuses to issue it however the rig changes around its node id.
                parked.retired = true;
                // Each goes to the back in the order it was met. push() cannot refuse — the pop
                // above it made the room.
                // mutant-ok(equivalent, cxx_replace_scalar_call): cannot refuse after the pop.
                (void)param_queue_.push(parked);
                continue;
            }
            ParamOpItem dropped{};
            (void)param_queue_.pop(dropped);
            continue;
        }
        if (held_as_unreachable(item.node_id)) {
            return Resume::Nothing; // held, not refused: the discovery passes still run
        }
        NodeRecord& node = nodes_[idx];
        if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
            return Resume::Refused;
        }
        // A LOCAL payload buffer, the idiom begin_desc_chunk() uses — never request_buf_,
        // which begin_request() fills with the L3 header before it copies the payload in, so a
        // payload aliasing it would be clobbered by its own header.
        uint8_t payload[LIMIT_max_l3_payload] = {};
        // Both are set by the encoder call below before anything reads them.
        // mutant-ok(equivalent, cxx_init_const): overwritten by the encoder before any read.
        size_t written = 0;
        // mutant-ok(equivalent, cxx_init_const): overwritten by the encoder before any read.
        l3::Status st = l3::Status::Ok;
        // Which encoder runs is observable from T030 on: a Get encoded as a SET_PARAM is answered
        // with §3.1's empty acceptance, which decode_get_answer() reports as a failure, so
        // `FR-024: a Get answered with a GET_PARAM response delivers that value` fails on this
        // mutation.
        if (item.kind == ParamOpItem::Kind::Set) {
            l3::SetParamReq req{};
            // A SET_PARAM request's own three fields are STILL unobservable here, and the reason
            // is the double rather than this engine: MockL3Node's ParamStep answers a set from a
            // script and keeps no parameter state, so no test can read back what was written and
            // a SET_PARAM carrying param_id 5 is answered exactly as one carrying 42. What T030
            // made killable is the GET path below, where the module echoes the request's own
            // param_id and scope back and decode_get_answer() checks them. Labelled `accepted`
            // rather than `equivalent` because the mutants are NOT behaviour-preserving; they are
            // unobservable with the oracle that exists. Killing them needs a double that
            // remembers a written value (a MockL3Node contract change, #683/#684).
            // mutant-ok(accepted, cxx_assign_const): no oracle reads a written parameter back.
            req.param_id = item.param_id;
            // mutant-ok(accepted, cxx_assign_const): as above — the double keeps no param state.
            req.scope = item.scope;
            // mutant-ok(accepted, cxx_assign_const): as above — the double keeps no param state.
            req.value = item.value;
            st = l3::encode_set_param(req, payload, sizeof payload, written);
        } else {
            l3::GetParamReq req{};
            // Killable from T030 on: the module echoes these two back (protocol-l3 §3.1) and
            // decode_get_answer() refuses an answer whose param_id or scope disagrees with the
            // request, so a mutation here turns the FR-024 case's ok result into a not-ok one.
            req.param_id = item.param_id;
            req.scope = item.scope;
            st = l3::encode_get_param_req(req, payload, sizeof payload, written);
        }
        if (st != l3::Status::Ok) {
            // Not a path the API can create: set_param()/get_param() already refuse what these
            // codecs refuse (CoreStatus::InvalidValue, and the Discovered check above). Dropped
            // rather than retried for ever, since re-encoding the same item would fail again.
            ParamOpItem dropped{};
            // mutant-ok(equivalent, cxx_replace_scalar_call): unreachable branch; see above.
            (void)param_queue_.pop(dropped);
            // Reported for the same reason as the drop above, and by the same call: FR-023's
            // "never dropped" is about every drop of an accepted operation, not only the
            // reachable ones. Unreachable as argued above, so no case drives THIS call site —
            // the property is by construction here, demonstrated at the site above. Which is
            // also why no test can kill a mutation of this call: same argument, same branch,
            // and the pop above it already carries the same label for the same reason.
            //
            // The report's refusal is NOT carried over here, unlike the drop above: this item can
            // never be issued, so holding it for room would hold the ring for ever. One item at
            // most, and only on a branch argued unreachable.
            // A refused report here is GIVEN UP, not carried over, so a Get's id is released with
            // it (R-10 as ruled 2026-12-20, #1125) rather than retired. report_param_dropped()
            // tests for room and pushes nothing when there is none, so enqueue_param_result()'s
            // own release never runs for it. Unreachable, as argued above: by construction, not
            // demonstrated.
            // mutant-ok(equivalent, cxx_replace_scalar_call, cxx_eq_to_ne): unreachable; see above.
            if (!report_param_dropped(dropped) && dropped.kind == ParamOpItem::Kind::Get) {
                // mutant-ok(equivalent, cxx_remove_void_call): unreachable branch; see above.
                release_request_id(dropped.request_id);
            }
            continue;
        }
        // ONE comparison for both, and not only to avoid repeating it: derived from one `is_set`,
        // a mutation reaches the OPCODE too, which `a Set alone produces a SET_PARAM and no
        // GET_PARAM` fails on. From T030 on the TxKind's own half is observable as well —
        // complete_request() now gives the two kinds separate arms, so a Set reported as a Get
        // would deliver a ParamResult under tx_request_id_ (0 for a Set) instead of a
        // ParamSetFailed, which `FR-023: a Set answered ERROR enqueues exactly one
        // ParamSetFailed` fails on.
        const bool is_set = item.kind == ParamOpItem::Kind::Set;
        const uint8_t opcode = is_set ? OP_SET_PARAM : OP_GET_PARAM;
        const TxKind kind = is_set ? TxKind::ParamSet : TxKind::ParamGet;
        if (begin_request(node.backplane_addr, item.node_id, opcode, payload,
                          static_cast<uint8_t>(written), kind, now_us)) {
            ParamOpItem issued{};
            (void)param_queue_.pop(issued); // removed only once it is actually on the wire
            // The outstanding transaction's own correlation state (trunk §3: one at a time), so
            // complete_request() can match the answer to the request that asked for it and
            // report the outcome against the right request id (R-10, protocol-l3 §3.1). Taken
            // from the POPPED item, which is the one that went out.
            tx_param_id_ = issued.param_id;
            tx_param_scope_ = issued.scope;
            tx_param_generation_ = issued.enrol_generation; // #1355
            tx_request_id_ = issued.request_id;
            demand_issued_ = true; // as in drain_events(): one demand item per budget
            return Resume::Issued;
        }
        return Resume::Refused;
    }
    return Resume::Nothing;
}

uint64_t CoreEngine::next_event_order(uint64_t now_us) const {
    // What drain_events() would send: rotate_past_deferred() offers it the reachable targets in
    // ring order, those not demoted first, and then the unreachable ones, demoted or not. An item
    // it skips goes behind all of them, so the first of each kind that can be sent is the one it
    // finds. Whatever held_as_unreachable() keeps back does not go out in this pass (#1352): every
    // unreachable target's on the first pass, and in a turn every module's but the turn's own. An
    // unreachable target's therefore never meets a reachable one's here: the fallback pass runs
    // only when the first one found no reachable event that could be sent.
    uint64_t demoted = UINT64_MAX;
    for (size_t i = 0; i < event_queue_.size(); ++i) {
        const EventDrainItem& item = event_queue_.at(i);
        const size_t idx = node_index(item.node_id);
        if (idx == kNoNodeIndex || !nodes_[idx].in_use ||
            nodes_[idx].discovery != DiscoveryState::Discovered || nodes_[idx].event_faulted ||
            nodes_[idx].event_drained_superframe == superframe_ ||
            busy_backoff_holds(item.node_id, now_us) || held_as_unreachable(item.node_id)) {
            continue;
        }
        if (target_unreachable(item.node_id) || !target_demoted(item.node_id)) {
            return item.order;
        }
        demoted = demoted == UINT64_MAX ? item.order : demoted;
    }
    return demoted;
}

uint64_t CoreEngine::oldest_queued_switch() const {
    uint64_t oldest = UINT64_MAX;
    // The one caller has tested the ring for empty, and at() answers an index past the end with
    // the head, so a pass too many looks at the head twice.
    // mutant-ok(equivalent, cxx_lt_to_le): an extra pass repeats the head; see above.
    for (size_t i = 0; i < channel_queue_.size(); ++i) {
        const ChannelSwitchItem& item = channel_queue_.at(i);
        // A queued item's id is always in the module window: select_channel() is the ring's only
        // writer. Not counted, because it must hold nobody else back: one the drain below will
        // drop, and one held back with its unreachable module (#1352), which goes out neither now
        // nor after whatever waited for it.
        const NodeRecord& node = nodes_[node_index(item.node_id)];
        const bool waiting = node.in_use && node.discovery == DiscoveryState::Discovered &&
                             node.switch_outstanding && !held_as_unreachable(item.node_id);
        // mutant-ok(equivalent, cxx_lt_to_le): no two items have the same order.
        if (waiting && item.order < oldest) {
            oldest = item.order;
        }
    }
    return oldest;
}

CoreEngine::Resume CoreEngine::drain_channel_switches(uint64_t now_us, bool* other_work_first) {
    // mutant-ok(equivalent, cxx_replace_scalar_call): an empty ring returns Nothing either way.
    if (channel_queue_.empty()) {
        return Resume::Nothing;
    }
    // FR-028: a demoted target's switch loses its PLACE in this ring, as in the other three, and so
    // does an unreachable one's. It never loses the request: rotate_past_deferred() keeps the
    // original head when nothing better is queued.
    // As in drain_events()/drain_params(): the bound is the ring's length read once. Here a larger
    // one only repeats spent passes — this loop drops items and never sends one to the back — and
    // the emptiness test inside it is what keeps that from reading a popped item's stale storage
    // through at(0).
    // mutant-ok(equivalent, cxx_replace_scalar_call): a larger bound repeats spent passes.
    const size_t passes = channel_queue_.size();
    // #1431: the event that would go out IN THIS DEMAND PHASE if a refused module's next switch
    // gave way, UINT64_MAX for none. The switch gives way only if that event was queued before the
    // refusal. Read
    // once: nothing in this loop changes the event ring or the floor. The FR-020 floor is part of
    // the question, not a separate one: in the superframe after an event drain the floor defers the
    // event ring behind the non-event work (issue_demand()), so yielding there would pass the
    // switch over for an event that is not going out and hand the slot to an IDENTIFY, a descriptor
    // chunk or a parameter operation instead, every time. #1571 (ruling 2026-12-29) puts one such
    // item ahead of it, by its own test in the loop below, and no more than one. That done, in
    // a floor superframe the switch goes out and the event keeps the place the floor gave
    // it; the superframe after is not a floor one (event_floor_defers() spans exactly one), so the
    // event is never held for more than it.
    // A turn (#1352) has no floor: issue_unreachable_turn() offers its module's event next whether
    // or not the superframe is a floor one, and next_event_order() names no other module's.
    const bool floor = turn_node_ == kBusNodeId && event_floor_defers(now_us);
    const uint64_t next_event = floor ? UINT64_MAX : next_event_order(now_us);
    // Items passed over for that reason. They stay where they are, at the front, so this is also
    // the position of the next item to look at.
    size_t yielded = 0;
    // The oldest switch in the WHOLE ring, wherever FR-028's rotation has put it, and whether or
    // not it has an event to wait for: a demoted module's is behind the others either way.
    const uint64_t oldest_switch = oldest_queued_switch();
    // mutant-ok(equivalent, cxx_lt_to_le): one extra pass repeats a spent one; see above.
    for (size_t i = 0; i < passes; ++i) {
        // A SECOND bound, against the count above being wrong rather than against anything this
        // loop can do: at the i-th pass exactly i items have been dropped or passed over, so one is
        // left to look at. Unreachable as written; kept because at() answers an index past the end
        // with the head, which would be issued out of turn rather than fail visibly.
        // mutant-ok(equivalent, cxx_ge_to_gt, cxx_replace_scalar_call): unreachable; see above.
        if (yielded >= channel_queue_.size()) {
            return Resume::Nothing; // every item was dropped or passed over by the checks below
        }
        // Only among the items not looked at yet: those passed over stay where they are, in front.
        rotate_past_deferred(channel_queue_, passes - i, yielded);
        // Peeked, not popped, for FR-005's reason: an item this superframe cannot afford keeps its
        // PLACE in the ring (carry-over by identity), and popping it merely to look at it would put
        // it behind every item queued after it.
        const ChannelSwitchItem item = channel_queue_.at(yielded);
        const size_t idx = node_index(item.node_id);
        if (idx == kNoNodeIndex || !nodes_[idx].in_use ||
            nodes_[idx].discovery != DiscoveryState::Discovered ||
            !nodes_[idx].switch_outstanding) {
            // Four ways an item stops being issuable, all of them dropping it rather than
            // misaddressing a module: its slot emptied under it (FR-010, which returns the node id
            // to the pool at once — so issuing it could send a SELECT_CHANNEL to a module in
            // another slot that nobody asked to switch), it left Discovered, or the switch it
            // belongs to is no longer outstanding. The last is NOT reached by a drained
            // CHANNEL_SETTLED: since #1124 settle_matches() refuses any settle for a switch whose
            // request has not reached the wire (NodeRecord::switch_issued), so a GET_EVENT in
            // flight when select_channel() was called can no longer clear the switch under its
            // queued request. Nor is it the deadline elapsing while the request waits: the window
            // is not armed until the request is on the wire (select_channel(), core_types.hpp's
            // kSwitchDeadlineUnarmed), so tick_switch_timeouts() cannot reach a queued switch, and
            // an ERROR answer can only answer a request that went out. A released record (FR-010)
            // is caught by the earlier tests first. So no writer of the flag in this engine as it
            // stands clears it under a queued item of a Discovered node — a reading of the current
            // writers (select_channel(), on_event_drain(), on_select_channel_answer(),
            // tick_switch_timeouts()), ASSUMED rather than proved — and the test is kept as a
            // guard against a later one. `FR-005: an item the channel drain DROPS ...` still
            // reaches it, by writing the flag through the test seam.
            //
            // Dropped in SILENCE, deliberately: there is nothing to report that has not been
            // reported. A departed node's own NodeRemoved (FR-010) already tells the application
            // the module is gone — and a released record has switch_outstanding false, so a node
            // that left takes its switch with it rather than leaving one unanswered. That is the
            // difference from drain_params()' own drop path, which must report because FR-023 owes
            // an outcome per accepted operation and no other report covers it.
            //
            // The residue this note used to record — a settle accepted on the channel byte alone
            // cancelling a later, still-queued request to the SAME channel — is closed by #1124's
            // switch_issued/switch_seq test in settle_matches() (ruling 2026-12-20, item 2).
            forget_queued_switch(item.node_id);
            continue;
        }
        if (held_as_unreachable(item.node_id)) {
            return Resume::Nothing; // held, not refused; its FR-012 window is still unarmed
        }
        NodeRecord& node = nodes_[idx];
        if (next_event < node.switch_yields_to_before) {
            ++yielded; // #1431: keeps its place; that event was queued before the refusal
            continue;
        }
        if (turn_node_ == kBusNodeId && next_event != UINT64_MAX &&
            node.switch_yields_to_before == 0u && node.switch_sent_in_turn == event_turn_) {
            // #1535 (ruling 2026-12-28): no event has been drained since this module's last switch
            // went out, and one can be now. It goes first. After a refusal the rule above is the
            // whole of it (ruling 2026-12-27: no later event holds a retry). Not in a turn (#1352):
            // turns are capped and offer the module's own event next.
            ++yielded;
            continue;
        }
        if (node.switch_sent_before > oldest_switch) {
            // #1431, and #1535 for a switch that is no retry: this module has sent one since that
            // switch was accepted. Another would bring neither it nor its event any nearer, so
            // modules that keep switching could hold both back for ever. It waits until that one
            // has gone. The oldest switch's own module is never held here: it has sent nothing
            // since. So in a turn (#1352), where no other module's is counted, this holds nothing.
            ++yielded;
            continue;
        }
        if (other_work_first != nullptr && node.switch_sent_in_work_turn == other_work_turn_) {
            // #1571 (ruling 2026-12-29): no IDENTIFY, descriptor chunk or parameter operation has
            // gone out since this module's last switch did, so one that can goes first. After a
            // refusal too. Asked last, so a switch that waits for something else asks for nothing.
            *other_work_first = true;
            ++yielded;
            continue;
        }
        if (!admit_demand(cost_estimate(node.last_measured_duration_us))) {
            return Resume::Refused; // FR-005: carried over at the head, keeping its place
        }
        // A LOCAL payload buffer, the idiom drain_params() and begin_desc_chunk() use — never
        // request_buf_, which begin_request() fills with the L3 header before copying the payload
        // in, so a payload aliasing it would be clobbered by its own header.
        uint8_t payload[LIMIT_max_l3_payload] = {};
        // Both are set by the encoder call below before anything reads them.
        // mutant-ok(equivalent, cxx_init_const): overwritten by the encoder before any read.
        size_t written = 0;
        l3::SelectChannelReq req{};
        // The channel the ITEM carries, not the record's. The two agree BY CONSTRUCTION for every
        // item that reaches this line: select_channel() writes both from one argument, and it is
        // the only writer of either — it forgets any earlier item for the node before pushing, so
        // the one item a node can have in this ring is the one belonging to the switch the record
        // now describes (core_types.hpp's ChannelSwitchItem block). Taking it from the item is what
        // keeps the request idempotent in the ring's own terms — the bytes that go out are the
        // bytes that were queued. Killable: MockL3Node echoes this byte back as CHANNEL_SETTLED's
        // first detail byte and settle_matches() refuses a settle for any other channel, so a
        // mutation here turns `AS1/FR-011: the completion is reported once CHANNEL_SETTLED is
        // drained` red.
        req.channel = item.channel;
        if (l3::encode_select_channel(req, payload, sizeof payload, written) != l3::Status::Ok) {
            // Not a path this API can create: protocol/omgp-protocol.yaml puts no `max` on
            // SELECT_CHANNEL's u8 channel, so every value select_channel() accepts encodes.
            // Dropped rather than retried for ever — re-encoding the same item would fail again.
            // The switch is left OUTSTANDING with its deadline still UNARMED, so were this branch
            // ever reachable nothing would answer the caller at all: FR-013's timeout cannot fire
            // on the unarmed sentinel (core_types.hpp's kSwitchDeadlineUnarmed — the window does
            // not start until the request is on the wire), and select_channel() would answer
            // SwitchOutstanding for that node for ever after. The only thing standing between this
            // branch and that wedge is the unreachability argument above; the earlier claim here
            // that "FR-013's deadline still answers the caller" was made false by round 2's move of
            // the arming to issuance (review round 3 on PR #1085) and is withdrawn.
            // mutant-ok(equivalent, cxx_remove_void_call): unreachable branch; see above.
            forget_queued_switch(item.node_id);
            continue;
        }
        // The L3 seq this request is about to carry, read BEFORE begin_request() increments the
        // counter: begin_request() stamps the header with l3_seq_ and advances it only once
        // link::Master has accepted the frame, so on success this is exactly the byte on the wire.
        // Retries at L2 resend the same frame bytes (trunk §7), so the seq is the same however
        // many attempts the transaction takes.
        const uint8_t issuing_seq = l3_seq_;
        if (begin_request(node.backplane_addr, item.node_id, OP_SELECT_CHANNEL, payload,
                          static_cast<uint8_t>(written), TxKind::SelectChannel, now_us)) {
            forget_queued_switch(item.node_id); // removed only once it is actually on the wire
            node.switch_sent_before = next_switch_order_;
            node.switch_sent_in_turn = event_turn_;           // #1535
            node.switch_sent_in_work_turn = other_work_turn_; // #1571
            node.switch_yields_to_before = 0; // #1431: the yield was this switch's alone
            // Issue #1124 (ruling 2026-12-20, docs/OPEN-QUESTIONS.md item 2): the record now names
            // WHICH request a CHANNEL_SETTLED must echo (protocol-l3 §3.4's `u8 seq`), and that the
            // request has reached the wire at all — settle_matches() refuses a settle for a switch
            // whose request is still queued, whatever seq it carries.
            node.switch_seq = issuing_seq;
            node.switch_issued = true;
            // spec FR-012 / protocol-l3 §3.2: "the host uses the descriptor's declared switching
            // time as its timeout", and that window is the MODULE's — so it starts HERE, at the
            // instant the request goes on the wire, and not at the API call that accepted it
            // (select_channel() leaves it unarmed for exactly this). The reading is this
            // superframe's own injected now_us, never a clock of this engine's (CLAUDE.md rule 3),
            // and the millisecond-to-microsecond conversion is core_types.hpp's kUsPerMs, never an
            // inline 1000 (rule 4). A STATED reading — §3.2 and FR-012 fix the LENGTH of the window
            // and neither names its start — recorded in docs/OPEN-QUESTIONS.md (2026-12-20);
            // arming at the module's acceptance answer instead would be the stricter read of
            // FR-011, and costs the transaction's own wire time, which is the whole of a 0 ms
            // window. Pinned by `FR-012/protocol-l3 §3.2: the declared switching window starts when
            // the request REACHES THE WIRE`.
            node.switch_deadline_us =
                now_us + static_cast<uint64_t>(descriptor_settle_ms(node)) * kUsPerMs;
            demand_issued_ = true; // as in the other three drains: one demand item per budget
            return Resume::Issued;
        }
        // link::Master refused a well-formed request: the item keeps its place at the head, never
        // having been popped, and goes out in a later superframe. NOT REACHABLE from this engine's
        // own API — issue_next() has already tested busy() and the request is built from a
        // Discovered node's own record — and labelled for the same reason drain_events()' twin is.
        return Resume::Refused;
    }
    return Resume::Nothing;
}

// --- the fair share and demotion (spec FR-027/FR-028, R-11) ------------------------------------

uint64_t CoreEngine::fair_share_us() const {
    // The status polls a superframe CARRIES (FR-002 as amended 2026-12-22, trunk §6's two
    // regimes, #1127) plus the demand slot (FR-004) are what compete for the period, so each
    // target's fair share is period / (min(enrolled, P) + 1): every enrolled backplane at N <= P,
    // only P of them above — the rest are not in this superframe at all. Dividing by every
    // enrolled backplane, as before #1127, charged a 15-backplane rig for twelve polls no
    // superframe issues. Enrolment and the rate in use alone, so the share does not move with
    // what happens to be queued or with the order this superframe's traffic went out in.
    size_t enrolled = 0;
    for (uint8_t addr = ADDR_backplane_min; addr <= ADDR_backplane_max; ++addr) {
        const size_t idx = backplane_index(addr);
        if (idx != kNoNodeIndex && backplanes_[idx].enrolled) {
            ++enrolled;
        }
    }
    const size_t capacity = status_poll_capacity(wire_rate_);
    // mutant-ok(equivalent, cxx_lt_to_le): at enrolled == capacity both arms are the same value.
    const size_t carried = enrolled < capacity ? enrolled : capacity;
    const uint64_t share = budget_.period_us / (static_cast<uint64_t>(carried) + 1u);
    // Floored, so the share cannot shrink below what an honest transaction costs and demote a
    // healthy rig for its size or its rate (this subsumes the old "never zero" guard, since a
    // share of zero would make every transaction an overrun). kMinFairShareUs is calibrated at
    // TRUNK_bit_rate; a transaction's wire time scales with the byte time, so the floor is scaled
    // by byte_time(rate in use) / byte_time(TRUNK_bit_rate) — x8.6 at the fallback rate, where an
    // honest status poll MEASURES ~2500 us against a 1000 us quotient and would otherwise demote
    // every backplane for the rate alone (#1127's rate-sensitivity criterion; recorded in
    // docs/OPEN-QUESTIONS.md 2026-12-23 as the answer to the 2026-10-08 entry's "should the share
    // scale with the wire rate"). At TRUNK_bit_rate the floor no longer binds at any enrolment —
    // the quotient bottoms out at period / (P + 1) = 500 us — so there it is a guard, not a value
    // in use (by construction, while P is 3 at that rate).
    const uint64_t scaled = kMinFairShareUs * link::byte_time_us(wire_rate_);
    const uint64_t floor_us = scaled / link::byte_time_us(TRUNK_bit_rate);
    // At share == floor_us both forms return floor_us, so `<` and `<=` agree on every value. `>`
    // returns the floor at the reference rate (450 for 500) and the quotient at the fallback rate
    // (1000 for ~3870): killed by `#1127 FR-027/FR-028: the fair share divides the period by the
    // polls a superframe CARRIES` and by the fallback-rate [rotation] case respectively.
    // mutant-ok(equivalent, cxx_lt_to_le): differs only at share == floor_us; see above.
    return share < floor_us ? floor_us : share;
}

void CoreEngine::set_demoted(uint8_t id, bool is_backplane, uint8_t& consecutive, uint8_t& history,
                             bool& demoted, bool over) {
    // One charge event: the newest outcome enters at bit 0 and the oldest falls off the top.
    // BEFORE either branch, so the window advances on every charge whatever `demoted` is, and
    // nothing below ever resets it. That is load-bearing: a history zeroed by an honest answer is
    // the consecutive rule again, and an oscillator would never collect N (issue #1322).
    // Demonstrated by `FR-028/SC-007: a backplane that answers honestly just before each run
    // would demote it is demoted and reported all the same`, which fails if every honest charge
    // resets it, and by `FR-028: a clear leaves the window as it was, so the next overrun can
    // demote again`, which fails if only a clear does.
    history = static_cast<uint8_t>((static_cast<unsigned>(history) << 1u) | (over ? 1u : 0u));
    unsigned overruns = 0;
    for (uint8_t age = 0; age < kDemoteWindowCharges; ++age) {
        overruns += (static_cast<unsigned>(history) >> age) & 1u;
    }
    // One count, two arms: once a demotion comes from this function, `demoted` equals
    // `overruns >= N` after every charge. By construction: an honest charge shifts a 0 in, so it
    // can only keep or lower the count and never demotes; an overrun shifts a 1 in, so it can only
    // keep or raise the count and never clears.
    if (!over) {
        consecutive = 0u;
        if (demoted && overruns < kDemoteAfterOverrunSuperframes) {
            // FR-028: "A demotion clears when fewer than N = 3 of the last M = 5 charges are over
            // the fair share" (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer
            // rulings on eight open design choices", item 3; data-model.md §9). So a target whose
            // overruns stay that dense stays demoted and is reported once. The accepted cost is
            // the hold on a target that has recovered: at most three honest charges, by
            // construction, since only M - 3 = 2 older outcomes are then left in the window.
            // mutant-ok(equivalent, cxx_assign_const): clang 14 loads a bool as its low bit: 0.
            demoted = false;
            LifecycleEvent ev{};
            ev.kind = LifecycleKind::DemotionCleared;
            ev.node_id = id;
            ev.demoted_is_backplane = is_backplane;
            (void)enqueue_lifecycle(ev);
        }
        return;
    }
    // The length of the current unbroken run. It no longer decides anything — the window below
    // does — and is kept as the record's own account of a STANDING overrun. Saturating, so that
    // a target overrunning for ever does not read as one that has just begun.
    if (consecutive < UINT8_MAX) {
        ++consecutive;
    }
    // A standing demotion cannot be undone from here by anything wrapping, by construction: the
    // one assignment of `false` is in the branch above.
    if (demoted || overruns < kDemoteAfterOverrunSuperframes) {
        return;
    }
    demoted = true;
    LifecycleEvent ev{};
    ev.kind = LifecycleKind::Demoted;
    ev.node_id = id;
    ev.demoted_is_backplane = is_backplane;
    (void)enqueue_lifecycle(ev);
}

void CoreEngine::account_overrun(uint64_t duration_us, TxKind kind) {
    // ONE target per transaction: a backplane for its own status poll, a node for its own
    // demand item, nobody for the rest. Never both, so the two counters stay independent —
    // data-model.md §4's "measured and demoted independently", since a slow module bus does not
    // mean a slow backplane-level poll.
    //
    // FR-028 names TWO independent targets — "a node, or ... the modules behind a backplane" —
    // and tasks.md T028 repeats both ("per backplane/node", "or of a demoted node itself"), so
    // both halves are charged here. Which TRANSACTIONS each is charged for is this engine's
    // choice, and it is made for comparability, since "consistently exceeds its fair share"
    // needs a cost that means the same thing from one superframe to the next:
    //
    //   * A backplane is charged for its own GET_STATUS and NOT for BP_SLOT_MAP. The two poll
    //     kinds carry different payloads, so they cost different amounts: MEASURED on the
    //     benchmark rig an honest GET_STATUS round trip is ~380-400 us where the slot map's is
    //     shorter, so a backplane charged for both alternates over and under any single share
    //     and its charge history would be measuring the superframe parity, not the backplane —
    //     which the window below would now demote it for. GET_STATUS is the uniform probe:
    //     every enrolled backplane answers one, with the same payload shape, on every other of
    //     ITS OWN polls (trunk §6; per-backplane alternation since #1127). A standing overrun
    //     therefore takes 2 x kDemoteAfterOverrunSuperframes of that backplane's polls to
    //     demote — that many superframes at N <= P, times ⌈N / P⌉ above P — which is the
    //     "bounded number of superframes" SC-007 asks for.
    //   * A node is charged for its own DEMAND transactions — the event drain, the descriptor
    //     chunk and the two parameter operations — because those are exactly the traffic FR-028
    //     demotes, and a node's fair share is the same share its backplane's poll is measured
    //     against. They are NOT comparable with each other: MEASURED on the benchmark rig one
    //     node's READ_DESC costs ~760 us against a SET_PARAM's ~390, because a chunk carries 56
    //     payload bytes where a parameter set carries four. That is a real consequence and not
    //     an argument against charging them — a node reading an expensive descriptor does
    //     consume more than its share, and FR-028's answer to that is to reduce its demand
    //     PRIORITY, which rotate_past_deferred() does while still serving it (so a demoted node
    //     is served last, never starved) and which clears once fewer than N of its last M charges
    //     are over the share — up to three honest charged transactions, not one (ruling
    //     2026-12-26, eight design choices, item 3; see set_demoted()). Recorded, with the
    //     alternative that was tried first, in
    //     docs/OPEN-QUESTIONS.md (2026-10-08, superseding the same day's earlier entry).
    //   * IDENTIFY, BP_SLOT_MAP and the enrolment probe are charged to NOBODY. The probe
    //     because FR-003 makes it unconditional and its target is by definition not a
    //     competing, enrolled one; IDENTIFY because a node that is not yet Discovered has no
    //     demand item to deprioritise, so demoting it would report a fault for the cost of
    //     being discovered at all.
    const uint64_t share = fair_share_us();
    switch (kind) {
    case TxKind::StatusPoll: {
        const size_t bp = backplane_index(tx_addr_);
        if (bp == kNoNodeIndex || !backplanes_[bp].enrolled) {
            return;
        }
        // `>` and `>=` differ only where a poll measures EXACTLY its share. On the benchmark rig
        // the measurements are 380-400 us honest and 530 expensive against a 500 us share, so
        // the two forms agree on every measurement this suite produces — a control on those
        // costs, not a guarantee, and the strict form is the one FR-028's "exceed" names.
        // mutant-ok(equivalent, cxx_gt_to_ge): differs only at duration == share; see above.
        const bool over = duration_us > share;
        set_demoted(tx_addr_, true, backplanes_[bp].consecutive_overrun_superframes,
                    backplanes_[bp].overrun_history, backplanes_[bp].demoted, over);
        return;
    }
    case TxKind::EventDrain:
    case TxKind::ReadDesc:
    case TxKind::ParamSet:
    case TxKind::ParamGet:
    // A SELECT_CHANNEL is a module-addressed DEMAND transaction like the four above, so its
    // measured cost is that node's (FR-028). The acceptance it is answered with is an empty
    // payload (protocol-l3 §3.2), so it is the cheapest demand item this engine issues and no
    // honest module can be demoted by one — stated, not relied on: what demotes is enough
    // charges over the fair share in the window, whatever opcode produced them.
    case TxKind::SelectChannel: {
        const size_t idx = node_index(tx_node_);
        if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
            return;
        }
        // ONCE per node per superframe (NodeRecord::overrun_charged_superframe): the budget
        // admits two demand items in a superframe and both may belong to one node, and a
        // counter advanced twice would reach the threshold in two superframes while claiming
        // three. K = 1 already gives events one per superframe and desc_stalled_superframe gives
        // reads one, so this marker binds only on the parameter rings — and on a mixture.
        //
        // What it does NOT do is make the window a window of SUPERFRAMES. A node is charged only
        // on COMPLETING a demand transaction, so a superframe in which it has no demand item
        // neither advances its counter and window nor resets them: for a node the window is its
        // last kDemoteWindowCharges CHARGED TRANSACTIONS, and three overruns hours apart demote
        // exactly as three in six superframes do. The backplane arm above has a fixed cadence
        // instead, its GET_STATUS recurring on alternate superframes; giving a node one needs a
        // per-superframe charge or an aging rule, which is an artefact decision and not this
        // engine's — recorded and still pending, with the observable consequence (a node that
        // goes quiet while demoted stays demoted, since only charged transactions reach
        // set_demoted()'s not-over branch and clearing takes up to three), in
        // docs/OPEN-QUESTIONS.md 2026-10-08. The window itself is ruled to count charged
        // transactions (2026-12-26, eight design choices, item 3). Both halves are pinned by
        // `FR-028: a node's overrun counter advances once per CHARGED TRANSACTION, however far
        // apart in time`.
        //
        // The TEST is killable (with `!=` the marker is never written, so no node is ever
        // charged and the node-demotion case fails); the WRITE below is not, with the oracle
        // this rig gives. Producing two overrunning demand transactions for ONE node in one
        // superframe is not possible here: a transaction that exceeds the share also exceeds
        // what the three mandatory polls leave of the period (MEASURED: ~420 us left against a
        // 500 us share), so the second item of such a superframe is refused by admit_demand()
        // before it is issued. The guard is kept because it makes the field's own name true by
        // construction on a rig where that is not so, not because a test here can see it.
        if (nodes_[idx].overrun_charged_superframe == superframe_) {
            return;
        }
        // mutant-ok(accepted, cxx_assign_const): no oracle — see the paragraph above.
        nodes_[idx].overrun_charged_superframe = superframe_;
        // mutant-ok(equivalent, cxx_gt_to_ge): differs only at duration == share; see above.
        const bool over = duration_us > share;
        set_demoted(tx_node_, false, nodes_[idx].consecutive_overrun_superframes,
                    nodes_[idx].overrun_history, nodes_[idx].demoted, over);
        return;
    }
    case TxKind::None:
    case TxKind::SlotMap:
    case TxKind::Probe:
    case TxKind::Identify:
        return; // charged to nobody; see above
    }
}

bool CoreEngine::admit_demand(uint64_t estimate) const {
    // The first-item exception (see run_superframe()'s header note): without it, three
    // backplanes' mandatory status polls alone can leave less than one unmeasured target's
    // conservative seed, and no demand item is EVER admitted — discovery livelocks rather than
    // running slowly. Every later item of the same superframe is admitted only if its own
    // estimate still fits what the measured cost of this superframe's traffic has left.
    if (!demand_issued_) {
        return true;
    }
    return estimate <= budget_.remaining_us;
}

void CoreEngine::drain_callbacks(size_t max_deliveries) {
    // contracts/core-cpp.md §Engine: the ONLY site that invokes either CoreCallbacks pointer.
    //
    // Not re-entrant, BY CONSTRUCTION rather than by precondition: a call made from inside a
    // callback delivers nothing and returns at once. Without this latch each nested call would
    // deliver one more item and recurse again, so the stack would grow with the queue depth — up
    // to LIMIT_max_nodes frames in one top-level call, which on the target's fixed task stack is
    // an overflow rather than a deep-but-survivable call (CLAUDE.md rule 5's "fixed-size" reading
    // of the same rule that bans the heap). Nothing is lost: the item a suppressed nested call
    // would have delivered is still queued, and the drain already in progress or the next
    // top-level one delivers it. Recorded, with the alternatives, in docs/OPEN-QUESTIONS.md
    // (2026-09-27).
    if (draining_) {
        return;
    }
    draining_ = true;

    // The bound is min(max_deliveries, what was pending AT ENTRY) — ONE budget spent across both
    // rings, not one per ring (contracts/core-cpp.md §Engine: "at most `max_deliveries` queued
    // CoreCallbacks calls"). Snapshotting the two sizes is what makes "everything currently
    // pending" literal: a callback that enqueues (only an engine-internal producer or T014's seam
    // can, since the rings are private) has its item delivered by the NEXT call, not this one, so
    // this loop cannot be extended by its own deliveries. True by construction — the counters are
    // read once, before any callback runs.
    size_t remaining = max_deliveries;
    size_t lifecycle_budget = pending_lifecycle_.size();
    size_t param_budget = pending_param_results_.size();

    // The two rings are served in ALTERNATION, with the starting ring carried across calls in
    // next_is_param_. data-model.md §8a fixes FIFO within each ring and says nothing across the
    // two, so the cross-ring order is this engine's choice — but "all of one ring, then the
    // other" is not a free choice: under a bounded drain whose budget is at or below one ring's
    // arrival rate, the second ring is reached NEVER, and its deliveries are then destroyed by
    // the drop-newest rule (a refused delivery releases its ParamRequestId since the 2026-12-20
    // R-10 ruling, so the pool no longer wedges, but every refusal is still a lost result).
    // Alternating bounds each stream's starvation at one delivery behind the other instead.
    // Nothing should be built on WHICH ring a given drain starts with; the guarantee here is
    // per-ring FIFO plus this fairness, not a fixed interleaving.
    LifecycleEvent ev{};
    ParamResultDelivery delivery{};
    while (remaining > 0 && (lifecycle_budget > 0 || param_budget > 0)) {
        const bool take_param = param_budget > 0 && (next_is_param_ || lifecycle_budget == 0);
        if (take_param) {
            if (!pending_param_results_.pop(delivery)) {
                break; // unreachable while param_budget <= size(): defensive, not a known path
            }
            --param_budget;
            --remaining;
            // R-10: an id is outstanding until its result is DELIVERED or that delivery is
            // refused (ruling 2026-12-20), and this is the delivery moment — released before
            // the callback runs, so a get_param() made from inside on_param_result correctly
            // sees the id as free again. Released whether or not the
            // pointer below is null: the delivery is consumed either way, so an id held back
            // for a null callback would be one the pool never got back.
            release_request_id(delivery.id);
            // Argued like link/master.cpp:400 and link/health.cpp:700, not assumed: the mutant
            // either reads back false and coincides with the original, or leaves next_is_param_
            // set through every param delivery — which serves the param ring until its budget is
            // spent and starves the lifecycle ring behind it, so "a bounded drain serves both
            // rings" (hi - lo <= 1 across 16 ticks) would see 1 and 15. That case ran, and this
            // mutant survived it (CI run 36321491019), so it reads false.
            // mutant-ok(equivalent, cxx_assign_const): the mutation and the original coincide.
            next_is_param_ = false;
            // R-10: the result is correlated to its request by the id it is delivered with.
            if (callbacks_.on_param_result != nullptr) {
                callbacks_.on_param_result(callbacks_.ctx, delivery.id, delivery.result);
            }
        } else {
            if (!pending_lifecycle_.pop(ev)) {
                break; // likewise
            }
            --lifecycle_budget;
            --remaining;
            next_is_param_ = true;
            // A null pointer is a host that wants the polling loop without this stream (R-04:
            // CoreCallbacks' members default to nullptr). The delivery is still CONSUMED —
            // calling through the null pointer would be undefined behaviour, and leaving the item
            // queued would fill the ring and start counting drops against an application that
            // asked for nothing. The budget is charged either way: `max_deliveries` bounds the
            // deliveries a call consumes, not only the ones that reach a function pointer.
            // #1355 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on
            // the f3-core backlog", item 12): a ParamSetFailed whose node id is now held by a
            // DIFFERENT enrolment would blame a module that never asked for the operation (FR-010
            // re-assigns an id the moment its slot empties). It is consumed and counted, never
            // delivered. An id that is merely unassigned is not a different enrolment, so that
            // report is still delivered (FR-023).
            if (ev.kind == LifecycleKind::ParamSetFailed && reassigned_since(ev)) {
                if (suppressed_param_reports_ < UINT32_MAX) {
                    ++suppressed_param_reports_;
                }
                continue;
            }
            if (callbacks_.on_lifecycle != nullptr) {
                callbacks_.on_lifecycle(callbacks_.ctx, ev);
            }
        }
    }

    // Same argument, same evidence: the mutant either reads back false, or leaves the latch set
    // after this top-level drain returns and makes every later drain_callbacks() a no-op — which
    // "drain_callbacks(n) delivers at most n and leaves the remainder pending" (5 delivered after
    // the second drain) and the re-entrancy case's closing "a later top-level drain still works"
    // would both fail on. Both ran, and this mutant survived them (CI run 36321491019).
    // mutant-ok(equivalent, cxx_assign_const): the mutation and the original coincide.
    draining_ = false;
}

bool CoreEngine::begin_request(uint8_t dst, uint8_t node_id, uint8_t opcode, const uint8_t* payload,
                               uint8_t len, TxKind kind, uint64_t now_us) {
    // protocol-l3 §3: opcode, node_id, seq, flags, payload_len — a REQUEST, so flags bit0
    // (FLAG_response) is clear and every reserved bit stays 0 (the encoder refuses otherwise).
    l3::Header header{};
    header.opcode = opcode;
    header.node_id = node_id;
    header.seq = l3_seq_;
    header.flags = 0;
    header.payload_len = len;
    // mutant-ok(equivalent, cxx_init_const): overwritten by encode_header() before any read.
    size_t written = 0;
    if (l3::encode_header(header, request_buf_, sizeof request_buf_, written) != l3::Status::Ok) {
        return false;
    }
    // encode_header() accepted payload_len == len, so len <= LIMIT_max_l3_payload and written ==
    // HEADER_LEN; request_buf_ is LIMIT_max_l3_message bytes (core_engine.hpp), so
    // len <= sizeof request_buf_ - written already. The guard is a second bound that cannot fire
    // while those constants hold (a control on the constants), with either operator.
    // mutant-ok(equivalent, cxx_sub_to_add): the guard cannot fire with - or +; see above.
    if (static_cast<size_t>(len) > sizeof request_buf_ - written) {
        return false;
    }
    for (uint8_t i = 0; i < len; ++i) {
        request_buf_[written + i] = payload[i];
    }
    if (master_.begin(dst, request_buf_, written + len) != link::Status::Ok) {
        return false;
    }
    ++l3_seq_;
    note_request_signature(opcode, payload, len);
    tx_kind_ = kind;
    tx_addr_ = dst;
    tx_node_ = node_id;
    tx_issued_us_ = now_us;
    if (transcript_ != nullptr) {
        const TranscriptEntry entry{superframe_, opcode, dst, node_id};
        transcript_(transcript_ctx_, entry);
    }
    return true;
}

void CoreEngine::note_request_signature(uint8_t opcode, const uint8_t* payload, uint8_t len) {
    tx_opcode_ = opcode;
    // The length only separates two payloads of different lengths whose CRCs collide; no test
    // constructs such a pair (assumed rare: a 16-bit CRC over at most LIMIT_max_l3_payload bytes).
    // mutant-ok(accepted, cxx_assign_const): guards a CRC collision across lengths only.
    tx_payload_len_ = len;
    tx_payload_crc_ = len == 0u ? 0u : l3::descriptor_crc(payload, len);
}

bool CoreEngine::reads_as_answer(const l3::Header& hdr, uint8_t request_opcode) {
    // protocol-l3 §3.1 (amended 2026-12-22, ruling item 11), the rules param_answer_payload()
    // applies to a parameter answer, for every other site that reads one. Judged here and not in
    // l3/, whose codecs are direction-agnostic. Total for any bytes by construction: it reads only
    // a header l3::decode_message() produced (CLAUDE.md rule 7).
    if ((hdr.flags & FLAG_response) == 0u) {
        return false;
    }
    // An answer is an ERROR, or a response under the request's own opcode without bit1. Under the
    // request's own opcode bit1 makes it malformed (ruling item 11). Under any other it answers a
    // question the host did not ask, with bit1 (#1540) or without (#1566, ruling 2026-12-28).
    return hdr.opcode == OP_ERROR ||
           (hdr.opcode == request_opcode && (hdr.flags & FLAG_error) == 0u);
}

BusyState* CoreEngine::busy_state(uint8_t node_id) {
    const size_t bp = backplane_index(node_id);
    if (bp != kNoNodeIndex) {
        return &backplanes_[bp].busy;
    }
    const size_t idx = node_index(node_id);
    return (idx != kNoNodeIndex && nodes_[idx].in_use) ? &nodes_[idx].busy : nullptr;
}

bool CoreEngine::busy_backoff_holds(uint8_t node_id, uint64_t now_us) const {
    const size_t bp = backplane_index(node_id);
    const BusyState* s = nullptr;
    if (bp != kNoNodeIndex) {
        s = &backplanes_[bp].busy;
    } else {
        const size_t idx = node_index(node_id);
        s = (idx != kNoNodeIndex && nodes_[idx].in_use) ? &nodes_[idx].busy : nullptr;
    }
    return s != nullptr && s->backoff && now_us < s->until_us;
}

CoreEngine::BusyVerdict CoreEngine::account_busy(const link::FrameFields& response,
                                                 uint64_t now_us) {
    // trunk §7 (#110 F1b, values ruled 2026-12-20 #1128; rulings 2026-12-21 on #157).
    l3::Header hdr{};
    l3::Bytes payload{};
    // mutant-ok(equivalent, cxx_init_const): a bool reads 42's low bit, 0 (assumed).
    bool is_busy = false;
    // Whether this answer is a VALID response at all, which trunk §6/§7 make the condition of
    // every recovery ("recovers ... on its first valid response"). decode_message() is
    // opcode-agnostic, so an answer carrying an opcode this build does not know still decodes and
    // is valid — CLAUDE.md rule 7's forward compatibility is untouched; what fails here is bytes
    // no reader can make a message of: a buffer shorter than a header, a payload_len that does not
    // match, or an OP_ERROR with no body to hold an error code. screen_response() cannot have
    // filtered those: it reads node_id and nothing else, and exempts a buffer too short to hold a
    // header (#158).
    bool decoded =
        l3::decode_message(response.payload, response.len, hdr, payload) == l3::Status::Ok;
    if (decoded && hdr.opcode == OP_ERROR) {
        // NOT l3::decode_error_resp(). That codec is right for a caller which must name the code it
        // hands on — it is closed over the generated ERROR_CODES table and caps the detail at
        // LIMIT_error_detail_max — and WRONG as §7's oracle, because §7 asks only whether the node
        // ANSWERED. Red team round 2 on #1228 found both halves of that: an ERROR whose code is
        // merely unallocated (the first value a future revision assigns) was scored "no answer at
        // all", so a node answering every poll promptly stayed SUSPECT and went OFFLINE — a
        // regression against main and against rule 7, whose unknown-is-ignored rule covers an
        // unknown error code exactly as it covers an unknown opcode; and an ERR_BUSY with a detail
        // over four bytes took the same path, so appending five bytes evaded §7's persistent-busy
        // bound outright — no count, no back-off, no failed transaction, for ever.
        //
        // protocol-l3 §3.1 puts the error code in byte 0 of the body, so the code byte alone
        // settles both questions this function asks. Read from the length-checked view
        // decode_message() produced and only after its length is tested, so it is total for any
        // bytes a node can send (rule 7) — the same shape as settle_completes_switch()'s read of a
        // decoded detail. A body of zero bytes names no code and is not an ERROR message at all;
        // that is the one OP_ERROR shape still scored Undecodable.
        decoded = payload.data != nullptr && payload.len >= 1u;
        is_busy = decoded && payload.data[0] == ERR_BUSY;
    }
    BusyState* s = busy_state(tx_node_);
    if (!decoded) {
        // Red team round 1 on #1228: taking the reset branch here wiped every count, the interval
        // and the back-off, so one unreadable frame per budget window made §7's persistent-busy
        // bound unreachable — never backed off, never SUSPECT, never OFFLINE. No busy field is
        // touched instead (ruling 2026-12-21, option (a)).
        //
        // trunk §7 "Undecodable answers" (amended 2026-12-22, #1240): by itself it is neither a
        // valid response nor a failed transaction, but TRUNK_suspect_after_failures of them in a
        // row are ONE failed transaction. The run then starts again, so a node that answers
        // nothing else fails once per run, not once per answer. Counted here because this is where
        // answers are read; link::HealthTracker gets a boolean and never a payload (ruling
        // 2026-12-20). An answer that never gets here — a timeout, a CRC failure, one
        // screen_response() discarded — leaves the run as it was, by construction.
        if (s == nullptr) {
            // No record to count a run in. Untracked, NOT Undecodable, so this answer's EFFECT is
            // the one it had before #1240 — but the mechanism differs on each leg, and red team
            // round 2 (BLOCKING-01) read the old wording here as claiming more than it should.
            // Stated per rule 11:
            //
            // BRIDGED (tx_node_ != tx_addr_): unchanged by construction. Before and after, the
            // verdict is one complete_request()'s `undecodable` test does not cover, so the
            // backplane is credited `answered`. `complete_request: an answer enrols the trunk
            // address with the health tracker and a timeout does not` (test_core_discovery.cpp)
            // pins exactly that for a bodyless OP_ERROR with node id 0; returning Undecodable here
            // would break it, which is why this arm exists at all. That the bridge is credited for
            // a frame it garbled on this one leg is a weakness INHERITED from main, not introduced
            // here; red team round 2 records it as MEDIUM-01. #1521 leaves it as it is: with no
            // record there is no module to charge (docs/OPEN-QUESTIONS.md 2026-12-28).
            //
            // OWN-BEHALF (tx_node_ == tx_addr_): unchanged in EFFECT only. complete_request() now
            // reaches health_.on_result(tx_addr_, true, ...) where before #1240 it reached nothing
            // — and that call moves no record, because link::HealthTracker keeps one for exactly
            // ADDR_backplane_min..ADDR_backplane_max (link/health.cpp is_node_addr(): `addr !=
            // ADDR_host && addr < kAddrCount`, with kAddrCount == ADDR_backplane_max - ADDR_host +
            // 1, held by the static_asserts in link/link_types.hpp) and busy_state() is non-null
            // for every one of those. So an own-behalf id that gets here is an id on_result()
            // discards on entry. That is a correspondence between two headers, not a local
            // property: demonstrated over the whole 8-bit address space by `#1240 (red team round
            // 2, BLOCKING-01): undecodable answers for ids with NO busy record ...`, which fails
            // if it ever breaks.
            //
            // Reachability, separately: not a state begin_request() leaves today — it names the
            // trunk address or an in-use module, and nothing releases a module while its request
            // is outstanding (a control on the current call sites, not a guarantee).
            return BusyVerdict::Untracked;
        }
        if (++s->undecodable_run < TRUNK_suspect_after_failures) {
            return BusyVerdict::Undecodable;
        }
        s->undecodable_run = 0;
        return BusyVerdict::UndecodableRun;
    }
    if (!reads_as_answer(hdr, tx_opcode_)) {
        // protocol-l3 §3.1 (ruling item 11, #1367): not an answer, so not the "valid response"
        // trunk §7 keys every recovery on. No count, interval, back-off or `exhausted` flag is
        // touched: one such message per budget window would otherwise reset them and make §7's
        // persistent-busy bound unreachable — the evasion closed above for unreadable frames, one
        // flag bit lower. Demonstrated by `#1367 ...: budget-1 busies and one ERROR without the
        // response flag, repeated, still reach SUSPECT ...`.
        //
        // It IS counted in §7's run, with the undecodable class (red team BLOCKING-01/02 on PR
        // #1538). §3.1 forbids reading this message as an answer, so the host learns from it
        // exactly what it learns from bytes no message can be read from — and §7 "Undecodable
        // answers" (amended 2026-12-22, #1240) already rules what that is worth:
        // TRUNK_suspect_after_failures in a row are ONE failed transaction, any valid answer
        // restarts the run. Without this nothing bounded a node that sends nothing else, and an
        // ERR_BUSY with bit0 clear — counted against the budget before #1367 — would have lost the
        // bound it had. §3.1's malformed rule ("the host treats it as a failed request") is
        // honoured here in the only currency these eight sites have; the parameter path keeps its
        // own, application-visible one (param_failure(kParamFailureNoErrorCode)).
        //
        // §7 names this class since the ruling of 2026-12-27 (docs/OPEN-QUESTIONS.md, #1367). It
        // can only ever charge a node that broke §3.1: every conforming answer carries bit0.
        //
        // ONE run for both classes, deliberately: two counters would let a node alternate the two
        // shapes and complete neither. Demonstrated by `#1367 ...: alternating an undecodable
        // answer with one that is not an answer is bounded ...`.
        //
        // Tested AFTER the undecodable arm, so an OP_ERROR with no body stays in that class
        // whatever its flags say.
        if (s == nullptr) {
            // No record to count a run in. Still charged neither way — NOT the undecodable arm's
            // Untracked, which complete_request() credits as an answer: a message that is not a
            // response must not ENROL an address. Demonstrated by `#1367 ...: it recovers neither
            // a SUSPECT nor an OFFLINE node and enrols nobody`.
            return BusyVerdict::NotAnAnswer;
        }
        if (++s->undecodable_run < TRUNK_suspect_after_failures) {
            return BusyVerdict::NotAnAnswer;
        }
        s->undecodable_run = 0;
        return BusyVerdict::NotAnAnswerRun;
    }
    if (s == nullptr) {
        return is_busy ? BusyVerdict::Untracked : BusyVerdict::NotBusy;
    }
    if (!is_busy) {
        // Ruling 2026-12-21 (#157, #1148): any valid non-ERR_BUSY answer from the node, to
        // whichever request asked for it (#1566), resets every count and the interval and ends the
        // back-off, reported once.
        const bool was_backed_off = s->backoff;
        *s = BusyState{};
        if (was_backed_off) {
            report(LifecycleKind::NodeBusyBackoffCleared, tx_node_);
        }
        return BusyVerdict::NotBusy;
    }
    // trunk §7 (#1240): a busy is a readable answer, so it ends an undecodable run — and only
    // that. (The branch above ends it with the rest of the state.)
    s->undecodable_run = 0;
    // Ruling 2026-12-21 (#157, #1149): "the same request" is the same opcode and payload to
    // this node, whatever its seq. A different request keeps its own count; when every slot is
    // in use the lowest count gives way, so the request that keeps being refused keeps its count.
    BusyRequestCount* slot = nullptr;
    BusyRequestCount* lowest = &s->requests[0];
    for (BusyRequestCount& r : s->requests) {
        if (r.used && r.opcode == tx_opcode_ && r.payload_len == tx_payload_len_ &&
            r.payload_crc == tx_payload_crc_) {
            slot = &r;
            break;
        }
        // Between EQUAL lowest counts the rule names no tie-break: either is "the lowest".
        // mutant-ok(accepted, cxx_lt_to_le): changes only which of two equal-lowest slots goes.
        if (!r.used || (lowest->used && r.count < lowest->count)) {
            lowest = &r;
        }
    }
    if (slot == nullptr) {
        slot = lowest;
        *slot = BusyRequestCount{true, tx_opcode_, tx_payload_len_, tx_payload_crc_, 0u};
    }
    ++slot->count;
    const uint64_t base_us = static_cast<uint64_t>(TRUNK_busy_backoff_base_ms) * kUsPerMs;
    const uint64_t ceiling_us = static_cast<uint64_t>(TRUNK_busy_backoff_ceiling_ms) * kUsPerMs;
    if (s->backoff) {
        // trunk §7: "backs off exponentially" — doubling per further busy, saturating.
        const uint64_t doubled = static_cast<uint64_t>(s->interval_us) * 2u;
        // mutant-ok(equivalent, cxx_lt_to_le): at doubled == ceiling both arms are the ceiling.
        s->interval_us = static_cast<uint32_t>(doubled < ceiling_us ? doubled : ceiling_us);
        s->until_us = now_us + s->interval_us;
    }
    if (slot->count >= TRUNK_busy_budget) {
        // trunk §7: TRUNK_busy_budget consecutive busies to one request are ONE failed
        // transaction. The count starts again, so a node that answers nothing but busy fails
        // once per budget, not once per busy.
        slot->count = 0;
        s->exhausted = true;
        if (!s->backoff) {
            s->backoff = true;
            s->interval_us = static_cast<uint32_t>(base_us);
            s->until_us = now_us + base_us;
            report(LifecycleKind::NodeBusyBackoff, tx_node_); // once per episode
        }
        return BusyVerdict::Exhausted;
    }
    return s->exhausted ? BusyVerdict::AfterExhaustion : BusyVerdict::WithinBudget;
}

void CoreEngine::complete_request(const link::MasterEvent& raw, uint64_t now_us) {
    const TxKind kind = tx_kind_;
    tx_kind_ = TxKind::None;
    if (kind == TxKind::None) {
        return; // a terminal event with nothing outstanding: not a path this engine creates
    }
    // trunk §5 / protocol-l3 §2 receiver rule (#110 F5, ruled 2026-09-06; #158): an answer whose
    // L3 node_id is neither the answering src nor a module assigned to one of its slots is
    // DISCARDED and counted, here, before anything below can read it. Everything below then sees
    // exactly what a transaction that timed out shows it (trunk §7): a failed transaction for
    // tx_addr_ in the health tracker, never a success, and no payload attributed to anyone. That
    // is the whole of "a discarded response does not complete the transaction" this layer can
    // keep: link::Master has already closed the transaction when it reports Answered, so its L2
    // retry with the same sequence (#158's AC) is not available without a change to link/, which
    // #158 excludes. Recorded in docs/OPEN-QUESTIONS.md 2026-12-21. Demonstrated by `#158
    // receiver rule: a backplane answering ONLY with foreign ids reaches SUSPECT ...`.
    //
    // protocol-l3 §3 (#1356): an answer that rule accepts but that does not come from the node
    // this request asked is refused HERE too, so it is the same failed transaction (trunk §7) and
    // is reported by the same !answered route below (spec FR-023).
    link::MasterEvent ev = raw;
    const bool discarded = ev.kind == link::MasterEvent::Answered && !screen_response(ev.response);
    const bool misaddressed = ev.kind == link::MasterEvent::Answered && !discarded &&
                              !screen_addressee(kind, ev.response);
    if (discarded || misaddressed) {
        // cxx_assign_const changes the constant this statement stores, and nothing else — not
        // which statement runs, so the two mutants here are about what the local carries
        // afterwards. For this one the mutant differs from the original only if the constant
        // substituted is Answered itself, and THAT one is killed: an Answered here makes
        // `answered` below true, so health_.on_result() records a SUCCESS for a discarded answer
        // and no BackplaneSuspect ever arrives. DEMONSTRATED at binary granularity: storing
        // Answered here turns test_core_response_filter red and leaves the other 31 binaries
        // green (`./pipeline.sh build unit`; had the kill not happened the whole suite would
        // have stayed green). Within it the case is `#158 receiver rule: a backplane answering
        // ONLY with foreign ids reaches SUSPECT after TRUNK_suspect_after_failures discarded
        // answers ...` — by construction of that test, whose run_until() on BackplaneSuspect
        // cannot settle once the discarded answer is scored a success. Its SURVIVAL in CI run
        // 50704134063 is therefore the evidence that the substituted constant is not Answered —
        // the shape link/master.cpp's own cxx_assign_const labels use (#139, rule 11); no
        // wording here asserts WHICH constant Mull picks. For every constant other than
        // Answered, `answered` is false exactly as it is for Failed, and ev.kind has no other
        // reader: ev is this function's own copy, its `answered` initialiser is the only read of
        // the field in core/ besides run_superframe()'s test of the raw event (by construction
        // for the copy; a control on core/'s current contents for "no other reader").
        // mutant-ok(equivalent, cxx_assign_const): every read of ev.kind sees "not Answered".
        ev.kind = link::MasterEvent::Failed;
        // Nothing reads link::MasterEvent::reason at all: link::Master writes it, and core/'s
        // only reads of a field named `reason` are ParamResult's L3 error code, a different
        // type. So no constant this statement could store changes any behaviour, and no test can
        // distinguish the mutant. A CONTROL on the current contents of core/ (rule 11), not a
        // guarantee — the store is kept because it is what makes the local indistinguishable
        // from a timed-out transaction for a future reader, and that reader is the moment this
        // label stops holding.
        // mutant-ok(equivalent, cxx_assign_const): nothing reads ev.reason, whatever it stores.
        ev.reason = link::MasterEvent::Timeout;
        ev.response = link::FrameFields{};
    }
    const bool answered = ev.kind == link::MasterEvent::Answered;
    // spec FR-027: the ACTUAL elapsed time of the transaction, from the injected time source
    // only (CLAUDE.md rule 3). Monotonic by the Clock contract, so the subtraction cannot wrap;
    // written the defensive way anyway, since a caller that rewinds now_us would otherwise turn
    // one bad call into a budget of ~2^64 microseconds.
    // At equality both forms give 0: now_us - tx_issued_us_ is 0 and so is the else branch.
    // mutant-ok(equivalent, cxx_ge_to_gt): at now_us == tx_issued_us_ both branches give 0.
    const uint64_t duration_us = now_us >= tx_issued_us_ ? now_us - tx_issued_us_ : 0u;
    budget_.remaining_us =
        // At equality both forms give 0: remaining_us - duration_us is 0 and so is the then branch.
        // mutant-ok(equivalent, cxx_ge_to_gt): at duration_us == remaining_us both branches give 0.
        duration_us >= budget_.remaining_us ? 0u : budget_.remaining_us - duration_us;

    // trunk §6/§7: every transaction's outcome is this trunk address's outcome, whether it
    // carried a status poll, a probe or a bridged module request — the health table is keyed by
    // L2 address (link/health.hpp) and knows nothing of module ids (R-03).
    // trunk §7 ERR_BUSY budget (#157). Read before the health result, because it decides it.
    const BusyVerdict busy = answered ? account_busy(ev.response, now_us) : BusyVerdict::NotBusy;
    // The hint link::HealthTracker gets for this transaction (it reads no payload). Only for a
    // request the trunk address answered on its OWN behalf: a bridged busy is the backplane
    // answering correctly for a module it could not reach (trunk §8), so the backplane stays
    // answered and the module is charged below. trunk §7: an exhausted budget is ONE failed
    // transaction; a busy after an exhaustion is not a valid response (ruling 2026-12-20, #1132),
    // so it is reported as neither — the SUSPECT dwell runs on.
    //
    // An answer that does not DECODE is reported as neither too: §7 ("Undecodable answers",
    // amended 2026-12-22, #1240) says it is neither a valid response, which §6 enrols on and §7's
    // 1 s dwell waits for, nor by itself a failed transaction. Scoring it a success was the other
    // half of the evasion the red team found on #1228 — it reset the tracker's failure run, so the
    // failures either side of it were never consecutive. The one that completes a run IS a failed
    // transaction, charged once and, like an exhaustion, only for the address's OWN answers: a
    // run a module's slot produced is no failure of the bridge's.
    //
    // A BRIDGED undecodable answer is not a success of the bridge's either, unlike a bridged busy
    // (a readable answer, which trunk §8 tells the bridge to give). Credited as one, it reset the
    // failures the bridge's own runs had earned, so a backplane garbling everything while one of
    // its slots was still being asked to IDENTIFY never left ENROLLED — demonstrated by the
    // "identifying" half of `#1240 ...: through the real scheduler and link::Master ...`, which
    // fails if `undecodable` below is conditioned on own_behalf. A healthy bridge in front of a
    // garbling module loses nothing: its own polls are readable and score it.
    //
    // A message protocol-l3 §3.1 does not let the host read as an answer (#1367) is reported the
    // same way, bridged or not, and counts in the same run: the host read no answer out of it, so
    // it is no more evidence than bytes it could not read at all. A trunk node whose OWN answers
    // are nothing else therefore reaches SUSPECT and OFFLINE like a garbling or a silent one (trunk
    // §7, ruling 2026-12-27, #1367). A MODULE's completed run is not charged here: it is the
    // module's own failed transaction, in the module-liveness block below (#1521).
    const bool own_behalf = tx_node_ == tx_addr_;
    // Neither a valid response nor, by itself, a failed transaction (§7).
    const bool no_answer_read =
        busy == BusyVerdict::Undecodable || busy == BusyVerdict::UndecodableRun ||
        busy == BusyVerdict::NotAnAnswer || busy == BusyVerdict::NotAnAnswerRun;
    // The answer that completed a run of them: ONE failed transaction (§7).
    const bool completed_run =
        busy == BusyVerdict::UndecodableRun || busy == BusyVerdict::NotAnAnswerRun;
    const size_t bp_idx = backplane_index(tx_addr_);
    // #1351 (maintainer ruling 2026-12-22, item 3): ONE failure, one party. A Discovered module's
    // silence that began after its backplane answered for itself is not charged here. It is held
    // until the backplane's next own outcome says whose it was — settle_bridged_silence(), and the
    // long note below. Charged here as well, three of them between two of its
    // polls (trunk §6 polls a backplane every few superframes when many are enrolled) declared
    // SUSPECT a backplane that had answered every poll of its own. An
    // answer the receiver rule discarded (#158) or the addressee rule refused (#1356) is no
    // silence: the backplane sent something for its slot, under a wrong id. It alone is charged,
    // here, at once (rulings 2026-12-27 and 2026-12-28; docs/OPEN-QUESTIONS.md "#1351: ...").
    const size_t node_idx = node_index(tx_node_);
    const bool held_silence = !answered && !discarded && !misaddressed && bp_idx != kNoNodeIndex &&
                              backplanes_[bp_idx].own_transaction_answered &&
                              node_idx != kNoNodeIndex && nodes_[node_idx].in_use &&
                              nodes_[node_idx].discovery == DiscoveryState::Discovered;
    // What trunk §7 makes of this transaction for the trunk address: a failure, or nothing at all.
    const bool own_failed =
        !answered || (own_behalf && (busy == BusyVerdict::Exhausted || completed_run));
    const bool own_neither =
        !own_failed && (no_answer_read || (own_behalf && busy == BusyVerdict::AfterExhaustion));
    if (!held_silence && !own_neither) {
        health_.on_result(tx_addr_, !own_failed, now_us);
        if (!own_failed && bp_idx != kNoNodeIndex) {
            // trunk §7: any valid response clears the run, and the silences held here are part of
            // it.
            backplanes_[bp_idx].held_silences = 0;
        }
    }

    if (bp_idx != kNoNodeIndex) {
        backplanes_[bp_idx].last_measured_duration_us = duration_us;
    }
    if (node_idx != kNoNodeIndex) {
        nodes_[node_idx].last_measured_duration_us = duration_us;
    }
    // An OWN-BEHALF transaction of a backplane's — its status poll, its slot map or its enrolment
    // probe — is the one whose L3 node id is the trunk address itself, so node_index() is
    // kNoNodeIndex for exactly those (the module-liveness block below is keyed off the same test,
    // the other way round). It is the second half of the bracket a deferred module silence waits
    // on: see settle_bridged_silence() and the long note below.
    // Only an outcome trunk §7 calls an answer or a failure can close it. One that is neither says
    // nothing about the bridge, so the silence waits for the next.
    if (bp_idx != kNoNodeIndex && node_idx == kNoNodeIndex && !own_neither) {
        settle_bridged_silence(tx_addr_, backplanes_[bp_idx], !own_failed, now_us);
    }
    // R-03 / spec FR-022: module liveness, DERIVED. node_index() is kNoNodeIndex for every
    // backplane address, so this runs for exactly the transactions whose L3 node id names a module
    // — a bridged IDENTIFY, READ_DESC, GET_EVENT or parameter operation (trunk §8) — and never for
    // a status poll, a slot map or an enrolment probe, whose health is the tracker's own and is
    // forwarded by on_notice() instead. A node whose slot emptied while its request was in flight
    // is skipped: its record has already been reset (reconcile_slot_map()) and FR-010 released its
    // id, so there is no module left to report on.
    //
    // DISCOVERED ONLY. spec US5 AS4 scopes the liveness transitions to "an enrolled module" and
    // AS1 makes NodeDiscovered the FIRST thing an application hears about a node, so a slot that
    // is reported occupied but whose IDENTIFY is never answered must not produce NodeSuspect /
    // NodeOffline for a node id the application has never seen. The discovery retries of such a
    // slot are unchanged (issue_demand() keeps offering it); they are simply not liveness
    // evidence. This runs BEFORE the response is dispatched below, so the transaction that itself
    // completes discovery is still judged against the state it was issued in.
    //
    // AN UNANSWERED one names no party YET, so it is Inconclusive here and DEFERRED — neither
    // charged to the module on the spot nor thrown away. trunk §5 puts no module on the trunk: what
    // failed to respond within T_resp, after trunk §7's retries, is the trunk ADDRESS. Charging it
    // there and nowhere else only decides the matter while the backplane's own L2 run is RUNNING:
    // the tracker declares on three CONSECUTIVE failures and any ok resets the run
    // (link/health.cpp, trunk §7), so a backplane that keeps answering its own polls and answers
    // nothing for its slot has the charge wiped every superframe. Charging the module instead,
    // unconditionally, is the other error: it hands ONE failure to two parties and lets a
    // backplane's own silence disqualify its modules from restore_nodes_behind()'s route back,
    // leaving a module reported NodeOffline indefinitely (review round 3). Charging it to neither
    // leaves a module that answers nothing undetectable: no NodeSuspect, no NodeOffline, no
    // BackplaneSuspect, for ever (red team round 4).
    //
    // The reading that costs nothing on either side is BRACKETING. A silence belongs to the slot
    // only when the backplane answered for ITSELF on both sides of it — before it
    // (BackplaneRecord::own_transaction_answered, tested here) and after it (settled in
    // settle_bridged_silence(), which the backplane's next own-behalf outcome runs). trunk §8 then
    // leaves nothing else it can be: a backplane "MUST begin its response within T_turn ... with
    // the module's reply if it is ready, otherwise ERR_BUSY ... or ERR_UNKNOWN_TARGET for a slot
    // with no live module", and "MUST NOT stall the trunk" (CLAUDE.md rule 6) — so a bridge that
    // demonstrably answers for itself and still produces nothing for its slot has a slot that
    // produced nothing to bridge. A silence with a failure of the backplane's own on either side is
    // the trunk address's: charged above when the failure came first, and by
    // settle_bridged_silence() when it comes after. Never both (ruling 2026-12-22, item 3; #1351).
    // Demonstrated by `US5 AS4: a backplane answering its OWN polls while never answering for its
    // slot condemns the MODULE ...` (red team round 4) and, for the trunk-address side,
    // `US5 AS5: module-addressed traffic that the BACKPLANE never answered is not evidence about
    // the module ...` (review round 3). Recorded in docs/OPEN-QUESTIONS.md 2026-12-20.
    if (node_idx != kNoNodeIndex && nodes_[node_idx].in_use &&
        nodes_[node_idx].discovery == DiscoveryState::Discovered) {
        // trunk §7 (#157): a module's exhausted busy budget is one failed transaction of the
        // module's own. Every other busy stays Inconclusive (classify_module_answer()).
        //
        // So is a completed run of answers no answer could be read from (#1521; ruling 2026-12-27,
        // docs/OPEN-QUESTIONS.md "Maintainer rulings on five design choices", item 1), of either
        // class §7 counts in it. The host cannot tell a garbling module from a garbling bridge, and
        // the ruling charges the module; the backplane was not charged above (own_behalf), so one
        // party is. An answer that completes no run stays Inconclusive. Demonstrated by the `#1521`
        // cases in test_core_evidence.cpp.
        const ModuleEvidence evidence =
            busy == BusyVerdict::Exhausted || completed_run ? ModuleEvidence::Unreachable
            : answered
                ? classify_module_answer(kind, tx_opcode_, ev.response.payload, ev.response.len)
                : ModuleEvidence::Inconclusive;
        note_module_outcome(tx_node_, nodes_[node_idx], evidence, now_us);
        if (held_silence) {
            // Half a bracket. The other half is the backplane's next own-behalf outcome.
            // Not for an answer the addressee rule refused (#1356): that is no silence. The
            // backplane did produce something for its slot, under the wrong id, and it alone was
            // charged for it above. Its own polls, when answered, wipe that charge, so with them
            // between refusals neither changes state (ruled 2026-12-27; note_answer_fault() warns).
            // Demonstrated by `#1356: a refused answer is no silence of the module's ...`.
            nodes_[node_idx].silence_unattributed = true;
            backplanes_[bp_idx].bridged_silence_outstanding = true;
            // As many as declare SUSPECT are enough to remember.
            if (backplanes_[bp_idx].held_silences != TRUNK_suspect_after_failures) {
                ++backplanes_[bp_idx].held_silences;
            }
        }
    }
    note_answer_fault(kind, ev, discarded || misaddressed);
    if (kind == TxKind::EventDrain && node_idx != kNoNodeIndex) {
        // This node's outstanding GET_EVENT is over, whatever it answered: whether another is
        // owed is decided by on_event_drain() below (a nonzero remaining_count) or by the next
        // status poll of its backplane that still reports a count (FR-015). Cleared BEFORE both
        // branches, so a failed drain leaves no node permanently marked as having one in flight.
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        nodes_[node_idx].event_drain_pending = false;
    }
    if (!answered) {
        // trunk §7 already retried this inside link::Master. Nothing is re-queued here: a node
        // still Identifying is picked up again by the next superframe's own scan, and an
        // unfinished descriptor read re-queues its chunk below only on an answer — the node
        // stays in ReadingDescriptor and its leader's entry keeps what it has, so the read
        // resumes rather than restarting. AS3's "retried, not abandoned" is that scan.
        // spec FR-023: link::Master has already spent trunk §7's retries on this transaction and
        // given up, so the operation has FAILED and the application is told — "exhaustion of the
        // link layer's own retry" is one of the three routes FR-023 names, and the only one with
        // no answer to read a reason from. No core-level retry, backoff or expiry is applied: that
        // policy is L2's (docs/OPEN-QUESTIONS.md 2026-09-06), and the item has already left the
        // ring, so one failed transaction is exactly one report.
        if (kind == TxKind::ParamGet || kind == TxKind::ParamSet) {
            report_param_outcome(kind, param_failure(kParamFailureNoErrorCode));
        }
        if (kind == TxKind::ReadDesc && node_idx != kNoNodeIndex) {
            // No progress was made, so this node has spent its one chunk attempt for this
            // superframe (NodeRecord::desc_stalled_superframe): the re-queued item below must not
            // be able to hold issue_demand()'s chunk ring against every other node.
            nodes_[node_idx].desc_stalled_superframe = superframe_;
            DescChunkItem again{};
            again.node_id = tx_node_;
            again.offset = tx_offset_;
            (void)desc_queue_.push(again);
        }
        return;
    }
    // spec FR-027/FR-028: charged against the fair share, which demotes or recovers the target.
    // After the measurements above, because the share and the charge both read what this
    // transaction actually cost, not what it was estimated to cost.
    //
    // And only for a transaction that ANSWERED, which is why this sits below the branch above
    // rather than beside the measurement. FR-028 demotes a target "whose measured transaction
    // durations consistently exceed their fair share"; a transaction that got no answer measured
    // no duration of that target's — what elapsed is link::Master's own retry and timeout window
    // (trunk §7, MEASURED at ~1270 us against a 500 us share), which is a property of the retry
    // policy and not of the silent target's cost. Charging it demoted a silent node, and its
    // backplane, after three failures and reported a BUDGET overrun for a trunk fault, stacked on
    // top of the SUSPECT/OFFLINE transitions health_ already reports for the same silence (red
    // team round 3 on PR #907, ATTACK A2). The two signals stay distinct. Neither charged nor
    // CLEARED: a failure leaves consecutive_overrun_superframes and overrun_history exactly as
    // they were, so silence cannot launder an outstanding demotion either.
    //
    // CLAUDE.md rule 11, the two halves separately (review round 4 on PR #907 — this attribution
    // previously named one case for both, and the clean slate that case started from could not
    // fail on a clear). The NO-CLEAR half is proved BY CONSTRUCTION: the !answered branch above
    // returns before account_overrun() is reached, so neither arm of set_demoted() runs on a
    // failure. Both halves are also DEMONSTRATED BY `FR-028: a transaction that never ANSWERS is
    // a trunk fault, not a budget overrun`, which runs on two slates — a clean one for the charge
    // and an already-demoted one for the clear.
    // budget_.remaining_us is still debited above: the superframe really did spend that time,
    // which is a separate question from whose fault it is.
    account_overrun(duration_us, kind);
    switch (kind) {
    case TxKind::StatusPoll:
        on_status_block(ev, now_us);
        break;
    case TxKind::SlotMap:
        on_slot_map(ev, now_us);
        break;
    case TxKind::Identify:
        on_identify(ev, now_us);
        break;
    case TxKind::ReadDesc:
        on_desc_chunk(ev, now_us);
        break;
    case TxKind::ParamGet:
        // spec FR-024: the answer is decoded and its value — or the failure it reports — is
        // enqueued against the request id this transaction carried (R-10). Decoded here and not
        // in a `case` of its own below, because a Get and a Set differ only in which answer
        // shape counts as success (protocol-l3 §3.1).
        report_param_outcome(kind, decode_get_answer(ev.response.payload, ev.response.len,
                                                     tx_param_id_, tx_param_scope_));
        break;
    case TxKind::ParamSet:
        // spec FR-023: only a FAILURE is reported, as LifecycleKind::ParamSetFailed; §3.1's
        // empty acceptance payload is silent (a Set carries no request id — data-model.md §6).
        report_param_outcome(kind, decode_set_answer(ev.response.payload, ev.response.len));
        break;
    case TxKind::EventDrain:
        on_event_drain(ev, now_us);
        break;
    case TxKind::SelectChannel:
        // protocol-l3 §3.2: an ACCEPTANCE (an empty payload) reports nothing — completion is the
        // CHANNEL_SETTLED event (on_event_drain() above) and an accepted switch that never settles
        // is FR-013's deadline (tick_switch_timeouts()). An ERROR answer — the module refusing the
        // switch, or trunk §8's bridged ERR_BUSY — is the other way the switch ends, and it ends
        // HERE: the outstanding switch is cleared and reported at once as
        // LifecycleKind::ChannelSwitchRefused carrying the error code, so the application learns
        // the module's answer when the module gives it, and the node's one switch slot is free
        // again, rather than waiting out the declared window to be told it was a timeout.
        // RULED: docs/OPEN-QUESTIONS.md 2026-12-20 "Maintainer rulings on seven pending entries",
        // item 1, option (c) of the same day's T035/T036 entry, reading 3 — which supersedes the
        // earlier stated choice of leaving the switch outstanding for the deadline to report
        // (issue #1123). An UNANSWERED SELECT_CHANNEL (link failure) never reaches this line —
        // the `!answered` branch above returns first — so it still stays outstanding and is still
        // reported by FR-013's deadline; that path is unchanged BY CONSTRUCTION.
        on_select_channel_answer(ev);
        break;
    case TxKind::Probe:
    case TxKind::None:
        // A probe's whole outcome is health_.on_result() above (trunk §6's enrolment rotation);
        // its payload carries nothing this engine reads.
        break;
    }
}

void CoreEngine::on_status_block(const link::MasterEvent& ev, uint64_t now_us) {
    (void)now_us;
    // trunk §6 / spec FR-002: the status poll "also collects event_pending counts", and FR-015
    // makes a nonzero count the trigger for draining that node's queue. protocol-l3 §3.3's block
    // is seven fixed bytes; only `event_pending` is read here — the other six are User Story 3's
    // and User Story 5's business, and reading a field nothing acts on would be a claim about
    // behaviour that does not exist.
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok) {
        return;
    }
    // protocol-l3 §3.1: an ERROR answer is opcode OP_ERROR with flags.error set, not a status
    // block. A target that refuses the poll reports no events this superframe; the next poll of
    // the same address re-reads the same LEVEL (FR-015 is "the most recent poll's count"), so
    // nothing is lost by declining to interpret this one. Nor is a message that is no response, or
    // a GET_STATUS marked as an error (§3.1, ruling item 11, #1367).
    if (hdr.opcode != OP_GET_STATUS || !reads_as_answer(hdr, OP_GET_STATUS)) {
        return;
    }
    l3::StatusBlock blk{};
    if (l3::decode_status_block(payload.data, payload.len, blk) != l3::Status::Ok) {
        return;
    }
    if (blk.event_pending == 0) {
        return; // nothing queued behind this address: FR-015's trigger is a NONZERO count
    }
    // WHOSE events a status poll's count is, and why the fan-out below (CLAUDE.md rule 11 — this
    // is a STATED reading of an under-specified artefact, recorded with its alternatives in
    // docs/OPEN-QUESTIONS.md 2026-11-23, not a property proved here).
    //
    // FR-002 says the engine must collect that poll's event_pending count "for every node it
    // reports on", but protocol-l3 §3.3's block carries exactly ONE count and §3.1 addresses
    // GET_STATUS to a node — and trunk §6's superframe gives a status poll to every enrolled
    // BACKPLANE, never to a module (FR-002, issue_next() above). v1 has no per-slot event
    // attribution anywhere on the wire: no per-slot mask in the status block, and IRQ# sampling
    // and backplane event caching are hardware/f4-simrig matters (docs/omgp-spec-v0.7.md A12).
    // So a backplane's count is read as a SUMMARY over the modules it bridges for — the reading
    // docs/OPEN-QUESTIONS.md's 2026-09-03 entry already assumes ("a backplane that answers event
    // reads from its own prefetch cache, which the event_pending status summary already gestures
    // at") — and the host resolves WHICH module by asking them: ONE EventDrainItem per poll that
    // reports a count, for the next Discovered module behind that backplane in rotation
    // (BackplaneRecord::event_sweep_next_id), each answered EVT_NONE by a module with nothing
    // queued, which terminates its own drain (protocol-l3 §3.4, on_event_drain() below).
    //
    // ONE PER POLL, not one per sibling, and this is the measured half rather than a stated
    // reading: an EventDrainItem for every Discovered module on every poll that reports a count
    // costs k GET_EVENTs per poll period for ever for a count the backplane cannot justify, and
    // since events are drained ahead of the other demand kinds (FR-020) those sweeps hold the
    // backplane's own slots out of discovery — 5 of 16 modules in 400 superframes against 16 of 16
    // for a backplane reporting none, which is what US1 AS3 and SC-006 forbid. Demonstrated by
    // `SC-006/US1 AS3: a backplane's standing event_pending does not delay the discovery of the
    // modules behind it`, which fails on the fan-out-to-every-sibling form. The rotation costs a
    // module behind a reporting backplane up to k polls to be ASKED, which is latency the missing
    // attribution already owed and which no case can observe at k = 1.
    //
    // ONE PER POLL IS NOT THE WHOLE BOUND, and this too is measured. US1 AS3's subject is "any
    // other slot or BACKPLANE": a bound per (backplane, poll) is still B sweeps per poll period at
    // B reporting backplanes, which took every demand slot there was — 5 of 32 modules discovered
    // in 400 superframes at B >= 2, against 32 of 32 at B = 0 (demonstrated by `SC-006/US1 AS3:
    // SEVERAL backplanes' ...`, red before the floor). The host-wide bound is issue_demand()'s
    // FR-020 floor, which also covers an endless honest backlog that no sweep-side bound could.
    //
    // Bounded, and idempotent (CLAUDE.md rule 2): at most one item per node (event_drain_pending),
    // one GET_EVENT per node per superframe turn (FR-025), one sweep step per status poll here,
    // and GET_EVENT is the protocol's own "drain one, repeat until empty" operation. While
    // non-event work is pending, events get at least every second superframe's demand phase and
    // that work gets the rest (issue_demand()); with none pending the floor is not engaged. That
    // is demonstrated by the FR-020 floor cases for the numbers they measure and ASSUMED beyond
    // them. The cost of the missing attribution is paid in demand slots, never in a status poll's
    // or the probe's place (FR-028).
    const size_t polled = node_index(tx_node_);
    if (polled != kNoNodeIndex) {
        // The poll named a MODULE id. Not a path trunk §6's plan creates today; written as the
        // first case because it is the unambiguous one — a module's own count is its own — so a
        // later story that polls a module directly needs no change here.
        if (nodes_[polled].in_use && nodes_[polled].discovery == DiscoveryState::Discovered) {
            queue_event_drain(nodes_[polled], tx_node_);
        }
        return;
    }
    const size_t bp = backplane_index(tx_addr_);
    if (bp == kNoNodeIndex) {
        return; // neither a module nor a backplane address: no record to sweep
    }
    sweep_one_module_for_events(backplanes_[bp], tx_addr_);
}

void CoreEngine::sweep_one_module_for_events(BackplaneRecord& backplane, uint8_t backplane_addr) {
    // One step of the rotation described in on_status_block(): the first Discovered module behind
    // `backplane_addr`, starting from where the last sweep left off and wrapping once. Bounded by
    // the module-id span, allocation-free, and it queues at most one item (CLAUDE.md rule 5).
    constexpr unsigned kSpan =
        static_cast<unsigned>(ADDR_module_max) - static_cast<unsigned>(ADDR_module_min) + 1u;
    unsigned start = static_cast<unsigned>(backplane.event_sweep_next_id);
    // mutant-ok(equivalent, cxx_lt_to_le): start == ADDR_module_min resets to the same value.
    if (start < ADDR_module_min || start > ADDR_module_max) {
        start = ADDR_module_min; // a cursor outside the span (never written here) restarts it
    }
    const unsigned offset = start - static_cast<unsigned>(ADDR_module_min);
    // mutant-ok(equivalent, cxx_lt_to_le): the extra pass repeats n == 0, already passed over.
    for (unsigned n = 0; n < kSpan; ++n) {
        const uint8_t id = static_cast<uint8_t>(ADDR_module_min + ((offset + n) % kSpan));
        NodeRecord& node = nodes_[node_index(id)];
        // Discovered only: a node still being identified or read has no descriptor yet, and
        // drain_events() drops an item for one rather than addressing it. A node that already has
        // an item queued or a GET_EVENT outstanding is passed over rather than counted as this
        // poll's step, so one busy module does not consume every sweep its siblings are owed.
        if (!node.in_use || node.backplane_addr != backplane_addr ||
            node.discovery != DiscoveryState::Discovered || node.event_drain_pending) {
            continue;
        }
        queue_event_drain(node, id); // a probe: the count names the backplane, not this slot
        // Advanced whether or not the ring accepted the push: a refusal is a latency cost the
        // next poll pays for this module (queue_event_drain()), and holding the cursor still would
        // spend every poll of a full ring on the same module.
        backplane.event_sweep_next_id =
            static_cast<uint8_t>(ADDR_module_min + ((offset + n + 1u) % kSpan));
        return;
    }
}

void CoreEngine::queue_event_drain(NodeRecord& node, uint8_t node_id) {
    if (node.event_drain_pending) {
        return; // already queued, or a GET_EVENT for it is outstanding
    }
    EventDrainItem item{};
    item.node_id = node_id;
    item.order = next_event_order_;
    if (event_queue_.push(item)) {
        ++next_event_order_;
        node.event_drain_pending = true;
        return;
    }
    // R-07's ring refused (drop-newest, core/core_types.hpp): nothing is queued and the flag
    // stays false, so the next poll that still reports a count offers this node again. A refusal
    // costs latency, never the event itself — the events stay on the module, which is where
    // GET_EVENT's own "repeat until empty" contract leaves them (protocol-l3 §3.1).
}

void CoreEngine::on_event_drain(const link::MasterEvent& ev, uint64_t now_us) {
    const size_t idx = node_index(tx_node_);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
        return; // the slot emptied (FR-010) while this GET_EVENT was in flight
    }
    NodeRecord& node = nodes_[idx];
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok) {
        return; // CLAUDE.md rule 7: an answer this host cannot read is ignored, never fatal
    }
    if (!reads_as_answer(hdr, OP_GET_EVENT)) {
        // protocol-l3 §3.1 (ruling item 11, #1367): no response, or malformed. No event is read
        // from it and FR-026's run is neither extended nor ended; the next poll asks again.
        return;
    }
    if (hdr.opcode != OP_GET_EVENT) {
        // An ERROR answer — trunk §8 MANDATES ERR_BUSY from a bridge whose module bus is not
        // ready, so this is the common first answer, not a corner. Nothing is delivered and
        // nothing is re-queued HERE: the node is offered again by the next poll of its backplane
        // that still reports a count (FR-015's level), which is what keeps a permanently-refusing
        // node from holding the event ring — drained first (FR-020) — against every other node's
        // own events, the pathology NodeRecord::desc_stalled_superframe records for READ_DESC.
        return;
    }
    l3::GetEventResp resp{};
    if (l3::decode_get_event_resp(payload.data, payload.len, resp) != l3::Status::Ok) {
        // Rule 7 again, and the one place this host's forward compatibility is NARROWER than the
        // rule's "unknown event types are ignored" would allow: l3::decode_get_event_resp refuses
        // an event_type outside protocol-l3 §3.4's own set (l3/l3_payload.cpp's valid_event),
        // so an unallocated 0x05..0xEF code is ignored HERE rather than delivered verbatim.
        // Ignoring it is exactly rule 7; delivering it would need an l3/ change, which is this
        // task's own Out of scope (recorded in docs/OPEN-QUESTIONS.md 2026-11-23). Reserved and
        // user-defined codes the codec DOES accept are passed through below untouched.
        return;
    }
    if (resp.event_type == EVT_NONE) {
        // protocol-l3 §3.4: the queue is empty. Draining terminates — no ModuleEvent, no re-queue,
        // and the node's run of "more" answers ends (FR-026) — which is what makes the fan-out
        // above safe for a module that never had an event at all.
        node.event_more_run = 0;
        return;
    }
    // spec FR-011 / protocol-l3 §3.2/§3.4 (tasks.md T036, #1124): a CHANNEL_SETTLED naming the
    // channel AND the seq of the SELECT_CHANNEL this node has outstanding on the wire is that
    // switch's COMPLETION, and is reported as LifecycleKind::ChannelSettled instead of the generic
    // ModuleEvent. Any other CHANNEL_SETTLED — for a node with nothing outstanding, a switch not
    // yet issued, another channel, or another request's seq — falls through to the generic path
    // and is delivered, never acted on and never dropped (§3.4's host rule plus CLAUDE.md rule 7).
    // See settle_matches().
    const bool settled = resp.event_type == EVT_CHANNEL_SETTLED && settle_matches(node, resp);
    // spec FR-016: delivered verbatim, in the order the module reported them (one event per
    // GET_EVENT, in the module's own queue order, and K = 1 means each of this node's later
    // events is a later turn's — so the order the application sees IS the module's).
    LifecycleEvent lifecycle{};
    lifecycle.node_id = tx_node_;
    if (settled) {
        // The switch is over. Cleared HERE, which is what keeps tick_switch_timeouts() from
        // reporting a timeout for a switch that completed inside its window, and what makes the
        // next select_channel() for this node admissible again (AS3's second half).
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        node.switch_outstanding = false;
        lifecycle.kind = LifecycleKind::ChannelSettled;
        // data-model.md §7 marks module_event_* "meaningful only for the matching kind", which is
        // ModuleEvent — so a ChannelSettled carries none of them, and in particular consumes no
        // row of the detail arena. The (channel, seq) bytes are not lost to the application: it
        // asked for this channel and the engine accepted the settle only for that channel and the
        // seq of its own issued request, so the delivery's node_id and the caller's own request
        // already carry everything §3.4's detail says.
    } else {
        lifecycle.kind = LifecycleKind::ModuleEvent;
        lifecycle.module_event_type = resp.event_type;
        // `remaining_count` is carried to the application as the module sent it and is read below
        // only against zero: it sizes nothing and bounds no loop (#110 F6, spec FR-025).
        lifecycle.module_event_remaining = resp.remaining_count;
        // The detail bytes go into this engine's own arena (core_engine.hpp's event_detail_),
        // never the decoder's view of link::Master's buffer: that buffer is reused by the next
        // poll() (link/master.hpp:16-23) and this delivery is drained arbitrarily later (FR-021).
        const bool copyable = resp.detail.data != nullptr && resp.detail.len > 0 &&
                              resp.detail.len <= kMaxEventDetailBytes;
        // The same test the enqueue below applies, so bytes are never written for a delivery the
        // ring then refuses (#1348).
        if (copyable && lifecycle_admissible(lifecycle.kind)) {
            uint8_t* slot = event_detail_[event_detail_next_];
            for (uint8_t i = 0; i < resp.detail.len; ++i) {
                slot[i] = resp.detail.data[i];
            }
            lifecycle.module_event_detail = slot;
            lifecycle.module_event_detail_len = resp.detail.len;
        }
    }
    if (enqueue_lifecycle(lifecycle) && lifecycle.module_event_detail != nullptr) {
        // Consumed only by an enqueue that succeeded, which is half of the arena's
        // by-construction argument (core_engine.hpp).
        event_detail_next_ = (event_detail_next_ + 1u) % LIMIT_max_nodes;
    }
    // spec FR-026, charged on every event DRAINED rather than on every one the §8a ring accepted:
    // a full pending ring is the application being slow (FR-021), and a flood defence that a slow
    // application disarms is no defence. The refused delivery is counted in dropped_deliveries_.
    note_event_drained(node, tx_node_, now_us, resp.remaining_count > 0);
    if (resp.remaining_count > 0) {
        // spec FR-015/FR-025: the remainder is this node's NEXT turn, never a second GET_EVENT
        // inside this superframe — event_drained_superframe (set at issue time) is what makes
        // that true, so the re-queue here cannot shorten the turn it waits for.
        queue_event_drain(node, tx_node_);
    }
}

void CoreEngine::note_event_drained(NodeRecord& node, uint8_t node_id, uint64_t now_us, bool more) {
    if (!more) {
        node.event_more_run = 0; // the module said it has no more: whatever came before was finite
        return;
    }
    // Saturating at the threshold: the run is only ever compared against it, and a faulted node is
    // not drained, so the count cannot meaningfully pass it — the clamp keeps a defensive caller
    // (the seam) from wrapping a uint16_t.
    if (node.event_more_run < kEventRunFaultThreshold) {
        ++node.event_more_run;
    }
    if (node.event_faulted || node.event_more_run < kEventRunFaultThreshold) {
        return;
    }
    // spec FR-026: the N-th consecutive "more" answer. The node stops being drained
    // (drain_events() skips it) and is reported ONCE for this episode; the hold runs from here
    // and ends in release_event_fault_after_hold().
    node.event_faulted = true;
    node.event_more_run = 0;
    node.event_fault_start_us = now_us;
    LifecycleEvent faulted{};
    faulted.kind = LifecycleKind::NodeEventFault;
    faulted.node_id = node_id;
    // The flag is set whether or not the report is accepted: §8a's ring is drop-newest and a
    // refused report is counted in dropped_deliveries_, but the DEFENCE must not depend on the
    // application having room for the news (CLAUDE.md rule 11 — proved by construction here:
    // the assignment above precedes this call and nothing below undoes it).
    (void)enqueue_lifecycle(faulted);
}

void CoreEngine::release_event_fault_after_hold(NodeRecord& node, uint8_t node_id,
                                                uint64_t now_us) {
    if (!node.event_faulted) {
        return;
    }
    // Monotonic by the Clock contract, so this subtraction cannot wrap; written defensively all
    // the same, as complete_request() does — a caller that rewound now_us would otherwise open a
    // hold of ~2^64 us that never ends.
    const uint64_t start = node.event_fault_start_us;
    // mutant-ok(equivalent, cxx_ge_to_gt): at now_us == start both forms give elapsed 0.
    const uint64_t elapsed = now_us >= start ? now_us - start : 0u;
    if (elapsed < kEventFaultHoldUs) {
        return;
    }
    // spec FR-026: "MUST NOT have further events drained from it until ..." — the hold has run its
    // course, so the fault is cleared and draining resumes on this node's next turn. The run starts
    // again from zero: a node that is still flooding earns a fresh fault after another N answers.
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    node.event_faulted = false;
    node.event_more_run = 0;
    LifecycleEvent cleared{};
    cleared.kind = LifecycleKind::NodeEventFaultCleared;
    cleared.node_id = node_id;
    (void)enqueue_lifecycle(cleared);
}

void CoreEngine::tick_event_fault_holds(uint64_t now_us) {
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (node.in_use) {
            release_event_fault_after_hold(node, id, now_us);
        }
    }
    // #1347: a hold whose slot is vacant when it ends. No record carries it, so it ends here, and
    // is reported here — under the backplane address and slot, because the node id the fault named
    // may by now belong to a module in another slot.
    for (uint8_t addr = ADDR_backplane_min; addr <= ADDR_backplane_max; ++addr) {
        BackplaneRecord& bp = backplanes_[backplane_index(addr)];
        if (!bp.event_hold_vacant) {
            continue;
        }
        // mutant-ok(equivalent, cxx_init_const): a bool reads 42's low bit, 0 (assumed).
        bool left = false;
        for (size_t slot = 0; slot < LIMIT_bp_slot_map_max_slots; ++slot) {
            const uint64_t until = bp.event_hold_until_us[slot];
            if (until == 0) {
                continue;
            }
            if (now_us < until) {
                left = true;
                continue;
            }
            bp.event_hold_until_us[slot] = 0;
            LifecycleEvent cleared{};
            cleared.kind = LifecycleKind::NodeEventFaultCleared;
            cleared.node_id = addr;
            cleared.slot = static_cast<uint8_t>(slot);
            (void)enqueue_lifecycle(cleared);
        }
        bp.event_hold_vacant = left;
    }
}

void CoreEngine::on_slot_map(const link::MasterEvent& ev, uint64_t now_us) {
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok) {
        return;
    }
    // protocol-l3 §3.1: an ERROR answer is opcode OP_ERROR with flags.error set, not a
    // BP_SLOT_MAP payload. A backplane that refuses the poll is simply not reconciled this
    // superframe; its occupancy is absolute state and re-converges on the next one. The same goes
    // for a message that is no response, or a BP_SLOT_MAP marked as an error (§3.1, ruling item 11,
    // #1367): no slot is assigned or released on it.
    if (hdr.opcode != OP_BP_SLOT_MAP || !reads_as_answer(hdr, OP_BP_SLOT_MAP)) {
        return;
    }
    l3::BpSlotMapResp resp{};
    if (l3::decode_bp_slot_map_resp(payload.data, payload.len, resp) != l3::Status::Ok) {
        return;
    }
    reconcile_slot_map(tx_addr_, resp, now_us);
}

void CoreEngine::on_identify(const link::MasterEvent& ev, uint64_t now_us) {
    const size_t idx = node_index(tx_node_);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
        return; // the slot emptied while this IDENTIFY was in flight
    }
    NodeRecord& node = nodes_[idx];
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok) {
        return;
    }
    if (hdr.opcode != OP_IDENTIFY || !reads_as_answer(hdr, OP_IDENTIFY)) {
        // trunk §8: a backplane answers on a slot's behalf — ERR_UNKNOWN_TARGET for a slot with
        // no live module, ERR_BUSY while the module bus is still working — rather than holding
        // the trunk response open. Either is a valid L2 answer and not an identity: the node
        // stays Identifying and the next superframe's scan tries again (User Story 1 AS3). So does
        // one whose "identity" came in a message that is no response, or marked as an error
        // (protocol-l3 §3.1, ruling item 11, #1367).
        return;
    }
    l3::IdentifyResp resp{};
    if (l3::decode_identify_resp(payload.data, payload.len, resp) != l3::Status::Ok) {
        return;
    }
    // protocol-l3 §4.2: on a MAJOR mismatch the host "refuses normal operation, module stays
    // discoverable" (#1573, maintainer ruling 2026-12-29). Before anything else in the answer is
    // used: another major may have redefined it, so it must not become this attach's first
    // desc_crc, nor hit the cache. `minor` is not looked at, which §4.2 allows.
    // The module draws no traffic but the IDENTIFY above, because every other module-addressed pass
    // is gated on Discovered or ReadingDescriptor (by construction, as for DescriptorUnreadable).
    if (resp.major != PROTOCOL_MAJOR) {
        node.discovery = DiscoveryState::VersionMismatch;
        node.version_recheck_us = now_us + kVersionRecheckUs;
        if (!node.version_mismatch_reported) {
            LifecycleEvent mismatch{};
            mismatch.kind = LifecycleKind::NodeVersionMismatch;
            mismatch.node_id = tx_node_;
            mismatch.identified_major = resp.major;
            node.version_mismatch_reported = enqueue_lifecycle(mismatch);
        }
        return;
    }
    // protocol-l3 §4: "A desc_crc that changes without a re-insertion is itself a fault signal,
    // not a cue to re-read." The first IDENTIFY answer of this attach records it; a different
    // one later, with the record never reset between (R-06: only an attach or a detach resets
    // it), is that signal. No read is scheduled for the new one.
    if (node.attach_crc_known && resp.desc_crc != node.attach_crc) {
        enter_descriptor_unreadable(tx_node_, node, LifecycleKind::NodeDescriptorChanged);
        return;
    }
    node.attach_crc_known = true;
    node.attach_crc = resp.desc_crc;
    // spec FR-006: module type, descriptor length and descriptor CRC learned here.
    node.module_type = resp.module_type;
    node.desc_len = resp.desc_len;
    node.desc_crc = resp.desc_crc;

    // spec FR-008 (T021): the descriptor cache, keyed by what an IdentifyResp can actually
    // form — see core/core_types.hpp's note on NodeRecord::module_type for why that is not the
    // MODEL_ID triple FR-008's wording names.
    DescriptorCacheEntry* entry = find_descriptor(resp.module_type, resp.desc_len, resp.desc_crc);
    if (entry != nullptr && entry->complete) {
        mark_discovered(node, tx_node_, *entry); // SC-004: no descriptor read at all
        return;
    }
    node.discovery = DiscoveryState::ReadingDescriptor;
    // A fresh read, whatever the last one did: a node that comes back through IDENTIFY starts
    // un-stalled, so one refused chunk does not deprioritise it for the rest of its life.
    node.desc_stalled_superframe = 0;
    if (entry != nullptr) {
        // Another node is already reading what this one's key describes. This one waits for that
        // read and contributes nothing to it (ruling 2026-12-26, item 2, #1362: the key is only
        // what the module claims, so its bytes may be anything). attach_descriptor() picks up every
        // waiter if the read is admitted; if it is not, or is abandoned, resume_desc_read() finds
        // no entry and the waiter reads for itself.
        return;
    }
    entry = claim_descriptor(resp.module_type, resp.desc_len, resp.desc_crc);
    if (entry == nullptr) {
        // R-12's graceful degradation, in the only shape core/ can offer it: a cache entry IS
        // the reassembly buffer (core/core_types.hpp), so with none free there is nowhere to
        // put the bytes. The node drops back to Identifying and is retried; it is never
        // reported Discovered on a descriptor that was never read. A DIVERGENCE from
        // data-model.md §5's "read fresh rather than cached", which assumes a staging area this
        // engine deliberately does not carry (128 x LIMIT_max_descriptor_bytes) — recorded in
        // docs/OPEN-QUESTIONS.md (2026-09-28).
        node.discovery = DiscoveryState::Identifying;
        return;
    }
    entry->filler_node = tx_node_; // #1362: the one node whose chunks this entry takes
    if (resp.desc_len == 0) {
        // A module with an empty descriptor: nothing to read, so the read is finished on arrival.
        // #1257 (maintainer ruling 2026-12-21) makes this an ADMISSION, not a shortcut past one:
        // it goes through finish_descriptor() like a blob read chunk by chunk, so the validator
        // runs on every descriptor. Zero bytes carry none of protocol-l3 §4.1's required records,
        // so the verdict is always FailsValidation — stated here rather than short-circuited, so
        // the one admission rule lives in one place. No content CRC is compared on this arm: that
        // comparison lives in on_desc_chunk(), above its finish_descriptor() call, and no chunk is
        // ever read here. The arm reaches the same verdict either way.
        finish_descriptor(*entry);
        return;
    }
    DescChunkItem first{};
    first.node_id = tx_node_;
    first.offset = 0;
    if (!desc_queue_.push(first)) {
        // R-07: the ring refused. Nothing is partially queued; the node returns to Identifying
        // and the whole read is re-decided next time, rather than leaving a claimed entry with
        // no reader.
        discard_descriptor(*entry);
        node.discovery = DiscoveryState::Identifying;
    }
}

void CoreEngine::on_desc_chunk(const link::MasterEvent& ev, uint64_t now_us) {
    (void)now_us;
    const size_t idx = node_index(tx_node_);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use) {
        return;
    }
    NodeRecord& node = nodes_[idx];
    DescriptorCacheEntry* entry = find_descriptor(node.module_type, node.desc_len, node.desc_crc);
    if (entry == nullptr || entry->complete) {
        return; // the entry was completed or reclaimed while this chunk was in flight
    }
    if (entry->filler_node != tx_node_) {
        // Ruling 2026-12-26, item 2 (#1362): one module fills an entry at a time. The entry this
        // node's key finds is another's to fill, so nothing in this answer — a chunk, a fault or an
        // ERROR — may touch it. Every byte of an entry's blob and every abort below is therefore
        // the filler's own, by construction of this return, and a splice of two modules' bytes
        // (#1343) cannot be assembled here. Demonstrated by `#1362: on_desc_chunk() writes nothing,
        // frees nothing and queues nothing on the answer of a node that is not filling the entry`.
        return;
    }
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok ||
        hdr.opcode != OP_READ_DESC || !reads_as_answer(hdr, OP_READ_DESC)) {
        // An ERROR answer (trunk §8), an undecodable one, or a chunk in a message that is no
        // response or is marked as an error (protocol-l3 §3.1, ruling item 11, #1367): re-ask for
        // the SAME offset. The request is idempotent (CLAUDE.md rule 2) and the entry keeps what it
        // already holds.
        // No byte was added, so this node has spent its one chunk attempt for this superframe —
        // trunk §8 MANDATES ERR_BUSY for a bridge whose module bus is not ready (CLAUDE.md rule
        // 6) and trunk §10.5 leaves a persistent busy unbounded at L2, so an endlessly refused
        // read is a spec-conformant rig, not a hostile one, and it must not be able to hold the
        // chunk ring against every other node (NodeRecord::desc_stalled_superframe).
        node.desc_stalled_superframe = superframe_;
        DescChunkItem again{};
        again.node_id = tx_node_;
        again.offset = tx_offset_;
        (void)desc_queue_.push(again);
        return;
    }
    l3::ReadDescResp resp{};
    if (l3::decode_read_desc_resp(payload.data, payload.len, resp) != l3::Status::Ok) {
        // Nothing is re-queued: retry_stalled_desc() picks this node up from what its entry holds
        // (the recovery sweep skips a stalled node — it is that pass's business). It is still a
        // superframe's attempt spent, or the retry — which resumes from the entry either way —
        // would re-issue for this same node for the rest of the superframe and starve the others.
        node.desc_stalled_superframe = superframe_;
        return;
    }
    // protocol-l3 §3.1 READ_DESC response rule (#110 F8, #161): "a READ_DESC response MUST carry
    // the requested offset ... A violation ... is a module fault, not a retry condition." The
    // read is ABANDONED and the node goes back to IDENTIFY, as for the zero-length and
    // over-long answers below; the requests it spent stay spent against §4's budget.
    if (resp.offset != tx_offset_) {
        discard_descriptor(*entry);
        node.discovery = DiscoveryState::Identifying;
        return;
    }
    // The answer DID echo what was asked, but that is not where the reassembly stands: the request
    // was queued for an earlier read of this node's, since abandoned and begun again. Not a module
    // fault, so the old rule stands: the chunk is DROPPED rather than written somewhere else in the
    // blob, so no answer can scatter bytes through a cached descriptor (CLAUDE.md rule 7).
    if (resp.offset != entry->received) {
        node.desc_stalled_superframe = superframe_; // no progress: one attempt per superframe
        DescChunkItem again{};
        again.node_id = tx_node_;
        again.offset = entry->received;
        (void)desc_queue_.push(again);
        return;
    }
    const uint16_t room = static_cast<uint16_t>(entry->len - entry->received);
    // protocol-l3 §3.1 / §4.1: a chunk carrying MORE bytes than the desc_len this node's own
    // IDENTIFY advertised still has room for is a node contradicting itself — every request this
    // engine sends asks for kDescChunkMax, so the last chunk of a descriptor whose length is not
    // a multiple of it is where an over-serving node shows up (with desc_len at
    // LIMIT_max_descriptor_bytes the surplus would be written past the blob entirely). The read
    // is ABANDONED and the node retried from IDENTIFY — where a changed desc_len is re-learned —
    // rather than the surplus being silently truncated and the node credited with a descriptor it
    // did not serve (CLAUDE.md rule 7: never over-write on arbitrary bytes). Same disposition as
    // the zero-length and CRC-mismatch answers below, for the same reason.
    if (resp.bytes.len > room) {
        discard_descriptor(*entry);
        node.discovery = DiscoveryState::Identifying;
        return;
    }
    // take <= room holds by the guard above; the min() is a redundant second bound kept so the
    // write stays inside blob[LIMIT_max_descriptor_bytes] by construction, not only by the guard.
    // At resp.bytes.len == room both operands are equal, so `<` and `<=` select the same value.
    // mutant-ok(equivalent, cxx_lt_to_le): at len == room both arms of the ?: are the same value.
    const uint16_t take = resp.bytes.len < room ? resp.bytes.len : room;
    for (uint16_t i = 0; i < take; ++i) {
        entry->blob[entry->received + i] = resp.bytes.data[i];
    }
    entry->received = static_cast<uint16_t>(entry->received + take);
    if (take != 0) {
        // Progress: this node is no longer stalled, so its next chunk goes back in the chunk
        // ring's own pass rather than retry_stalled_desc()'s rationed one. Cleared on the
        // FIRST good chunk, not on completion — a node recovering from one refused chunk should
        // not finish its descriptor at one chunk per superframe.
        node.desc_stalled_superframe = 0;
    }
    if (entry->received < entry->len) {
        if (take == 0) {
            // A node that answers a zero-length chunk short of its own advertised desc_len
            // would otherwise re-ask for the same offset for ever. The read is abandoned and
            // the node retried from IDENTIFY, which is where a changed descriptor length would
            // be learned anyway.
            discard_descriptor(*entry);
            node.discovery = DiscoveryState::Identifying;
            return;
        }
        DescChunkItem next{};
        next.node_id = tx_node_;
        next.offset = entry->received;
        if (!desc_queue_.push(next)) {
            discard_descriptor(*entry);
            node.discovery = DiscoveryState::Identifying;
        }
        return;
    }
    // protocol-l3 §4.1: IDENTIFY's desc_crc is l3::descriptor_crc over the whole blob exactly
    // as READ_DESC served it. A mismatch means the bytes are not the descriptor that was
    // advertised — the entry is discarded rather than cached and handed to a node.
    if (l3::descriptor_crc(entry->blob, entry->len) != entry->desc_crc) {
        discard_descriptor(*entry);
        node.discovery = DiscoveryState::Identifying;
        return;
    }
    finish_descriptor(*entry);
}

namespace {

// Does the blob's PROTOCOL record (protocol-l3 §4.1 record 0x01) name a major other than this
// host's (#1575)? The first one that decodes decides. A blob in which none does names no version,
// and is l3::validate_descriptor's to refuse: the record is required, and unique. `minor` is not
// looked at, which §4.2 allows.
bool names_other_major(const uint8_t* blob, size_t len) {
    l3::RecordCursor cursor(blob, len);
    l3::RecordView view{};
    while (!cursor.at_end() && cursor.next(view) == l3::Status::Ok) {
        l3::ProtocolRec version{};
        if (l3::decode_protocol(view, version) == l3::Status::Ok) {
            return version.major != PROTOCOL_MAJOR;
        }
    }
    return false;
}

} // namespace

void CoreEngine::finish_descriptor(DescriptorCacheEntry& entry) {
    // data-model.md §5: the cache key's MODEL_ID triple is only knowable now, from the blob's
    // own MODEL_ID record (protocol-l3 §4.1). A descriptor without one keeps the zeroes — but since
    // #1257 such a descriptor is rejected below (MODEL_ID is required, and this is the ONLY place
    // an entry is marked complete), so the zeroes never reach a cached entry; the fallback stays as
    // the defensive answer rather than a reachable path.
    l3::RecordCursor cursor(entry.blob, entry.len);
    l3::RecordView view{};
    while (!cursor.at_end() && cursor.next(view) == l3::Status::Ok) {
        if (view.type != TLV_MODEL_ID) {
            continue;
        }
        l3::ModelIdRec model{};
        if (l3::decode_model_id(view, model) == l3::Status::Ok) {
            entry.model_vendor = model.vendor_model;
            entry.model_hw_rev = model.hw_rev;
            entry.model_fw_rev = model.fw_rev;
        }
        break;
    }
    // protocol-l3 §4 "Referential integrity" (#110 F7(4), #160): "Before admitting a descriptor
    // the host runs a second pass over it and rejects one in which a PARAM_ENUM names a param_id
    // no PARAM declares, or a PARAM is scoped to a channel no CHANNEL.index declares." Run here,
    // BEFORE the entry is marked complete — so a rejected descriptor never becomes a cache entry,
    // and a later cache hit (on_identify(), resume_desc_read()) can only ever hand a node a
    // descriptor that passed.
    //
    // #1257 (maintainer ruling 2026-12-21): the streaming validator runs FIRST, on EVERY
    // descriptor. A CRC-correct blob can still be malformed — a missing required record, a
    // duplicate key, bad UTF-8, an out-of-range field, or a record too short to decode (which the
    // pass below cannot see, so a malformed PARAM_ENUM would otherwise carry a dangling id straight
    // past it: #1266). Such a blob is rejected the same way as a dangling reference, under its own
    // verdict. "Every descriptor" is why this function exists: both completion paths —
    // on_desc_chunk()'s last chunk and on_identify()'s desc_len == 0 arm — come through here, so
    // there is exactly one site that sets `complete` and exactly one admission rule.
    //
    // #1575 (protocol-l3 §4.2, maintainer ruling 2026-12-29): the version comes before both checks.
    // They hold a descriptor to THIS major's rules, which another major may have changed, so what
    // they would report about one is not the cause.
    if (names_other_major(entry.blob, entry.len)) {
        reject_descriptor(entry, AdmissionStatus::OtherProtocolMajor, l3::DescriptorReport{});
        return;
    }
    l3::DescriptorReport report{};
    if (l3::validate_descriptor(entry.blob, entry.len, report) != l3::Status::Ok) {
        // #1331: the report travels with the verdict, so the rejection says WHY.
        reject_descriptor(entry, AdmissionStatus::FailsValidation, report);
        return;
    }
    const AdmissionStatus verdict = admit_descriptor(entry.blob, entry.len);
    if (verdict != AdmissionStatus::Ok) {
        // No validator detail on a referential-integrity verdict (#1331): the blob passed it.
        reject_descriptor(entry, verdict, l3::DescriptorReport{});
        return;
    }
    entry.complete = true;
    entry.filler_node = 0; // the fill is over (#1362)
    attach_descriptor(entry);
}

void CoreEngine::reject_descriptor(DescriptorCacheEntry& entry, AdmissionStatus verdict,
                                   const l3::DescriptorReport& detail) {
    // The verdict is on the bytes the filler served, so it reaches the filler and nobody else
    // (ruling 2026-12-26, item 2, #1362; it carries #1361). NOT the set attach_descriptor() marks
    // Discovered: a node is on this entry because its key and the filler's match, and both keys are
    // only what a module claims (docs/THREAT-MODEL.md §3), so rejecting it for another module's
    // bytes is the denial #1343 demonstrated. It finds the entry gone (resume_desc_read()) and is
    // judged on its own read, which for a like-for-like module reaches this same verdict.
    // Demonstrated by `#1343 CONFIRMED, closed by #1362: ...` and, for the like-for-like module,
    // `#160: every node reading the SAME rejected descriptor is rejected and reported once each
    // ...`.
    //
    // Not a trunk §7 health state (ruling 2026-12-20, #1136): link health and the backplane's own
    // polling are untouched. The node draws no further trunk traffic because every module-addressed
    // pass is gated on Discovered (as for DescriptorUnreadable — see
    // enter_descriptor_unreadable()), and scan_identify() only takes Undiscovered / Identifying
    // nodes, so no IDENTIFY or READ_DESC follows either. Reported once per attach by construction:
    // a node is moved here only from ReadingDescriptor, and only a new NodeRecord (attach, R-06)
    // ever moves it out.
    //
    // A module's id by construction: finish_descriptor()'s two callers reach it only after setting
    // filler_node to the node just answered (on_identify()) or matching the two (on_desc_chunk()).
    const uint8_t id = entry.filler_node;
    nodes_[node_index(id)].discovery = DiscoveryState::DescriptorRejected;
    LifecycleEvent ev{};
    ev.kind = LifecycleKind::NodeDescriptorRejected;
    ev.node_id = id;
    ev.rejected_status = verdict;
    ev.rejected_l3_status = detail.status; // #1331
    ev.rejected_record_type = detail.type;
    ev.rejected_offset = detail.offset;
    // The state is set whether or not the report is accepted (§8a drop-newest), as for
    // DescriptorUnreadable: the defence must not depend on the application having room.
    (void)enqueue_lifecycle(ev);
    // Freed, never cached: a re-attach of the same module (same key) must read it afresh — §4's
    // "one full read per physical attach" — rather than hit a cached rejection or, worse, a cached
    // descriptor that was never admitted.
    discard_descriptor(entry);
}

// --- parameter reporting (spec FR-023/FR-024, protocol-l3 §3.1) --------------------------------

bool CoreEngine::param_answer_payload(const uint8_t* resp, size_t len, uint8_t expect,
                                      l3::Bytes& out_payload, ParamResult& out_result) const {
    // Every byte below is read by an l3 codec, never indexed here (R-02: core/ decodes payloads
    // only through l3/l3_payload.hpp and l3/l3_header.hpp). decode_message() validates the
    // header AND that the message is exactly payload_len bytes long, so a truncated or
    // over-long answer is refused before any payload byte is looked at (CLAUDE.md rule 7).
    l3::Header hdr{};
    if (l3::decode_message(resp, len, hdr, out_payload) != l3::Status::Ok) {
        out_result = param_failure(kParamFailureNoErrorCode);
        return false;
    }
    // protocol-l3 §3: flags bit0 is the response bit, and an answer to a host-initiated request
    // is a response — on both arms below, this request's own opcode and OP_ERROR alike (§3.1
    // gives ERROR flags.error on an N→H response). A message with it CLEAR is a request's bytes,
    // not an answer, and core/ is the only layer that can say so: l3::decode_message validates
    // the header's length, not its direction, and L2 is opaque to L3 by architecture invariant.
    // Refused as a failure with no code rather than ignored, so FR-023 still reports an outcome.
    // Reserved bits 2-7 are NOT policed here: §4's skip-the-unknown rule applies to them, so a
    // future flag does not turn a conforming answer into a failure (CLAUDE.md rule 7).
    if ((hdr.flags & FLAG_response) == 0u) {
        out_result = param_failure(kParamFailureNoErrorCode);
        return false;
    }
    if (hdr.opcode == expect) {
        // protocol-l3 §3: flags bit1 is the ERROR bit, and §3.1's acceptance — an empty
        // SET_PARAM response, or a GET_PARAM response's echoed reading — is not an error. A
        // module that sets bit1 on a response carrying THIS REQUEST'S own opcode is declaring
        // the operation failed, so reading that payload as a success would deliver the one
        // outcome FR-023 rules out: a failure the module declared, reported as an acceptance.
        // Reported with NO code of its own — and that is a decision about an UNDEFINED shape,
        // not an observation that the module named none: §3.1 gives this message no payload
        // format at all, so a module CAN put a well-formed ERROR body here, and this branch does
        // not read it. Deliberate, because reading byte 0 as an error code is a guess that
        // misreports on the Get side: a GET_PARAM response body begins with param_id, so a
        // `param_id` that collides with an allocated code would be delivered as a reason the
        // module never stated — the fabrication FR-023's reason field must not carry. The
        // conforming route keeps its code: an ERROR, read on the arm below, where bit1 is the
        // opcode's own mark rather than a contradiction. Recorded for ruling in
        // docs/OPEN-QUESTIONS.md (2026-11-24), not resolved here. Red team round 4, F2.
        if ((hdr.flags & FLAG_error) == 0u) {
            return true;
        }
        out_result = param_failure(kParamFailureNoErrorCode);
        return false;
    }
    // protocol-l3 §3.1: a failure arrives as OP_ERROR with flags.error set. Any OTHER opcode is
    // an answer to a question this engine did not ask — a bridged answer that went astray, or a
    // protocol version this host does not know — and is reported as a failure rather than
    // interpreted (spec FR-030's forward-compatibility rule).
    if (hdr.opcode != OP_ERROR) {
        out_result = param_failure(kParamFailureNoErrorCode);
        return false;
    }
    l3::ErrorResp err{};
    if (l3::decode_error_resp(out_payload.data, out_payload.len, err) != l3::Status::Ok) {
        // An ERROR whose code this protocol version does not allocate (l3::decode_error_resp
        // range-checks against the generated ERROR_CODES table). Unknown is IGNORED, not
        // guessed at: the failure is still reported, with no code of its own.
        out_result = param_failure(kParamFailureNoErrorCode);
        return false;
    }
    out_result = param_failure(err.code);
    return false;
}

ParamResult CoreEngine::decode_get_answer(const uint8_t* resp, size_t len, uint8_t param_id,
                                          uint8_t scope) const {
    l3::Bytes payload{};
    ParamResult result{};
    if (!param_answer_payload(resp, len, OP_GET_PARAM, payload, result)) {
        return result; // an ERROR's code, or no code at all — either way, not a value
    }
    l3::GetParamResp resp_body{};
    if (l3::decode_get_param_resp(payload.data, payload.len, resp_body) != l3::Status::Ok) {
        return param_failure(kParamFailureNoErrorCode);
    }
    // protocol-l3 §3.1: the GET_PARAM response echoes param_id and scope. A mismatch means this
    // answer is about a DIFFERENT parameter, so delivering its value under this request's id
    // would report a reading nobody asked for as if it were the one asked for. Not reachable
    // from a conforming node — but seq correlation lives at L3/L2 and this is the only check
    // that the ANSWER is about the request, so it is made here rather than assumed.
    if (resp_body.param_id != param_id || resp_body.scope != scope) {
        return param_failure(kParamFailureNoErrorCode);
    }
    ParamResult ok{};
    ok.ok = true;
    ok.value = resp_body.value;
    ok.reason = 0;
    return ok;
}

ParamResult CoreEngine::decode_set_answer(const uint8_t* resp, size_t len) const {
    l3::Bytes payload{};
    ParamResult result{};
    if (!param_answer_payload(resp, len, OP_SET_PARAM, payload, result)) {
        return result;
    }
    // protocol-l3 §3.1: "Responses to SELECT_CHANNEL, SET_BYPASS and SET_PARAM carry an empty
    // payload (acceptance); failures arrive as ERROR." A SET_PARAM response carrying anything
    // else is not an acceptance this engine can read as one, so it is reported rather than
    // treated as success — FR-023 is about never ending a parameter operation in silence, and
    // silently accepting an answer nobody can parse is the one outcome it rules out.
    if (payload.len != 0) {
        return param_failure(kParamFailureNoErrorCode);
    }
    ParamResult ok{};
    ok.ok = true;
    ok.value = 0;
    ok.reason = 0;
    return ok;
}

void CoreEngine::report_param_outcome(TxKind kind, const ParamResult& result) {
    if (kind == TxKind::ParamGet) {
        // spec FR-024: the value OR the failure, always, tagged with the id get_param() returned
        // (R-10). The push can be REFUSED by a full ring, which §8a's drop-newest rule counts in
        // dropped_deliveries_ rather than evicting an older delivery — the one way an outcome
        // does not reach the application, and a counted one.
        //
        // A refusal ENDS the request and gives its id back: enqueue_param_result() releases it
        // (R-10 as ruled 2026-12-20, #1125), so a refused delivery is a counted loss and never a
        // retired id. Before that ruling LIMIT_max_nodes refusals wedged get_param() on
        // RequestIdReused for the life of the engine (docs/OPEN-QUESTIONS.md 2026-11-24).
        (void)enqueue_param_result(tx_request_id_, result);
        return;
    }
    // A Set. Success is silent: it carries no request id to tag a ParamResult with (§6), and
    // FR-023 asks for the FAILURE to be reported, not the acceptance.
    if (result.ok) {
        return;
    }
    LifecycleEvent ev{};
    ev.kind = LifecycleKind::ParamSetFailed;
    ev.node_id = tx_node_;
    ev.failed_param_id = tx_param_id_;
    ev.failed_scope = tx_param_scope_;           // #1354
    ev.failed_generation = tx_param_generation_; // #1355
    ev.failed_reason = result.reason;
    (void)enqueue_lifecycle(ev);
}

bool CoreEngine::report_param_dropped(const ParamOpItem& item) {
    // FR-023/FR-024 for an operation that never became a transaction: the drain loop discards a
    // queued item whose node is gone (FR-010) rather than misaddress it, and discarding it in
    // silence is what FR-023 forbids — "a failed parameter operation is REPORTED, never
    // dropped". Reported with no L3 code, because no node ever answered: the same
    // kParamFailureNoErrorCode every non-L3 failure class carries. Deliberately the SAME shapes
    // report_param_outcome() produces, not a new kind of report: the application cannot act on
    // the difference between a write the module refused and a write whose module left first.
    //
    // The Get's half is also what gives R-10 its id back: the id is released when its result is
    // delivered, or when that delivery is refused (ruling 2026-12-20, #1125). A report this
    // function declines for want of room is neither, which is why the caller that PARKS the item
    // keeps the id held (the parked item still names it, so releasing it would alias) and the
    // caller that gives the item up releases it. Read from the ITEM, not from the tx_*
    // correlation state, which belongs to whatever transaction is outstanding and has nothing to
    // do with this one.
    //
    // Returns WHETHER the report was taken, and tests for room rather than attempting the push:
    // §8a's drop-newest rule counts a refused push in dropped_deliveries_, which is the right
    // answer for an outcome that is being given up on and the wrong one for an item the caller
    // is about to carry over — it would report a loss that never happened. The two rings are
    // tested separately because a Set's report and a Get's go to different ones.
    //
    // Only the SET arm's ring can actually be full here, and the asymmetry is worth stating
    // rather than leaving as an accident: pending_param_results_ is as deep as R-10's id pool and
    // each outstanding id owns at most one entry in it, so a ring full of 128 results has
    // consumed every id and no queued Get can exist to be dropped. The Get arm's test below is
    // therefore defensive — by construction, not demonstrated — while the Set arm's is the one
    // the drop burst reaches, because pending_lifecycle_ is shared with the health stream and has
    // no such accounting. Kept on both arms so the caller's contract does not depend on which
    // ring a report happens to go to.
    if (item.kind == ParamOpItem::Kind::Get) {
        if (pending_param_results_.full()) {
            return false;
        }
        // The WHOLE ParamResult comes from this one call, so Mull's cxx_replace_scalar_call —
        // which replaces a scalar-returning call with 42 — reaches all three of its fields at
        // once. ParamResult is 6 bytes, so it comes back in a register rather than through
        // memory (that is what makes this call scalar, and the survivor's existence is the
        // evidence for it); 42 in that register lays down `ok` = 42, `value` = 0, `reason` = 0.
        // All three read back as the real call's: `ok` is a bool clang reads by its low bit, so
        // 42 is false — the argument already ratified on param_failure() itself, on
        // link/health.cpp:700 and on link/responder.cpp:319 — and kParamFailureNoErrorCode IS
        // 0x00, so `reason` and `value` coincide too.
        //
        // DEMONSTRATED, not assumed, by the run reporting this survivor (CI 45503179550): the
        // case `FR-024: a queued Get whose node leaves the rig before it is issued is REPORTED,
        // and its request id comes back` drives exactly this line and asserts the delivered id,
        // ok, value and reason — every field a ParamResult has — and passes under the mutant.
        // There is no fourth field left to assert, so this is a label and not a missing test.
        // The equivalence rests on that constant being 0x00, which is a CONTROL and not a
        // guarantee (CLAUDE.md rule 11): give kParamFailureNoErrorCode a non-zero value and the
        // test above kills this mutant, at which point the label goes stale and is reported.
        // mutant-ok(equivalent, cxx_replace_scalar_call): every field reads as the real call's.
        return enqueue_param_result(item.request_id, param_failure(kParamFailureNoErrorCode));
    }
    // Room for THIS kind, not any room: §8a's reserve refuses a ParamSetFailed before the ring is
    // full (#1348), and testing full() here would count away a report the caller can carry over.
    if (!lifecycle_admissible(LifecycleKind::ParamSetFailed)) {
        return false;
    }
    LifecycleEvent ev{};
    ev.kind = LifecycleKind::ParamSetFailed;
    ev.node_id = item.node_id;
    ev.failed_param_id = item.param_id;
    ev.failed_scope = item.scope;                 // #1354
    ev.failed_generation = item.enrol_generation; // #1355
    ev.failed_reason = kParamFailureNoErrorCode;
    return enqueue_lifecycle(ev);
}

DescriptorCacheEntry* CoreEngine::find_descriptor(uint8_t module_type, uint16_t desc_len,
                                                  uint16_t crc) {
    for (DescriptorCacheEntry& entry : descriptors_) {
        if (entry.in_use && entry.module_type == module_type && entry.len == desc_len &&
            entry.desc_crc == crc) {
            return &entry;
        }
    }
    return nullptr;
}

DescriptorCacheEntry* CoreEngine::claim_descriptor(uint8_t module_type, uint16_t desc_len,
                                                   uint16_t crc) {
    if (desc_len > LIMIT_max_descriptor_bytes) {
        return nullptr; // protocol-l3 §4's own cap; blob[] is exactly that long
    }
    // data-model.md §5: an entry is reusable only with no node still pointing at it. TWO passes,
    // because "free" and "reusable" are not the same thing and the never-used entry must win: with
    // one first-fit pass a fresh claim recycles descriptors_[0] while 31 entries are untouched, so
    // a cached descriptor is thrown away for nothing — and, before the second pass's own predicate
    // below, so was another node's half-read one.
    for (DescriptorCacheEntry& entry : descriptors_) {
        if (!entry.in_use) {
            return key_descriptor(entry, module_type, desc_len, crc);
        }
    }
    for (DescriptorCacheEntry& entry : descriptors_) {
        // "No node still pointing at it" is NOT refcount == 0 alone. The refcount counts the nodes
        // whose NodeRecord::descriptor is set, which mark_discovered() does and only a COMPLETE
        // entry reaches — so an entry still being FILLED by a chunked READ_DESC (in_use, !complete,
        // refcount 0) has a node pointing at it BY KEY, through find_descriptor(), and nothing in
        // the refcount says so. Reclaiming it would discard that node's reassembly buffer, which IS
        // the entry (core/core_types.hpp): resume_desc_read() would then find no entry for the
        // node's key and send it back to IDENTIFY to read the whole descriptor again, contradicting
        // "resumed at the bytes its cache entry already holds". Reachable on two spec-conformant
        // backplanes: one trunk §8 ERR_BUSY leaves a node stalled with its ring item dropped (see
        // issue_demand()), so the ring is empty, scan_identify() runs, and the next module with a
        // DIFFERENT descriptor key claims. So a live reader is looked for by key, the same way the
        // reader itself finds the entry.
        if (entry.refcount != 0 || descriptor_has_reader(entry)) {
            continue;
        }
        return key_descriptor(entry, module_type, desc_len, crc);
    }
    return nullptr;
}

bool CoreEngine::descriptor_has_reader(const DescriptorCacheEntry& entry) const {
    for (const NodeRecord& node : nodes_) {
        if (!node.in_use || node.discovery != DiscoveryState::ReadingDescriptor) {
            continue;
        }
        if (node.module_type == entry.module_type && node.desc_len == entry.len &&
            node.desc_crc == entry.desc_crc) {
            return true; // find_descriptor() would hand this node exactly this entry
        }
    }
    return false;
}

DescriptorCacheEntry* CoreEngine::key_descriptor(DescriptorCacheEntry& entry, uint8_t module_type,
                                                 uint16_t desc_len, uint16_t crc) {
    entry = DescriptorCacheEntry{};
    entry.in_use = true;
    entry.module_type = module_type;
    entry.desc_crc = crc;
    entry.len = desc_len;
    return &entry;
}

void CoreEngine::discard_descriptor(DescriptorCacheEntry& entry) {
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    entry.in_use = false;
    entry.filler_node = 0;
}

void CoreEngine::abandon_fill(uint8_t node_id) {
    // filler_node is nonzero only on an entry in use and incomplete, and 0 is no module's id, so
    // equality is the whole test. A node fills at most one entry: it claims one only from
    // Identifying, and every path back to Identifying has discarded the one it had.
    for (DescriptorCacheEntry& entry : descriptors_) {
        if (entry.filler_node == node_id) {
            discard_descriptor(entry);
        }
    }
}

bool CoreEngine::filler_unreachable(const DescriptorCacheEntry& entry) const {
    const size_t idx = node_index(entry.filler_node);
    return idx == kNoNodeIndex || bridge_unreachable(nodes_[idx]);
}

void CoreEngine::attach_descriptor(DescriptorCacheEntry& entry) {
    // By KEY, unlike reject_descriptor(): "If the read completes and is admitted, the waiter shares
    // the entry" (ruling 2026-12-26, item 2, #1362; SC-004).
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || node.discovery != DiscoveryState::ReadingDescriptor) {
            continue;
        }
        if (node.module_type != entry.module_type || node.desc_len != entry.len ||
            node.desc_crc != entry.desc_crc) {
            continue;
        }
        mark_discovered(node, id, entry);
    }
}

void CoreEngine::mark_discovered(NodeRecord& node, uint8_t node_id,
                                 const DescriptorCacheEntry& entry) {
    // data-model.md §5: the refcount is incremented wherever a NodeRecord::descriptor is SET to
    // this entry — a cache hit and a fresh read's completion alike.
    node.descriptor = &entry;
    node.model_vendor = entry.model_vendor;
    node.model_hw_rev = entry.model_hw_rev;
    node.model_fw_rev = entry.model_fw_rev;
    ++const_cast<DescriptorCacheEntry&>(entry).refcount;
    node.discovery = DiscoveryState::Discovered;
    node.event_more_run =
        0; // FR-026: a (re)discovered node starts its run of "more" answers afresh
    // data-model.md §7 / spec FR-017: presence is reported on reaching Discovered ("fully
    // identified and described"), never on the slot merely being occupied — and this and
    // reconcile_slot_map()'s NodeRemoved are the only two transitions that report it.
    offer_presence(node, node_id);
}

void CoreEngine::offer_presence(NodeRecord& node, uint8_t node_id) {
    LifecycleEvent lifecycle{};
    lifecycle.kind =
        node.ever_discovered ? LifecycleKind::NodeRediscovered : LifecycleKind::NodeDiscovered;
    lifecycle.node_id = node_id;
    lifecycle.slot = node.slot;
    // Both fields record what the application has been TOLD, so both follow the ring's answer, as
    // set_exhaustion_reported() does for R-06's notice (#1461).
    const bool told = enqueue_lifecycle(lifecycle);
    node.presence_owed = !told;
    if (told) {
        node.ever_discovered = true;
    }
}

void CoreEngine::reoffer_presence() {
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        // Only into a ring with room, asked before each event: the refusal was counted when it
        // happened (offer_presence() from mark_discovered()), and a re-offer is not a second loss
        // (data-model.md §8a). Both presence kinds are reserved, so either names the same limit.
        if (node.presence_owed && lifecycle_admissible(LifecycleKind::NodeDiscovered)) {
            offer_presence(node, id);
        }
    }
}

void CoreEngine::release_descriptor(NodeRecord& node) {
    if (node.descriptor == nullptr) {
        return;
    }
    DescriptorCacheEntry& entry = const_cast<DescriptorCacheEntry&>(*node.descriptor);
    if (entry.refcount != 0) {
        --entry.refcount;
    }
    node.descriptor = nullptr;
}

void CoreEngine::reconcile_slot_map(uint8_t backplane_addr, const l3::BpSlotMapResp& resp,
                                    uint64_t now_us) {
    (void)now_us;
    const size_t bp_idx = backplane_index(backplane_addr);
    if (bp_idx == kNoNodeIndex) {
        return; // trunk §5: not a backplane address, so it names no record
    }
    BackplaneRecord& bp = backplanes_[bp_idx];
    // CLAUDE.md rule 7 / data-model.md §4: node_id_by_slot is sized to
    // LIMIT_bp_slot_map_max_slots, never to a slot_count a peer chose, so a backplane cannot
    // overrun it by over-claiming. Everything past the table is ignored by bound.
    uint8_t slot_count = resp.slot_count;
    // At slot_count == LIMIT_bp_slot_map_max_slots the clamp stores the value it already has.
    // mutant-ok(equivalent, cxx_gt_to_ge): at slot_count == the limit the clamp is a no-op.
    if (static_cast<uint32_t>(slot_count) > LIMIT_bp_slot_map_max_slots) {
        slot_count = static_cast<uint8_t>(LIMIT_bp_slot_map_max_slots);
    }
    bp.slot_count = slot_count;
    // #1558 (docs/THREAT-MODEL.md §4.2; ruling 2026-12-28, docs/OPEN-QUESTIONS.md): one backplane
    // holds at most LIMIT_max_slots_per_backplane node ids, so what it claims cannot spend the pool
    // the others need. This starts at the slots that KEEP theirs in this response, so a slot that
    // is emptying makes room for one filling whichever of the two comes first.
    uint32_t ids_held = 0;
    for (uint8_t slot = 0; slot < slot_count; ++slot) {
        if (bp.node_id_by_slot[slot] != 0 && slot_bit(resp.occupied, slot)) {
            ++ids_held;
        }
    }
    for (uint8_t slot = 0; slot < slot_count; ++slot) {
        // Ruled 2026-09-22 (docs/OPEN-QUESTIONS.md): `occupied` is absolute state and always
        // re-converges; `changed` is a drain-on-send delta a lost response can silently drop.
        // So the diff is against this engine's own record, and `changed` triggers nothing.
        const bool occupied = slot_bit(resp.occupied, slot);
        const uint8_t assigned = bp.node_id_by_slot[slot];
        if (!occupied) {
            // No slot that reports empty has a standing id shortage, whether or not it ever held
            // an id: a later re-occupation is a NEW transition, and is reported again.
            set_exhaustion_reported(bp, slot, false);
        }
        if (occupied && assigned == 0) {
            // R-06: first fit from the one shared pool, in this response's own ascending slot
            // order — the canonical order that makes a scripted rig reproducible (FR-019).
            uint8_t chosen = 0;
            const bool may_hold_more = ids_held < LIMIT_max_slots_per_backplane;
            for (uint8_t id = ADDR_module_min; may_hold_more && id <= ADDR_module_max; ++id) {
                if (!nodes_[node_index(id)].in_use) {
                    chosen = id;
                    break;
                }
            }
            if (chosen == 0) {
                // Never a wraparound onto a live id (R-06), and never more than this backplane's
                // share (#1558). The slot keeps no assignment and is reconsidered on the next
                // BP_SLOT_MAP, when an id may have been freed. The application is told the same for
                // both: this slot has no id.
                //
                // Reported EDGE-triggered — once per transition into the shortage for this slot,
                // not once per sweep that re-observes it (BackplaneRecord::exhaustion_reported).
                // A shortage is a STANDING condition: every later BP_SLOT_MAP re-reports the
                // same occupancy, so a level-triggered notice would enqueue one notice per
                // occupied-but-unassignable slot per sweep, without bound, and §8a's drop-newest
                // ring would then refuse the genuine presence events behind the repeats. The
                // slot is still reconsidered every sweep; only the NOTICE is deduplicated.
                //
                // The bit records "the application has been TOLD", so it is set only when the
                // enqueue succeeded. §8a's ring is drop-newest and holds at most LIMIT_max_nodes -
                // kLifecycleReserveSlots of a kind that is not reserved, which this one is not, so
                // a rig with more unassignable slots than that has notices REFUSED on a sweep;
                // setting the bit regardless would make those slots silent for ever, even while
                // the shortage stands and the application drains every superframe. A refused
                // notice is therefore re-offered by the next sweep that still observes the
                // shortage, and the sweeps go quiet once each slot has actually been delivered.
                if (!exhaustion_reported(bp, slot)) {
                    LifecycleEvent exhausted{};
                    exhausted.kind = LifecycleKind::NodeIdPoolExhausted;
                    exhausted.node_id = backplane_addr;
                    exhausted.slot = slot;
                    set_exhaustion_reported(bp, slot, enqueue_lifecycle(exhausted));
                }
                continue;
            }
            // The shortage, if this slot was ever in one, is over: it has an id now, so a future
            // one is a new transition to report.
            set_exhaustion_reported(bp, slot, false);
            NodeRecord& node = nodes_[node_index(chosen)];
            const bool ever = node.ever_discovered;
            const uint8_t generation = node.enrol_generation;
            node = NodeRecord{};
            node.ever_discovered = ever; // a question about the ID's history, not this slot's
            // #1355: a NEW enrolment of this id. Skips 0, which means "never assigned".
            node.enrol_generation = static_cast<uint8_t>(generation + 1u);
            if (node.enrol_generation == 0u) {
                node.enrol_generation = 1u;
            }
            node.in_use = true;
            node.backplane_addr = backplane_addr;
            node.slot = slot;
            node.discovery = DiscoveryState::Undiscovered;
            take_event_hold(bp, slot, node); // FR-026: the slot's hold, if one is still running
            bp.node_id_by_slot[slot] = chosen;
            ++ids_held;
        } else if (!occupied && assigned != 0) {
            // spec FR-010: the id goes back to the pool the moment the slot reports empty.
            const size_t idx = node_index(assigned);
            if (idx != kNoNodeIndex) {
                NodeRecord& node = nodes_[idx];
                release_descriptor(node);
                abandon_fill(assigned); // #1362: a read this module was making ends with it
                leave_event_hold(bp, slot, node); // FR-026: the hold stays with the slot (#1347)
                const bool ever = node.ever_discovered;
                const uint8_t generation = node.enrol_generation;
                node = NodeRecord{};
                node.ever_discovered = ever;
                node.enrol_generation = generation; // #1355: the id's history, kept
            }
            bp.node_id_by_slot[slot] = 0;
            // data-model.md §7 / contracts/core-cpp.md: ALWAYS reported, whether or not that
            // node had reached Discovered.
            LifecycleEvent removed{};
            removed.kind = LifecycleKind::NodeRemoved;
            removed.node_id = assigned;
            removed.slot = slot;
            (void)enqueue_lifecycle(removed);
        }
    }
    // A backplane that shrinks its slot_count: every slot past the new count is gone, and its
    // id must not be stranded in_use for ever. Same release path as an emptied slot.
    for (size_t slot = slot_count; slot < LIMIT_bp_slot_map_max_slots; ++slot) {
        // A slot outside the backplane's own slot_count is not occupied, so it carries no
        // standing shortage either (same rule as an emptied slot above).
        set_exhaustion_reported(bp, static_cast<uint8_t>(slot), false);
        const uint8_t assigned = bp.node_id_by_slot[slot];
        if (assigned == 0) {
            continue;
        }
        const size_t idx = node_index(assigned);
        if (idx != kNoNodeIndex) {
            NodeRecord& node = nodes_[idx];
            release_descriptor(node);
            abandon_fill(assigned);           // #1362, as above
            leave_event_hold(bp, slot, node); // FR-026: the hold stays with the slot (#1347)
            const bool ever = node.ever_discovered;
            const uint8_t generation = node.enrol_generation;
            node = NodeRecord{};
            node.ever_discovered = ever;
            node.enrol_generation = generation; // #1355: the id's history, kept
        }
        bp.node_id_by_slot[slot] = 0;
        LifecycleEvent removed{};
        removed.kind = LifecycleKind::NodeRemoved;
        removed.node_id = assigned;
        removed.slot = static_cast<uint8_t>(slot);
        (void)enqueue_lifecycle(removed);
    }
}

bool CoreEngine::lifecycle_admissible(LifecycleKind kind) const {
    // data-model.md §8a (#1348): occupancy and kind, nothing else. `<` and not a test for equality,
    // because reserved notices can already have carried the ring past the open kinds' limit.
    const size_t limit = reserved_lifecycle_kind(kind)
                             ? pending_lifecycle_.capacity()
                             : pending_lifecycle_.capacity() - kLifecycleReserveSlots;
    return pending_lifecycle_.size() < limit;
}

bool CoreEngine::enqueue_lifecycle(const LifecycleEvent& ev) {
    // data-model.md §8a: drop-NEWEST and count. The refusal is this engine's rather than the
    // container's, because which slots a kind may use is delivery policy (#1348).
    if (!lifecycle_admissible(ev.kind)) {
        ++dropped_deliveries_;
        ++dropped_lifecycle_deliveries_; // #1061: the lifecycle stream's share of the total
        return false;
    }
    // Cannot refuse: an admissible kind has found size() below a limit no greater than capacity().
    return pending_lifecycle_.push(ev);
}

// --- parameters (spec FR-023/FR-024, R-10) -------------------------------------------------------

bool CoreEngine::param_target_ready(uint8_t node_id) const {
    // protocol-l3 §3.1 addresses SET_PARAM/GET_PARAM to a module, and a module's parameter set
    // is what its descriptor declares — so an operation is only admissible once the descriptor
    // is known. TOTAL for any uint8_t (CLAUDE.md rule 7): node_index() returns kNoNodeIndex for
    // every id outside the module window, so a backplane address or the broadcast address is
    // refused by this bound rather than indexed into the table.
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex) {
        return false;
    }
    return nodes_[idx].in_use && nodes_[idx].discovery == DiscoveryState::Discovered;
}

uint32_t CoreEngine::discarded_responses(uint8_t src) const {
    return static_cast<size_t>(src) < kTrunkAddrCount ? discarded_responses_[src] : 0u;
}

uint32_t CoreEngine::discarded_responses_unattributed() const {
    return discarded_responses_[kTrunkAddrCount];
}

bool CoreEngine::screen_response(const link::FrameFields& response) {
    // The L3 HEADER only, through the codec (R-02): the rule reads node_id and nothing else, so a
    // response whose payload is malformed is still screened by who it claims to be, and the
    // per-opcode decoders below complete_request() keep refusing the payload exactly as before.
    // decode_header() reads at most the header's own bytes and refuses a shorter buffer (CLAUDE.md
    // rule 7); a null payload is refused before it is handed one. Demonstrated over arbitrary bytes
    // under ASan/UBSan by `#158 property: screen_response() never crashes or over-reads on
    // arbitrary bytes, and its VERDICT ...`.
    //
    // The ONLY exemption is a buffer too short to hold a header, which carries no node_id byte
    // at all. A header that is present but otherwise malformed is still judged: decode_header()
    // also returns OutOfRange when payload_len exceeds LIMIT_max_l3_payload, and in that case
    // in[1] — the node_id — is present and already decoded. L2 never interprets a payload
    // (trunk §4), so a hostile backplane picks payload_len freely; if an out-of-range one meant
    // "not this rule's to judge", one byte would turn the rule off for every forged id. The
    // length test is written here rather than inferred from the status so that this exemption
    // is the buffer's size and nothing else — a future header status would not widen it.
    // Demonstrated by `#158 receiver rule: a payload_len past LIMIT_max_l3_payload does not
    // exempt a response from the rule ...`.
    l3::Header hdr{};
    if (response.payload == nullptr || response.len < l3::HEADER_LEN) {
        return true; // fewer than a header's bytes: no node_id to read
    }
    const l3::Status hdr_status = l3::decode_header(response.payload, response.len, hdr);
    // With HEADER_LEN bytes in hand decode_header() returns Ok or OutOfRange, and populates
    // every header field before either; any other status would mean a field it did not write,
    // so the rule declines to judge an id it cannot trust rather than read uninitialised state.
    if (hdr_status != l3::Status::Ok && hdr_status != l3::Status::OutOfRange) {
        return true;
    }
    // The L3 flags byte is NOT consulted. trunk §5 conditions the rule on the answering frame —
    // "against the L2 src the link layer reports for the answer" — and everything reaching here is
    // an answer by L2 construction: complete_request() only screens a MasterEvent::Answered, and
    // link::Master accepts one on L2 fields alone (link/master.cpp: f.response && f.src == dst_ &&
    // f.dst == host_addr_ && f.seq == seq_), copying the payload opaquely because L2 never
    // interprets a payload (trunk §4). The L3 direction bit therefore sits inside a payload the
    // answering station picks freely, so gating on it would let one bit turn this rule off for
    // every forged node_id — the payload_len hole again, one byte over. Per-transaction L3
    // direction checks stay where they already are, after the id has been judged
    // (param_answer_payload()). Demonstrated by `#158 receiver rule: the L3 response flag does NOT
    // exempt an answer from the rule ...`, its acceptable-id control, and the arbitrary-bytes
    // property case, whose oracle now judges every header-length buffer on its node_id alone.
    // #158's acceptance row "a frame without FLAG_response is not subject to the check" is NOT met
    // as written by this line; the divergence from the row, its options and a recommendation are
    // recorded in docs/OPEN-QUESTIONS.md (2026-12-21, "the receiver rule is scoped by the answering
    // frame, not by the L3 direction bit") — ruling pending, human.
    if (response_node_id_acceptable(response.src, hdr.node_id)) {
        return true;
    }
    // Counted against the answering src, which link::Master only reports for a transaction this
    // engine addressed to it (link/master.cpp: an answer is accepted only from the request's own
    // dst), so it is always a trunk address in practice. The bus-level counter is for any src
    // outside the table, so that no discard is ever dropped uncounted.
    // At src == kTrunkAddrCount `<` and `<=` select the same entry, the bus-level one, which is
    // why that entry sits at the table's end (the member's note).
    // mutant-ok(equivalent, cxx_lt_to_le): at src == kTrunkAddrCount both pick the bus-level entry.
    const size_t slot = static_cast<size_t>(response.src) < kTrunkAddrCount
                            ? static_cast<size_t>(response.src)
                            : kTrunkAddrCount;
    ++discarded_responses_[slot];
    return false;
}

uint32_t CoreEngine::misaddressed_answers(uint8_t src) const {
    return static_cast<size_t>(src) < kTrunkAddrCount ? misaddressed_answers_[src] : 0u;
}

uint32_t CoreEngine::misaddressed_answers_unattributed() const {
    return misaddressed_answers_[kTrunkAddrCount];
}

bool CoreEngine::screen_addressee(TxKind kind, const link::FrameFields& response) {
    // Maintainer ruling 2026-12-22 (docs/OPEN-QUESTIONS.md, "Maintainer rulings on the f3-core
    // backlog", item 13): the first four kinds. GET_EVENT joined them on 2026-12-28 (#1530): an
    // event read from another slot's answer would be delivered as the asked module's, and its
    // CHANNEL_SETTLED could complete a switch that module never finished. No other kind.
    if (kind != TxKind::ParamGet && kind != TxKind::ParamSet && kind != TxKind::Identify &&
        kind != TxKind::SlotMap && kind != TxKind::EventDrain) {
        return true;
    }
    // Fewer than a header's bytes carry no node_id; the per-opcode decoders refuse those.
    if (response.payload == nullptr || response.len < l3::HEADER_LEN) {
        return true;
    }
    // With HEADER_LEN bytes decode_header() writes node_id whatever it returns, so the status is
    // not read: an out-of-range payload_len does not exempt an answer (see screen_response()).
    l3::Header hdr{};
    (void)l3::decode_header(response.payload, response.len, hdr);
    // protocol-l3 §3: node_id is the "target for requests, source for responses". A bridged
    // answer's is written by the backplane (trunk §5: module ids are never trunk addresses), so
    // one answering for the wrong slot of its own rig passes the receiver rule and is caught only
    // here. That covers an error it answers on the module's behalf (trunk §8), which carries the
    // module's id too: maintainer ruling 2026-12-27, item 3. An equality, not a lookup: total over
    // §2's whole id range by construction.
    if (hdr.node_id == tx_node_) {
        return true;
    }
    // mutant-ok(equivalent, cxx_lt_to_le): at src == kTrunkAddrCount both pick the bus-level entry.
    const size_t slot = static_cast<size_t>(response.src) < kTrunkAddrCount
                            ? static_cast<size_t>(response.src)
                            : kTrunkAddrCount;
    ++misaddressed_answers_[slot];
    return false;
}

bool CoreEngine::response_node_id_acceptable(uint8_t src, uint8_t node_id) const {
    // trunk §5: "the answering frame's L2 src itself, or a module node ID the host assigned to a
    // slot of that src". The assignment is this engine's own slot table (protocol-l3 §2: "the
    // host maps (backplane, slot) to node ID"), read through node_index() so that the host's
    // address, a backplane address and every reserved id name no record and are refused unless
    // they ARE the src. Demonstrated exhaustively over all (src, node_id) pairs by `#158
    // property: response_node_id_acceptable() agrees with the rule ...`.
    if (node_id == src) {
        return true;
    }
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex) {
        return false;
    }
    const NodeRecord& node = nodes_[idx];
    return node.in_use && node.backplane_addr == src;
}

bool CoreEngine::claim_request_id(ParamRequestId& out_id) {
    // First free, not a rotating counter: R-10's ids are reused once delivered (or once that
    // delivery is refused, ruling 2026-12-20), so a counter would need to test occupancy anyway,
    // and a scan cannot hand out an id already outstanding.
    // LIMIT_max_nodes passes, so this is bounded by the pool, which is bounded by the ring.
    for (size_t i = 0; i < LIMIT_max_nodes; ++i) {
        if (!request_id_used_[i]) {
            request_id_used_[i] = true;
            out_id = static_cast<ParamRequestId>(i);
            return true;
        }
    }
    return false;
}

void CoreEngine::release_request_id(ParamRequestId id) {
    // Guarded rather than trusted: the only caller is drain_callbacks() with an id that came
    // out of pending_param_results_, but the ring's contents are engine state a seam can write,
    // and an out-of-range index here would be a silent write past the pool.
    //
    // claim_request_id() is the only source of an id and returns only i < LIMIT_max_nodes, so
    // id == LIMIT_max_nodes is not reachable through this engine's own API: over every id the
    // pool can hold, `<` and `<=` admit the same set. A CONTROL on that allocation, not a
    // guarantee (CLAUDE.md rule 11) — which is what this guard exists for.
    // mutant-ok(equivalent, cxx_lt_to_le): id == LIMIT_max_nodes is unreachable; see above.
    if (static_cast<size_t>(id) < LIMIT_max_nodes) {
        // Mull's cxx_assign_const stores the constant 42, and a bool reads it back by its low bit,
        // which is 0 — the value this store already writes. The reading is demonstrated for this
        // toolchain where run_superframe() above grounds it, by the two mutation runs named there;
        // `(assumed)` on the label is the step no run can take for an equivalent mutant (#1277).
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        request_id_used_[id] = false;
    }
}

CoreStatus CoreEngine::set_param(uint8_t node_id, uint8_t param_id, uint8_t scope, uint16_t value) {
    if (!param_target_ready(node_id)) {
        return CoreStatus::NotDiscovered;
    }
    // protocol/omgp-protocol.yaml gives SET_PARAM's value `max: 4095` (LIMIT_param_value_max);
    // l3::encode_set_param refuses above it with Status::OutOfRange. Checked HERE so the refusal
    // reaches the caller as a return value — see CoreStatus::InvalidValue in core_types.hpp.
    if (value > LIMIT_param_value_max) {
        return CoreStatus::InvalidValue;
    }
    ParamOpItem item{};
    item.node_id = node_id;
    item.kind = ParamOpItem::Kind::Set;
    item.enrol_generation = nodes_[node_index(node_id)].enrol_generation; // #1355
    item.param_id = param_id;
    item.scope = scope;
    item.value = value;
    // A Set carries no request id (data-model.md §6): it is fire-and-forget except for its own
    // failure report (spec FR-023), which is a LifecycleEvent, not a correlated result.
    if (!param_queue_.push(item)) {
        return CoreStatus::QueueFull;
    }
    // Idempotent by construction (CLAUDE.md rule 2): the queued item holds the ABSOLUTE value
    // the caller passed, and no path here reads the current value to compute it, so two
    // identical calls queue two items that encode identically.
    return CoreStatus::Ok;
}

CoreStatus CoreEngine::get_param(uint8_t node_id, uint8_t param_id, uint8_t scope,
                                 ParamRequestId& out_id) {
    if (!param_target_ready(node_id)) {
        return CoreStatus::NotDiscovered;
    }
    // Ring first, pool second, and the ORDER matters: claiming an id for an operation the ring
    // then refuses would leak it, since an id is released only when its result is delivered or
    // when that delivery is refused (ruling 2026-12-20) — and an operation refused HERE produces
    // no result at all, so neither release ever fires for it. Nothing is claimed until the push
    // can be made.
    if (param_queue_.full()) {
        return CoreStatus::QueueFull;
    }
    // claim_request_id() writes this on Ok, and the refusal below returns without reading it,
    // so its initial value is never observed. The label is the LAST comment line before the
    // statement it covers: a label above further prose covers that prose, not the statement.
    // mutant-ok(equivalent, cxx_init_const): overwritten by claim_request_id() before any read.
    ParamRequestId id = 0;
    if (!claim_request_id(id)) {
        return CoreStatus::RequestIdReused;
    }
    ParamOpItem item{};
    item.node_id = node_id;
    item.kind = ParamOpItem::Kind::Get;
    item.enrol_generation = nodes_[node_index(node_id)].enrol_generation; // #1470
    item.param_id = param_id;
    item.scope = scope;
    item.request_id = id;
    if (!param_queue_.push(item)) {
        // Unreachable while full() is the ring's own predicate and nothing else can push
        // between the two: defensive, not a known path. The id is handed straight back, so even
        // if it were reachable the pool would not leak.
        // mutant-ok(equivalent, cxx_remove_void_call): this branch is unreachable; see above.
        release_request_id(id);
        return CoreStatus::QueueFull;
    }
    out_id = id; // written only on Ok, so a refusal leaves the caller's variable as it was
    return CoreStatus::Ok;
}

// --- channel switching (spec FR-011/FR-012/FR-013, protocol-l3 §3.2/§3.4) ------------------------

CoreStatus CoreEngine::select_channel(uint8_t node_id, uint8_t channel) {
    // The same admission test the parameter calls use, and for the same reason: protocol-l3 §3.1
    // addresses SELECT_CHANNEL to a module, and a module's CHANNELS are what its descriptor
    // declares (§4.1's record 0x10), so there is nothing to switch before that descriptor is in
    // hand. TOTAL for any uint8_t (CLAUDE.md rule 7): node_index() answers kNoNodeIndex for every
    // id outside the module window, so a backplane address or the broadcast address is refused by
    // this bound rather than indexed into the table.
    if (!param_target_ready(node_id)) {
        return CoreStatus::NotDiscovered;
    }
    NodeRecord& node = nodes_[node_index(node_id)];
    // contracts/core-cpp.md §Engine: at most one switch outstanding per node, and the SECOND
    // request is refused rather than queued behind the first. Refused BEFORE anything is written,
    // so the first request's channel, deadline and queued item are all exactly as they were — which
    // is what "cannot corrupt or drop the first's outcome" (tasks.md T033, AS3) rests on.
    if (node.switch_outstanding) {
        return CoreStatus::SwitchOutstanding;
    }
    // Nothing is outstanding for this node, so any item still queued for it belongs to a switch
    // that has already been answered — a slot released and re-enrolled under it (FR-010); before
    // #1124 also a CHANNEL_SETTLED drained for it while it waited for a demand slot, which
    // settle_matches() now refuses for an unissued switch (see the drain's drop branch, which is
    // kept as a guard and reached only through the test seam). Forgotten HERE, before the push,
    // which is what makes "this ring never holds two items for the same node" true by construction
    // (core_types.hpp's ChannelSwitchItem block). Left in place it would be peeked FIRST, found
    // outstanding on this request's behalf, and put a superseded channel on the wire.
    forget_queued_switch(node_id);
    ChannelSwitchItem item{};
    item.node_id = node_id;
    item.channel = channel;
    item.order = next_switch_order_;
    // Ring FIRST, record second: a record marked outstanding for a request the ring then refused
    // would refuse every later request for that node for ever — nothing would ever clear it, since
    // no request was queued to be issued, settled or dropped. Nothing is written until the push has
    // been made. (The push cannot in fact refuse through this API: the ring is LIMIT_max_nodes deep
    // and holds at most one item per node — by construction, per the call above — and there are
    // fewer module ids than that.)
    // mutant-ok(equivalent, cxx_replace_scalar_call): see the parenthesis above — unreachable here.
    if (!channel_queue_.push(item)) {
        return CoreStatus::QueueFull;
    }
    ++next_switch_order_;
    node.switch_outstanding = true;
    node.switch_channel = channel;
    // Not yet on the wire: no settle can complete this switch until drain_channel_switches() puts
    // its request out and records the seq it carried (issue #1124). switch_seq is left as it was —
    // nothing reads it while switch_issued is false.
    //
    // Mutation triage for the store below. Mull's cxx_assign_const replacement is 42, and clang
    // reads a bool back by its low bit, so the mutant stores 42 and every read of switch_issued
    // still sees false — no oracle can separate the two. DEMONSTRATED, not assumed, by the very run
    // that reports this survivor (CI 50766431325, mode=diff, not_covered=0 — so this line IS
    // covered): had 42 read back TRUE, `#1124: a CHANNEL_SETTLED drained while the switch's
    // SELECT_CHANNEL is still QUEUED ...` would have killed it — that case runs select_channel()
    // to Ok, and its 0x00 generator value is chosen as the record's initial switch_seq, so a
    // switch_issued reading true would pass settle_matches()' gate, match the detail {kWanted,
    // 0x00} on both bytes and report ChannelSettled where the case requires a ModuleEvent. It
    // survived instead, which is only consistent with the stored value reading false. That settles
    // the alternative reading (a coverage hole) in the negative. Same mutator, same argument,
    // already ratified on param_failure(), run_superframe() and open_superframe() above.
    // mutant-ok(equivalent, cxx_assign_const): a bool assigned false; 42 reads back false as well.
    node.switch_issued = false;
    // NOT armed here. spec FR-012 / protocol-l3 §3.2: "the host uses the descriptor's declared
    // switching time as its timeout" — that time is the one the MODULE declared, so it starts when
    // the module HAS the request. drain_channel_switches() arms it from the superframe's own
    // now_us at the instant the request goes on the wire; until then it is the unarmed sentinel and
    // tick_switch_timeouts() cannot reach it (core_types.hpp's kSwitchDeadlineUnarmed).
    //
    // Arming it at acceptance instead charged every superframe the request spent in the demand
    // ring to the module's own window, and for a module declaring settle_ms 0 (§3.2's "instant DSP
    // module") or carrying no SWITCHING record that window was over before the first demand phase:
    // the sweep in open_superframe() runs ahead of it, so the switch was reported timed out and
    // then dropped UNSENT — an answer, but never a switch. Reading the clock here at all was also
    // the one place this engine read time outside a superframe's own injected `now_us` (CLAUDE.md
    // rule 3). Review round 2 on PR #1085; the reading is recorded in docs/OPEN-QUESTIONS.md
    // (2026-12-20).
    node.switch_deadline_us = kSwitchDeadlineUnarmed;
    return CoreStatus::Ok;
}

void CoreEngine::forget_queued_switch(uint8_t node_id) {
    // The ring's own length, read once: each pass pops the head and re-pushes it unless it is this
    // node's, so EXACTLY one pass per item visits every item once and the survivors keep their FIFO
    // order (FR-005's carry-over by identity is about an item's PLACE, which one full rotation
    // preserves). Unlike the sibling drains' bounds, a LARGER bound here does not merely repeat
    // spent passes: a pass taken after the rotation has completed pops the head and re-pushes it
    // again, rotating the ring by one more item — which changes whose switch reaches the wire
    // first. Killed by a test rather than labelled equivalent: `FR-005: a forget that finds nothing
    // of its own leaves the OTHER queued switches in their FIFO order` (tests/unit/
    // test_core_channel.cpp) reaches this function with FOUR survivors and reads the service order
    // off the wire. The bounds are equivalent only for nought or one survivor, which is every other
    // case in that file — the gap review round 3 on PR #1085 found behind the two
    // `mutant-ok(equivalent)` labels that used to stand on these lines.
    const size_t passes = channel_queue_.size();
    for (size_t i = 0; i < passes; ++i) {
        ChannelSwitchItem item{};
        if (!channel_queue_.pop(item)) {
            return; // unreachable while passes == size(); the ring cannot empty mid-rotation
        }
        if (item.node_id == node_id) {
            continue; // forgotten: not re-pushed
        }
        // Cannot refuse: one item was just popped, so there is room for it.
        // mutant-ok(equivalent, cxx_replace_scalar_call): the push cannot refuse; see above.
        (void)channel_queue_.push(item);
    }
}

uint16_t CoreEngine::descriptor_settle_ms(const NodeRecord& node) const {
    if (node.descriptor == nullptr) {
        return 0; // not Discovered, or discovered without a blob: no declared window to honour
    }
    // protocol-l3 §4.1's record 0x11, read from the cached blob exactly as on_desc_chunk() reads
    // MODEL_ID from it — one streaming pass, no second parser, no copy (CLAUDE.md's "no second
    // parser" and rule 5's no-allocation rule both).
    l3::RecordCursor cursor(node.descriptor->blob, node.descriptor->len);
    l3::RecordView view{};
    while (!cursor.at_end() && cursor.next(view) == l3::Status::Ok) {
        if (view.type != TLV_SWITCHING) {
            continue;
        }
        l3::SwitchingRec rec{};
        // A cached blob passed l3::validate_descriptor (#1257), which requires a decodable
        // SWITCHING record, so the `return 0` fallbacks below are defensive, not reachable paths.
        // A CONTROL on this repo's contents, not a language guarantee: finish_descriptor() is the
        // only site that sets DescriptorCacheEntry::complete and it validates first.
        if (l3::decode_switching(view, rec) == l3::Status::Ok) {
            // l3/l3_descriptor.cpp already refuses a settle_ms above
            // LIMIT_switching_settle_ms_max at validate/decode time, so the value handed back here
            // is inside the YAML's own cap. A CONTROL on that codec, not a bound imposed here.
            return rec.settle_ms;
        }
        break;
    }
    return 0;
}

void CoreEngine::on_select_channel_answer(const link::MasterEvent& ev) {
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(ev.response.payload, ev.response.len, hdr, payload) != l3::Status::Ok) {
        return; // unreadable: evidence of nothing (CLAUDE.md rule 7); the deadline still stands
    }
    if (!reads_as_answer(hdr, OP_SELECT_CHANNEL)) {
        // protocol-l3 §3.1 (ruling item 11, #1367): no response, or malformed. It neither refuses
        // the switch nor accepts it, so the deadline still stands here too.
        return;
    }
    if (hdr.opcode != OP_ERROR) {
        return; // protocol-l3 §3.2's acceptance: completion is the drained CHANNEL_SETTLED
    }
    l3::ErrorResp err{};
    if (l3::decode_error_resp(payload.data, payload.len, err) != l3::Status::Ok) {
        // An ERROR whose code cannot be read carries nothing the ruled report could name, so it is
        // treated as the unreadable answer above and the switch is left to FR-013's deadline — a
        // STATED default (the 2026-12-20 ruling speaks of an answer "carrying the error code"),
        // not a ruled one. Totality (rule 7) holds either way: nothing past the decoder's own
        // length-checked view is read.
        return;
    }
    const size_t idx = node_index(tx_node_);
    if (idx == kNoNodeIndex || !nodes_[idx].in_use || !nodes_[idx].switch_outstanding) {
        // The node's slot emptied, or its record was reset, while the request was in flight: its
        // switch went with it (drain_channel_switches()' note), and NodeRemoved already told the
        // application. Nothing is outstanding, so there is nothing to refuse.
        return;
    }
    NodeRecord& node = nodes_[idx];
    // WHICH switch this answer refuses: the outstanding one, BY CONSTRUCTION. select_channel()
    // refuses a second request while one is outstanding (CoreStatus::SwitchOutstanding), and the
    // switch is armed only when this very request went on the wire (drain_channel_switches()), so
    // the record's switch_channel is the channel this SELECT_CHANNEL carried.
    //
    // Cleared BEFORE the report, as tick_switch_timeouts() does and for the same reason: clearing
    // is what makes a later ChannelSwitchTimedOut for this switch unreachable (the sweep reads only
    // outstanding switches) and what makes the next select_channel() for this node admissible at
    // once — whether or not the §8a ring accepts the report. A refusal BY THAT RING is counted in
    // dropped_deliveries_ like every other (§8a's drop-newest rule); reporting it is #1113's.
    // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
    node.switch_outstanding = false;
    // #1431 (rulings 2026-12-26, item 5, and 2026-12-27, item 4): this module's NEXT switch lets
    // the events queued by now go first, and no later one. With none queued it owes no wait. Here
    // and nowhere else: a settled or a timed-out switch has #1535's rule instead.
    node.switch_yields_to_before = next_event_order_;
    // switch_deadline_us is left as it is, as the settle path leaves it: nothing reads it while
    // the switch is not outstanding, and select_channel() re-writes it to the unarmed sentinel.
    // NO call to note_module_outcome() or health_ here: complete_request() has already classified
    // this answer for module liveness (classify_module_answer(): ERR_BUSY and SELECT_CHANNEL's
    // ERR_UNKNOWN_TARGET are Inconclusive), and a refusal is the module's answer, not a transport
    // failure (pinned by `#1123: a refused switch is not a transport failure`).
    LifecycleEvent refused{};
    refused.kind = LifecycleKind::ChannelSwitchRefused;
    refused.node_id = tx_node_;
    refused.refused_channel = node.switch_channel;
    refused.refused_error = err.code;
    (void)enqueue_lifecycle(refused);
}

void CoreEngine::tick_switch_timeouts(uint64_t now_us) {
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || !node.switch_outstanding) {
            continue;
        }
        // At the deadline, not after it: the module's declared window is the time it asked for, and
        // the instant it ends is the first instant the switch has overrun. `>=` rather than `>` is
        // also what makes a declared settle_ms of 0 time out at the superframe after the request
        // went out instead of never (pinned by `FR-012: settle_ms = 0 times out at the next
        // superframe`).
        //
        // This is also the whole of the exemption for an ACCEPTED but not yet issued switch: its
        // deadline is kSwitchDeadlineUnarmed, which no reading of a uint64_t microsecond clock can
        // reach, so a request still waiting for its demand slot is skipped here without a second
        // flag or a second test (core_types.hpp's note on the sentinel). PROVED BY CONSTRUCTION
        // from the type's range; pinned by `FR-012/protocol-l3 §3.2: the declared switching window
        // starts when the request REACHES THE WIRE`.
        if (now_us < node.switch_deadline_us) {
            continue;
        }
        // Cleared BEFORE the report, and that order is what makes FR-013's "exactly once" true by
        // construction rather than by a second flag: this loop is the only reader of the pair, and
        // the next superframe's pass sees nothing outstanding — whether or not the §8a ring
        // accepted the notice. A refusal is counted in dropped_deliveries_ like every other
        // (§8a's drop-newest rule); it is NOT retried by leaving the switch outstanding, which
        // would hold the node's one switch slot indefinitely and report a timeout for it later at
        // an instant that means nothing.
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        node.switch_outstanding = false;
        // spec FR-013: "report ... as not completed within that time, rather than leaving the
        // application without an answer". No re-issue (protocol-l3 §3.2 grants none), and NO call
        // to note_module_outcome() or health_: the module answered every transaction it was sent,
        // so trunk §7's failure accounting must see nothing here — a settle that never arrives is
        // a module fault, not a transport one (pinned by `FR-013: a settle timeout is not a
        // transport failure`).
        report(LifecycleKind::ChannelSwitchTimedOut, id);
    }
}

bool CoreEngine::settle_matches(const NodeRecord& node, const l3::GetEventResp& resp) const {
    if (!node.switch_outstanding) {
        return false; // nothing is waiting on a settle: protocol-l3 §3.4's "stale or duplicated"
    }
    // A switch whose SELECT_CHANNEL has not reached the wire cannot have caused any settle: the
    // module has not been asked. Refused whatever the detail carries — on `main` before #1124 a
    // settle drained while the request still waited in the channel ring completed the switch, and
    // the request was then dropped unsent. Demonstrated by `#1124: a CHANNEL_SETTLED drained while
    // the switch's SELECT_CHANNEL is still QUEUED does not complete it, whatever seq it carries`.
    if (!node.switch_issued) {
        return false;
    }
    // §3.4: CHANNEL_SETTLED's detail is `u8 channel, u8 seq`, the seq being the causing
    // SELECT_CHANNEL's own L3 seq. RULE (ruling 2026-12-20, docs/OPEN-QUESTIONS.md "Maintainer
    // rulings on seven pending entries", item 2 — option (b) of the 2026-12-20 T035/T036 entry's
    // reading 2; issue #1124): a settle completes the outstanding switch only when BOTH bytes match
    // — the channel the switch asked for, and the seq drain_channel_switches() recorded when its
    // request went on the wire. This closes the residue that entry stated: a duplicated settle for
    // the same channel, arriving while a LATER switch to that channel is outstanding, carries the
    // earlier request's seq and no longer completes the later switch (`#1124: a DUPLICATE of an
    // earlier switch's settle ...`). Anything that fails the test is delivered as a ModuleEvent
    // like any other settle the host is not waiting on (on_event_drain()).
    //
    // The comparison is plain u8 equality, never an ordering or a window: the seq counter wraps
    // (l3_seq_ is one u8 shared by every request), and equality is the only comparison that
    // wrapping cannot break (`#1124: the seq is compared by plain u8 equality ...`). Equality
    // cannot tell apart two requests 256 issues apart; that needs a duplicate settle to survive
    // 256 of this engine's requests, which is ASSUMED not to happen, not proved.
    //
    // TOTAL for any detail the codec accepts (rule 7): the length is tested before either byte is
    // read. A detail of fewer than two bytes names no seq and therefore matches nothing — the
    // one-byte acceptance this predicate used to grant is withdrawn by the ruling (`#1124: a
    // CHANNEL_SETTLED naming only the channel — no seq byte — does NOT complete the switch`).
    return resp.detail.data != nullptr && resp.detail.len >= 2 &&
           resp.detail.data[0] == node.switch_channel && resp.detail.data[1] == node.switch_seq;
}

bool CoreEngine::enqueue_param_result(ParamRequestId id, const ParamResult& result) {
    ParamResultDelivery delivery{};
    delivery.id = id;
    delivery.result = result;
    if (!pending_param_results_.push(delivery)) {
        ++dropped_deliveries_;              // §8a: one total for both rings ...
        ++dropped_param_result_deliveries_; // ... and #1061's per-stream share of it
        // R-10 (ruling 2026-12-20, docs/OPEN-QUESTIONS.md item 3; #1125): an id is released
        // when its result is delivered OR WHEN THAT DELIVERY IS REFUSED. The request is over
        // here: its outcome is lost and counted just above, and no queued record names the id
        // (a Get's ParamOpItem left param_queue_ when it was issued or dropped), so handing it
        // out again cannot alias a live request. Demonstrated by `R-10 (ruling 2026-12-20): a Get
        // result the full ring refuses gives its id back ...` and `... an id released by a
        // refusal and reused carries only the new request's result ...`.
        release_request_id(id);
        return false;
    }
    return true;
}

size_t CoreEngine::node_index(uint8_t node_id) {
    // data-model.md §3 / R-05: the table is indexed by `node_id - ADDR_module_min`, and
    // core/core_types.hpp's static_asserts already pin that the whole module address range fits
    // inside LIMIT_max_nodes entries. Any other id — the host's own address, a backplane
    // address, 0xFF — names no entry.
    if (node_id < ADDR_module_min || node_id > ADDR_module_max) {
        return kNoNodeIndex;
    }
    return static_cast<size_t>(node_id) - static_cast<size_t>(ADDR_module_min);
}

size_t CoreEngine::backplane_index(uint8_t addr) {
    // data-model.md §4 / trunk §5: 0x01..0x0F are the backplane addresses; the host's own
    // address and every module id name no BackplaneRecord.
    if (addr < ADDR_backplane_min || addr > ADDR_backplane_max) {
        return kNoNodeIndex;
    }
    return static_cast<size_t>(addr) - static_cast<size_t>(ADDR_backplane_min);
}

DiscoveryState CoreEngine::discovery_state(uint8_t node_id) const {
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex) {
        return DiscoveryState::Undiscovered;
    }
    return nodes_[idx].discovery;
}

bool CoreEngine::node_in_use(uint8_t node_id) const {
    const size_t idx = node_index(node_id);
    if (idx == kNoNodeIndex) {
        return false;
    }
    return nodes_[idx].in_use;
}

bool CoreEngine::backplane_enrolled(uint8_t addr) const {
    const size_t idx = backplane_index(addr);
    if (idx == kNoNodeIndex) {
        return false;
    }
    return backplanes_[idx].enrolled;
}

uint32_t CoreEngine::dropped_deliveries() const {
    return dropped_deliveries_;
}

uint32_t CoreEngine::dropped_lifecycle_deliveries() const {
    return dropped_lifecycle_deliveries_;
}

uint32_t CoreEngine::dropped_param_result_deliveries() const {
    return dropped_param_result_deliveries_;
}

uint32_t CoreEngine::suppressed_param_reports() const {
    return suppressed_param_reports_;
}

bool CoreEngine::reassigned_since(const LifecycleEvent& ev) const {
    const size_t idx = node_index(ev.node_id);
    if (idx == kNoNodeIndex) {
        return false;
    }
    const NodeRecord& node = nodes_[idx];
    return node.in_use && node.enrol_generation != ev.failed_generation;
}

void CoreEngine::report(LifecycleKind kind, uint8_t node_id) {
    LifecycleEvent ev{};
    ev.kind = kind;
    ev.node_id = node_id;
    (void)enqueue_lifecycle(ev);
}

bool CoreEngine::answer_usable(TxKind kind, const link::FrameFields& response,
                               uint8_t& node_id) const {
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(response.payload, response.len, hdr, payload) != l3::Status::Ok ||
        !reads_as_answer(hdr, tx_opcode_)) {
        return false;
    }
    node_id = hdr.node_id;
    if (hdr.opcode == OP_ERROR) {
        return payload.len != 0u; // no body, no error code: account_busy()'s undecodable class
    }
    if (kind == TxKind::StatusPoll) {
        l3::StatusBlock blk{};
        return l3::decode_status_block(payload.data, payload.len, blk) == l3::Status::Ok;
    }
    if (kind == TxKind::SlotMap) {
        l3::BpSlotMapResp map{};
        return l3::decode_bp_slot_map_resp(payload.data, payload.len, map) == l3::Status::Ok;
    }
    return true;
}

void CoreEngine::note_answer_fault(TxKind kind, const link::MasterEvent& ev, bool refused) {
    const size_t bp_idx = backplane_index(tx_addr_);
    if (bp_idx == kNoNodeIndex || !backplanes_[bp_idx].enrolled) {
        return;
    }
    BackplaneRecord& bp = backplanes_[bp_idx];
    const size_t node_idx = node_index(tx_node_);
    uint8_t* run = nullptr;
    if (kind == TxKind::StatusPoll) {
        run = &bp.status_fault_run;
    } else if (kind == TxKind::SlotMap) {
        run = &bp.slot_map_fault_run;
    } else if (node_idx != kNoNodeIndex && nodes_[node_idx].in_use) {
        run = &nodes_[node_idx].refused_id_run;
    } else {
        return; // an enrolment probe, or a slot that emptied meanwhile
    }
    const bool own = node_idx == kNoNodeIndex;
    // mutant-ok(equivalent, cxx_init_const): read only if usable, and then it has been written.
    uint8_t answered_as = 0;
    const bool usable =
        ev.kind == link::MasterEvent::Answered && answer_usable(kind, ev.response, answered_as);
    // Unreadable bytes passed on for a module are the module's fault or the bridge's; the ruling of
    // 2026-12-27 (#1521) charges the module, so they are no fault here. Silence is trunk §7's.
    if (refused || (own && ev.kind == link::MasterEvent::Answered && !usable)) {
        if (*run != TRUNK_suspect_after_failures) {
            ++*run;
        }
    } else if (usable && answered_as == tx_node_) {
        // Not for another id: §3's rule leaves some kinds unchecked (screen_addressee()), so the
        // host reads such an answer, but it does not show that the backplane has the id right.
        *run = 0;
    }

    // The backplane's own two requests are one matter: together they are its status, its events and
    // its slot map. Once reported, it is over when both have been answered usably.
    const unsigned own_run = unsigned{bp.status_fault_run} + bp.slot_map_fault_run;
    bool fault =
        own_run >= (bp.answer_fault_reported ? 1u : unsigned{TRUNK_suspect_after_failures});
    // A module's count stays where it is while nobody asks that module anything, so it holds the
    // fault only from a whole run on. A released module's record is reset, and its count with it.
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        const NodeRecord& node = nodes_[node_index(id)];
        fault = fault || (node.in_use && node.backplane_addr == tx_addr_ &&
                          node.refused_id_run == TRUNK_suspect_after_failures);
    }
    if (fault == bp.answer_fault_reported) {
        return;
    }
    const LifecycleKind told =
        fault ? LifecycleKind::BackplaneAnswerFault : LifecycleKind::BackplaneAnswerFaultCleared;
    if (lifecycle_admissible(told)) { // else owed: offered again at this address's next outcome
        report(told, tx_addr_);
        bp.answer_fault_reported = fault;
    }
}

void CoreEngine::on_notice(link::Notice notice, uint8_t addr) {
    // R-03 / spec FR-022: a 1:1 forward. link::HealthTracker tracks TRUNK addresses only, so
    // every notice reaching here is about a BACKPLANE (the four per-node kinds) or about the bus
    // as a whole (the three bus-level kinds, which carry addr 0 — link/health.hpp:21-23).
    //
    // link/health.hpp:25-31 forbids re-entering the tracker from here, and nothing below does:
    // this reads and writes only this engine's own tables. It does NOT call back either — §8a's
    // rings are the only delivery path and only drain_callbacks() reads them (spec FR-021).
    //
    // Where this path needs time it reads the injected Clock, inside degrade_nodes_behind()
    // (CLAUDE.md rule 3): the notice carries none — HealthListener's signature has no now_us —
    // and the cascade has to stamp NodeRecord::suspect_since_us so that the module's own
    // SUSPECT -> OFFLINE dwell (tick_node_liveness()) is measured from when it became unreachable.
    //
    // The three bus-level notices first, because they name no node at all and so must never be
    // looked up in the backplane table: addr is 0 there (trunk §5's host address), which is not a
    // backplane and must not become one (link/health.cpp's own is_node_addr() guard, one layer
    // down, exists for the same reason).
    switch (notice) {
    case link::Notice::BUS_FAULT:
        // data-model.md §7: node_id 0, "distinct from any single node's own transition" (US5 AS6).
        report(LifecycleKind::BusFault, kBusNodeId);
        // R-03: with the whole trunk down, every module behind every backplane is unreachable.
        degrade_nodes_behind(kBusNodeId, /*to_offline=*/false);
        return;
    case link::Notice::BUS_RECOVERED:
        report(LifecycleKind::BusRecovered, kBusNodeId);
        // Deliberately NO cascade back to reachable HERE, and this is not the gap it looks like.
        // trunk §7 clears a declared bus fault on the first valid answer from ONE address, which
        // says nothing about the other fourteen — so restoring every module would report modules
        // behind a still-silent backplane live. The restore is per backplane instead, on that
        // backplane's own RECOVERED notice below, which the tracker raises for exactly the
        // addresses that really answered again (R-03: "both its backplane and its own polling").
        return;
    case link::Notice::ALERT:
        // FORWARDED AS NOTHING, deliberately, and this case exists so that it is a decision and
        // not a default. link/health.cpp:685-686 raises ALERT in the same breath as BUS_FAULT
        // ("one system alert per episode"), and data-model.md §7 allocates no LifecycleKind for
        // it — the one it could plausibly carry is BusFault, which has just been delivered for the
        // same episode, and US5 AS6 plus SC-006 both require that to arrive exactly once. Adding
        // an enumerator is a human ruling on the data model, not an implementation choice
        // (recorded in docs/OPEN-QUESTIONS.md, 2026-12-19, with the recommendation).
        return;
    case link::Notice::ENROLLED:
    case link::Notice::SUSPECT:
    case link::Notice::OFFLINE:
    case link::Notice::RECOVERED:
        break;
    }

    // The four per-node notices. An address that is no backplane names no record and is ignored
    // by BOUND rather than followed into a table write (CLAUDE.md rule 7), which is the same
    // contract the two public introspection accessors keep for any uint8_t.
    const size_t idx = backplane_index(addr);
    if (idx == kNoNodeIndex) {
        return;
    }
    switch (notice) {
    case link::Notice::ENROLLED:
        // data-model.md §4's BackplaneRecord::enrolled is "link::Notice::ENROLLED seen for this
        // address", which is what gates this backplane's own status poll (spec FR-002) — so it is
        // set here, at the one place the tracker announces it, rather than inferred from a
        // transaction outcome this engine would have to re-classify. §7 allocates no kind for it:
        // enrolment is observable through backplane_enrolled(), not as an event.
        backplanes_[idx].enrolled = true;
        break;
    case link::Notice::SUSPECT:
        report(LifecycleKind::BackplaneSuspect, addr);
        degrade_nodes_behind(addr, /*to_offline=*/false);
        break;
    case link::Notice::OFFLINE:
        report(LifecycleKind::BackplaneOffline, addr);
        degrade_nodes_behind(addr, /*to_offline=*/true);
        break;
    case link::Notice::RECOVERED:
        report(LifecycleKind::BackplaneRecovered, addr);
        // The INVERSE of the SUSPECT/OFFLINE cascade, and spec US5 AS5's only route back for a
        // module that was never unreachable on its own account: this engine issues no
        // module-addressed traffic of its own once a module's discovery and demand work are done
        // (tick_node_liveness()'s note), so a module degraded purely by its backplane would
        // otherwise stay reported OFFLINE for ever — until the APPLICATION happened to submit a
        // parameter operation. Restores only the modules whose own counter never condemned them, in
        // either order: one that reached TRUNK_suspect_after_failures on its own — before this
        // outage or during it — answers for itself (restore_nodes_behind()).
        restore_nodes_behind(addr);
        break;
    case link::Notice::BUS_FAULT:
    case link::Notice::ALERT:
    case link::Notice::BUS_RECOVERED:
        // Returned above; listed so this switch stays exhaustive over link/link_types.hpp:99-107
        // and a future enumerator is a compiler warning rather than a silent discard.
        break;
    }
}

void CoreEngine::degrade_nodes_behind(uint8_t backplane_addr, bool to_offline) {
    const uint64_t now_us = clock_.now_us();
    // Over the ADDRESS range, not over the table's extent, so the sixteen headroom entries no
    // module address reaches are never visited at all — the same loop tick_event_fault_holds()
    // walks, for the same reason (core/core_types.hpp §3's note on the table's size).
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        // Discovered only, for complete_request()'s reason: AS1 makes NodeDiscovered the first
        // thing the application hears about a node, so a slot still being identified is not
        // reported suspect on its backplane's behalf either.
        if (!node.in_use || node.discovery != DiscoveryState::Discovered) {
            continue;
        }
        // kBusNodeId means "every module", and no module's backplane_addr is ever 0 — 0 is
        // NodeRecord's own "no backplane" sentinel (core/core_types.hpp §3) — so the equality
        // below cannot accidentally select an unowned node for a per-backplane notice.
        if (backplane_addr != kBusNodeId && node.backplane_addr != backplane_addr) {
            continue;
        }
        degrade_node(node, id, to_offline, now_us);
    }
}

void CoreEngine::restore_nodes_behind(uint8_t backplane_addr) {
    // The mirror of degrade_nodes_behind(), over the same address range and with the same two
    // skips. Takes no time: clearing a SUSPECT costs no new timestamp, and the one it clears is
    // the dwell this module will no longer serve out.
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || node.discovery != DiscoveryState::Discovered) {
            continue;
        }
        if (node.backplane_addr != backplane_addr) {
            continue;
        }
        if (!node.suspect_or_worse) {
            continue; // nothing to close: no NodeSuspect was ever reported for it
        }
        // ONLY the modules the cascade degraded, and the counter is what says which those are:
        // note_module_outcome() advances it on every Unreachable outcome whether or not the node is
        // already degraded (see its comment), so a count at or past TRUNK_suspect_after_failures
        // means this module's OWN polling condemned it — before the outage, during it, or both —
        // and a count below means its own polling never said anything bad (R-03's "recovers only
        // when both its backplane and its own polling say so"). The condemned one stays unreachable
        // until it answers for itself (note_module_outcome()'s Alive path); its backplane answering
        // is not evidence about the slot behind it, which is the same argument that makes a bridged
        // ERR_BUSY inconclusive. What the counter holds is evidence about the module and nothing
        // else: a module-addressed transaction the BACKPLANE left unanswered reaches the counter
        // only when the backplane's own answers bracket it on both sides (complete_request() /
        // settle_bridged_silence()), so a failure of the trunk address's never does.
        if (node.consecutive_failures >= TRUNK_suspect_after_failures) {
            continue;
        }
        node.suspect_or_worse = false;
        // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
        node.offline = false;
        node.suspect_since_us = 0;
        // consecutive_failures is DELIBERATELY left alone, and this is the one line of the restore
        // whose absence is load-bearing. The Alive path clears the run because the module ANSWERED;
        // here it has answered nothing, so clearing it would record a success that never happened —
        // and worse, trunk §7 makes a marginal backplane flap, so a cleared run can never complete
        // again: a module answering §8's "no live module" for ever would be reported NodeRecovered
        // once per flap and NodeOffline never, with AS4's "told of each transition" unmet.
        // Demonstrated by `US5 AS4/AS5: a flapping backplane never launders a dead module ...` and
        // `US5 AS5: a module the cascade restored keeps its OWN part-finished run ...` (red team
        // round 3, ATK-8/ATK-2); recorded in docs/OPEN-QUESTIONS.md 2026-12-20.
        // #1066: owed, not latched — a NodeRecovered the full ring has no room for is re-offered.
        report_node_health(node, id);
    }
}

void CoreEngine::settle_bridged_silence(uint8_t backplane_addr, BackplaneRecord& backplane,
                                        bool answered, uint64_t now_us) {
    // The second half of complete_request()'s bracket, run on every own-behalf outcome of this
    // backplane's. `answered` says which way each silence held open behind it settles:
    //   answered  -> the bridge has now answered for itself on BOTH sides of that silence while
    //                producing nothing for its slot, which trunk §8 forbids of a working bridge:
    //                the slot is what was unreachable, so the module takes the failure.
    //   !answered -> the trunk address itself has now failed, so the silence is plausibly the same
    //                outage. No module is charged; the trunk address is, for each silence held
    //                since it last answered, so its run stands where it would have stood had they
    //                been charged as they happened (trunk §7).
    // One failure, one party (maintainer ruling 2026-12-22, item 3; #1351).
    // Either way the flag is consumed, so a single unanswered transaction is settled at most once
    // and can never be counted twice.
    if (backplane.bridged_silence_outstanding) {
        backplane.bridged_silence_outstanding = false;
        // Over the ADDRESS range, like both cascade loops and for the same reason (the table's
        // headroom entries no module address reaches are never visited).
        for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
            NodeRecord& node = nodes_[node_index(id)];
            if (!node.silence_unattributed || node.backplane_addr != backplane_addr) {
                continue; // another backplane's module settles on ITS backplane's own outcome
            }
            node.silence_unattributed = false;
            // Discovered only, for complete_request()'s reason: AS1 makes NodeDiscovered the first
            // thing the application hears about a node. Re-tested here rather than assumed, since
            // the flag was set on an earlier transaction and reconcile_slot_map() may have emptied
            // the slot in between (which resets the record, flag included).
            if (answered && node.in_use && node.discovery == DiscoveryState::Discovered) {
                note_module_outcome(id, node, ModuleEvidence::Unreachable, now_us);
            }
        }
    }
    const uint8_t held = backplane.held_silences;
    backplane.held_silences = 0;
    backplane.own_transaction_answered = answered;
    for (uint8_t i = 0; !answered && i < held; ++i) {
        health_.on_result(backplane_addr, false, now_us);
    }
}

void CoreEngine::degrade_node(NodeRecord& node, uint8_t node_id, bool to_offline, uint64_t now_us) {
    // Monotone, in trunk §7's own order: a module is reported SUSPECT before it is reported
    // OFFLINE, each at most once per episode, so the stream the application sees is well formed
    // (a NodeRecovered later closes it — note_module_outcome()). A backplane reaches OFFLINE only
    // from SUSPECT, so the first branch has normally already fired by then; it is kept
    // unconditional so a module that was healthy at the moment of an OFFLINE notice is still never
    // reported offline without having been reported suspect.
    if (!node.suspect_or_worse) {
        node.suspect_or_worse = true;
        node.suspect_since_us = now_us;
    }
    if (to_offline && !node.offline) {
        node.offline = true;
    }
    // #1066: the latches above are the module's state; what the application is told follows them
    // through report_node_health(), which leaves a report the ring cannot take OWED instead of
    // latching it as delivered — the shape set_exhaustion_reported(bp, slot,
    // enqueue_lifecycle(...)) already defends against one concern away. Called unconditionally,
    // not under the two latch guards, so a second transition of the SAME episode also re-offers
    // whatever is still owed; that is counted as nothing, by offer_node_health(). With room
    // throughout this enqueues exactly what the two former report() calls did: each latch is set
    // at most once per episode above, and a report already accepted is never offered again.
    report_node_health(node, node_id);
}

bool CoreEngine::offer_node_health(const LifecycleEvent& ev) {
    // A health report the ring has no room for is OWED, not lost: reoffer_node_health() offers it
    // again, once per superframe, until it lands (#1066). So it is offered only into a ring with
    // ROOM, and §8a's drop counts — which count deliveries the application will never get — do not
    // move for it. Pushing it to be refused instead would count the same still-coming notice once
    // per offer: once at the transition, again at the next transition of the same episode
    // (degrade_node() re-offers whatever is still owed), and again every superframe — which is a
    // false positive for exactly the question #1061's per-stream split exists to answer.
    // Demonstrated by `#1066/#1061: an owed health report is never counted as a lost delivery ...`;
    // checked per push rather than once per call, so a re-offer of two reports into a ring with
    // one free slot leaves the second owed rather than counting it.
    // This is why NO health report of the three kinds ever moves §8a's counters — including one a
    // later transition CANCELS before it lands, which is reported nowhere and counted nowhere (see
    // dropped_lifecycle_deliveries() for the class and the reasoning; the two `... CANCELLED by
    // ...` cases in test_core_lifecycle.cpp pin it, docs/OPEN-QUESTIONS.md 2026-12-22 records it
    // as a ruling a maintainer may overturn).
    if (!lifecycle_admissible(ev.kind)) {
        return false;
    }
    return enqueue_lifecycle(ev); // there is room, so this cannot refuse and counts nothing
}

void CoreEngine::report_node_health(NodeRecord& node, uint8_t node_id) {
    // #1461 (ruling 2026-12-26, item 6): nothing about this module's health before the application
    // has been told of the module (US5 AS1). A hold and not a loss: the latches keep the state, so
    // reoffer_node_health() offers whatever is still true once the presence event has landed.
    if (node.presence_owed) {
        return;
    }
    LifecycleEvent ev{};
    ev.node_id = node_id;
    // NodeRecovered first: an episode the application was TOLD of has closed — the module is not
    // suspect at all any more, or the application was told OFFLINE and the module is now only
    // suspect. The latter is reachable only through a restore and then a fresh degrade (both
    // latches clear together, in restore_nodes_behind() and note_module_outcome()'s Alive path),
    // so it is a recovery followed by a new episode. An episode the application was never told of
    // owes no NodeRecovered: US5 AS5's "told it is live again" closes a NodeSuspect it received.
    if (node.reported_suspect &&
        (!node.suspect_or_worse || (node.reported_offline && !node.offline))) {
        ev.kind = LifecycleKind::NodeRecovered;
        if (!offer_node_health(ev)) {
            return;
        }
        // Both stores close the episode in the application's view, and both are the shape line 89
        // ratified: a bool assigned FALSE, where the mutation's 42 reads back false as well
        // (assumed — clang truncates the load to i1, so only bit 0 is read). Corroborated inside
        // this very function: `reported_suspect = true` and `reported_offline = true` below are
        // changed lines carrying the same mutator and both are KILLED (CI run 51133599681 reported
        // neither as a survivor), which happens only if 42 does read back false.
        // mutant-ok(equivalent, cxx_assign_const): a bool assigned false; 42 reads back false too.
        node.reported_suspect = false;
        // mutant-ok(equivalent, cxx_assign_const): a bool assigned false; 42 reads back false too.
        node.reported_offline = false;
    }
    // trunk §7's order: SUSPECT before OFFLINE, and OFFLINE only once the SUSPECT was ACCEPTED.
    // The early return on an unplaceable NodeSuspect is what makes "never NodeOffline for a module
    // the application was never told was suspect" hold under a full ring — by construction of this
    // function's order, given that this is the only enqueue site for the three kinds (a property
    // of the current contents of core/, not a language guarantee); demonstrated by `#1066: the
    // application never sees NodeOffline for a module whose NodeSuspect the ring refused`.
    if (node.suspect_or_worse && !node.reported_suspect) {
        ev.kind = LifecycleKind::NodeSuspect;
        if (!offer_node_health(ev)) {
            return;
        }
        node.reported_suspect = true;
    }
    if (node.offline && !node.reported_offline) {
        ev.kind = LifecycleKind::NodeOffline;
        if (!offer_node_health(ev)) {
            return;
        }
        node.reported_offline = true;
    }
}

void CoreEngine::reoffer_node_health() {
    // Over the ADDRESS range, like the cascade loops. A record not in use has both pairs clear
    // (reset with the record), so it owes nothing and is skipped by the comparison alone.
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        // Nothing more can be offered this superframe; the rest stay owed. Not load-bearing —
        // offer_node_health() refuses to push into a full ring anyway — but it stops the walk
        // rather than visiting the remaining records to learn the same thing 112 times. That is
        // also why replacing this call with a constant changes nothing: the walk then visits the
        // remaining records and every push is refused by offer_node_health(), enqueuing exactly
        // what the early return would have. The replacement reads FALSE, not true — a constant
        // TRUE here would return before every re-offer and is killed by the #1066 cases, which
        // drain to make ROOM and then require the owed report to arrive.
        // mutant-ok(equivalent, cxx_replace_scalar_call): a false here only walks on; see above.
        if (pending_lifecycle_.full()) {
            return;
        }
        NodeRecord& node = nodes_[node_index(id)];
        if (node.reported_suspect == node.suspect_or_worse &&
            node.reported_offline == node.offline) {
            continue;
        }
        report_node_health(node, id);
    }
}

void CoreEngine::note_module_outcome(uint8_t node_id, NodeRecord& node, ModuleEvidence evidence,
                                     uint64_t now_us) {
    if (evidence == ModuleEvidence::Inconclusive) {
        // The transaction concluded but proved NOTHING about the module: neither advance nor
        // clear. The counter is a run of evidence of absence, so an answer that is not evidence
        // either way must leave it exactly where it was — advancing it would report a live module
        // unreachable, and clearing it would report a module live on an answer it never gave.
        return;
    }
    if (evidence == ModuleEvidence::Alive) {
        // trunk §7's own rule, one layer up: any valid answer clears the run. A silence still
        // awaiting its bracket goes with it: the module has since answered for itself, so settling
        // that silence afterwards would re-open a run this answer closed.
        node.consecutive_failures = 0;
        node.silence_unattributed = false;
        if (node.suspect_or_worse) {
            node.suspect_or_worse = false;
            // mutant-ok(equivalent, cxx_assign_const): a bool reads 42's low bit, 0 (assumed).
            node.offline = false;
            node.suspect_since_us = 0;
            // #1066: owed, not latched (report_node_health()).
            report_node_health(node, node_id);
        }
        return;
    }
    // The count keeps running while the node is already unreachable, saturating rather than
    // wrapping. It is the record of what this module's OWN polling has said, which
    // restore_nodes_behind() reads to tell a module the cascade degraded from one that condemned
    // itself — so it may not stop at the latch: the cascade sets suspect_or_worse WITHOUT touching
    // the counter (degrade_node()), and a count frozen there cannot distinguish a module that
    // answered trunk §8's "no live module" to every request of the outage from one that was never
    // asked anything at all. What keeps NodeSuspect an EDGE is the latch below, not a stalled
    // count: the transition is reported on the superframe the count CROSSES the threshold and
    // never again until a NodeRecovered closes the episode.
    if (node.consecutive_failures < UINT8_MAX) {
        ++node.consecutive_failures;
    }
    // trunk §7: 3 consecutive failed transactions -> SUSPECT, by the generated symbol
    // (CLAUDE.md rule 4). >= rather than ==, so a count that somehow passed the threshold still
    // reports rather than running on silently. The dwell towards OFFLINE is tick_node_liveness()'s,
    // measured from the suspect_since_us stamped here — later failures of the same episode do not
    // re-stamp it, so a module failing steadily still reaches OFFLINE on time.
    if (!node.suspect_or_worse && node.consecutive_failures >= TRUNK_suspect_after_failures) {
        node.suspect_or_worse = true;
        node.suspect_since_us = now_us;
        report_node_health(node, node_id); // #1066: owed, not latched
    }
}

void CoreEngine::tick_node_liveness(uint64_t now_us) {
    // trunk §7: 1 s in SUSPECT -> OFFLINE, as kModuleOfflineAfterSuspectUs (core/core_types.hpp,
    // from TRUNK_offline_after_suspect_ms). The subtraction is written defensively for the same
    // reason link/health.cpp:19 writes elapsed_us() that way: the Clock contract makes now_us
    // monotonic, so it cannot wrap, but a caller that rewound it would otherwise turn one bad call
    // into an elapsed time of ~2^64 us and age every suspect module at once.
    for (uint8_t id = ADDR_module_min; id <= ADDR_module_max; ++id) {
        NodeRecord& node = nodes_[node_index(id)];
        if (!node.in_use || !node.suspect_or_worse || node.offline) {
            continue;
        }
        const uint64_t elapsed_us =
            now_us >= node.suspect_since_us ? now_us - node.suspect_since_us : 0u;
        if (elapsed_us >= kModuleOfflineAfterSuspectUs) {
            node.offline = true;
            // #1066: owed, not latched — and never ahead of an owed NodeSuspect, which
            // report_node_health() offers first.
            report_node_health(node, id);
        }
    }
}

CoreEngine::ModuleEvidence CoreEngine::classify_module_answer(TxKind kind, uint8_t request_opcode,
                                                              const uint8_t* resp,
                                                              size_t len) const {
    l3::Header hdr{};
    l3::Bytes payload{};
    if (l3::decode_message(resp, len, hdr, payload) != l3::Status::Ok) {
        // An answer this host cannot read is evidence of NOTHING (CLAUDE.md rule 7). The frame was
        // still answered at L2, so trunk §7's own view of the backplane is unaffected; about the
        // module behind it this host learns neither that it answered nor that it did not. That is
        // the verdict on ONE: complete_request() scores the one that completes a run (#1521).
        return ModuleEvidence::Inconclusive;
    }
    if (!reads_as_answer(hdr, request_opcode)) {
        // protocol-l3 §3.1 (ruling item 11, #1367): not a response, a malformed one, or one to some
        // other request (#1396, #1566), so evidence of nothing either. It must not clear a failure
        // run or revive a delivered NodeOffline. A completed run of them is scored by
        // complete_request(), as above (#1521).
        return ModuleEvidence::Inconclusive;
    }
    if (hdr.opcode == request_opcode) {
        // protocol-l3 §3/§3.1: the conforming answer to THIS request, which trunk §8 has the
        // backplane bridge from the module, not author. That a backplane keeps to §8 is ASSUMED:
        // one that forges the right opcode is believed (docs/THREAT-MODEL.md §4.1, accepted).
        return ModuleEvidence::Alive;
    }
    // What is left is an ERROR: reads_as_answer() let nothing else through.
    l3::ErrorResp err{};
    if (l3::decode_error_resp(payload.data, payload.len, err) != l3::Status::Ok) {
        return ModuleEvidence::Inconclusive; // an unreadable detail, as above
    }
    if (err.code == ERR_BUSY) {
        // trunk §8 makes ERR_BUSY the answer a backplane gives INSTEAD of reaching the module
        // ("otherwise ERR_BUSY ... MUST NOT stall the trunk", and "an ERR_BUSY answer is a valid
        // response at L2 — the poll itself did not fail"). So the BRIDGE answered and the module
        // did not: it is not a failed transaction, and it is not proof of life either. Counting it
        // would report a healthy-but-loaded rig's modules unreachable (CLAUDE.md rule 6 makes
        // ERR_BUSY the correct answer rather than a stall); clearing a delivered NodeOffline on it
        // would tell the application a dead module is live again on an answer the module never
        // gave. The unbounded-busy consequence — a bridge answering ERR_BUSY for ever keeps a
        // module's count wherever it stood — is trunk §10.5 / #157 / the 2026-09-06 "#110 F1b"
        // entry, and is not decided here.
        return ModuleEvidence::Inconclusive;
    }
    if (err.code == ERR_BAD_PAYLOAD || err.code == ERR_UNKNOWN_OPCODE ||
        err.code == ERR_NOT_PERMITTED) {
        // An ALLOWLIST (#1350; maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer
        // rulings on the f3-core backlog", item 2): only these codes show the MODULE parsed the
        // request (it read the opcode, the payload, or the permission it needed), so only they
        // are proof of life. A code the YAML allocates later is neutral by default, not alive.
        return ModuleEvidence::Alive;
    }
    if (err.code != ERR_UNKNOWN_TARGET) {
        // ERR_INTERNAL is neutral: trunk §8 lets a backplane answer "the applicable protocol
        // error ... on the module's behalf", and an internal fault is one a bridge can report as
        // readily as a module, so it says nothing about which of them answered. Neither a failure
        // nor a recovery: the run stays where it stood, as for ERR_BUSY. Any other allocated code
        // is neutral for the same reason (an unallocated one never gets here: decode_error_resp()
        // refuses it above, rule 7).
        return ModuleEvidence::Inconclusive;
    }
    // ERR_UNKNOWN_TARGET is AMBIGUOUS, and which way depends on the opcode that was asked.
    // protocol/omgp-protocol.yaml gives 0x03 as "unknown param/channel" (docs/protocol-l3.md §67's
    // table says the same), so a module that declares no such parameter answers it ITSELF — proof
    // of life. trunk §8 ALSO offers it as the error a backplane answers on a module's behalf, "e.g.
    // ERR_UNKNOWN_TARGET for a slot with no live module". The two readings are distinguishable
    // only by the request: an opcode that names no parameter and no channel has no "unknown
    // param/channel" reading available to it, so for those the trunk §8 one is the only one left.
    switch (kind) {
    case TxKind::Identify:
    case TxKind::ReadDesc:
    case TxKind::EventDrain:
        // IDENTIFY, READ_DESC and GET_EVENT name neither: the slot has no live module.
        return ModuleEvidence::Unreachable;
    case TxKind::SelectChannel:
        // SELECT_CHANNEL names a CHANNEL, which is the other half of 0x03's own "unknown
        // param/channel" definition, so a module that declares no such channel answers this itself
        // — proof of life, not absence. Nothing here validates the requested index against the
        // module's descriptor (select_channel() deliberately leaves that to the module), so the
        // ambiguity is real and Inconclusive is the honest answer: reporting the module
        // unreachable, and three such requests later OFFLINE, for correctly refusing a channel it
        // never declared is the false positive this arm prevents. The request's own failure still
        // reaches the application, at once, as LifecycleKind::ChannelSwitchRefused carrying the
        // code (on_select_channel_answer(), issue #1123).
        return ModuleEvidence::Inconclusive;
    case TxKind::ParamSet:
    case TxKind::ParamGet:
        // SET_PARAM/GET_PARAM name a parameter and a scope, and nothing here validates either
        // against the module's descriptor, so 0x03 may be this module declining a parameter it
        // never declared. Reporting that module unreachable — and, three such requests later,
        // OFFLINE — for answering every single request is the false positive this case exists to
        // prevent; the request itself still fails to the application through on_param_result
        // (spec FR-023/FR-024), which is where an application learns it asked for the wrong thing.
        return ModuleEvidence::Inconclusive;
    case TxKind::None:
    case TxKind::StatusPoll:
    case TxKind::SlotMap:
    case TxKind::Probe:
        // Not module-addressed at all (trunk §5/§8): their health is link::HealthTracker's own and
        // reaches this engine through on_notice(). complete_request() never routes them here —
        // node_index() is kNoNodeIndex for a backplane address — and they are listed rather than
        // defaulted so a new TxKind is a compiler warning instead of a silent classification.
        return ModuleEvidence::Inconclusive;
    }
    return ModuleEvidence::Inconclusive;
}

} // namespace core
} // namespace omgp
