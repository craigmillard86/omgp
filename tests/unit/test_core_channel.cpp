// CoreEngine's channel switch — spec User Story 3 end to end (tasks.md T033, written first and
// made to pass by T034/T035/T036). Driven against a real CoreEngine over the real link::Master and
// link::HealthTracker it owns, answered by MockL3Node (R-08) on a FakeClock: no hand-built frames,
// no wall clock (CLAUDE.md rule 3).
//
// Spec: specs/003-host-core-engine/spec.md FR-011 (an acknowledged SELECT_CHANNEL is ACCEPTED, not
// complete; the drained CHANNEL_SETTLED is the completion), FR-012 (the timeout is the requested
// channel's descriptor-declared switching time), FR-013 (a switch still outstanding when that
// timeout elapses is REPORTED, not left silent), FR-021 (no callback from run_superframe());
// data-model.md §3 (NodeRecord's switch_outstanding/switch_channel/switch_deadline_us), §7
// (LifecycleKind::ChannelSettled / ChannelSwitchTimedOut), §8a (the pending-delivery rings);
// contracts/core-cpp.md §Engine (select_channel's signature and its refusal contract).
// Documents: docs/protocol-l3.md §3.2 (accept-then-settle; "the host uses the descriptor's
// declared switching time as its timeout"), §3.4 (CHANNEL_SETTLED 0x01, detail `u8 channel,
// u8 seq`, and the host rule "accept ... only for the channel currently outstanding a switch on
// that node"), §4.1 record 0x11 SWITCHING (`u16 settle_ms`); docs/omgp-spec-v0.7.md §7.
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT (CLAUDE.md rule 11).
//   * It IS an oracle for: what select_channel() accepts and refuses; that an accepted switch
//     reaches the wire exactly once; that the ACKNOWLEDGEMENT alone reports nothing; that a
//     drained CHANNEL_SETTLED for the channel asked for reports ChannelSettled once; that a
//     switch which never settles reports ChannelSwitchTimedOut once, at or after the deadline the
//     descriptor's own settle_ms fixes and never before it; and that the timeout is not transport
//     failure (no SUSPECT, no failure accounting, no re-issue).
//   * It is NOT an oracle for the SELECT_CHANNEL payload's own bytes read off the wire. The
//     transcript (T023) carries opcode/dst/node_id and no payload. The requested channel is
//     observed INDIRECTLY, and only in the settle cases: MockL3Node echoes the request's own
//     channel back as CHANNEL_SETTLED's first detail byte (tests/support/mock_l3_node.cpp), and
//     the engine accepts a settle only for the channel it asked for — so `the completion is
//     reported only once CHANNEL_SETTLED is drained` fails if the wrong index went out.
//   * It is NOT an oracle for the §3.3 cross-check against a module's own GET_STATUS
//     `active_channel`: this feature polls BACKPLANES, never modules (FR-002, issue_next()), so no
//     module status block reaches the engine at all. Recorded in docs/OPEN-QUESTIONS.md
//     (2026-12-20) and asserted nowhere here.
//   * It is NOT an oracle for un-muting, mute ordering or any audio-path consequence (trunk §7
//     puts those with L4), nor for L2 retry policy, which is link::Master's and is consumed here.
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_payload.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"
#include "required_records.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::CoreStatus;
using omgp::core::DiscoveryState;
using omgp::core::kUsPerMs;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::NodeRecord;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp_test::ChannelStep;
using omgp_test::DescChunkStep;
using omgp_test::EventStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

// The private state these cases read. CoreEngineTestSeam is forward-declared and friended by
// core_engine.hpp so a test can name it without a public setter existing; each test binary defines
// the accessors it needs. Only set_l3_seq() writes engine state, and only the request counter
// (see its note): this file's subject is the production path from select_channel() to a
// delivered outcome.
namespace omgp::core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    // The per-superframe settle-timeout sweep, called directly: what `the sweep covers the WHOLE
    // module address window` is the oracle for is the sweep's own BOUNDS, and a scripted rig cannot
    // reach them — R-06 assigns node ids first-fit from ADDR_module_min, so no rig of fifteen
    // backplanes puts an outstanding switch at the top of the window. Reaching it through
    // open_superframe() instead would also fix the instant the sweep runs at to whenever a
    // superframe happens to open, and the deadline INSTANT is half of what that case asserts.
    static void tick_switch_timeouts(CoreEngine& engine, uint64_t now_us) {
        engine.tick_switch_timeouts(now_us);
    }
    // The channel-switch demand ring's depth: what "refused, nothing queued" is asserted against.
    static size_t channel_queued(CoreEngine& engine) {
        return engine.channel_queue_.size();
    }
    // §8a's lifecycle ring read WITHOUT delivering anything, which is what makes FR-021's two
    // halves separable: that a superframe ENQUEUED an outcome, and that it invoked no callback
    // doing so. Reading it by draining would conflate them.
    static size_t lifecycle_pending(CoreEngine& engine, LifecycleKind kind) {
        size_t n = 0;
        for (size_t i = 0; i < engine.pending_lifecycle_.size(); ++i) {
            if (engine.pending_lifecycle_.at(i).kind == kind) {
                ++n;
            }
        }
        return n;
    }
    // The engine's L3 request counter (protocol-l3 §3's `seq`), read and — for the one case whose
    // subject is the counter WRAPPING between a switch and its settle — pinned. Pinning it changes
    // no behaviour the engine checks: the counter is a correlation tag the engine never compares
    // against an answer's header, and the module double echoes whatever it was sent.
    static uint8_t l3_seq(CoreEngine& engine) {
        return engine.l3_seq_;
    }
    static void set_l3_seq(CoreEngine& engine, uint8_t seq) {
        engine.l3_seq_ = seq;
    }
    // #1367: whether a SELECT_CHANNEL is outstanding at link::Master, and that transaction
    // concluded with `msg` as its answer: the call link::Master's own terminal event makes, stamped
    // with the src it would report. For the answers MockL3Node cannot build, whose flags always
    // conform. The answer the double does send then finds nothing outstanding and is dropped
    // (complete_request()'s first line).
    static bool select_channel_outstanding(const CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::SelectChannel;
    }
    static void answer_outstanding(CoreEngine& engine, const uint8_t* msg, size_t len,
                                   uint64_t now_us) {
        omgp::link::MasterEvent ev{};
        ev.kind = omgp::link::MasterEvent::Answered;
        ev.response.src = engine.tx_addr_;
        ev.response.dst = omgp::ADDR_host;
        ev.response.response = true;
        ev.response.payload = msg;
        ev.response.len = static_cast<uint8_t>(len);
        engine.complete_request(ev, now_us);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// How long after its deadline a timeout may still be reported, in simulated time. The check runs
// once per superframe (open_superframe(), the same cadence trunk §7's SUSPECT -> OFFLINE tick and
// FR-026's fault hold already use), so the deadline is observed at the first superframe that OPENS
// at or after it — and a superframe stretches past TRUNK_T_poll_us whenever its enrolment probe
// lands on a silent address, which in these rigs it always does (trunk §7: "the superframe that
// issues it stretches accordingly"). MEASURED at ~2 superframes on the rigs below; four periods is
// the bound asserted, with the slack stated rather than tuned away. The LOWER bound (never before
// the deadline) is the half that needs no slack and is asserted exactly.
uint64_t timeout_slack_us() {
    return 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
}

// A generous budget, in simulated time, for a case waiting on a TRANSACTION rather than on a
// deadline — the switch reaching the wire, its acceptance, and the GET_EVENT that drains a settle.
// Twenty superframes: each of those is one demand slot, and the channel ring is served first.
uint64_t transaction_budget_us() {
    return 20u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
}

// --- the transcript (T023), stamped with the simulated instant each request went out ----------

struct Line {
    TranscriptEntry entry;
    uint64_t at_us;
};

struct Transcript {
    std::vector<Line> lines;
    const uint64_t* now = nullptr;

    static void record(void* ctx, const TranscriptEntry& e) {
        Transcript* self = static_cast<Transcript*>(ctx);
        self->lines.push_back(Line{e, self->now == nullptr ? 0u : *self->now});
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
    size_t count(uint8_t opcode) const {
        size_t n = 0;
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode) {
                ++n;
            }
        }
        return n;
    }
    // The trunk address a given opcode went to, the first time it was issued for `node_id`
    // (trunk §5: a module's frame is addressed to its backplane, which bridges by L3 node id).
    uint8_t first_dst(uint8_t opcode, uint8_t node_id) const {
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id) {
                return l.entry.dst;
            }
        }
        FAIL("no transcript line for that opcode and node");
        return 0;
    }
    // The node a given opcode went out for the FIRST time — the channel ring's service order read
    // off the wire rather than off the ring.
    uint8_t first_node(uint8_t opcode) const {
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode) {
                return l.entry.node_id;
            }
        }
        FAIL("no transcript line for that opcode");
        return 0;
    }
    // The simulated instant `opcode` first went out for `node_id` — the instant FR-012's declared
    // switching window starts at, read off the wire rather than assumed from the API call.
    uint64_t at_us_of(uint8_t opcode, uint8_t node_id) const {
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id) {
                return l.at_us;
            }
        }
        FAIL("no transcript line for that opcode and node");
        return 0;
    }
    // The superframe that carried `opcode` for `node_id`, the first time it did: what "these two
    // requests did not share a superframe" is asserted against (FR-004/FR-005).
    uint32_t superframe_of(uint8_t opcode, uint8_t node_id) const {
        for (const Line& l : lines) {
            if (l.entry.opcode == opcode && l.entry.node_id == node_id) {
                return l.entry.superframe;
            }
        }
        FAIL("no transcript line for that opcode and node");
        return 0;
    }
    // The transcript position at which `opcode` first went out for `node_id`: wire ORDER, finer
    // than superframe_of() when the budget lets two requests share one superframe (FR-004).
    size_t index_of(uint8_t opcode, uint8_t node_id) const {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].entry.opcode == opcode && lines[i].entry.node_id == node_id) {
                return i;
            }
        }
        FAIL("no transcript line for that opcode and node");
        return 0;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().entry.superframe;
    }
};

