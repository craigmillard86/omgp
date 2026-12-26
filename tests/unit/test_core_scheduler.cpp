// The superframe scheduler under demand load — spec 003 User Story 2 (tasks.md T025, made to
// pass by T028's budget accounting and T029's drain loop). Driven against a real CoreEngine over
// the real link::Master and link::HealthTracker it owns, answered by MockL3Node (R-08) on a
// FakeClock: no hand-built frames, no wall clock (CLAUDE.md rule 3).
// Spec: spec.md US2 Acceptance Scenarios 1-3, SC-003, SC-007, FR-002 (every enrolled
// backplane's status poll before any other traffic of that superframe), FR-003 (exactly one
// enrolment probe), FR-004/FR-005 (demand traffic into the remaining budget; carry-over, never
// truncation), FR-020 (events drain ahead of descriptor chunks ahead of parameter operations),
// FR-021 (no callback from run_superframe()), FR-025 (K = 1 event per node per superframe turn),
// FR-027 (the budget is MEASURED, with a conservative seed until a target has been timed),
// FR-028 (demand-priority demotion, reported; FR-002/FR-003 stay unconditional);
// data-model.md §6 (the three rings), §7 (LifecycleKind), §9 (SuperframeBudget);
// research.md R-07 (ring order), R-11 (budget in simulated µs); contracts/core-cpp.md.
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT (CLAUDE.md rule 11).
//   * It is an oracle for the SCHEDULER: the order traffic is issued in, what the budget admits
//     and carries over, which target is demoted and when, and what is reported.
//   * It is NOT an oracle for the end-to-end event path. `on_status_block()` is empty at this
//     head and tasks.md gives `event_pending` tracking to T039 (US4), so nothing in production
//     fills `event_queue_`. Every event case below pushes its items through CoreEngineTestSeam,
//     which makes those cases assertions about the DRAIN, not about FR-015's detection half.
//   * It is therefore NOT an oracle for SC-002's latency bound, which is measured from the
//     module event OCCURRING: tasks.md gives that assertion, in both the isolated and the
//     concurrent-load cases, to T040. AS3 is asserted below for the part of it this file can
//     settle — that a parameter burst in flight neither delays nor reorders a concurrent event
//     drain — and says so in its own header.
//   * It is NOT an oracle for what a parameter answer means. T030 owns decoding a GetParamResp
//     and reporting FR-023's ParamSetFailed; here a parameter transaction's answer is consumed
//     for its timing alone, which is what the budget needs.
//   * The fair share, the demotion threshold and the ring-rotation bound are this engine's own
//     choices where the artefacts are silent — each argued in docs/OPEN-QUESTIONS.md 2026-10-08
//     and asserted below through behaviour, never by restating the constant.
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
using omgp::core::EventDrainItem;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamOpItem;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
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
// defines the accessors it needs.
namespace omgp::core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    // T039 will fill this ring from a status block's event_pending; until then a test is its
    // only producer, which is why every event case here is about the drain alone.
    static bool push_event(CoreEngine& engine, uint8_t node_id) {
        EventDrainItem item{};
        item.node_id = node_id;
        return engine.event_queue_.push(item);
    }
    static bool push_desc(CoreEngine& engine, uint8_t node_id, uint16_t offset) {
        DescChunkItem item{};
        item.node_id = node_id;
        item.offset = offset;
        return engine.desc_queue_.push(item);
    }
    static size_t event_queued(CoreEngine& engine) {
        return engine.event_queue_.size();
    }
    static size_t desc_queued(CoreEngine& engine) {
        return engine.desc_queue_.size();
    }
    static size_t param_queued(CoreEngine& engine) {
        return engine.param_queue_.size();
    }
    static bool pop_param(CoreEngine& engine, ParamOpItem& out) {
        return engine.param_queue_.pop(out);
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static BackplaneRecord& backplane(CoreEngine& engine, uint8_t addr) {
        return engine.backplanes_[CoreEngine::backplane_index(addr)];
    }
    static SuperframeBudget& budget(CoreEngine& engine) {
        return engine.budget_;
    }
    static uint32_t superframe(CoreEngine& engine) {
        return engine.superframe_;
    }
    static uint64_t fair_share_us(CoreEngine& engine) {
        return engine.fair_share_us();
    }
    static bool& demand_issued(CoreEngine& engine) {
        return engine.demand_issued_;
    }
    static const EventDrainItem& event_at(CoreEngine& engine, size_t i) {
        return engine.event_queue_.at(i);
    }
    // T031: the descriptor-chunk ring's carry-over state. An item the budget refuses is HELD
    // outside the ring (desc_hold_) rather than pushed back, so that FR-005's carry-over keeps
    // its FIFO place — a push would send it behind every item queued after it (core_engine.hpp).
    // So "still queued, by identity" is desc_queued() + these two together, never the count alone.
    static bool desc_held(CoreEngine& engine) {
        return engine.desc_held_;
    }
    static const DescChunkItem& desc_hold(CoreEngine& engine) {
        return engine.desc_hold_;
    }
    static const DescChunkItem& desc_at(CoreEngine& engine, size_t i) {
        return engine.desc_queue_.at(i);
    }
    static const ParamOpItem& param_at(CoreEngine& engine, size_t i) {
        return engine.param_queue_.at(i);
    }
    // T031: whether the ONE outstanding transaction (trunk §3) is a descriptor chunk. Returned as
    // a bool and not as the TxKind itself, because TxKind is a private nested enum this seam may
    // name and the test bodies below — which are not friends — may not. It brackets the moment the
    // chunk concludes, which is the only moment its own debit can be attributed to it.
    static bool tx_is_read_desc(CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::ReadDesc;
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

// R-09: the max_len every engine READ_DESC asks for (core_engine.cpp's kDescChunkMax): the
// l3 payload less the response's own u16 offset and u8 length.
constexpr uint16_t kDescChunkMax = static_cast<uint16_t>(omgp::LIMIT_max_l3_payload - 3u);

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// data-model.md §9 / R-11: the conservative seed `cost_estimate()` falls back to for a target
// never yet measured, and R-11's ORIGINAL standing rule before FR-027 demoted it to a seed —
// restated from the generated timing symbols (CLAUDE.md rule 4), never from a literal. This is
// not an assertion about the engine's behaviour; it is the premise one case below needs in order
// to discriminate anything at all, so that case asserts the comparison rather than assuming it.
uint64_t worst_case_seed_us() {
    const uint64_t frame_us = static_cast<uint64_t>(omgp::link::kMaxWire) * byte_us();
    return 2u * frame_us + omgp::TRUNK_T_turn_min_us + omgp::TRUNK_T_gap_us;
}

// --- the transcript (T023): what the trunk was asked to carry, in order --------------------------

struct Transcript {
    std::vector<TranscriptEntry> lines;

    static void record(void* ctx, const TranscriptEntry& e) {
        static_cast<Transcript*>(ctx)->lines.push_back(e);
    }
    size_t count(uint8_t opcode) const {
        size_t n = 0;
        for (const TranscriptEntry& e : lines) {
            if (e.opcode == opcode) {
                ++n;
            }
        }
        return n;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().superframe;
    }
    // The opcodes of one superframe, in the order they were issued — what every ordering
    // assertion below reads, rather than a count that cannot see order at all.
    std::vector<uint8_t> opcodes_in(uint32_t superframe) const {
        std::vector<uint8_t> out;
        for (const TranscriptEntry& e : lines) {
            if (e.superframe == superframe) {
                out.push_back(e.opcode);
            }
        }
        return out;
    }
    std::vector<TranscriptEntry> entries_in(uint32_t superframe) const {
        std::vector<TranscriptEntry> out;
        for (const TranscriptEntry& e : lines) {
            if (e.superframe == superframe) {
                out.push_back(e);
            }
        }
        return out;
    }
};

bool is_status_poll(uint8_t opcode) {
    return opcode == omgp::OP_GET_STATUS || opcode == omgp::OP_BP_SLOT_MAP;
}
bool is_param_op(uint8_t opcode) {
    return opcode == omgp::OP_SET_PARAM || opcode == omgp::OP_GET_PARAM;
}

struct Recorder {
    std::vector<LifecycleEvent> lifecycle;
    std::vector<ParamRequestId> result_ids;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        static_cast<Recorder*>(ctx)->lifecycle.push_back(ev);
    }
    static void on_param_result(void* ctx, ParamRequestId id, ParamResult) {
        static_cast<Recorder*>(ctx)->result_ids.push_back(id);
    }
    size_t deliveries() const {
        return lifecycle.size() + result_ids.size();
    }
    size_t count(LifecycleKind kind) const {
        size_t n = 0;
        for (const LifecycleEvent& e : lifecycle) {
            if (e.kind == kind) {
                ++n;
            }
        }
        return n;
    }
    const LifecycleEvent* first(LifecycleKind kind) const {
        for (const LifecycleEvent& e : lifecycle) {
            if (e.kind == kind) {
                return &e;
            }
        }
        return nullptr;
    }
};

// --- descriptors --------------------------------------------------------------------------------

struct Descriptor {
    std::vector<uint8_t> bytes;
    uint16_t crc = 0;
};

Descriptor make_descriptor() {
    uint8_t buf[omgp::LIMIT_max_descriptor_bytes];
    omgp::l3::DescriptorWriter writer(buf, sizeof buf);
    REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{omgp::MODULE_TYPE_CODES[0]}) ==
            omgp::l3::Status::Ok);
    const char* name = "scheduler-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x4321, 2, 3}) == omgp::l3::Status::Ok);
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

// --- the rig ------------------------------------------------------------------------------------

