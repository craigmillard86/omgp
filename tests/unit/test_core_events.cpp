// A module event reaches the application within a bounded time — spec 003 User Story 4
// (tasks.md T038, made to pass by T039). Driven against a real CoreEngine over the real
// link::Master and link::HealthTracker it owns, answered by MockL3Node (research.md R-08) on a
// FakeClock: no hand-built frames, no wall clock (CLAUDE.md rule 3).
// trunk §6: the superframe whose status polls collect event_pending and whose demand slots carry
// the drains; trunk §7's retry/timeout rules stay inside link::Master, which this file never
// reaches past (core/ sees no frame byte).
// protocol-l3 §3.1 (GET_EVENT 0x15 — `u8 event_type, u8 remaining_count, u8[] detail`), §3.3
// (the status block's `event_pending` count), §3.4 (v1 event types, and NONE as the answer to a
// GET_EVENT on an empty queue), §4.2 (an answer this host cannot read is ignored, never fatal —
// CLAUDE.md rule 7).
// Spec: spec.md US4 Acceptance Scenarios 1-3, FR-015 (drain across superframes), FR-016 (every
// drained event delivered, in the module's own order), FR-020 (events ahead of the other demand
// kinds), FR-021 (no callback from run_superframe()), FR-025 (K = 1 per node per superframe turn;
// remaining_count advisory), FR-026 (the per-node event-rate budget, the fault and its clear),
// SC-002 (the latency bound), SC-006 (a flooding node starves nobody); data-model.md §3
// (NodeRecord's event-rate fields), §6 (EventDrainItem), §7 (LifecycleKind::ModuleEvent /
// NodeEventFault / NodeEventFaultCleared), §8a (the pending-delivery rings); research.md R-07 and
// its 2026-09-21 correction; docs/OPEN-QUESTIONS.md 2026-09-06 "#110 F6" and 2026-11-23.
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT (CLAUDE.md rule 11).
//   * It is an oracle for the END-TO-END event path at message level: a status poll's own
//     event_pending count, the GET_EVENT it leads to, the decoded GetEventResp, the
//     LifecycleKind::ModuleEvent delivered by drain_callbacks(), and the FR-026 flood defence.
//     Every event here is detected by production code from a scripted status block — nothing is
//     pushed onto the event ring through a seam, which is what makes these cases FR-015's oracle
//     and not only the drain loop's (tests/unit/test_core_scheduler.cpp owns that half).
//   * The SC-002 bound asserted here is MEASURED IN SIMULATED TIME from the instant the events
//     are armed on the module, against the bound SC-002 itself names — that node's backplane's
//     status-poll period (two superframes, since trunk §6 alternates GET_STATUS with BP_SLOT_MAP)
//     plus two superframe periods. It is computed from TRUNK_T_poll_us in each case, never
//     written out as a number.
//   * It is NOT a rig-level oracle. The scenario runner, VirtualTransport and the virtual rig are
//     F4's and do not exist (sim/, cli/, transport/ are empty); MockL3Node is a message-level
//     double, not a rig substitute (R-08), and rig-level evidence for this behaviour is owed when
//     F4 lands.
//   * It is NOT an oracle for CHANNEL_SETTLED's meaning. protocol-l3 §3.4's `(channel, seq)`
//     detail layout is ruled (#110 F9) but absent from protocol/omgp-protocol.yaml, so this file
//     keeps detail OPAQUE: a CHANNEL_SETTLED event here is asserted only as a ModuleEvent whose
//     detail bytes arrive unchanged. No node here has a switch outstanding, so T036's later
//     special case cannot change these expectations — with one exception, the #1112 burst case,
//     whose switches are on OTHER nodes and are never settled (no CHANNEL_SETTLED is ever queued).
//   * It is NOT an oracle for an unallocated event code reaching the application:
//     l3::decode_get_event_resp refuses an event_type outside §3.4's own set, so such an answer
//     is IGNORED one layer below core/ (asserted directly, and recorded in
//     docs/OPEN-QUESTIONS.md 2026-11-23).
//   * The SC-002 cases below script a backlog of at most THREE events, all armed at ONE detection
//     phase, and that is a LIMIT on what they establish, not a calibration: K=1 paces a node at one
//     event per ~1900 us (measured 2026-11-23 with the FR-020 floor not engaged; with non-event
//     work pending a drain gets one demand phase in two), so inside SC-002's 8000 us bound a
//     backlog of four fits only if the event occurs right before its backplane's STATUS poll (best
//     phase), and only two events are guaranteed in the worst phase (detection can cost one poll
//     period, 4000 us; derived, not executed). No case sweeps the arm phase. Beyond it the
//     behaviour is the collision recorded in docs/OPEN-QUESTIONS.md 2026-11-23 and the RATIFIED
//     2026-11-26 SC-002 entry (as corrected the same day). No case here asserts a breach as
//     expected behaviour, with ONE stated exception: `#1112 gap 3, ruled (a): ...` pins the
//     superframe delay a burst of queued channel switches imposes on an event, which exceeds
//     SC-002's bound at N = 12 already. That delay is what the maintainer's 2026-12-22 ruling on
//     gap 3 (option (a), ratify the order as built) accepted; the case reports the simulated time
//     against the bound and asserts only the superframe count (docs/OPEN-QUESTIONS.md 2026-12-22,
//     #1112).
//   * FR-026's fault threshold (a run of kEventRunFaultThreshold "more" answers, ruled 2026-11-24)
//     and the fault's hold are core/core_types.hpp constants, read from there by every case
//     below and never restated as literals — the engine's own policy where FR-026 says only
//     "a configured budget" (retired; see docs/OPEN-QUESTIONS.md 2026-11-24, RATIFIED).
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_header.hpp"
#include "l3/l3_payload.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"
#include "required_records.hpp"
#include "trunk6_capacity.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::CoreStatus;
using omgp::core::DiscoveryState;
using omgp::core::kEventFaultHoldUs;
using omgp::core::kEventRunFaultThreshold;
using omgp::core::kLifecycleReserveSlots;
using omgp::core::kMaxEventDetailBytes;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp_test::ChannelStep;
using omgp_test::DescChunkStep;
using omgp_test::ErrorStep;
using omgp_test::EventStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::ParamStep;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

// The private state these cases read. CoreEngineTestSeam is forward-declared and friended by
// core_engine.hpp so a test can name it without a public setter existing; each test binary
// defines the accessors it needs. NOTHING here pushes onto a demand ring: this file's subject is
// the production path from a status block to a delivered event.
namespace omgp::core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    static size_t event_queued(CoreEngine& engine) {
        return engine.event_queue_.size();
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static uint32_t superframe(CoreEngine& engine) {
        return engine.superframe_;
    }
    // --- white-box access for the mutation-kill cases at the end of this file ------------------
    // These call the engine's own private steps directly. They add no behaviour: a friend
    // declaration emits no code (core_engine.hpp), and each accessor only forwards.
    static BackplaneRecord& backplane(CoreEngine& engine, uint8_t addr) {
        return engine.backplanes_[CoreEngine::backplane_index(addr)];
    }
    static void sweep(CoreEngine& engine, uint8_t addr) {
        engine.sweep_one_module_for_events(backplane(engine, addr), addr);
    }
    static void queue_drain(CoreEngine& engine, uint8_t node_id) {
        engine.queue_event_drain(node(engine, node_id), node_id);
    }
    static uint8_t queued_at(CoreEngine& engine, size_t i) {
        return engine.event_queue_.at(i).node_id;
    }
    static uint8_t queue_head(CoreEngine& engine) {
        return engine.event_queue_.at(0).node_id;
    }
    // The FR-020 floor's own private steps and state (issue_demand()'s deferral), driven directly.
    static bool issue_demand(CoreEngine& engine, uint64_t now_us) {
        return engine.issue_demand(now_us);
    }
    static bool non_event_pending(CoreEngine& engine) {
        return engine.non_event_demand_pending(0); // read by VersionMismatch only
    }
    static bool floor_defers(CoreEngine& engine) {
        return engine.event_floor_defers(0); // as above
    }
    static void set_floor_anchor(CoreEngine& engine, uint32_t issued_in, uint32_t now_in) {
        engine.event_issued_superframe_ = issued_in;
        engine.superframe_ = now_in;
    }
    static void push_desc(CoreEngine& engine, uint8_t node_id) {
        omgp::core::DescChunkItem item{};
        item.node_id = node_id;
        (void)engine.desc_queue_.push(item);
    }
    static void push_param(CoreEngine& engine, uint8_t node_id) {
        omgp::core::ParamOpItem item{};
        item.node_id = node_id;
        (void)engine.param_queue_.push(item);
    }
    static void hold_desc(CoreEngine& engine, bool held) {
        engine.desc_held_ = held;
    }
    static void drain_events(CoreEngine& engine, uint64_t now_us) {
        (void)engine.drain_events(now_us);
    }
    static void note_drained(CoreEngine& engine, uint8_t node_id, uint64_t now_us, bool more) {
        engine.note_event_drained(node(engine, node_id), node_id, now_us, more);
    }
    static void roll(CoreEngine& engine, uint8_t node_id, uint64_t now_us) {
        engine.release_event_fault_after_hold(node(engine, node_id), node_id, now_us);
    }
    static void tick(CoreEngine& engine, uint64_t now_us) {
        engine.tick_event_fault_holds(now_us);
    }
    // #1347: the one step a (re)discovery ends in, for the bare-engine flap cases.
    static void discover(CoreEngine& engine, uint8_t node_id) {
        engine.mark_discovered(node(engine, node_id), node_id, engine.descriptors_[0]);
    }
    static void set_tx(CoreEngine& engine, uint8_t addr, uint8_t node_id) {
        engine.tx_addr_ = addr;
        engine.tx_node_ = node_id;
    }
    static void on_status(CoreEngine& engine, const link::MasterEvent& ev, uint64_t now_us) {
        engine.on_status_block(ev, now_us);
    }
    static void on_event_drain(CoreEngine& engine, const link::MasterEvent& ev, uint64_t now_us) {
        engine.on_event_drain(ev, now_us);
    }
    static void on_select_channel_answer(CoreEngine& engine, const link::MasterEvent& ev) {
        engine.on_select_channel_answer(ev);
    }
    // Lets the one outstanding transaction conclude at the link layer, its outcome discarded, and
    // opens the demand phase's budget again: what a later superframe would find.
    static bool wire_busy_after_poll(CoreEngine& engine, uint64_t now_us) {
        (void)engine.master_.poll(now_us);
        engine.demand_issued_ = false;
        return engine.master_.busy();
    }
    static void tick_switch_timeouts(CoreEngine& engine, uint64_t now_us) {
        engine.tick_switch_timeouts(now_us);
    }
    // What is left of this superframe for a second or later demand item (FR-005).
    static void spend_budget(CoreEngine& engine, uint64_t left_us) {
        engine.demand_issued_ = true;
        engine.budget_.remaining_us = left_us;
    }
    static void forget_switch(CoreEngine& engine, uint8_t node_id) {
        engine.forget_queued_switch(node_id);
    }
    static size_t switches_queued(CoreEngine& engine) {
        return engine.channel_queue_.size();
    }
    static uint8_t switch_head(CoreEngine& engine) {
        return engine.channel_queue_.at(0).node_id;
    }
    static void empty_event_ring(CoreEngine& engine) {
        omgp::core::EventDrainItem item{};
        while (engine.event_queue_.pop(item)) {
        }
    }
    static uint8_t switch_at(CoreEngine& engine, size_t i) {
        return engine.channel_queue_.at(i).node_id;
    }
    // #1352: how long the next turn of a module unreachable on its own account has been waited for.
    static uint8_t& turn_wait(CoreEngine& engine) {
        return engine.turn_wait_;
    }
    // Backplane `addr` enrolled, then SUSPECT (trunk §7), with R-03's cascade over its modules.
    // `other` is enrolled and up: with every backplane down the tracker declares a bus fault.
    static void bridge_down(CoreEngine& engine, uint8_t addr, uint8_t other) {
        engine.health_.on_result(other, true, 0);
        engine.health_.on_result(addr, true, 0);
        for (int i = 0; i < 3; ++i) {
            engine.health_.on_result(addr, false, 0);
        }
    }
    static void bridge_up(CoreEngine& engine, uint8_t addr) {
        engine.health_.on_result(addr, true, 0);
    }
    static bool enqueue(CoreEngine& engine, const LifecycleEvent& ev) {
        return engine.enqueue_lifecycle(ev);
    }
    static size_t arena_next(CoreEngine& engine) {
        return engine.event_detail_next_;
    }
    static void set_arena_next(CoreEngine& engine, size_t row) {
        engine.event_detail_next_ = row;
    }
    static uint8_t arena_byte(CoreEngine& engine, size_t row, size_t i) {
        return engine.event_detail_[row][i];
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// SC-002's bound, computed rather than written down (CLAUDE.md rule 4): "that module's
// backplane's status-poll period plus two superframe periods". A healthy enrolled backplane is
// poll_due() every superframe (link/health.cpp) and trunk §6 alternates GET_STATUS with
// BP_SLOT_MAP, so its STATUS-poll period is two superframes; a superframe is TRUNK_T_poll_us
// (spec FR-001). Hence four periods. A plan that is spent early opens the next superframe early
// (core_engine.hpp's own note), so this is an upper bound on simulated time, which is exactly
// what SC-002 asserts.
//
// RE-DERIVED for #1127 (trunk §6 two-regime rule, ruled 2026-12-20) from SC-002's OWN formula
// above — "status-poll period + two superframe periods" — not relaxed and NOT trunk §6's amended
// latency sentence. Above P a backplane is polled once every ⌈N / P⌉ superframes, not every
// superframe, and GET_STATUS is every second of ITS polls (§6 step 1's alternation, per backplane
// since #1127), so its STATUS-poll period is 2 x ⌈N / P⌉ superframes; the two superframes for the
// drain are unchanged. At N <= P the window is one superframe and this is the four periods above,
// identically — every existing caller passes no N and gets exactly the bound it asserted before.
// P is tests/support/trunk6_capacity.hpp's oracle, never read back from core/.
//
// WHERE THIS SITS AGAINST THE DOCUMENT, labelled per CLAUDE.md rule 11. `docs/trunk-link-layer.md`
// §6 (amended 2026-12-22, #1360) states the latency as (module-poll period) + (⌈N / P⌉ + 1) x
// T_poll, i.e. 2 x T_poll of trunk time at N <= P and (⌈N / P⌉ + 1) above P. This oracle is
// (2⌈N / P⌉ + 2) x T_poll — exactly TWICE that figure at every N, and twice it on `main` too,
// where the pre-existing 4 x T_poll was already double §6's 2 x T_poll. The factor is §6 step 1's
// alternation, which the latency sentence omits: a status poll is "GET_STATUS or BP_SLOT_MAP
// alternating", so the status-poll period SC-002 names is two poll periods, not one. The
// divergence is the document's, is pre-existing at N <= P, and is recorded with the amendment it
// needs in docs/OPEN-QUESTIONS.md (2026-12-26, #1127, "§6's staleness bound names status, which
// alternation refreshes at half the poll rate"); raised as a BLOCKING finding by the red-team pass
// at 6e2cbab, whose reading of the ARITHMETIC is correct. The tighter figure is not asserted here
// because the engine does not meet it and no agent may amend §6 (OPERATING-POLICY §2).
uint64_t sc002_bound_us(size_t enrolled = 1u) {
    const size_t p = omgp_test::trunk6_capacity(omgp::TRUNK_bit_rate).p;
    const uint64_t window = omgp_test::ceil_div(enrolled, p);
    return (2u * window + 2u) * static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
}

// --- the transcript (T023), stamped with the simulated instant each request went out ----------

struct Line {
    TranscriptEntry entry;
    uint64_t at_us;
};

struct Transcript {
    std::vector<Line> lines;
    const uint64_t* now = nullptr; // the rig's own simulated clock; set at construction

    static void record(void* ctx, const TranscriptEntry& e) {
        Transcript* self = static_cast<Transcript*>(ctx);
        self->lines.push_back(Line{e, self->now == nullptr ? 0u : *self->now});
    }
    size_t count(uint8_t opcode) const {
        size_t n = 0;
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode) {
                ++n;
            }
        }
        return n;
    }
    size_t count_for(uint8_t opcode, uint8_t node_id) const {
        size_t n = 0;
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id) {
                ++n;
            }
        }
        return n;
    }
    // The superframes in which `opcode` was issued to `node_id`, in order.
    std::vector<uint32_t> superframes_for(uint8_t opcode, uint8_t node_id) const {
        std::vector<uint32_t> out;
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id) {
                out.push_back(l.entry.superframe);
            }
        }
        return out;
    }
    size_t count_between(uint8_t opcode, uint8_t node_id, uint64_t from_us, uint64_t to_us) const {
        size_t n = 0;
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id && l.at_us >= from_us &&
                l.at_us <= to_us) {
                ++n;
            }
        }
        return n;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().entry.superframe;
    }
};

// --- deliveries (data-model.md §8a: only drain_callbacks() ever calls back) --------------------

// A delivered LifecycleEvent, the simulated instant it was delivered at, and a COPY of its detail
// bytes taken at that instant. The copy is a fixed array, not a container, so a delivery costs no
// allocation and the rule-5 case below can run inside HEAP_FREE_SCOPE.
struct Delivery {
    LifecycleEvent ev{};
    uint64_t at_us = 0;
    uint8_t detail[kMaxEventDetailBytes] = {};
    uint8_t detail_len = 0;
};

struct Recorder {
    std::vector<Delivery> deliveries;
    std::vector<ParamRequestId> result_ids;
    const uint64_t* now = nullptr;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        Recorder* self = static_cast<Recorder*>(ctx);
        Delivery d{};
        d.ev = ev;
        d.at_us = self->now == nullptr ? 0u : *self->now;
        if (ev.module_event_detail != nullptr) {
            d.detail_len = ev.module_event_detail_len;
            for (uint8_t i = 0; i < d.detail_len; ++i) {
                d.detail[i] = ev.module_event_detail[i];
            }
        }
        self->deliveries.push_back(d);
    }
    static void on_param_result(void* ctx, ParamRequestId id, ParamResult) {
        static_cast<Recorder*>(ctx)->result_ids.push_back(id);
    }
    size_t count(LifecycleKind kind) const {
        size_t n = 0;
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == kind) {
                ++n;
            }
        }
        return n;
    }
    size_t count_for(LifecycleKind kind, uint8_t node_id) const {
        size_t n = 0;
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == kind && d.ev.node_id == node_id) {
                ++n;
            }
        }
        return n;
    }
    std::vector<Delivery> events_of(uint8_t node_id) const {
        std::vector<Delivery> out;
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == LifecycleKind::ModuleEvent && d.ev.node_id == node_id) {
                out.push_back(d);
            }
        }
        return out;
    }
    // BY VALUE, deliberately: a pointer into `deliveries` dangles the moment a later step
    // delivers something and the vector grows, and every case that reads a delivery goes on
    // running the rig afterwards (ASan caught exactly that while this file was being written).
    Delivery first(LifecycleKind kind) const {
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == kind) {
                return d;
            }
        }
        FAIL("no delivery of the requested kind");
        return Delivery{};
    }
};

// --- scripted events --------------------------------------------------------------------------

// One scripted module event: protocol-l3 §3.1's three fields, with the detail bytes owned by the
// test (MockL3Node::set_script copies them into its own queue).
struct ScriptedEvent {
    uint8_t event_type = omgp::EVT_FAULT_RAISED;
    uint8_t remaining_count = 0;
    std::vector<uint8_t> detail;
};

ScriptedEvent event_of(uint8_t type, uint8_t remaining, std::vector<uint8_t> detail) {
    ScriptedEvent e;
    e.event_type = type;
    e.remaining_count = remaining;
    e.detail = std::move(detail);
    return e;
}

// --- descriptors ------------------------------------------------------------------------------

struct Descriptor {
    std::vector<uint8_t> bytes;
    uint16_t crc = 0;
};

Descriptor make_descriptor(uint16_t settle_ms = 0u) {
    uint8_t buf[omgp::LIMIT_max_descriptor_bytes];
    omgp::l3::DescriptorWriter writer(buf, sizeof buf);
    REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{omgp::MODULE_TYPE_CODES[0]}) ==
            omgp::l3::Status::Ok);
    const char* name = "events-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x4321, 2, 3}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_switching(omgp::l3::SwitchingRec{0x00, settle_ms}) == omgp::l3::Status::Ok);
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

// --- the rig ----------------------------------------------------------------------------------

// ONE MODULE PER BACKPLANE, deliberately. MockL3Node scripts one event queue per TRUNK address
// (contracts/mock-l3-node.md), and a module is addressed through its backplane's own address — so
// two modules behind one backplane would share one scripted event queue and no case could say
// which of them an event came from. Every rig below gives each module a backplane of its own,
// which is also what makes the SC-006 flood case a statement about two nodes rather than one.
class Rig {
  public:
    // `settle_ms` is every module's declared switching time (FR-012).
    explicit Rig(uint16_t settle_ms = 0u) : node_(clock_), descriptor_(make_descriptor(settle_ms)) {
        transcript_.now = &now_us_;
        recorder_.now = &now_us_;
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(node_, clock_, omgp::ADDR_host, callbacks_);
        Bk::set_transcript(*engine_, &Transcript::record, &transcript_);
        for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
            absent_[addr] = L3Step::of(SilenceStep{});
            node_.set_script(addr, &absent_[addr], 1);
        }
    }

    // A backplane with one occupied slot whose module answers IDENTIFY, READ_DESC and parameter
    // operations, reporting `pending` events in its status block and holding `events` on its
    // queue. `pending` and `events` are independent on purpose: FR-015's trigger is the COUNT,
    // and a count that over-reports what the module actually holds is exactly the EVT_NONE case.
    void install(uint8_t addr, uint8_t pending, const std::vector<ScriptedEvent>& events) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(pending)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(ParamStep{true, 2048, 0}));
        for (const ScriptedEvent& e : events) {
            omgp::l3::GetEventResp resp{};
            resp.event_type = e.event_type;
            resp.remaining_count = e.remaining_count;
            resp.detail.data = e.detail.empty() ? nullptr : e.detail.data();
            resp.detail.len = static_cast<uint8_t>(e.detail.size());
            steps.push_back(L3Step::of(EventStep{resp}));
        }
        node_.set_script(addr, steps.data(), steps.size());
    }

    // The ONE exception to the one-module-per-backplane rule above, and only because nothing
    // about it is scripted per module: `slots` occupied slots behind `addr`, every one of them
    // answering IDENTIFY and READ_DESC from the same script, reporting `pending` in every status
    // block and holding NO event at all — so every GET_EVENT the count provokes answers EVT_NONE
    // (protocol-l3 §3.4) whichever module it was addressed to. That is exactly what the sibling
    // fan-out case needs: it asserts about DISCOVERY traffic, never about whose event an event
    // was. No ParamStep: nothing here sets a parameter.
    // `events` (#1431) are answered in order, whichever of these modules is asked.
    void install_populated(uint8_t addr, uint8_t slots, uint8_t pending,
                           const std::vector<ScriptedEvent>& events = {}) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        const uint32_t occupied = (1u << slots) - 1u;
        steps.push_back(L3Step::of(SlotMapStep{slots, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status(pending)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(ChannelStep{false, 0u, 0u})); // accepted, never settled
        for (const ScriptedEvent& ev : events) {
            omgp::l3::GetEventResp resp{};
            resp.event_type = ev.event_type;
            resp.remaining_count = ev.remaining_count;
            resp.detail.data = ev.detail.empty() ? nullptr : ev.detail.data();
            resp.detail.len = static_cast<uint8_t>(ev.detail.size());
            steps.push_back(L3Step::of(EventStep{resp}));
        }
        node_.set_script(addr, steps.data(), steps.size());
    }

    // Brings `addr`'s single module all the way to Discovered with nothing to report, so that
    // every case can arm its events at a known instant on a settled rig.
    uint8_t bring_up(uint8_t addr) {
        install(addr, 0, {});
        const size_t before = discovered_ids().size();
        run_until_discovered(before + 1u, 200u);
        const std::vector<uint8_t> ids = discovered_ids();
        REQUIRE(ids.size() == before + 1u);
        for (const uint8_t id : ids) {
            if (Bk::node(*engine_, id).backplane_addr == addr) {
                return id;
            }
        }
        FAIL("no discovered module behind backplane " << static_cast<unsigned>(addr));
        return 0;
    }

    // Re-installs `addr`'s script with events queued and its status block reporting `pending`.
    // Called on a settled rig (no transaction mid-flight), which is why it cannot disturb one.
    void arm(uint8_t addr, uint8_t pending, const std::vector<ScriptedEvent>& events) {
        install(addr, pending, events);
    }

    // `slots` occupied slots behind `addr`, every one answering IDENTIFY, READ_DESC and
    // SELECT_CHANNEL from the same script and reporting NO events — the burst side of the #1112
    // measurement. The SELECT_CHANNEL is ACCEPTED and never settled (protocol-l3 §3.2's acceptance
    // with no completion), so no CHANNEL_SETTLED is ever queued and nothing behind these backplanes
    // competes with the measured event for a GET_EVENT. A per-backplane script serves every slot,
    // which is fine here for the same reason install_populated() gives: nothing is attributed by
    // event to these modules. A nonzero `refuse_code` REFUSES every SELECT_CHANNEL with that
    // protocol-l3 §3.1 ERROR instead (#1431); ERR_BUSY is trunk §8's bridged refusal.
    void install_switchable(uint8_t addr, uint8_t slots, uint8_t refuse_code = 0u) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        const uint32_t occupied = slots >= 32u ? 0xFFFFFFFFu : (1u << slots) - 1u;
        steps.push_back(L3Step::of(SlotMapStep{slots, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0u)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(ChannelStep{false, 0u, refuse_code}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // One module that accepts every switch and settles it `delay_us` later. The standing pending
    // count is what makes the host ask for the CHANNEL_SETTLED.
    void install_settling(uint8_t addr, uint64_t delay_us) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(1u)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(ChannelStep{true, delay_us, 0u}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // A backplane with one occupied slot whose module NEVER answers IDENTIFY (the slot map and the
    // status block are scripted, nothing else), so it stays Identifying for ever and non-event
    // demand work stays pending for ever — the shape that keeps the FR-020 floor engaged.
    void install_stuck(uint8_t addr) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0u)}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // #1347: `addr` goes on answering its status polls, but its slot map now shows no occupied slot
    // among `slot_count` — 1 is the slot reported EMPTY, 0 is a slot_count SHRUNK past it. The two
    // are reconcile_slot_map()'s two separate release paths.
    void install_vacant(uint8_t addr, uint8_t slot_count) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, 0u, 0u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0u)}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // The node id currently assigned behind `addr` (one module per backplane), or 0 for none.
    uint8_t id_behind(uint8_t addr) const {
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            const omgp::core::NodeRecord& n = Bk::node(*engine_, static_cast<uint8_t>(id));
            if (n.in_use && n.backplane_addr == addr) {
                return static_cast<uint8_t>(id);
            }
        }
        return 0;
    }

    void step() {
        now_us_ += byte_us();
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
        if (drain_each_step_) {
            engine_->drain_callbacks();
        }
    }

    // Engine-only step: no callback drain and no transcript, for the rule-5 case — the test's own
    // instruments must not be charged to core/ by the counting heap guard.
    void step_bare() {
        now_us_ += byte_us();
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
    }

    void set_drain_each_step(bool on) {
        drain_each_step_ = on;
    }
    void detach_transcript() {
        Bk::set_transcript(*engine_, nullptr, nullptr);
    }

    // Drives until `done()` holds, failing at a stall rather than after a flat budget — the idiom
    // tests/unit/test_core_scheduler.cpp's run_until() uses, for the same reason.
    template <typename Done> void run_until(Done done, uint32_t horizon) {
        uint32_t last = transcript_.last_superframe();
        const uint32_t limit = last + horizon;
        uint64_t idle = 0;
        for (;;) {
            step();
            if (done()) {
                return;
            }
            const uint32_t sf = transcript_.last_superframe();
            if (sf != last) {
                last = sf;
                idle = 0;
            } else if (++idle >= kStallSteps) {
                FAIL("the engine opened no superframe after " << last << " within " << kStallSteps
                                                              << " steps");
            }
            if (sf > limit) {
                FAIL("superframe " << limit << " passed before the condition held");
            }
        }
    }

    // As run_until(), for `n` modules Discovered. Counted only after a step that delivered
    // something: a module becomes Discovered in the step that reports it (step() drains), and
    // counting 112 ids after every byte cost more than the run itself.
    void run_until_discovered(size_t n, uint32_t horizon) {
        size_t seen = SIZE_MAX;
        run_until(
            [&] {
                if (drain_each_step_ && recorder_.deliveries.size() == seen) {
                    return false;
                }
                seen = recorder_.deliveries.size();
                return discovered_ids().size() == n;
            },
            horizon);
    }

    // The script `addr` already has, from its first step again: a full event queue.
    void reload(uint8_t addr) {
        node_.set_script(addr, scripts_[addr].data(), scripts_[addr].size());
    }

    void run_superframes(uint32_t n) {
        const uint32_t target = transcript_.last_superframe() + n;
        run_until([&] { return transcript_.last_superframe() >= target; }, n + 2u);
    }

    // Runs for `span_us` of simulated time, whatever the engine does in it — the idiom the
    // FR-026 cases need, where what is being waited for is a WINDOW elapsing and not a
    // transaction happening.
    void run_for(uint64_t span_us) {
        const uint64_t until = now_us_ + span_us;
        while (now_us_ < until) {
            step();
        }
    }

    std::vector<uint8_t> discovered_ids() const {
        std::vector<uint8_t> ids;
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            if (engine_->discovery_state(static_cast<uint8_t>(id)) == DiscoveryState::Discovered) {
                ids.push_back(static_cast<uint8_t>(id));
            }
        }
        return ids;
    }

    CoreEngine& engine() {
        return *engine_;
    }
    Transcript& transcript() {
        return transcript_;
    }
    Recorder& recorder() {
        return recorder_;
    }
    MockL3Node& node() {
        return node_;
    }
    uint64_t now_us() const {
        return now_us_;
    }

  private:
    static constexpr uint64_t kStallSteps = 1200;

    static omgp::l3::StatusBlock ready_status(uint8_t event_pending) {
        omgp::l3::StatusBlock b{};
        b.state = omgp::STATE_READY;
        b.active_channel = 0;
        b.bypass = 0;
        b.fault_code = 0;
        b.uptime_s = 1;
        b.event_pending = event_pending;
        return b;
    }

    static omgp::l3::IdentifyResp identify_for(const Descriptor& d) {
        omgp::l3::IdentifyResp r{};
        r.major = 1;
        r.minor = 0;
        r.module_type = omgp::MODULE_TYPE_CODES[0];
        r.desc_len = static_cast<uint16_t>(d.bytes.size());
        r.desc_crc = d.crc;
        return r;
    }

    FakeClock clock_;
    MockL3Node node_;
    Descriptor descriptor_;
    Transcript transcript_;
    Recorder recorder_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
    std::vector<L3Step> scripts_[omgp::link::kAddrCount];
    L3Step absent_[omgp::link::kAddrCount];
    uint64_t now_us_ = 0;
    bool drain_each_step_ = true;
};