// --- deliveries (data-model.md §8a: only drain_callbacks() ever calls back) --------------------

struct Delivery {
    LifecycleEvent ev{};
    uint64_t at_us = 0;
    uint8_t detail[2] = {}; // CHANNEL_SETTLED's own `u8 channel, u8 seq` (protocol-l3 §3.4)
    uint8_t detail_len = 0;
};

struct Recorder {
    std::vector<Delivery> deliveries;
    const uint64_t* now = nullptr;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        Recorder* self = static_cast<Recorder*>(ctx);
        Delivery d{};
        d.ev = ev;
        d.at_us = self->now == nullptr ? 0u : *self->now;
        if (ev.module_event_detail != nullptr) {
            d.detail_len = ev.module_event_detail_len < sizeof d.detail
                               ? ev.module_event_detail_len
                               : static_cast<uint8_t>(sizeof d.detail);
            for (uint8_t i = 0; i < d.detail_len; ++i) {
                d.detail[i] = ev.module_event_detail[i];
            }
        }
        self->deliveries.push_back(d);
    }
    static void on_param_result(void*, ParamRequestId, ParamResult) {}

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
    // BY VALUE: a pointer into `deliveries` dangles the moment a later step grows the vector, and
    // every case that reads a delivery goes on running the rig afterwards.
    Delivery first(LifecycleKind kind) const {
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == kind) {
                return d;
            }
        }
        FAIL("no delivery of the requested kind");
        return Delivery{};
    }
    void clear() {
        deliveries.clear();
    }
};

// --- descriptors ------------------------------------------------------------------------------

// A descriptor a real module could serve, carrying the SWITCHING record (protocol-l3 §4.1, type
// 0x11) whose `settle_ms` IS the host's timeout for this module (§3.2, spec FR-012). Built with
// the real DescriptorWriter, so the IDENTIFY response advertising its length and CRC is one the
// engine's own reassembly accepts.
struct Descriptor {
    std::vector<uint8_t> bytes;
    uint16_t crc = 0;
};

Descriptor make_descriptor(uint16_t settle_ms, bool with_switching = true) {
    uint8_t buf[omgp::LIMIT_max_descriptor_bytes];
    omgp::l3::DescriptorWriter writer(buf, sizeof buf);
    REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{omgp::MODULE_TYPE_CODES[0]}) ==
            omgp::l3::Status::Ok);
    const char* name = "channel-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x0101, 1, 1}) == omgp::l3::Status::Ok);
    // Two channels, so a second index is a real target and not an invention (protocol-l3 §4.1's
    // CHANNEL record, type 0x10).
    const char* clean = "Clean";
    const char* lead = "Lead";
    REQUIRE(writer.add_channel(omgp::l3::ChannelRec{
                0, omgp::l3::Str{reinterpret_cast<const uint8_t*>(clean), 5}}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_channel(omgp::l3::ChannelRec{
                1, omgp::l3::Str{reinterpret_cast<const uint8_t*>(lead), 4}}) ==
            omgp::l3::Status::Ok);
    if (with_switching) {
        // bit0 = mute-required (protocol-l3 §4.1); settle_ms is the subject of every timing case
        // below and is never restated as a literal in one.
        REQUIRE(writer.add_switching(omgp::l3::SwitchingRec{0x01, settle_ms}) ==
                omgp::l3::Status::Ok);
    }
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf, with_switching ? 0 : omgp::TLV_SWITCHING);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

// --- the rig ----------------------------------------------------------------------------------

// ONE MODULE PER BACKPLANE, as tests/unit/test_core_events.cpp and for the same reason: MockL3Node
// scripts one event queue per TRUNK address, and a module is addressed through its backplane — so
// two modules behind one backplane would share one queue and no case could say whose settle event
// a CHANNEL_SETTLED was.
class Rig {
  public:
    explicit Rig(uint16_t settle_ms, bool with_switching = true)
        : node_(clock_), descriptor_(make_descriptor(settle_ms, with_switching)),
          settle_ms_(settle_ms) {
        transcript_.now = &now_us_;
        recorder_.now = &now_us_;
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(node_, clock_, omgp::ADDR_host, callbacks_);
        Bk::set_transcript(*engine_, &Transcript::record, &transcript_);
        // Every trunk address is ABSENT until scripted: an unscripted MockL3Node answers
        // ERR_UNKNOWN_OPCODE to everything, which is a valid L2 answer and would enrol all fifteen
        // addresses (contracts/mock-l3-node.md's unset-class rule).
        for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
            absent_[addr] = L3Step::of(SilenceStep{});
            node_.set_script(addr, &absent_[addr], 1);
        }
    }

    // A backplane with one occupied slot whose module answers IDENTIFY, READ_DESC and
    // SELECT_CHANNEL (`channel`), reporting `pending` events in every status block.
    //
    // `pending` is armed from the START rather than after the switch, deliberately: re-installing
    // a script resets MockL3Node's event queue, which would delete the very CHANNEL_SETTLED a
    // ChannelStep had queued. A standing nonzero count costs only GET_EVENTs answered EVT_NONE
    // (protocol-l3 §3.4) until there is something to drain.
    void install(uint8_t addr, const ChannelStep& channel, uint8_t pending,
                 const std::vector<EventStep>& events = {}) {
        bp_addr_ = addr;
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(pending)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(channel));
        for (const EventStep& e : events) {
            steps.push_back(L3Step::of(e));
        }
        node_.set_script(addr, steps.data(), steps.size());
    }

    // Brings the backplane's single module to Discovered and returns its node id, so every case
    // starts from a settled rig at a known instant.
    uint8_t bring_up(uint8_t addr, const ChannelStep& channel, uint8_t pending = 0,
                     const std::vector<EventStep>& events = {}) {
        install(addr, channel, pending, events);
        run_until([&] { return !discovered_ids().empty(); }, 400u);
        const std::vector<uint8_t> ids = discovered_ids();
        REQUIRE(ids.size() == 1u);
        return ids.front();
    }

    // A FURTHER backplane with one module of its own, brought up alongside those already running,
    // returning the node id R-06's first-fit pool gave it (so, after one bring_up(), the next id
    // above the first module's). The channel-ring cases need two Discovered nodes to put two items
    // in one ring; one module per backplane is kept for the reason the class comment gives.
    uint8_t bring_up_more(uint8_t addr, const ChannelStep& channel, uint8_t pending = 0) {
        const size_t before = discovered_ids().size();
        install(addr, channel, pending);
        run_until([&] { return discovered_ids().size() == before + 1u; }, 400u);
        const std::vector<uint8_t> ids = discovered_ids();
        REQUIRE(ids.size() == before + 1u);
        return ids.back();
    }

    void step() {
        step_by(byte_us());
    }

    void step_by(uint64_t step_us) {
        now_us_ += step_us;
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
        if (drain_each_step_) {
            engine_->drain_callbacks();
        }
    }

    // Engine-only step: no callback drain, so the test's own instruments are not charged to core/
    // by the counting heap guard (CLAUDE.md rule 5's case).
    void step_bare() {
        now_us_ += byte_us();
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
    }

    // run_superframe() at a FIXED instant: nothing advances the clock, which is the falsifier for
    // "all time flows through the injected Clock" (CLAUDE.md rule 3).
    void poke() {
        engine_->run_superframe(now_us_);
        if (drain_each_step_) {
            engine_->drain_callbacks();
        }
    }

    void set_drain_each_step(bool on) {
        drain_each_step_ = on;
    }
    void detach_transcript() {
        Bk::set_transcript(*engine_, nullptr, nullptr);
    }

    // Drives until `done()` holds, failing at a stall rather than after a flat budget — the idiom
    // tests/unit/test_core_events.cpp's own run_until() uses, for the same reason.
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

    // Runs for `span_us` of simulated time, whatever the engine does in it — what a case waits on
    // when the subject is a DEADLINE elapsing and not a transaction happening.
    void run_for(uint64_t span_us, uint64_t step_us = 0) {
        const uint64_t until = now_us_ + span_us;
        while (now_us_ < until) {
            step_by(step_us == 0 ? byte_us() : step_us);
        }
    }

    // Runs until `kind` has been DELIVERED, returning the simulated instant of that delivery.
    // Fails by name at the budget rather than leaving a later assertion to report the absence.
    uint64_t run_until_delivered(LifecycleKind kind, uint64_t budget_us, uint64_t step_us = 0) {
        const uint64_t until = now_us_ + budget_us;
        while (now_us_ < until) {
            if (recorder_.count(kind) > 0) {
                return recorder_.first(kind).at_us;
            }
            step_by(step_us == 0 ? byte_us() : step_us);
        }
        if (recorder_.count(kind) > 0) {
            return recorder_.first(kind).at_us;
        }
        FAIL("nothing of the expected kind was delivered within " << budget_us << " us");
        return 0;
    }

    // The deadline spec FR-012 fixes for a switch requested at `requested_at_us`: that module's own
    // descriptor-declared settle_ms, converted to the microseconds every clock reading in this
    // engine is in. Computed from the SAME input the descriptor carries, never from a literal.
    uint64_t deadline_for(uint64_t requested_at_us) const {
        return requested_at_us + static_cast<uint64_t>(settle_ms_) * kUsPerMs;
    }

    // What is left of that window from here, plus the slack the once-per-superframe check costs,
    // plus a demand slot's worth for the request to REACH THE WIRE — the window does not start
    // until it does (FR-012; core_engine.cpp's arming at issuance), so a horizon measured from the
    // API call has to carry the issuance too. A HORIZON, not an assertion: every case that pins
    // when the timeout fired does so against deadline_for(issued_at(id)), exactly.
    uint64_t timeout_budget(uint64_t requested_at_us) const {
        return deadline_for(requested_at_us) - now_us_ + timeout_slack_us() +
               transaction_budget_us();
    }

    // The instant this node's SELECT_CHANNEL reached the wire, read off the transcript. FR-012's
    // declared switching window starts here: the module's settling time is the time IT asked for,
    // and until the request is on the wire it has not been asked.
    uint64_t issued_at(uint8_t node_id) const {
        return transcript_.at_us_of(omgp::OP_SELECT_CHANNEL, node_id);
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

    // An id inside the module window that no slot occupies: a legal uint8_t the engine must refuse
    // as NotDiscovered rather than a malformed one.
    uint8_t an_undiscovered_node() const {
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            if (engine_->discovery_state(static_cast<uint8_t>(id)) != DiscoveryState::Discovered) {
                return static_cast<uint8_t>(id);
            }
        }
        FAIL("every module id is Discovered; this rig cannot name an undiscovered one");
        return 0;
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
    uint64_t now_us() const {
        return now_us_;
    }
    uint8_t bp_addr() const {
        return bp_addr_;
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
    uint16_t settle_ms_;
    Transcript transcript_;
    Recorder recorder_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
    std::vector<L3Step> scripts_[omgp::link::kAddrCount];
    L3Step absent_[omgp::link::kAddrCount];
    uint64_t now_us_ = 0;
    uint8_t bp_addr_ = 0;
    bool drain_each_step_ = true;
};

// A CHANNEL_SETTLED the MODULE did not synthesise: a scripted event with a chosen channel byte, so
// a case can hand the engine a settle for a channel it never asked for (protocol-l3 §3.4's host
// rule). `detail` must outlive the script — MockL3Node copies event detail into its own queue at
// set_script() time, so a vector held by the caller for the length of the case is enough.
EventStep settled_event(const std::vector<uint8_t>& detail) {
    omgp::l3::GetEventResp resp{};
    resp.event_type = omgp::EVT_CHANNEL_SETTLED;
    resp.remaining_count = 0;
    resp.detail.data = detail.data();
    resp.detail.len = static_cast<uint8_t>(detail.size());
    return EventStep{resp};
}

// A module that accepts a switch and never settles (protocol-l3 §3.2's acceptance with no
// completion) — the fault FR-013 exists for.
constexpr ChannelStep kNeverSettles{false, 0, 0};

// The backplane every single-backplane case uses.
constexpr uint8_t kBp = omgp::ADDR_backplane_min;

// The second one, for the cases whose subject is the channel RING and which therefore need two
// Discovered nodes with a switch each.
constexpr uint8_t kBp2 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);