class Rig {
  public:
    Rig() : node_(clock_), descriptor_(make_descriptor()) {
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

    // A backplane whose modules answer IDENTIFY, READ_DESC and parameter operations. `pad_bytes`
    // is the ERROR detail padding of "#110 F2c": an answer that is protocol-legal and simply
    // EXPENSIVE, which is how a target overruns its share without failing (spec SC-007).
    void install(uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        steps.push_back(L3Step::of(ParamStep{true, 2048, 0}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // Replaces a backplane's status answer with one carrying `event_pending` events, leaving the
    // rest of its script as it was. Used by the FR-025 cases.
    void set_event_pending(uint8_t addr, uint8_t pending) {
        std::vector<L3Step>& steps = scripts_[addr];
        REQUIRE(!steps.empty());
        steps[1] = L3Step::of(StatusStep{ready_status(pending)});
        node_.set_script(addr, steps.data(), steps.size());
    }

    // SC-007's expensive backplane: its answers take several times an honest one's turnaround,
    // which is a protocol-legal slow answer and therefore a real FR-027 measurement rather than
    // a stipulated constant. The case asserts the honest cost is under the share and the
    // expensive one over it, so a change to either constant fails the case rather than quietly
    // stopping it from discriminating.
    void make_expensive(uint8_t addr) {
        node_.set_answer_delay(addr, kExpensiveDelayUs);
    }
    void make_honest(uint8_t addr) {
        node_.set_answer_delay(addr, 0u);
    }

    void step(uint64_t step_us) {
        now_us_ += step_us;
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
    }

    // Drives until `done()` holds, failing at a stall rather than after a flat budget — the
    // idiom tests/unit/test_core_discovery.cpp's run_until() uses, for the same reason.
    template <typename Done> void run_until(Done done, uint32_t horizon) {
        uint32_t last = transcript_.last_superframe();
        const uint32_t limit = last + horizon;
        uint64_t idle = 0;
        for (;;) {
            step(byte_us());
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

    void run_superframes(uint32_t n) {
        const uint32_t target = transcript_.last_superframe() + n;
        run_until([&] { return transcript_.last_superframe() >= target; }, n + 2u);
    }

    size_t discovered_count() const {
        size_t n = 0;
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            if (engine_->discovery_state(static_cast<uint8_t>(id)) == DiscoveryState::Discovered) {
                ++n;
            }
        }
        return n;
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
    // Over the fair share a loaded benchmark rig computes, and inside trunk §9's T_resp so the
    // answer still ARRIVES — an expensive answer, not a lost one.
    static constexpr uint64_t kExpensiveDelayUs = (omgp::TRUNK_T_resp_us * 3u) / 4u;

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
};

// The SC-001 benchmark rig: 3 backplanes, 4 occupied slots each, all 12 modules Discovered.
void bring_up_rig(Rig& rig) {
    for (uint8_t i = 0; i < 3u; ++i) {
        rig.install(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 4, 0x0Fu);
    }
    rig.run_until([&] { return rig.discovered_count() == 12u; }, 200u);
    REQUIRE(rig.discovered_count() == 12u);
}

// `n` honest backplanes with ONE occupied slot each (protocol-l3 §2: ADDR_backplane_min ..
// ADDR_backplane_max is 0x01..0x0F, so 15 is the largest legal enrolment). One slot apiece keeps
// the discovery traffic proportional to the thing being varied — the ENROLLED COUNT, which is
// fair_share_us()'s only input — rather than to four modules per backplane.
void bring_up_n(Rig& rig, uint8_t n) {
    for (uint8_t i = 0; i < n; ++i) {
        rig.install(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 1, 0x01u);
    }
    rig.run_until([&] { return rig.discovered_count() == static_cast<size_t>(n); },
                  60u * static_cast<uint32_t>(n) + 200u);
    REQUIRE(rig.discovered_count() == static_cast<size_t>(n));
}

// The backplane-level demotions an application was actually told about, which is what SC-007's
// signal is. Counted apart from the node-level ones because this file's node arm has its own,
// separately recorded consequence (an honest READ_DESC can exceed the share on a rig whose
// descriptor runs to several chunks — docs/OPEN-QUESTIONS.md 2026-10-08), and a case about the
// SHARE must not be made green or red by that.
size_t backplane_demotions(const Recorder& recorder) {
    size_t n = 0;
    for (const LifecycleEvent& e : recorder.lifecycle) {
        if (e.kind == LifecycleKind::Demoted && e.demoted_is_backplane) {
            ++n;
        }
    }
    return n;
}

// Runs until this backplane's next GET_STATUS has CONCLUDED and reports whether it measured over
// the fair share — one FR-028 charge event of the backplane arm (its GET_STATUS and nothing else,
// core_engine.cpp's account_overrun()). Read from the transcript and the measured duration, never
// from the engine's own overrun counter or demotion state, so the cases below judge the engine
// against outcomes it did not supply. trunk §3 allows one outstanding transaction, so the next
// transcript line existing means this one is over; and the duration still belongs to it, because
// that next transaction has only just been issued.
bool next_status_charge(Rig& rig, uint8_t bp) {
    size_t i = rig.transcript().lines.size();
    rig.run_until(
        [&] {
            const std::vector<TranscriptEntry>& lines = rig.transcript().lines;
            while (i < lines.size() && !(lines[i].opcode == omgp::OP_GET_STATUS &&
                                         lines[i].dst == bp && lines[i].node_id == bp)) {
                ++i;
            }
            return i + 1u < lines.size();
        },
        6u);
    return Bk::backplane(rig.engine(), bp).last_measured_duration_us >
           Bk::fair_share_us(rig.engine());
}

// The windowed rule restated as a test-side model (OPEN-QUESTIONS 2026-12-22, item 14): how many
// of the last `window` charge outcomes were over share. Charges before the first recorded one were
// honest, which each case establishes before it starts recording.
size_t over_in_last(const std::vector<bool>& charges, size_t window) {
    size_t n = 0;
    for (size_t k = 0; k < window && k < charges.size(); ++k) {
        n += charges[charges.size() - 1u - k] ? 1u : 0u;
    }
    return n;
}

} // namespace

TEST_CASE("AS1/SC-003/FR-002: a 40-operation parameter burst never delays a superframe's status "
          "polls [scheduler][us2]") {
    // spec US2 AS1: with the SC-001 benchmark rig fully discovered and 40 set_param operations
    // submitted at once, EVERY superframe from submission to the burst's completion issues a
    // status poll for every enrolled backplane strictly BEFORE that superframe's first
    // parameter operation. Asserted on transcript ORDER, not on eventual delivery — a burst
    // that merely completed would satisfy a count-based assertion while starving the polls.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    REQUIRE(ids.size() == 12u);

    const uint32_t first_burst_superframe = rig.transcript().last_superframe() + 1u;
    for (size_t i = 0; i < 40u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0,
                                       static_cast<uint16_t>(i)) == CoreStatus::Ok);
    }

    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 200u);
    const uint32_t last = rig.transcript().last_superframe();

    size_t superframes_with_params = 0;
    for (uint32_t sf = first_burst_superframe; sf <= last; ++sf) {
        const std::vector<uint8_t> ops = rig.transcript().opcodes_in(sf);
        if (ops.empty()) {
            continue;
        }
        size_t polls_before_first_param = 0;
        bool seen_param = false;
        for (const uint8_t op : ops) {
            if (is_param_op(op)) {
                seen_param = true;
                ++superframes_with_params;
                break;
            }
            if (is_status_poll(op)) {
                ++polls_before_first_param;
            }
        }
        if (seen_param) {
            // Three enrolled backplanes, so three polls must already have gone out in this
            // superframe before its first parameter operation (FR-002).
            INFO("superframe " << sf);
            CHECK(polls_before_first_param == 3u);
        }
    }
    CHECK(superframes_with_params > 0u); // the burst did issue, so the check above was reached
}

TEST_CASE("AS2/FR-005: an oversized burst carries its remainder to later superframes rather than "
          "extending the current one [scheduler][us2]") {
    // spec US2 AS2 and FR-005: no superframe's demand traffic is allowed to overrun the budget,
    // and the unsent remainder waits. The carried items are asserted by IDENTITY in queue order
    // (R-07 FIFO), not by count: a count is equally satisfied by a ring that dropped an item and
    // queued a different one, which is exactly what "carry-over, not truncation" forbids.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();

    for (size_t i = 0; i < 40u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0,
                                       static_cast<uint16_t>(100u + i)) == CoreStatus::Ok);
    }
    REQUIRE(Bk::param_queued(rig.engine()) == 40u);

    // Drive until the burst has begun draining, then read the ring. Not "for one superframe":
    // a superframe's demand slot comes after its status polls, so stopping at a superframe
    // boundary stops before the slot. The assertion is about WHAT is left, not about how many
    // superframes it took — and the budget admitting fewer than 40 is the point.
    rig.run_until([&] { return Bk::param_queued(rig.engine()) < 40u; }, 20u);
    const size_t left = Bk::param_queued(rig.engine());
    REQUIRE(left > 0u);  // the budget did not admit the whole burst at once
    REQUIRE(left < 40u); // and it did admit some of it
    const size_t issued = 40u - left;

    for (size_t i = issued; i < 40u; ++i) {
        ParamOpItem item{};
        REQUIRE(Bk::pop_param(rig.engine(), item));
        INFO("carried item " << i);
        CHECK(item.node_id == ids[i % ids.size()]);
        CHECK(item.param_id == static_cast<uint8_t>(i));
        CHECK(item.value == static_cast<uint16_t>(100u + i));
    }
}

TEST_CASE("FR-005: no superframe's demand traffic is admitted past the budget [scheduler][us2]") {
    // The budget is never negative and never exceeds its period: remaining_us is reset to
    // TRUNK_T_poll_us at the start of every superframe and only ever debited within it. Read at
    // every engine call across a burst, so a superframe that admitted an item it could not
    // afford shows up as a budget that saturated at 0 while more items were still being issued.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    for (size_t i = 0; i < 40u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0, 1) ==
                CoreStatus::Ok);
    }

    uint64_t worst = 0;
    while (Bk::param_queued(rig.engine()) > 0u) {
        rig.step(byte_us());
        const omgp::core::SuperframeBudget& b = Bk::budget(rig.engine());
        REQUIRE(b.period_us == omgp::TRUNK_T_poll_us);
        REQUIRE(b.remaining_us <= b.period_us);
        const uint64_t spent = b.period_us - b.remaining_us;
        if (spent > worst) {
            worst = spent;
        }
    }
    // Demand traffic is bounded by the period; the polls and the probe are outside it (FR-028),
    // so this is a bound on what the budget tracks, not on the superframe's wall time.
    CHECK(worst <= omgp::TRUNK_T_poll_us);
}

TEST_CASE("FR-020/R-07: with all three rings pending, events drain before descriptor chunks "
          "before parameter operations [scheduler][us2]") {
    // R-07's fixed order. FR-020 itself only puts events ahead of the other two and is silent on
    // desc-vs-param, so the stricter order below rests on R-07 alone (recorded in this file's
    // header). The event and desc items are pushed through the seam: at this head nothing in
    // production fills the event ring (T039 owns that), and a desc chunk for a Discovered node
    // is not something discovery would queue.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    // Three DISTINCT nodes, one per ring: a descriptor-chunk item is only servable for a node
    // the engine believes is still READING one (the chunk drain drops an item whose node has
    // left ReadingDescriptor, FR-010's slot-emptied rule), while a parameter operation and an
    // event drain are only servable for a node that has REACHED Discovered. One node cannot be
    // both, so loading all three rings on one node would have two of them silently dropped.
    const uint8_t param_node = ids[0], event_node = ids[1], desc_node = ids[2];

    REQUIRE(rig.engine().set_param(param_node, 1, 0, 1) == CoreStatus::Ok);
    Bk::node(rig.engine(), desc_node).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_desc(rig.engine(), desc_node, 0));
    REQUIRE(Bk::push_event(rig.engine(), event_node));

    // Drive until all three have been issued, then read the order they went out in.
    const size_t before = rig.transcript().lines.size();
    rig.run_until(
        [&] {
            return Bk::event_queued(rig.engine()) == 0u && Bk::desc_queued(rig.engine()) == 0u &&
                   Bk::param_queued(rig.engine()) == 0u;
        },
        60u);

    std::vector<uint8_t> demand;
    for (size_t i = before; i < rig.transcript().lines.size(); ++i) {
        const uint8_t op = rig.transcript().lines[i].opcode;
        if (op == omgp::OP_GET_EVENT || op == omgp::OP_READ_DESC || is_param_op(op)) {
            demand.push_back(op);
        }
    }
    REQUIRE(demand.size() >= 3u);
    // The first occurrence of each kind, in R-07's order.
    size_t ev = demand.size(), de = demand.size(), pa = demand.size();
    for (size_t i = 0; i < demand.size(); ++i) {
        if (demand[i] == omgp::OP_GET_EVENT && ev == demand.size()) {
            ev = i;
        }
        if (demand[i] == omgp::OP_READ_DESC && de == demand.size()) {
            de = i;
        }
        if (is_param_op(demand[i]) && pa == demand.size()) {
            pa = i;
        }
    }
    CHECK(ev < de);
    CHECK(de < pa);
}

TEST_CASE("FR-025: at most one GET_EVENT per node per superframe, however many events that node "
          "reports pending [scheduler][us2]") {
    // spec FR-025: K = 1 per node per superframe turn, and `remaining_count` is advisory — it
    // decides only whether to re-queue, and MUST NOT size a buffer or bound a loop (R-07). The
    // ring is loaded with several items for ONE node, which is the shape a node reporting
    // further events pending produces; the assertion is per superframe, so a drain that honoured
    // the queue but not the turn would issue them all in one superframe and fail.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t node = ids[0];

    for (int i = 0; i < 4; ++i) {
        REQUIRE(Bk::push_event(rig.engine(), node));
    }
    const uint32_t first = rig.transcript().last_superframe() + 1u;
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 60u);
    const uint32_t last = rig.transcript().last_superframe();

    size_t superframes_with_an_event = 0;
    for (uint32_t sf = first; sf <= last; ++sf) {
        size_t events_for_node = 0;
        for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
            if (e.opcode == omgp::OP_GET_EVENT && e.node_id == node) {
                ++events_for_node;
            }
        }
        INFO("superframe " << sf);
        CHECK(events_for_node <= 1u);
        if (events_for_node == 1u) {
            ++superframes_with_an_event;
        }
    }
    // Four items for one node therefore take four superframes, not one.
    CHECK(superframes_with_an_event == 4u);

    SECTION("and that superframe still issues its status polls and its enrolment probe") {
        // FR-002/FR-003 are unconditional: the event drain takes a demand slot, never a poll's
        // place or the probe's.
        for (uint32_t sf = first; sf <= last; ++sf) {
            const std::vector<uint8_t> ops = rig.transcript().opcodes_in(sf);
            if (ops.empty()) {
                continue;
            }
            size_t polls = 0;
            for (const uint8_t op : ops) {
                if (is_status_poll(op)) {
                    ++polls;
                }
            }
            INFO("superframe " << sf);
            CHECK(polls == 3u);
        }
    }
}

TEST_CASE("FR-025: one node's queued events do not delay another node's [scheduler][us2]") {
    // R-07's correction: the remainder re-queues behind every OTHER node's pending event, not
    // behind the same node's own next one. Two nodes, the first with several events queued ahead
    // of the second's single one: the second must be served in the superframe after the first's
    // first event, not after all of the first's.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t busy = ids[0], quiet = ids[1];

    REQUIRE(Bk::push_event(rig.engine(), busy));
    REQUIRE(Bk::push_event(rig.engine(), busy));
    REQUIRE(Bk::push_event(rig.engine(), busy));
    REQUIRE(Bk::push_event(rig.engine(), quiet));

    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 60u);

    uint32_t quiet_superframe = 0, busy_second = 0;
    size_t busy_seen = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode != omgp::OP_GET_EVENT) {
            continue;
        }
        if (e.node_id == quiet && quiet_superframe == 0u) {
            quiet_superframe = e.superframe;
        }
        if (e.node_id == busy) {
            ++busy_seen;
            if (busy_seen == 2u) {
                busy_second = e.superframe;
            }
        }
    }
    REQUIRE(quiet_superframe != 0u);
    REQUIRE(busy_second != 0u);
    // The quiet node is served no later than the busy node's SECOND event: K = 1 moved the
    // busy node's remainder behind it.
    CHECK(quiet_superframe <= busy_second);
}

TEST_CASE(
    "FR-021: the superframes that transact demand items invoke no callback [scheduler][us2]") {
    // spec FR-021 / data-model.md §8a: run_superframe() enqueues, drain_callbacks() delivers.
    // Re-asserted here for the bodies T028 and T029 add — the callback-queue test's own note
    // says its version of this claim does not cover them.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    rig.recorder().result_ids.clear();

    for (size_t i = 0; i < 12u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i], 1, 0, 1) == CoreStatus::Ok);
        REQUIRE(Bk::push_event(rig.engine(), ids[i]));
    }
    rig.run_superframes(12);

    CHECK(rig.recorder().deliveries() == 0u);
}

TEST_CASE("FR-018/rule 3: with the clock held fixed no further transaction is issued "
          "[scheduler][us2]") {
    // Every time value comes from the injected FakeClock. A second run_superframe() at the SAME
    // now_us cannot start another transaction: one is outstanding and nothing can have completed
    // without time moving, which is what makes the budget's measured durations meaningful.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    for (size_t i = 0; i < 8u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i], 1, 0, 1) == CoreStatus::Ok);
    }
    rig.run_superframes(1);

    const size_t lines = rig.transcript().lines.size();
    const uint64_t held = rig.now_us();
    for (int i = 0; i < 20; ++i) {
        rig.engine().run_superframe(held);
    }
    CHECK(rig.transcript().lines.size() == lines);
}