// A detail tail of the longest length protocol-l3 §3.1 can carry, with distinguishable bytes.
std::vector<uint8_t> max_detail() {
    std::vector<uint8_t> d(kMaxEventDetailBytes, 0);
    for (size_t i = 0; i < d.size(); ++i) {
        d[i] = static_cast<uint8_t>(0x40u + (i % 0x30u));
    }
    return d;
}

// The status block the ERROR-answer case scripts: READY, two events pending (protocol-l3 §3.3).
omgp::l3::StatusBlock error_case_status() {
    omgp::l3::StatusBlock b{};
    b.state = omgp::STATE_READY;
    b.active_channel = 0;
    b.bypass = 0;
    b.fault_code = 0;
    b.uptime_s = 1;
    b.event_pending = 2;
    return b;
}

// A flood: as many events as one MockL3Node address can hold, every one of them claiming 255
// more still pending — the shape issue #159 names: every answer is a "more" answer, so a node
// re-armed with it faults on its kEventRunFaultThreshold-th drain (FR-026).
std::vector<ScriptedEvent> flood_script(bool big_detail) {
    std::vector<ScriptedEvent> flood;
    for (size_t i = 0; i < MockL3Node::kEventQueueCapacity; ++i) {
        std::vector<uint8_t> detail{static_cast<uint8_t>(i)};
        if (big_detail) {
            detail = max_detail();
        }
        flood.push_back(event_of(omgp::EVT_FAULT_RAISED, 0xFFu, detail));
    }
    return flood;
}

// Drives a FRESH rig whose one backplane has `slots` occupied slots and reports `pending` events
// in every status block, and answers how many of those modules reached Discovered within
// `horizon` superframes (plus, out-parameter, how many GET_EVENTs the run issued in total). Every
// event queue behind that backplane is empty, so the count is the ONLY thing that differs between
// the two arms of the case that uses this.
size_t discovered_behind(uint8_t pending, uint8_t slots, uint32_t horizon, size_t& get_events) {
    Rig rig;
    rig.install_populated(omgp::ADDR_backplane_min, slots, pending);
    rig.run_superframes(horizon);
    get_events = rig.transcript().count(omgp::OP_GET_EVENT);
    return rig.discovered_ids().size();
}

// The same measurement with `bps` populated backplanes instead of one, the first `liars` of them
// reporting `pending` in every status block and the rest reporting none. US1 AS3's subject is
// "any other slot OR BACKPLANE", so the one-backplane form above cannot be the whole oracle: a
// per-poll bound on the sweep is still B sweeps per poll period at B reporting backplanes.
size_t discovered_behind_many(uint8_t bps, uint8_t liars, uint8_t slots_each, uint8_t pending,
                              uint32_t horizon, size_t& get_events) {
    Rig rig;
    for (uint8_t i = 0; i < bps; ++i) {
        rig.install_populated(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), slots_each,
                              i < liars ? pending : 0u);
    }
    rig.run_superframes(horizon);
    get_events = rig.transcript().count(omgp::OP_GET_EVENT);
    return rig.discovered_ids().size();
}

// FR-020 floor (docs/OPEN-QUESTIONS.md 2026-11-24, ratified): `flooders` backplanes each holding
// one module that answers every GET_EVENT with another real event ("255 more"), re-armed so the
// backlog never ends, beside a QUIET backplane of `slots` modules still to be discovered. Answers
// how many of the quiet backplane's modules reached Discovered within `horizon` superframes, plus
// (out-parameters) the GET_EVENTs issued and the superframes in which one was issued. Every one of
// those drains is a drain of an event the host was TOLD about, so none is an attribution probe.
size_t discovered_beside_flood(uint8_t flooders, uint8_t slots, uint32_t horizon,
                               size_t& get_events) {
    Rig rig;
    const uint8_t quiet_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 14u);
    rig.install_populated(quiet_bp, slots, 0u); // no count at all
    const std::vector<ScriptedEvent> flood = flood_script(false);
    for (uint8_t i = 0; i < flooders; ++i) {
        rig.install(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 0xFFu, flood);
    }
    for (uint32_t sf = 0; sf < horizon; sf += 8u) {
        rig.run_superframes(8u);
        for (uint8_t i = 0; i < flooders; ++i) { // MockL3Node holds only kEventQueueCapacity
            rig.arm(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 0xFFu, flood);
        }
    }
    get_events = rig.transcript().count(omgp::OP_GET_EVENT);
    size_t found = 0;
    for (const uint8_t id : rig.discovered_ids()) {
        if (Bk::node(rig.engine(), id).backplane_addr == quiet_bp) {
            ++found;
        }
    }
    return found;
}

// #1112 / gap 3 (docs/OPEN-QUESTIONS.md 2026-12-20 "T034-T036", ruled option (a) 2026-12-22): what
// a burst of queued channel switches costs one module's event. Read off the transcript only.
struct BurstDelay {
    // The superframe of the event backplane's first STATUS poll after the arm.
    uint32_t poll_sf = 0;
    // The superframe of that node's first GET_EVENT.
    uint32_t drain_sf = 0;
    // SELECT_CHANNELs on the wire between the arm and the drain.
    size_t switches_before = 0;
    // SELECT_CHANNELs on the wire from the arm until the event is delivered.
    size_t switches_total = 0;
    // The superframe that carried the burst's last SELECT_CHANNEL.
    uint32_t last_switch_sf = 0;
    // Simulated time from the arm to the event's delivery by drain_callbacks().
    uint64_t armed_to_delivery_us = 0;
};

// One module (behind its own backplane, so its event is attributable — the Rig comment's reason)
// with ONE event armed, beside `others` Discovered modules that each have a channel switch queued
// at the SAME instant the event is armed. `others` are spread over further backplanes at
// LIMIT_max_slots_per_backplane each. Nothing else is pending: every module is Discovered, no
// parameter operation is queued, so the FR-020 floor (which arbitrates only against non-event
// work) is not what is measured.
BurstDelay event_behind_switches(uint8_t others) {
    Rig rig;
    const uint8_t event_bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(event_bp);
    uint8_t left = others;
    uint8_t addr = static_cast<uint8_t>(event_bp + 1u);
    while (left > 0u) {
        REQUIRE(addr <= omgp::ADDR_backplane_max);
        const uint8_t slots = left < omgp::LIMIT_max_slots_per_backplane
                                  ? left
                                  : static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
        rig.install_switchable(addr, slots);
        left = static_cast<uint8_t>(left - slots);
        ++addr;
    }
    rig.run_until([&] { return rig.discovered_ids().size() == others + 1u; }, 6000u);

    size_t queued = 0;
    for (const uint8_t id : rig.discovered_ids()) {
        if (id == node) {
            continue; // the event's own node has no switch: the burst is the OTHER nodes'
        }
        REQUIRE(rig.engine().select_channel(id, 0u) == CoreStatus::Ok);
        ++queued;
    }
    REQUIRE(queued == others);
    const size_t mark = rig.transcript().lines.size();
    const uint64_t armed_us = rig.now_us();
    rig.arm(event_bp, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0u, {0xE1u})});
    rig.run_until([&] { return rig.recorder().events_of(node).size() == 1u; },
                  static_cast<uint32_t>(others) + 64u);

    BurstDelay out;
    out.armed_to_delivery_us = rig.recorder().events_of(node).front().at_us - armed_us;
    const std::vector<Line>& lines = rig.transcript().lines;
    size_t poll = lines.size();
    size_t drain = lines.size();
    for (size_t i = mark; i < lines.size(); ++i) {
        const TranscriptEntry& e = lines[i].entry;
        if (poll == lines.size() && e.opcode == omgp::OP_GET_STATUS && e.dst == event_bp) {
            poll = i;
        }
        if (drain == lines.size() && e.opcode == omgp::OP_GET_EVENT && e.node_id == node) {
            drain = i;
        }
        if (e.opcode == omgp::OP_SELECT_CHANNEL) {
            ++out.switches_total;
            out.last_switch_sf = e.superframe;
            if (drain == lines.size()) {
                ++out.switches_before;
            }
        }
    }
    REQUIRE(poll < lines.size());
    REQUIRE(drain < lines.size());
    REQUIRE(poll < drain); // the drain was provoked by a poll issued AFTER the arm
    out.poll_sf = lines[poll].entry.superframe;
    out.drain_sf = lines[drain].entry.superframe;
    return out;
}

} // namespace

TEST_CASE("AS1/FR-015/SC-002: a nonzero event_pending drains fully within the SC-002 bound "
          "[events][us4]") {
    // US4 AS1: "every queued event is drained and delivered to the application within (that
    // node's backplane's poll period) + (at most two superframe periods)". The whole path is
    // production code: the engine learns of the events from the scripted status block alone.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    rig.arm(bp, 3,
            {event_of(omgp::EVT_FAULT_RAISED, 2, {0xA1}),
             event_of(omgp::EVT_FAULT_CLEARED, 1, {0xB2, 0xB3}),
             event_of(omgp::EVT_CHANNEL_SETTLED, 0, {0x01, 0x07})});
    const uint64_t armed_us = rig.now_us();
    rig.run_until([&] { return rig.recorder().events_of(node).size() == 3u; }, 40u);

    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == 3u);
    const uint64_t bound = sc002_bound_us();
    for (size_t i = 0; i < events.size(); ++i) {
        INFO("event " << i << " delivered at " << events[i].at_us << ", armed at " << armed_us
                      << ", bound " << bound);
        CHECK(events[i].at_us - armed_us <= bound);
    }
    // FR-025 is not defeated by the bound: the three drains fall in three DIFFERENT superframe
    // turns, which is what makes the latency above a statement about a K=1 drain and not about a
    // repeat-until-empty loop that happened to meet the deadline.
    const std::vector<uint32_t> turns = rig.transcript().superframes_for(omgp::OP_GET_EVENT, node);
    REQUIRE(turns.size() >= 3u);
    CHECK(turns[0] < turns[1]);
    CHECK(turns[1] < turns[2]);
    // No flood: three events are far short of kEventRunFaultThreshold, so nothing is reported
    // faulted.
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), node).event_faulted);
}

TEST_CASE("#1127 FR-015/SC-002: an event behind a ROTATED backplane is still reported, within "
          "SC-002's own bound [events][us4][rotation]") {
    // Six backplanes, one module each — above P, so each backplane is status-polled once every
    // ⌈6 / P⌉ superframes (trunk §6 round-robin) and GET_STATUS reaches it on every second of
    // those. The event is armed at EVERY phase of that cycle in turn (2 x ⌈N / P⌉ arming offsets),
    // so the bound is tested against the worst phase and not only a lucky one.
    const size_t p = omgp_test::trunk6_capacity(omgp::TRUNK_bit_rate).p;
    constexpr uint8_t kBackplanes = 6;
    REQUIRE(kBackplanes > p);
    const size_t window = omgp_test::ceil_div(kBackplanes, p);
    Rig rig;
    uint8_t node = 0;
    for (uint8_t i = 0; i < kBackplanes; ++i) {
        node = rig.bring_up(static_cast<uint8_t>(omgp::ADDR_backplane_min + i));
    }
    const uint8_t bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + kBackplanes - 1u);
    const uint64_t bound = sc002_bound_us(kBackplanes);
    for (uint32_t offset = 0; offset < 2u * window; ++offset) {
        rig.arm(bp, 0, {});
        rig.run_superframes(2u * static_cast<uint32_t>(window) + offset);
        const size_t before = rig.recorder().events_of(node).size();
        rig.arm(bp, 1, {event_of(omgp::EVT_FAULT_RAISED, 0, {static_cast<uint8_t>(offset)})});
        const uint64_t armed_us = rig.now_us();
        rig.run_until([&] { return rig.recorder().events_of(node).size() == before + 1u; }, 40u);
        const std::vector<Delivery> events = rig.recorder().events_of(node);
        REQUIRE(events.size() == before + 1u);
        INFO("offset " << offset << ": delivered at " << events.back().at_us << ", armed at "
                       << armed_us << ", bound " << bound);
        CHECK(events.back().at_us - armed_us <= bound);
    }
}

TEST_CASE("AS2/FR-016: several queued events arrive in the order the module queued them "
          "[events][us4]") {
    // US4 AS2. The scripted queue order IS the module's order (MockL3Node drains its queue
    // head-first), so the assertion is a straight sequence comparison — type, remaining_count and
    // detail each delivered verbatim (FR-016).
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    const std::vector<ScriptedEvent> scripted = {
        event_of(omgp::EVT_FAULT_RAISED, 3, {0x11}),
        event_of(omgp::EVT_CHANNEL_SETTLED, 2, {0x02, 0x09}),
        event_of(omgp::EVT_FAULT_CLEARED, 1, {0x33, 0x34, 0x35}),
        event_of(omgp::EVT_FAULT_RAISED, 0, {})};
    rig.arm(bp, static_cast<uint8_t>(scripted.size()), scripted);
    rig.run_until([&] { return rig.recorder().events_of(node).size() == scripted.size(); }, 40u);

    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == scripted.size());
    for (size_t i = 0; i < scripted.size(); ++i) {
        INFO("delivery " << i);
        CHECK(events[i].ev.module_event_type == scripted[i].event_type);
        CHECK(events[i].ev.module_event_remaining == scripted[i].remaining_count);
        REQUIRE(events[i].detail_len == scripted[i].detail.size());
        for (size_t j = 0; j < scripted[i].detail.size(); ++j) {
            CHECK(events[i].detail[j] == scripted[i].detail[j]);
        }
    }
}

TEST_CASE("AS3/FR-015: a node that keeps reporting events pending is not abandoned "
          "[events][us4]") {
    // US4 AS3: a node queuing faster than one drain cycle empties it keeps being drained across
    // superframes, honouring the per-superframe budget — never dropped after the first drain.
    // The scripted status block holds its count at kScriptedEvents for ever (an
    // exhausted MockL3Node class answers with its last step), so the count is still being
    // re-reported after the queue it describes has been drained.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    // Four events: this case asserts DRAINING across superframes, not SC-002's bound (the header
    // comment lists the cases that do).
    constexpr size_t kScriptedEvents = 4;
    std::vector<ScriptedEvent> scripted;
    for (size_t i = 0; i < kScriptedEvents; ++i) {
        scripted.push_back(
            event_of(omgp::EVT_FAULT_RAISED, 0xFFu, {static_cast<uint8_t>(0x50u + i)}));
    }
    rig.arm(bp, static_cast<uint8_t>(kScriptedEvents), scripted);
    rig.run_until([&] { return rig.recorder().events_of(node).size() == scripted.size(); }, 60u);

    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == scripted.size());
    // Every event's own detail byte arrived, in order: nothing was dropped mid-drain.
    for (size_t i = 0; i < events.size(); ++i) {
        REQUIRE(events[i].detail_len == 1u);
        CHECK(events[i].detail[0] == static_cast<uint8_t>(0x50u + i));
    }
    // And each took its own superframe turn — never zero drains after the first, which is the
    // falsifier AS3 names (an engine that dropped the item when the first drain did not empty the
    // queue would deliver one and stop).
    const std::vector<uint32_t> turns = rig.transcript().superframes_for(omgp::OP_GET_EVENT, node);
    REQUIRE(turns.size() >= scripted.size());
    for (size_t i = 1; i < scripted.size(); ++i) {
        INFO("drain " << i << " in superframe " << turns[i] << ", previous " << turns[i - 1]);
        CHECK(turns[i] > turns[i - 1]);
    }
}

TEST_CASE("FR-025: at most one GET_EVENT per node per superframe turn, whatever remaining_count "
          "claims [events][us4]") {
    // spec FR-025 / #110 F6: `remaining_count` is advisory — read only to decide whether to
    // re-queue, never to size a buffer or bound a loop. Every scripted event claims 255 still
    // pending, which is the flooding vector issue #159 names: a repeat-until-empty loop (§3.1's
    // own wording) would issue 255 GET_EVENTs, or hang.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    constexpr size_t kScriptedEvents = 4; // a finite backlog; this case does not assert SC-002
    std::vector<ScriptedEvent> scripted;
    for (size_t i = 0; i < kScriptedEvents; ++i) {
        scripted.push_back(event_of(omgp::EVT_FAULT_RAISED, 0xFFu, {static_cast<uint8_t>(i)}));
    }
    rig.arm(bp, 0xFFu, scripted);
    const uint32_t first = Bk::superframe(rig.engine()) + 1u;
    rig.run_until([&] { return rig.recorder().events_of(node).size() == scripted.size(); }, 60u);
    const uint32_t last = rig.transcript().last_superframe();

    size_t turns_with_a_drain = 0;
    for (uint32_t sf = first; sf <= last; ++sf) {
        size_t drains = 0;
        for (const Line& l : rig.transcript().lines) {
            if (l.entry.superframe == sf && l.entry.opcode == omgp::OP_GET_EVENT &&
                l.entry.node_id == node) {
                ++drains;
            }
        }
        INFO("superframe " << sf);
        CHECK(drains <= 1u);
        if (drains == 1u) {
            ++turns_with_a_drain;
        }
    }
    // One per turn, so as many turns as events — and the four deliveries prove the turns were
    // spent on real events rather than on a loop that re-asked within one superframe.
    CHECK(turns_with_a_drain >= scripted.size());
    CHECK(rig.recorder().events_of(node).size() == scripted.size());

    SECTION("and a module that claimed 255 and then answers EVT_NONE stops being drained") {
        // #110 F6's other half: the advisory count cannot make the host keep asking. The
        // scripted queue is exhausted, so the next GET_EVENT is answered NONE (§3.4) and the
        // count the status block keeps reporting is the only thing that offers the node again.
        const size_t events_before = rig.recorder().events_of(node).size();
        const size_t status_before = rig.transcript().count_for(omgp::OP_GET_STATUS, bp);
        const size_t drains_before = rig.transcript().count_for(omgp::OP_GET_EVENT, node);
        rig.run_superframes(8u);
        const size_t status_after = rig.transcript().count_for(omgp::OP_GET_STATUS, bp);
        const size_t drains_after = rig.transcript().count_for(omgp::OP_GET_EVENT, node);
        // Nothing more was delivered, and the drains that did happen are bounded by the polls
        // that re-reported the count — never one per superframe, which is what a re-queue on a
        // NONE answer would produce.
        CHECK(rig.recorder().events_of(node).size() == events_before);
        CHECK(drains_after - drains_before <= status_after - status_before);
        CHECK_FALSE(Bk::node(rig.engine(), node).event_faulted);
    }
}

TEST_CASE("protocol-l3 §3.4: EVT_NONE terminates draining — no ModuleEvent, no fault, no re-queue "
          "[events][us4]") {
    // A status block over-reporting what the module holds is the ordinary case for the fan-out a
    // backplane's aggregate count forces (docs/OPEN-QUESTIONS.md 2026-11-23): a module with
    // nothing queued answers NONE, which must deliver nothing and charge nothing.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    rig.arm(bp, 2, {}); // a count of two, and an empty event queue
    rig.run_superframes(10u);

    CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), node).event_faulted);
    // It really did ask — an engine that never issued a GET_EVENT would pass every check above.
    const size_t drains = rig.transcript().count_for(omgp::OP_GET_EVENT, node);
    CHECK(drains >= 1u);
    // ... and it did not re-queue on the NONE: the drains are bounded by the status polls that
    // re-reported the count, not by the superframes that elapsed.
    CHECK(drains <= rig.transcript().count_for(omgp::OP_GET_STATUS, bp));
    // The node is untouched by any of it.
    CHECK(rig.engine().discovery_state(node) == DiscoveryState::Discovered);
}

TEST_CASE("FR-015: a status poll reporting no events produces no GET_EVENT at all "
          "[events][us4]") {
    // The detection half's own falsifier: the trigger is the status block's count, not the
    // module's possession of an event. The module holds three events and reports none pending, so
    // a host that polled GET_EVENT speculatively — or on a timer — would drain them and fail here.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    rig.arm(bp, 0,
            {event_of(omgp::EVT_FAULT_RAISED, 0, {0x01}), event_of(omgp::EVT_FAULT_CLEARED, 0, {}),
             event_of(omgp::EVT_CHANNEL_SETTLED, 0, {0x00, 0x01})});
    rig.run_superframes(12u);

    CHECK(rig.transcript().count_for(omgp::OP_GET_EVENT, node) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) == 0u);
    CHECK(Bk::event_queued(rig.engine()) == 0u);
}

TEST_CASE("SC-006/FR-025: a flooding node never delays another node's event past the bound "
          "[events][us4][concurrent-load]") {
    // SC-006, and quickstart.md §6's discriminating check: with the K=1 cap removed the
    // well-behaved node's latency assertion below must fail. Two backplanes, one module each — a
    // flood (always reporting events pending, every answer claiming 255 more) and a single honest
    // event armed at the same instant.
    Rig rig;
    const uint8_t flood_bp = omgp::ADDR_backplane_min;
    const uint8_t quiet_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const uint8_t flooder = rig.bring_up(flood_bp);
    const uint8_t quiet = rig.bring_up(quiet_bp);
    REQUIRE(flooder != quiet);

    rig.arm(flood_bp, 0xFFu, flood_script(true));
    rig.arm(quiet_bp, 1, {event_of(omgp::EVT_CHANNEL_SETTLED, 0, {0x03, 0x11})});
    const uint64_t armed_us = rig.now_us();

    rig.run_until([&] { return rig.recorder().events_of(quiet).size() == 1u; }, 60u);
    const std::vector<Delivery> quiet_events = rig.recorder().events_of(quiet);
    REQUIRE(quiet_events.size() == 1u);
    const uint64_t bound = sc002_bound_us();
    INFO("the quiet node's event landed at " << quiet_events[0].at_us << ", armed at " << armed_us
                                             << ", bound " << bound << "; the flooder had "
                                             << rig.recorder().events_of(flooder).size()
                                             << " events drained by then");
    CHECK(quiet_events[0].at_us - armed_us <= bound);
    // The flooder was being drained throughout — the bound above is held WITH the flood in
    // flight, not because the flood never started.
    CHECK(rig.recorder().events_of(flooder).size() >= 1u);
    // And no superframe gave the flooder two drains.
    //
    // MEASURED, and stated rather than claimed (CLAUDE.md rule 11): on THIS rig that assertion is
    // a CONTROL, not a discriminator. With the K=1 cap removed from drain_events() the two
    // assertions above still hold and this one still holds too — two enrolled backplanes spend
    // enough of the superframe budget on their mandatory polls (FR-002) that the budget alone
    // admits one event drain per superframe, and this engine re-queues a node's remainder at the
    // BACK of the ring (R-07's correction), behind every other node's item, so a flood cannot
    // take the quiet node's place even uncapped. quickstart.md §6 expects the cap's removal to
    // fail the well-behaved node's latency assertion; on this rig it does not, and what it does
    // fail is the per-turn assertion in `AS1/FR-015/SC-002`, `AS3/FR-015` and `FR-025` — single
    // -node rigs whose budget admits several drains per superframe — plus three cases in
    // tests/unit/test_core_scheduler.cpp (`FR-025: one node's queued events do not delay another
    // node's` among them). The run that shows it is quoted in this PR's description, under
    // "Discriminating check (quickstart.md §6)"; it is reproduced by negating the
    // `event_drained_superframe == superframe_` test in drain_events() and running
    // `./pipeline.sh build unit`. quickstart.md §6's wording is a Spec Kit artefact this fix does
    // not amend, so the mismatch is named here and in the PR rather than edited away there.
    rig.run_superframes(12u);
    const std::vector<uint32_t> flood_turns =
        rig.transcript().superframes_for(omgp::OP_GET_EVENT, flooder);
    REQUIRE(flood_turns.size() >= 2u);
    for (size_t i = 1; i < flood_turns.size(); ++i) {
        INFO("flood drain " << i << " in superframe " << flood_turns[i]);
        CHECK(flood_turns[i] > flood_turns[i - 1]);
    }
}

TEST_CASE("SC-006/US1 AS3: a backplane's standing event_pending does not delay the discovery of "
          "the modules behind it [events][us4]") {
    // The cost of v1's missing per-slot event attribution (docs/OPEN-QUESTIONS.md 2026-11-23) is
    // paid in DEMAND slots, which is where IDENTIFY and READ_DESC live — and events are drained
    // ahead of both (FR-020). So the attribution sweep a backplane's aggregate count provokes has
    // to be bounded per poll, not one GET_EVENT per sibling module per poll: US1 AS3 says a slot
    // whose module misbehaves "does not block the discovery of any other slot or backplane", and
    // SC-006 that a node whose status poll always reports events pending never prevents any other
    // node's progress.
    //
    // Two arms differing in ONE byte of one status block, with every event queue behind the
    // backplane empty — so every GET_EVENT either arm issues answers EVT_NONE and delivers
    // nothing. The control arm is the whole of the evidence: if the count were free, both arms
    // would discover the same number of modules.
    constexpr uint8_t kSlots = static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
    constexpr uint32_t kHorizon = 400;
    size_t quiet_drains = 0;
    size_t liar_drains = 0;
    const size_t quiet = discovered_behind(0u, kSlots, kHorizon, quiet_drains);
    const size_t liar = discovered_behind(0xFFu, kSlots, kHorizon, liar_drains);
    INFO("control (event_pending=0): " << quiet << "/" << static_cast<unsigned>(kSlots)
                                       << " discovered in " << kHorizon
                                       << " superframes, GET_EVENT=" << quiet_drains);
    INFO("attack  (event_pending=255): " << liar << "/" << static_cast<unsigned>(kSlots)
                                         << " discovered in " << kHorizon
                                         << " superframes, GET_EVENT=" << liar_drains);
    REQUIRE(quiet == static_cast<size_t>(kSlots)); // the arm the attack is measured against
    CHECK(quiet_drains == 0u);                     // FR-015: no count, no GET_EVENT at all
    CHECK(liar == quiet);
    // It really did ask — an engine that ignored the count would pass the line above for the
    // wrong reason. One sweep step per poll that reports a count, never one per sibling: the
    // drains are bounded by the status polls of that backplane, not by its slot count times them.
    CHECK(liar_drains >= 1u);
    // MEASURED on this rig (stated, not claimed — CLAUDE.md rule 11): 16/16 discovered in both
    // arms, 0 GET_EVENT in the control and 198 in the attack — one per status poll of the
    // reporting backplane, where the fan-out-to-every-sibling form issued 980 and discovered 5.
}

TEST_CASE("SC-006/US1 AS3: SEVERAL backplanes' standing event_pending does not delay the discovery "
          "of any other backplane's modules [events][us4]") {
    // The case above pins the sweep at ONE reporting backplane, where one sweep step per poll
    // is one GET_EVENT per poll period. US1 AS3's subject is "any other slot or BACKPLANE"
    // and SC-006's is "any other node", so the property has to hold with SEVERAL liars too.
    // A bound that is per (backplane, poll) is B GET_EVENTs per poll period in AGGREGATE,
    // competing for the same demand budget as the discovery of every OTHER backplane's
    // modules (FR-020 drains events first). v1 allows 15 backplane addresses
    // (ADDR_backplane_min..max), so B > 1 is the ordinary case and not a corner.
    //
    // Every event queue behind every backplane is EMPTY here, exactly as above: every
    // GET_EVENT either arm issues answers EVT_NONE and delivers nothing. The arms differ in
    // one byte of the liars' status blocks.
    // 128 superframes, down from 400. MEASURED on this rig (a temporary horizon edit, then
    // reverted): the control arm and all four attack arms discover 32/32 at a horizon of 100 and
    // fail at 60, so completion lies between them and 128 is about a quarter above the slowest arm.
    // The starvation this case exists to catch discovers 5/32 at 400 and never recovers, so a
    // shorter horizon discriminates it identically; what it buys is oracle budget (see the
    // timeout note below) - this case was ~60% of the binary's instrumented -O0 runtime.
    constexpr uint32_t kHorizon = 128;
    constexpr uint8_t kBps = 8;
    constexpr uint8_t kSlotsEach = 4;
    constexpr size_t kTotal = static_cast<size_t>(kBps) * kSlotsEach;
    size_t quiet_drains = 0;
    const size_t quiet =
        discovered_behind_many(kBps, 0u, kSlotsEach, 0xFFu, kHorizon, quiet_drains);
    INFO("control (no backplane reports): " << quiet << "/" << kTotal << " discovered in "
                                            << kHorizon
                                            << " superframes, GET_EVENT=" << quiet_drains);
    REQUIRE(quiet == kTotal); // the arm the attack is measured against
    CHECK(quiet_drains == 0u);

    // One liar, then a majority of them: the pathology the one-backplane case cannot see
    // appears between the two, so both arms are asserted rather than only the worst.
    //
    // A LOOP and not GENERATE(1, 2, 4, 8), which is what this was written as. Catch2 re-enters
    // the whole test-case body once per generated value, and the control arm above does not
    // depend on the arm at all, so it was being measured four times over — four 400-superframe
    // runs of a 40-node rig whose result is identical every time. This binary is also the
    // mutation oracle for core/ (tools/mutate.sh picks test_core_*), and the oracle is executed
    // ONCE PER MUTANT under mull's timeout (tools/mutate.cfg timeout_ms = 20 s), so its
    // unmutated runtime is a budget and not just a convenience: at eight runs the instrumented
    // -O0 binary exceeded that timeout in its warm-up run and the gate saw 108 survivors that
    // no oracle had executed (CI run 45486495032). Every arm, every assertion and every horizon
    // below is the one GENERATE ran; what is gone is three redundant re-measurements of the
    // control. Anyone adding a 400-superframe arm here should price the oracle budget first.
    // MEASURED on CI, this binary on the native ctest path: 0.29 s before this case existed and
    // 1.85 s with it at eight runs. MEASURED in the same two runs (45476944552, 45486495032),
    // mull's own timing loop over the same six oracle binaries, five of them untouched between
    // those heads: 17.4 s and 36.8 s — so +19.4 s of instrumented -O0 time bought with +1.56 s
    // of native, about 12 instrumented seconds per native second of this case's own work.
    // DERIVED from that slope and NOT measured, mull being absent from the fixing environment:
    // ~3.6 s and ~23 s for the binary alone, the second of which is the 20 s overrun.
    static constexpr uint8_t kLiarArms[] = {1u, 2u, 4u, 8u}; // the same four GENERATE named
    for (const uint8_t liars : kLiarArms) {
        size_t liar_drains = 0;
        const size_t discovered =
            discovered_behind_many(kBps, liars, kSlotsEach, 0xFFu, kHorizon, liar_drains);
        INFO("attack  (" << static_cast<unsigned>(liars) << " of " << static_cast<unsigned>(kBps)
                         << " backplanes report event_pending=255): " << discovered << "/" << kTotal
                         << " discovered, GET_EVENT=" << liar_drains);
        CHECK(discovered == kTotal);
        // It really did ask — an engine that ignored the count would pass the line above for
        // the wrong reason.
        CHECK(liar_drains >= 1u);
    }
    // MEASURED on this rig (stated, not claimed — CLAUDE.md rule 11), at 479bf34 (the probe-only
    // alternation this floor replaced): 32/32 discovered in every arm and GET_EVENT = 198 at one,
    // two and eight reporting backplanes alike. Before any aggregate bound, the same arms gave 392
    // GET_EVENT and 5 of 32 discovered at two liars and above — the RED run this case was written
    // from. With the FR-020 floor (issue_demand()) the assertions above hold, i.e. 32/32 in every
    // arm; the GET_EVENT counts were NOT re-measured under the floor, so none is claimed here.
}