// Three more, for the one case whose subject is the ORDER the ring is left in by a forget: that
// needs four survivors of one rotation plus the node doing the forgetting, so five modules and —
// one module per backplane, for the reason the Rig comment gives — five backplanes.
constexpr uint8_t kBp3 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 2u);
constexpr uint8_t kBp4 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 3u);
constexpr uint8_t kBp5 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 4u);

// The channel these cases ask for: index 1, the descriptor's second CHANNEL record, so a request
// that silently stayed at 0 is a different request.
constexpr uint8_t kWanted = 1;

} // namespace

// --- FR-011: acceptance, and what acceptance is NOT -------------------------------------------

TEST_CASE("select_channel: a Discovered node's switch is accepted and reaches the wire exactly "
          "once, addressed through its backplane (protocol-l3 §3.1/§5)") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 0u);

    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    // FR-024's shape, one story over: the call QUEUES and does nothing else. Nothing is on the
    // wire until a demand slot carries it.
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 0u);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);

    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    // trunk §5: a module's frame is addressed to its backplane, which bridges by L3 node id.
    REQUIRE(rig.transcript().first_dst(omgp::OP_SELECT_CHANNEL, id) == kBp);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
    // One request, not one per superframe: the item leaves the ring when it goes out and nothing
    // re-queues it (protocol-l3 §3.2 gives the host no re-issue policy).
    rig.run_for(4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u);
}

TEST_CASE("FR-011: the empty acceptance payload is ACCEPTANCE, not completion — nothing is "
          "reported until CHANNEL_SETTLED is drained (protocol-l3 §3.2)") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);

    // The module answered — the transaction concluded and its answer was the §3.2 acceptance — and
    // the engine reports NOTHING on it: the switch is still outstanding.
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);
    REQUIRE(Bk::node(rig.engine(), id).switch_channel == kWanted);
}

TEST_CASE("select_channel: an id that is not Discovered is refused and queues nothing") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    (void)id;
    const uint8_t absent = rig.an_undiscovered_node();
    REQUIRE(rig.engine().select_channel(absent, kWanted) == CoreStatus::NotDiscovered);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
    // TOTAL for any uint8_t (CLAUDE.md rule 7): a backplane address and the broadcast address name
    // no module record and are refused by the same bound rather than indexed into the table.
    REQUIRE(rig.engine().select_channel(kBp, kWanted) == CoreStatus::NotDiscovered);
    REQUIRE(rig.engine().select_channel(0xFF, kWanted) == CoreStatus::NotDiscovered);
    REQUIRE(rig.engine().select_channel(0x00, kWanted) == CoreStatus::NotDiscovered);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
}

TEST_CASE("AS3: a second select_channel for a node already mid-switch is REFUSED, not queued "
          "behind the first, and cannot drop the first's outcome") {
    const std::vector<uint8_t> detail{kWanted, 0};
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)detail;

    // Refused while the first is outstanding — before it is issued and after it is accepted alike.
    REQUIRE(rig.engine().select_channel(id, 0) == CoreStatus::SwitchOutstanding);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    REQUIRE(rig.engine().select_channel(id, 0) == CoreStatus::SwitchOutstanding);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
    // The refusal changed nothing: the node is still waiting on the channel FIRST asked for.
    REQUIRE(Bk::node(rig.engine(), id).switch_channel == kWanted);

    // And the first request's own outcome still arrives, exactly once.
    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    // Exactly one SELECT_CHANNEL went out: the refused call queued nothing to follow it.
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u);
}

TEST_CASE("AS3: once the first switch has completed, the next select_channel for that node is "
          "accepted again") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
    REQUIRE(rig.engine().select_channel(id, 0) == CoreStatus::Ok);
}

// --- AS1: completion is the drained CHANNEL_SETTLED -------------------------------------------

TEST_CASE("AS1/FR-011: the completion is reported once CHANNEL_SETTLED is drained, as "
          "ChannelSettled and not as a generic ModuleEvent") {
    Rig rig(50);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    const uint64_t at =
        rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    // Exactly one report, for this node, and NOT the generic kind the drain path would otherwise
    // have delivered (tasks.md T036).
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);
    // Inside the declared switching time, so no timeout is owed — and none is reported, however
    // long the rig runs on.
    REQUIRE(at < rig.deadline_for(requested_at));
    rig.run_for(4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 1u);
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
}

TEST_CASE("protocol-l3 §3.4: a CHANNEL_SETTLED for a channel this node has no switch outstanding "
          "on is delivered, never ACTED on — the switch stays pending and still times out") {
    // The settle event names channel 0; the host asked for channel 1. §3.4's host rule: "accept a
    // CHANNEL_SETTLED event only for the channel currently outstanding a switch on that node ... a
    // stale or duplicated event for a channel the host is no longer waiting on MUST NOT be acted
    // on". The detail vector outlives the script, which copies it (MockL3Node::set_script).
    const std::vector<uint8_t> wrong_channel{0, 0};
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles, 1, {settled_event(wrong_channel)});
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    // The foreign settle arrives as a ModuleEvent, carrying its bytes verbatim (FR-016) ...
    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    const Delivery d = rig.recorder().first(LifecycleKind::ModuleEvent);
    REQUIRE(d.ev.module_event_type == omgp::EVT_CHANNEL_SETTLED);
    REQUIRE(d.detail_len == 2u);
    REQUIRE(d.detail[0] == 0u);
    // ... and nothing about the outstanding switch changed.
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);

    // So the deadline still decides it.
    const uint64_t budget = rig.timeout_budget(requested_at);
    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut, budget);
    REQUIRE(fired >= rig.deadline_for(requested_at));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
}