TEST_CASE("SC-005/FR-019: the same script issues the same transcript at a finer cadence "
          "[scheduler][us2]") {
    // The scheduler's output is a function of its plan, not of how finely the caller calls it:
    // two rigs driven at one byte time and at a fifth of one, with the same burst, produce the
    // same opcode sequence. Guards against a drain that reads the clock's granularity — the
    // divergence FR-027's measured budget could otherwise introduce.
    std::vector<uint8_t> coarse, fine;
    for (int pass = 0; pass < 2; ++pass) {
        Rig rig;
        bring_up_rig(rig);
        const std::vector<uint8_t> ids = rig.discovered_ids();
        for (size_t i = 0; i < 12u; ++i) {
            REQUIRE(rig.engine().set_param(ids[i], static_cast<uint8_t>(i), 0, 1) ==
                    CoreStatus::Ok);
        }
        const size_t before = rig.transcript().lines.size();
        const uint64_t stride = pass == 0 ? byte_us() : byte_us() / 5u;
        REQUIRE(stride > 0u);
        REQUIRE(byte_us() % stride == 0u);
        while (Bk::param_queued(rig.engine()) > 0u) {
            rig.step(stride);
        }
        std::vector<uint8_t>& out = pass == 0 ? coarse : fine;
        for (size_t i = before; i < rig.transcript().lines.size(); ++i) {
            out.push_back(rig.transcript().lines[i].opcode);
        }
    }
    CHECK(coarse == fine);
}

TEST_CASE("SC-007/FR-027/FR-028: a backplane whose answers cost several times an honest poll is "
          "demoted, reported, and recovers [scheduler][us2]") {
    // spec SC-007 with FR-027's measured budget: a backplane answering every status poll at
    // several times an honest poll's cost has its MODULES' demand items demoted within a bounded
    // number of superframes, LifecycleKind::Demoted is delivered with demoted_is_backplane set,
    // and the demotion clears once its measured cost returns to normal (FR-028).
    //
    // The cost is made real, not stipulated: the expensive backplane answers with a padded
    // ERROR detail ("#110 F2c"), so its answer is protocol-legal and simply longer on the wire,
    // and the duration the budget records for it is MockL3Node's own byte-time scheduling. That
    // is what makes this a test of FR-027's measured path rather than of a seeded constant —
    // quickstart.md §4's discriminating check (hardcode the worst-case bound in place of the
    // measured value) then makes the demotion fail to fire.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t expensive = omgp::ADDR_backplane_min;
    const uint8_t honest = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1);
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();

    // An honest poll is already under the share — nothing is demoted on a healthy rig.
    REQUIRE(Bk::backplane(rig.engine(), expensive).demoted == false);
    REQUIRE(rig.recorder().count(LifecycleKind::Demoted) == 0u);

    rig.make_expensive(expensive);
    const uint32_t from = rig.transcript().last_superframe();
    rig.run_until([&] { return Bk::backplane(rig.engine(), expensive).demoted; }, 40u);
    const uint32_t demoted_at = rig.transcript().last_superframe();

    // Bounded, and the bound is named: the threshold is consecutive superframes of overrun, so
    // the demotion cannot take more than a handful of them once the cost is standing.
    // TIGHT on purpose: GET_STATUS is issued on alternate superframes, so three consecutive
    // overrunning polls land six superframes after the cost becomes standing. A threshold one
    // larger takes eight and fails here, which is what makes this a bound and not a formality.
    INFO("demoted at superframe " << demoted_at << ", cost became expensive after " << from);
    CHECK(demoted_at - from <= 6u);

    rig.engine().drain_callbacks(256);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::Demoted);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == expensive);
    CHECK(ev->demoted_is_backplane == true);

    SECTION("the other backplanes are untouched, and no poll or probe is skipped for any of them") {
        CHECK(Bk::backplane(rig.engine(), honest).demoted == false);
        // Up to but NOT including `demoted_at`: the run stops the instant the demotion fires,
        // which is in the middle of that superframe's poll phase, so it has only the polls it
        // had got to. Every superframe before it is complete.
        for (uint32_t sf = from + 1u; sf < demoted_at; ++sf) {
            const std::vector<uint8_t> ops = rig.transcript().opcodes_in(sf);
            if (ops.empty()) {
                continue;
            }
            size_t polls = 0;
            for (const uint8_t op : ops) {
                if (is_status_poll(op)) {
                    ++polls;
                }
            }
            // FR-002/FR-003 stay unconditional: the demoted backplane's OWN poll is still
            // issued, so all three are present in every superframe throughout.
            INFO("superframe " << sf);
            CHECK(polls == 3u);
        }
    }

    SECTION("FR-028: the demotion clears, and DemotionCleared is delivered") {
        rig.make_honest(expensive);
        rig.recorder().lifecycle.clear();
        rig.run_until([&] { return !Bk::backplane(rig.engine(), expensive).demoted; }, 40u);
        rig.engine().drain_callbacks(256);
        const LifecycleEvent* cleared = rig.recorder().first(LifecycleKind::DemotionCleared);
        REQUIRE(cleared != nullptr);
        CHECK(cleared->node_id == expensive);
        CHECK(cleared->demoted_is_backplane == true);
    }
}

TEST_CASE("FR-027: the fair share is derived from the period and the enrolled count, so a "
          "healthy rig demotes nothing [scheduler][us2]") {
    // The share is this engine's own definition where the artefacts are silent
    // (docs/OPEN-QUESTIONS.md 2026-10-08, and the later entry of the same day for the floor
    // under it): the superframe period divided by the number of enrolled backplanes plus one,
    // never below kMinFairShareUs. Asserted through BEHAVIOUR and through the seam's own reader
    // rather than by restating the arithmetic: on the benchmark rig it must leave an honest poll
    // comfortably inside the share, which is what keeps SC-007 a test of a real overrun rather
    // than of the definition. The case below carries the other half — that the share stays above
    // an honest poll at every legal enrolled count, which THIS case's three backplanes cannot
    // see.
    Rig rig;
    bring_up_rig(rig);
    const uint64_t share = Bk::fair_share_us(rig.engine());
    CHECK(share > 0u);
    CHECK(share < omgp::TRUNK_T_poll_us);

    rig.run_superframes(20);
    for (uint8_t i = 0; i < 3u; ++i) {
        const uint8_t addr = static_cast<uint8_t>(omgp::ADDR_backplane_min + i);
        INFO("backplane " << static_cast<unsigned>(addr));
        CHECK(Bk::backplane(rig.engine(), addr).demoted == false);
        CHECK(Bk::backplane(rig.engine(), addr).last_measured_duration_us < share);
    }
    CHECK(rig.recorder().count(LifecycleKind::Demoted) == 0u);
}

TEST_CASE("FR-027/FR-028: a wholly HONEST rig demotes no backplane at any legal enrolled count "
          "[scheduler][us2]") {
    // The case above runs on the SC-001 rig's THREE backplanes, where the share is 500 us and an
    // honest poll ~360 — so it cannot see what the share does as the divisor grows. The period is
    // fixed at TRUNK_T_poll_us and an honest GET_STATUS round trip costs the same whatever the
    // enrolled count is, so a share of period/(enrolled + 1) alone falls BELOW an honest poll
    // from five enrolled backplanes on, and every healthy backplane on the rig is then demoted
    // for answering normally (red team round 3 @ daaec39, ATTACK A1). That makes SC-007's
    // `Demoted` stop distinguishing an expensive backplane from any backplane, and FR-028's
    // demand-priority ordering a no-op, exactly on the rigs large enough to need it.
    //
    // 15 is the largest legal enrolment (ADDR_backplane_min..max). The premise asserted here is
    // the one the case above asserts for three: every honest poll is INSIDE the share. Both
    // halves matter — the measurement under the share is why no demotion is the right outcome,
    // rather than a demotion the counter happened not to reach.
    const uint8_t enrolled = static_cast<uint8_t>(GENERATE(3, 4, 5, 6, 9, 15));
    Rig rig;
    bring_up_n(rig, enrolled);
    const uint64_t share = Bk::fair_share_us(rig.engine());

    rig.run_superframes(24u);
    rig.engine().drain_callbacks(512);
    uint64_t worst = 0;
    for (uint8_t i = 0; i < enrolled; ++i) {
        const uint8_t addr = static_cast<uint8_t>(omgp::ADDR_backplane_min + i);
        const auto& bp = Bk::backplane(rig.engine(), addr);
        worst = bp.last_measured_duration_us > worst ? bp.last_measured_duration_us : worst;
        INFO("backplane " << static_cast<unsigned>(addr) << " measured "
                          << bp.last_measured_duration_us << " us against a share of " << share);
        CHECK(bp.last_measured_duration_us < share);
        CHECK(bp.demoted == false);
    }
    INFO("enrolled " << static_cast<unsigned>(enrolled) << ", share " << share
                     << " us, worst honest poll " << worst << " us");
    CHECK(backplane_demotions(rig.recorder()) == 0u);
}

TEST_CASE("FR-028: a transaction that never ANSWERS is a trunk fault, not a budget overrun "
          "[scheduler][us2]") {
    // FR-028 demotes a target whose "measured transaction durations consistently exceed their
    // fair share". A transaction that got no answer measured no duration: what elapsed is
    // link::Master's retry and timeout window (trunk §7), ~1270 us against a 500 us share, so
    // charging it demotes a silent target after three failures and reports a BUDGET overrun for
    // a trunk fault (red team round 3 @ daaec39, ATTACK A2). Silence is already reported, as the
    // SUSPECT/OFFLINE transitions the health table owns; the two signals must stay distinct, or
    // an application cannot tell an expensive talker from an absent one.
    //
    // The failure path neither CHARGES nor CLEARS, and the two halves need DIFFERENT pre-state to
    // be observable at all — so this case runs twice (review round 4 on PR #907):
    //   * from a clean slate, which is an oracle for "not charged" only: at 0/false a clear
    //     changes nothing, so that slate cannot fail on one;
    //   * with a demotion already outstanding, which is an oracle for "not cleared" — silence
    //     cannot launder a demotion. On this slate a clear would zero the counter and deliver
    //     DemotionCleared, and a charge would carry the counter past where it started.
    const bool pre_demoted = GENERATE(false, true);
    // kDemoteAfterOverrunSuperframes, which core/ keeps private: the counter as it stands the
    // moment a target has just been demoted, which is the state silence must not launder.
    const uint8_t pre_consecutive = pre_demoted ? 3u : 0u;
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t victim = ids[0];
    const uint8_t victim_bp = Bk::node(rig.engine(), victim).backplane_addr;

    // From a known slate, so what is asserted is this case's own charges and not discovery's.
    // The demoted slate is STIPULATED through the seam rather than earned on an expensive rig:
    // what is under test is what the failure path does to an outstanding demotion, and reaching
    // it by charging would re-test the charge that the other two FR-028 cases already own.
    Bk::node(rig.engine(), victim).consecutive_overrun_superframes = pre_consecutive;
    Bk::node(rig.engine(), victim).demoted = pre_demoted;
    Bk::backplane(rig.engine(), victim_bp).consecutive_overrun_superframes = pre_consecutive;
    Bk::backplane(rig.engine(), victim_bp).demoted = pre_demoted;
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    const size_t before = rig.transcript().lines.size();

    L3Step silence = L3Step::of(SilenceStep{});
    rig.node().set_script(victim_bp, &silence, 1);
    for (int i = 0; i < 4; ++i) {
        REQUIRE(rig.engine().set_param(victim, 1, 0, static_cast<uint16_t>(i)) == CoreStatus::Ok);
        rig.run_superframes(10u);
    }
    rig.engine().drain_callbacks(256);

    // The transactions were really ISSUED, which the demoted slate needs said out loud: a node
    // whose demand priority is reduced is served last (rotate_past_demoted()), so a case that
    // asserted only "nothing changed" would also pass on an engine that never served it at all.
    size_t attempts = 0;
    for (size_t i = before; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i];
        if (e.opcode == omgp::OP_SET_PARAM && e.node_id == victim) {
            ++attempts;
        }
    }
    INFO("pre_demoted " << pre_demoted << ": " << attempts << " SET_PARAM attempts into silence");
    CHECK(attempts == 4u);

    const auto& n = Bk::node(rig.engine(), victim);
    INFO("node " << static_cast<unsigned>(victim) << ": consecutive "
                 << static_cast<unsigned>(n.consecutive_overrun_superframes) << ", last measured "
                 << n.last_measured_duration_us << " us against a share of "
                 << Bk::fair_share_us(rig.engine()) << " us");
    // Exactly as the slate left them, on both slates: not charged (the counter has not advanced
    // and nothing new is demoted) and not cleared (an outstanding demotion is still outstanding).
    CHECK(n.consecutive_overrun_superframes == pre_consecutive);
    CHECK(n.demoted == pre_demoted);
    CHECK(Bk::backplane(rig.engine(), victim_bp).consecutive_overrun_superframes ==
          pre_consecutive);
    CHECK(Bk::backplane(rig.engine(), victim_bp).demoted == pre_demoted);
    CHECK(rig.recorder().count(LifecycleKind::Demoted) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::DemotionCleared) == 0u);
    // And not vacuously: the failures really happened and really elapsed longer than the share,
    // so this case would be green on an engine that charged them only if it charged nothing at
    // all. (last_measured_duration_us is recorded for every terminal outcome, answered or not —
    // it is the budget's measurement of what the superframe spent, which is a separate question
    // from whether a target is to blame for it.)
    CHECK(n.last_measured_duration_us > Bk::fair_share_us(rig.engine()));
}