TEST_CASE("FR-020 floor: an endless honest event backlog does not starve discovery [events][us4]") {
    // #952 red team round 5, finding 1 [HIGH]. The probe-only alternation of 479bf34 bounded
    // attribution PROBES only; a drain of an event the host was told about (on_event_drain()'s
    // remaining_count > 0 continuation) keeps strict FR-020 priority, so enough nodes with an
    // endless backlog hold every demand slot and nothing is ever identified. The ratified floor
    // (OPEN-QUESTIONS 2026-11-24): while non-event demand work is pending, at least every second
    // superframe's demand phase serves it first. WRITTEN FIRST, RED at 479bf34 for flooders 3 and
    // 4 (0 of 4 quiet modules discovered; the red team measured 0 of 4 over 400 superframes).
    // 96, not 400: this binary is the mutation oracle and runs once per mutant under a 20 s
    // timeout, so its runtime is a budget (see the SEVERAL-backplanes case above). A starved arm
    // discovers NOTHING at any horizon (0 of 4 over the 400 the red team ran), and the fixed
    // engine finishes discovery within a few dozen superframes, so 96 separates them.
    constexpr uint32_t kHorizon = 96;
    constexpr uint8_t kSlots = 4;
    size_t drains = 0;
    REQUIRE(discovered_beside_flood(0u, kSlots, kHorizon, drains) == kSlots); // control
    CHECK(drains == 0u);
    for (const uint8_t flooders : {uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4}}) {
        drains = 0;
        const size_t found = discovered_beside_flood(flooders, kSlots, kHorizon, drains);
        INFO(static_cast<unsigned>(flooders)
             << " flooding backplane(s): " << found << "/" << static_cast<unsigned>(kSlots)
             << " quiet modules discovered in " << kHorizon
             << " superframes, GET_EVENT=" << drains);
        CHECK(found == static_cast<size_t>(kSlots));
        CHECK(drains >= 1u); // it really drained, so a pass is not an engine that ignores the flood
    }
}

TEST_CASE("FR-020 floor: events keep making progress while non-event work is pending, and are not "
          "delayed when none is [events][us4]") {
    // The floor's other edge. It must not turn FR-020 into "discovery first": a finite honest
    // backlog (far short of kEventRunFaultThreshold, so FR-026 does not engage) is drained at least
    // every SECOND superframe even while four other modules are being discovered, and with no
    // non-event work pending the floor is not engaged at all, so the drains are in CONSECUTIVE
    // superframes (FR-025's K = 1, undelayed). Both arms PASS at 479bf34 — strict priority gives
    // events every slot — so this is a guard on the implementation, not a RED case.
    constexpr uint8_t kBacklog = 4;
    static_assert(kBacklog < kEventRunFaultThreshold, "the backlog must stay inside FR-026");
    const std::vector<ScriptedEvent> backlog = {
        event_of(omgp::EVT_FAULT_RAISED, 3u, {1u}), event_of(omgp::EVT_FAULT_RAISED, 2u, {2u}),
        event_of(omgp::EVT_FAULT_RAISED, 1u, {3u}), event_of(omgp::EVT_FAULT_RAISED, 0u, {4u})};
    REQUIRE(backlog.size() == kBacklog);
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t quiet_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 14u);

    // Arm A: nothing else to do. Consecutive superframes.
    {
        Rig rig;
        const uint8_t node = rig.bring_up(bp);
        rig.arm(bp, kBacklog, backlog);
        rig.run_superframes(24u);
        const std::vector<uint32_t> at = rig.transcript().superframes_for(omgp::OP_GET_EVENT, node);
        REQUIRE(at.size() >= kBacklog);
        for (size_t i = 1; i < kBacklog; ++i) {
            INFO("drain " << i << " at superframe " << at[i] << ", previous " << at[i - 1]);
            CHECK(at[i] - at[i - 1] == 1u);
        }
    }
    // Arm B: four modules behind another backplane are being discovered meanwhile.
    {
        Rig rig;
        const uint8_t node = rig.bring_up(bp);
        rig.install_populated(quiet_bp, 4u, 0u);
        rig.arm(bp, kBacklog, backlog);
        rig.run_superframes(48u);
        const std::vector<uint32_t> at = rig.transcript().superframes_for(omgp::OP_GET_EVENT, node);
        REQUIRE(at.size() >= kBacklog);
        for (size_t i = 1; i < kBacklog; ++i) {
            INFO("drain " << i << " at superframe " << at[i] << ", previous " << at[i - 1]);
            CHECK(at[i] - at[i - 1] <= 2u); // the floor's "at least every second superframe"
        }
    }
}

TEST_CASE("#1112 gap 3, ruled (a): an event waits behind EVERY queued channel switch — the burst "
          "delay measured at N = 12 and at N = 111, the largest burst queued for OTHER nodes, and "
          "pinned [events][us4]") {
    // docs/OPEN-QUESTIONS.md 2026-12-20 "T034-T036", gap 3, ruled option (a) on 2026-12-22 ("ratify
    // the order as built"; the 2026-12-22 rulings entry, item 5): channel switches are drained
    // ahead of all three of R-07's rings and ahead of the FR-020 floor, and a pending switch is not
    // counted by non_event_demand_pending(). This case is the falsifier gap 3 lacked and the
    // ratified bound's pin. It asserts the delay the ruling ACCEPTED — never "no delay" — read off
    // the transcript: superframes from the first STATUS poll of the event's backplane after the
    // event is armed, to that node's first GET_EVENT.
    //
    // N: the switches queued for OTHER nodes at the instant the event is armed. 12 is the spec's
    // reference rig. The issue named the ring's capacity, LIMIT_max_nodes, as the other end, but
    // that is NOT REACHABLE through the API: select_channel() takes only a Discovered node, at most
    // one switch per node (contracts/core-cpp.md §Engine; a property of core/'s current contents),
    // and the generated module window holds fewer ids than the ring has slots (static_assert
    // below). N = 111 is NOT the largest burst either, and this case does not claim it is: the
    // window holds 112 ids and the whole of select_channel()'s admission test (param_target_ready()
    // then switch_outstanding) excludes neither a node with an event pending nor the event's own
    // node, so a burst of 112 — the event's own node included — is reachable (BY CONSTRUCTION from
    // core/'s current contents) and was measured at 112 superframes, before #1127, by the
    // adversarial review of PR #1371 on a scratch harness (REPORTED there, not re-run and not
    // pinned here). Measuring the OTHER-nodes burst is this case's design choice; N = 112 is
    // docs/OPEN-QUESTIONS.md 2026-12-22
    // ("#1112 correction") and a follow-up.
    constexpr uint8_t kReference = 12;
    constexpr uint8_t kOtherNodes =
        static_cast<uint8_t>(omgp::ADDR_module_max - omgp::ADDR_module_min);
    static_assert(kOtherNodes + 1u < omgp::LIMIT_max_nodes,
                  "the module window is smaller than the channel ring; N = LIMIT_max_nodes would "
                  "be reachable if this fails, and the case should measure it");
    // Superframes the event waited, MEASURED on this rig (N = 12 on 2026-12-22, N = 111 again on
    // 2026-12-26) and pinned as the ratified bound. One structural part, two rig facts: every
    // queued switch goes on the wire before the event (the ruling) is structural; that the drain
    // lands in the superframe AFTER the last switch is MEASURED AT THESE TWO N ONLY and is NOT a
    // structural consequence (the adversarial review of PR #1371 REPORTS it landing in the SAME
    // superframe as the last switch at N = 1, 4, 5 and 16 — not re-run here, and no N below 12 is
    // pinned by this case); and how many switches one superframe carries is admit_demand()'s budget
    // on this rig, about four behind the 2 backplanes N = 12 enrols (12 -> 3; 12 others fit one
    // LIMIT_max_slots_per_backplane backplane, beside the event's own) and about two behind the 8
    // that N = 111 enrols (111 -> 54). Until #1127 it was one there and the delay was 111: every
    // superframe polled all 8 backplanes. It now polls P = 3 of them (trunk §6), which leaves room
    // for more switches. That this is the cause is INFERRED from the counts, not traced.
    constexpr uint32_t kReferenceDelay = 3;
    constexpr uint32_t kOtherNodesDelay = 54;

    // Control: no burst, the drain rides in the same superframe as the poll that reported it. What
    // makes the two measurements below a statement about the SWITCHES and not about the rig.
    const BurstDelay none = event_behind_switches(0u);
    CHECK(none.switches_total == 0u);
    CHECK(none.drain_sf == none.poll_sf);

    struct Arm {
        uint8_t n;
        uint32_t delay;
    };
    for (const Arm arm : {Arm{kReference, kReferenceDelay}, Arm{kOtherNodes, kOtherNodesDelay}}) {
        const BurstDelay d = event_behind_switches(arm.n);
        // Printed on failure. Had gap 3's ruled order NOT held, this would have printed a delay of
        // 0, like the control above, with switches_before short of N — MEASURED 2026-12-22 by
        // locally moving drain_channel_switches() after the event ring in issue_demand() (not
        // committed): "N=12: ... GET_EVENT in 30 (delay 0), switches before the drain 3 of 4" and
        // "N=111: ... (delay 0), switches before the drain 0 of 0", all four checks below red at
        // both N. That is what makes the pinned numbers evidence rather than decoration. The
        // simulated-time figure is reported, NOT asserted: it
        // is what the ruling accepted against SC-002's bound (13970 us at N = 12 and 514680 us at
        // N = 111 against 8000 us, measured 2026-12-22; 13970 us and 169790 us since #1127,
        // measured 2026-12-26 — both recorded in docs/OPEN-QUESTIONS.md).
        INFO("N=" << static_cast<unsigned>(arm.n) << ": poll in superframe " << d.poll_sf
                  << ", GET_EVENT in " << d.drain_sf << " (delay " << (d.drain_sf - d.poll_sf)
                  << "), switches before the drain " << d.switches_before << " of "
                  << d.switches_total << ", last switch in " << d.last_switch_sf << "; armed to "
                  << "delivered " << d.armed_to_delivery_us << " us against SC-002's "
                  << sc002_bound_us() << " us");
        // N SELECT_CHANNELs reached the wire, and ALL of them before the event: the order the
        // ruling ratified. (A count, not per-node identity: that each node's switch goes out once
        // is tests/unit/test_core_channel.cpp's subject, not this case's.)
        CHECK(d.switches_total == static_cast<size_t>(arm.n));
        CHECK(d.switches_before == static_cast<size_t>(arm.n));
        // The event was not starved past the burst: at both pinned N it drains in the superframe
        // right after the last switch. A MEASUREMENT at these N, not a general relation (see above:
        // at small N the drain shares the last switch's superframe), pinned for the same reason the
        // delay is.
        CHECK(d.drain_sf == d.last_switch_sf + 1u);
        // The pin. A change in EITHER direction means the ratified bound in docs/OPEN-QUESTIONS.md
        // (2026-12-22, #1112) no longer describes this engine and must be revisited by a human.
        CHECK(d.drain_sf - d.poll_sf == arm.delay);
    }
}

// --- #1431: a refused module's next switch yields to pending events --------------------------
//
// docs/OPEN-QUESTIONS.md 2026-12-26 "Maintainer rulings on eight open design choices", item 5:
// after a refused channel switch, pending events go before that module's next switch; a burst of
// switches for DIFFERENT modules keeps the 2026-12-22 order (the #1112 case above, unmodified).
// How long it waits is the 2026-12-27 ruling's ("Maintainer rulings on five design choices", item
// 4): only for the events that were already queued when the switch was refused.

namespace {

constexpr uint8_t kEventBp = omgp::ADDR_backplane_min;
constexpr uint8_t kRefusingBp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
constexpr uint8_t kOtherBp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 2u);

// One module that can raise an event, one whose switches are refused ERR_BUSY (trunk §8's bridged
// refusal), and one that accepts switches, each behind its own backplane. The event's backplane has
// the LOWEST address, so it is polled first and its event is in the engine's ring while the polls
// behind it are still going out: a switch requested then meets a pending event.
struct RefusalRig {
    Rig rig;
    uint8_t event_node = 0;
    uint8_t refusing = 0;
    uint8_t other = 0;

    RefusalRig() {
        event_node = rig.bring_up(kEventBp);
        rig.install_switchable(kRefusingBp, 1u, omgp::ERR_BUSY);
        rig.install_switchable(kOtherBp, 1u);
        rig.run_until([&] { return rig.discovered_ids().size() == 3u; }, 400u);
        refusing = rig.id_behind(kRefusingBp);
        other = rig.id_behind(kOtherBp);
    }
    void select(uint8_t node_id) {
        REQUIRE(rig.engine().select_channel(node_id, 0u) == CoreStatus::Ok);
    }
    size_t refusals() {
        return rig.recorder().count_for(LifecycleKind::ChannelSwitchRefused, refusing);
    }
    void run_until_refused_again() {
        const size_t before = refusals();
        rig.run_until([&] { return refusals() > before; }, 20u);
    }
    // Arms one event and runs until the engine holds it as pending demand work, undrained.
    void make_event_pending() {
        rig.arm(kEventBp, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0u, {0xE1u})});
        rig.run_until([&] { return Bk::event_queued(rig.engine()) == 1u; }, 20u);
    }
    // Index in the transcript of the first `opcode` to `node_id` at or after `from`.
    size_t index_of(uint8_t opcode, uint8_t node_id, size_t from) {
        const std::vector<Line>& lines = rig.transcript().lines;
        for (size_t i = from; i < lines.size(); ++i) {
            if (lines[i].entry.opcode == opcode && lines[i].entry.node_id == node_id) {
                return i;
            }
        }
        return lines.size();
    }
    // Runs until each of the three has gone out at or after `from`, whatever their order.
    void run_until_sent(uint8_t opcode, uint8_t node_id, size_t from) {
        rig.run_until(
            [&] { return index_of(opcode, node_id, from) < rig.transcript().lines.size(); }, 40u);
    }
};

} // namespace

TEST_CASE("#1431: after a refused switch, a pending event's GET_EVENT goes on the wire before that "
          "module's retry [events][us4]") {
    RefusalRig r;
    r.make_event_pending();
    r.select(r.refusing); // its FIRST switch: never refused, so still ahead of the event
    r.run_until_refused_again();
    const size_t first = r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, 0u);
    REQUIRE(r.index_of(omgp::OP_GET_EVENT, r.event_node, first) == r.rig.transcript().lines.size());
    const size_t mark = r.rig.transcript().lines.size();
    r.select(r.refusing); // the retry, in the step that delivered the refusal
    r.run_until_sent(omgp::OP_GET_EVENT, r.event_node, mark);
    r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.refusing, mark);
    const size_t event = r.index_of(omgp::OP_GET_EVENT, r.event_node, mark);
    const size_t retry = r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, mark);
    // Had the claim been false this prints the retry's line BEFORE the event's, which is what the
    // engine before #1431 does: the refused node's refilled slot was served ahead of every event.
    INFO("transcript line of the retry's SELECT_CHANNEL " << retry << ", of the GET_EVENT "
                                                          << event);
    CHECK(event < retry);
}

TEST_CASE("#1431: a sustained refuse-and-retry loop on two modules delays a pending event by a "
          "bounded number of "
          "superframes, and the retries go on [events][us4]") {
    // TWO refused modules, because one is not enough to refill the ring without a gap: the engine
    // issues its next item in the call that concludes the refusal, before the application has been
    // told of it, so a lone module's retry always arrives one item late (measured 2026-12-27: with
    // one module this event drained on the engine before #1431 too). With two, each one's retry is
    // queued while the other's is on the wire, and the ring is never empty.
    constexpr uint32_t kHorizon = 64;
    // The stated bound, in superframes from the poll that reports the event to its GET_EVENT.
    // MEASURED 2026-12-27: 1 on this rig. The retry queued before the poll reported the event may
    // go ahead of it (ruling 2026-12-27, item 4), and each module has at most one such retry.
    constexpr uint32_t kBound = 1;
    RefusalRig r;
    r.rig.install_switchable(kOtherBp, 1u, omgp::ERR_BUSY);
    const uint8_t loop[2] = {r.refusing, r.other};
    size_t seen[2] = {0u, 0u};
    const auto retry_when_refused = [&] {
        for (size_t i = 0; i < 2u; ++i) {
            const size_t n =
                r.rig.recorder().count_for(LifecycleKind::ChannelSwitchRefused, loop[i]);
            if (n != seen[i]) {
                seen[i] = n;
                r.select(loop[i]);
            }
        }
    };
    r.select(r.refusing);
    r.select(r.other);
    // The loop is running before the event exists.
    const uint32_t start = r.rig.transcript().last_superframe();
    r.rig.run_until(
        [&] {
            retry_when_refused();
            return r.rig.transcript().last_superframe() >= start + kHorizon / 4u;
        },
        kHorizon);
    REQUIRE(seen[0] > 1u);
    REQUIRE(seen[1] > 1u);
    const size_t mark = r.rig.transcript().lines.size();
    const uint64_t armed_us = r.rig.now_us();
    r.rig.arm(kEventBp, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0u, {0xE1u})});
    r.rig.run_until(
        [&] {
            retry_when_refused();
            return r.rig.transcript().last_superframe() >= start + kHorizon + kHorizon / 4u;
        },
        2u * kHorizon);
    const std::vector<Line>& lines = r.rig.transcript().lines;
    size_t poll = mark;
    while (poll < lines.size() && !(lines[poll].entry.opcode == omgp::OP_GET_STATUS &&
                                    lines[poll].entry.dst == kEventBp)) {
        ++poll;
    }
    REQUIRE(poll < lines.size());
    const size_t drain = r.index_of(omgp::OP_GET_EVENT, r.event_node, mark);
    // Had the refill NOT been bounded, `drain` would equal the transcript's length: no GET_EVENT
    // in the 64 superframes after the event was armed.
    INFO("refusals " << seen[0] << " and " << seen[1] << "; GET_EVENT at line " << drain << " of "
                     << lines.size());
    REQUIRE(drain < lines.size());
    const std::vector<Delivery> got = r.rig.recorder().events_of(r.event_node);
    REQUIRE(got.size() == 1u);
    const uint32_t waited = lines[drain].entry.superframe - lines[poll].entry.superframe;
    INFO("superframes waited " << waited << "; armed to delivered "
                               << (got.front().at_us - armed_us) << " us against SC-002's "
                               << sc002_bound_us() << " us (reported, not asserted)");
    CHECK(waited <= kBound);
    // The yield is not for ever: both modules' retries carried on after the event.
    CHECK(r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, drain) < lines.size());
    CHECK(r.index_of(omgp::OP_SELECT_CHANNEL, r.other, drain) < lines.size());
}

TEST_CASE(
    "#1431: the yield is per module — another module's switch queued BEHIND the refused one's "
    "retry still precedes the pending event [events][us4]") {
    RefusalRig r;
    r.make_event_pending();
    r.select(r.refusing);
    r.run_until_refused_again();
    const size_t mark = r.rig.transcript().lines.size();
    r.select(r.refusing);
    r.select(r.other);
    r.run_until_sent(omgp::OP_GET_EVENT, r.event_node, mark);
    r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.refusing, mark);
    r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.other, mark);
    const size_t event = r.index_of(omgp::OP_GET_EVENT, r.event_node, mark);
    CHECK(r.index_of(omgp::OP_SELECT_CHANNEL, r.other, mark) < event);
    CHECK(event < r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, mark));
}

TEST_CASE("#1431: with no event pending, a refused module's retry goes out in the superframe it is "
          "queued in or the next, as a first switch does [events][us4]") {
    // A twin run in which the module's switch is ACCEPTED: the same instant, the same traffic.
    uint32_t waited[2] = {0u, 0u};
    for (size_t arm = 0; arm < 2u; ++arm) {
        RefusalRig r;
        if (arm == 0u) {
            r.rig.install_switchable(kRefusingBp, 1u);
            r.select(r.refusing);
            r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.refusing, 0u);
            r.rig.run_until(
                [&] { return !Bk::node(r.rig.engine(), r.refusing).switch_outstanding; }, 400u);
        } else {
            r.select(r.refusing);
            r.run_until_refused_again();
        }
        r.rig.run_superframes(4u);
        const size_t mark = r.rig.transcript().lines.size();
        const uint32_t queued_in = r.rig.transcript().last_superframe();
        r.select(r.refusing);
        r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.refusing, mark);
        waited[arm] = r.rig.transcript().last_superframe() - queued_in;
    }
    CHECK(waited[0] <= 1u);
    CHECK(waited[1] == waited[0]);
}

TEST_CASE(
    "#1431/#1535: the yield is spent when the retry is issued — once that retry TIMES OUT, the "
    "module's next switch gives a pending event one turn, whenever it was queued "
    "[events][us4]") {
    // Until the 2026-12-28 ruling on #1535 the switch went first here.
    RefusalRig r;
    r.select(r.refusing);
    r.run_until_refused_again();
    r.rig.install_switchable(kRefusingBp, 1u); // from here it accepts, and never settles
    r.select(r.refusing);
    r.rig.run_until(
        [&] {
            return r.rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, r.refusing) ==
                   1u;
        },
        400u);
    r.make_event_pending();
    const size_t mark = r.rig.transcript().lines.size();
    r.select(r.refusing);
    r.run_until_sent(omgp::OP_GET_EVENT, r.event_node, mark);
    r.run_until_sent(omgp::OP_SELECT_CHANNEL, r.refusing, mark);
    CHECK(r.index_of(omgp::OP_GET_EVENT, r.event_node, mark) <
          r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, mark));
}

// --- #1535: switches that finish without the event ring moving ------------------------------
//
// Maintainer ruling 2026-12-28 (docs/OPEN-QUESTIONS.md, "#1535"): after each finished switch, one
// waiting event and one waiting switch of a demoted module go before that module's next. A switch
// that SETTLES cannot starve anything: its CHANNEL_SETTLED is itself read by an event drain. One
// that TIMES OUT needs no drain.

TEST_CASE("#1535: modules whose switches keep TIMING OUT hold up neither a pending event nor a "
          "demoted module's switch; settling ones never did [events][us4]") {
    struct Arm {
        bool settles;
        uint16_t settle_ms;
        uint8_t modules;
    };
    // Before the change, each of the three timing-out arms sent neither the event nor the demoted
    // module's switch in 200 superframes (measured 2026-12-28).
    const Arm arm =
        GENERATE(Arm{false, 0u, 2u}, Arm{false, 1u, 4u}, Arm{false, 5u, 8u}, Arm{true, 100u, 8u});
    CAPTURE(arm.settles, arm.settle_ms, static_cast<unsigned>(arm.modules));
    constexpr uint32_t kHorizon = 64;
    Rig rig(arm.settle_ms);
    const uint8_t first_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 2u);
    const uint8_t event_node = rig.bring_up(omgp::ADDR_backplane_min);
    (void)rig.bring_up(static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u));
    const uint8_t demoted = rig.id_behind(static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u));
    for (uint8_t i = 0; i < arm.modules; ++i) {
        const uint8_t addr = static_cast<uint8_t>(first_bp + i);
        if (arm.settles) {
            rig.install_settling(addr, 200u);
        } else {
            rig.install_switchable(addr, 1u);
        }
    }
    rig.run_until([&] { return rig.discovered_ids().size() == 2u + arm.modules; }, 900u);
    std::vector<uint8_t> busy;
    for (uint8_t i = 0; i < arm.modules; ++i) {
        busy.push_back(rig.id_behind(static_cast<uint8_t>(first_bp + i)));
    }
    // The application asks for another switch the moment the last one is over.
    const auto run = [&](uint32_t superframes) {
        const uint32_t until = rig.transcript().last_superframe() + superframes;
        rig.run_until(
            [&] {
                for (const uint8_t id : busy) {
                    if (!Bk::node(rig.engine(), id).switch_outstanding) {
                        REQUIRE(rig.engine().select_channel(id, 0u) == CoreStatus::Ok);
                    }
                }
                return rig.transcript().last_superframe() >= until;
            },
            2u * superframes);
    };
    run(20u); // the loop is running before the event exists
    Bk::node(rig.engine(), demoted).demoted = true;
    const size_t mark = rig.transcript().lines.size();
    const uint32_t start = rig.transcript().last_superframe();
    rig.arm(omgp::ADDR_backplane_min, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0u, {0xE1u})});
    REQUIRE(rig.engine().select_channel(demoted, 0u) == CoreStatus::Ok);
    run(kHorizon);

    const std::vector<Line>& lines = rig.transcript().lines;
    uint32_t event_after = kHorizon;
    uint32_t switch_after = kHorizon;
    size_t switches = 0;
    for (size_t i = lines.size(); i-- > mark;) { // backwards: the first of each is kept
        const TranscriptEntry& e = lines[i].entry;
        if (e.opcode == omgp::OP_GET_EVENT && e.node_id == event_node) {
            event_after = e.superframe - start;
        }
        if (e.opcode == omgp::OP_SELECT_CHANNEL) {
            if (e.node_id == demoted) {
                switch_after = e.superframe - start;
            } else {
                ++switches;
            }
        }
    }
    // One switch of each looping module, at worst one per superframe, and the wait for the poll.
    CHECK(event_after <= 2u * arm.modules + 4u);
    CHECK(switch_after <= arm.modules);
    CHECK(switches >= kHorizon / 2u); // and the loop itself goes on
}

// --- #1571: switches and the work that is not an event ---------------------------------------
//
// Maintainer ruling 2026-12-29 (docs/OPEN-QUESTIONS.md, "#1571"): after each finished switch, one
// waiting item of other work (an IDENTIFY, a descriptor chunk, a parameter operation) goes before
// that module's next.

TEST_CASE(
    "#1571: modules that are asked for another switch the moment one ends hold up neither a new "
    "module's discovery nor a parameter operation, however it ends [events][us4]") {
    struct Arm {
        bool settles;
        uint8_t refuse_code; // else 0: accepted and never settled, so it times out
        uint16_t settle_ms;
        uint8_t modules;
    };
    // Before the change (2026-12-29), in the 64 superframes below: the timing-out and the settling
    // arms never identified the new module, and all of those but the lone module's never sent the
    // operation either. Four refusing modules held the operation back for 29 superframes; one
    // refusing module leaves room in its superframes and held nothing back.
    const Arm arm = GENERATE(Arm{false, 0u, 0u, 1u}, Arm{false, 0u, 0u, 4u}, Arm{false, 0u, 5u, 8u},
                             Arm{false, omgp::ERR_BUSY, 0u, 1u}, Arm{false, omgp::ERR_BUSY, 0u, 4u},
                             Arm{true, 0u, 100u, 8u});
    CAPTURE(arm.settles, static_cast<unsigned>(arm.refuse_code), arm.settle_ms,
            static_cast<unsigned>(arm.modules));
    constexpr uint32_t kHorizon = 64;
    constexpr uint8_t kPlainBp = omgp::ADDR_backplane_min;
    constexpr uint8_t kNewBp = kPlainBp + 1u;
    constexpr uint8_t kFirstBp = kPlainBp + 2u;
    Rig rig(arm.settle_ms);
    const uint8_t plain = rig.bring_up(kPlainBp);
    rig.install_vacant(kNewBp, 1u); // enrolled, its slot still empty
    for (uint8_t i = 0; i < arm.modules; ++i) {
        const uint8_t addr = static_cast<uint8_t>(kFirstBp + i);
        if (arm.settles) {
            rig.install_settling(addr, 200u);
        } else {
            rig.install_switchable(addr, 1u, arm.refuse_code);
        }
    }
    rig.run_until([&] { return rig.discovered_ids().size() == 1u + arm.modules; }, 900u);
    std::vector<uint8_t> busy;
    for (uint8_t i = 0; i < arm.modules; ++i) {
        busy.push_back(rig.id_behind(static_cast<uint8_t>(kFirstBp + i)));
    }
    const auto run = [&](uint32_t superframes) {
        const uint32_t until = rig.transcript().last_superframe() + superframes;
        rig.run_until(
            [&] {
                for (const uint8_t id : busy) {
                    if (!Bk::node(rig.engine(), id).switch_outstanding) {
                        REQUIRE(rig.engine().select_channel(id, 0u) == CoreStatus::Ok);
                    }
                }
                return rig.transcript().last_superframe() >= until;
            },
            2u * superframes);
    };
    run(20u); // the loop is running before the other work exists
    const size_t mark = rig.transcript().lines.size();
    const uint32_t start = rig.transcript().last_superframe();
    REQUIRE(rig.engine().set_param(plain, 1u, 0u, 100) == CoreStatus::Ok);
    rig.install(kNewBp, 0u, {}); // the module is plugged in
    run(kHorizon);

    const std::vector<Line>& lines = rig.transcript().lines;
    uint32_t set_after = kHorizon;
    size_t switches = 0;
    for (size_t i = lines.size(); i-- > mark;) { // backwards: the first is kept
        const TranscriptEntry& e = lines[i].entry;
        if (e.opcode == omgp::OP_SET_PARAM) {
            set_after = e.superframe - start;
        }
        switches += e.opcode == omgp::OP_SELECT_CHANNEL ? 1u : 0u;
    }
    // One switch of each looping module at worst, one per superframe, and one other item.
    CHECK(set_after <= arm.modules + 2u);
    CHECK(rig.discovered_ids().size() == 2u + arm.modules);
    CHECK(switches >= kHorizon / 2u); // and the loop itself goes on
}