TEST_CASE("FR-013: a late CHANNEL_SETTLED does not resurrect a switch that has already timed out") {
    const std::vector<uint8_t> detail{kWanted, 0};
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles, 1);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                  rig.timeout_budget(requested_at));
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);

    // Now the module finally reports the settle it owed. Nothing is outstanding, so it is a plain
    // module event: no second ChannelSettled, and no second timeout either.
    rig.install(kBp, kNeverSettles, 1, {settled_event(detail)});
    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 1u);
}

// --- #1124: the settle must carry the ISSUED request's `seq` (ruling 2026-12-20, item 2) --------
//
// docs/OPEN-QUESTIONS.md, 2026-12-20 "Maintainer rulings ...", item 2 (option (b) of reading 2):
// the engine records the L3 `seq` its SELECT_CHANNEL carried when it went on the wire, and accepts
// a CHANNEL_SETTLED only when BOTH detail bytes (protocol-l3 §3.4: `u8 channel, u8 seq`) match.
//
// The independent oracle for WHAT seq the engine records is MockL3Node, which echoes the request's
// own header seq as the settle's second byte (tests/support/mock_l3_node.cpp, build_channel()):
// every case above that waits on a module-synthesised ChannelSettled (`AS1/FR-011: ...` first
// among them) fails if the recorded seq is not the one that reached the wire. The cases below that
// script a settle read the recorded seq through the seam to build a settle that matches it, or
// one that does not — so their subject is the COMPARISON, and they lean on AS1 for the recording.

// Runs `rig` until `id`'s SELECT_CHANNEL has gone out `nth` times in all, returning the simulated
// instant the last one did — FR-012's window starts there (core_engine.cpp's arming at issue).
static uint64_t run_until_switch_issued(Rig& rig, uint8_t id, size_t nth) {
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == nth; },
                  20u);
    return rig.now_us();
}

TEST_CASE("#1124/protocol-l3 §3.4: a scripted CHANNEL_SETTLED carrying the issued request's own "
          "channel AND seq is that switch's completion") {
    // AUTHORISED UPDATE (issue #1124, OPERATING-POLICY §2). This case used to be `a
    // CHANNEL_SETTLED naming only the channel — no seq byte — is still that switch's completion`,
    // which pinned acceptance on the channel byte alone; the ruling supersedes that, and the
    // issue authorises updating such a case to carry the matching seq. Its one-byte half is now
    // asserted the other way round by the case after this one.
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)run_until_switch_issued(rig, id, 1u);
    const std::vector<uint8_t> matching{kWanted, Bk::node(rig.engine(), id).switch_seq};
    rig.install(kBp, kNeverSettles, 1, {settled_event(matching)});

    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
}

TEST_CASE("#1124: a CHANNEL_SETTLED naming only the channel — no seq byte — does NOT complete the "
          "switch; it is delivered as a ModuleEvent and the deadline still decides") {
    // A one-byte detail carries no seq, so it cannot match the issued request's (ruling 2026-12-20
    // item 2: "only when both the channel and the seq byte match"). Handled as any settle for a
    // channel the host is not waiting on: delivered verbatim, never acted on (§3.4, rule 7).
    const std::vector<uint8_t> channel_only{kWanted};
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    const uint64_t issued_at = run_until_switch_issued(rig, id, 1u);
    rig.install(kBp, kNeverSettles, 1, {settled_event(channel_only)});

    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    const Delivery d = rig.recorder().first(LifecycleKind::ModuleEvent);
    REQUIRE(d.ev.module_event_type == omgp::EVT_CHANNEL_SETTLED);
    REQUIRE(d.detail_len == 1u);
    REQUIRE(d.detail[0] == kWanted);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);

    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   rig.timeout_budget(issued_at));
    REQUIRE(fired >= rig.deadline_for(issued_at));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
}

TEST_CASE("#1124: a CHANNEL_SETTLED for the outstanding channel with a DIFFERENT seq does not "
          "complete the switch — handled exactly as a settle for a channel not outstanding") {
    // Three wrong seqs: the next one up (an off-by-one recording), the far half of the u8 range,
    // and the one below (0xFF when the issued seq is 0 — the wrap seen from the other side).
    const uint8_t offset = GENERATE(as<uint8_t>{}, 1u, 0x80u, 0xFFu);
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    const uint64_t issued_at = run_until_switch_issued(rig, id, 1u);
    const uint8_t wrong_seq = static_cast<uint8_t>(Bk::node(rig.engine(), id).switch_seq + offset);
    const std::vector<uint8_t> wrong{kWanted, wrong_seq};
    rig.install(kBp, kNeverSettles, 1, {settled_event(wrong)});

    // Delivered verbatim as a ModuleEvent (FR-016), as `protocol-l3 §3.4: a CHANNEL_SETTLED for a
    // channel this node has no switch outstanding on ...` has it delivered ...
    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    const Delivery d = rig.recorder().first(LifecycleKind::ModuleEvent);
    REQUIRE(d.ev.module_event_type == omgp::EVT_CHANNEL_SETTLED);
    REQUIRE(d.detail_len == 2u);
    REQUIRE(d.detail[0] == kWanted);
    REQUIRE(d.detail[1] == wrong_seq);
    // ... and nothing about the outstanding switch changed.
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);
    REQUIRE(Bk::node(rig.engine(), id).switch_channel == kWanted);

    // So the deadline still decides it, never before the window the module declared.
    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   rig.timeout_budget(issued_at));
    REQUIRE(fired >= rig.deadline_for(issued_at));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
}

TEST_CASE("#1124: a CHANNEL_SETTLED drained while the switch's SELECT_CHANNEL is still QUEUED does "
          "not complete it, whatever seq it carries — the request still reaches the wire") {
    // The settle arrives on a GET_EVENT that is already on the wire when select_channel() is
    // called, so it is drained before the switch's own request can go out (one transaction at a
    // time, trunk §3). On `main` it completed the switch and the queued request was then dropped
    // UNSENT: a switch reported settled that the module was never asked to make.
    //
    // 0x00 is the record's initial switch_seq, so it is what an implementation that compared the
    // seq without asking whether the request had been issued would wrongly match on a fresh node;
    // 0x7F and 0xFF stand for "any other byte".
    const uint8_t seq = GENERATE(as<uint8_t>{}, 0x00u, 0x7Fu, 0xFFu);
    const std::vector<uint8_t> detail{kWanted, seq};
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    rig.install(kBp, kNeverSettles, 1, {settled_event(detail)});
    const size_t drains_before = rig.transcript().count_for(omgp::OP_GET_EVENT, id);
    rig.run_until(
        [&] { return rig.transcript().count_for(omgp::OP_GET_EVENT, id) > drains_before; }, 20u);
    // The GET_EVENT carrying the settle is on the wire and its answer is not yet in.
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);

    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    const Delivery d = rig.recorder().first(LifecycleKind::ModuleEvent);
    REQUIRE(d.ev.module_event_type == omgp::EVT_CHANNEL_SETTLED);
    REQUIRE(d.detail_len == 2u);
    REQUIRE(d.detail[1] == seq);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);

    // The switch was never answered, so its request is not dropped: it goes on the wire, once,
    // and — the module never settling — FR-013's deadline answers it from THAT instant.
    const uint64_t issued_at = run_until_switch_issued(rig, id, 1u);
    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   rig.timeout_budget(issued_at));
    REQUIRE(fired >= rig.deadline_for(issued_at));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
}

TEST_CASE("#1124: a DUPLICATE of an earlier switch's settle does not complete a later switch to "
          "the SAME channel — it stays outstanding until its own deadline") {
    // The residue the ruled entry states (docs/OPEN-QUESTIONS.md 2026-12-20, reading 2): switch to
    // channel N completes; a second switch to N is issued; a duplicate of the first settle
    // arrives. Channel alone cannot tell the two apart; the seq can.
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
    // The seq the FIRST switch went out with, and was settled with (the double echoed it, and the
    // engine accepted the settle — so the two agree, AS1's argument above).
    const uint8_t first_seq = Bk::node(rig.engine(), id).switch_seq;

    // The module now accepts and never settles: the only settle the second switch can see is the
    // duplicate scripted below.
    rig.install(kBp, kNeverSettles, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    const uint64_t second_issued_at = run_until_switch_issued(rig, id, 2u);
    CHECK(Bk::node(rig.engine(), id).switch_seq != first_seq);

    const std::vector<uint8_t> duplicate{kWanted, first_seq};
    rig.install(kBp, kNeverSettles, 1, {settled_event(duplicate)});
    (void)rig.run_until_delivered(LifecycleKind::ModuleEvent, transaction_budget_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u); // the first only
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);

    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   rig.timeout_budget(second_issued_at));
    REQUIRE(fired >= rig.deadline_for(second_issued_at));
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
}

TEST_CASE("#1124: the seq is compared by plain u8 equality — a switch issued at 0xFF is settled "
          "after the request counter has WRAPPED") {
    // Pins the counter so the request that carries the switch goes out with seq 0xFF: the counter
    // is re-pinned before every step until the SELECT_CHANNEL is on the wire, so whichever request
    // a step issues carries 0xFF, and the next one after the switch carries 0x00. An ordered or
    // windowed comparison (`>=`, "within N of the counter") rather than equality fails here.
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    for (int guard = 0; rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 0u; ++guard) {
        REQUIRE(guard < 100000);
        Bk::set_l3_seq(rig.engine(), 0xFF);
        rig.step();
    }
    CHECK(Bk::node(rig.engine(), id).switch_seq == 0xFFu);

    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
    // The counter wrapped between the request and its settle: it is now past 0x00, short of half
    // a cycle (the requests since are a handful of superframes' worth, not a hundred).
    REQUIRE(Bk::l3_seq(rig.engine()) < 0x80u);
}