TEST_CASE("CLAUDE.md rule 5: a superframe under demand load allocates nothing [scheduler][us2]") {
    // rule 5 for the embedded path: the drain loop and the budget accounting run inside the
    // counting heap guard, with all three rings loaded so every branch of the loop is taken.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    for (size_t i = 0; i < 8u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i], 1, 0, 1) == CoreStatus::Ok);
        REQUIRE(Bk::push_event(rig.engine(), ids[i]));
    }
    REQUIRE(Bk::push_desc(rig.engine(), ids[0], 0));
    // The guard counts EVERY allocation on the thread, so the test's own instruments must not
    // grow inside it: the transcript sink is a std::vector whose push_back would otherwise be
    // charged to core/. Reserved here, which is the test's business and not the engine's.
    rig.transcript().lines.reserve(rig.transcript().lines.size() + 4096u);
    rig.recorder().lifecycle.reserve(256u);
    rig.recorder().result_ids.reserve(256u);

    HEAP_FREE_SCOPE({
        for (int i = 0; i < 200; ++i) {
            rig.step(byte_us());
        }
        rig.engine().drain_callbacks(16);
    });
}

TEST_CASE("FR-028: a demoted backplane's modules lose their PLACE in a ring, not their turn "
          "[scheduler][us2]") {
    // The half of demotion that nothing else here observes: what it DOES. Two nodes queue a
    // parameter operation each, the first behind a backplane that is demoted and the second not,
    // so plain arrival order and demoted-last order disagree — the second must be served first,
    // and the first must still be served afterwards (FR-028 demotes priority, not existence).
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    // ids are assigned ascending across backplanes, so the first and last discovered modules sit
    // on different backplanes — asserted rather than assumed, since the whole case rests on it.
    const uint8_t demoted_node = ids.front();
    const uint8_t normal_node = ids.back();
    const uint8_t demoted_bp = Bk::node(rig.engine(), demoted_node).backplane_addr;
    REQUIRE(demoted_bp != Bk::node(rig.engine(), normal_node).backplane_addr);

    Bk::backplane(rig.engine(), demoted_bp).demoted = true;
    REQUIRE(rig.engine().set_param(demoted_node, 11, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(normal_node, 22, 0, 2) == CoreStatus::Ok);
    // Arrival order: the demoted node's operation is at the head.
    REQUIRE(Bk::param_at(rig.engine(), 0).node_id == demoted_node);

    // #1257: the demotion is HELD for the window, and checked still held after it. FR-028 clears a
    // demotion on the target's first in-share transaction (set_demoted()), so a flag set once
    // here lasted only until the demoted backplane's next status poll — this case used to be
    // served before that poll by timing alone, and the larger fixture descriptor (protocol-l3
    // §4.1's required records) moved the phase. Re-asserting it each step keeps the premise
    // ('the head node sits behind a demoted backplane') true for the whole service window.
    rig.run_until(
        [&] {
            Bk::backplane(rig.engine(), demoted_bp).demoted = true;
            return Bk::param_queued(rig.engine()) < 2u;
        },
        20u);
    REQUIRE(Bk::backplane(rig.engine(), demoted_bp).demoted);
    // After one is served, the one LEFT is the demoted node's — so the other went first.
    REQUIRE(Bk::param_queued(rig.engine()) == 1u);
    CHECK(Bk::param_at(rig.engine(), 0).node_id == demoted_node);
    CHECK(Bk::param_at(rig.engine(), 0).param_id == 11u);

    SECTION("and it is served once the demotion clears, so demotion is priority not exclusion") {
        Bk::backplane(rig.engine(), demoted_bp).demoted = false;
        rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 20u);
        CHECK(Bk::param_queued(rig.engine()) == 0u);
    }

    SECTION("a ring whose every item is demoted still serves its head") {
        // One full rotation finds no servable item and leaves the ring as it was, rather than
        // refusing to serve anyone — the bound that makes the rotation terminate at all.
        REQUIRE(rig.engine().set_param(demoted_node, 33, 0, 3) == CoreStatus::Ok);
        REQUIRE(Bk::param_queued(rig.engine()) == 2u);
        rig.run_until([&] { return Bk::param_queued(rig.engine()) < 2u; }, 20u);
        CHECK(Bk::param_queued(rig.engine()) == 1u);
        CHECK(Bk::param_at(rig.engine(), 0).param_id == 33u); // the head went first, in FIFO
    }
}

TEST_CASE("FR-028: a demoted node's own event item is deprioritised the same way "
          "[scheduler][us2]") {
    // target_demoted() reads the NODE's flag as well as its backplane's. Set here from the seam
    // rather than earned through a measured overrun, so this case is about the ROTATION alone;
    // the case below that demotes a node for its own measured cost is where production's own
    // path into this flag is asserted.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t slow = ids[0], quick = ids[1];
    Bk::node(rig.engine(), slow).demoted = true;

    REQUIRE(Bk::push_event(rig.engine(), slow));
    REQUIRE(Bk::push_event(rig.engine(), quick));
    REQUIRE(Bk::event_at(rig.engine(), 0).node_id == slow);

    rig.run_until([&] { return Bk::event_queued(rig.engine()) < 2u; }, 20u);
    REQUIRE(Bk::event_queued(rig.engine()) == 1u);
    CHECK(Bk::event_at(rig.engine(), 0).node_id == slow);
}

TEST_CASE("FR-005/FR-027: an item whose own measured cost will not fit is refused, and the "
          "estimate is the target's own [scheduler][us2]") {
    // admit_demand() is consulted with cost_estimate(this target's last_measured_duration_us),
    // which is what makes the budget a MEASURED bound (FR-027) rather than a per-item constant.
    // The first-item exception is spent deliberately, so the second item faces the real test:
    // with a target whose measured cost exceeds the whole period, it cannot be admitted.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t cheap = ids[0], ruinous = ids[1];
    Bk::node(rig.engine(), ruinous).last_measured_duration_us = omgp::TRUNK_T_poll_us * 4u;

    REQUIRE(rig.engine().set_param(cheap, 1, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(ruinous, 2, 0, 2) == CoreStatus::Ok);

    // It IS eventually issued — admit_demand()'s first-item exception exists precisely so a
    // target nothing can afford does not livelock the rig (run_superframe()'s header note). The
    // property the estimate buys is narrower and is the one asserted: such an item is never
    // admitted as the SECOND demand item of a superframe, so it cannot be issued alongside
    // another. With the estimate replaced by a small constant it would be.
    const uint32_t first = rig.transcript().last_superframe() + 1u;
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 30u);
    const uint32_t last = rig.transcript().last_superframe();

    bool saw_ruinous = false;
    for (uint32_t sf = first; sf <= last; ++sf) {
        size_t demand_before_ruinous = 0;
        for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
            if (!is_param_op(e.opcode)) {
                continue;
            }
            if (e.node_id == ruinous) {
                saw_ruinous = true;
                INFO("superframe " << sf);
                CHECK(demand_before_ruinous == 0u); // it was this superframe's FIRST demand item
            }
            ++demand_before_ruinous;
        }
    }
    CHECK(saw_ruinous); // so the check above was reached
}

TEST_CASE("FR-004/FR-005: one superframe admits ONE demand item beyond the first-item exception "
          "[scheduler][us2]") {
    // The budget's whole purpose, asserted against the rig's real costs: three mandatory polls
    // leave less than one more transaction's worth of the period, so a superframe issues the one
    // item its exception admits and no more. A drain that ignored the budget, or an estimate
    // replaced by a small constant, would empty the ring in a superframe or two instead.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    for (size_t i = 0; i < 8u; ++i) {
        REQUIRE(Bk::push_event(rig.engine(), ids[i]));
    }
    const uint32_t first = rig.transcript().last_superframe() + 1u;
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 40u);
    const uint32_t last = rig.transcript().last_superframe();

    // Eight items do NOT go out in one or two superframes: three mandatory polls leave well
    // under eight transactions' worth of the period, so the budget spreads them. The bound is
    // deliberately loose — what it discriminates is a drain that ignored the budget, or an
    // estimate replaced by a small constant, either of which empties the ring at once.
    INFO("first " << first << " last " << last);
    CHECK(last - first + 1u >= 4u);

    SECTION("and no superframe's accounted demand traffic exceeded the period") {
        const omgp::core::SuperframeBudget& b = Bk::budget(rig.engine());
        CHECK(b.remaining_us <= b.period_us);
    }
}

TEST_CASE("protocol-l3 §3.1: a queued Set is issued as SET_PARAM and a queued Get as GET_PARAM "
          "[scheduler][us2]") {
    // The ParamOpItem's kind selects the opcode and the transaction kind. Asserted on the
    // transcript, which records what the trunk was actually asked to carry.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t node = ids[0];
    const size_t sets_before = rig.transcript().count(omgp::OP_SET_PARAM);
    const size_t gets_before = rig.transcript().count(omgp::OP_GET_PARAM);

    // ONE kind per section. Queuing both at once cannot discriminate: a drain that swapped
    // the two opcodes would still leave one of each in the transcript.
    SECTION("a Set alone produces a SET_PARAM and no GET_PARAM") {
        REQUIRE(rig.engine().set_param(node, 5, 0, 7) == CoreStatus::Ok);
        rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 30u);
        CHECK(rig.transcript().count(omgp::OP_SET_PARAM) == sets_before + 1u);
        CHECK(rig.transcript().count(omgp::OP_GET_PARAM) == gets_before);
    }

    SECTION("a Get alone produces a GET_PARAM and no SET_PARAM") {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, 6, 0, id) == CoreStatus::Ok);
        rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 30u);
        CHECK(rig.transcript().count(omgp::OP_GET_PARAM) == gets_before + 1u);
        CHECK(rig.transcript().count(omgp::OP_SET_PARAM) == sets_before);
    }
}

TEST_CASE("FR-010: a parameter operation whose node leaves Discovered is dropped, never "
          "addressed [scheduler][us2]") {
    // The drop path in the parameter drain: a slot that empties under a queued operation takes
    // the operation with it, rather than the engine addressing a node id that no longer names
    // what queued it.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t node = ids[0];
    REQUIRE(rig.engine().set_param(node, 9, 0, 1) == CoreStatus::Ok);
    REQUIRE(Bk::param_queued(rig.engine()) == 1u);

    const size_t sets_before = rig.transcript().count(omgp::OP_SET_PARAM);
    Bk::node(rig.engine(), node).discovery = DiscoveryState::Undiscovered;
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 20u);

    CHECK(Bk::param_queued(rig.engine()) == 0u);
    CHECK(rig.transcript().count(omgp::OP_SET_PARAM) == sets_before); // dropped, not issued
}

TEST_CASE("FR-028: the overrun count is WINDOWED — an alternating overrun demotes "
          "[scheduler][us2]") {
    // What "consistently exceed their fair share" means, as ruled 2026-12-22
    // (docs/OPEN-QUESTIONS.md, "Maintainer rulings on the f3-core backlog", item 14): "demotion on
    // a windowed count (N overruns within the last M superframes)". This case asserted the
    // opposite until then — that a backplane alternating expensive and honest answers is never
    // demoted, however long it runs — and that same item authorises rewriting it.
    //
    // Two superframes on, two off is ONE status poll of each kind in turn (trunk §6 issues a
    // GET_STATUS on alternate superframes), so no two overrunning polls are ever adjacent: the
    // sparsest pattern the window still catches, three in any five.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    REQUIRE(Bk::backplane(rig.engine(), bp).demoted == false);

    const uint32_t from = rig.transcript().last_superframe();
    uint32_t demoted_at = 0;
    unsigned max_consecutive = 0;
    const auto run_two_superframes = [&] {
        const uint32_t target = rig.transcript().last_superframe() + 2u;
        rig.run_until(
            [&] {
                const auto& b = Bk::backplane(rig.engine(), bp);
                if (b.demoted && demoted_at == 0u) {
                    demoted_at = rig.transcript().last_superframe();
                }
                if (b.consecutive_overrun_superframes > max_consecutive) {
                    max_consecutive = b.consecutive_overrun_superframes;
                }
                return rig.transcript().last_superframe() >= target;
            },
            4u);
    };
    for (int cycle = 0; cycle < 6; ++cycle) {
        rig.make_expensive(bp);
        run_two_superframes();
        rig.make_honest(bp);
        run_two_superframes();
    }

    rig.engine().drain_callbacks(256);
    INFO("cost began alternating after superframe "
         << from << ", first demoted in " << demoted_at << ", max consecutive overruns "
         << max_consecutive << ", Demoted delivered "
         << rig.recorder().count(LifecycleKind::Demoted));
    // The premise: overruns really happened and were never adjacent, so nothing but a window can
    // have demoted this backplane.
    CHECK(max_consecutive == 1u);
    REQUIRE(demoted_at != 0u);
    CHECK(demoted_at - from <= 10u); // the fifth poll of the alternation, two superframes apart
    CHECK(rig.recorder().count(LifecycleKind::Demoted) >= 1u);
}