TEST_CASE(
    "#1571: an operation too dear for what is left of the superframe costs a looping module no "
    "switch [events][us4]") {
    // Red team, PR #1572 round 2. A standing event source takes the first item of every second
    // superframe, so the operation then meets the budget test. Only the ESTIMATE of its cost
    // differs between the arms. Before the fix the dear arm sent 100 switches for the cheap one's
    // 199 in 200 superframes: each refused operation cost the switch its slot too.
    constexpr uint32_t kHorizon = 60;
    size_t switches[2] = {};
    size_t params[2] = {};
    for (size_t arm = 0; arm < 2u; ++arm) {
        const uint64_t estimate = arm == 0u ? 1u : 900000u;
        constexpr uint8_t kParamBp = omgp::ADDR_backplane_min;
        constexpr uint8_t kLoopBp = kParamBp + 1u;
        constexpr uint8_t kSourceBp = kParamBp + 2u;
        Rig rig;
        const uint8_t plain = rig.bring_up(kParamBp);
        (void)rig.bring_up(kSourceBp);
        rig.install_switchable(kLoopBp, 1u);
        rig.run_until([&] { return rig.discovered_ids().size() == 3u; }, 400u);
        const uint8_t looper = rig.id_behind(kLoopBp);
        rig.arm(kSourceBp, 0xFFu, {event_of(omgp::EVT_FAULT_RAISED, 0xFFu, {0xE1u})});
        const size_t mark = rig.transcript().lines.size();
        const uint32_t until = rig.transcript().last_superframe() + kHorizon;
        rig.run_until(
            [&] {
                Bk::node(rig.engine(), plain).last_measured_duration_us = estimate;
                if (!Bk::node(rig.engine(), looper).switch_outstanding) {
                    REQUIRE(rig.engine().select_channel(looper, 0u) == CoreStatus::Ok);
                }
                (void)rig.engine().set_param(plain, 1u, 0u, 100u); // one is always waiting
                return rig.transcript().last_superframe() >= until;
            },
            2u * kHorizon);
        for (size_t i = mark; i < rig.transcript().lines.size(); ++i) {
            const uint8_t opcode = rig.transcript().lines[i].entry.opcode;
            switches[arm] += opcode == omgp::OP_SELECT_CHANNEL ? 1u : 0u;
            params[arm] += opcode == omgp::OP_SET_PARAM ? 1u : 0u;
        }
    }
    CAPTURE(switches[0], switches[1], params[0], params[1]);
    CHECK(switches[1] + 2u >= switches[0]);
    CHECK(params[1] >= kHorizon / 4u); // the operations are not held back for it
}

TEST_CASE("#1431/FR-010: a node id released and enrolled again owes no yield for the switch its "
          "previous enrolment was refused [events][us4]") {
    RefusalRig r;
    r.make_event_pending();
    r.select(r.refusing);
    // The event queued before the refusal is held undrained (an FR-026 fault) until the id has its
    // new enrolment, so a yield carried over from the old one would still have it to wait for.
    omgp::core::NodeRecord& ev_node = Bk::node(r.rig.engine(), r.event_node);
    ev_node.event_faulted = true;
    ev_node.event_fault_start_us = r.rig.now_us();
    r.run_until_refused_again();
    r.rig.install_vacant(kRefusingBp, 1u);
    r.rig.run_until([&] { return r.rig.id_behind(kRefusingBp) == 0u; }, 40u);
    r.rig.install_switchable(kRefusingBp, 1u);
    r.rig.run_until([&] { return r.rig.discovered_ids().size() == 3u; }, 400u);
    REQUIRE(r.rig.id_behind(kRefusingBp) == r.refusing); // the same id, a new enrolment
    REQUIRE(Bk::event_queued(r.rig.engine()) == 1u);
    const size_t mark = r.rig.transcript().lines.size();
    r.select(r.refusing);
    ev_node.event_faulted = false;
    r.run_until_sent(omgp::OP_GET_EVENT, r.event_node, mark);
    CHECK(r.index_of(omgp::OP_SELECT_CHANNEL, r.refusing, mark) <
          r.index_of(omgp::OP_GET_EVENT, r.event_node, mark));
}

namespace {

// `loopers` modules answer every switch ERR_BUSY and the application asks again at once. Once each
// has been refused twice, one event is armed behind another backplane.
struct Refill {
    uint32_t waited_sf = 0;    // from the poll that reported the event to its GET_EVENT
    size_t switches = 0;       // SELECT_CHANNELs between those two
    size_t most_per_node = 0;  // the most of them any ONE module had
    uint64_t delivered_us = 0; // from arming the event to its delivery
};

Refill event_behind_refill(uint8_t loopers) {
    Rig rig;
    const uint8_t event_node = rig.bring_up(kEventBp);
    uint8_t left = loopers;
    for (uint8_t addr = kRefusingBp; left > 0u; ++addr) {
        REQUIRE(addr <= omgp::ADDR_backplane_max);
        const uint8_t slots = left < omgp::LIMIT_max_slots_per_backplane
                                  ? left
                                  : static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
        rig.install_switchable(addr, slots, omgp::ERR_BUSY);
        left = static_cast<uint8_t>(left - slots);
    }
    rig.run_until_discovered(loopers + 1u, 6000u);
    size_t seen[256] = {};
    size_t read = rig.recorder().deliveries.size();
    const auto retry = [&] {
        for (; read < rig.recorder().deliveries.size(); ++read) {
            const LifecycleEvent ev = rig.recorder().deliveries[read].ev;
            if (ev.kind == LifecycleKind::ChannelSwitchRefused) {
                ++seen[ev.node_id];
                REQUIRE(rig.engine().select_channel(ev.node_id, 0u) == CoreStatus::Ok);
            }
        }
    };
    std::vector<uint8_t> loop;
    for (const uint8_t id : rig.discovered_ids()) {
        if (id != event_node) {
            loop.push_back(id);
            REQUIRE(rig.engine().select_channel(id, 0u) == CoreStatus::Ok);
        }
    }
    rig.run_until(
        [&] {
            if (read == rig.recorder().deliveries.size()) {
                return false; // nothing below can have changed
            }
            retry();
            for (const uint8_t id : loop) {
                if (seen[id] < 2u) {
                    return false;
                }
            }
            return true;
        },
        1000u);
    const size_t mark = rig.transcript().lines.size();
    const uint64_t armed_us = rig.now_us();
    rig.arm(kEventBp, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0u, {0xE1u})});
    rig.run_until(
        [&] {
            if (read == rig.recorder().deliveries.size()) {
                return false;
            }
            retry();
            return rig.recorder().events_of(event_node).size() == 1u;
        },
        1000u);
    Refill out;
    out.delivered_us = rig.recorder().events_of(event_node).front().at_us - armed_us;
    size_t per_node[256] = {};
    bool polled = false;
    uint32_t poll_sf = 0;
    for (size_t i = mark; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i].entry;
        if (!polled && e.opcode == omgp::OP_GET_STATUS && e.dst == kEventBp) {
            polled = true;
            poll_sf = e.superframe;
        } else if (polled && e.opcode == omgp::OP_SELECT_CHANNEL) {
            ++out.switches;
            ++per_node[e.node_id];
            out.most_per_node =
                per_node[e.node_id] > out.most_per_node ? per_node[e.node_id] : out.most_per_node;
        } else if (polled && e.opcode == omgp::OP_GET_EVENT && e.node_id == event_node) {
            out.waited_sf = e.superframe - poll_sf;
            return out;
        }
    }
    FAIL("no GET_EVENT for the armed event");
    return out;
}

} // namespace

TEST_CASE("#1431: an event that arrives during a refuse-and-retry loop waits behind at most ONE "
          "retry of each looping module [events][us4]") {
    // The refill stays bounded although a retry does not wait for a later event: a retry that goes
    // ahead of the event is refused with the event queued, so that module's next one waits for it.
    struct Arm {
        uint8_t loopers;
        uint32_t bound_sf;
    };
    // 111 is every other module id. The bound in superframes is one per looping module: a
    // superframe always admits one demand item, and at most one switch of each goes first.
    // Measured 2026-12-27: 1 behind 2 modules and 56 behind 111 (54 behind the burst of 111 first
    // switches in the #1112 case above).
    for (const Arm arm : {Arm{2u, 2u}, Arm{111u, 111u}}) {
        const Refill f = event_behind_refill(arm.loopers);
        INFO("loopers " << static_cast<unsigned>(arm.loopers) << ": waited " << f.waited_sf
                        << " superframes behind " << f.switches << " switches, at most "
                        << f.most_per_node << " of one module; delivered after " << f.delivered_us
                        << " us");
        CHECK(f.most_per_node <= 1u);
        CHECK(f.switches <= static_cast<size_t>(arm.loopers));
        CHECK(f.waited_sf <= arm.bound_sf);
    }
}

namespace {

struct RetryWait {
    uint32_t superframes = 0; // from the refused SELECT_CHANNEL to the retry's
    uint64_t us = 0;
    size_t drains = 0;   // GET_EVENTs between them
    size_t switches = 0; // other modules' SELECT_CHANNELs between them
};

// One module is refused while EVERY module of a full rig, itself included, has an event queued;
// the application retries at once. `detail` bytes per event, and `delay_us` more turnaround on
// every answer behind the event backplanes. With `switches`, every OTHER module is also asked to
// switch at that instant.
RetryWait retry_behind_events(size_t detail, uint64_t delay_us, bool switches) {
    constexpr uint8_t kOthers = 111;
    Rig rig;
    rig.install_switchable(kEventBp, 1u, omgp::ERR_BUSY);
    std::vector<uint8_t> bps;
    std::vector<uint8_t> slots;
    for (uint8_t left = kOthers, addr = kRefusingBp; left > 0u; ++addr) {
        const uint8_t n = left < omgp::LIMIT_max_slots_per_backplane
                              ? left
                              : static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
        bps.push_back(addr);
        slots.push_back(n);
        rig.install_populated(addr, n, 0u);
        left = static_cast<uint8_t>(left - n);
    }
    rig.run_until_discovered(kOthers + 1u, 6000u);
    const uint8_t refused = rig.id_behind(kEventBp);
    std::vector<ScriptedEvent> evs;
    for (size_t i = 0; detail > 0u && i < MockL3Node::kEventQueueCapacity; ++i) {
        evs.push_back(event_of(omgp::EVT_FAULT_RAISED, 0u, std::vector<uint8_t>(detail, 0x5Au)));
    }
    // MockL3Node holds eight events for an address: refilled every superframe, more than are
    // drained from one backplane in that time.
    const auto load = [&] {
        for (const uint8_t bp : bps) {
            rig.reload(bp);
            rig.node().set_answer_delay(bp, delay_us);
        }
    };
    for (size_t i = 0; i < bps.size(); ++i) {
        rig.install_populated(bps[i], slots[i], 0u, evs);
    }
    load();
    rig.run_superframes(20u); // the measured costs settle at what these answers take
    const size_t from = rig.transcript().lines.size();
    REQUIRE(rig.engine().select_channel(refused, 0u) == CoreStatus::Ok);
    rig.run_until(
        [&] { return rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, refused) == 1u; }, 20u);
    const std::vector<uint8_t> ids = rig.discovered_ids(); // no module leaves: checked at the end
    for (const uint8_t id : ids) {
        Bk::queue_drain(rig.engine(), id);
    }
    REQUIRE(Bk::event_queued(rig.engine()) == kOthers + 1u);
    size_t retries = 0; // SELECT_CHANNELs to `refused` after the first
    size_t counted = rig.transcript().lines.size();
    bool asked = false;
    uint32_t sf = rig.transcript().last_superframe();
    size_t seen = 0;
    rig.run_until(
        [&] {
            // Everything below changes only when a transaction or a superframe has been recorded.
            if (rig.transcript().lines.size() == seen && rig.transcript().last_superframe() == sf) {
                return false;
            }
            seen = rig.transcript().lines.size();
            if (!asked &&
                rig.recorder().count_for(LifecycleKind::ChannelSwitchRefused, refused) == 1u) {
                REQUIRE(rig.engine().select_channel(refused, 0u) == CoreStatus::Ok);
                asked = true;
                for (const uint8_t id : ids) {
                    if (switches && id != refused) {
                        REQUIRE(rig.engine().select_channel(id, 0u) == CoreStatus::Ok);
                    }
                }
            }
            if (rig.transcript().last_superframe() != sf) {
                sf = rig.transcript().last_superframe();
                load();
            }
            // Later events, without end: each of the others has another as soon as it is drained.
            // Not the refused module: with slow answers the others are all demoted (FR-028), so its
            // own later event would go ahead of theirs and end the wait early.
            for (const uint8_t id : ids) {
                if (id != refused) {
                    Bk::queue_drain(rig.engine(), id);
                }
            }
            for (; counted < seen; ++counted) {
                const TranscriptEntry& e = rig.transcript().lines[counted].entry;
                retries += e.opcode == omgp::OP_SELECT_CHANNEL && e.node_id == refused ? 1u : 0u;
            }
            return retries == 1u;
        },
        1000u);
    REQUIRE(rig.discovered_ids() == ids);
    RetryWait out;
    const Line* first = nullptr;
    for (size_t i = from; i < rig.transcript().lines.size(); ++i) {
        const Line& l = rig.transcript().lines[i];
        if (l.entry.opcode == omgp::OP_SELECT_CHANNEL && l.entry.node_id != refused) {
            ++out.switches;
        } else if (l.entry.opcode == omgp::OP_SELECT_CHANNEL) {
            if (first != nullptr) {
                out.superframes = l.entry.superframe - first->entry.superframe;
                out.us = l.at_us - first->at_us;
                return out;
            }
            first = &l;
        } else if (first != nullptr && l.entry.opcode == omgp::OP_GET_EVENT) {
            ++out.drains;
        }
    }
    FAIL("no retry");
    return out;
}

// Bounds in superframes: a superframe always admits one demand item, so 112 drains, the others' 111
// switches where there are any, and then the retry. The microseconds are reported, not asserted.
void check_longest_wait(size_t detail, uint64_t delay_us, bool switches, uint32_t bound_sf) {
    const RetryWait w = retry_behind_events(detail, delay_us, switches);
    INFO("the retry waited " << w.superframes << " superframes, " << w.us << " us, behind "
                             << w.drains << " event drains and " << w.switches << " switches");
    CHECK(w.drains == 112u); // one for each event queued at the refusal, none for a later one
    CHECK(w.switches == (switches ? 111u : 0u));
    CHECK(w.superframes <= bound_sf);
}

// As late as a trunk answer may start (trunk §9's T_resp), less two byte times so that it is late
// and not lost.
uint64_t slowest_answer_us() {
    return omgp::TRUNK_T_resp_us - omgp::TRUNK_T_turn_min_us - 2u * byte_us();
}

} // namespace

// Every module had an event queued at the refusal. One case per answer shape, because the mutation
// run gives a single case 20 s. Measured 2026-12-27: 56, 112, 113 and 224 superframes.
TEST_CASE("#1431: the retry's longest wait — empty answers [events][us4]") {
    check_longest_wait(0u, 0u, false, 113u);
}

TEST_CASE("#1431: the retry's longest wait — the longest answers [events][us4]") {
    check_longest_wait(kMaxEventDetailBytes, 0u, false, 113u);
}

TEST_CASE("#1431: the retry's longest wait — the longest and slowest answers [events][us4]") {
    check_longest_wait(kMaxEventDetailBytes, slowest_answer_us(), false, 113u);
}

TEST_CASE("#1431: the retry's longest wait — the longest and slowest answers, and a switch for "
          "every other module [events][us4]") {
    check_longest_wait(kMaxEventDetailBytes, slowest_answer_us(), true, 224u);
}

TEST_CASE("FR-026: a flooder is faulted by its run of 'more' answers, at the 256th, even while the "
          "FR-020 floor is engaged [events][us4]") {
    // #952 review round 6 [HIGH] 1. The floor spaces one node's drains two superframes apart
    // while non-event work is pending, which is the rate budget's own figure (4 per 8
    // superframes), and the rate fault needs a STRICT excess — so with the floor engaged it fires
    // only when a window happens to run a little over eight superframes and admit a fifth drain:
    // by accident, early, and against an HONEST node with a long backlog as readily as a flood.
    // The ratified signal (OPEN-QUESTIONS 2026-11-24, RATIFIED) is a RUN of N = 256 consecutive
    // GET_EVENT answers each reporting remaining_count > 0 (N = UINT8_MAX + 1: the most an honest
    // u8 remaining_count can announce, plus one). It fires on the 256th such answer, not before,
    // and drain spacing cannot disarm it.
    //
    // WRITTEN FIRST, RED at d01da52: the fault fires after a handful of drains (see the INFO line),
    // not at the 256th. The flooder is re-armed every eight superframes (MockL3Node holds only
    // kEventQueueCapacity events; the floor serves it four drains per eight, so its queue is
    // never empty and no EVT_NONE resets the run). The other module never answers IDENTIFY, so
    // non-event work stays pending and the floor stays engaged throughout.
    constexpr size_t kRun = static_cast<size_t>(UINT8_MAX) + 1u;
    constexpr uint32_t kHorizon = 520; // 2 x 256 superframes at one drain per two, plus slack
    Rig rig;
    const uint8_t flooder_bp = omgp::ADDR_backplane_min;
    const uint8_t stuck_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 14u);
    const std::vector<ScriptedEvent> flood = flood_script(false);
    rig.install(flooder_bp, 0xFFu, flood);
    rig.install_stuck(stuck_bp);
    size_t drains_at_first_fault = 0;
    uint32_t at_superframe = 0;
    for (uint32_t sf = 0; sf < kHorizon; ++sf) {
        rig.run_superframes(1u);
        if (sf % 8u == 7u) {
            rig.arm(flooder_bp, 0xFFu, flood);
        }
        if (drains_at_first_fault == 0 && rig.recorder().count(LifecycleKind::NodeEventFault) > 0) {
            drains_at_first_fault = rig.transcript().count(omgp::OP_GET_EVENT);
            at_superframe = sf;
        }
    }
    const size_t drains = rig.transcript().count(omgp::OP_GET_EVENT);
    size_t stuck_discovered = 0;
    for (const uint8_t id : rig.discovered_ids()) {
        if (Bk::node(rig.engine(), id).backplane_addr == stuck_bp) {
            ++stuck_discovered;
        }
    }
    INFO("first NodeEventFault after "
         << drains_at_first_fault << " GET_EVENTs (superframe " << at_superframe
         << "); total GET_EVENT=" << drains
         << ", NodeEventFault=" << rig.recorder().count(LifecycleKind::NodeEventFault)
         << ", stuck module discovered=" << stuck_discovered);
    // The rig is the one this case is about: the stuck module never reaches Discovered, so
    // non-event work is pending throughout, and the floor holds the flooder to about one drain per
    // two superframes (strict priority would be about one per superframe: ~600).
    REQUIRE(stuck_discovered == 0u);
    CHECK(drains <= (kHorizon / 2u) + 8u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeEventFault) >= 1u);
    CHECK(drains_at_first_fault == kRun); // the 256th answer, no earlier and no later
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u); // once per episode
}

TEST_CASE("FR-026: a node that answers a run of 'more' is reported NodeEventFault and stops being "
          "drained [events][us4]") {
    // spec FR-026 / research.md R-07's correction, as ruled 2026-11-24 (RATIFIED): a node that
    // answers kEventRunFaultThreshold consecutive GET_EVENTs each reporting more events pending
    // is reported faulted and MUST NOT have further events drained from it until the fault's hold
    // (kEventFaultHoldUs) has run out, which is reported too. Re-derived from the retired "over
    // the rate budget" case; every property it asserted that still exists is asserted here.
    //
    // SEEDED (stated, not claimed — CLAUDE.md rule 11): the node's run starts at N - 4 rather than
    // at zero, so the fault arrives on the fourth drain instead of the 256th. The count from zero
    // is demonstrated end to end, with the FR-020 floor engaged, by `FR-026: a flooder is faulted
    // by its run of 'more' answers, at the 256th ...`, and at the bare-engine boundary by the
    // run-length case below; this case exists for what happens AFTER the fault, and 256 drains
    // here would be priced against the mutation oracle's per-mutant timeout for nothing.
    constexpr size_t kSeedShort = 4;
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    Bk::node(rig.engine(), node).event_more_run =
        static_cast<uint16_t>(kEventRunFaultThreshold - kSeedShort);

    const std::vector<ScriptedEvent> flood = flood_script(false);
    REQUIRE(flood.size() > kSeedShort); // the backlog outlasts the fault
    rig.arm(bp, 0xFFu, flood);

    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeEventFault) == 1u; }, 60u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    const Delivery faulted = rig.recorder().first(LifecycleKind::NodeEventFault);
    CHECK(faulted.ev.node_id == node);
    CHECK(Bk::node(rig.engine(), node).event_faulted);
    // It took the run to get here: exactly the four drains the seed left, no more and no fewer.
    const size_t drained_by_fault = rig.recorder().events_of(node).size();
    CHECK(drained_by_fault == kSeedShort);
    // What happens DURING and AT THE END of the hold is asserted in the next case, on one walk of
    // the 512-superframe hold rather than three (the mutation oracle's per-mutant timeout prices
    // each).
}

// FR-026's hold scales with its run trigger (docs/OPEN-QUESTIONS.md 2026-11-25, RATIFIED): the hold
// is 2 x kEventRunFaultThreshold superframes (the FR-020 floor's drain spacing x the run) = 512,
// the time the node took to earn the fault. Stated here from the ruling, NOT read from
// kEventFaultHold*, so these cases fail for a constant that drifts in either direction. Red team
// round 9 [HIGH]: at the old 8-superframe hold a flooder kept 98.5 % of its share (302 drains, 1
// fault, ~4 suppressed in 600 superframes).
constexpr uint64_t kRatifiedHoldSuperframes = 2u * static_cast<uint64_t>(UINT8_MAX + 1u);
constexpr uint64_t kRatifiedHoldUs =
    kRatifiedHoldSuperframes * static_cast<uint64_t>(omgp::TRUNK_T_poll_us);

TEST_CASE("FR-026: the fault's hold is 512 superframes: a faulted node is silent, kept and polled "
          "for all of it, then released at exactly that and drained again [events][us4]") {
    // WRITTEN FIRST, RED at f87fef7 (hold 8 superframes; the duty half RED as 171 GET_EVENTs inside
    // the hold). Seeded run as in the case above (stated, not claimed): the fault arrives on the
    // fourth drain; the full count from zero is the case `FR-026: a flooder is faulted by its run
    // of 'more' answers, at the 256th`. ONE walk of the hold carries every property the hold has —
    // the half-hold, hold-ending and duty assertions that used to be three separate walks (one of
    // them 1100 superframes) are here, unchanged, in order; the FR-020 floor is engaged throughout
    // (a stuck module keeps non-event work pending), as the duty case it replaces had it.
    constexpr size_t kSeedShort = 4;
    constexpr uint64_t kTick = static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t stuck_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 14u);
    const uint8_t node = rig.bring_up(bp);
    rig.install_stuck(stuck_bp);
    Bk::node(rig.engine(), node).event_more_run =
        static_cast<uint16_t>(kEventRunFaultThreshold - kSeedShort);
    rig.arm(bp, 0xFFu, flood_script(false));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeEventFault) == 1u; }, 60u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    const Delivery faulted = rig.recorder().first(LifecycleKind::NodeEventFault);
    const size_t drained_by_fault = rig.recorder().events_of(node).size();

    // Half a hold after the fault: still faulted, not addressed once in between, one report only,
    // the backlog kept (FR-026 suspends draining, it does not abandon the queue), and its
    // backplane's own status poll never stops (FR-002/FR-028).
    while (rig.now_us() < faulted.at_us + kRatifiedHoldUs / 2u) {
        rig.run_superframes(1u);
    }
    CHECK(Bk::node(rig.engine(), node).event_faulted);
    CHECK(rig.transcript().count_between(omgp::OP_GET_EVENT, node, faulted.at_us, rig.now_us()) ==
          0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    CHECK(rig.recorder().events_of(node).size() == drained_by_fault);
    CHECK(Bk::event_queued(rig.engine()) >= 1u);
    const size_t polls_before = rig.transcript().count_for(omgp::OP_GET_STATUS, bp);
    rig.run_superframes(4u);
    CHECK(rig.transcript().count_for(omgp::OP_GET_STATUS, bp) > polls_before);

    // One superframe short of the hold (plus the tick's own granularity): still faulted, silent.
    const uint64_t almost = faulted.at_us + kRatifiedHoldUs - 2u * kTick;
    while (rig.now_us() < almost) {
        rig.run_superframes(1u);
    }
    CHECK(Bk::node(rig.engine(), node).event_faulted);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFaultCleared) == 0u);
    const size_t inside =
        rig.transcript().count_between(omgp::OP_GET_EVENT, node, faulted.at_us, rig.now_us());
    INFO("GET_EVENTs addressed to the faulted node inside the hold: " << inside);
    CHECK(inside == 0u);

    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeEventFaultCleared) == 1u; },
                  40u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeEventFaultCleared) == 1u);
    const Delivery cleared = rig.recorder().first(LifecycleKind::NodeEventFaultCleared);
    const uint64_t held = cleared.at_us - faulted.at_us;
    INFO("held " << held << " us; ratified hold " << kRatifiedHoldUs << " us");
    CHECK(held >= kRatifiedHoldUs);              // not a superframe early
    CHECK(held <= kRatifiedHoldUs + 2u * kTick); // and not a tick late
    CHECK(cleared.ev.node_id == node);
    CHECK_FALSE(Bk::node(rig.engine(), node).event_faulted);
    CHECK(cleared.at_us - faulted.at_us >= kEventFaultHoldUs);

    // Draining resumes, the suspended events are delivered after all (the fault is not a
    // permanent ban), and each report was made exactly once.
    rig.run_until([&] { return rig.recorder().events_of(node).size() > drained_by_fault; }, 60u);
    CHECK(rig.recorder().events_of(node).size() > drained_by_fault);
    CHECK(rig.transcript().count_between(omgp::OP_GET_EVENT, node, cleared.at_us, rig.now_us()) >=
          1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFaultCleared) == 1u);
}

TEST_CASE("FR-026/#1347: a slot flap does not shed the hold: a faulted module whose slot is "
          "reported empty, or shrunk away, for one poll is not drained again until its hold has "
          "run out [events][us4]") {
    // Ruling R3 (maintainer, 2026-12-22; docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core
    // backlog", item 9): the hold is keyed to (backplane, slot). ONE walk of the 512-superframe
    // hold carries both release paths, each on a backplane of its own and asserted separately
    // (a walk is priced against the mutation oracle's per-mutant timeout, as in the case above):
    // `emptied` reports its slot unoccupied, `shrunk` reports slot_count 0. A third backplane's
    // module is never faulted and must go on being drained while the other two are held.
    //
    // The flap is arranged so that the two modules come back with EACH OTHER'S node ids (FR-010's
    // first fit, `shrunk` re-occupied first), so a hold that followed the id would carry the wrong
    // start time. SEEDED run, as in the two cases above (stated, not claimed).
    constexpr size_t kSeedShort = 4;
    constexpr uint64_t kTick = static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
    const uint8_t emptied = omgp::ADDR_backplane_min;
    const uint8_t shrunk = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const uint8_t honest = static_cast<uint8_t>(omgp::ADDR_backplane_min + 2u);
    Rig rig;
    const uint8_t emptied_was = rig.bring_up(emptied);
    const uint8_t shrunk_was = rig.bring_up(shrunk);
    const uint8_t honest_id = rig.bring_up(honest);

    // Fault `emptied` first, then `shrunk`, so that the two holds have different start times.
    const auto fault = [&](uint8_t bp, uint8_t id) {
        Bk::node(rig.engine(), id).event_more_run =
            static_cast<uint16_t>(kEventRunFaultThreshold - kSeedShort);
        rig.arm(bp, 0xFFu, flood_script(false));
        rig.run_until(
            [&] { return rig.recorder().count_for(LifecycleKind::NodeEventFault, id) == 1u; }, 60u);
        return Bk::node(rig.engine(), id).event_fault_start_us;
    };
    const uint64_t emptied_start = fault(emptied, emptied_was);
    const uint64_t shrunk_start = fault(shrunk, shrunk_was);
    REQUIRE(emptied_start < shrunk_start);

    // The flap: each slot is gone for a slot-map poll, then back, its module still flooding.
    rig.install_vacant(emptied, 1u);
    rig.install_vacant(shrunk, 0u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 2u; }, 20u);
    REQUIRE(rig.id_behind(emptied) == 0u);
    REQUIRE(rig.id_behind(shrunk) == 0u);
    rig.arm(shrunk, 0xFFu, flood_script(false));
    rig.run_until([&] { return rig.id_behind(shrunk) != 0u; }, 20u);
    rig.arm(emptied, 0xFFu, flood_script(false));
    rig.run_until([&] { return rig.discovered_ids().size() == 3u; }, 60u);
    const uint64_t back_us = rig.now_us();
    const uint8_t emptied_id = rig.id_behind(emptied);
    const uint8_t shrunk_id = rig.id_behind(shrunk);
    REQUIRE(emptied_id == shrunk_was);
    REQUIRE(shrunk_id == emptied_was);
    REQUIRE(back_us < emptied_start + kRatifiedHoldUs / 2u); // the flap fits well inside the hold

    // Rediscovered, and each still held from its OWN fault's instant.
    CHECK(Bk::node(rig.engine(), emptied_id).event_faulted);
    CHECK(Bk::node(rig.engine(), emptied_id).event_fault_start_us == emptied_start);
    CHECK(Bk::node(rig.engine(), shrunk_id).event_faulted);
    CHECK(Bk::node(rig.engine(), shrunk_id).event_fault_start_us == shrunk_start);

    // A module behind another backplane is not held: its event arrives while both holds stand.
    rig.arm(honest, 1u, {event_of(omgp::EVT_FAULT_RAISED, 0, {0x5Au})});
    rig.run_until([&] { return rig.recorder().events_of(honest_id).size() == 1u; }, 60u);
    REQUIRE(rig.now_us() < emptied_start + kRatifiedHoldUs);

    // Walk both holds out, and a few superframes past them so that draining has resumed.
    while (rig.now_us() < shrunk_start + kRatifiedHoldUs + 20u * kTick) {
        rig.run_superframes(1u);
    }
    // The instant the first GET_EVENT addressed to `id` after the FLAP went out: measured from the
    // second fault, since a node discovered before `back_us` was already drainable then.
    const auto drained_again_us = [&](uint8_t id) {
        for (const Line& l : rig.transcript().lines) {
            if (l.entry.opcode == omgp::OP_GET_EVENT && l.entry.node_id == id &&
                l.at_us > shrunk_start) {
                return l.at_us;
            }
        }
        return uint64_t{0};
    };
    const uint64_t emptied_again = drained_again_us(emptied_id);
    const uint64_t shrunk_again = drained_again_us(shrunk_id);
    INFO("rediscovered by " << back_us << " us; `emptied` faulted at " << emptied_start
                            << ", drained again at " << emptied_again << "; `shrunk` faulted at "
                            << shrunk_start << ", drained again at " << shrunk_again
                            << "; ratified hold " << kRatifiedHoldUs << " us");
    CHECK(emptied_again >= emptied_start + kRatifiedHoldUs);
    CHECK(emptied_again <= emptied_start + kRatifiedHoldUs + 20u * kTick); // resumed, not banned
    CHECK(shrunk_again >= shrunk_start + kRatifiedHoldUs);
    CHECK(shrunk_again <= shrunk_start + kRatifiedHoldUs + 20u * kTick);

    // One fault and one clear per EPISODE, whatever the slot did in between.
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 2u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFaultCleared) == 2u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeEventFaultCleared, emptied_id) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeEventFaultCleared, shrunk_id) == 1u);
}