// --- the channel ring itself (FR-005/FR-027/FR-028) --------------------------------------------

TEST_CASE("FR-028: a demoted node's queued switch loses its PLACE in the channel ring, so a "
          "healthy node's switch reaches the wire first") {
    Rig rig(20);
    const uint8_t demoted = rig.bring_up(kBp, kNeverSettles);
    const uint8_t healthy = rig.bring_up_more(kBp2, kNeverSettles);
    // Demoted FIRST and queued FIRST, so FIFO alone would serve it first: the rotation is the only
    // thing that can put the healthy node's request ahead of it.
    Bk::node(rig.engine(), demoted).demoted = true;
    REQUIRE(rig.engine().select_channel(demoted, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(healthy, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 2u);

    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) >= 1u; }, 20u);
    REQUIRE(rig.transcript().first_node(omgp::OP_SELECT_CHANNEL) == healthy);

    // FR-028 demotes PRIORITY, never the turn: the demoted node keeps its request and it goes out
    // too, behind the healthy one. (A ring that served nobody would be the starvation demotion
    // exists to avoid — rotate_past_deferred()'s own note.)
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 2u; }, 20u);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, demoted) == 1u);
    // Behind it ON THE WIRE. #1257: this compared superframes strictly, which held only because
    // the budget used to admit one of the two per superframe. FR-004 lets the ring serve several in
    // one superframe when they fit; with the fixture now carrying protocol-l3 §4.1's required
    // records, the demoted node's last measured transaction (a READ_DESC chunk) changed and both
    // fit in one. Transcript order is the property FR-028 states; never-earlier superframe stays.
    REQUIRE(rig.transcript().index_of(omgp::OP_SELECT_CHANNEL, healthy) <
            rig.transcript().index_of(omgp::OP_SELECT_CHANNEL, demoted));
    REQUIRE(rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, healthy) <=
            rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, demoted));
}

TEST_CASE("#1352: an unreachable node's queued switch is held in the channel ring while a healthy "
          "node's goes out, and is not lost") {
    // The fourth ring's own case (maintainer ruling 2026-12-22, item 4). Unreachable on its OWN
    // account, its backplane healthy: the module's flag is the arm of target_unreachable() read.
    Rig rig(20);
    const uint8_t down = rig.bring_up(kBp, kNeverSettles);
    const uint8_t healthy = rig.bring_up_more(kBp2, kNeverSettles);
    Bk::node(rig.engine(), down).suspect_or_worse = true;
    REQUIRE(rig.engine().select_channel(down, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(healthy, kWanted) == CoreStatus::Ok);

    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 2u; }, 20u);
    // A LATER superframe and not merely later in the same one, which is where this differs from
    // the demotion case above: there both may share a superframe when they fit, and here the held
    // switch may only be a superframe's first demand item.
    REQUIRE(rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, healthy) <
            rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, down));
    // The module answered it, which is its own route back (note_module_outcome()).
    rig.run_until([&] { return !Bk::node(rig.engine(), down).suspect_or_worse; }, 20u);
}

TEST_CASE("FR-005: an item the channel drain DROPS does not cost the item behind it a superframe — "
          "one pass drops the stale request and issues the live one") {
    Rig rig(20);
    const uint8_t stale = rig.bring_up(kBp, kNeverSettles);
    const uint8_t live = rig.bring_up_more(kBp2, kNeverSettles);
    REQUIRE(rig.engine().select_channel(stale, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(live, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 2u);

    // The fourth of the drain's drop reasons, produced directly: the switch is no longer
    // outstanding, so putting the request on the wire now would be a switch whose completion the
    // application has already been given. Written through the seam because since #1124 that is the
    // ONLY way to reach it for a Discovered node: a drained CHANNEL_SETTLED used to clear the flag
    // under a queued request, and settle_matches() now refuses any settle for a switch whose
    // request has not reached the wire. The drain keeps the branch as a guard against a later
    // writer of the flag (drain_channel_switches()' own note says so) and this case is what keeps
    // it exercised.
    Bk::node(rig.engine(), stale).switch_outstanding = false;

    // ONE drain pass does both: the ring goes 2 -> 0 and never rests at 1. A pass that stopped at
    // the drop, or one that left the dropped item in the ring, would leave the live request behind.
    rig.run_until([&] { return Bk::channel_queued(rig.engine()) < 2u; }, 20u);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, live) == 1u);
    // Dropped, never addressed — and dropped in SILENCE: the timeout report is the only thing owed
    // for it, and this case cleared the flag rather than letting the deadline elapse, so there is
    // nothing at all to report for `stale`.
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, stale) == 0u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, stale) == 0u);
}

TEST_CASE("AS3/FR-011: a request whose switch was cleared while it waited cannot put a SUPERSEDED "
          "channel on the wire — the ring never holds two items for one node") {
    // The ring's own invariant (core/core_types.hpp's ChannelSwitchItem), asserted rather than
    // asserted ABOUT: a switch can stop being outstanding while its request is still queued (its
    // node released and re-enrolled under it, FR-010; before #1124 also a CHANNEL_SETTLED drained
    // before its demand slot came round, which settle_matches() now refuses for an unissued
    // switch), and the next select_channel() for that node is then accepted — correctly, nothing is
    // outstanding. If the stale item survived that, the drain would peek IT, find the record
    // outstanding for the NEW request, and put the superseded channel on the wire: the module moves
    // to a channel nobody asked for and the live request is answered by a settle that fails
    // settle_matches().
    //
    // The clearing is written through the seam, as `FR-005: an item the channel drain DROPS ...`
    // writes it and for the same reason: the subject here is the RING, not which writer of the flag
    // got there — and since #1124 no drained settle can clear it under a queued request at all, so
    // the seam is the only way to stand this case up for a node that stays enrolled.
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, ChannelStep{true, 2u * kUsPerMs, 0}, 1);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);
    Bk::node(rig.engine(), id).switch_outstanding = false;

    // A new ABSOLUTE request for a DIFFERENT channel (CLAUDE.md rule 2), accepted because nothing
    // is outstanding — and the ring still holds exactly one item for this node.
    REQUIRE(rig.engine().select_channel(id, 0) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);
    REQUIRE(Bk::node(rig.engine(), id).switch_channel == 0u);

    // The channel that reached the module is the LIVE one, read off the wire the only way this rig
    // can: MockL3Node echoes the request's own channel back as CHANNEL_SETTLED's first detail byte
    // and settle_matches() accepts a settle only for the channel asked for, so a superseded
    // channel 1 on the wire arrives as a generic ModuleEvent and ChannelSettled never comes.
    (void)rig.run_until_delivered(LifecycleKind::ChannelSettled, transaction_budget_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSettled, id) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);
    // One request on the wire, not two: the stale item was forgotten, not issued.
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
}

TEST_CASE("FR-005: a forget that finds nothing of its own leaves the OTHER queued switches in "
          "their FIFO order — the rotation visits each survivor exactly once") {
    // The ORDER the ring is left in by forget_queued_switch(), which no other case in this file is
    // an oracle for. That function rotates: each pass pops the head and re-pushes it unless it is
    // the forgotten node's, so exactly one pass per item visits every item once and puts the
    // survivors back as they were — while any OTHER number of passes rotates the ring, and FR-005's
    // carry-over by identity is about an item's PLACE. With nought or one survivor a rotation is
    // indistinguishable from none (an empty ring's pop fails and returns; one item pops and
    // re-pushes to the same place), and every other case here reaches the forget with at most one
    // item queued. FOUR survivors is the smallest count that also separates a bound read from the
    // ring's own length from a constant one (Mull's cxx_replace_scalar_call substitutes 42, and
    // 42 rotations of a ring of 1, 2 or 3 land back where they started — of 4 they do not).
    // FALSIFIERS, built and run on this head and reverted: `i <= passes` and `passes = 42` each put
    // `third` on the wire first, failing the first assertion below with `18 == 16`; one case of 30
    // binaries red in each run.
    Rig rig(20);
    const uint8_t first = rig.bring_up(kBp, kNeverSettles);
    const uint8_t second = rig.bring_up_more(kBp2, kNeverSettles);
    const uint8_t third = rig.bring_up_more(kBp3, kNeverSettles);
    const uint8_t fourth = rig.bring_up_more(kBp4, kNeverSettles);
    const uint8_t forgetter = rig.bring_up_more(kBp5, kNeverSettles);

    // Four items queued in this order, none of them the fifth node's. Nothing can leave the ring
    // while they wait: a queued switch's deadline is unarmed until issuance, so the drain's own
    // drop paths are out of reach here (core_types.hpp's kSwitchDeadlineUnarmed).
    REQUIRE(rig.engine().select_channel(first, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(second, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(third, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(fourth, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 4u);

    // The forget itself, through the production path rather than through the seam: every
    // select_channel() forgets its own node's items before pushing, and this node has none — so
    // the four survivors must come back exactly as they were, with the fifth item behind them.
    REQUIRE(rig.engine().select_channel(forgetter, kWanted) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 5u);

    // Read off the WIRE and not off the ring: the transcript IS the service order. No node is
    // demoted, so rotate_past_deferred() is a no-op and FIFO is the whole of it.
    //
    // CONVERTED for #1127 (trunk §6 round-robin, ruled 2026-12-20; spec FR-002 amended
    // 2026-12-22), premise only — the same conversion #1257 made to the FR-028 case above. This
    // compared superframes STRICTLY, which held only because five status polls (one per
    // backplane, poll-all) left the budget room for one demand item per superframe. Five
    // backplanes is above P = 3, so a superframe now carries three polls and FR-004 lets two
    // switches share one when both fit. The property under test is the ORDER, so it is read by
    // transcript position (strictly increasing, as before) and the superframe kept as
    // never-earlier. The falsifiers above still fail it: `third` first fails `first_node`.
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 5u; }, 60u);
    const uint8_t expected[5] = {first, second, third, fourth, forgetter};
    REQUIRE(rig.transcript().first_node(omgp::OP_SELECT_CHANNEL) == expected[0]);
    for (size_t i = 1; i < 5; ++i) {
        REQUIRE(rig.transcript().index_of(omgp::OP_SELECT_CHANNEL, expected[i - 1]) <
                rig.transcript().index_of(omgp::OP_SELECT_CHANNEL, expected[i]));
        REQUIRE(rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, expected[i - 1]) <=
                rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, expected[i]));
    }
}