TEST_CASE("FR-028/SC-007: a backplane that answers honestly just before each run would demote it "
          "is demoted and reported all the same [scheduler][us2]") {
    // Issue #1322: the pattern that defeats ANY fixed consecutive threshold. The backplane watches
    // its own run of overruns and spends exactly one honest answer each time it stands one short
    // of the threshold, so it is over its share on two polls in three for ever and no run ever
    // reaches the threshold. FR-028's "consistently" is a windowed count (OPEN-QUESTIONS
    // 2026-12-22, item 14), which this density satisfies on the fourth poll.
    //
    // CLAUDE.md rule 11: this demonstrates the rule for THIS pattern. A bound on density is what
    // the window is, so a sparser one still evades — the next case shows where the edge is.
    constexpr unsigned kThreshold = 3; // core/'s kDemoteAfterOverrunSuperframes, which it keeps
    constexpr size_t kWindow = 5;      // private, and kDemoteWindowCharges beside it
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    // Start on a charge boundary, with every charge in the window known to be honest.
    for (size_t k = 0; k < kWindow; ++k) {
        REQUIRE_FALSE(next_status_charge(rig, bp));
    }
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    REQUIRE(Bk::backplane(rig.engine(), bp).demoted == false);

    const uint32_t from = rig.transcript().last_superframe();
    const uint64_t share = Bk::fair_share_us(rig.engine());
    std::vector<bool> charges;
    uint64_t worst = 0;
    unsigned run = 0, max_run = 0;
    size_t over_polls = 0, over_after_demotion = 0;
    uint32_t first_demoted_at = 0;
    rig.make_expensive(bp);
    while (rig.transcript().last_superframe() - from < 120u) {
        const bool over = next_status_charge(rig, bp);
        const auto& b = Bk::backplane(rig.engine(), bp);
        charges.push_back(over);
        worst = b.last_measured_duration_us > worst ? b.last_measured_duration_us : worst;
        run = over ? run + 1u : 0u;
        max_run = run > max_run ? run : max_run;
        over_polls += over ? 1u : 0u;
        over_after_demotion += over && first_demoted_at != 0u ? 1u : 0u;

        // Poll by poll, against the test's own model: demoted exactly when this charge is over
        // share and is at least the threshold-th such in the window. It pins three things at once:
        // the window (the old consecutive rule demotes nowhere here); that the history SURVIVES a
        // clear (zeroing it there delays each re-demotion from the next overrun to the third); and
        // the clear as built, one honest answer, so a later ruling that makes the clear windowed
        // too fails here rather than passing silently.
        INFO("charge " << charges.size() << (over ? " over" : " inside") << " share, run " << run);
        CHECK(b.demoted == (over && over_in_last(charges, kWindow) >= kThreshold));
        CHECK(b.consecutive_overrun_superframes == run);
        if (b.demoted && first_demoted_at == 0u) {
            first_demoted_at = rig.transcript().last_superframe();
        }

        // The adversary's whole strategy, chosen before its next poll is issued.
        if (run == kThreshold - 1u) {
            rig.make_honest(bp);
        } else {
            rig.make_expensive(bp);
        }
        rig.engine().drain_callbacks(256); // so the §8a ring never refuses a report counted below
    }

    const size_t demotions = rig.recorder().count(LifecycleKind::Demoted);
    const size_t clears = rig.recorder().count(LifecycleKind::DemotionCleared);
    INFO("share " << share << " us, worst measured " << worst
                  << " us, superframes whose status poll measured over share: " << over_polls
                  << " of " << rig.transcript().last_superframe() - from << ", max consecutive "
                  << max_run << ", Demoted " << demotions << ", DemotionCleared " << clears
                  << ", oscillating after superframe " << from << ", first demoted in "
                  << first_demoted_at << " (0 = never)");
    // Genuinely oscillating, and genuinely expensive: the old rule would never have fired.
    CHECK(max_run < kThreshold);
    CHECK(worst > share);
    CHECK(over_polls > 10u);
    // SC-007's bounded number: the fourth poll, on alternate superframes (trunk §6).
    REQUIRE(first_demoted_at != 0u);
    CHECK(first_demoted_at - from <= 8u);
    REQUIRE(demotions >= 1u);
    const LifecycleEvent* reported = rig.recorder().first(LifecycleKind::Demoted);
    CHECK(reported->node_id == bp);
    CHECK(reported->demoted_is_backplane == true);
    // What remains under the one-sample clear: it is demoted repeatedly rather than kept demoted,
    // and it goes on overrunning. Present behaviour, asserted so a ruling that changes it is seen.
    CHECK(clears >= 1u);
    CHECK(over_after_demotion > 0u);
}

TEST_CASE("FR-028: the demotion window is bounded — two overruns in every five polls never demote "
          "[scheduler][us2]") {
    // The other side of the edge, and the honest limit of the rule: a pattern sparser than the
    // threshold in any one window is NOT demoted, by construction of a windowed count. The period
    // is the window's own length, so every window of five holds exactly two overruns while a
    // window of six or more would reach three — which is what makes this a bound on the window
    // from above, where the alternating case bounds it from below.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    for (int k = 0; k < 5; ++k) {
        REQUIRE_FALSE(next_status_charge(rig, bp));
    }
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();

    const bool pattern[5] = {true, false, true, false, false};
    size_t over_polls = 0;
    for (int cycle = 0; cycle < 8; ++cycle) {
        for (const bool expensive : pattern) {
            if (expensive) {
                rig.make_expensive(bp);
            } else {
                rig.make_honest(bp);
            }
            const bool over = next_status_charge(rig, bp);
            REQUIRE(over == expensive); // the pattern is the one the rig really produced
            over_polls += over ? 1u : 0u;
            INFO("cycle " << cycle << ", overruns so far " << over_polls);
            CHECK(Bk::backplane(rig.engine(), bp).demoted == false);
        }
    }
    CHECK(over_polls == 16u);
    rig.engine().drain_callbacks(256);
    CHECK(backplane_demotions(rig.recorder()) == 0u);
}

TEST_CASE("FR-028: a standing overrun stays demoted, and is reported once, past the end of its "
          "history and its counter [scheduler][us2]") {
    // Neither piece of charge state may un-demote a target by running out of room. The window is
    // a shift register, driven here past its own width; the counter saturates, and is STIPULATED
    // at its ceiling through the seam because reaching it honestly takes 255 polls.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    REQUIRE_FALSE(next_status_charge(rig, bp));
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();

    rig.make_expensive(bp);
    for (int k = 0; k < 3; ++k) {
        REQUIRE(next_status_charge(rig, bp));
    }
    REQUIRE(Bk::backplane(rig.engine(), bp).demoted == true);

    Bk::backplane(rig.engine(), bp).consecutive_overrun_superframes = UINT8_MAX;
    for (int k = 0; k < 10; ++k) {
        REQUIRE(next_status_charge(rig, bp));
        INFO("charge " << k + 1 << " past the demotion");
        CHECK(Bk::backplane(rig.engine(), bp).demoted == true);
        CHECK(Bk::backplane(rig.engine(), bp).consecutive_overrun_superframes == UINT8_MAX);
    }
    rig.engine().drain_callbacks(256);
    CHECK(backplane_demotions(rig.recorder()) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::DemotionCleared) == 0u);
}

TEST_CASE("FR-028: the descriptor-chunk ring is deprioritised the same way as the other two "
          "[scheduler][us2]") {
    // rotate_past_demoted() is one template used on all three rings; this is the chunk ring's
    // own case, so removing its call is not invisible. Two nodes still reading a descriptor, the
    // head one behind a demoted backplane: the other must be served first.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t demoted_node = ids.front();
    const uint8_t normal_node = ids.back();
    const uint8_t demoted_bp = Bk::node(rig.engine(), demoted_node).backplane_addr;
    REQUIRE(demoted_bp != Bk::node(rig.engine(), normal_node).backplane_addr);

    Bk::node(rig.engine(), demoted_node).discovery = DiscoveryState::ReadingDescriptor;
    Bk::node(rig.engine(), normal_node).discovery = DiscoveryState::ReadingDescriptor;
    Bk::backplane(rig.engine(), demoted_bp).demoted = true;
    REQUIRE(Bk::push_desc(rig.engine(), demoted_node, 0));
    REQUIRE(Bk::push_desc(rig.engine(), normal_node, 0));

    const size_t before = rig.transcript().count(omgp::OP_READ_DESC);
    // #1257: the demotion is HELD for the window, and checked still held after it. FR-028 clears a
    // demotion on the target's first in-share transaction (set_demoted()), so a flag set once
    // here lasted only until the demoted backplane's next status poll — this case used to be
    // served before that poll by timing alone, and the larger fixture descriptor (protocol-l3
    // §4.1's required records) moved the phase. Re-asserting it each step keeps the premise
    // ('the head node sits behind a demoted backplane') true for the whole service window.
    rig.run_until(
        [&] {
            Bk::backplane(rig.engine(), demoted_bp).demoted = true;
            return rig.transcript().count(omgp::OP_READ_DESC) > before;
        },
        20u);
    REQUIRE(Bk::backplane(rig.engine(), demoted_bp).demoted);

    // The first READ_DESC issued after the demotion went to the node that is NOT demoted.
    uint8_t first_node = 0;
    size_t seen = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode != omgp::OP_READ_DESC) {
            continue;
        }
        if (++seen == before + 1u) {
            first_node = e.node_id;
            break;
        }
    }
    CHECK(first_node == normal_node);
}

TEST_CASE("FR-025: a node that has had its turn does not block a node queued behind it in the "
          "SAME superframe [scheduler][us2]") {
    // R-07's correction, in the form that discriminates a drain making only ONE pass over the
    // ring: the head node has already been drained this superframe, so it must be moved aside
    // and the node behind it served in this same superframe — not in the next one.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t first_node = ids[0], second_node = ids[1];

    // Give the head node its turn in whatever superframe the engine is in, then queue a second
    // item for it plus one for another node — so the ring's head is a node already drained.
    REQUIRE(Bk::push_event(rig.engine(), first_node));
    rig.run_until([&] { return rig.transcript().count(omgp::OP_GET_EVENT) > 0u; }, 20u);
    const uint32_t turn = rig.transcript().last_superframe();
    REQUIRE(Bk::node(rig.engine(), first_node).event_drained_superframe == turn);

    REQUIRE(Bk::push_event(rig.engine(), first_node));
    REQUIRE(Bk::push_event(rig.engine(), second_node));
    const size_t before = rig.transcript().count(omgp::OP_GET_EVENT);

    // Drive within this same superframe only: one more GET_EVENT must appear, and it must be
    // the second node's, reached by stepping PAST the head rather than by waiting a superframe.
    rig.run_until(
        [&] {
            return rig.transcript().count(omgp::OP_GET_EVENT) > before ||
                   rig.transcript().last_superframe() > turn;
        },
        4u);
    bool served_in_turn = false;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode == omgp::OP_GET_EVENT && e.superframe == turn && e.node_id == second_node) {
            served_in_turn = true;
        }
    }
    CHECK(served_in_turn);
}

TEST_CASE("FR-028: the fair share counts every enrolled backplane, including the last address "
          "[scheduler][us2]") {
    // The share's divisor is `enrolled + 1`, enumerated over the whole backplane address range.
    // A sweep that stopped one address short would miss a backplane enrolled AT
    // ADDR_backplane_max — the one address an inclusive bound and an exclusive one disagree
    // about — and compute too large a share, demoting nothing.
    // Three enrolled and four are the counts at which fair_share_us() still returns two
    // DIFFERENT numbers (500 us, and 450 — the quotient is 400 at four, so what it returns there
    // is kMinFairShareUs), which is what keeps this oracle able to see the missed address: a
    // sweep that stopped short would read three enrolled both times and 500 twice. From five
    // enrolled on the floor binds at both counts and the comparison would go blind, which is why
    // the second count here is four and not a larger one.
    Rig rig;
    for (uint8_t i = 0; i < 3u; ++i) {
        rig.install(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 4, 0x0Fu);
    }
    rig.run_until([&] { return rig.discovered_count() == 12u; }, 200u);
    const uint64_t three = Bk::fair_share_us(rig.engine());

    rig.install(omgp::ADDR_backplane_max, 1, 0x01u);
    rig.run_until([&] { return rig.engine().backplane_enrolled(omgp::ADDR_backplane_max); }, 60u);
    const uint64_t four = Bk::fair_share_us(rig.engine());

    INFO("share with three enrolled " << three << ", with four " << four);
    CHECK(four < three);
}

TEST_CASE("FR-010: a dropped parameter operation does not cost the item behind it a superframe "
          "[scheduler][us2]") {
    // The drop path continues the pass rather than ending it, so an operation whose node has
    // left Discovered is skipped and the next one is served in the SAME superframe. A drain that
    // made only one pass would serve nothing and make the survivor wait.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t gone = ids[0], alive = ids[1];

    REQUIRE(rig.engine().set_param(gone, 1, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(alive, 2, 0, 2) == CoreStatus::Ok);
    Bk::node(rig.engine(), gone).discovery = DiscoveryState::Undiscovered;
    const size_t before = rig.transcript().count(omgp::OP_SET_PARAM);

    // One superframe's demand slot is enough for both: one dropped, one issued.
    rig.run_until([&] { return rig.transcript().count(omgp::OP_SET_PARAM) > before; }, 8u);
    const uint32_t served = rig.transcript().last_superframe();

    CHECK(Bk::param_queued(rig.engine()) == 0u); // both gone: one dropped, one issued
    bool alive_served = false;
    for (const TranscriptEntry& e : rig.transcript().entries_in(served)) {
        if (e.opcode == omgp::OP_SET_PARAM && e.node_id == alive) {
            alive_served = true;
        }
        CHECK(e.node_id != gone); // the dropped one was never addressed
    }
    CHECK(alive_served);
}

TEST_CASE("FR-005: a burst of events drains in the order it was queued, however many superframes "
          "the budget spreads it over [scheduler][us2]") {
    // FR-005's carry-over is BY IDENTITY and keeps an item's PLACE in its ring — the property
    // AS2 above asserts for the parameter ring, asserted here for the event ring, where the
    // carry-over path is taken on every superframe of any burst larger than one budget. A drain
    // that popped the head to inspect it and pushed it back on a refusal would send that item to
    // the ring's TAIL, reordering the most common path there is, and every assertion phrased as
    // a count of events or of superframes would still pass.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    std::vector<uint8_t> queued;
    for (size_t i = 0; i < 8u; ++i) {
        REQUIRE(Bk::push_event(rig.engine(), ids[i]));
        queued.push_back(ids[i]);
    }
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 60u);

    std::vector<uint8_t> served;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode == omgp::OP_GET_EVENT) {
            served.push_back(e.node_id);
        }
    }
    CHECK(served == queued);
}