TEST_CASE("CLAUDE.md rule 7: a reserved or user-defined event type is passed through "
          "uninterpreted [events][us4]") {
    // protocol-l3 §3.4 allocates PARAM_CHANGED_LOCALLY (reserved in v1) and the whole
    // USER_DEFINED range. core/ interprets none of them: each is delivered as a plain ModuleEvent
    // carrying the type verbatim, with no per-type branch, no node fault and no effect on the
    // node's enrolment.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    const std::vector<ScriptedEvent> scripted = {
        event_of(omgp::EVT_PARAM_CHANGED_LOCALLY, 3, {0x01}),
        event_of(omgp::EVT_USER_DEFINED_MIN, 2, {0x02, 0x03}),
        event_of(static_cast<uint8_t>(omgp::EVT_USER_DEFINED_MIN + 7u), 1, {}),
        event_of(omgp::EVT_USER_DEFINED_MAX, 0, {0x04})};
    rig.arm(bp, static_cast<uint8_t>(scripted.size()), scripted);
    rig.run_until([&] { return rig.recorder().events_of(node).size() == scripted.size(); }, 60u);

    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == scripted.size());
    for (size_t i = 0; i < scripted.size(); ++i) {
        INFO("delivery " << i << " type " << static_cast<unsigned>(events[i].ev.module_event_type));
        CHECK(events[i].ev.module_event_type == scripted[i].event_type);
    }
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 0u);
    CHECK(rig.engine().discovery_state(node) == DiscoveryState::Discovered);
    // The next superframe still runs: an unknown type is not fatal (rule 7).
    const uint32_t before = Bk::superframe(rig.engine());
    rig.run_superframes(2u);
    CHECK(Bk::superframe(rig.engine()) > before);

    SECTION("an UNALLOCATED code never reaches core/ at all — the L3 codec refuses it") {
        // Where this host's forward compatibility is narrower than rule 7's "ignored" would
        // allow, stated rather than left to be discovered: l3::decode_get_event_resp (and the
        // encoder, so MockL3Node cannot script one either) refuses an event_type outside §3.4's
        // own set, so an unallocated 0x05..0xEF code is ignored one layer BELOW core/ instead of
        // being delivered verbatim. Asserted here so a later l3/ change that widens the codec
        // shows up as this file's business too (docs/OPEN-QUESTIONS.md 2026-11-23).
        omgp::l3::GetEventResp resp{};
        resp.event_type = 0x05u;
        resp.remaining_count = 0;
        resp.detail.data = nullptr;
        resp.detail.len = 0;
        uint8_t buf[omgp::LIMIT_max_l3_payload] = {};
        size_t written = 0;
        CHECK(omgp::l3::encode_get_event_resp(resp, buf, sizeof buf, written) ==
              omgp::l3::Status::OutOfRange);
        const uint8_t wire[2] = {0x05u, 0x00u};
        omgp::l3::GetEventResp decoded{};
        CHECK(omgp::l3::decode_get_event_resp(wire, sizeof wire, decoded) ==
              omgp::l3::Status::OutOfRange);
    }
}

TEST_CASE("FR-016: detail is delivered verbatim and survives to drain_callbacks() "
          "[events][us4]") {
    // l3::GetEventResp::detail is a view into link::Master's receive buffer, valid only until the
    // next poll() (link/master.hpp:16-23), while a queued ModuleEvent is delivered arbitrarily
    // later (FR-021). This case holds the drain back for several superframes — many poll() calls,
    // and several more transactions through that same buffer — and then compares the bytes.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    const std::vector<uint8_t> big = max_detail();
    // bring_up() already delivered this node's NodeDiscovered; this case's subject starts here.
    rig.engine().drain_callbacks();
    rig.recorder().deliveries.clear();

    rig.set_drain_each_step(false);
    const std::vector<ScriptedEvent> two = {event_of(omgp::EVT_FAULT_RAISED, 1, big),
                                            event_of(omgp::EVT_FAULT_CLEARED, 0, {})};
    rig.arm(bp, 2, two);
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_GET_EVENT, node) >= 2u; }, 60u);
    // Nothing has been delivered yet (FR-021): run_superframe() enqueues only.
    REQUIRE(rig.recorder().deliveries.empty());
    rig.run_superframes(6u);
    rig.engine().drain_callbacks();

    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == 2u);
    REQUIRE(events[0].detail_len == big.size());
    for (size_t i = 0; i < big.size(); ++i) {
        INFO("detail byte " << i);
        CHECK(events[0].detail[i] == big[i]);
    }
    // An empty detail is delivered as an empty detail, not as a dangling pointer.
    CHECK(events[1].detail_len == 0u);
    CHECK(events[1].ev.module_event_detail == nullptr);
    CHECK(rig.engine().dropped_deliveries() == 0u);
}

TEST_CASE("FR-021: no event is delivered from inside run_superframe() [events][us4]") {
    // data-model.md §8a / R-04: run_superframe() enqueues, and only drain_callbacks() calls back.
    // The whole drain runs with no drain_callbacks() call at all.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.engine().drain_callbacks();
    rig.recorder().deliveries.clear();

    rig.set_drain_each_step(false);
    rig.arm(bp, 3,
            {event_of(omgp::EVT_FAULT_RAISED, 2, {0x21}), event_of(omgp::EVT_FAULT_CLEARED, 1, {}),
             event_of(omgp::EVT_CHANNEL_SETTLED, 0, {0x05, 0x06})});
    // Until the third drain has been ANSWERED, not merely issued: the transcript records a
    // request at issue time, and the answer this case is about arrives a step or two later.
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_GET_EVENT, node) >= 3u; }, 60u);
    rig.run_superframes(2u);

    CHECK(rig.recorder().deliveries.empty());
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().events_of(node).size() == 3u);
}

TEST_CASE("AS1/FR-020/SC-002: the bound holds while a 40-operation parameter burst competes for "
          "the same budget [events][us4][concurrent-load]") {
    // SC-002's own "including scenarios with concurrent parameter-set traffic", and FR-020's
    // reason for existing: the event drain is scheduled ahead of the parameter operations already
    // queued, so the latency bound holds on a loaded schedule and not only on an idle one.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    for (int i = 0; i < 40; ++i) {
        REQUIRE(rig.engine().set_param(node, static_cast<uint8_t>(i), 0, 1) == CoreStatus::Ok);
    }
    rig.arm(bp, 1, {event_of(omgp::EVT_FAULT_RAISED, 0, {0x77})});
    const uint64_t armed_us = rig.now_us();
    const size_t params_before = rig.transcript().count(omgp::OP_SET_PARAM);

    rig.run_until([&] { return rig.recorder().events_of(node).size() == 1u; }, 60u);
    const std::vector<Delivery> events = rig.recorder().events_of(node);
    REQUIRE(events.size() == 1u);
    INFO("delivered at " << events[0].at_us << ", armed at " << armed_us << ", bound "
                         << sc002_bound_us());
    CHECK(events[0].at_us - armed_us <= sc002_bound_us());
    // The burst really was in flight — the bound was met under load, not after it drained.
    CHECK(rig.transcript().count(omgp::OP_SET_PARAM) > params_before);
    CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) == 1u);
}

TEST_CASE("trunk §8: an ERROR answer to a GET_EVENT delivers nothing and is retried from the next "
          "poll [events][us4]") {
    // trunk §8 MANDATES ERR_BUSY from a bridge whose module bus is not ready, so an ERROR is the
    // common first answer to a bridged request, not a corner. Nothing is delivered, no node is
    // faulted, and the node is offered again by the next status poll that still reports a count —
    // never re-queued on the spot, which is what would let a permanently-refusing node hold the
    // event ring (drained first, FR-020) against every other node's events.
    // Declared before the rig so the script outlives the MockL3Node that points at it.
    std::vector<L3Step> steps;
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    // A StatusStep reporting events pending, with an ErrorStep behind it. An ErrorStep is a
    // MockL3Node wildcard taken by the first request of any class that reaches it in script
    // order — the GET_STATUS takes the status step, so the GET_EVENT takes the error, and from
    // then on the Event class (which has no step of its own kind) keeps answering from that same
    // wildcard while the Status class answers from its own last step (its steady state).
    steps.push_back(L3Step::of(StatusStep{error_case_status()}));
    steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY}));
    rig.node().set_script(bp, steps.data(), steps.size());
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_GET_EVENT, node) >= 1u; }, 40u);
    const size_t drains_before = rig.transcript().count_for(omgp::OP_GET_EVENT, node);
    const size_t polls_before = rig.transcript().count_for(omgp::OP_GET_STATUS, bp);
    rig.run_superframes(8u);

    // It asked, it was refused, and nothing was delivered or charged for it.
    CHECK(drains_before >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 0u);
    CHECK(rig.engine().discovery_state(node) == DiscoveryState::Discovered);
    // Re-offered by the polls that re-report the count, never re-queued on the spot: the drains
    // stay bounded by the status polls rather than taking a demand slot every superframe.
    const size_t drains = rig.transcript().count_for(omgp::OP_GET_EVENT, node) - drains_before;
    const size_t polls = rig.transcript().count_for(omgp::OP_GET_STATUS, bp) - polls_before;
    INFO(drains << " drains against " << polls << " status polls");
    CHECK(drains <= polls + 1u);
    // The schedule keeps running: an ERROR is an answer, not a stall.
    const uint32_t before = Bk::superframe(rig.engine());
    rig.run_superframes(2u);
    CHECK(Bk::superframe(rig.engine()) > before);
}

TEST_CASE("CLAUDE.md rule 5: the event path allocates nothing [events][us4]") {
    // rule 5 for the embedded path: detection, the K=1 drain, the detail copy into the engine's
    // own arena, the run counter and the flood fault all run inside the counting heap guard. The
    // test's own instruments are detached or reserved first — the guard counts every allocation
    // on the thread, and a std::vector growing inside it would be charged to core/.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    // SEEDED (rule 11): the run starts at N - 4 so the fault is raised on the fourth drain, inside
    // the scope; from zero it needs kEventRunFaultThreshold drains, which this case's few dozen
    // steps cannot reach. The count from zero is the flooder case's, not this one's.
    Bk::node(rig.engine(), node).event_more_run =
        static_cast<uint16_t>(kEventRunFaultThreshold - 4u);
    rig.arm(bp, 0xFFu, flood_script(true));
    rig.set_drain_each_step(false);
    rig.detach_transcript();
    rig.recorder().deliveries.reserve(rig.recorder().deliveries.size() + 1024u);

    // Fewer than one fault hold of simulated time, so a flood fault raised inside the scope is
    // still in force when it closes — the state the last two checks below read.
    const int steps = static_cast<int>((kEventFaultHoldUs / byte_us()) - 100u);
    HEAP_FREE_SCOPE({
        for (int i = 0; i < steps; ++i) {
            rig.step_bare();
        }
        rig.engine().drain_callbacks(32);
    });
    // The guard would pass vacuously if nothing had happened: this ran the whole path, including
    // the flood fault.
    CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    CHECK(Bk::node(rig.engine(), node).event_faulted);
}

// =================================================================================================
// Mutation-kill cases (tools/mutate.sh gate on the T039 diff, Refs #710).
//
// WHAT THESE ARE: white-box cases that call the engine's own private steps through
// CoreEngineTestSeam on a bare engine, so that each boundary the rig-level cases above cross only
// by luck is crossed on purpose. They are an oracle for the arithmetic and comparison boundaries of
// the event path (the sweep cursor, the detail arena, the FR-026 window) and for NOTHING at message
// level — that stays the cases above. Every expectation is stated in terms of the spec constant or
// the structure it comes from, never a number copied from the implementation.
// =================================================================================================

namespace {

namespace l3 = omgp::l3;

// A wire on which every request is answered at once by an empty frame with its own seq. For the
// cases that discard each answer and only need the transaction over (Bare::finish_transaction()):
// MockL3Node decodes the request and composes an L3 answer, which is most of such a case's time.
class AckWire final : public omgp::link::ByteWire {
  public:
    explicit AckWire(omgp::Clock& clock) : clock_(clock) {}
    uint64_t transmit(const uint8_t* bytes, size_t n, uint64_t now_us) override {
        // trunk §4: FLAG, DST, SRC, CTRL. The addresses here and CTRL (seq << 4) need no stuffing.
        answer_ = &answers()[bytes[3] >> 4];
        sent_ = 0;
        start_us_ = now_us + n * byte_us() + omgp::TRUNK_T_turn_min_us;
        return now_us + n * byte_us();
    }
    bool receive(uint8_t& byte, uint64_t& start_us) override {
        if (answer_ == nullptr || sent_ == answer_->len || start_us_ > clock_.now_us()) {
            return false;
        }
        byte = answer_->bytes[sent_++];
        start_us = start_us_;
        start_us_ += byte_us();
        return true;
    }
    uint32_t bit_rate() const override {
        return omgp::TRUNK_bit_rate;
    }
    void set_bit_rate(uint32_t) override {}

  private:
    struct Answer {
        uint8_t bytes[omgp::link::kMaxWire] = {};
        size_t len = 0;
    };
    static const std::array<Answer, 16>& answers() { // one per seq, from the first backplane
        static const std::array<Answer, 16> table = [] {
            std::array<Answer, 16> t{};
            for (size_t seq = 0; seq < t.size(); ++seq) {
                omgp::link::FrameFields f{};
                f.dst = omgp::ADDR_host;
                f.src = omgp::ADDR_backplane_min;
                f.response = true;
                f.seq = static_cast<uint8_t>(seq);
                REQUIRE(omgp::link::encode_frame(f, t[seq].bytes, sizeof t[seq].bytes,
                                                 t[seq].len) == omgp::link::Status::Ok);
            }
            return t;
        }();
        return table;
    }
    omgp::Clock& clock_;
    const Answer* answer_ = nullptr;
    size_t sent_ = 0;
    uint64_t start_us_ = 0;
};

// A bare engine: no scripts, no superframe run. Modules are placed straight into the node table.
class Bare {
  public:
    enum class Wire { Mock, Ack };
    explicit Bare(Wire wire = Wire::Mock) : node_(clock_), ack_(clock_) {
        omgp::link::ByteWire& w = wire == Wire::Mock ? static_cast<omgp::link::ByteWire&>(node_)
                                                     : static_cast<omgp::link::ByteWire&>(ack_);
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(w, clock_, omgp::ADDR_host, callbacks_);
    }
    CoreEngine& engine() {
        return *engine_;
    }
    Recorder& recorder() {
        return recorder_;
    }
    void module(uint8_t id, uint8_t backplane_addr,
                DiscoveryState state = DiscoveryState::Discovered) {
        omgp::core::NodeRecord& n = Bk::node(*engine_, id);
        n.in_use = true;
        n.backplane_addr = backplane_addr;
        n.discovery = state;
    }
    // `step_us`: how far time moves between two looks at the wire. A longer one is for a case that
    // only needs the transaction over, not when.
    void finish_transaction(uint64_t step_us = byte_us()) {
        do {
            now_us_ += step_us;
            node_.advance_to(now_us_);
        } while (Bk::wire_busy_after_poll(*engine_, now_us_));
    }
    uint64_t now_us() const {
        return now_us_;
    }
    // The engine's own queue, which `sweep`/`queue_drain` push to, as a node-id list in order.
    std::vector<uint8_t> queued() {
        std::vector<uint8_t> out;
        const size_t n = Bk::event_queued(*engine_);
        // Read by popping through drain is not possible without issuing; the head is enough for
        // every case here (each queues at most one item before asserting).
        if (n > 0) {
            out.push_back(Bk::queue_head(*engine_));
        }
        return out;
    }

  private:
    uint64_t now_us_ = 0;
    FakeClock clock_;
    MockL3Node node_;
    AckWire ack_;
    Recorder recorder_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
};

// One L3 message as link::Master would hand it up. The buffer is filled with a guard byte so a
// read PAST the message — which a view into link::Master's buffer permits — is detectable.
struct Msg {
    uint8_t buf[128];
    omgp::link::MasterEvent ev{};
};

void build_msg(Msg& m, uint8_t opcode, uint8_t node_id, const uint8_t* payload, size_t plen) {
    std::memset(m.buf, 0xEE, sizeof m.buf);
    l3::Header h{};
    h.opcode = opcode;
    h.node_id = node_id;
    h.seq = 0;
    h.flags = omgp::FLAG_response;
    h.payload_len = static_cast<uint8_t>(plen);
    size_t w = 0;
    REQUIRE(l3::encode_header(h, m.buf, sizeof m.buf, w) == l3::Status::Ok);
    if (plen > 0) {
        std::memcpy(m.buf + w, payload, plen);
    }
    m.ev.kind = omgp::link::MasterEvent::Answered;
    m.ev.response = {};
    m.ev.response.payload = m.buf;
    m.ev.response.len = static_cast<uint8_t>(w + plen);
}

void status_msg(Msg& m, uint8_t node_id, uint8_t pending) {
    l3::StatusBlock b{};
    b.state = omgp::STATE_READY;
    b.event_pending = pending;
    uint8_t p[16];
    size_t w = 0;
    REQUIRE(l3::encode_status_block(b, p, sizeof p, w) == l3::Status::Ok);
    build_msg(m, omgp::OP_GET_STATUS, node_id, p, w);
}

void event_msg(Msg& m, uint8_t node_id, uint8_t remaining, const std::vector<uint8_t>& detail) {
    l3::GetEventResp r{};
    r.event_type = omgp::EVT_FAULT_RAISED;
    r.remaining_count = remaining;
    r.detail.data = detail.empty() ? nullptr : detail.data();
    r.detail.len = static_cast<uint8_t>(detail.size());
    uint8_t p[96];
    size_t w = 0;
    REQUIRE(l3::encode_get_event_resp(r, p, sizeof p, w) == l3::Status::Ok);
    build_msg(m, omgp::OP_GET_EVENT, node_id, p, w);
}

constexpr uint8_t kBp = omgp::ADDR_backplane_min;
constexpr uint8_t kMin = omgp::ADDR_module_min;
constexpr uint8_t kMax = omgp::ADDR_module_max;

// One sweep step over `modules` (all Discovered behind `kBp`) from `cursor`: the module it queued
// (0 when none) and the cursor it left.
struct SweepResult {
    uint8_t queued;
    uint8_t cursor;
};
SweepResult sweep_from(uint8_t cursor, const std::vector<uint8_t>& modules) {
    Bare b;
    for (const uint8_t id : modules) {
        b.module(id, kBp);
    }
    Bk::backplane(b.engine(), kBp).event_sweep_next_id = cursor;
    Bk::sweep(b.engine(), kBp);
    const std::vector<uint8_t> q = b.queued();
    return SweepResult{q.empty() ? uint8_t{0} : q[0],
                       Bk::backplane(b.engine(), kBp).event_sweep_next_id};
}

} // namespace

TEST_CASE("FR-015 attribution: the sweep resumes at its cursor, wraps once, and leaves the cursor "
          "one past the module it queued [events][us4][mutation]") {
    // The cursor is the rotation's only state; each expectation below is the rotation's own
    // definition ("the first Discovered module from the cursor, wrapping once; the cursor then
    // names the id after it, wrapping at the span's end").
    SECTION(
        "a cursor mid-span picks the next Discovered module at or after it, not an earlier one") {
        const SweepResult r = sweep_from(0x50, {0x20, 0x60});
        CHECK(r.queued == 0x60);
        CHECK(r.cursor == 0x61);
    }
    SECTION("a cursor past every Discovered module wraps to the first one") {
        const SweepResult r = sweep_from(0x50, {0x20, 0x40});
        CHECK(r.queued == 0x20);
        CHECK(r.cursor == 0x21);
    }
    SECTION("a cursor on the span's last id is a real position, not an out-of-span restart") {
        const SweepResult r = sweep_from(kMax, {kMin, kMax});
        CHECK(r.queued == kMax);
        CHECK(r.cursor == kMin); // one past the last id wraps to the first
    }
    SECTION("a cursor on the span's first id starts there") {
        const SweepResult r = sweep_from(kMin, {kMin, 0x30});
        CHECK(r.queued == kMin);
        CHECK(r.cursor == kMin + 1u);
    }
    SECTION("a cursor below the span restarts at the first id") {
        const SweepResult r = sweep_from(0x00, {kMin, 0x30});
        CHECK(r.queued == kMin);
        CHECK(r.cursor == kMin + 1u);
    }
    SECTION("a cursor above the span restarts at the first id") {
        const SweepResult r = sweep_from(0xFF, {kMin, 0x30});
        CHECK(r.queued == kMin);
        CHECK(r.cursor == kMin + 1u);
    }
    SECTION("the module found several steps past the cursor is queued, and the cursor follows it") {
        const SweepResult r = sweep_from(kMin, {0x12});
        CHECK(r.queued == 0x12);
        CHECK(r.cursor == 0x13);
    }
    SECTION("the last id in the span, found by walking to it, leaves the cursor wrapped") {
        const SweepResult r = sweep_from(0x70, {kMax});
        CHECK(r.queued == kMax);
        CHECK(r.cursor == kMin);
    }
    SECTION("no Discovered module behind the backplane queues nothing and leaves the cursor") {
        const SweepResult r = sweep_from(0x40, {});
        CHECK(r.queued == 0);
        CHECK(r.cursor == 0x40);
    }
}

TEST_CASE("FR-015 attribution: a status poll's count sweeps the polled backplane, and only that "
          "one [events][us4][mutation]") {
    Msg m;
    SECTION("a poll that names a Discovered MODULE queues that module's drain") {
        Bare b;
        b.module(0x20, kBp);
        status_msg(m, 0x20, 1);
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_status(b.engine(), m.ev, 0);
        REQUIRE(Bk::event_queued(b.engine()) == 1);
        CHECK(Bk::queue_head(b.engine()) == 0x20);
    }
    SECTION("a poll that names a module not yet Discovered queues nothing") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Identifying);
        status_msg(m, 0x20, 1);
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_status(b.engine(), m.ev, 0);
        CHECK(Bk::event_queued(b.engine()) == 0);
    }
    SECTION("a poll that names a module with no table entry queues nothing") {
        Bare b;
        status_msg(m, 0x20, 1);
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_status(b.engine(), m.ev, 0);
        CHECK(Bk::event_queued(b.engine()) == 0);
    }
    SECTION("a poll of a backplane advances THAT backplane's cursor and no other's") {
        Bare b;
        const uint8_t other = kBp + 2u;
        b.module(0x20, other);
        status_msg(m, 0, 1); // node id 0 is not a module: the count is a backplane summary
        Bk::set_tx(b.engine(), other, 0);
        Bk::on_status(b.engine(), m.ev, 0);
        REQUIRE(Bk::event_queued(b.engine()) == 1);
        CHECK(Bk::queue_head(b.engine()) == 0x20);
        CHECK(Bk::backplane(b.engine(), other).event_sweep_next_id == 0x21);
        CHECK(Bk::backplane(b.engine(), kBp).event_sweep_next_id == kMin); // untouched
    }
}

TEST_CASE("FR-025/FR-026: the drain loop drops what is gone and keeps what is faulted "
          "[events][us4][mutation]") {
    SECTION("an item whose node left Discovered is dropped and its pending flag cleared") {
        Bare b;
        b.module(0x20, kBp);
        Bk::queue_drain(b.engine(), 0x20);
        REQUIRE(Bk::event_queued(b.engine()) == 1);
        REQUIRE(Bk::node(b.engine(), 0x20).event_drain_pending);
        Bk::node(b.engine(), 0x20).discovery =
            DiscoveryState::Identifying; // the slot re-identifies
        Bk::drain_events(b.engine(), 0);
        CHECK(Bk::event_queued(b.engine()) == 0);
        CHECK_FALSE(Bk::node(b.engine(), 0x20).event_drain_pending);
    }
    SECTION("an item for a FAULTED node stays queued (rotated, not dropped, not issued)") {
        Bare b;
        b.module(0x20, kBp);
        Bk::queue_drain(b.engine(), 0x20);
        Bk::node(b.engine(), 0x20).event_faulted = true;
        Bk::drain_events(b.engine(), 0);
        REQUIRE(Bk::event_queued(b.engine()) == 1);
        CHECK(Bk::queue_head(b.engine()) == 0x20);
        CHECK(Bk::node(b.engine(), 0x20).event_drain_pending); // still owed
    }
}

TEST_CASE("FR-020 floor: what counts as pending non-event work, when the floor defers, and that it "
          "never idles the phase [events][us4][mutation]") {
    SECTION("nothing pending on a bare engine") {
        Bare b;
        CHECK_FALSE(Bk::non_event_pending(b.engine()));
    }
    SECTION("a node owed IDENTIFY or a descriptor read is pending work, in each of those states") {
        for (const DiscoveryState st : {DiscoveryState::Undiscovered, DiscoveryState::Identifying,
                                        DiscoveryState::ReadingDescriptor}) {
            Bare b;
            b.module(0x20, kBp, st);
            CHECK(Bk::non_event_pending(b.engine()));
        }
    }
    SECTION("a Discovered node is not pending work, and neither is an unused slot") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Discovered);
        CHECK_FALSE(Bk::non_event_pending(b.engine()));
        Bk::node(b.engine(), 0x21).discovery = DiscoveryState::Identifying; // not in_use
        CHECK_FALSE(Bk::non_event_pending(b.engine()));
    }
    SECTION("the highest module id is scanned too") {
        Bare b;
        b.module(omgp::ADDR_module_max, kBp, DiscoveryState::Identifying);
        CHECK(Bk::non_event_pending(b.engine()));
    }
    SECTION("a queued descriptor chunk, a held one, or a queued parameter operation is pending") {
        {
            Bare b;
            Bk::push_desc(b.engine(), 0x20);
            CHECK(Bk::non_event_pending(b.engine()));
        }
        {
            Bare b;
            Bk::hold_desc(b.engine(), true);
            CHECK(Bk::non_event_pending(b.engine()));
        }
        {
            Bare b;
            Bk::push_param(b.engine(), 0x20);
            CHECK(Bk::non_event_pending(b.engine()));
        }
    }
    SECTION("the floor defers only the superframe right after an event drain, and only with work") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Identifying);
        Bk::set_floor_anchor(b.engine(), 5u, 6u);
        CHECK(Bk::floor_defers(b.engine()));
        Bk::set_floor_anchor(b.engine(), 5u, 7u); // two superframes on: events are due again
        CHECK_FALSE(Bk::floor_defers(b.engine()));
        Bk::set_floor_anchor(b.engine(), 5u, 5u); // the same superframe
        CHECK_FALSE(Bk::floor_defers(b.engine()));
        Bk::set_floor_anchor(b.engine(), 0u, 1u); // never issued an event
        CHECK_FALSE(Bk::floor_defers(b.engine()));
        Bare idle;
        Bk::set_floor_anchor(idle.engine(), 5u, 6u); // nothing non-event to serve
        CHECK_FALSE(Bk::floor_defers(idle.engine()));
    }
    SECTION("in a floor superframe the pending IDENTIFY goes first and the event keeps its place") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Discovered);
        b.module(0x21, kBp, DiscoveryState::Undiscovered);
        Bk::queue_drain(b.engine(), 0x20);
        Bk::set_floor_anchor(b.engine(), 5u, 6u);
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::event_queued(b.engine()) == 1u); // not drained: the IDENTIFY took the slot
        CHECK(Bk::queue_head(b.engine()) == 0x20);
        CHECK(Bk::node(b.engine(), 0x21).discovery == DiscoveryState::Identifying);
    }
    SECTION("outside a floor superframe the same rig drains the event first") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Discovered);
        b.module(0x21, kBp, DiscoveryState::Undiscovered);
        Bk::queue_drain(b.engine(), 0x20);
        Bk::set_floor_anchor(b.engine(), 0u, 6u);
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::event_queued(b.engine()) == 0u); // drained
        CHECK(Bk::node(b.engine(), 0x21).discovery == DiscoveryState::Undiscovered);
    }
    SECTION("work-conserving: pending work that cannot be issued does not idle the slot") {
        Bare b;
        b.module(0x20, kBp, DiscoveryState::Discovered);
        b.module(0x21, kBp, DiscoveryState::ReadingDescriptor);
        Bk::node(b.engine(), 0x21).desc_stalled_superframe = 6u; // already had this superframe's go
        Bk::queue_drain(b.engine(), 0x20);
        Bk::set_floor_anchor(b.engine(), 5u, 6u);
        REQUIRE(Bk::floor_defers(b.engine())); // the floor is engaged: 0x21 counts as pending
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::event_queued(b.engine()) == 0u); // the event took the slot
    }
}