TEST_CASE("FR-005/FR-027: a queued switch whose target's OWN measured cost will not fit is never a "
          "superframe's second demand item") {
    Rig rig(20);
    const uint8_t cheap = rig.bring_up(kBp, kNeverSettles);
    const uint8_t ruinous = rig.bring_up_more(kBp2, kNeverSettles);
    // A measurement no superframe can afford: four periods against a budget of exactly one
    // (TRUNK_T_poll_us, never an inline number — CLAUDE.md rule 4). FR-027's point is that the
    // estimate is THIS target's own measured cost and not a per-item constant.
    Bk::node(rig.engine(), ruinous).last_measured_duration_us =
        4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us);
    REQUIRE(rig.engine().select_channel(cheap, kWanted) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(ruinous, kWanted) == CoreStatus::Ok);

    // Both go out — admit_demand()'s first-item exception exists precisely so a target nothing can
    // afford does not livelock the ring — but never in the SAME superframe: the cheap one spends
    // that superframe's one exception, and the ruinous one's own estimate then has to fit what is
    // left of the period, which four periods cannot. Replace the estimate with a small constant, or
    // leave the exception unspent, and the two share a superframe.
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 2u; }, 40u);
    REQUIRE(rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, cheap) <
            rig.transcript().superframe_of(omgp::OP_SELECT_CHANNEL, ruinous));
}

// --- FR-012/FR-013: the settle timeout ---------------------------------------------------------

TEST_CASE("AS2/FR-013: a switch that never settles is reported ChannelSwitchTimedOut, not left in "
          "indefinite silence") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    // The window is the module's, so it starts when the module HAS the request: the deadline is
    // computed from the instant the transcript shows it going out, not from the API call.
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    const uint64_t deadline = rig.deadline_for(rig.issued_at(id));

    // NOT BEFORE the deadline: the whole window belongs to the module (protocol-l3 §3.2).
    rig.run_for(deadline - rig.now_us() - static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.now_us() < deadline);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);

    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   deadline - rig.now_us() + timeout_slack_us());
    REQUIRE(fired >= deadline);
    REQUIRE(fired <= deadline + timeout_slack_us());
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
    // The switch the application was told did not complete is one the module was actually SENT:
    // a report for a request that never reached the wire would be a timeout for nothing.
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
}

TEST_CASE("FR-013: the timeout fires EXACTLY ONCE, however far past the deadline the rig runs") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                  rig.timeout_budget(requested_at));
    // Ten more deadlines' worth of superframes: one request, one report.
    rig.run_for(10u * static_cast<uint64_t>(20u * kUsPerMs));
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
}

TEST_CASE("FR-012: the deadline is THIS module's descriptor-declared settle_ms, not a constant — "
          "a 20 ms module and a 200 ms module do not time out at the same instant") {
    Rig quick(20);
    const uint8_t quick_id = quick.bring_up(kBp, kNeverSettles);
    REQUIRE(quick.engine().select_channel(quick_id, kWanted) == CoreStatus::Ok);
    quick.run_until([&] { return quick.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    const uint64_t quick_deadline = quick.deadline_for(quick.issued_at(quick_id));
    const uint64_t quick_fired = quick.run_until_delivered(
        LifecycleKind::ChannelSwitchTimedOut, quick_deadline - quick.now_us() + timeout_slack_us());

    Rig slow(200);
    const uint8_t slow_id = slow.bring_up(kBp, kNeverSettles);
    REQUIRE(slow.engine().select_channel(slow_id, kWanted) == CoreStatus::Ok);
    slow.run_until([&] { return slow.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    const uint64_t slow_deadline = slow.deadline_for(slow.issued_at(slow_id));

    // The quick module's report has already landed by the time the slow module's deadline is still
    // ahead: a shared constant could not produce both. The two rigs run on their own clocks, so
    // the comparison is of each firing against its OWN declared window.
    REQUIRE(quick_fired >= quick_deadline);
    REQUIRE(quick_fired <= quick_deadline + timeout_slack_us());

    slow.run_for(quick_deadline - quick.issued_at(quick_id) + timeout_slack_us());
    REQUIRE(slow.now_us() < slow_deadline);
    REQUIRE(slow.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);

    const uint64_t slow_fired = slow.run_until_delivered(
        LifecycleKind::ChannelSwitchTimedOut, slow_deadline - slow.now_us() + timeout_slack_us());
    REQUIRE(slow_fired >= slow_deadline);
    REQUIRE(slow_fired <= slow_deadline + timeout_slack_us());
}

TEST_CASE("FR-012/protocol-l3 §3.2: the declared switching window starts when the request REACHES "
          "THE WIRE, not when the application asked — a queued switch cannot time out unissued") {
    // §3.2's window is the time the MODULE asked for, and a module that has not been sent the
    // request has not started switching: the mock double says so itself ("a module starts its
    // mute/switch/settle sequence when it has the request", tests/support/mock_l3_node.cpp). So
    // acceptance arms NOTHING — were the deadline taken at the API call, every superframe the
    // request spent in the demand ring would come out of the module's own window, and a short
    // enough window would be spent before the request ever went out.
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    const uint64_t issued_at = rig.issued_at(id);
    // The request waited for its demand slot, so the two candidate anchors are distinguishable —
    // a case where they coincided could not tell which one the engine used.
    REQUIRE(issued_at > requested_at);
    REQUIRE(Bk::node(rig.engine(), id).switch_deadline_us == rig.deadline_for(issued_at));
    REQUIRE(Bk::node(rig.engine(), id).switch_deadline_us > rig.deadline_for(requested_at));
}

TEST_CASE("FR-012: settle_ms = 0 times out at the next superframe — never 'never', and never "
          "before the module has been SENT the switch") {
    // A module declaring an instant switch (protocol-l3 §3.2's "instant DSP module") still has to
    // be told: a zero window measured from the API call would be spent at the first superframe,
    // and drain_channel_switches() would then drop the request as belonging to a switch no longer
    // outstanding — the application told "did not complete" for a switch no module ever saw.
    Rig rig(0);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    // On the wire FIRST, with nothing reported yet: the timeout sweep runs at open_superframe(),
    // ahead of the demand phase, so a window armed at acceptance would have fired before this.
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    const uint64_t issued_at = rig.issued_at(id);
    REQUIRE(Bk::node(rig.engine(), id).switch_deadline_us == issued_at);

    // And then, at the very next superframe, it is reported: a zero window is reachable, never
    // "never" (the `>=` in tick_switch_timeouts()).
    const uint64_t fired =
        rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut, timeout_slack_us());
    REQUIRE(fired >= issued_at);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
}

TEST_CASE("FR-012: settle_ms at the descriptor's own maximum is a REACHABLE deadline") {
    // LIMIT_switching_settle_ms_max is the YAML's cap on the SWITCHING record (l3/l3_descriptor.cpp
    // refuses above it), so this is the longest window any legal module can declare. Stepped a
    // superframe at a time rather than a byte at a time: five seconds of simulated time at one
    // engine call per byte time is half a million calls for one assertion, and the engine issues at
    // most one request per call either way (core_engine.hpp).
    const uint16_t settle_ms = static_cast<uint16_t>(omgp::LIMIT_switching_settle_ms_max);
    Rig rig(settle_ms);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u; }, 20u);
    const uint64_t deadline = rig.deadline_for(rig.issued_at(id));
    REQUIRE(Bk::node(rig.engine(), id).switch_deadline_us == deadline);

    const uint64_t coarse = omgp::TRUNK_T_poll_us;
    const uint64_t fired = rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                                   deadline - rig.now_us() + 20u * coarse, coarse);
    REQUIRE(fired >= deadline);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
}

TEST_CASE("FR-012 / #1257: a descriptor with no SWITCHING record is rejected at admission, so "
          "no switch is ever sent to it") {
    // protocol-l3 §4.1 makes SWITCHING required. Before #1257 the engine admitted such a
    // descriptor and read the absence as settle_ms 0; since the maintainer ruling of 2026-12-21 it
    // runs l3::validate_descriptor before admitting, so this module never reaches Discovered.
    // Converted from the earlier "times out at the next superframe" case on that ruling.
    Rig rig(0, /*with_switching=*/false);
    rig.install(kBp, kNeverSettles, 0);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeDescriptorRejected) >= 1u; },
                  400u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    REQUIRE(rig.discovered_ids().empty());
    const uint8_t id = rig.recorder().first(LifecycleKind::NodeDescriptorRejected).ev.node_id;
    REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::DescriptorRejected);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::NotDiscovered);
    rig.run_for(timeout_slack_us());
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
}