TEST_CASE("FR-010: an event item whose node leaves Discovered is dropped, never addressed, and "
          "does not cost the item behind it a superframe [scheduler][us2]") {
    // The event ring's own version of the parameter ring's drop path. Two properties in one
    // case, because they are the two ways the drop can go wrong: the dead node is never
    // addressed, and the item behind it is served in the SAME superframe rather than waiting —
    // a drop that left the item in the ring would stall the ring behind it for ever.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t gone = ids[0], alive = ids[1];

    REQUIRE(Bk::push_event(rig.engine(), gone));
    REQUIRE(Bk::push_event(rig.engine(), alive));
    REQUIRE(Bk::event_at(rig.engine(), 0).node_id == gone);
    Bk::node(rig.engine(), gone).discovery = DiscoveryState::Undiscovered;
    const size_t before = rig.transcript().count(omgp::OP_GET_EVENT);

    rig.run_until([&] { return rig.transcript().count(omgp::OP_GET_EVENT) > before; }, 8u);
    const uint32_t served = rig.transcript().last_superframe();

    CHECK(Bk::event_queued(rig.engine()) == 0u); // both gone: one dropped, one issued
    bool alive_served = false;
    for (const TranscriptEntry& e : rig.transcript().entries_in(served)) {
        if (e.opcode == omgp::OP_GET_EVENT && e.node_id == alive) {
            alive_served = true;
        }
        CHECK(e.node_id != gone); // the dropped one was never addressed
    }
    CHECK(alive_served);
}

TEST_CASE("FR-028: a node whose own demand transactions consistently exceed the share is demoted "
          "in its own right [scheduler][us2]") {
    // FR-028 and tasks.md T028 both name TWO independent targets — "a node, or ... the modules
    // behind a backplane" — and this is the node's half: a node's own demand transaction is
    // charged against the same fair share its backplane's status poll is, so a node that answers
    // expensively has its own demand priority reduced and the demotion is reported with
    // demoted_is_backplane == false. The node reaches the threshold first because it is charged
    // on every superframe that serves one of its items, where a backplane's GET_STATUS is
    // issued on alternate superframes only.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t victim = ids[0];
    const uint8_t victim_bp = Bk::node(rig.engine(), victim).backplane_addr;
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    REQUIRE(Bk::node(rig.engine(), victim).demoted == false);

    rig.make_expensive(victim_bp);
    for (size_t i = 0; i < 12u; ++i) {
        REQUIRE(rig.engine().set_param(victim, static_cast<uint8_t>(i), 0, 1) == CoreStatus::Ok);
    }
    rig.run_until([&] { return Bk::node(rig.engine(), victim).demoted; }, 40u);

    const omgp::core::NodeRecord& n = Bk::node(rig.engine(), victim);
    // The cost is MEASURED and over the share, so this is FR-027's path and not a stipulation.
    INFO("victim measured " << n.last_measured_duration_us << " us, share "
                            << Bk::fair_share_us(rig.engine()) << " us");
    CHECK(n.last_measured_duration_us > Bk::fair_share_us(rig.engine()));
    CHECK(n.consecutive_overrun_superframes >= 3u);

    rig.engine().drain_callbacks(256);
    const LifecycleEvent* node_demotion = nullptr;
    for (const LifecycleEvent& e : rig.recorder().lifecycle) {
        if (e.kind == LifecycleKind::Demoted && !e.demoted_is_backplane) {
            node_demotion = &e;
            break;
        }
    }
    REQUIRE(node_demotion != nullptr);
    CHECK(node_demotion->node_id == victim);

    SECTION("FR-002 is unaffected: every enrolled backplane still gets its own status poll") {
        // The point of demoting demand traffic rather than the mandatory polls. Read over the
        // superframes the demotion took, excluding the one the run stopped inside.
        const uint32_t last = rig.transcript().last_superframe();
        for (uint32_t sf = last - 3u; sf < last; ++sf) {
            size_t polls = 0;
            for (const uint8_t op : rig.transcript().opcodes_in(sf)) {
                if (is_status_poll(op)) {
                    ++polls;
                }
            }
            INFO("superframe " << sf);
            CHECK(polls == 3u);
        }
    }

    SECTION("FR-028: it clears once the node's own measured cost returns to normal") {
        rig.make_honest(victim_bp);
        rig.recorder().lifecycle.clear();
        rig.run_until([&] { return !Bk::node(rig.engine(), victim).demoted; }, 40u);
        rig.engine().drain_callbacks(256);
        const LifecycleEvent* cleared = nullptr;
        for (const LifecycleEvent& e : rig.recorder().lifecycle) {
            if (e.kind == LifecycleKind::DemotionCleared && !e.demoted_is_backplane) {
                cleared = &e;
                break;
            }
        }
        REQUIRE(cleared != nullptr);
        CHECK(cleared->node_id == victim);
    }
}

TEST_CASE("FR-028: a node's overrun counter advances once per CHARGED TRANSACTION, however far "
          "apart in time, and only another charged transaction clears it [scheduler][us2]") {
    // The node half's counter is NOT a count of consecutive superframes, which is what
    // research.md R-11 says ("more than a configured number of consecutive superframes") and
    // what the backplane half gives: a backplane answers a GET_STATUS on alternate superframes
    // (trunk §6), so its counter advances or resets on a fixed cadence. A node is charged only
    // when it COMPLETES a demand transaction, and a superframe in which it has no demand item
    // neither advances nor resets the counter — so for a node the threshold counts charged
    // transactions, whatever the gap between them. This case pins that, because it is the
    // divergence from R-11 and the thing the field's own name does not say; the recommendation
    // for an artefact-level answer is docs/OPEN-QUESTIONS.md 2026-10-08.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t victim = ids[0];
    const uint8_t victim_bp = Bk::node(rig.engine(), victim).backplane_addr;
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();
    // Discovery's own READ_DESC has already charged this node once: a 56-byte chunk costs
    // ~760 us against the 500 us share, which is the conceded consequence of charging a node's
    // demand transactions against one share (docs/OPEN-QUESTIONS.md 2026-10-08). Zero the
    // counter through the seam so this case counts only the charges it makes itself.
    Bk::node(rig.engine(), victim).consecutive_overrun_superframes = 0u;
    Bk::node(rig.engine(), victim).overrun_history = 0u; // the demotion window, the same way
    REQUIRE(Bk::node(rig.engine(), victim).demoted == false);

    rig.make_expensive(victim_bp);
    uint32_t charged_in[3] = {0, 0, 0};
    for (unsigned charge = 1; charge <= 3u; ++charge) {
        // ONE parameter operation, so exactly one of this node's demand transactions is
        // charged, and nothing of its is queued for the superframes that follow.
        REQUIRE(rig.engine().set_param(victim, 1, 0, static_cast<uint16_t>(charge)) ==
                CoreStatus::Ok);
        rig.run_until(
            [&] {
                return Bk::node(rig.engine(), victim).consecutive_overrun_superframes == charge;
            },
            20u);
        charged_in[charge - 1u] = Bk::superframe(rig.engine());
        // Superframes in which this node has NO demand item at all: the counter neither
        // advances (nothing is charged) nor resets (nothing is measured inside the share).
        rig.run_superframes(4u);
        INFO("after charge " << charge);
        CHECK(Bk::node(rig.engine(), victim).consecutive_overrun_superframes == charge);
        CHECK(Bk::node(rig.engine(), victim).demoted == (charge >= 3u));
    }
    // The three charges that demoted it are spread over far more than
    // kDemoteAfterOverrunSuperframes superframes — so the demotion rests on three charged
    // transactions, not on three consecutive superframes.
    INFO("charged in superframes " << charged_in[0] << ", " << charged_in[1] << ", "
                                   << charged_in[2]);
    CHECK(charged_in[2] - charged_in[0] > 3u);

    SECTION("with no further demand item for it, the demotion does not clear on its own") {
        // set_demoted()'s not-over branch is reached only by another CHARGED transaction, so a
        // node that goes quiet keeps `demoted` — and its reported state stays Demoted — however
        // long the rig runs honestly. Harmless in the scheduler (demotion only reduces demand
        // priority, and this node has no demand item), visible to an application reading the
        // lifecycle stream. Recorded in docs/OPEN-QUESTIONS.md 2026-10-08.
        rig.make_honest(victim_bp);
        rig.engine().drain_callbacks(256);
        rig.recorder().lifecycle.clear();
        rig.run_superframes(12u);
        rig.engine().drain_callbacks(256);
        for (const LifecycleEvent& e : rig.recorder().lifecycle) {
            CHECK(!(e.kind == LifecycleKind::DemotionCleared && !e.demoted_is_backplane));
        }
        CHECK(Bk::node(rig.engine(), victim).demoted == true);
    }

    SECTION("one charged transaction back inside the share clears it") {
        // The counterpart: the clear is driven by a charged transaction too, not by time.
        rig.make_honest(victim_bp);
        rig.engine().drain_callbacks(256);
        rig.recorder().lifecycle.clear();
        REQUIRE(rig.engine().set_param(victim, 1, 0, 7) == CoreStatus::Ok);
        rig.run_until([&] { return !Bk::node(rig.engine(), victim).demoted; }, 40u);
        CHECK(Bk::node(rig.engine(), victim).consecutive_overrun_superframes == 0u);
    }
}

TEST_CASE("AS3/FR-020: a concurrent event burst drains ahead of a parameter burst already in "
          "flight [scheduler][us2]") {
    // spec US2 AS3, scoped to what this file can be an oracle for (CLAUDE.md rule 11): SC-002's
    // own bound is measured from the module event OCCURRING, and nothing in production fills
    // event_queue_ at this head — T039 owns `event_pending` tracking and T040 owns the SC-002
    // latency assertion in both the isolated and the concurrent-load cases. What AS3 asks of the
    // SCHEDULER is assertable now and is what this case asserts: a 40-operation parameter burst
    // in flight neither delays nor reorders the concurrent event drain, which still completes
    // within one superframe per node (FR-025's K = 1) while the parameter burst is unfinished.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    for (size_t i = 0; i < 40u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0,
                                       static_cast<uint16_t>(100u + i)) == CoreStatus::Ok);
    }
    for (size_t i = 0; i < 8u; ++i) {
        REQUIRE(Bk::push_event(rig.engine(), ids[i]));
    }
    REQUIRE(Bk::param_queued(rig.engine()) == 40u);

    const uint32_t queued_in = rig.transcript().last_superframe();
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 60u);
    const uint32_t drained_by = rig.transcript().last_superframe();

    CHECK(rig.transcript().count(omgp::OP_GET_EVENT) == 8u);
    // Eight distinct nodes at K = 1 each need eight turns; the budget never makes them wait
    // longer than one superframe per node. A bound, not a formality: a drain that let the
    // parameter ring take the demand slot would need far more.
    INFO("queued in superframe " << queued_in << ", drained by " << drained_by);
    CHECK(drained_by - queued_in <= 8u);
    // The parameter burst is demonstrably still in flight, so the bound above is the event
    // ring's own and not an artefact of an otherwise idle rig.
    CHECK(Bk::param_queued(rig.engine()) > 0u);

    // FR-020 under concurrent load, AS AMENDED by the ratified floor (docs/OPEN-QUESTIONS.md
    // 2026-11-24): this walk used to assert that while any of the eight events is still queued NO
    // demand slot goes to a parameter operation. The floor deliberately gives pending non-event
    // work the FIRST slot of the superframe after one whose slot went to an event, so that a
    // steady event source cannot starve it for ever. What is kept, strictly: in every OTHER
    // superframe of the drain (the previous one issued no GET_EVENT) no parameter operation
    // precedes the superframe's first GET_EVENT. What is new: a parameter operation may precede it
    // in a floor superframe, and no more than one superframe in two can be one. Asserted as ONE
    // ordered walk over the whole drain, for the original reason: per superframe it would go
    // vacuous exactly when the drain finishes early. The 40-operation burst is the falsifier — it
    // is queued throughout and admissible throughout (asserted below, after the walk), so a drain
    // that let the parameter ring take a non-floor slot would show up as a non-zero count.
    size_t events_seen = 0;
    size_t params_in_nonfloor_before_event = 0;
    size_t floor_superframes = 0;
    uint32_t first_param_with_events_queued = 0;
    bool previous_had_event = false;
    for (uint32_t sf = queued_in; sf <= drained_by; ++sf) {
        const bool floor_superframe = previous_had_event;
        bool this_had_event = false;
        bool event_seen_here = false;
        bool param_before_event_here = false;
        for (const uint8_t op : rig.transcript().opcodes_in(sf)) {
            if (op == omgp::OP_GET_EVENT) {
                ++events_seen;
                this_had_event = true;
                event_seen_here = true;
            } else if (is_param_op(op) && events_seen < 8u && !event_seen_here) {
                param_before_event_here = true;
                if (!floor_superframe) {
                    if (params_in_nonfloor_before_event == 0u) {
                        first_param_with_events_queued = sf;
                    }
                    ++params_in_nonfloor_before_event;
                }
            }
        }
        if (floor_superframe && param_before_event_here) {
            ++floor_superframes;
        }
        previous_had_event = this_had_event;
    }
    // The window read above holds the whole drain: all eight GET_EVENTs are inside it, so
    // `events_seen < 8u` above really does mean "an event is still queued".
    REQUIRE(events_seen == 8u);
    INFO("first parameter operation ahead of an event in a non-floor superframe: superframe "
         << first_param_with_events_queued << " (" << params_in_nonfloor_before_event
         << " of them); floor superframes that served one first: " << floor_superframes);
    CHECK(params_in_nonfloor_before_event == 0u);
    // The floor is bounded: it can claim at most one superframe in two of the drain.
    CHECK(floor_superframes <= (drained_by - queued_in + 2u) / 2u);
    // And the walk is not vacuous for want of a parameter operation ABLE to take those slots:
    // the ring was admissible all along and merely yielding, which the superframes right after
    // the drain show by spending their demand slots on it. Without this, a parameter ring that
    // was stuck for some unrelated reason would satisfy the check above for the wrong reason.
    rig.run_superframes(2u);
    size_t params_after_drain = 0;
    for (uint32_t sf = drained_by + 1u; sf <= rig.transcript().last_superframe(); ++sf) {
        for (const uint8_t op : rig.transcript().opcodes_in(sf)) {
            if (is_param_op(op)) {
                ++params_after_drain;
            }
        }
    }
    CHECK(params_after_drain > 0u);
}