TEST_CASE("FR-016/FR-021: a delivered detail is copied exactly len bytes into the arena, which "
          "advances one row per copied delivery and wraps [events][us4][mutation]") {
    const size_t lens[] = {1u, 7u, static_cast<size_t>(kMaxEventDetailBytes)};
    for (const size_t len : lens) {
        DYNAMIC_SECTION("detail length " << len) {
            Bare b;
            b.module(0x20, kBp);
            std::vector<uint8_t> detail(len);
            for (size_t i = 0; i < len; ++i) {
                detail[i] = static_cast<uint8_t>(0x41u + i);
            }
            Msg m;
            event_msg(m, 0x20, 0, detail);
            Bk::set_tx(b.engine(), kBp, 0x20);
            Bk::on_event_drain(b.engine(), m.ev, 0);
            CHECK(Bk::arena_next(b.engine()) == 1); // one row consumed
            for (size_t i = 0; i < len; ++i) {
                CHECK(Bk::arena_byte(b.engine(), 0, i) == detail[i]);
            }
            // The byte at [len] is whatever followed the detail in the buffer (the guard 0xEE
            // here); the arena row must not have taken it. At the row's own end [len] is the
            // NEXT row's first byte.
            if (len < kMaxEventDetailBytes) {
                CHECK(Bk::arena_byte(b.engine(), 0, len) == 0);
            } else {
                CHECK(Bk::arena_byte(b.engine(), 1, 0) == 0);
            }
            b.engine().drain_callbacks();
            REQUIRE(b.recorder().deliveries.size() == 1);
            CHECK(b.recorder().deliveries[0].detail_len == len);
            // remaining_count 0: the node's backlog is over, nothing is re-queued (FR-015).
            CHECK(Bk::event_queued(b.engine()) == 0);
        }
    }
    SECTION("the arena wraps after its last row") {
        Bare b;
        b.module(0x20, kBp);
        Bk::set_arena_next(b.engine(), omgp::LIMIT_max_nodes - 1u);
        Msg m;
        event_msg(m, 0x20, 0, {0x55});
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(Bk::arena_byte(b.engine(), omgp::LIMIT_max_nodes - 1u, 0) == 0x55);
        CHECK(Bk::arena_next(b.engine()) == 0);
    }
    SECTION("an event with no detail consumes no arena row") {
        Bare b;
        b.module(0x20, kBp);
        Msg m;
        event_msg(m, 0x20, 0, {});
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(Bk::arena_next(b.engine()) == 0);
        b.engine().drain_callbacks();
        CHECK(b.recorder().deliveries.size() == 1);
    }
    SECTION("a full pending ring copies nothing into the arena and advances nothing") {
        Bare b;
        b.module(0x20, kBp);
        LifecycleEvent filler{};
        filler.kind = LifecycleKind::ModuleEvent;
        filler.node_id = 0x30;
        while (Bk::enqueue(b.engine(), filler)) {
        }
        Msg m;
        event_msg(m, 0x20, 0, {0x77, 0x78});
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(Bk::arena_byte(b.engine(), 0, 0) == 0);
        CHECK(Bk::arena_next(b.engine()) == 0);
    }
}

// =================================================================================================
// #1348: the lifecycle ring's reserve, on the path that floods it (data-model.md §8a as amended by
// the maintainer ruling of 2026-12-22). tests/unit/test_core_callback_queue.cpp owns the rule
// itself; these two cases own what the event drain does with it.
// =================================================================================================

TEST_CASE("#1348: a ModuleEvent the reserve refuses copies no bytes into the detail arena and does "
          "not advance the cursor [events][us4][reserve]") {
    constexpr size_t kOpenCap = omgp::LIMIT_max_nodes - kLifecycleReserveSlots;
    Bare b;
    b.module(0x20, kBp);
    Bk::set_tx(b.engine(), kBp, 0x20);
    // Real GET_EVENT answers, each with a detail byte of its own, until the ring takes no more.
    for (size_t i = 0; i < kOpenCap; ++i) {
        Msg m;
        event_msg(m, 0x20, 0, {static_cast<uint8_t>(i + 1u)});
        Bk::on_event_drain(b.engine(), m.ev, 0);
    }
    REQUIRE(b.engine().dropped_deliveries() == 0u);
    REQUIRE(Bk::arena_next(b.engine()) == kOpenCap);

    // The ring still has the reserve's slots free, so a test for a FULL ring would copy this one.
    Msg refused;
    event_msg(refused, 0x20, 0, {0xA5, 0xA6});
    Bk::on_event_drain(b.engine(), refused.ev, 0);
    CHECK(b.engine().dropped_deliveries() == 1u);
    CHECK(Bk::arena_next(b.engine()) == kOpenCap);
    CHECK(Bk::arena_byte(b.engine(), kOpenCap, 0) == 0);
    CHECK(Bk::arena_byte(b.engine(), kOpenCap, 1) == 0);

    // Every accepted event still carries its own bytes, in order.
    b.engine().drain_callbacks();
    REQUIRE(b.recorder().deliveries.size() == kOpenCap);
    for (size_t i = 0; i < kOpenCap; ++i) {
        INFO("delivery " << i);
        REQUIRE(b.recorder().deliveries[i].detail_len == 1u);
        REQUIRE(b.recorder().deliveries[i].detail[0] == static_cast<uint8_t>(i + 1u));
    }
}

TEST_CASE("#1348: an application that never drains a chatty module is still told a second "
          "backplane and its module went away [events][us4][us5][reserve]") {
    // The finding, end to end: every event comes from a scripted GET_EVENT answer and every notice
    // from the link layer's own health tracking. Without the reserve the ring is full of module
    // events when quiet_bp goes silent, so its BackplaneSuspect and BackplaneOffline are refused
    // and lost, and its module's notices are not among what the first drain delivers.
    const L3Step silence = L3Step::of(SilenceStep{}); // outlives the MockL3Node that points at it
    Rig rig;
    const uint8_t chatty_bp = omgp::ADDR_backplane_min;
    const uint8_t quiet_bp = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const uint8_t chatty = rig.bring_up(chatty_bp);
    const uint8_t quiet = rig.bring_up(quiet_bp);
    rig.engine().drain_callbacks();
    rig.recorder().deliveries.clear();
    REQUIRE(rig.engine().dropped_deliveries() == 0u);

    rig.set_drain_each_step(false);
    // MockL3Node holds kEventQueueCapacity events, so the backlog is topped up as it is drained.
    const std::vector<ScriptedEvent> flood = flood_script(false);
    for (uint32_t i = 0; rig.engine().dropped_deliveries() == 0u; ++i) {
        REQUIRE(i < 200u);
        rig.arm(chatty_bp, 0xFFu, flood);
        rig.run_superframes(8u);
    }
    // The module events alone did this: FR-026's flood fault has not been reached.
    REQUIRE_FALSE(Bk::node(rig.engine(), chatty).event_faulted);

    rig.node().set_script(quiet_bp, &silence, 1);
    rig.run_until([&] { return Bk::node(rig.engine(), quiet).offline; }, 1200u);
    rig.run_superframes(2u);
    REQUIRE(rig.recorder().deliveries.empty()); // still not one drain since the flood began

    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count_for(LifecycleKind::ModuleEvent, chatty) > 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, quiet_bp) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneOffline, quiet_bp) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, quiet) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, quiet) == 1u);
}

TEST_CASE("FR-015/FR-025: remaining_count above zero re-queues the node, zero does not "
          "[events][us4][mutation]") {
    Bare b;
    b.module(0x20, kBp);
    Msg m;
    event_msg(m, 0x20, 1, {});
    Bk::set_tx(b.engine(), kBp, 0x20);
    Bk::on_event_drain(b.engine(), m.ev, 0);
    REQUIRE(Bk::event_queued(b.engine()) == 1);
    CHECK(Bk::queue_head(b.engine()) == 0x20);
}

TEST_CASE("FR-026: a run of 'more' answers faults at exactly N, resets on anything else, and the "
          "hold ends at exactly kEventFaultHoldUs [events][us4][mutation]") {
    // Re-derived from the retired rate-window case (ruled 2026-11-24, RATIFIED): the boundary now
    // sits at kEventRunFaultThreshold, and the window's close is the fault's hold ending.
    static_assert(kEventRunFaultThreshold == static_cast<uint16_t>(UINT8_MAX) + 1u,
                  "N is the wire's remaining_count range plus one (core_types.hpp)");
    SECTION("N - 1 consecutive 'more' answers do not fault; the N-th does, once") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        for (uint16_t i = 1; i < kEventRunFaultThreshold; ++i) {
            Bk::note_drained(b.engine(), 0x20, 0, true);
            REQUIRE_FALSE(n.event_faulted);
            REQUIRE(n.event_more_run == i);
        }
        const uint64_t now = 12345;
        Bk::note_drained(b.engine(), 0x20, now, true);
        CHECK(n.event_faulted);
        CHECK(n.event_more_run == 0); // a fresh run starts with the fault
        CHECK(n.event_fault_start_us == now);
        b.engine().drain_callbacks();
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFault, 0x20) == 1);
    }
    SECTION("an answer that is not 'more' ends the run: N - 1 more, one final, N - 1 more is no "
            "fault") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        for (uint16_t i = 1; i < kEventRunFaultThreshold; ++i) {
            Bk::note_drained(b.engine(), 0x20, 0, true);
        }
        Bk::note_drained(b.engine(), 0x20, 0, false); // remaining_count == 0
        CHECK(n.event_more_run == 0);
        for (uint16_t i = 1; i < kEventRunFaultThreshold; ++i) {
            Bk::note_drained(b.engine(), 0x20, 0, true);
        }
        CHECK_FALSE(n.event_faulted);
    }
    SECTION("an already-faulted node's run is not reported again") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_faulted = true;
        n.event_more_run = kEventRunFaultThreshold; // a defensive caller: clamped, never wrapped
        Bk::note_drained(b.engine(), 0x20, 0, true);
        CHECK(n.event_more_run == kEventRunFaultThreshold);
        b.engine().drain_callbacks();
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFault, 0x20) == 0);
    }
    SECTION("a hold that has run exactly kEventFaultHoldUs ends the fault, once") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_faulted = true;
        n.event_fault_start_us = 1000;
        n.event_more_run = 7;
        Bk::roll(b.engine(), 0x20, 1000 + kEventFaultHoldUs);
        CHECK_FALSE(n.event_faulted);
        CHECK(n.event_more_run == 0); // the run starts again from zero
        b.engine().drain_callbacks();
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFaultCleared, 0x20) == 1);
    }
    SECTION("a hold one microsecond short of kEventFaultHoldUs is still in force") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_faulted = true;
        n.event_fault_start_us = 1000;
        Bk::roll(b.engine(), 0x20, 1000 + kEventFaultHoldUs - 1u);
        CHECK(n.event_faulted);
        b.engine().drain_callbacks();
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFaultCleared, 0x20) == 0);
    }
    SECTION("a node that is not faulted is left alone by the hold's tick") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_more_run = 9;
        Bk::roll(b.engine(), 0x20, kEventFaultHoldUs * 4u);
        CHECK(n.event_more_run == 9);
        b.engine().drain_callbacks();
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFaultCleared, 0x20) == 0);
    }
    SECTION("every module id in the span has its hold checked, first to last") {
        Bare b;
        const uint8_t ids[] = {kMin, static_cast<uint8_t>(kMin + 1u), kMax};
        for (const uint8_t id : ids) {
            b.module(id, kBp);
            omgp::core::NodeRecord& n = Bk::node(b.engine(), id);
            n.event_faulted = true;
            n.event_fault_start_us = 0;
        }
        Bk::tick(b.engine(), kEventFaultHoldUs);
        for (const uint8_t id : ids) {
            CHECK_FALSE(Bk::node(b.engine(), id).event_faulted);
        }
    }
}

TEST_CASE("FR-026: the run is fed by on_event_drain(), and an EVT_NONE answer ends it "
          "[events][us4][mutation]") {
    SECTION("EVT_NONE resets the run") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_more_run = 100;
        l3::GetEventResp none{};
        none.event_type = omgp::EVT_NONE; // protocol-l3 §3.4: the queue is empty
        uint8_t p[8];
        size_t w = 0;
        REQUIRE(l3::encode_get_event_resp(none, p, sizeof p, w) == l3::Status::Ok);
        Msg m;
        build_msg(m, omgp::OP_GET_EVENT, 0x20, p, w);
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(n.event_more_run == 0);
    }
    SECTION("an answer with remaining_count > 0 extends the run by one, through on_event_drain()") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_more_run = 5;
        Msg m;
        event_msg(m, 0x20, 3, {});
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(n.event_more_run == 6);
    }
    SECTION("an answer with remaining_count == 0 ends the run, through on_event_drain()") {
        Bare b;
        b.module(0x20, kBp);
        omgp::core::NodeRecord& n = Bk::node(b.engine(), 0x20);
        n.event_more_run = 5;
        Msg m;
        event_msg(m, 0x20, 0, {});
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(n.event_more_run == 0);
    }
}

TEST_CASE("FR-015: a node whose drain has completed can be drained again by a later burst "
          "[events][us4][mutation]") {
    // A completed GET_EVENT clears the node's in-flight flag (on_complete, whatever it answered);
    // were it left set, the node would never be offered again and a second burst would be lost.
    Rig rig;
    const uint8_t id = rig.bring_up(omgp::ADDR_backplane_min);
    rig.arm(omgp::ADDR_backplane_min, 1, {event_of(omgp::EVT_FAULT_RAISED, 0, {0x01})});
    rig.run_until([&] { return rig.recorder().events_of(id).size() == 1; }, 200u);
    rig.arm(omgp::ADDR_backplane_min, 1, {event_of(omgp::EVT_FAULT_RAISED, 0, {0x02})});
    rig.run_until([&] { return rig.recorder().events_of(id).size() == 2; }, 200u);
    const std::vector<Delivery> got = rig.recorder().events_of(id);
    REQUIRE(got.size() == 2);
    CHECK(got[1].detail_len == 1);
    CHECK(got[1].detail[0] == 0x02);
}

// =================================================================================================
// #1347 / ruling R3 (maintainer, 2026-12-22): FR-026's hold is keyed to (backplane, slot). The
// end-to-end evidence is the `a slot flap does not shed the hold` case above; these state the key's
// edges on a bare engine, handing reconcile_slot_map() its slot maps directly.
// =================================================================================================

namespace {

constexpr uint8_t kLastBp = omgp::ADDR_backplane_max;
constexpr uint8_t kMaxSlots = static_cast<uint8_t>(omgp::LIMIT_bp_slot_map_max_slots);
constexpr uint64_t kFaultAt = 1000;

// Hands the engine one BP_SLOT_MAP answer from `bp`: `slot_count` slots, occupied as listed.
void slot_map(Bare& b, uint8_t bp, uint8_t slot_count, const std::vector<uint8_t>& occupied) {
    uint8_t bits[(omgp::LIMIT_bp_slot_map_max_slots + 7) / 8] = {};
    for (const uint8_t slot : occupied) {
        bits[slot / 8u] = static_cast<uint8_t>(bits[slot / 8u] | (1u << (slot % 8u)));
    }
    l3::BpSlotMapResp r{};
    r.slot_count = slot_count;
    r.occupied.data = bits;
    r.occupied.len = sizeof bits;
    r.changed = r.occupied;
    b.engine().reconcile_slot_map(bp, r, 0);
}

// The node id assigned to (bp, slot), 0 for none — the engine's own table.
uint8_t id_at(Bare& b, uint8_t bp, uint8_t slot) {
    return Bk::backplane(b.engine(), bp).node_id_by_slot[slot];
}

// Discovers (bp, slot)'s module and faults it at `at_us` through FR-026's own path.
void fault_at(Bare& b, uint8_t bp, uint8_t slot, uint64_t at_us) {
    const uint8_t id = id_at(b, bp, slot);
    REQUIRE(id != 0u);
    Bk::discover(b.engine(), id);
    Bk::node(b.engine(), id).event_more_run = static_cast<uint16_t>(kEventRunFaultThreshold - 1u);
    Bk::note_drained(b.engine(), id, at_us, true);
    REQUIRE(Bk::node(b.engine(), id).event_faulted);
}

bool held(Bare& b, uint8_t bp, uint8_t slot) {
    const uint8_t id = id_at(b, bp, slot);
    REQUIRE(id != 0u);
    return Bk::node(b.engine(), id).event_faulted;
}

} // namespace

TEST_CASE("FR-026/#1347: the hold is keyed to (backplane, slot) — it is inherited by whatever "
          "module fills the slot, and by no other slot or backplane [events][us4][mutation]") {
    Bare b;
    SECTION("a DIFFERENT module in the held slot inherits the remainder of the hold (the ruling's "
            "accepted cost)") {
        slot_map(b, kBp, 1, {0});
        Bk::node(b.engine(), id_at(b, kBp, 0)).module_type = 1;
        fault_at(b, kBp, 0, kFaultAt);
        slot_map(b, kBp, 1, {});
        slot_map(b, kBp, 1, {0});
        Bk::node(b.engine(), id_at(b, kBp, 0)).module_type = 2; // another module's identity
        Bk::discover(b.engine(), id_at(b, kBp, 0));
        const omgp::core::NodeRecord& n = Bk::node(b.engine(), id_at(b, kBp, 0));
        CHECK(n.event_faulted);
        CHECK(n.event_fault_start_us == kFaultAt);
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs - 1u);
        CHECK(n.event_faulted); // the REMAINDER of the hold, to the microsecond
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs);
        CHECK_FALSE(n.event_faulted);
    }
    SECTION("the hold does not follow the recycled node id to another slot, or to another "
            "backplane") {
        slot_map(b, kBp, 3, {0});
        const uint8_t id = id_at(b, kBp, 0);
        fault_at(b, kBp, 0, kFaultAt);
        slot_map(b, kBp, 3, {2}); // slot 0's module is gone; slot 2 is filled and takes its id
        REQUIRE(id_at(b, kBp, 2) == id);
        CHECK_FALSE(held(b, kBp, 2));
        slot_map(b, kBp, 3, {});
        slot_map(b, kLastBp, 1, {0}); // the same slot NUMBER, and the same id, elsewhere
        REQUIRE(id_at(b, kLastBp, 0) == id);
        CHECK_FALSE(held(b, kLastBp, 0));
        // And it is still waiting for the slot it belongs to, under a different id.
        slot_map(b, kBp, 3, {0});
        REQUIRE(id_at(b, kBp, 0) != id);
        CHECK(held(b, kBp, 0));
    }
    SECTION("only the faulted slot is held when several flap together") {
        slot_map(b, kBp, 3, {0, 1, 2});
        fault_at(b, kBp, 1, kFaultAt);
        slot_map(b, kBp, 3, {});
        slot_map(b, kBp, 3, {0, 1, 2});
        CHECK_FALSE(held(b, kBp, 0));
        CHECK(held(b, kBp, 1));
        CHECK_FALSE(held(b, kBp, 2));
    }
    SECTION("the slot table's last slot, behind the last backplane, by the shrink path") {
        const uint8_t last = static_cast<uint8_t>(kMaxSlots - 1u);
        slot_map(b, kLastBp, kMaxSlots, {last});
        fault_at(b, kLastBp, last, kFaultAt);
        slot_map(b, kLastBp, last, {}); // slot_count one short of it
        REQUIRE(id_at(b, kLastBp, last) == 0u);
        slot_map(b, kLastBp, kMaxSlots, {last});
        CHECK(held(b, kLastBp, last));
        CHECK(Bk::node(b.engine(), id_at(b, kLastBp, last)).event_fault_start_us == kFaultAt);
    }
    SECTION("a slot re-occupied while the node-id pool is exhausted (R-06) is still held when an "
            "id is freed for it") {
        slot_map(b, kBp, 1, {0});
        fault_at(b, kBp, 0, kFaultAt);
        slot_map(b, kBp, 1, {});
        // Every module id there is: full backplanes at the most ids one of them is given (#1558).
        constexpr uint8_t kSlots = static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
        static_assert((kMax - kMin + 1) % kSlots == 0, "whole backplanes spend the pool");
        std::vector<uint8_t> all;
        for (uint8_t slot = 0; slot < kSlots; ++slot) {
            all.push_back(slot);
        }
        for (uint8_t n = 0; n < (kMax - kMin + 1) / kSlots; ++n) {
            slot_map(b, static_cast<uint8_t>(kLastBp - n), kSlots, all);
        }
        slot_map(b, kBp, 1, {0});
        REQUIRE(id_at(b, kBp, 0) == 0u);
        all.pop_back();
        slot_map(b, kLastBp, kSlots, all);
        slot_map(b, kBp, 1, {0});
        CHECK(held(b, kBp, 0));
    }
}

TEST_CASE("FR-026/#1347: NodeEventFaultCleared is reported once per fault episode, however often "
          "the slot flaps and even if the hold ends while it is empty [events][us4][mutation]") {
    Bare b;
    slot_map(b, kBp, 3, {2});
    fault_at(b, kBp, 2, kFaultAt);
    const auto cleared = [&] {
        b.engine().drain_callbacks();
        return b.recorder().count(LifecycleKind::NodeEventFaultCleared);
    };
    SECTION("five flaps inside one hold: no clear at any of them, one at the end, none after") {
        for (int i = 0; i < 5; ++i) {
            slot_map(b, kBp, 3, {});
            Bk::tick(b.engine(), kFaultAt + 1u);
            slot_map(b, kBp, 3, {2});
            Bk::tick(b.engine(), kFaultAt + 2u);
        }
        CHECK(cleared() == 0u);
        const uint8_t id = id_at(b, kBp, 2);
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs);
        CHECK(cleared() == 1u);
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFaultCleared, id) == 1u);
        slot_map(b, kBp, 3, {});
        slot_map(b, kBp, 3, {2});
        CHECK_FALSE(held(b, kBp, 2)); // a spent hold is not handed on
        Bk::tick(b.engine(), kFaultAt + 4u * kEventFaultHoldUs);
        CHECK(cleared() == 1u);
        CHECK(b.recorder().count(LifecycleKind::NodeEventFault) == 1u);
    }
    SECTION("the hold ends at exactly kEventFaultHoldUs while the slot is EMPTY: reported once, "
            "naming the backplane and the slot, since no node id names it") {
        slot_map(b, kBp, 3, {});
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs - 1u);
        CHECK(cleared() == 0u);
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs);
        REQUIRE(cleared() == 1u);
        const Delivery d = b.recorder().first(LifecycleKind::NodeEventFaultCleared);
        CHECK(d.ev.node_id == kBp);
        CHECK(d.ev.slot == 2u);
        Bk::tick(b.engine(), kFaultAt + 2u * kEventFaultHoldUs);
        CHECK(cleared() == 1u);
        slot_map(b, kBp, 3, {2});
        CHECK_FALSE(held(b, kBp, 2));
    }
    SECTION("the last slot behind the last backplane has its empty-slot hold ended too") {
        const uint8_t last = static_cast<uint8_t>(kMaxSlots - 1u);
        slot_map(b, kLastBp, kMaxSlots, {last});
        fault_at(b, kLastBp, last, kFaultAt);
        slot_map(b, kLastBp, kMaxSlots, {});
        Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs);
        CHECK(cleared() == 2u); // this one, and slot 2's own above
        CHECK(b.recorder().count_for(LifecycleKind::NodeEventFaultCleared, kLastBp) == 1u);
    }
}

TEST_CASE("FR-026/FR-010/#1347: only the hold survives a flap: the run of 'more' answers still "
          "ends at (re)discovery [events][us4][mutation]") {
    Bare b;
    slot_map(b, kBp, 1, {0});
    const uint8_t id = id_at(b, kBp, 0);
    Bk::discover(b.engine(), id);
    for (uint16_t i = 1; i < kEventRunFaultThreshold; ++i) {
        Bk::note_drained(b.engine(), id, 0, true); // N - 1: one answer short of the fault
    }
    slot_map(b, kBp, 1, {});
    slot_map(b, kBp, 1, {0});
    REQUIRE(id_at(b, kBp, 0) == id);
    Bk::discover(b.engine(), id);
    Bk::note_drained(b.engine(), id, 0, true);
    CHECK_FALSE(Bk::node(b.engine(), id).event_faulted);
    CHECK(Bk::node(b.engine(), id).event_more_run == 1u);
}

TEST_CASE("FR-026/#1347: the key's RESIDUE — a flooder its backplane reports one slot over is NOT "
          "held, and the hold it leaves behind ends on the slot it left [events][us4][mutation]") {
    // Ruling R3 keys the hold to (backplane, slot) so an emptied slot cannot shed it. A
    // RELOCATION is a different move: the backplane reports the same module in another slot of its
    // own (`BP_SLOT_MAP` occupancy is whatever the backplane writes — docs/THREAT-MODEL.md §4.2),
    // the new slot carries no hold, and the drain gate reads exactly this flag
    // (core/core_engine.cpp:991). So one slot map, no empty poll, and the module is drainable
    // again. That is a consequence of the ruled key, NOT a defect of the hand-over — this case
    // states it so that a later ruling changing the key has to come past an assertion. Recorded,
    // with its cost and the ways out, in docs/OPEN-QUESTIONS.md 2026-12-26 "#1347 (review-fix)".
    Bare b;
    slot_map(b, kBp, 3, {0});
    const uint8_t id = id_at(b, kBp, 0);
    fault_at(b, kBp, 0, kFaultAt);
    slot_map(b, kBp, 3, {1}); // ONE slot map: slot 0 reported empty, slot 1 reported occupied
    REQUIRE(id_at(b, kBp, 1) == id); // FR-010's first fit hands the freed id straight back
    Bk::discover(b.engine(), id);
    const omgp::core::NodeRecord& n = Bk::node(b.engine(), id);
    CHECK_FALSE(n.event_faulted); // none of the hold is owed by the module that earned it
    CHECK(n.event_fault_start_us == 0u);
    CHECK(n.event_more_run == 0u); // and its run restarts, as FR-026 says it does at (re)discovery
    // The hold stayed with slot 0 and ends there, naming the backplane and the slot (choice 1).
    Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs - 1u);
    b.engine().drain_callbacks();
    REQUIRE(b.recorder().count(LifecycleKind::NodeEventFaultCleared) == 0u);
    Bk::tick(b.engine(), kFaultAt + kEventFaultHoldUs);
    b.engine().drain_callbacks();
    REQUIRE(b.recorder().count(LifecycleKind::NodeEventFaultCleared) == 1u);
    const Delivery d = b.recorder().first(LifecycleKind::NodeEventFaultCleared);
    CHECK(d.ev.node_id == kBp);
    CHECK(d.ev.slot == 0u);
    CHECK_FALSE(Bk::node(b.engine(), id).event_faulted); // the relocated module, still unheld
}

namespace {

// The answer to `node_id`'s outstanding switch is ERR_BUSY.
void answer_busy(Bare& b, uint8_t node_id) {
    l3::ErrorResp err{};
    err.code = omgp::ERR_BUSY;
    uint8_t p[8];
    size_t w = 0;
    REQUIRE(l3::encode_error_resp(err, p, sizeof p, w) == l3::Status::Ok);
    Msg m;
    build_msg(m, omgp::OP_ERROR, node_id, p, w);
    Bk::set_tx(b.engine(), kBp, node_id);
    Bk::on_select_channel_answer(b.engine(), m.ev);
}

// `node_id`'s switch is refused ERR_BUSY.
void refuse(Bare& b, uint8_t node_id) {
    REQUIRE(b.engine().select_channel(node_id, 0u) == CoreStatus::Ok);
    answer_busy(b, node_id);
}

// ... and the application has asked again: one retry queued.
void refuse_and_retry(Bare& b, uint8_t node_id) {
    refuse(b, node_id);
    REQUIRE(b.engine().select_channel(node_id, 0u) == CoreStatus::Ok);
}

} // namespace

TEST_CASE("#1535: after a switch that ended with no event drained, the module's next one gives "
          "way to one event and to a demoted module's waiting switch, and to nothing else "
          "[events][us4]") {
    constexpr uint8_t kSwitching = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint8_t kDemoted = 0x22;
    Bare b;
    b.module(kSwitching, kBp);
    b.module(kEvent, kBp);
    b.module(kDemoted, kBp);
    uint32_t sf = 6;
    Bk::set_floor_anchor(b.engine(), 0u, sf);
    omgp::core::NodeRecord& node = Bk::node(b.engine(), kSwitching);
    const auto ask = [&] { REQUIRE(b.engine().select_channel(kSwitching, 0u) == CoreStatus::Ok); };
    // One demand phase in a superframe of its own; true if it sent kSwitching's switch.
    const auto sends_switch = [&] {
        REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
        const bool sent = node.switch_outstanding && node.switch_issued;
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
        return sent;
    };
    const auto time_out = [&] {
        node.switch_outstanding = false;
        node.switch_issued = false;
    };
    ask();

    SECTION("a FIRST switch still goes ahead of a waiting event, and of one after a drain") {
        if (GENERATE(false, true)) {
            Bk::forget_switch(b.engine(), kSwitching);
            Bk::queue_drain(b.engine(), kEvent);
            REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
            b.finish_transaction();
            Bk::set_floor_anchor(b.engine(), 0u, ++sf);
            Bk::node(b.engine(), kEvent).event_drain_pending = false;
            node.switch_outstanding = false;
            ask();
        }
        Bk::queue_drain(b.engine(), kEvent);
        CHECK(sends_switch());
    }
    SECTION("the next one lets one event go, and only one") {
        REQUIRE(sends_switch());
        time_out();
        Bk::queue_drain(b.engine(), kEvent);
        ask();
        CHECK_FALSE(sends_switch());
        CHECK(Bk::event_queued(b.engine()) == 0u);
        Bk::node(b.engine(), kEvent).event_drain_pending = false; // that drain is over
        Bk::queue_drain(b.engine(), kEvent);
        CHECK(sends_switch());
        CHECK(Bk::event_queued(b.engine()) == 1u);
    }
    SECTION("an event drained while the switch was outstanding was that turn") {
        REQUIRE(sends_switch());
        Bk::queue_drain(b.engine(), kEvent);
        REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
        REQUIRE(Bk::event_queued(b.engine()) == 0u);
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
        time_out();
        Bk::queue_drain(b.engine(), kEvent);
        ask();
        CHECK(sends_switch());
    }
    SECTION(
        "it gives way where it stands: another module's first switch behind it still goes out") {
        REQUIRE(sends_switch());
        time_out();
        Bk::queue_drain(b.engine(), kEvent);
        ask();
        REQUIRE(b.engine().select_channel(kDemoted, 0u) == CoreStatus::Ok); // not demoted here
        CHECK_FALSE(sends_switch());
        CHECK(Bk::node(b.engine(), kDemoted).switch_issued);
        CHECK(Bk::event_queued(b.engine()) == 1u);
        CHECK_FALSE(sends_switch()); // now the event
        CHECK(Bk::event_queued(b.engine()) == 0u);
        CHECK(sends_switch());
    }
    SECTION("no event waiting, or one that cannot be sent: it goes out at once") {
        REQUIRE(sends_switch());
        time_out();
        if (GENERATE(false, true)) {
            Bk::queue_drain(b.engine(), kEvent);
            Bk::node(b.engine(), kEvent).event_faulted = true;
        }
        ask();
        CHECK(sends_switch());
    }
    SECTION("a refused switch keeps its own rule: an event queued after the refusal does not hold "
            "the retry") {
        REQUIRE(sends_switch());
        answer_busy(b, kSwitching);
        Bk::queue_drain(b.engine(), kEvent);
        ask();
        CHECK(sends_switch());
    }
    SECTION("a demoted module's waiting switch is passed once by another module's, not twice") {
        Bk::node(b.engine(), kDemoted).demoted = true;
        REQUIRE(b.engine().select_channel(kDemoted, 0u) == CoreStatus::Ok);
        REQUIRE(sends_switch()); // FR-028: ahead of the demoted one
        time_out();
        ask();
        CHECK_FALSE(sends_switch());
        CHECK(Bk::node(b.engine(), kDemoted).switch_issued);
        CHECK(sends_switch());
    }
    SECTION("a queued switch that can no longer be sent holds nobody back") {
        omgp::core::NodeRecord& gone = Bk::node(b.engine(), kDemoted);
        gone.demoted = true;
        REQUIRE(b.engine().select_channel(kDemoted, 0u) == CoreStatus::Ok);
        REQUIRE(sends_switch());
        time_out();
        const int why = GENERATE(0, 1, 2);
        CAPTURE(why);
        if (why == 0) {
            gone.switch_outstanding = false;
        } else if (why == 1) {
            gone.discovery = DiscoveryState::DescriptorUnreadable;
        } else {
            gone.in_use = false;
        }
        ask();
        CHECK(sends_switch());
    }
}