TEST_CASE("FR-013: the settle-timeout sweep covers the WHOLE module address window, and fires AT "
          "the deadline instant rather than after it") {
    // tick_switch_timeouts() driven directly, for the two reasons the seam's own note gives: R-06
    // assigns node ids first-fit from ADDR_module_min, so no scripted rig can put an outstanding
    // switch at the TOP of the window; and the sweep must be run at a CHOSEN instant for "at the
    // deadline, not after it" to be asserted exactly rather than within a superframe's slack.
    // The records are seeded through the seam — the only case in this file that writes engine
    // state, and it writes only the three fields the sweep reads.
    Rig rig(20);
    CoreEngine& engine = rig.engine();
    const uint64_t at = 7u * kUsPerMs;
    const uint8_t lowest = omgp::ADDR_module_min;
    const uint8_t next_up = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
    const uint8_t highest = omgp::ADDR_module_max;
    const uint8_t not_yet = static_cast<uint8_t>(omgp::ADDR_module_max - 1u);
    for (const uint8_t id : {lowest, next_up, highest, not_yet}) {
        NodeRecord& node = Bk::node(engine, id);
        node.in_use = true;
        node.switch_outstanding = true;
        node.switch_deadline_us = (id == not_yet) ? at + 1u : at;
    }

    Bk::tick_switch_timeouts(engine, at);
    engine.drain_callbacks();

    // Every id in the window, not just the one the rigs above happen to use: the first, the one
    // after it (so a sweep that stepped the wrong way is visible) and the last.
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, lowest) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, next_up) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, highest) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 3u);
    REQUIRE(!Bk::node(engine, highest).switch_outstanding);

    // One microsecond later is still the module's: the deadline instant is the FIRST instant the
    // switch has overrun, so a window that has not reached it is untouched.
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, not_yet) == 0u);
    REQUIRE(Bk::node(engine, not_yet).switch_outstanding);
}

// --- what the timeout is NOT --------------------------------------------------------------

TEST_CASE("FR-013: a settle timeout is not a transport failure — no module health transition and "
          "no failure accounting (trunk §7)") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                  rig.timeout_budget(requested_at));

    // The node ANSWERED every transaction it was sent — the acceptance included — so trunk §7's
    // module-level accounting (research.md R-03) must see nothing at all.
    REQUIRE(Bk::node(rig.engine(), id).consecutive_failures == 0u);
    REQUIRE(!Bk::node(rig.engine(), id).suspect_or_worse);
    REQUIRE(!Bk::node(rig.engine(), id).offline);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
}

TEST_CASE("FR-013: the timeout re-issues nothing — protocol-l3 §3.2 gives the host no retry for a "
          "switch that did not settle") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                  rig.timeout_budget(requested_at));
    const size_t issued = rig.transcript().count(omgp::OP_SELECT_CHANNEL);
    rig.run_for(10u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(issued == 1u);
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u);
    REQUIRE(Bk::channel_queued(rig.engine()) == 0u);
}

TEST_CASE("CLAUDE.md rule 3: the deadline is read against the INJECTED clock — run_superframe() "
          "called repeatedly at a fixed instant never times a switch out") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    // Two hundred calls, no clock movement. If anything here counted CALLS instead of reading the
    // clock, the 20 ms window would have been declared spent long before this loop ended.
    for (int i = 0; i < 200; ++i) {
        rig.poke();
    }
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);

    // The same engine, with only the clock advanced, does report it.
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchTimedOut,
                                  20u * static_cast<uint64_t>(20u * kUsPerMs));
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
}

TEST_CASE("FR-021: the timeout is ENQUEUED by run_superframe() and delivered only by "
          "drain_callbacks()") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    rig.set_drain_each_step(false);
    const uint64_t requested_at = rig.now_us();
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    rig.run_for(rig.timeout_budget(requested_at));
    // Queued, with no callback invoked (the recorder has seen nothing at all).
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchTimedOut) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchTimedOut) == 0u);
}

TEST_CASE("CLAUDE.md rule 5: select_channel() and the per-superframe timeout check allocate "
          "nothing") {
    Rig rig(20);
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    // The test's own instruments are detached first: a transcript sink pushing onto a std::vector
    // and a recorder copying a delivery are HOST-only code (CLAUDE.md rule 5 scopes the embedded
    // path to core/, link/, l3/), and charging them to the engine would make this case assert the
    // opposite of what it claims.
    rig.detach_transcript();
    rig.set_drain_each_step(false);
    const uint64_t requested_at = rig.now_us();
    CoreStatus accepted = CoreStatus::QueueFull;
    HEAP_FREE_SCOPE({ accepted = rig.engine().select_channel(id, kWanted); });
    REQUIRE(accepted == CoreStatus::Ok);
    // The transcript is detached here, so the issuance instant cannot be read: the horizon carries
    // the whole window plus a demand slot's worth for the request to reach the wire (FR-012's
    // window starts there), which is what the assertion below needs to be non-vacuous.
    const uint64_t deadline = rig.deadline_for(requested_at) + transaction_budget_us();
    HEAP_FREE_SCOPE({
        while (rig.now_us() <= deadline + timeout_slack_us()) {
            rig.step_bare();
        }
    });
    // The guard would pass vacuously if nothing had happened: this ran the whole path, timeout
    // included.
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchTimedOut) == 1u);
}

// --- Issue #1123: a REFUSED switch is reported at once (ruling 2026-12-20, item 1) -----------
//
// docs/OPEN-QUESTIONS.md 2026-12-20 "Maintainer rulings on seven pending entries", item 1,
// option (c): an ERROR answer to SELECT_CHANNEL (the module refusing the channel, protocol-l3
// §3.1, or trunk §8's backplane answering ERR_BUSY on its behalf) clears the outstanding switch
// and is reported AT ONCE as LifecycleKind::ChannelSwitchRefused carrying the error code. These
// cases replace nothing: no case above asserted the superseded "left outstanding, reported only
// by the deadline" choice for an ERROR answer. The refusal is scripted with
// ChannelStep::refuse_code, which answers the SELECT_CHANNEL, and only it, with a real §3.1
// ERROR frame built by the L3 codecs.
//
// The NO-ANSWER path (link failure) is not re-tested here because it does not change: in
// complete_request() the `!answered` branch returns before the per-kind dispatch that now handles
// the refusal, so an unanswered SELECT_CHANNEL never reaches it (by construction).

namespace {

// Long enough that "at once" and "at the deadline" are different instants by a wide margin: the
// refusal must arrive within a transaction budget, the deadline is far further out.
constexpr uint16_t kRefusalSettleMs = 200;

ChannelStep refusing(uint8_t code) {
    return ChannelStep{false, 0, code};
}

} // namespace

TEST_CASE("#1123: an ERROR answer to SELECT_CHANNEL clears the switch WHEN THE TRANSACTION "
          "CONCLUDES and enqueues exactly one ChannelSwitchRefused naming node, channel and code") {
    // Both of the ruling's named shapes: the module's own refusal of a channel it does not declare
    // (ERR_UNKNOWN_TARGET, protocol-l3 §3.1's "unknown param/channel"), and the bridged ERR_BUSY
    // of trunk §8. On the wire both are one ERROR frame from the backplane's address.
    const uint8_t code = GENERATE(omgp::ERR_UNKNOWN_TARGET, omgp::ERR_BUSY);
    CAPTURE(code);
    Rig rig(kRefusalSettleMs);
    const uint8_t id = rig.bring_up(kBp, refusing(code));
    rig.set_drain_each_step(false);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);

    // Run only until the refusal is ENQUEUED — no callback drained — so the switch's state is read
    // at the superframe that concluded the transaction, not at some later one.
    rig.run_until(
        [&] {
            return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchRefused) > 0u;
        },
        20u);
    REQUIRE(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, id) == 1u);
    REQUIRE(!Bk::node(rig.engine(), id).switch_outstanding);
    // "At once": well inside the declared window, so this cannot be the deadline in disguise.
    REQUIRE(rig.now_us() < rig.deadline_for(rig.issued_at(id)));
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchRefused) == 1u);
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchTimedOut) == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 1u);
    const Delivery d = rig.recorder().first(LifecycleKind::ChannelSwitchRefused);
    REQUIRE(d.ev.node_id == id);
    REQUIRE(d.ev.refused_channel == kWanted);
    REQUIRE(d.ev.refused_error == code);
    // Not reported as a completion, nor as a module event.
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ModuleEvent, id) == 0u);

    // Exactly one, however long the rig runs on: nothing re-issues the switch (protocol-l3 §3.2
    // grants no retry) and nothing reports it a second time.
    rig.set_drain_each_step(true);
    rig.run_for(10u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 1u);
    REQUIRE(rig.transcript().count(omgp::OP_SELECT_CHANNEL) == 1u);
}