// --- T031: all three demand kinds pay into ONE budget, on the same terms ------------------------
//
// tasks.md T031 wires the descriptor-chunk and event-drain items through the same drain loop's
// budget accounting the parameter burst above exercises. The three cases below are what that
// wiring OWES as an oracle, and each is written to discriminate the specific way it could be
// absent (CLAUDE.md rule 11 — these are DEMONSTRATED properties, not construction arguments):
//
//   * the chunk ring's own admission and carry-over, which no case above reached: every case
//     that loads `desc_queue_` either issues its one item straight away (the FR-028 rotation
//     case) or asserts only the ORDER the three rings are served in (the R-07 case). An engine
//     that costed a chunk item at zero, or skipped `admit_demand()` for the chunk ring alone,
//     passes every one of them.
//   * the event ring's admission and carry-over against the TARGET'S OWN estimate, in the one
//     direction a refusal case can see: an item whose own cost exceeds what is left is refused
//     and keeps its place.
//   * that the meter is ONE meter: reset once per superframe plan and only ever debited inside
//     it, however many KINDS of demand traffic that superframe served.
//   * that the estimate is per-target at all rather than R-11's original fixed worst-case bound
//     — which, and this is the point of the fourth case, NO refusal case can show. See the
//     "WHAT A REFUSAL CASE CANNOT SHOW" note below.
//
// The estimate used by the two refusal cases is the target's own `last_measured_duration_us`
// (FR-027's correction to R-11's worst-case seed), set directly through the seam. A measurement of
// several periods is not reachable through MockL3Node — `set_answer_delay` is bounded by
// `TRUNK_T_resp_us` or the answer stops ARRIVING — so the cost is stipulated and those are oracles
// for the ADMISSION RULE, not for the measurement, which `SC-007/FR-027/FR-028: a backplane whose
// answers cost several times an honest poll` owns.
//
// WHAT A REFUSAL CASE CANNOT SHOW (red-team on #1076, finding 1 — CORRECTED HERE, and recorded
// because the earlier wording of this block and of the event case claimed the opposite).
// `cost_estimate(0)` — R-11's original fixed worst-case bound, which FR-027 demoted to a seed —
// is `2 * kMaxWire * byte_time_us(TRUNK_bit_rate) + T_turn_min + T_gap` = 2910 µs at the reference
// rate, which EXCEEDS `TRUNK_T_poll_us` (2000). `budget_.remaining_us` is only ever set to
// `period_us` (core_engine.cpp:211) and decremented (:1304), so it never exceeds 2000, and under
// that constant `admit_demand(estimate)` collapses to `!demand_issued_` for every reachable state.
// An expensive target stipulated at several periods is refused identically under both costings:
// 2910 and 8000 are on the SAME side of every value `remaining_us` can take, so no assertion in a
// refusal case can tell them apart. The direction that CAN is the opposite one — a cheap target's
// item admitted as a superframe's SECOND demand item, which the fixed constant forbids outright —
// and there is one such case PER RING below, because a case on one ring is not evidence about the
// other (red-team on #1076, round 3, finding 1): `FR-027/R-11: a second demand item is admitted on
// its OWN measured cost` drives the event gate (core_engine.cpp:738) and issues no descriptor item
// at all, and `FR-005/FR-027/R-11: a descriptor chunk is admitted as a superframe's SECOND demand
// item` drives the chunk gate (:375).

TEST_CASE("FR-005/FR-027/R-11: a descriptor-chunk item whose target's own cost will not fit is "
          "carried over by identity, never issued alongside another demand item "
          "[scheduler][us2]") {
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    // The event item spends the superframe's first-item exception (run_superframe()'s header
    // note) so the chunk behind it faces the real budget test — events drain first (R-07), so
    // this is the only kind that CAN spend it ahead of a chunk.
    const uint8_t cheap = ids[0], ruinous = ids[1];
    Bk::node(rig.engine(), ruinous).last_measured_duration_us = omgp::TRUNK_T_poll_us * 4u;
    Bk::node(rig.engine(), ruinous).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_event(rig.engine(), cheap));
    REQUIRE(Bk::push_desc(rig.engine(), ruinous, 0));

    // Drive to the superframe that serves the event, which is the one the chunk is refused in.
    const size_t events_before = rig.transcript().count(omgp::OP_GET_EVENT);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_GET_EVENT) > events_before; }, 8u);
    const uint32_t served = rig.transcript().last_superframe();
    // Then walk to the END of that superframe, sampling the chunk ring as its demand phase
    // reaches the item. A superframe's plan SPANS run_superframe() calls (core_engine.hpp), so
    // the moment the event goes on the wire is BEFORE the chunk has been considered at all —
    // reading the ring there says nothing about the budget, only that the phase has not got
    // there yet (this case asserted exactly that, and failed, at first writing).
    bool held_in_served = false;
    uint8_t held_node = 0;
    uint16_t held_offset = 0xFFFFu;
    for (uint32_t i = 0; i < 400u && Bk::superframe(rig.engine()) == served; ++i) {
        if (Bk::desc_held(rig.engine())) {
            held_in_served = true;
            held_node = Bk::desc_hold(rig.engine()).node_id;
            held_offset = Bk::desc_hold(rig.engine()).offset;
        }
        rig.step(byte_us());
    }
    REQUIRE(Bk::superframe(rig.engine()) != served); // the superframe really did close
    // Carried over BY IDENTITY, and the halves of that are separate assertions: the item was
    // taken out of the ring to be considered and WAITS there (never pushed back, which would send
    // it behind every item queued after it), with nothing of it lost. A count alone is satisfied
    // by a ring that dropped this item and holds another.
    CHECK(held_in_served);
    CHECK(held_node == ruinous);
    CHECK(held_offset == 0u);
    CHECK(Bk::desc_queued(rig.engine()) == 0u); // held outside the ring, so the ring itself empties
    // Not issued anyway and not truncated mid-item: no READ_DESC at all in the superframe that
    // refused it.
    for (const uint8_t op : rig.transcript().opcodes_in(served)) {
        CHECK(op != omgp::OP_READ_DESC);
    }

    SECTION("and it is reconsidered in a later superframe, as that superframe's FIRST demand "
            "item") {
        // It IS eventually issued — the first-item exception exists so a target nothing can
        // afford does not livelock the rig. The property asserted here is the narrower one the
        // budget buys for an UNAFFORDABLE item: such a chunk is never the SECOND demand item of a
        // superframe, so it can never be issued alongside another. This does NOT discriminate
        // R-11's fixed worst-case constant, which forbids a second item of any cost — see the
        // "WHAT A REFUSAL CASE CANNOT SHOW" note above.
        const size_t before = rig.transcript().count(omgp::OP_READ_DESC);
        rig.run_until([&] { return rig.transcript().count(omgp::OP_READ_DESC) > before; }, 20u);
        bool saw_ruinous = false;
        for (const TranscriptEntry& e : rig.transcript().lines) {
            if (e.opcode != omgp::OP_READ_DESC || e.node_id != ruinous) {
                continue;
            }
            saw_ruinous = true;
            size_t demand_before = 0;
            for (const TranscriptEntry& d : rig.transcript().entries_in(e.superframe)) {
                if (d.opcode == omgp::OP_READ_DESC && d.node_id == ruinous) {
                    break;
                }
                if (!is_status_poll(d.opcode) && d.opcode != omgp::OP_PING) {
                    ++demand_before;
                }
            }
            INFO("superframe " << e.superframe);
            CHECK(demand_before == 0u);
        }
        CHECK(saw_ruinous); // so the check above was reached
    }
}

TEST_CASE("FR-005/FR-027: an event-drain item whose target's own cost will not fit is refused for "
          "that superframe and left at the HEAD of its ring [scheduler][us2]") {
    // The event ring's half of the case above: the expensive item is refused while the cheap one
    // in front of it goes out, is not dropped, and is not rotated behind items queued after it.
    // It does NOT establish that the cost consulted is per-target rather than R-11's fixed
    // worst-case constant — 2910 µs and the 8000 µs stipulated below are on the same side of
    // every value `remaining_us` can take, so both costings refuse this item identically. That
    // separation needs the opposite direction and is asserted by `FR-027/R-11: a second demand
    // item is admitted on its OWN measured cost` below ("WHAT A REFUSAL CASE CANNOT SHOW").
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t cheap = ids[0], ruinous = ids[1];
    Bk::node(rig.engine(), ruinous).last_measured_duration_us = omgp::TRUNK_T_poll_us * 4u;
    REQUIRE(Bk::push_event(rig.engine(), cheap));
    REQUIRE(Bk::push_event(rig.engine(), ruinous));
    REQUIRE(Bk::event_at(rig.engine(), 0).node_id == cheap);

    const size_t before = rig.transcript().count(omgp::OP_GET_EVENT);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_GET_EVENT) > before; }, 8u);
    const uint32_t served = rig.transcript().last_superframe();
    // Walk to the END of that superframe before reading anything, for the reason the chunk case
    // above records: the item is not CONSIDERED at the moment the cheap one goes on the wire, so
    // a read taken there would pass whether the budget refused it or the phase simply had not
    // reached it. The refusal is observable as the superframe ENDING with it still queued.
    for (uint32_t i = 0; i < 400u && Bk::superframe(rig.engine()) == served; ++i) {
        rig.step(byte_us());
    }
    REQUIRE(Bk::superframe(rig.engine()) != served);
    // Refused for this superframe and left AT THE HEAD of its own ring (FR-005's carry-over by
    // identity): not dropped, not rotated to the back behind items queued after it.
    CHECK(Bk::event_queued(rig.engine()) == 1u);
    CHECK(Bk::event_at(rig.engine(), 0).node_id == ruinous);
    for (const TranscriptEntry& e : rig.transcript().entries_in(served)) {
        CHECK(!(e.opcode == omgp::OP_GET_EVENT && e.node_id == ruinous));
    }

    SECTION("and every GET_EVENT it is eventually issued for is its superframe's FIRST demand "
            "item") {
        rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 20u);
        bool saw_ruinous = false;
        for (const TranscriptEntry& e : rig.transcript().lines) {
            if (e.opcode != omgp::OP_GET_EVENT || e.node_id != ruinous) {
                continue;
            }
            saw_ruinous = true;
            size_t demand_before = 0;
            for (const TranscriptEntry& d : rig.transcript().entries_in(e.superframe)) {
                if (d.opcode == omgp::OP_GET_EVENT && d.node_id == ruinous) {
                    break;
                }
                if (!is_status_poll(d.opcode) && d.opcode != omgp::OP_PING) {
                    ++demand_before;
                }
            }
            INFO("superframe " << e.superframe);
            CHECK(demand_before == 0u);
        }
        CHECK(saw_ruinous);
    }
}

TEST_CASE("FR-027/R-11: a second demand item is admitted on its OWN measured cost, which R-11's "
          "original fixed worst-case bound can never be [scheduler][us2]") {
    // The direction no refusal case in this file can see, and the only one that separates FR-027's
    // per-target measurement from the fixed worst-case bound it replaced (red-team on #1076,
    // finding 1). Premise, asserted and not assumed: that constant exceeds a whole period, and
    // `remaining_us` never exceeds the period (set to `period_us` at core_engine.cpp:211,
    // decremented at :1304, no other writer), so under constant costing `admit_demand()` is
    // identically `!demand_issued_` and NO superframe can carry a second demand item — whatever
    // that item costs. So a cheap item going out as a superframe's SECOND demand item is exactly
    // the observation the constant forbids and the per-target measurement permits.
    REQUIRE(worst_case_seed_us() > omgp::TRUNK_T_poll_us); // else this case discriminates nothing

    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t first_node = ids[0], second_node = ids[1];
    // Both answered through bring-up, so each carries its OWN honest measurement — not a number
    // stipulated through the seam — and each is well inside a period. Two items for two distinct
    // nodes, so FR-025's K=1 is not what is being tested around.
    const uint64_t second_cost = Bk::node(rig.engine(), second_node).last_measured_duration_us;
    REQUIRE(Bk::node(rig.engine(), first_node).last_measured_duration_us > 0u);
    REQUIRE(second_cost > 0u);
    CHECK(second_cost < omgp::TRUNK_T_poll_us);
    CHECK(second_cost < worst_case_seed_us()); // an honest cost IS cheaper than the seed

    REQUIRE(Bk::push_event(rig.engine(), first_node));
    REQUIRE(Bk::push_event(rig.engine(), second_node));
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 20u);

    // Some superframe carried BOTH nodes' GET_EVENT. Keyed to the two node ids and not to a count,
    // so bring-up's own traffic (which contains no GET_EVENT at all) cannot satisfy it, and a
    // second item served in the NEXT superframe cannot either.
    bool both_in_one_superframe = false;
    uint32_t shared = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode != omgp::OP_GET_EVENT || e.node_id != first_node) {
            continue;
        }
        for (const TranscriptEntry& d : rig.transcript().entries_in(e.superframe)) {
            if (d.opcode == omgp::OP_GET_EVENT && d.node_id == second_node) {
                both_in_one_superframe = true;
                shared = e.superframe;
            }
        }
    }
    INFO("second target's own measured cost " << second_cost << " us, R-11's fixed bound "
                                              << worst_case_seed_us() << " us, period "
                                              << omgp::TRUNK_T_poll_us << " us");
    INFO("shared superframe " << shared);
    CHECK(both_in_one_superframe);
    // Deliberately NOT asserted here (red-team on #1076, round 2, finding 1): that the shared
    // superframe "stayed inside its period", read as `budget_.remaining_us <= TRUNK_T_poll_us`.
    // That comparison cannot fail — `remaining_us` is written only at core_engine.cpp:211 (set to
    // `period_us`, itself TRUNK_T_poll_us) and at :1304-1307 (a clamped unsigned decrement), so it
    // is an invariant by construction, not an observation of this walk. It would also have been
    // read after run_until() returned, i.e. in whatever superframe the engine ended in rather than
    // in `shared`. Per CLAUDE.md rule 11 an assertion whose output is identical when the property
    // it names is absent is evidence of nothing, so it is gone rather than restated. The second
    // item's admissibility premise IS asserted, above, as `second_cost < TRUNK_T_poll_us`:
    // `cost_estimate()` of a measured target is that measurement (core_engine.cpp:620-625), which
    // is what `admit_demand()` compares against `remaining_us`.
}