TEST_CASE(
    "#1535: a retry held behind a demoted module's switch waits for one event queued after its "
    "refusal, and for one only [events][us4]") {
    // Review of PR #1570: what #1431's bound on a retry's wait did not count.
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint8_t kDemoted = 0x22;
    Bare b;
    for (uint8_t id = kRefused; id <= kDemoted; ++id) {
        b.module(id, kBp);
    }
    uint32_t sf = 6;
    Bk::set_floor_anchor(b.engine(), 0u, sf);
    const auto phase = [&] {
        REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
        Bk::node(b.engine(), kEvent).event_drain_pending = false;
        Bk::queue_drain(b.engine(), kEvent); // another event the moment the last one is out
    };
    omgp::core::NodeRecord& demoted = Bk::node(b.engine(), kDemoted);
    omgp::core::NodeRecord& refused = Bk::node(b.engine(), kRefused);
    // The demoted module's last switch timed out, and its next is queued.
    REQUIRE(b.engine().select_channel(kDemoted, 0u) == CoreStatus::Ok);
    REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
    REQUIRE(demoted.switch_issued);
    b.finish_transaction();
    Bk::set_floor_anchor(b.engine(), 0u, ++sf);
    demoted.demoted = true;
    demoted.switch_outstanding = false;
    demoted.switch_issued = false;
    REQUIRE(b.engine().select_channel(kDemoted, 0u) == CoreStatus::Ok);
    // Another module's goes past it once, is refused, and is asked for again.
    REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
    REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
    REQUIRE(refused.switch_issued);
    b.finish_transaction();
    Bk::set_floor_anchor(b.engine(), 0u, ++sf);
    answer_busy(b, kRefused);
    REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
    Bk::queue_drain(b.engine(), kEvent); // after the refusal

    phase(); // the event
    CHECK(Bk::switches_queued(b.engine()) == 2u);
    phase();
    CHECK(demoted.switch_issued);
    CHECK(Bk::switches_queued(b.engine()) == 1u);
    phase();
    CHECK(refused.switch_issued);
    CHECK(Bk::switches_queued(b.engine()) == 0u);
}

namespace {

// One demand phase per superframe on a bare engine. What each one sent is a letter in `seq`: 'A',
// 'B' and 'D' for those modules' switches, 'e' an event drain, 'p' a parameter operation, 'i' an
// IDENTIFY, 'd' a descriptor chunk, '.' nothing. The FR-020 floor is anchored as the engine does
// it.
struct Order {
    static constexpr uint8_t kA = 0x20;
    static constexpr uint8_t kB = 0x21;
    static constexpr uint8_t kD = 0x22;
    static constexpr uint8_t kEvent = 0x23;
    static constexpr uint8_t kParam = 0x24;
    static constexpr uint8_t kNew = 0x25; // enrolled by the case that wants it
    Bare b;
    std::string seq;
    uint32_t sf = 6;
    uint32_t anchor = 0;

    Order() {
        for (uint8_t id = kA; id <= kParam; ++id) {
            b.module(id, kBp);
        }
        Bk::set_transcript(b.engine(), &Order::record, this);
        Bk::set_floor_anchor(b.engine(), anchor, sf);
    }
    static void record(void* ctx, const TranscriptEntry& e) {
        Order* self = static_cast<Order*>(ctx);
        switch (e.opcode) {
        case omgp::OP_SELECT_CHANNEL:
            self->seq += e.node_id == kA ? 'A' : e.node_id == kB ? 'B' : 'D';
            break;
        case omgp::OP_GET_EVENT:
            self->seq += 'e';
            self->anchor = self->sf;
            break;
        case omgp::OP_IDENTIFY:
            self->seq += 'i';
            break;
        case omgp::OP_READ_DESC:
            self->seq += 'd';
            break;
        default:
            self->seq += 'p';
            break;
        }
    }
    omgp::core::NodeRecord& node(uint8_t id) {
        return Bk::node(b.engine(), id);
    }
    void phases(size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (!Bk::issue_demand(b.engine(), b.now_us())) {
                seq += '.';
            }
            b.finish_transaction(omgp::TRUNK_T_resp_us);
            Bk::set_floor_anchor(b.engine(), anchor, ++sf);
        }
    }
    void ask(uint8_t id) {
        REQUIRE(b.engine().select_channel(id, 0u) == CoreStatus::Ok);
    }
    // `id`'s switch timed out, and the application asks for the next.
    void again(uint8_t id) {
        REQUIRE(node(id).switch_issued);
        node(id).switch_outstanding = false;
        node(id).switch_issued = false;
        ask(id);
    }
    void refused_again(uint8_t id) {
        REQUIRE(node(id).switch_issued);
        answer_busy(b, id);
        node(id).switch_issued = false;
        ask(id);
    }
    void event() {
        node(kEvent).event_drain_pending = false;
        Bk::queue_drain(b.engine(), kEvent);
    }
    void param() {
        Bk::push_param(b.engine(), kParam);
    }
};

} // namespace

TEST_CASE("#1571: a module's next switch gives way to one waiting item of other work, and to no "
          "more than one [events][us4]") {
    Order o;
    o.ask(Order::kA);

    SECTION("a FIRST switch goes ahead of it") {
        o.param();
        o.phases(2u);
        CHECK(o.seq == "Ap");
    }
    SECTION("each next one lets one operation go") {
        o.phases(1u);
        o.param();
        o.param();
        o.param();
        o.again(Order::kA);
        o.phases(2u);
        o.again(Order::kA);
        o.phases(2u);
        CHECK(o.seq == "ApApA");
    }
    SECTION("an IDENTIFY is such an item") {
        o.b.module(Order::kNew, kBp, DiscoveryState::Undiscovered);
        o.phases(1u);
        o.again(Order::kA);
        o.phases(2u);
        o.again(Order::kA);
        o.phases(2u);
        CHECK(o.seq == "AiAiA");
    }
    SECTION("and so is a descriptor chunk") {
        o.b.module(Order::kNew, kBp, DiscoveryState::ReadingDescriptor);
        o.phases(1u);
        Bk::push_desc(o.b.engine(), Order::kNew);
        o.again(Order::kA);
        o.phases(2u);
        CHECK(o.seq == "AdA");
    }
    SECTION("one that went out while the switch was outstanding was that turn") {
        o.phases(1u);
        o.param();
        o.phases(1u);
        o.param();
        o.again(Order::kA);
        o.phases(2u);
        CHECK(o.seq == "ApAp");
    }
    SECTION("and so were two of them, of different kinds") {
        o.phases(1u);
        o.param();
        o.phases(1u);
        o.b.module(Order::kNew, kBp, DiscoveryState::ReadingDescriptor);
        Bk::push_desc(o.b.engine(), Order::kNew);
        o.phases(1u);
        o.param();
        o.again(Order::kA);
        o.phases(1u);
        CHECK(o.seq == "ApdA");
    }
    SECTION("none waiting, or none that can be sent: the switch goes out at once") {
        o.phases(1u);
        if (GENERATE(false, true)) {
            o.param();
            o.node(Order::kParam).suspect_or_worse = true; // held (#1352)
        }
        o.again(Order::kA);
        o.phases(1u);
        CHECK(o.seq == "AA");
    }
    SECTION("an event and another item waiting: one of each, then the switch") {
        o.phases(1u);
        o.event();
        o.param();
        o.param();
        o.again(Order::kA);
        o.phases(3u);
        CHECK(o.seq == "AepA");
    }
    SECTION("an event does not take the place that the other work is owed") {
        o.phases(1u);
        o.event();
        o.phases(1u); // drained while the switch was outstanding
        Bk::set_floor_anchor(o.b.engine(), o.anchor = 0u, ++o.sf); // no floor to help
        o.event();
        o.param();
        o.again(Order::kA);
        o.phases(2u);
        CHECK(o.seq == "AepA");
    }
    SECTION("another module's first switch does not give way") {
        o.phases(1u);
        o.param();
        o.again(Order::kA);
        o.ask(Order::kB);
        o.phases(3u);
        CHECK(o.seq == "ABpA");
    }
    SECTION("a refused switch is a finished one: the retry gives way too, and still not to a later "
            "event") {
        o.phases(1u);
        o.refused_again(Order::kA);
        o.event();
        o.param();
        o.phases(3u);
        CHECK(o.seq == "ApAe");
    }
    SECTION("an item that does not fit the budget leaves the slot to the switch, and is still owed "
            "the next one") {
        o.phases(1u);
        o.param();
        o.node(Order::kParam).last_measured_duration_us = 1000u;
        o.node(Order::kA).last_measured_duration_us = 1u;
        o.again(Order::kA);
        Bk::spend_budget(o.b.engine(), 999u);
        o.phases(1u);
        CHECK(o.seq == "AA");
        o.again(Order::kA);
        o.phases(2u); // a superframe's first item always fits
        CHECK(o.seq == "AApA");
    }
    SECTION("neither fits: nothing is sent and nothing is lost") {
        o.phases(1u);
        o.param();
        o.node(Order::kParam).last_measured_duration_us = 1000u;
        o.node(Order::kA).last_measured_duration_us = 1000u;
        o.again(Order::kA);
        Bk::spend_budget(o.b.engine(), 999u);
        o.phases(3u);
        CHECK(o.seq == "A.pA");
    }
    SECTION("behind a demoted module's switch, which goes past no more than once") {
        o.node(Order::kD).demoted = true;
        o.ask(Order::kD);
        o.phases(1u);
        o.param();
        o.again(Order::kA);
        o.phases(3u);
        CHECK(o.seq == "ADpA");
    }
    SECTION("a switch held behind an older one asks for nothing: the older one's event goes") {
        Bk::forget_switch(o.b.engine(), Order::kA);
        o.node(Order::kA).switch_outstanding = false;
        o.ask(Order::kD);
        o.phases(1u);
        o.param();
        o.phases(1u);
        o.node(Order::kD).demoted = true;
        o.again(Order::kD);
        o.ask(Order::kA);
        o.phases(1u);
        o.again(Order::kA);
        o.event();
        o.param();
        o.phases(4u);
        CHECK(o.seq == "DpAeDpA");
    }
    SECTION("in an unreachable module's turn it does not: the turn's switch goes (#1352)") {
        o.phases(1u);
        Bk::push_param(o.b.engine(), Order::kA);
        o.again(Order::kA);
        o.node(Order::kA).suspect_or_worse = true;
        Bk::turn_wait(o.b.engine()) = omgp::core::kUnreachableTurnSuperframes;
        o.phases(1u);
        CHECK(o.seq == "AA");
    }
}

TEST_CASE("#1431: a yielding switch gives way only to an event that can be issued, and keeps its "
          "place while it waits [events][us4]") {
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint32_t kNow = 6;
    Bare b;
    b.module(kRefused, kBp);
    b.module(kEvent, kBp);
    b.module(0x22, kBp);
    Bk::set_floor_anchor(b.engine(), 0u, kNow);
    omgp::core::NodeRecord& ev_node = Bk::node(b.engine(), kEvent);

    SECTION("no event pending: the retry goes out in this demand phase") {
        refuse_and_retry(b, kRefused);
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the pending event was drained in an earlier superframe: nothing is left to wait for") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        REQUIRE(Bk::issue_demand(b.engine(), 0)); // the event
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, kNow + 1u);
        CHECK(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("an issuable event takes the slot, and the retry stays queued at the head") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::event_queued(b.engine()) == 0u);
        CHECK(Bk::switches_queued(b.engine()) == 1u);
    }
    SECTION("another module's switch is issued past it, and the retry keeps the head") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        REQUIRE(b.engine().select_channel(0x22, 0u) == CoreStatus::Ok);
        REQUIRE(b.engine().select_channel(kEvent, 0u) == CoreStatus::Ok);
        CHECK(Bk::issue_demand(b.engine(), 0)); // 0x22's: the first that does not yield
        CHECK(Bk::event_queued(b.engine()) == 1u);
        CHECK(Bk::switches_queued(b.engine()) == 2u);
        CHECK(Bk::switch_head(b.engine()) == kRefused);
        CHECK(Bk::node(b.engine(), 0x22).switch_issued);
        CHECK_FALSE(ev_node.switch_issued);
    }
    SECTION("an item dropped behind it does not disturb it") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        REQUIRE(b.engine().select_channel(0x22, 0u) == CoreStatus::Ok);
        Bk::node(b.engine(), 0x22).in_use = false;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::event_queued(b.engine()) == 0u);
        CHECK(Bk::switches_queued(b.engine()) == 1u);
        CHECK(Bk::switch_head(b.engine()) == kRefused);
    }
    SECTION("an issuable event BEHIND one that is not still counts") {
        b.module(0x23, kBp);
        Bk::node(b.engine(), 0x23).event_faulted = true;
        Bk::queue_drain(b.engine(), 0x23);
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 1u);
    }
    // Work-conserving: an event that cannot be issued now holds nothing up.
    SECTION("the event's node is FR-026-faulted") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        ev_node.event_faulted = true;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the event's node is backed off (trunk §7)") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        ev_node.busy.backoff = true;
        ev_node.busy.until_us = 1u;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the event's node has had its turn this superframe (FR-025)") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        ev_node.event_drained_superframe = kNow;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the event's node has left Discovered") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        ev_node.discovery = DiscoveryState::DescriptorUnreadable;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the event's node has left the table (FR-010)") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        ev_node.in_use = false;
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
}

TEST_CASE(
    "#1431: a retry waits for the events queued when its switch was refused, and for no later "
    "one [events][us4]") {
    // Ruled 2026-12-27 ("Maintainer rulings on five design choices", item 4).
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kOld = 0x21;
    constexpr uint8_t kLate = 0x24;
    Bare b;
    b.module(kRefused, kBp);
    for (uint8_t id = kOld; id <= kLate; ++id) {
        b.module(id, kBp);
    }
    uint32_t sf = 1;
    Bk::set_floor_anchor(b.engine(), 0u, sf);
    // One demand item of one more superframe.
    const auto next_item = [&] {
        REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
    };

    SECTION("a backlog that never ends holds it for exactly the events that were there first") {
        const uint8_t old = GENERATE(uint8_t{1}, uint8_t{3});
        for (uint8_t i = 0; i < old; ++i) {
            Bk::queue_drain(b.engine(), static_cast<uint8_t>(kOld + i));
        }
        refuse_and_retry(b, kRefused);
        size_t waited = 0;
        while (Bk::switches_queued(b.engine()) == 1u && waited < 2u * omgp::LIMIT_max_nodes) {
            // Every module has another event as soon as its last one is out.
            for (uint8_t id = kOld; id <= kLate; ++id) {
                bool queued = false;
                for (size_t i = 0; i < Bk::event_queued(b.engine()); ++i) {
                    queued = queued || Bk::queued_at(b.engine(), i) == id;
                }
                Bk::node(b.engine(), id).event_drain_pending = queued;
                Bk::queue_drain(b.engine(), id);
            }
            next_item();
            ++waited;
        }
        CHECK(waited == old + 1u); // the old events' items, then the retry's own
    }
    SECTION("nothing queued at the refusal: an event that arrives before the retry goes after it") {
        refuse(b, kRefused);
        Bk::queue_drain(b.engine(), kLate);
        REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 0u);
        CHECK(Bk::event_queued(b.engine()) == 1u);
    }
    SECTION("an old event drained BEFORE the application retries is not owed again") {
        Bk::queue_drain(b.engine(), kOld);
        refuse(b, kRefused);
        next_item();
        REQUIRE(Bk::event_queued(b.engine()) == 0u);
        Bk::queue_drain(b.engine(), kLate);
        REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("a later event does not stand in for an old one that cannot be sent") {
        Bk::queue_drain(b.engine(), kOld);
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kOld).event_faulted = true;
        Bk::queue_drain(b.engine(), kLate);
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("an old event that FR-028 demotes behind a later one does not hold the retry") {
        Bk::queue_drain(b.engine(), kOld);
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kOld).demoted = true;
        Bk::queue_drain(b.engine(), kLate);
        next_item(); // the next event out would be the later one
        CHECK(Bk::switches_queued(b.engine()) == 0u);
        CHECK(Bk::event_queued(b.engine()) == 2u);
    }
    SECTION("a demoted old event with no other to give way to still goes before the retry") {
        Bk::queue_drain(b.engine(), kOld);
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kOld).demoted = true;
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 1u);
        CHECK(Bk::event_queued(b.engine()) == 0u);
    }
    SECTION("every event demoted: they go in the order they came, so the old one is waited for") {
        Bk::queue_drain(b.engine(), kOld);
        refuse_and_retry(b, kRefused);
        Bk::queue_drain(b.engine(), kLate);
        Bk::node(b.engine(), kOld).demoted = true;
        Bk::node(b.engine(), kLate).demoted = true;
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 1u);
        CHECK(Bk::queue_head(b.engine()) == kLate);
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 0u); // the retry, ahead of the later one
    }
    SECTION("two old events, the first of them demoted: the retry waits for both") {
        Bk::node(b.engine(), kOld).demoted = true;
        Bk::queue_drain(b.engine(), kOld);
        Bk::queue_drain(b.engine(), kOld + 1u); // both old, the second goes first
        refuse_and_retry(b, kRefused);
        next_item();
        next_item();
        CHECK(Bk::event_queued(b.engine()) == 0u);
        CHECK(Bk::switches_queued(b.engine()) == 1u);
    }
    SECTION("the retry spends the yield: the old event still queued does not hold a later switch") {
        Bk::queue_drain(b.engine(), kOld);
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kOld).event_faulted = true;
        next_item();
        REQUIRE(Bk::switches_queued(b.engine()) == 0u);
        Bk::tick_switch_timeouts(b.engine(), b.now_us()); // no declared window: over already
        Bk::queue_drain(b.engine(), kLate);
        next_item(); // the one event #1535 puts before the next switch
        REQUIRE(Bk::event_queued(b.engine()) == 1u);
        Bk::node(b.engine(), kOld).event_faulted = false;
        REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
        next_item();
        CHECK(Bk::switches_queued(b.engine()) == 0u);
        CHECK(Bk::event_queued(b.engine()) == 1u);
    }
}

TEST_CASE("#1431: another module's switches, one after another, go past a waiting retry only once "
          "[events][us4]") {
    // Red team on PR #1529 at df77d8a: a phase in which another module's switch went out sent no
    // event, so it brought the retry no nearer, and a module whose switches settle could supply one
    // for every phase: 512 of them, with neither the retry nor the event sent.
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint8_t kAccepting = 0x22;
    constexpr uint8_t kAnother = 0x23;
    Bare b;
    b.module(kRefused, kBp);
    b.module(kEvent, kBp);
    b.module(kAccepting, kBp);
    b.module(kAnother, kBp);
    uint32_t sf = 1;
    Bk::set_floor_anchor(b.engine(), 0u, sf);
    Bk::queue_drain(b.engine(), kEvent);
    refuse_and_retry(b, kRefused);
    // The module's last switch settled and the application asks for the next at once.
    const auto ask = [&](uint8_t id) {
        omgp::core::NodeRecord& n = Bk::node(b.engine(), id);
        if (n.switch_issued) {
            n.switch_outstanding = false;
            n.switch_issued = false;
        }
        if (!n.switch_outstanding) {
            REQUIRE(b.engine().select_channel(id, 0u) == CoreStatus::Ok);
        }
    };
    // Runs demand phases until the retry is on the wire; answers which phase sent what.
    size_t retry_phase = 0;
    size_t event_phase = 0;
    const auto run = [&](const std::vector<uint8_t>& others) {
        for (size_t phase = 1; phase <= 4u * omgp::LIMIT_max_nodes && retry_phase == 0u; ++phase) {
            for (const uint8_t id : others) {
                ask(id);
            }
            REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
            if (event_phase == 0u && Bk::event_queued(b.engine()) == 0u) {
                event_phase = phase;
            }
            if (Bk::node(b.engine(), kRefused).switch_issued) {
                retry_phase = phase;
            }
            b.finish_transaction();
            Bk::set_floor_anchor(b.engine(), 0u, ++sf);
        }
    };

    SECTION("control: no other module's switch") {
        run({});
        CHECK(event_phase == 1u);
        CHECK(retry_phase == 2u);
    }
    SECTION("one other module") {
        run({kAccepting});
        CHECK(event_phase == 2u); // after that module's first switch, before its second
        CHECK(retry_phase == 3u);
    }
    SECTION("two other modules: each has its one turn first (the 2026-12-22 burst order)") {
        run({kAccepting, kAnother});
        CHECK(event_phase == 3u);
        CHECK(retry_phase == 4u);
    }
    SECTION("a switch another module sent BEFORE the retry was queued is not that turn") {
        Bk::node(b.engine(), kRefused).switch_outstanding = false;
        refuse(b, kRefused); // refused, and the application has not asked again yet
        ask(kAccepting);
        REQUIRE(
            Bk::issue_demand(b.engine(), b.now_us())); // that module's switch, the next accepted
        REQUIRE(Bk::node(b.engine(), kAccepting).switch_issued); // before the retry below
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
        REQUIRE(b.engine().select_channel(kRefused, 0u) == CoreStatus::Ok);
        // As if an event had been drained since that switch, so that #1535 does not hold the next.
        Bk::node(b.engine(), kAccepting).switch_sent_in_turn = 0u;
        run({kAccepting});
        CHECK(event_phase == 2u);
        CHECK(retry_phase == 3u);
    }
}

TEST_CASE("#1431/FR-028: a DEMOTED refused module's retry is still passed only once by another "
          "module's switches [events][us4]") {
    // Red team on PR #1529 at 17a2275: demotion moves the retry behind the others in the ring, so
    // they were looked at before it, and the once-only rule never saw that it was waiting.
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint8_t kAccepting = 0x22;
    Bare b;
    b.module(kRefused, kBp);
    b.module(kEvent, kBp);
    b.module(kAccepting, kBp);
    uint32_t sf = 1;
    Bk::set_floor_anchor(b.engine(), 0u, sf);
    const bool demoted = GENERATE(false, true); // false is the control
    const bool pending = GENERATE(false, true); // an event queued at the refusal, or none
    CAPTURE(demoted, pending);
    if (pending) {
        Bk::queue_drain(b.engine(), kEvent);
    }
    refuse_and_retry(b, kRefused);
    Bk::node(b.engine(), kRefused).demoted = demoted;
    size_t event_phase = 0;
    size_t retry_phase = 0;
    for (size_t phase = 1; phase <= 4u * omgp::LIMIT_max_nodes && retry_phase == 0u; ++phase) {
        omgp::core::NodeRecord& n = Bk::node(b.engine(), kAccepting);
        if (n.switch_issued) { // its last switch settled
            n.switch_outstanding = false;
            n.switch_issued = false;
        }
        if (!n.switch_outstanding) {
            REQUIRE(b.engine().select_channel(kAccepting, 0u) == CoreStatus::Ok);
        }
        REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
        if (pending && event_phase == 0u && Bk::event_queued(b.engine()) == 0u) {
            event_phase = phase;
        }
        if (Bk::node(b.engine(), kRefused).switch_issued) {
            retry_phase = phase;
        }
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, ++sf);
    }
    // The other module's one switch, the event, the retry. With no event to wait for, demotion
    // costs the retry that one switch and no more.
    CHECK(event_phase == (pending ? 2u : 0u));
    CHECK(retry_phase == (pending ? 3u : (demoted ? 2u : 1u)));
}

namespace {

// #1431's yield and once-only rule beside #1352's hold, fallback and turns: every module in one of
// three places, one demand phase per superframe.
struct Mixed {
    static constexpr uint8_t kRefused = 0x20;
    static constexpr uint8_t kEvent = 0x21;
    static constexpr uint8_t kOther = 0x22;
    static constexpr uint8_t kOwn = 0x23;  // unreachable on its own account once own_down() ran
    static constexpr uint8_t kDown = 0x28; // and the next two: behind a SUSPECT backplane
    static constexpr uint8_t kDownBp = kBp + 1u;
    Bare b;
    uint32_t sf = 1;

    Mixed() {
        for (uint8_t id = kRefused; id <= kOwn; ++id) {
            b.module(id, kBp);
        }
        for (uint8_t id = kDown; id < kDown + 3u; ++id) {
            b.module(id, kDownBp);
        }
        Bk::bridge_down(e(), kDownBp, kBp);
        REQUIRE(node(kDown).suspect_or_worse);
        Bk::set_floor_anchor(e(), 0u, sf);
    }
    CoreEngine& e() {
        return b.engine();
    }
    omgp::core::NodeRecord& node(uint8_t id) {
        return Bk::node(e(), id);
    }
    bool sent(uint8_t id) {
        return node(id).switch_issued;
    }
    // The module's last switch, if one went out, is over; the application asks for the next.
    void ask(uint8_t id) {
        omgp::core::NodeRecord& n = node(id);
        if (n.switch_issued) {
            n.switch_outstanding = false;
            n.switch_issued = false;
        }
        if (!n.switch_outstanding) {
            REQUIRE(e().select_channel(id, 0u) == CoreStatus::Ok);
        }
    }
    void own_down() {
        node(kOwn).suspect_or_worse = true;
    }
    void turn_due() {
        Bk::turn_wait(e()) = omgp::core::kUnreachableTurnSuperframes;
    }
    // One demand phase, in a superframe of its own; answers whether it sent anything.
    bool phase() {
        const bool issued = Bk::issue_demand(e(), b.now_us());
        b.finish_transaction(omgp::TRUNK_T_resp_us);
        Bk::set_floor_anchor(e(), 0u, ++sf);
        return issued;
    }
};
constexpr size_t kLongHorizon = 4u * omgp::LIMIT_max_nodes;

} // namespace

TEST_CASE("#1431: Ring::bring_to_front to a place behind the front leaves the items before it "
          "[events][us4]") {
    // Here and not beside its older cases in test_core_types: that binary links no engine code, and
    // the mutation gate stops at the first of a diff's own binaries that leaves no survivor.
    omgp::core::Ring<uint8_t, 4> ring;
    uint8_t out = 0;
    REQUIRE(ring.push(0u)); // wrapped, so an index from the buffer's base shows
    REQUIRE(ring.pop(out));
    for (uint8_t i = 10; i < 14u; ++i) {
        REQUIRE(ring.push(i));
    }
    const auto holds = [&](const std::vector<uint8_t>& want) {
        std::vector<uint8_t> have;
        for (size_t i = 0; i < ring.size(); ++i) {
            have.push_back(ring.at(i));
        }
        return have == want;
    };
    ring.bring_to_front(3, 1);
    CHECK(holds({10u, 13u, 11u, 12u}));
    ring.bring_to_front(0, 2); // nearer the front than the place asked for: left alone
    CHECK(holds({10u, 13u, 11u, 12u}));
    ring.bring_to_front(4, 1); // past the end: left alone
    CHECK(holds({10u, 13u, 11u, 12u}));
}

TEST_CASE("#1431/#1352: behind retries that give way, the ring still serves the best switch first, "
          "and moves nothing else [events][us4]") {
    Mixed m;
    Bk::queue_drain(m.e(), Mixed::kEvent);
    refuse_and_retry(m.b, Mixed::kRefused);
    SECTION("an unreachable module's switch stands before a reachable one's") {
        m.node(Mixed::kOther).demoted = GENERATE(false, true);
        m.ask(Mixed::kDown);
        m.ask(Mixed::kOther);
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kOther)); // its first: the 2026-12-22 burst order
        CHECK(Bk::switch_at(m.e(), 0) == Mixed::kRefused);
        CHECK(Bk::switch_at(m.e(), 1) == Mixed::kDown);
        REQUIRE(m.phase());
        CHECK(Bk::event_queued(m.e()) == 0u);
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kRefused));
    }
    SECTION("two retries give way, and a demoted module's switch stands before another's") {
        refuse_and_retry(m.b, Mixed::kOwn);
        m.node(Mixed::kEvent).demoted = true;
        m.ask(Mixed::kEvent);
        m.ask(Mixed::kOther);
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kOther));
        CHECK_FALSE(m.sent(Mixed::kEvent));
        CHECK(Bk::switch_at(m.e(), 0) == Mixed::kRefused);
        CHECK(Bk::switch_at(m.e(), 1) == Mixed::kOwn);
    }
}