TEST_CASE("#1123: after a refusal, the declared switching window elapsing reports NO "
          "ChannelSwitchTimedOut for that switch") {
    const uint8_t code = GENERATE(omgp::ERR_UNKNOWN_TARGET, omgp::ERR_BUSY);
    CAPTURE(code);
    Rig rig(kRefusalSettleMs);
    const uint8_t id = rig.bring_up(kBp, refusing(code));
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchRefused, transaction_budget_us());

    // Past the deadline the issuance armed, by the sweep's full slack: on main this is exactly the
    // horizon at which FR-013 reported the refused switch as a timeout.
    const uint64_t deadline = rig.deadline_for(rig.issued_at(id));
    rig.run_for(deadline - rig.now_us() + timeout_slack_us());
    REQUIRE(rig.now_us() > deadline);
    REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchRefused, id) == 1u);
}

TEST_CASE("#1123: after a refusal, a new select_channel() for the same node is accepted "
          "immediately") {
    const uint8_t code = GENERATE(omgp::ERR_UNKNOWN_TARGET, omgp::ERR_BUSY);
    CAPTURE(code);
    Rig rig(kRefusalSettleMs);
    const uint8_t id = rig.bring_up(kBp, refusing(code));
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    const uint64_t refused_at =
        rig.run_until_delivered(LifecycleKind::ChannelSwitchRefused, transaction_budget_us());

    // Immediately: no further superframe is run between the delivery and the call, and the clock
    // still reads the delivery instant — so this is not the deadline having freed the slot.
    REQUIRE(rig.now_us() == refused_at);
    REQUIRE(rig.now_us() < rig.deadline_for(rig.issued_at(id)));
    REQUIRE(rig.engine().select_channel(id, 0) == CoreStatus::Ok);
    REQUIRE(Bk::channel_queued(rig.engine()) == 1u);
    REQUIRE(Bk::node(rig.engine(), id).switch_outstanding);
    REQUIRE(Bk::node(rig.engine(), id).switch_channel == 0u);
}

TEST_CASE("#1123: a refused switch is not a transport failure — no module health transition") {
    // The module (or its bridge) ANSWERED: the refusal is a valid L2 response (trunk §8), so the
    // report must not ride on, or be accompanied by, trunk §7's failure accounting.
    const uint8_t code = GENERATE(omgp::ERR_UNKNOWN_TARGET, omgp::ERR_BUSY);
    CAPTURE(code);
    Rig rig(kRefusalSettleMs);
    const uint8_t id = rig.bring_up(kBp, refusing(code));
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    (void)rig.run_until_delivered(LifecycleKind::ChannelSwitchRefused, transaction_budget_us());
    REQUIRE(Bk::node(rig.engine(), id).consecutive_failures == 0u);
    REQUIRE(!Bk::node(rig.engine(), id).suspect_or_worse);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
}

TEST_CASE("CLAUDE.md rule 5: the refusal path allocates nothing") {
    Rig rig(kRefusalSettleMs);
    const uint8_t id = rig.bring_up(kBp, refusing(omgp::ERR_UNKNOWN_TARGET));
    rig.detach_transcript();
    rig.set_drain_each_step(false);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    const uint64_t horizon = rig.now_us() + transaction_budget_us();
    HEAP_FREE_SCOPE({
        while (rig.now_us() <= horizon) {
            rig.step_bare();
        }
    });
    // Non-vacuous: the guarded span ran the refusal path itself.
    REQUIRE(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ChannelSwitchRefused) == 1u);
}

// --- Issue #1367: protocol-l3 §3.1's response/error-flag rules on a SELECT_CHANNEL answer ------
//
// "A message with bit1 set and bit0 clear is not a response and is not read as an answer", so an
// ERROR without the response flag refuses nothing; and a SELECT_CHANNEL carrying bit1 is malformed,
// so it accepts nothing. Either way the switch is left where an unreadable answer leaves it: still
// outstanding, reported by FR-013's deadline.

namespace {

constexpr uint8_t kFlagsBoth = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);

struct SwitchAnswer {
    const char* what;
    uint8_t opcode;
    uint8_t flags;
    std::vector<uint8_t> payload;
};

// Issues a switch and hands the engine `a` as THE answer to it, while the request is outstanding
// at link::Master. Returns the module's node id.
uint8_t switch_answered_with(Rig& rig, const SwitchAnswer& a) {
    const uint8_t id = rig.bring_up(kBp, kNeverSettles);
    REQUIRE(rig.engine().select_channel(id, kWanted) == CoreStatus::Ok);
    rig.run_until([&] { return Bk::select_channel_outstanding(rig.engine()); }, 20u);
    // protocol-l3 §3's header by hand: encode_header() refuses to emit a reserved flag bit.
    std::vector<uint8_t> msg = {a.opcode, id, 0x00u, a.flags,
                                static_cast<uint8_t>(a.payload.size())};
    msg.insert(msg.end(), a.payload.begin(), a.payload.end());
    Bk::answer_outstanding(rig.engine(), msg.data(), msg.size(), rig.now_us());
    rig.engine().drain_callbacks();
    return id;
}

} // namespace

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a SELECT_CHANNEL answer that is not a "
          "response refuses nothing — the switch stays outstanding and FR-013's deadline reports "
          "it") {
    const std::vector<uint8_t> refusal = {omgp::ERR_UNKNOWN_TARGET};
    const SwitchAnswer answers[] = {
        {"an ERROR with bit1 only", omgp::OP_ERROR, omgp::FLAG_error, refusal},
        {"an ERROR with neither bit", omgp::OP_ERROR, 0x00u, refusal},
        {"an ERROR with every bit but bit0", omgp::OP_ERROR, 0xFEu, refusal},
        // These three already left the switch alone before #1367: controls, not evidence for it.
        {"CONTROL: an acceptance with bit1 only", omgp::OP_SELECT_CHANNEL, omgp::FLAG_error, {}},
        {"CONTROL: MALFORMED, an acceptance with bit0 and bit1",
         omgp::OP_SELECT_CHANNEL,
         kFlagsBoth,
         {}},
        {"CONTROL: an unknown opcode with bit0", 0xFEu, omgp::FLAG_response, {}},
    };
    for (const SwitchAnswer& a : answers) {
        CAPTURE(a.what);
        Rig rig(kRefusalSettleMs);
        const uint8_t id = switch_answered_with(rig, a);
        CHECK(Bk::node(rig.engine(), id).switch_outstanding);
        CHECK(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::ChannelSwitchTimedOut) == 0u);
        const uint64_t deadline = rig.deadline_for(rig.issued_at(id));
        REQUIRE(rig.now_us() < deadline);

        rig.run_for(deadline - rig.now_us() + timeout_slack_us());
        REQUIRE(rig.recorder().count_for(LifecycleKind::ChannelSwitchTimedOut, id) == 1u);
        CHECK(rig.recorder().first(LifecycleKind::ChannelSwitchTimedOut).at_us >= deadline);
        CHECK(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 0u);
        CHECK_FALSE(Bk::node(rig.engine(), id).switch_outstanding);
    }
}

TEST_CASE("#1367 CONTROL (protocol-l3 §3.1/§3): an ERROR answer to SELECT_CHANNEL that IS a "
          "response still refuses the switch at once, with or without bit1 and whatever the "
          "reserved bits") {
    // Bit1 is the ENCODER's duty on an ERROR; an ERROR without it is still read, or the module's
    // stated reason would be lost.
    for (const uint8_t flags : {omgp::FLAG_response, kFlagsBoth, uint8_t{0xFDu}, uint8_t{0xFFu}}) {
        CAPTURE(static_cast<unsigned>(flags));
        Rig rig(kRefusalSettleMs);
        const uint8_t id = switch_answered_with(
            rig, {"an ERROR", omgp::OP_ERROR, flags, {omgp::ERR_UNKNOWN_TARGET}});
        CHECK_FALSE(Bk::node(rig.engine(), id).switch_outstanding);
        REQUIRE(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 1u);
        const Delivery d = rig.recorder().first(LifecycleKind::ChannelSwitchRefused);
        CHECK(d.ev.node_id == id);
        CHECK(d.ev.refused_channel == kWanted);
        CHECK(d.ev.refused_error == omgp::ERR_UNKNOWN_TARGET);
    }
}

TEST_CASE("#1367 CONTROL (protocol-l3 §3.1): an ERROR whose code is unallocated or whose detail is "
          "over-long leaves the switch to the deadline, and the empty acceptance reports nothing") {
    uint8_t unallocated = 0;
    for (unsigned c = 0xFFu; c > 0u && unallocated == 0u; --c) {
        bool known = false;
        for (const uint8_t k : omgp::ERROR_CODES) {
            known = known || k == static_cast<uint8_t>(c);
        }
        unallocated = known ? uint8_t{0} : static_cast<uint8_t>(c);
    }
    REQUIRE(unallocated != 0u);
    const SwitchAnswer answers[] = {
        {"the empty acceptance payload", omgp::OP_SELECT_CHANNEL, omgp::FLAG_response, {}},
        {"an unallocated code", omgp::OP_ERROR, kFlagsBoth, {unallocated}},
        {"an over-long detail", omgp::OP_ERROR, kFlagsBoth,
         std::vector<uint8_t>(omgp::LIMIT_error_detail_max + 2u, omgp::ERR_INTERNAL)},
    };
    for (const SwitchAnswer& a : answers) {
        CAPTURE(a.what);
        Rig rig(kRefusalSettleMs);
        const uint8_t id = switch_answered_with(rig, a);
        CHECK(Bk::node(rig.engine(), id).switch_outstanding);
        CHECK(rig.recorder().count(LifecycleKind::ChannelSwitchRefused) == 0u);
    }
}