TEST_CASE("FR-005/FR-027/R-11: a descriptor chunk is admitted as a superframe's SECOND demand item "
          "on its target's OWN measured cost [scheduler][us2]") {
    // The chunk ring's own admission direction (core_engine.cpp:375), which the case above does
    // NOT establish: that one pushes two events and issues no descriptor item at all, so it is
    // evidence about the event gate (:738) only. Both gates pass the same
    // `cost_estimate(node.last_measured_duration_us)`, which is a construction argument — a
    // control, not a guarantee (CLAUDE.md rule 11) — and a one-ring change (a zero cost, or
    // R-11's fixed bound, argued at :375 alone) leaves every other assertion in this file
    // satisfied. Raised as red-team finding 1 on #1076, round 3.
    //
    // Not the only oracle for it, and that is recorded rather than glossed: the same one-ring
    // mutant also fails `issue_demand: an item the budget cannot admit is held at the head and
    // issued once it can be` (tests/unit/test_core_discovery.cpp:3200), which asserts the
    // admission with `demand_issued_` already true against a STIPULATED `remaining_us`. What
    // this case adds is the same property through a REAL superframe, at a cost the rig measured
    // for itself, in the file whose T031 block above makes the claim.
    //
    // The observation, as in the event case: under R-11's original fixed worst-case bound
    // `admit_demand()` collapses to `!demand_issued_` for every reachable `remaining_us` (see the
    // "WHAT A REFUSAL CASE CANNOT SHOW" note above), so NO superframe can carry a second demand
    // item of any cost. A READ_DESC issued after another node's GET_EVENT in the SAME superframe
    // is therefore an admission the constant forbids and only a per-target measurement permits.
    REQUIRE(worst_case_seed_us() > omgp::TRUNK_T_poll_us); // else this case discriminates nothing

    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t event_node = ids[0], desc_node = ids[1];
    // Honest measurements the rig took for itself through bring-up — not a number stipulated
    // through the seam — so what is admitted below is admitted on a cost the engine measured.
    const uint64_t desc_cost = Bk::node(rig.engine(), desc_node).last_measured_duration_us;
    REQUIRE(Bk::node(rig.engine(), event_node).last_measured_duration_us > 0u);
    REQUIRE(desc_cost > 0u);
    CHECK(desc_cost < worst_case_seed_us()); // an honest cost IS cheaper than the seed

    // Events drain before chunks (R-07), so the event is what spends this superframe's first-item
    // exception and the chunk behind it faces the real budget test — the same arrangement the
    // carry-over case uses, with an AFFORDABLE target in place of the ruinous one.
    Bk::node(rig.engine(), desc_node).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_event(rig.engine(), event_node));
    REQUIRE(Bk::push_desc(rig.engine(), desc_node, 0));

    // Everything before this index is bring_up_rig()'s own traffic, which contains a READ_DESC for
    // every one of the 12 modules: a whole-transcript scan would find desc_node's bring-up chunk
    // beside some earlier GET_STATUS and prove nothing about this walk. The scan below is by INDEX
    // over the walk's window and keyed to both node ids, which also rules out a superframe shared
    // with bring-up's last one.
    const size_t line_begin = rig.transcript().lines.size();
    rig.run_until([&] { return Bk::event_queued(rig.engine()) == 0u; }, 20u);
    rig.run_superframes(2u); // give the chunk its superframe even if the event took the last one

    bool chunk_after_event = false;
    uint32_t shared = 0;
    bool saw_chunk = false;
    const std::vector<TranscriptEntry>& lines = rig.transcript().lines;
    for (size_t i = line_begin; i < lines.size(); ++i) {
        if (lines[i].opcode != omgp::OP_READ_DESC || lines[i].node_id != desc_node) {
            continue;
        }
        saw_chunk = true;
        // An EARLIER entry of the same superframe, so this is ordering and not mere co-occurrence:
        // the chunk was issued with the first-item exception already spent (core_engine.cpp:1149),
        // i.e. it passed `estimate <= remaining_us` on its own target's measurement.
        for (size_t j = line_begin; j < i; ++j) {
            if (lines[j].superframe == lines[i].superframe &&
                lines[j].opcode == omgp::OP_GET_EVENT && lines[j].node_id == event_node) {
                chunk_after_event = true;
                shared = lines[i].superframe;
            }
        }
    }
    INFO("descriptor target's own measured cost " << desc_cost << " us, R-11's fixed bound "
                                                  << worst_case_seed_us() << " us, period "
                                                  << omgp::TRUNK_T_poll_us << " us");
    INFO("shared superframe " << shared);
    CHECK(saw_chunk); // so the scan above was reached at all
    CHECK(chunk_after_event);
}

TEST_CASE("data-model.md §9: the budget is ONE meter across all three demand kinds — reset once "
          "per superframe and only ever debited within it [scheduler][us2]") {
    // The "one shared meter" half of T031: a second reset point, or a per-kind meter, is exactly
    // a `remaining_us` that RISES part-way through a superframe — which is what would let a long
    // descriptor read overrun a superframe that had only ever costed parameter items. Sampled at
    // every engine call across a drain that serves all three kinds, so the walk sees every
    // intermediate value the engine passes through, not just the ones at superframe boundaries.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t param_node = ids[0], event_node = ids[1], desc_node = ids[2];
    REQUIRE(rig.engine().set_param(param_node, 1, 0, 1) == CoreStatus::Ok);
    Bk::node(rig.engine(), desc_node).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_desc(rig.engine(), desc_node, 0));
    REQUIRE(Bk::push_event(rig.engine(), event_node));

    // Where the walk's own traffic starts in the transcript. Everything before this index is
    // bring_up_rig()'s — 12 modules reached Discovered, each through at least one READ_DESC — so
    // a whole-transcript count of READ_DESC reads >= 1 whether or not THIS walk ever served the
    // chunk pushed above, and would be satisfied by the drop path (core_engine.cpp:344-372 drops
    // a chunk item whose node left ReadingDescriptor or stalled, issuing nothing). The three
    // guards below are therefore taken over the walk's window AND keyed to the node whose item
    // was pushed, which is the only form that means "this walk served this kind".
    const size_t line_begin = rig.transcript().lines.size();

    uint32_t sf = Bk::superframe(rig.engine());
    uint64_t last_remaining = Bk::budget(rig.engine()).remaining_us;
    size_t samples = 0;
    for (uint32_t i = 0; i < 2000u; ++i) {
        rig.step(byte_us());
        const omgp::core::SuperframeBudget& b = Bk::budget(rig.engine());
        const uint32_t now_sf = Bk::superframe(rig.engine());
        REQUIRE(b.period_us == omgp::TRUNK_T_poll_us);
        if (now_sf == sf) {
            INFO("superframe " << sf << ": " << last_remaining << " -> " << b.remaining_us);
            CHECK(b.remaining_us <= last_remaining); // no second reset, no per-kind meter
            ++samples;
        } else {
            CHECK(b.remaining_us <= b.period_us); // the one reset, to the period and no more
            sf = now_sf;
        }
        last_remaining = b.remaining_us;
        if (Bk::event_queued(rig.engine()) == 0u && Bk::desc_queued(rig.engine()) == 0u &&
            !Bk::desc_held(rig.engine()) && Bk::param_queued(rig.engine()) == 0u) {
            break;
        }
    }
    // All three rings drained, so the walk above really did cross superframes serving each kind.
    CHECK(Bk::event_queued(rig.engine()) == 0u);
    CHECK(Bk::desc_queued(rig.engine()) == 0u);
    CHECK(Bk::param_queued(rig.engine()) == 0u);
    CHECK(samples > 0u); // and the within-superframe check was reached
    // Each kind was ISSUED inside the walk, for the node whose item was pushed — not merely
    // absent from its ring by the time the walk stopped (see line_begin above).
    bool served_event = false, served_desc = false, served_param = false;
    for (size_t i = line_begin; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i];
        served_event = served_event || (e.opcode == omgp::OP_GET_EVENT && e.node_id == event_node);
        served_desc = served_desc || (e.opcode == omgp::OP_READ_DESC && e.node_id == desc_node);
        served_param = served_param || (is_param_op(e.opcode) && e.node_id == param_node);
    }
    CHECK(served_event);
    CHECK(served_desc);
    CHECK(served_param);
}

TEST_CASE("FR-027/data-model.md §9: a descriptor chunk DEBITS the shared budget by its own "
          "measured duration, not merely gets tested against it [scheduler][us2]") {
    // The other half of criterion 1. The carry-over case above shows a chunk is TESTED against
    // `budget_.remaining_us`; nothing above showed it also PAYS into it, and the two are
    // independent — complete_request()'s debit is one kind-independent statement, so a branch
    // exempting TxKind::ReadDesc from it is a one-line change that costs a chunk nothing while
    // leaving every admission assertion in this file satisfied. A chunk that rode free is exactly
    // what T031's "one shared meter, so a long descriptor read cannot quietly overrun a superframe"
    // forbids, and the event ring's own debit is already pinned by `FR-004/FR-005: one superframe
    // admits ONE demand item beyond the first-item exception` (an eight-item event burst collapses
    // into one superframe without it).
    //
    // DISCRIMINATION, measured not assumed (CLAUDE.md rule 11): with
    // `if (kind != TxKind::ReadDesc)` wrapped round that debit, the whole unit suite and the
    // scenario suite stayed green before this case existed, and this case fails on its last two
    // assertions. The figures are in the PR body.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t target = ids[0];
    Bk::node(rig.engine(), target).discovery = DiscoveryState::ReadingDescriptor;
    // #1257: the SECOND chunk, not the first. With protocol-l3 §4.1's required records the fixture
    // descriptor runs past one R-09 chunk, so the chunk at offset 0 is now a full kDescChunkMax
    // bytes and costs more than what the superframe has left at issue — the debit then saturates
    // at zero and stops being "exactly its own cost". The tail chunk is short, as the whole
    // descriptor used to be; the precondition below makes the fit checked, not assumed.
    REQUIRE(Bk::push_desc(rig.engine(), target, kDescChunkMax));

    const size_t before = rig.transcript().count(omgp::OP_READ_DESC);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_READ_DESC) > before; }, 8u);
    REQUIRE(Bk::tx_is_read_desc(rig.engine())); // on the wire, and not yet concluded
    const uint32_t sf = Bk::superframe(rig.engine());
    const uint64_t at_issue = Bk::budget(rig.engine()).remaining_us;

    // Step to the conclusion of THAT transaction and no further. link::Master runs one at a time
    // (trunk §3) and the engine issues at most one request per call, so between the two budget
    // reads below the only thing that can touch the meter is this chunk's own debit — which is
    // what makes the delta attributable to the chunk rather than to whatever the superframe did
    // around it.
    for (uint32_t i = 0; i < 400u && Bk::tx_is_read_desc(rig.engine()); ++i) {
        rig.step(byte_us());
    }
    REQUIRE(!Bk::tx_is_read_desc(rig.engine()));
    // No superframe boundary crossed in between, so the delta is a debit and not a reset
    // (open_superframe() is the only other writer of remaining_us).
    REQUIRE(Bk::superframe(rig.engine()) == sf);

    const uint64_t after = Bk::budget(rig.engine()).remaining_us;
    const uint64_t measured = Bk::node(rig.engine(), target).last_measured_duration_us;
    CHECK(measured > 0u); // the answer really did take wire time, so a debit is owed at all
    // The budget could pay this chunk in full, so an exact debit is observable at all (a cost
    // above what was left would floor `after` at zero; that is the first-item exception's case).
    REQUIRE(measured <= at_issue);
    CHECK(after < at_issue); // it paid, rather than riding free
    // By EXACTLY its own measured cost — FR-027's correction to R-11's worst-case seed, and the
    // same quantity the admission test above spends. A debit of some other amount (a constant, or
    // another transaction's cost) fails here while passing both of the checks above.
    CHECK(at_issue - after == measured);
}