TEST_CASE("#1431/#1352: a retry gives way only to an event the hold on unreachable modules lets "
          "out in this phase [events][us4]") {
    Mixed m;
    SECTION("the event queued at the refusal is held, and a reachable module's never end") {
        Bk::queue_drain(m.e(), Mixed::kDown);
        refuse_and_retry(m.b, Mixed::kRefused);
        size_t retry_phase = 0;
        for (size_t p = 1; p <= kLongHorizon && retry_phase == 0u; ++p) {
            if (Bk::event_queued(m.e()) == 1u) {
                m.node(Mixed::kEvent).event_drain_pending = false;
                Bk::queue_drain(m.e(), Mixed::kEvent);
            }
            (void)m.phase();
            retry_phase = m.sent(Mixed::kRefused) ? p : 0u;
        }
        CHECK(retry_phase == 1u);
    }
    SECTION("nothing is reachable: the event that goes is the ring's head, demoted or not") {
        Bk::queue_drain(m.e(), Mixed::kDown);
        refuse_and_retry(m.b, Mixed::kDown + 1u);
        Bk::queue_drain(m.e(), Mixed::kDown + 2u); // later: not waited for
        m.node(Mixed::kDown).demoted = true;
        REQUIRE(m.phase());
        CHECK_FALSE(m.sent(Mixed::kDown + 1u));
        CHECK(Bk::queue_head(m.e()) == Mixed::kDown + 2u);
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kDown + 1u));
    }
    SECTION("a demoted but reachable module's event goes ahead of a held one") {
        m.node(Mixed::kEvent).demoted = true;
        Bk::queue_drain(m.e(), Mixed::kEvent);
        refuse_and_retry(m.b, Mixed::kRefused);
        Bk::queue_drain(m.e(), Mixed::kDown);
        REQUIRE(m.phase());
        CHECK_FALSE(m.sent(Mixed::kRefused));
        CHECK(Bk::queue_head(m.e()) == Mixed::kDown);
    }
}

TEST_CASE("#1431/#1352: a retry held back with its unreachable module holds nobody else back, and "
          "one that can go out still does [events][us4]") {
    Mixed m;
    SECTION("held: another module's switches go on; served first once its backplane is back") {
        refuse_and_retry(m.b, Mixed::kDown);
        size_t sent = 0;
        for (size_t p = 0; p < 32u; ++p) {
            m.ask(Mixed::kOther);
            m.node(Mixed::kEvent).event_drain_pending = Bk::event_queued(m.e()) != 0u;
            Bk::queue_drain(m.e(), Mixed::kEvent); // so that no phase is left for a held item
            (void)m.phase();
            sent += m.sent(Mixed::kOther) ? 1u : 0u;
        }
        // Every second phase: each switch is over without an event drained, so the waiting event
        // goes before the next one (#1535). The held retry costs it nothing.
        CHECK(sent == 16u);
        CHECK_FALSE(m.sent(Mixed::kDown));
        Bk::bridge_up(m.e(), Mixed::kDownBp);
        REQUIRE_FALSE(m.node(Mixed::kDown).suspect_or_worse);
        m.ask(Mixed::kOther);
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kDown));
    }
    SECTION("nothing is reachable: the once-only rule holds among the unreachable modules") {
        Bk::queue_drain(m.e(), Mixed::kDown + 2u);
        refuse_and_retry(m.b, Mixed::kDown);
        size_t event_phase = 0;
        size_t retry_phase = 0;
        for (size_t p = 1; p <= kLongHorizon && retry_phase == 0u; ++p) {
            m.ask(Mixed::kDown + 1u);
            REQUIRE(m.phase());
            event_phase = event_phase == 0u && Bk::event_queued(m.e()) == 0u ? p : event_phase;
            retry_phase = m.sent(Mixed::kDown) ? p : 0u;
        }
        CHECK(event_phase == 2u);
        CHECK(retry_phase == 3u);
    }
}

TEST_CASE("#1431/#1352: an unreachable module's turn is not lost to the yield or the once-only "
          "rule, and its own event still goes first [events][us4]") {
    Mixed m;
    SECTION("its last switch ended with no event drained: in its turn the next goes all the same, "
            "ahead of its own event (#1535)") {
        m.ask(Mixed::kOwn);
        REQUIRE(m.phase());
        REQUIRE(m.sent(Mixed::kOwn));
        m.node(Mixed::kOwn).switch_outstanding = false;
        m.node(Mixed::kOwn).switch_issued = false;
        Bk::queue_drain(m.e(), Mixed::kOwn);
        m.ask(Mixed::kOwn);
        m.own_down();
        m.turn_due();
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kOwn));
        CHECK(Bk::event_queued(m.e()) == 1u);
    }
    SECTION("another module's event and an older retry wait, but not in this turn") {
        Bk::queue_drain(m.e(), Mixed::kEvent);
        refuse_and_retry(m.b, Mixed::kRefused);
        m.ask(Mixed::kOwn);
        REQUIRE(m.phase());
        REQUIRE(m.sent(Mixed::kOwn)); // past the older retry, once
        answer_busy(m.b, Mixed::kOwn);
        m.node(Mixed::kOwn).switch_issued = false;
        m.ask(Mixed::kOwn);
        m.own_down();
        m.turn_due();
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kOwn));
        CHECK(Bk::turn_wait(m.e()) == 0u);
        CHECK(Bk::event_queued(m.e()) == 1u);
        CHECK(Bk::switches_queued(m.e()) == 1u);
    }
    SECTION("the module's own event, in a floor superframe too: the turn sends it, the next turn "
            "the retry") {
        m.b.module(0x3F, kBp, DiscoveryState::Undiscovered); // keeps the FR-020 floor engaged
        Bk::queue_drain(m.e(), Mixed::kOwn);
        refuse_and_retry(m.b, Mixed::kOwn);
        m.own_down();
        m.turn_due();
        Bk::set_floor_anchor(m.e(), m.sf, m.sf + 1u);
        m.sf += 1u;
        REQUIRE(Bk::floor_defers(m.e()));
        REQUIRE(m.phase());
        CHECK_FALSE(m.sent(Mixed::kOwn));
        CHECK(Bk::event_queued(m.e()) == 0u);
        m.turn_due();
        REQUIRE(m.phase());
        CHECK(m.sent(Mixed::kOwn));
    }
}

TEST_CASE("#1431/#1352: turns add at most themselves to a reachable retry's wait, and serve the "
          "unreachable module's own retries [events][us4]") {
    // The refill that never ends, one demand item per superframe: a reachable module and an
    // unreachable one whose switches are refused each time, one module whose switches settle, and
    // events that never stop from both. A module behind a dead backplane has a retry held besides.
    Mixed m;
    const auto arrive = [&](uint8_t id) {
        bool queued = false;
        for (size_t q = 0; q < Bk::event_queued(m.e()); ++q) {
            queued = queued || Bk::queued_at(m.e(), q) == id;
        }
        m.node(id).event_drain_pending = queued;
        Bk::queue_drain(m.e(), id);
    };
    const auto refused_again = [&](uint8_t id) {
        answer_busy(m.b, id);
        m.node(id).switch_issued = false;
        m.ask(id);
    };
    arrive(Mixed::kEvent);
    arrive(Mixed::kOwn);
    refuse_and_retry(m.b, Mixed::kDown);
    refuse_and_retry(m.b, Mixed::kOwn);
    refuse_and_retry(m.b, Mixed::kRefused);
    m.own_down();
    // One reachable module's event, and one switch each of the two others that can send one.
    constexpr size_t kBound = 1u + 2u;
    size_t waited = 0, turns_waited = 0, longest = 0, retries = 0, own_retries = 0, turns = 0;
    for (size_t p = 0; p < 90u; ++p) {
        m.ask(Mixed::kOther);
        arrive(Mixed::kEvent);
        arrive(Mixed::kOwn);
        uint8_t& wait = Bk::turn_wait(m.e());
        wait = static_cast<uint8_t>(wait + 1u); // one superframe
        const bool due = wait >= omgp::core::kUnreachableTurnSuperframes;
        (void)m.phase();
        const bool turn = due && wait == 0u;
        turns += turn ? 1u : 0u;
        if (m.sent(Mixed::kOwn)) {
            ++own_retries;
            refused_again(Mixed::kOwn);
        }
        if (m.sent(Mixed::kRefused)) {
            ++retries;
            waited = 0;
            turns_waited = 0;
            refused_again(Mixed::kRefused);
        } else {
            ++waited;
            turns_waited += turn ? 1u : 0u;
            longest = std::max(longest, waited - turns_waited);
        }
    }
    CHECK(longest <= kBound);
    CHECK(retries >= 90u / (kBound + 2u));
    CHECK(turns == 9u);
    CHECK(own_retries == 3u); // one kind of its demand goes first in each three turns
    CHECK_FALSE(m.sent(Mixed::kDown));
}

TEST_CASE(
    "#1431: the event a retry waits for, and the oldest retry, are found wherever they stand in "
    "a full ring [events][us4]") {
    // Every other case queues a handful, so a walk that stopped short would go unseen.
    constexpr uint8_t kRefused = omgp::ADDR_module_min;
    constexpr uint8_t kLast = omgp::ADDR_module_max;
    Bare b;
    for (uint8_t id = kRefused; id <= kLast; ++id) {
        b.module(id, kBp);
    }
    CoreEngine& e = b.engine();
    Bk::set_floor_anchor(e, 0u, 1u);

    SECTION("the only event that can be sent is the last of the ring") {
        for (uint8_t id = kRefused + 1u; id <= kLast; ++id) {
            Bk::queue_drain(e, id);
            Bk::node(e, id).event_faulted = id != kLast;
        }
        refuse_and_retry(b, kRefused);
        const size_t queued = Bk::event_queued(e);
        REQUIRE(Bk::issue_demand(e, b.now_us()));
        CHECK_FALSE(Bk::node(e, kRefused).switch_issued);
        CHECK(Bk::event_queued(e) == queued - 1u);
    }

    SECTION("an empty ring that has been full names no event, whatever it held before") {
        for (int round = 0; round < 2; ++round) { // every slot written, whatever the ring's size
            for (uint8_t id = kRefused; id <= kLast; ++id) {
                Bk::node(e, id).event_drain_pending = false;
                Bk::queue_drain(e, id);
            }
            Bk::empty_event_ring(e);
        }
        refuse_and_retry(b, kRefused);
        REQUIRE(Bk::issue_demand(e, b.now_us()));
        CHECK(Bk::node(e, kRefused).switch_issued);
    }

    SECTION("a demoted retry stands behind every other demoted module's switch") {
        // kLast has sent a switch since the retry was accepted, so its next one waits: what goes
        // out is the first switch of one of the modules between them.
        refuse(b, kRefused);
        for (uint8_t id = kRefused; id < kLast; ++id) {
            Bk::node(e, id).demoted = true;
        }
        for (uint8_t id = kRefused + 1u; id < kLast; ++id) {
            REQUIRE(e.select_channel(id, 0u) == CoreStatus::Ok);
        }
        REQUIRE(e.select_channel(kRefused, 0u) == CoreStatus::Ok);
        omgp::core::NodeRecord& last = Bk::node(e, kLast);
        REQUIRE(e.select_channel(kLast, 0u) == CoreStatus::Ok);
        REQUIRE(Bk::issue_demand(e, b.now_us()));
        REQUIRE(last.switch_issued); // its first: not demoted, so ahead of them all
        b.finish_transaction();
        Bk::set_floor_anchor(e, 0u, 2u);
        last.switch_outstanding = false; // settled
        last.switch_issued = false;
        REQUIRE(e.select_channel(kLast, 0u) == CoreStatus::Ok);
        REQUIRE(Bk::issue_demand(e, b.now_us()));
        CHECK_FALSE(last.switch_issued);
        CHECK(Bk::node(e, kRefused + 1u).switch_issued);
    }
}

namespace {

enum class EventNode { Honest, Faulted, BackedOff };

// The bound on every retry's wait, over combinations of demotion, the FR-020 floor, the budget and
// several refused modules, for one state of the first event's module.
void check_every_retry_is_bounded(EventNode kind) {
    // One item is sent per demand phase. Every refused module is refused again whenever its retry
    // goes out, every other module's switch settles at once, and both are asked again at once: the
    // refill that never ends. What is counted for each retry is the items sent while it waits.
    // The combinations are the ones listed here and no others.
    constexpr uint8_t kRefused = 0x20;      // and the next two
    constexpr uint8_t kEvents = 0x28;       // and the next two: one event each
    constexpr uint8_t kAccepting = 0x30;    // and the next
    constexpr uint8_t kNeverAnswers = 0x3F; // keeps the FR-020 floor engaged
    constexpr size_t kOthers = 2;           // modules whose switches settle
    constexpr size_t kEventNodes = 3;
    size_t retries = 0;
    for (unsigned mask = 0; mask < 32u; ++mask) {
        for (unsigned opt = 0; opt < 8u; ++opt) {
            for (size_t refusing = 1; refusing <= 3u; ++refusing) {
                const bool floor = (opt & 1u) != 0u;
                const bool late = (opt & 2u) != 0u;  // events keep arriving
                const bool tight = (opt & 4u) != 0u; // each phase follows one with no budget
                Bare b(Bare::Wire::Ack);
                CoreEngine& e = b.engine();
                const auto demote = [&](uint8_t id, unsigned bit) {
                    b.module(id, kBp);
                    Bk::node(e, id).demoted = (mask & (1u << bit)) != 0u;
                    Bk::node(e, id).last_measured_duration_us = 1000u;
                };
                for (size_t i = 0; i < refusing; ++i) {
                    demote(static_cast<uint8_t>(kRefused + i), i == 0u ? 0u : 1u);
                }
                for (size_t i = 0; i < kEventNodes; ++i) {
                    demote(static_cast<uint8_t>(kEvents + i), i == 0u ? 2u : 3u);
                }
                for (size_t i = 0; i < kOthers; ++i) {
                    demote(static_cast<uint8_t>(kAccepting + i), 4u);
                }
                if (floor) {
                    b.module(kNeverAnswers, kBp, DiscoveryState::Undiscovered);
                }
                omgp::core::NodeRecord& first = Bk::node(e, kEvents);
                first.event_faulted = kind == EventNode::Faulted;
                first.busy.backoff = kind == EventNode::BackedOff;
                first.busy.until_us = UINT64_MAX;
                const auto arrive = [&] {
                    const size_t events = Bk::event_queued(e);
                    if (events == kEventNodes) {
                        return; // one each: nothing to add
                    }
                    bool queued[kEventNodes] = {};
                    for (size_t q = 0; q < events; ++q) {
                        queued[Bk::queued_at(e, q) - kEvents] = true;
                    }
                    for (size_t i = 0; i < kEventNodes; ++i) {
                        const uint8_t id = static_cast<uint8_t>(kEvents + i);
                        Bk::node(e, id).event_drain_pending = queued[i];
                        Bk::queue_drain(e, id);
                    }
                };
                uint32_t sf = 1;
                uint32_t anchor = 0;
                Bk::set_floor_anchor(e, 0u, sf);
                arrive();
                size_t waited[3] = {}; // events and switches
                size_t others[3] = {}; // the non-event work #1571 lets go
                size_t bound[3] = {};
                const auto ask_again = [&](size_t i) {
                    const uint8_t id = static_cast<uint8_t>(kRefused + i);
                    answer_busy(b, id);
                    // The events queued at the refusal, and one switch of each other module.
                    bound[i] = Bk::event_queued(e) + (refusing - 1u) + kOthers;
                    waited[i] = 0;
                    others[i] = 0;
                    Bk::node(e, id).switch_issued = false;
                    REQUIRE(e.select_channel(id, 0u) == CoreStatus::Ok);
                };
                for (size_t i = 0; i < refusing; ++i) {
                    REQUIRE(e.select_channel(static_cast<uint8_t>(kRefused + i), 0u) ==
                            CoreStatus::Ok);
                    ask_again(i);
                }
                INFO("demoted mask " << mask << ", event node " << static_cast<int>(kind)
                                     << ", floor " << floor << ", late events " << late
                                     << ", no budget first " << tight << ", refused modules "
                                     << refusing);
                // One flag each, checked once below: this is the inner loop of 768 runs a case,
                // and the mutation run gives one case 20 s in all.
                bool within = true;
                bool accepted = true; // every switch the case asked for
                bool one_sent = true; // one item per phase
                bool kept = true;     // a phase with no budget loses nothing
                for (size_t phase = 0; phase < 40u && within; ++phase) {
                    for (size_t i = 0; i < kOthers; ++i) {
                        const uint8_t id = static_cast<uint8_t>(kAccepting + i);
                        omgp::core::NodeRecord& n = Bk::node(e, id);
                        if (n.switch_issued || !n.switch_outstanding) {
                            n.switch_outstanding = false;
                            n.switch_issued = false;
                            accepted = e.select_channel(id, 0u) == CoreStatus::Ok && accepted;
                        }
                    }
                    if (late) {
                        arrive();
                    }
                    if (tight) {
                        Bk::spend_budget(e, 0u);
                        const size_t before = Bk::switches_queued(e);
                        kept = !Bk::issue_demand(e, b.now_us()) &&
                               Bk::switches_queued(e) == before && kept;
                        b.finish_transaction(omgp::TRUNK_T_resp_us);
                        Bk::set_floor_anchor(e, anchor, ++sf);
                    }
                    const size_t switches = Bk::switches_queued(e);
                    const size_t events = Bk::event_queued(e);
                    one_sent = Bk::issue_demand(e, b.now_us()) && one_sent;
                    // An event or a switch, or the non-event work behind them (#1571).
                    const size_t left = Bk::switches_queued(e) + Bk::event_queued(e);
                    const bool other = left == switches + events;
                    one_sent = (other ? floor : left + 1u == switches + events) && one_sent;
                    if (floor && Bk::event_queued(e) < events) {
                        anchor = sf;
                    }
                    b.finish_transaction(omgp::TRUNK_T_resp_us);
                    for (size_t i = 0; i < refusing; ++i) {
                        if (Bk::node(e, static_cast<uint8_t>(kRefused + i)).switch_issued) {
                            ++retries;
                            ask_again(i);
                        } else {
                            ++(other ? others : waited)[i];
                            within = within && waited[i] <= bound[i] && others[i] <= 1u;
                        }
                    }
                    Bk::set_floor_anchor(e, anchor, ++sf);
                }
                CHECK(within);
                CHECK(accepted);
                CHECK(one_sent);
                CHECK(kept);
            }
        }
    }
    CHECK(retries > 0u);
}

} // namespace

TEST_CASE(
    "#1431: the bound on every retry's wait, over combinations of demotion, the FR-020 floor, "
    "the budget and several refused modules — the first event's module honest [events][us4]") {
    check_every_retry_is_bounded(EventNode::Honest);
}

TEST_CASE(
    "#1431: the bound on every retry's wait, over combinations of demotion, the FR-020 floor, "
    "the budget and several refused modules — the first event's module held by an FR-026 fault "
    "[events][us4]") {
    check_every_retry_is_bounded(EventNode::Faulted);
}

TEST_CASE(
    "#1431: the bound on every retry's wait, over combinations of demotion, the FR-020 floor, "
    "the budget and several refused modules — the first event's module held by a busy back-off "
    "[events][us4]") {
    check_every_retry_is_bounded(EventNode::BackedOff);
}

TEST_CASE("#1431/FR-005: a waiting retry and the superframe budget — nothing is lost, and each "
          "superframe still sends one item [events][us4]") {
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint64_t kCostUs = 1000;
    Bare b;
    b.module(kRefused, kBp);
    b.module(kEvent, kBp);
    b.module(0x22, kBp);
    Bk::set_floor_anchor(b.engine(), 0u, 1u);

    SECTION("the event does not fit although the switch would: the next superframe sends it") {
        Bk::queue_drain(b.engine(), kEvent);
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kEvent).last_measured_duration_us = kCostUs;
        Bk::node(b.engine(), kRefused).last_measured_duration_us = 1u;
        Bk::spend_budget(b.engine(), kCostUs - 1u);
        CHECK_FALSE(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::event_queued(b.engine()) == 1u);
        CHECK(Bk::switches_queued(b.engine()) == 1u);
        b.finish_transaction(); // the next superframe's budget: its first item always fits
        Bk::set_floor_anchor(b.engine(), 0u, 2u);
        CHECK(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::event_queued(b.engine()) == 0u);
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, 3u);
        CHECK(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
    }
    SECTION("the retry itself does not fit: it keeps its place and goes before a later event") {
        refuse_and_retry(b, kRefused);
        Bk::node(b.engine(), kRefused).last_measured_duration_us = kCostUs;
        Bk::spend_budget(b.engine(), kCostUs - 1u);
        Bk::queue_drain(b.engine(), kEvent);
        CHECK_FALSE(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::switches_queued(b.engine()) == 1u);
        b.finish_transaction();
        Bk::set_floor_anchor(b.engine(), 0u, 2u);
        CHECK(Bk::issue_demand(b.engine(), b.now_us()));
        CHECK(Bk::switches_queued(b.engine()) == 0u);
        CHECK(Bk::event_queued(b.engine()) == 1u);
    }
}

TEST_CASE("#1431/FR-020: a retry is not passed over in a floor superframe once other work has had "
          "its one turn (#1571) [events][us4]") {
    // The yield gives way to an EVENT (ruling 2026-12-26, item 5) and to nothing else. In a
    // superframe where the FR-020 floor defers the event ring, the event is not going out, so
    // passing the switch over would hand the slot to an IDENTIFY, a descriptor chunk or a
    // parameter operation. #1571 (ruling 2026-12-29) puts ONE of those ahead of it, and no more.
    // That one is spent here: refuse() refuses a switch this engine never sent, so none is owed.
    constexpr uint8_t kRefused = 0x20;
    constexpr uint8_t kEvent = 0x21;
    constexpr uint8_t kNeverAnswers = 0x22; // keeps non_event_demand_pending() true for ever
    Bare b;
    b.module(kRefused, kBp);
    b.module(kEvent, kBp);
    b.module(kNeverAnswers, kBp, DiscoveryState::Undiscovered);
    Bk::queue_drain(b.engine(), kEvent);
    refuse_and_retry(b, kRefused);

    SECTION("the switch goes out and the IDENTIFY does not") {
        Bk::set_floor_anchor(b.engine(), 5u, 6u);
        REQUIRE(Bk::floor_defers(b.engine()));
        CHECK(Bk::issue_demand(b.engine(), 0));
        CHECK(Bk::switches_queued(b.engine()) == 0u); // the retry reached the wire
        CHECK(Bk::event_queued(b.engine()) == 1u);    // deferred by the floor, keeps its place
        CHECK(Bk::node(b.engine(), kNeverAnswers).discovery == DiscoveryState::Undiscovered);
    }
    SECTION("so the wait is bounded in SUPERFRAMES too, with the floor engaged") {
        // A steady honest event source — one fresh event per superframe — plus a module that never
        // answers IDENTIFY, which is the worst case for the retry: every second superframe is a
        // floor superframe. Each superframe either drains the event (the yield) or, being a floor
        // superframe, issues the retry, so the retry waits for the one drain and no more.
        uint32_t anchor = 0; // the superframe an event was last drained in, as the engine tracks it
        uint32_t sf = 1;
        size_t waited = 0;
        for (; sf <= 2u * omgp::LIMIT_max_nodes; ++sf) {
            Bk::node(b.engine(), kEvent).event_drain_pending = false;
            if (Bk::event_queued(b.engine()) == 0u) {
                Bk::queue_drain(b.engine(), kEvent);
            }
            Bk::set_floor_anchor(b.engine(), anchor, sf);
            const size_t events_before = Bk::event_queued(b.engine());
            REQUIRE(Bk::issue_demand(b.engine(), b.now_us()));
            if (Bk::switches_queued(b.engine()) == 0u) {
                break; // the retry reached the wire
            }
            if (Bk::event_queued(b.engine()) < events_before) {
                anchor = sf; // an event went out: the next superframe is a floor superframe
            }
            ++waited;
            b.finish_transaction();
        }
        INFO("the retry waited " << waited << " superframes");
        CHECK(Bk::switches_queued(b.engine()) == 0u);
        CHECK(waited <= 2u); // measured 2026-12-27: 1 (printed by the INFO above on failure)
    }
}

// =================================================================================================
// #1367: protocol-l3 §3.1's response/error-flag rules at the two handlers of the event path. "A
// message with bit1 set and bit0 clear is not a response and is not read as an answer", and one
// carrying the request's own opcode with bit1 set is malformed: its payload is not interpreted.
// Each refused shape is the control's own bytes with only the flags byte changed.
// =================================================================================================

namespace {

constexpr uint8_t kFlagsBoth = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);
// The first three have bit0 clear; the last two are bit0 AND bit1 on the request's own opcode.
constexpr uint8_t kRefusedFlags[] = {0x00u, omgp::FLAG_error, 0xFEu, kFlagsBoth, 0xFFu};
// An ordinary answer, without and with the reserved bits a receiver ignores (protocol-l3 §3).
constexpr uint8_t kOrdinaryFlags[] = {omgp::FLAG_response, 0xFDu};

// The flags byte is the header's fourth (protocol-l3 §3). Written over the encoded message because
// encode_header() refuses to emit a reserved bit.
void set_flags(Msg& m, uint8_t flags) {
    m.buf[3] = flags;
    l3::Header h{};
    l3::Bytes body{};
    REQUIRE(l3::decode_message(m.ev.response.payload, m.ev.response.len, h, body) ==
            l3::Status::Ok);
    REQUIRE(h.flags == flags); // the premise: the message DECODES
}

// Every conforming answer that carries no payload these handlers read; `own` is the request's
// opcode. Each keeps the outcome it had before #1367, which here is: nothing happens.
struct ConformingAnswer {
    const char* what;
    uint8_t opcode;
    uint8_t flags;
    std::vector<uint8_t> payload;
};
std::vector<ConformingAnswer> conforming_answers(uint8_t own) {
    uint8_t unallocated = 0;
    for (unsigned c = 0xFFu; c > 0u && unallocated == 0u; --c) {
        bool known = false;
        for (const uint8_t k : omgp::ERROR_CODES) {
            known = known || k == static_cast<uint8_t>(c);
        }
        unallocated = known ? uint8_t{0} : static_cast<uint8_t>(c);
    }
    REQUIRE(unallocated != 0u);
    return {
        {"an empty payload with bit0", own, omgp::FLAG_response, {}},
        {"an ERROR with bit0 only", omgp::OP_ERROR, omgp::FLAG_response, {omgp::ERR_BUSY}},
        {"an ERROR with bit0 and bit1", omgp::OP_ERROR, kFlagsBoth, {omgp::ERR_BUSY}},
        {"an unknown opcode with bit0", 0xFEu, omgp::FLAG_response, {0x01u, 0x01u}},
        {"an ERROR with an unallocated code", omgp::OP_ERROR, kFlagsBoth, {unallocated}},
        {"an ERROR with an over-long detail", omgp::OP_ERROR, kFlagsBoth,
         std::vector<uint8_t>(omgp::LIMIT_error_detail_max + 2u, omgp::ERR_INTERNAL)},
    };
}

} // namespace

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a GET_STATUS answer that is not a response, "
          "or carries the error flag, queues no event drain and moves no sweep cursor") {
    auto check = [](Msg& m, uint8_t flags, bool counted) {
        Bare b;
        b.module(0x20, kBp);
        set_flags(m, flags);
        Bk::set_tx(b.engine(), kBp, kBp);
        Bk::on_status(b.engine(), m.ev, 0);
        CHECK(Bk::event_queued(b.engine()) == (counted ? 1u : 0u));
        CHECK(Bk::node(b.engine(), 0x20).event_drain_pending == counted);
        CHECK(Bk::backplane(b.engine(), kBp).event_sweep_next_id == (counted ? 0x21 : kMin));
    };
    Msg m;
    status_msg(m, kBp, 3);
    for (const uint8_t flags : kRefusedFlags) {
        INFO("flags " << static_cast<unsigned>(flags));
        check(m, flags, false);
    }
    for (const uint8_t flags : kOrdinaryFlags) {
        INFO("CONTROL: flags " << static_cast<unsigned>(flags));
        check(m, flags, true);
    }
    for (const ConformingAnswer& c : conforming_answers(omgp::OP_GET_STATUS)) {
        INFO("CONTROL: " << c.what);
        build_msg(m, c.opcode, kBp, c.payload.data(), c.payload.size());
        check(m, c.flags, false);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a GET_EVENT answer that is not a response, or "
          "carries the error flag, delivers no event, re-queues nothing and leaves the flood run") {
    // `run` is FR-026's count after the answer, from 7; `outcomes` how many events were delivered
    // and how many drains re-queued.
    auto check = [](Msg& m, uint8_t flags, unsigned run, size_t outcomes) {
        Bare b;
        b.module(0x20, kBp);
        Bk::node(b.engine(), 0x20).event_more_run = 7;
        set_flags(m, flags);
        Bk::set_tx(b.engine(), kBp, 0x20);
        Bk::on_event_drain(b.engine(), m.ev, 0);
        CHECK(Bk::node(b.engine(), 0x20).event_more_run == run);
        CHECK(Bk::event_queued(b.engine()) == outcomes);
        CHECK(Bk::arena_next(b.engine()) == outcomes);
        b.engine().drain_callbacks();
        CHECK(b.recorder().deliveries.size() == outcomes);
    };
    // An event with a backlog behind it, which extends the run, and an EVT_NONE, which ends it.
    Msg backlog;
    event_msg(backlog, 0x20, 3, {0x41});
    Msg empty;
    l3::GetEventResp none{};
    none.event_type = omgp::EVT_NONE;
    uint8_t p[8];
    size_t w = 0;
    REQUIRE(l3::encode_get_event_resp(none, p, sizeof p, w) == l3::Status::Ok);
    build_msg(empty, omgp::OP_GET_EVENT, 0x20, p, w);

    for (const uint8_t flags : kRefusedFlags) {
        INFO("flags " << static_cast<unsigned>(flags));
        check(backlog, flags, 7u, 0u);
        check(empty, flags, 7u, 0u);
    }
    for (const uint8_t flags : kOrdinaryFlags) {
        INFO("CONTROL: flags " << static_cast<unsigned>(flags));
        check(backlog, flags, 8u, 1u);
        check(empty, flags, 0u, 0u);
    }
    for (const ConformingAnswer& c : conforming_answers(omgp::OP_GET_EVENT)) {
        INFO("CONTROL: " << c.what);
        Msg m;
        build_msg(m, c.opcode, 0x20, c.payload.data(), c.payload.size());
        check(m, c.flags, 7u, 0u);
    }
}
