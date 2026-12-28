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
#include "trunk6_capacity.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::CoreStatus;
using omgp::core::DiscoveryState;
using omgp::core::EventDrainItem;
using omgp::core::kUnreachableTurnSuperframes;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamOpItem;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp::link::HealthState;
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
    static uint32_t& superframe(CoreEngine& engine) {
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
    // Drops every queued chunk, as FR-010 drops one whose reader's slot emptied: a node still
    // ReadingDescriptor is then the recovery sweep's to serve (#1511).
    static void forget_chunks(CoreEngine& engine) {
        DescChunkItem dropped{};
        while (engine.desc_queue_.pop(dropped)) {
        }
        engine.desc_held_ = false;
    }
    static const DescChunkItem& desc_at(CoreEngine& engine, size_t i) {
        return engine.desc_queue_.at(i);
    }
    static const ParamOpItem& param_at(CoreEngine& engine, size_t i) {
        return engine.param_queue_.at(i);
    }
    static bool target_unreachable(const CoreEngine& engine, uint8_t node_id) {
        return engine.target_unreachable(node_id);
    }
    // #1352: superframes since held demand last had a turn; at kUnreachableTurnSuperframes, due.
    static uint8_t& turn_wait(CoreEngine& engine) {
        return engine.turn_wait_;
    }
    // T031: whether the ONE outstanding transaction (trunk §3) is a descriptor chunk. Returned as
    // a bool and not as the TxKind itself, because TxKind is a private nested enum this seam may
    // name and the test bodies below — which are not friends — may not. It brackets the moment the
    // chunk concludes, which is the only moment its own debit can be attributed to it.
    static bool tx_is_read_desc(CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::ReadDesc;
    }
    // #1127 (trunk §6 round-robin): the tracker the engine owns, read for SUSPECT/BUS_FAULT
    // state, and the rotation cursor, read to show a bus fault does not advance it.
    static omgp::link::HealthTracker& health(CoreEngine& engine) {
        return engine.health_;
    }
    static uint8_t poll_cursor(const CoreEngine& engine) {
        return engine.poll_cursor_;
    }
    // The trunk address of the one outstanding transaction (trunk §3), 0 when none is open.
    static uint8_t tx_addr(const CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::None ? 0u : engine.tx_addr_;
    }
    // trunk §7: the layer above SELECTS a rate through Master::set_bit_rate and, in the same
    // step, HealthTracker::set_bit_rate (F3 obligation 3). core/ exposes no such API in v1, so
    // this seam does both, plus the engine's own record of the rate in use (wire_rate_).
    static void select_rate(CoreEngine& engine, uint32_t bps) {
        engine.master_.set_bit_rate(bps);
        engine.health_.set_bit_rate(bps);
        engine.wire_rate_ = bps;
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
    // The simulated instant each line went out (parallel to `lines`), read from the rig's own
    // FakeClock-driven `now` — the #1127 staleness bound is a bound in TIME, not only in count.
    std::vector<uint64_t> at_us;
    const uint64_t* now = nullptr;

    static void record(void* ctx, const TranscriptEntry& e) {
        Transcript* t = static_cast<Transcript*>(ctx);
        t->lines.push_back(e);
        t->at_us.push_back(t->now != nullptr ? *t->now : 0u);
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

// `vendor` tells two descriptors apart. With `total` not 0 the blob is padded to that many bytes
// with a record type §4 does not define, which a reader skips by length (CLAUDE.md rule 7).
Descriptor make_descriptor(uint16_t vendor = 0x4321, size_t total = 0) {
    uint8_t buf[omgp::LIMIT_max_descriptor_bytes];
    omgp::l3::DescriptorWriter writer(buf, sizeof buf);
    REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{omgp::MODULE_TYPE_CODES[0]}) ==
            omgp::l3::Status::Ok);
    const char* name = "scheduler-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{vendor, 2, 3}) == omgp::l3::Status::Ok);
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    while (writer.size() < total) {
        // A record here is a two-byte head and up to 200 bytes. A single byte is never left over:
        // no record could fill it.
        const size_t left = total - writer.size();
        const size_t record = left <= 202u ? left : (left == 203u ? 201u : 202u);
        const std::vector<uint8_t> pad(record - 2u, 0xA5);
        REQUIRE(writer.add_raw(0xF0, pad.data(), static_cast<uint8_t>(pad.size())) ==
                omgp::l3::Status::Ok);
    }
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

// --- the rig ------------------------------------------------------------------------------------

class Rig {
  public:
    Rig() : node_(clock_), descriptor_(make_descriptor()) {
        transcript_.now = &now_us_;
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
        install(addr, slot_count, occupied, descriptor_);
    }
    // The same with a descriptor of the caller's, which must outlive the rig's use of it.
    void install(uint8_t addr, uint8_t slot_count, uint32_t occupied, const Descriptor& d) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0)}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(d)}));
        steps.push_back(
            L3Step::of(DescChunkStep{d.bytes.data(), static_cast<uint16_t>(d.bytes.size())}));
        steps.push_back(L3Step::of(ParamStep{true, 2048, 0}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // A one-slot backplane, occupied, whose module never gets as far as Discovered: with no
    // `identity` every IDENTIFY, and otherwise every READ_DESC, is answered ERR_UNKNOWN_TARGET
    // (trunk §8).
    void install_failing(uint8_t addr, const Descriptor* identity) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(0)}));
        if (identity != nullptr) {
            steps.push_back(L3Step::of(IdentifyStep{identify_for(*identity)}));
        }
        steps.push_back(L3Step::of(ErrorStep{omgp::ERR_UNKNOWN_TARGET}));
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

    // Nothing at this address answers any more, neither its own polls nor anything bridged to its
    // slots (trunk §7), so the REAL link::HealthTracker walks it to SUSPECT and OFFLINE.
    void go_silent(uint8_t addr) {
        scripts_[addr].assign(1, L3Step::of(SilenceStep{}));
        node_.set_script(addr, scripts_[addr].data(), scripts_[addr].size());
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

// --- #1352: demand for a target that is unreachable ---------------------------------------------

// The benchmark rig with the FIRST backplane really silent until link::HealthTracker reports it in
// `want`. `down` sit behind it and `up` behind the last one, so `down` has the lower node ids and
// nothing but the engine's own rotation can serve `up` ahead of an earlier `down` item.
struct Outage {
    uint8_t bp = omgp::ADDR_backplane_min;
    std::vector<uint8_t> down;
    std::vector<uint8_t> up;
};

Outage bring_up_outage(Rig& rig, HealthState want) {
    bring_up_rig(rig);
    Outage o;
    for (const uint8_t id : rig.discovered_ids()) {
        const uint8_t addr = Bk::node(rig.engine(), id).backplane_addr;
        if (addr == o.bp) {
            o.down.push_back(id);
        } else if (addr == omgp::ADDR_backplane_min + 2u) {
            o.up.push_back(id);
        }
    }
    REQUIRE(o.down.size() == 4u);
    REQUIRE(o.up.size() == 4u);
    rig.go_silent(o.bp);
    // trunk §7: three failures, then TRUNK_offline_after_suspect_ms — 1 s is 500 superframes.
    rig.run_until([&] { return Bk::health(rig.engine()).state(o.bp) == want; }, 1000u);
    // The cascade has marked the DISCOVERED modules behind it (R-03), and only those.
    for (const uint8_t id : o.down) {
        REQUIRE(Bk::node(rig.engine(), id).suspect_or_worse);
    }
    for (const uint8_t id : o.up) {
        REQUIRE_FALSE(Bk::node(rig.engine(), id).suspect_or_worse);
    }
    return o;
}

// Runs to the first transaction of a superframe — a status poll (trunk §6), so none of that
// superframe's demand traffic has been chosen yet — and answers which superframe that is.
uint32_t open_next_superframe(Rig& rig) {
    const uint32_t was = rig.transcript().last_superframe();
    rig.run_until([&] { return rig.transcript().last_superframe() > was; }, 3u);
    REQUIRE(is_status_poll(rig.transcript().lines.back().opcode));
    return rig.transcript().last_superframe();
}

// To the end of superframe `sf`: the next one has just opened, with its first poll outstanding.
void finish_superframe(Rig& rig, uint32_t sf) {
    rig.run_until([&] { return rig.transcript().last_superframe() > sf; }, 3u);
}

size_t issued_to(Rig& rig, uint32_t sf, uint8_t node_id) {
    size_t n = 0;
    for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
        n += e.node_id == node_id ? 1u : 0u;
    }
    return n;
}

size_t issued_to(Rig& rig, uint32_t sf, uint8_t node_id, uint8_t opcode) {
    size_t n = 0;
    for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
        n += (e.node_id == node_id && e.opcode == opcode) ? 1u : 0u;
    }
    return n;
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
    // whose demand priority is reduced is served last (rotate_past_deferred()), so a case that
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

        // Poll by poll, against the test's own model: demoted exactly while the window holds at
        // least the threshold's overruns, whichever way this charge went. It pins three things at
        // once: the window (the old consecutive rule demotes nowhere here); that an honest charge
        // does not zero the history (the window would never collect the threshold); and the clear,
        // windowed too as ruled 2026-12-26 (OPEN-QUESTIONS, "Maintainer rulings on eight open
        // design choices", item 3), so an honest answer inside a dense window clears nothing.
        INFO("charge " << charges.size() << (over ? " over" : " inside") << " share, run " << run);
        CHECK(b.demoted == (over_in_last(charges, kWindow) >= kThreshold));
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
                  << first_demoted_at << " (0 = never), still demoted at the end: "
                  << Bk::backplane(rig.engine(), bp).demoted);
    // Genuinely oscillating, and genuinely expensive: the old rule would never have fired.
    CHECK(max_run < kThreshold);
    CHECK(worst > share);
    CHECK(over_polls > 10u);
    // SC-007's bounded number: the fourth poll, on alternate superframes (trunk §6).
    REQUIRE(first_demoted_at != 0u);
    CHECK(first_demoted_at - from <= 8u);
    REQUIRE(demotions == 1u); // reported once, not once per oscillation
    const LifecycleEvent* reported = rig.recorder().first(LifecycleKind::Demoted);
    CHECK(reported->node_id == bp);
    CHECK(reported->demoted_is_backplane == true);
    // It goes on overrunning, so the demotion stands: this density never leaves fewer than the
    // threshold in the window, and nothing is reported as recovered (item 3, as above).
    CHECK(clears == 0u);
    CHECK(Bk::backplane(rig.engine(), bp).demoted == true);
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

TEST_CASE("FR-028: a target recovering from a standing overrun is held for three honest charges, "
          "and only charges count [scheduler][us2]") {
    // The accepted cost of the windowed clear (OPEN-QUESTIONS 2026-12-26, "Maintainer rulings on
    // eight open design choices", item 3): fewer than three of the last five charges must be over
    // share, so a window full of overruns needs three honest answers and not one.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    REQUIRE_FALSE(next_status_charge(rig, bp));
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();

    rig.make_expensive(bp);
    for (int k = 0; k < 5; ++k) { // the whole window, so the overrun is a standing one
        REQUIRE(next_status_charge(rig, bp));
    }
    REQUIRE(Bk::backplane(rig.engine(), bp).demoted == true);

    rig.make_honest(bp);
    const uint32_t from = rig.transcript().last_superframe();
    for (unsigned honest = 1; honest <= 3u; ++honest) {
        REQUIRE_FALSE(next_status_charge(rig, bp));
        INFO("honest charge " << honest << ", " << rig.transcript().last_superframe() - from
                              << " superframes after the overrun ended");
        CHECK(Bk::backplane(rig.engine(), bp).demoted == (honest < 3u));
        CHECK(Bk::backplane(rig.engine(), bp).consecutive_overrun_superframes == 0u);

        // Charges, not time: this backplane's next poll is a BP_SLOT_MAP (trunk §6), which is not
        // charged, so that superframe moves neither the window nor the demotion.
        const uint8_t history = Bk::backplane(rig.engine(), bp).overrun_history;
        const std::vector<TranscriptEntry>& lines = rig.transcript().lines;
        size_t i = lines.size();
        rig.run_until(
            [&] {
                while (i < lines.size() && !(is_status_poll(lines[i].opcode) &&
                                             lines[i].dst == bp && lines[i].node_id == bp)) {
                    ++i;
                }
                return i + 1u < lines.size(); // answered: the transaction after it is out
            },
            6u);
        REQUIRE(lines[i].opcode == omgp::OP_BP_SLOT_MAP);
        CHECK(Bk::backplane(rig.engine(), bp).overrun_history == history);
        CHECK(Bk::backplane(rig.engine(), bp).demoted == (honest < 3u));
    }

    rig.engine().drain_callbacks(256);
    CHECK(backplane_demotions(rig.recorder()) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::DemotionCleared) == 1u);
    const LifecycleEvent* cleared = rig.recorder().first(LifecycleKind::DemotionCleared);
    REQUIRE(cleared != nullptr);
    CHECK(cleared->node_id == bp);
    CHECK(cleared->demoted_is_backplane == true);
}

TEST_CASE("FR-028: a clear leaves the window as it was, so the next overrun can demote again "
          "[scheduler][us2]") {
    // The clear reads the history and never resets it (data-model.md §9). Seen only when the
    // charge after a clear is over share while two older overruns are still in the window: with a
    // reset that charge would be the first of three instead of the third.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t bp = omgp::ADDR_backplane_min;
    for (int k = 0; k < 5; ++k) {
        REQUIRE_FALSE(next_status_charge(rig, bp));
    }
    rig.engine().drain_callbacks(256);
    rig.recorder().lifecycle.clear();

    struct Charge {
        bool over;
        bool demoted; // after it
    };
    const Charge charges[] = {{true, false}, {true, false},  {true, true},
                              {false, true}, {false, true},  {true, true},
                              {true, true},  {false, false}, {true, true}};
    size_t n = 0;
    for (const Charge& c : charges) {
        if (c.over) {
            rig.make_expensive(bp);
        } else {
            rig.make_honest(bp);
        }
        REQUIRE(next_status_charge(rig, bp) == c.over);
        INFO("charge " << ++n);
        CHECK(Bk::backplane(rig.engine(), bp).demoted == c.demoted);
    }
    rig.engine().drain_callbacks(256);
    CHECK(backplane_demotions(rig.recorder()) == 2u);
    CHECK(rig.recorder().count(LifecycleKind::DemotionCleared) == 1u);
}

TEST_CASE("FR-028: the descriptor-chunk ring is deprioritised the same way as the other two "
          "[scheduler][us2]") {
    // rotate_past_deferred() is one template used on every ring; this is the chunk ring's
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

// --- #1352 (#1067): demand for a target that is unreachable is held and rotated past ------------
//
// Maintainer ruling 2026-12-22 (docs/OPEN-QUESTIONS.md, "Maintainer rulings on the f3-core
// backlog", item 4; research.md R-07's amendment). In every case below but the ones that say
// otherwise the outage is a REAL one: the backplane stops answering and link::HealthTracker walks
// it down, so what the engine reads is its own production state and not a flag a test wrote.

TEST_CASE("#1352/FR-004: a parameter operation and an event drain for a module behind an OFFLINE "
          "backplane are held while a reachable module's are served [scheduler][us2]") {
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint8_t down = o.down[0], up = o.up[0];

    const uint32_t sf = open_next_superframe(rig);
    // Accepted exactly as for a healthy module: held, never refused (param_target_ready()).
    REQUIRE(rig.engine().set_param(down, 11, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(up, 22, 0, 2) == CoreStatus::Ok);
    REQUIRE(Bk::push_event(rig.engine(), down));
    REQUIRE(Bk::push_event(rig.engine(), up));
    // Arrival order puts the unreachable module at the head of both rings.
    REQUIRE(Bk::param_at(rig.engine(), 0).node_id == down);
    REQUIRE(Bk::event_at(rig.engine(), 0).node_id == down);

    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, up, omgp::OP_GET_EVENT) == 1u);
    CHECK(issued_to(rig, sf, up, omgp::OP_SET_PARAM) == 1u);
    CHECK(issued_to(rig, sf, down) == 0u);
    REQUIRE(Bk::param_queued(rig.engine()) == 1u);
    CHECK(Bk::param_at(rig.engine(), 0).node_id == down);
    CHECK(Bk::param_at(rig.engine(), 0).param_id == 11u);
    REQUIRE(Bk::event_queued(rig.engine()) == 1u);
    CHECK(Bk::event_at(rig.engine(), 0).node_id == down);
}

TEST_CASE("#1352/FR-027: a superframe's demand budget is debited the reachable item's cost and "
          "nothing for the unreachable one held beside it [scheduler][us2]") {
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint8_t down = o.down[0], up = o.up[0];
    const uint64_t down_measured = Bk::node(rig.engine(), down).last_measured_duration_us;

    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(down, 11, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(up, 22, 0, 2) == CoreStatus::Ok);

    // To the instant the first parameter operation is on the wire: the budget now holds what the
    // polls left, and that operation has not been charged yet.
    rig.run_until([&] { return is_param_op(rig.transcript().lines.back().opcode); }, 2u);
    REQUIRE(rig.transcript().last_superframe() == sf);
    REQUIRE(rig.transcript().lines.back().node_id == up);
    const uint64_t before = Bk::budget(rig.engine()).remaining_us;
    const size_t line = rig.transcript().lines.size();

    // To the next transaction of the SAME superframe: the enrolment probe (trunk §6 part 3), so
    // the demand phase closed having spent exactly one item. The held module's last measurement is
    // a healthy one and still fitted, so it was the hold and not the budget that closed it.
    rig.run_until([&] { return rig.transcript().lines.size() > line; }, 2u);
    REQUIRE(rig.transcript().last_superframe() == sf);
    CHECK(rig.transcript().lines.back().opcode == omgp::OP_PING);
    const uint64_t after = Bk::budget(rig.engine()).remaining_us;
    CHECK(down_measured <= after);
    CHECK(before - after == Bk::node(rig.engine(), up).last_measured_duration_us);

    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, down) == 0u);
    // Never on the wire, so never timed and never charged: trunk §7's retry window was not entered.
    CHECK(Bk::node(rig.engine(), down).last_measured_duration_us == down_measured);
    CHECK(Bk::node(rig.engine(), down).event_more_run == 0u);
    CHECK(Bk::node(rig.engine(), down).overrun_charged_superframe != sf);
}

TEST_CASE("#1352/R-03: a descriptor chunk for a node still in ReadingDescriptor behind a SUSPECT "
          "or OFFLINE backplane is held too, though the node carries no flag of its own "
          "[scheduler][us2]") {
    // The backplane arm of target_unreachable(): degrade_nodes_behind() marks Discovered modules
    // only, so for a node whose descriptor is still being read the tracker is the only signal. The
    // state is written through the seam because the fixture's modules are already discovered; what
    // it writes is what the cascade leaves for such a node.
    const HealthState state = GENERATE(HealthState::SUSPECT, HealthState::OFFLINE);
    Rig rig;
    const Outage o = bring_up_outage(rig, state);
    const uint8_t down = o.down[0], up = o.up[0];
    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(Bk::health(rig.engine()).state(o.bp) == state);
    Bk::node(rig.engine(), down).discovery = DiscoveryState::ReadingDescriptor;
    Bk::node(rig.engine(), down).suspect_or_worse = false;
    Bk::node(rig.engine(), up).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_desc(rig.engine(), down, 0));
    REQUIRE(Bk::push_desc(rig.engine(), up, 0));

    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, up, omgp::OP_READ_DESC) >= 1u);
    CHECK(issued_to(rig, sf, down) == 0u);
    // Still in the ring, and still being read. The recovery sweep behind the chunk ring serves a
    // node in ReadingDescriptor that has NOTHING queued; it must not take this one, whose chunk is
    // only held — it would address the very target the hold is keeping off the trunk.
    CHECK_FALSE(Bk::desc_held(rig.engine()));
    REQUIRE(Bk::desc_queued(rig.engine()) >= 1u);
    CHECK(Bk::desc_at(rig.engine(), 0).node_id == down);
    CHECK(rig.engine().discovery_state(down) == DiscoveryState::ReadingDescriptor);
}

TEST_CASE("#1352/FR-005: a descriptor chunk the budget carried over gives up its place if its "
          "target is unreachable by the time its turn comes [scheduler][us2]") {
    // The chunk ring alone holds a refused item OUTSIDE the ring (desc_hold_), so rotating the
    // ring is not enough: a carried-over head whose module died in between has to be passed too.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t dying = ids.front(), up = ids.back(), other = ids[1];
    Bk::node(rig.engine(), dying).discovery = DiscoveryState::ReadingDescriptor;
    Bk::node(rig.engine(), up).discovery = DiscoveryState::ReadingDescriptor;
    // Unaffordable as anything but a superframe's first demand item, and an event goes first.
    Bk::node(rig.engine(), dying).last_measured_duration_us = omgp::TRUNK_T_poll_us * 4u;
    REQUIRE(Bk::push_desc(rig.engine(), dying, 0));
    REQUIRE(Bk::push_event(rig.engine(), other));
    rig.run_until([&] { return Bk::desc_held(rig.engine()); }, 10u);
    REQUIRE(Bk::desc_hold(rig.engine()).node_id == dying);

    Bk::node(rig.engine(), dying).suspect_or_worse = true;
    REQUIRE(Bk::push_desc(rig.engine(), up, 0));
    const size_t reads = rig.transcript().count(omgp::OP_READ_DESC);
    rig.run_until([&] { return rig.transcript().count(omgp::OP_READ_DESC) > reads; }, 10u);
    CHECK(rig.transcript().lines.back().node_id == up);
    // Rotated past, not dropped: it is back in the ring, at the head of what is left.
    CHECK_FALSE(Bk::desc_held(rig.engine()));
    REQUIRE(Bk::desc_queued(rig.engine()) == 1u);
    CHECK(Bk::desc_at(rig.engine(), 0).node_id == dying);

    SECTION("and with nothing else in the ring it is served, so the carry-over is not lost") {
        rig.run_until(
            [&] {
                const TranscriptEntry& e = rig.transcript().lines.back();
                return e.opcode == omgp::OP_READ_DESC && e.node_id == dying;
            },
            20u);
        CHECK(Bk::desc_queued(rig.engine()) == 0u);
    }
}

TEST_CASE("#1352: rotating past an unreachable target reorders neither the reachable items nor "
          "one module's own held ones [scheduler][us2]") {
    // CLAUDE.md rule 2 makes a SET absolute, so two queued writes to one parameter mean "the
    // second one": served in the other order they leave the module at the value the application
    // has already replaced. So the held items must keep their order even with a reachable item
    // BETWEEN them, which a rotation that sends only the leading ones to the back does not do. No
    // reachable item follows the last held one, deliberately: one that did would carry such a
    // rotation all the way round and put the ring back in order by accident.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down[0], 1, 0, 100) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.up[0], 2, 0, 0) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.up[1], 4, 0, 0) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.up[2], 5, 0, 0) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down[0], 1, 0, 200) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down[1], 3, 0, 300) == CoreStatus::Ok);

    const size_t from = rig.transcript().lines.size();
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 3u; }, 20u);
    std::vector<uint8_t> served;
    for (size_t i = from; i < rig.transcript().lines.size(); ++i) {
        if (is_param_op(rig.transcript().lines[i].opcode)) {
            served.push_back(rig.transcript().lines[i].node_id);
        }
    }
    CHECK(served == std::vector<uint8_t>{o.up[0], o.up[1], o.up[2]});
    REQUIRE(Bk::param_queued(rig.engine()) == 3u);
    CHECK(Bk::param_at(rig.engine(), 0).value == 100u);
    CHECK(Bk::param_at(rig.engine(), 1).value == 200u);
    CHECK(Bk::param_at(rig.engine(), 2).value == 300u);
}

TEST_CASE("#1352: a ring whose every target is unreachable serves its ORIGINAL head, once per "
          "superframe and no more [scheduler][us2]") {
    // FR-028's all-demoted fallback, applied to an unreachable ring: rotation is priority, not
    // exclusion, and for a module unreachable on its own account this item is the only traffic
    // that can prove it live again (note_module_outcome()).
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down[1], 1, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down[0], 2, 0, 2) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down[2], 3, 0, 3) == CoreStatus::Ok);

    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, o.down[1], omgp::OP_SET_PARAM) == 1u);
    CHECK(issued_to(rig, sf, o.down[0]) == 0u);
    CHECK(issued_to(rig, sf, o.down[2]) == 0u);
    REQUIRE(Bk::param_queued(rig.engine()) == 2u);
    CHECK(Bk::param_at(rig.engine(), 0).param_id == 2u);
    CHECK(Bk::param_at(rig.engine(), 1).param_id == 3u);

    // Never dropped: with nothing reachable queued, each has its turn.
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 10u);
    CHECK(rig.transcript().count(omgp::OP_SET_PARAM) == 3u);
}

TEST_CASE("#1352: the unreachable fallback is one item per superframe across the rings, however "
          "affordable the next one looks [scheduler][us2]") {
    // Two modules unreachable on their OWN account behind a healthy backplane, so each fallback is
    // cheap and only the first-demand-item rule can keep the second one back.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t a = ids[0], b = ids[1];
    Bk::node(rig.engine(), a).suspect_or_worse = true;
    Bk::node(rig.engine(), b).suspect_or_worse = true;
    const uint32_t sf = open_next_superframe(rig);
    Bk::budget(rig.engine()).remaining_us = omgp::TRUNK_T_poll_us * 4u; // affordability is no bar
    REQUIRE(Bk::push_event(rig.engine(), a));
    REQUIRE(rig.engine().set_param(b, 2, 0, 2) == CoreStatus::Ok);
    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, a, omgp::OP_GET_EVENT) == 1u);
    CHECK(issued_to(rig, sf, b) == 0u);
    CHECK(Bk::param_queued(rig.engine()) == 1u);
}

TEST_CASE("#1352/FR-004: a ring whose every target is unreachable does not take the demand slot a "
          "LATER ring's reachable item wants [scheduler][us2]") {
    // Red team PR #1527 round 2, finding 1. The fallback is bounded at one item per SUPERFRAME,
    // so the question it answers is not "is anything in THIS ring reachable" but "could this
    // superframe serve anything reachable at all" — and R-07's ring order is fixed, so a per-ring
    // answer hands the slot to whichever all-unreachable ring is consulted first and leaves a
    // reachable module's work in a later ring unserved. The FR-004 case above puts an item for
    // both modules in BOTH rings and so never reaches the fallback; these put one per ring.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint8_t down = o.down[0], up = o.up[0];

    SECTION("the event ring, ahead of the parameter ring") {
        const uint32_t sf = open_next_superframe(rig);
        REQUIRE(Bk::push_event(rig.engine(), down));
        REQUIRE(rig.engine().set_param(up, 22, 0, 2) == CoreStatus::Ok);
        REQUIRE(Bk::event_at(rig.engine(), 0).node_id == down);
        REQUIRE(Bk::param_at(rig.engine(), 0).node_id == up);

        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, up, omgp::OP_SET_PARAM) == 1u);
        CHECK(issued_to(rig, sf, down) == 0u);
        // Deferred, not dropped: still in the ring, still owed.
        CHECK(Bk::event_queued(rig.engine()) == 1u);
    }

    SECTION("the channel ring, ahead of all three") {
        const uint32_t sf = open_next_superframe(rig);
        REQUIRE(rig.engine().select_channel(down, 1) == CoreStatus::Ok);
        REQUIRE(rig.engine().set_param(up, 22, 0, 2) == CoreStatus::Ok);

        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, up, omgp::OP_SET_PARAM) == 1u);
        CHECK(issued_to(rig, sf, down) == 0u);
    }

    SECTION("and not once in an outage that lasts, with fresh reachable work each superframe") {
        // Not a one-off: the ring order does not change, so a per-ring fallback takes the slot in
        // EVERY superframe of the outage and the reachable module is never served at all.
        size_t served_down = 0, served_up = 0;
        for (uint8_t k = 0; k < 8u; ++k) {
            const uint32_t sf = open_next_superframe(rig);
            (void)Bk::push_event(rig.engine(), down);
            REQUIRE(rig.engine().set_param(up, static_cast<uint8_t>(30u + k), 0, 2) ==
                    CoreStatus::Ok);
            finish_superframe(rig, sf);
            served_down += issued_to(rig, sf, down);
            served_up += issued_to(rig, sf, up, omgp::OP_SET_PARAM);
        }
        CHECK(served_down == 0u);
        CHECK(served_up == 8u);
    }

    SECTION("and the held item IS served once no ring has reachable work left") {
        // The fallback is deferred by this, never removed: a module unreachable on its own account
        // still needs a module-addressed answer to recover (note_module_outcome()), and the one
        // superframe's slot is still spent on it as soon as nothing reachable wants it.
        const uint32_t sf = open_next_superframe(rig);
        REQUIRE(Bk::push_event(rig.engine(), down));
        REQUIRE(rig.engine().set_param(up, 22, 0, 2) == CoreStatus::Ok);
        finish_superframe(rig, sf);
        REQUIRE(issued_to(rig, sf, down) == 0u);

        rig.run_until(
            [&] {
                const TranscriptEntry& e = rig.transcript().lines.back();
                return e.opcode == omgp::OP_GET_EVENT && e.node_id == down;
            },
            6u);
        CHECK(Bk::event_queued(rig.engine()) == 0u);

        // And the hold applies again AFTERWARDS: a fallback spent in one superframe must not
        // leave the hold released for the next, which is what a pass flag not restored would do.
        const uint32_t later = open_next_superframe(rig);
        REQUIRE(Bk::push_event(rig.engine(), down));
        REQUIRE(rig.engine().set_param(up, 23, 0, 3) == CoreStatus::Ok);
        finish_superframe(rig, later);
        CHECK(issued_to(rig, later, up, omgp::OP_SET_PARAM) == 1u);
        CHECK(issued_to(rig, later, down) == 0u);
    }
}

TEST_CASE("#1352/FR-026/FR-010: an item the drain steps over or drops does not let an unreachable "
          "one behind it onto the wire ahead of a reachable one [scheduler][us2]") {
    // Neither head is itself unreachable, so a rotation done only once, before the drain loop,
    // stops at it — and the loop then steps past it onto the unreachable item.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint32_t sf = open_next_superframe(rig);

    SECTION("an event ring headed by a node FR-026 has faulted") {
        Bk::node(rig.engine(), o.up[0]).event_faulted = true;
        Bk::node(rig.engine(), o.up[0]).event_fault_start_us = rig.now_us();
        REQUIRE(Bk::push_event(rig.engine(), o.up[0]));
        REQUIRE(Bk::push_event(rig.engine(), o.down[0]));
        REQUIRE(Bk::push_event(rig.engine(), o.up[1]));
        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, o.up[1], omgp::OP_GET_EVENT) == 1u);
        CHECK(issued_to(rig, sf, o.up[0]) == 0u);
        CHECK(issued_to(rig, sf, o.down[0]) == 0u);

        // And a faulted node, though reachable, is not SERVED — so it must not keep the
        // unreachable module from the fallback, or its hold would starve that module.
        rig.run_until(
            [&] {
                const TranscriptEntry& e = rig.transcript().lines.back();
                return e.opcode == omgp::OP_GET_EVENT && e.node_id == o.down[0];
            },
            4u);
        CHECK(Bk::node(rig.engine(), o.up[0]).event_faulted);
    }

    SECTION("a parameter ring headed by an operation whose node is gone") {
        REQUIRE(rig.engine().set_param(o.up[0], 1, 0, 1) == CoreStatus::Ok);
        REQUIRE(rig.engine().set_param(o.down[0], 2, 0, 2) == CoreStatus::Ok);
        REQUIRE(rig.engine().set_param(o.up[1], 3, 0, 3) == CoreStatus::Ok);
        Bk::node(rig.engine(), o.up[0]).discovery = DiscoveryState::DescriptorUnreadable;
        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, o.up[1], omgp::OP_SET_PARAM) == 1u);
        CHECK(issued_to(rig, sf, o.down[0]) == 0u);
        REQUIRE(Bk::param_queued(rig.engine()) == 1u);
        CHECK(Bk::param_at(rig.engine(), 0).param_id == 2u);
    }
}

TEST_CASE("#1352/FR-028: a demoted but reachable target outranks an unreachable one "
          "[scheduler][us2]") {
    // The fallback is for a ring whose EVERY target is unreachable. A demoted one is slow, not
    // gone, so it is served before trunk §7's retry window is spent on the other.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint32_t sf = open_next_superframe(rig);
    Bk::node(rig.engine(), o.up[0]).demoted = true;
    REQUIRE(rig.engine().set_param(o.down[0], 1, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.up[0], 2, 0, 2) == CoreStatus::Ok);
    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, o.up[0], omgp::OP_SET_PARAM) == 1u);
    CHECK(issued_to(rig, sf, o.down[0]) == 0u);

    // Being unreachable is not being demoted, and is not reported as it (FR-028 is about cost).
    CHECK_FALSE(Bk::node(rig.engine(), o.down[0]).demoted);
    CHECK_FALSE(Bk::backplane(rig.engine(), o.bp).demoted);
    rig.engine().drain_callbacks(256);
    CHECK(backplane_demotions(rig.recorder()) == 0u);
}

TEST_CASE("#1352/FR-002/FR-003: holding a module's demand withholds neither its backplane's status "
          "poll nor any superframe's enrolment probe [scheduler][us2]") {
    // Without those two the rig has no route back at all.
    const HealthState state = GENERATE(HealthState::SUSPECT, HealthState::OFFLINE);
    Rig rig;
    const Outage o = bring_up_outage(rig, state);
    const uint32_t from = open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down[0], 1, 0, 1) == CoreStatus::Ok);
    // Reachable items are always queued too, so the held one stays held throughout. Two of them,
    // so that issuing one never leaves the ring to the unreachable module.
    const auto top_up = [&] {
        while (Bk::param_queued(rig.engine()) < 3u) {
            REQUIRE(rig.engine().set_param(o.up[0], 2, 0, 2) == CoreStatus::Ok);
        }
    };
    top_up();
    constexpr uint32_t kSpan = 60;
    rig.run_until(
        [&] {
            top_up();
            return rig.transcript().last_superframe() > from + kSpan;
        },
        kSpan + 4u);

    size_t polls = 0, probes_of_it = 0;
    for (uint32_t sf = from; sf <= from + kSpan; ++sf) {
        size_t probes = 0;
        for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
            probes += e.opcode == omgp::OP_PING ? 1u : 0u;
            polls += (e.dst == o.bp && is_status_poll(e.opcode)) ? 1u : 0u;
            probes_of_it += (e.dst == o.bp && e.opcode == omgp::OP_PING) ? 1u : 0u;
            CHECK(e.node_id != o.down[0]);
        }
        INFO("superframe " << sf);
        CHECK(probes == 1u);
    }
    // trunk §7 polls a SUSPECT address at its reduced cadence, and trunk §6's rotation probes an
    // OFFLINE one.
    CHECK((state == HealthState::SUSPECT ? polls : probes_of_it) >= 1u);
}

// The rig for the turn a module unreachable on its OWN account is given (maintainer ruling
// 2026-12-27): `down` flagged, its bridge healthy, and `up` behind another backplane.
struct OwnAccount {
    uint8_t down;
    uint8_t up;
};

OwnAccount bring_up_own_account(Rig& rig) {
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    Bk::node(rig.engine(), ids.front()).suspect_or_worse = true;
    return OwnAccount{ids.front(), ids.back()};
}

TEST_CASE("#1352: a turn serves the unreachable module's FIRST queued write, and reorders nothing "
          "else in the ring [scheduler][us2]") {
    // CLAUDE.md rule 2: two absolute writes to one parameter mean "the second one".
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    const uint8_t other = rig.discovered_ids()[1];
    Bk::node(rig.engine(), other).suspect_or_worse = true;
    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.up, 1, 0, 10) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down, 2, 0, 100) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(other, 3, 0, 30) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(o.down, 2, 0, 200) == CoreStatus::Ok);
    // Nothing else of this superframe is affordable, so the ring is seen as the turn left it.
    Bk::budget(rig.engine()).remaining_us = 0;
    Bk::turn_wait(rig.engine()) = kUnreachableTurnSuperframes;
    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, o.down, omgp::OP_SET_PARAM) == 1u);
    CHECK(issued_to(rig, sf, o.up) == 0u);
    CHECK(issued_to(rig, sf, other) == 0u);
    REQUIRE(Bk::param_queued(rig.engine()) == 3u);
    CHECK(Bk::param_at(rig.engine(), 0).value == 10u);
    CHECK(Bk::param_at(rig.engine(), 1).value == 30u);
    CHECK(Bk::param_at(rig.engine(), 2).value == 200u);
}

TEST_CASE("#1352/FR-005: a turn the superframe has no room for stays due and is taken in the next "
          "one [scheduler][us2]") {
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    // The dearest item there is, admitted only as a superframe's first demand item; and one that
    // fits easily, which the rule must keep back all the same.
    const uint64_t cost = GENERATE(as<uint64_t>{}, omgp::TRUNK_T_poll_us * 4u, 1u);
    CAPTURE(cost);
    Bk::node(rig.engine(), o.down).last_measured_duration_us = cost;
    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down, 1, 0, 1) == CoreStatus::Ok);
    for (uint8_t i = 0; i < 6u; ++i) {
        REQUIRE(rig.engine().set_param(o.up, 2, 0, i) == CoreStatus::Ok);
    }
    // Demand traffic already issued when the turn falls due: at most one such transaction per
    // superframe, and that only as its first demand item.
    Bk::demand_issued(rig.engine()) = true;
    Bk::turn_wait(rig.engine()) = kUnreachableTurnSuperframes;
    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, o.down) == 0u);
    CHECK(Bk::turn_wait(rig.engine()) == kUnreachableTurnSuperframes);
    const uint32_t next = rig.transcript().last_superframe();
    finish_superframe(rig, next);
    CHECK(issued_to(rig, next, o.down, omgp::OP_SET_PARAM) == 1u);
    CHECK(Bk::turn_wait(rig.engine()) <= 1u); // spent; the superframe just opened may count
}

TEST_CASE("#1352/FR-005: a turn taken while a reachable module's descriptor chunk is carried over "
          "loses neither [scheduler][us2]") {
    // The chunk ring holds a refused head OUTSIDE the ring (desc_hold_), where rotating the ring
    // does not reach it.
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    const uint8_t other = rig.discovered_ids()[1];
    Bk::node(rig.engine(), o.up).discovery = DiscoveryState::ReadingDescriptor;
    Bk::node(rig.engine(), o.up).last_measured_duration_us = omgp::TRUNK_T_poll_us * 4u;
    REQUIRE(Bk::push_desc(rig.engine(), o.up, 0));
    REQUIRE(Bk::push_event(rig.engine(), other));
    rig.run_until([&] { return Bk::desc_held(rig.engine()); }, 10u);
    REQUIRE(Bk::desc_hold(rig.engine()).node_id == o.up);

    // The unreachable module's own demand is in the SAME ring, behind the carried-over chunk, and
    // so is a third module's, which was never ahead of that chunk and must not get ahead of it now.
    Bk::node(rig.engine(), other).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_desc(rig.engine(), other, 0));
    Bk::node(rig.engine(), o.down).discovery = DiscoveryState::ReadingDescriptor;
    REQUIRE(Bk::push_desc(rig.engine(), o.down, 0));
    const uint32_t sf = open_next_superframe(rig);
    Bk::turn_wait(rig.engine()) = kUnreachableTurnSuperframes;
    Bk::budget(rig.engine()).remaining_us = 0;
    finish_superframe(rig, sf);
    CHECK(issued_to(rig, sf, o.down, omgp::OP_READ_DESC) == 1u);
    CHECK(issued_to(rig, sf, o.up) == 0u);
    const uint32_t next = rig.transcript().last_superframe();
    finish_superframe(rig, next);
    CHECK(issued_to(rig, next, o.up, omgp::OP_READ_DESC) == 1u);
    CHECK(issued_to(rig, sf, other) == 0u);
    for (const TranscriptEntry& e : rig.transcript().entries_in(next)) {
        if (e.opcode == omgp::OP_READ_DESC) {
            CHECK(e.node_id == o.up); // the first of this superframe's, whatever else fitted
            break;
        }
    }
}

TEST_CASE("#1352: the kind of demand that goes first moves on once per sweep of the modules, not "
          "once per turn [scheduler][us2]") {
    // Two modules with one item of every kind. Neither has the first module id, so where a module
    // stands in the id range must not decide which of its kinds goes first either.
    Rig rig;
    bring_up_rig(rig);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    REQUIRE(ids[1] == omgp::ADDR_module_min + 1u);
    const uint8_t pair[2] = {ids[1], ids[2]};
    uint32_t sf = open_next_superframe(rig);
    for (const uint8_t id : pair) {
        REQUIRE(rig.engine().set_param(id, 1, 0, 1) == CoreStatus::Ok);
        REQUIRE(Bk::push_event(rig.engine(), id));
        REQUIRE(rig.engine().select_channel(id, 1) == CoreStatus::Ok);
    }
    const uint8_t kinds[3] = {omgp::OP_SELECT_CHANNEL, omgp::OP_GET_EVENT, omgp::OP_SET_PARAM};
    for (unsigned turn = 0; turn < 6u; ++turn) {
        CAPTURE(turn);
        // Standing, as modules that never answer would leave it; and room for the turn alone.
        Bk::node(rig.engine(), pair[0]).suspect_or_worse = true;
        Bk::node(rig.engine(), pair[1]).suspect_or_worse = true;
        Bk::turn_wait(rig.engine()) = kUnreachableTurnSuperframes;
        Bk::budget(rig.engine()).remaining_us = 0;
        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, pair[turn % 2u], kinds[turn / 2u]) == 1u);
        CHECK(issued_to(rig, sf, pair[(turn + 1u) % 2u]) == 0u);
        sf = rig.transcript().last_superframe();
    }
}

TEST_CASE("#1352: a module with the last module id is counted and has its turn "
          "[scheduler][us2]") {
    // The only one unreachable on its own account, so nothing but its own record starts the count.
    Rig rig;
    bring_up_rig(rig);
    const uint8_t up = rig.discovered_ids().back();
    const uint8_t last = omgp::ADDR_module_max;
    // R-06 assigns the first free id, so discovery would need the whole range to get here.
    Bk::node(rig.engine(), last) = Bk::node(rig.engine(), up);
    Bk::node(rig.engine(), last).suspect_or_worse = true;
    open_next_superframe(rig);
    REQUIRE(Bk::turn_wait(rig.engine()) <= 1u);
    REQUIRE(rig.engine().set_param(last, 1, 0, 1) == CoreStatus::Ok);
    const size_t from = rig.transcript().lines.size();
    rig.run_until(
        [&] {
            while (Bk::param_queued(rig.engine()) < 3u) {
                REQUIRE(rig.engine().set_param(up, 2, 0, 2) == CoreStatus::Ok);
            }
            return rig.transcript().lines.back().node_id == last;
        },
        kUnreachableTurnSuperframes + 1u);
    CHECK(rig.transcript().lines.back().opcode == omgp::OP_SET_PARAM);
    CHECK(rig.transcript().lines.size() > from);
}

TEST_CASE("#1352: a turn that steps over its module's event leaves the event ring in order "
          "[scheduler][us2]") {
    // Both events belong to modules FR-026 has faulted, so the turn passes them and serves the
    // module's write. Each is looked at once, which brings a ring of them back to its own order.
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    const uint32_t sf = open_next_superframe(rig);
    for (const uint8_t id : {o.down, o.up}) {
        Bk::node(rig.engine(), id).event_faulted = true;
        Bk::node(rig.engine(), id).event_fault_start_us = rig.now_us();
        REQUIRE(Bk::push_event(rig.engine(), id));
    }
    REQUIRE(rig.engine().set_param(o.down, 1, 0, 1) == CoreStatus::Ok);
    Bk::turn_wait(rig.engine()) = kUnreachableTurnSuperframes;
    // Seen the moment the write is out: a later pass over the ring would move the items again.
    rig.run_until([&] { return rig.transcript().lines.back().node_id == o.down; }, 1u);
    REQUIRE(rig.transcript().last_superframe() == sf);
    CHECK(rig.transcript().lines.back().opcode == omgp::OP_SET_PARAM);
    REQUIRE(Bk::event_queued(rig.engine()) == 2u);
    CHECK(Bk::event_at(rig.engine(), 0).node_id == o.down);
    CHECK(Bk::event_at(rig.engine(), 1).node_id == o.up);
}

TEST_CASE(
    "#1352/#1431: a demoted module's switch is found behind one that gave way and one that is "
    "held [scheduler][us2]") {
    // The switch ring, three deep: the first gives way to its module's older event (#1431), the
    // second is held for an outage, the third is only demoted and so is what goes out.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    const uint8_t retry = o.up[0], demoted = o.up[1];
    Bk::node(rig.engine(), demoted).demoted = true;
    const uint32_t sf = open_next_superframe(rig);
    REQUIRE(Bk::push_event(rig.engine(), retry));
    REQUIRE(rig.engine().select_channel(retry, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(o.down[0], 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().select_channel(demoted, 1) == CoreStatus::Ok);
    // As a refusal after that event was queued leaves it.
    Bk::node(rig.engine(), retry).switch_yields_to_before =
        Bk::event_at(rig.engine(), 0).order + 1u;
    const auto demand = [&] {
        const uint8_t id = rig.transcript().lines.back().node_id;
        return id >= omgp::ADDR_module_min && id <= omgp::ADDR_module_max;
    };
    rig.run_until(demand, 1u);
    REQUIRE(rig.transcript().last_superframe() == sf);
    CHECK(rig.transcript().lines.back().opcode == omgp::OP_SELECT_CHANNEL);
    CHECK(rig.transcript().lines.back().node_id == demoted);
}

TEST_CASE("#1352/FR-020: turns leave the event floor its alternation, and cost each side at most "
          "one superframe [scheduler][us2]") {
    // Endless events and endless writes on one reachable module, a turn every 10 superframes for
    // another. The floor alone gives each kind every second superframe; a turn may push one back by
    // one, never further.
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    Bk::node(rig.engine(), o.up).last_measured_duration_us = omgp::TRUNK_T_poll_us;
    std::vector<uint32_t> events, writes;
    size_t turns = 0;
    size_t seen = rig.transcript().lines.size();
    const uint32_t from = rig.transcript().last_superframe();
    const uint32_t to = from + 6u * kUnreachableTurnSuperframes;
    rig.run_until(
        [&] {
            if (Bk::event_queued(rig.engine()) == 0u) {
                REQUIRE(Bk::push_event(rig.engine(), o.up));
            }
            for (const uint8_t id : {o.up, o.down}) {
                size_t queued = 0;
                for (size_t i = 0; i < Bk::param_queued(rig.engine()); ++i) {
                    queued += Bk::param_at(rig.engine(), i).node_id == id ? 1u : 0u;
                }
                if (queued == 0u) {
                    REQUIRE(rig.engine().set_param(id, 1, 0, 1) == CoreStatus::Ok);
                }
            }
            // Standing, as a module that never answers would leave it.
            Bk::node(rig.engine(), o.down).suspect_or_worse = true;
            for (; seen < rig.transcript().lines.size(); ++seen) {
                const TranscriptEntry& e = rig.transcript().lines[seen];
                if (e.node_id == o.down) {
                    ++turns;
                } else if (e.opcode == omgp::OP_GET_EVENT) {
                    events.push_back(e.superframe);
                } else if (e.opcode == omgp::OP_SET_PARAM) {
                    writes.push_back(e.superframe);
                }
            }
            return rig.transcript().last_superframe() >= to;
        },
        6u * kUnreachableTurnSuperframes + 2u);
    CHECK(turns >= 5u);
    CHECK(turns <= 6u);
    const auto widest = [&](const std::vector<uint32_t>& at) {
        uint32_t gap = 0, last = from;
        for (const uint32_t sf : at) {
            gap = sf - last > gap ? sf - last : gap;
            last = sf;
        }
        return to - last > gap ? to - last : gap;
    };
    CHECK(widest(events) <= 3u);
    CHECK(widest(writes) <= 3u);
}

TEST_CASE(
    "#1352/FR-020: a held operation does not make the event floor idle a superframe that only "
    "events could use [scheduler][us2]") {
    // The floor defers events while non-event work is PENDING, and a held item is pending without
    // being servable, so the slot must go back to the event ring in the same superframe.
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down[0], 1, 0, 1) == CoreStatus::Ok);
    for (unsigned i = 0; i < 4u; ++i) {
        CAPTURE(i);
        const uint32_t sf = rig.transcript().last_superframe();
        REQUIRE(Bk::push_event(rig.engine(), o.up[0]));
        finish_superframe(rig, sf);
        CHECK(issued_to(rig, sf, o.up[0], omgp::OP_GET_EVENT) == 1u);
        CHECK(issued_to(rig, sf, o.down[0]) == 0u);
    }
}

TEST_CASE("#1352: the turn comes round across a wrap of the superframe counter "
          "[scheduler][us2]") {
    Rig rig;
    const OwnAccount o = bring_up_own_account(rig);
    open_next_superframe(rig);
    REQUIRE(rig.engine().set_param(o.down, 1, 0, 1) == CoreStatus::Ok);
    Bk::turn_wait(rig.engine()) = 0;
    Bk::superframe(rig.engine()) = UINT32_MAX - kUnreachableTurnSuperframes / 2u;
    const size_t from = rig.transcript().lines.size();
    uint32_t last = Bk::superframe(rig.engine());
    unsigned opened = 0;
    size_t served_at = 0; // how many superframes had opened when the held write went out
    while (opened < kUnreachableTurnSuperframes + 2u && served_at == 0u) {
        while (Bk::param_queued(rig.engine()) < 3u) {
            REQUIRE(rig.engine().set_param(o.up, 2, 0, 2) == CoreStatus::Ok);
        }
        rig.step(byte_us());
        if (Bk::superframe(rig.engine()) != last) {
            last = Bk::superframe(rig.engine());
            ++opened;
        }
        if (rig.transcript().lines.size() > from &&
            rig.transcript().lines.back().node_id == o.down) {
            served_at = opened;
        }
    }
    CHECK(served_at == kUnreachableTurnSuperframes);
    CHECK(Bk::superframe(rig.engine()) < kUnreachableTurnSuperframes); // it did wrap
}

TEST_CASE("#1352/CLAUDE.md rule 7: whether a demand target is unreachable has an answer for every "
          "node id [scheduler][us2]") {
    Rig rig;
    const Outage o = bring_up_outage(rig, HealthState::OFFLINE);
    for (unsigned id = 0; id <= 0xFFu; ++id) {
        bool expected = false;
        for (const uint8_t d : o.down) {
            expected = expected || d == id;
        }
        INFO("node id " << id);
        CHECK(Bk::target_unreachable(rig.engine(), static_cast<uint8_t>(id)) == expected);
    }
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
    // The share's divisor counts the enrolled backplanes, enumerated over the whole backplane
    // address range. A sweep that stopped one address short would miss a backplane enrolled AT
    // ADDR_backplane_max — the one address an inclusive bound and an exclusive one disagree
    // about — and compute too large a share, demoting nothing.
    //
    // CONVERTED for #1127 (trunk §6 two-regime rule, ruled 2026-12-20; spec FR-002 amended
    // 2026-12-22), premise only. The divisor is now the polls a superframe actually CARRIES —
    // min(enrolled, P) + 1 — so from P enrolled on it stops moving and the original pair (three
    // enrolled, then four) reads 500 us both times on a correct engine. The pair that still
    // separates a sweep that misses the last address is two enrolled, then three: a sweep that
    // stopped short reads two both times and returns the two-backplane share twice. The
    // assertion is unchanged in kind — the share with the last address enrolled is strictly
    // SMALLER — and it is as discriminating as before: it fails on exactly the off-by-one it
    // existed to catch.
    Rig rig;
    for (uint8_t i = 0; i < 2u; ++i) {
        rig.install(static_cast<uint8_t>(omgp::ADDR_backplane_min + i), 4, 0x0Fu);
    }
    rig.run_until([&] { return rig.discovered_count() == 8u; }, 200u);
    const uint64_t two = Bk::fair_share_us(rig.engine());

    rig.install(omgp::ADDR_backplane_max, 1, 0x01u);
    rig.run_until([&] { return rig.engine().backplane_enrolled(omgp::ADDR_backplane_max); }, 60u);
    const uint64_t three = Bk::fair_share_us(rig.engine());

    INFO("share with two enrolled " << two << ", with three " << three);
    CHECK(three < two);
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

    SECTION("three charged transactions back inside the share clear it, and not one or two") {
        // The counterpart: the clear is driven by charged transactions too, not by time, and it is
        // windowed (OPEN-QUESTIONS 2026-12-26, "Maintainer rulings on eight open design choices",
        // item 3, which names this section): fewer than three of the last five over share.
        rig.make_honest(victim_bp);
        rig.engine().drain_callbacks(256);
        rig.recorder().lifecycle.clear();
        for (unsigned honest = 1; honest <= 3u; ++honest) {
            const uint32_t last_charge = Bk::node(rig.engine(), victim).overrun_charged_superframe;
            REQUIRE(rig.engine().set_param(victim, 1, 0, static_cast<uint16_t>(6u + honest)) ==
                    CoreStatus::Ok);
            rig.run_until(
                [&] {
                    return Bk::node(rig.engine(), victim).overrun_charged_superframe != last_charge;
                },
                20u);
            rig.run_superframes(4u); // nothing queued for it: time alone changes nothing
            INFO("after honest charge " << honest);
            CHECK(Bk::node(rig.engine(), victim).demoted == (honest < 3u));
            CHECK(Bk::node(rig.engine(), victim).consecutive_overrun_superframes == 0u);
        }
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

// --- #1511: a newly occupied slot against a parameter backlog -----------------------------------

namespace {

// Two backplanes of four Discovered modules each, which the backlog is for, and a third, enrolled,
// whose one slot is empty until plug_in() fills it.
constexpr uint8_t kSpareBackplane = omgp::ADDR_backplane_min + 2u;

void bring_up_with_spare_slot(Rig& rig) {
    rig.install(omgp::ADDR_backplane_min, 4, 0x0Fu);
    rig.install(omgp::ADDR_backplane_min + 1u, 4, 0x0Fu);
    rig.install(kSpareBackplane, 1, 0x00u);
    rig.run_until(
        [&] {
            return rig.discovered_count() == 8u && rig.engine().backplane_enrolled(kSpareBackplane);
        },
        200u);
    // Every target of the backlog timed on a parameter operation, so none of them is costed at
    // R-11's worst-case seed or at the price of a descriptor chunk.
    for (const uint8_t id : rig.discovered_ids()) {
        REQUIRE(rig.engine().set_param(id, 0, 0, 0) == CoreStatus::Ok);
    }
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 40u);
    rig.run_superframes(2u);
}

// Tells the engine what a one-slot backplane's next BP_SLOT_MAP answer would.
void report_slot(Rig& rig, uint8_t addr, bool occupied) {
    const uint8_t now = occupied ? 0x01u : 0x00u;
    const uint8_t changed = 0x01u;
    const omgp::l3::BpSlotMapResp map{1, omgp::l3::Bytes{&now, 1}, omgp::l3::Bytes{&changed, 1}};
    rig.engine().reconcile_slot_map(addr, map, rig.now_us());
}

// Reports `addr`'s one slot occupied and returns the node id the engine gave it.
uint8_t occupy(Rig& rig, uint8_t addr) {
    report_slot(rig, addr, true);
    for (unsigned n = omgp::ADDR_module_min; n <= omgp::ADDR_module_max; ++n) {
        const uint8_t id = static_cast<uint8_t>(n);
        if (rig.engine().node_in_use(id) && Bk::node(rig.engine(), id).backplane_addr == addr) {
            return id;
        }
    }
    FAIL("the newly occupied slot was given no node id");
    return 0;
}

// Occupies the empty slot with a module serving `d`.
uint8_t plug_in(Rig& rig, const Descriptor& d) {
    rig.install(kSpareBackplane, 1, 0x01u, d);
    return occupy(rig, kSpareBackplane);
}

// `depth` SET_PARAMs, round the eight modules of the loaded backplanes.
void queue_backlog(Rig& rig, size_t depth) {
    const std::vector<uint8_t> ids = rig.discovered_ids();
    REQUIRE(ids.size() == 8u);
    for (size_t i = 0; i < depth; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0,
                                       static_cast<uint16_t>(i)) == CoreStatus::Ok);
    }
    REQUIRE(Bk::param_queued(rig.engine()) == depth);
}

// The superframes, after `from`, that carried a parameter operation. `from` itself counts as 0.
std::vector<uint32_t> param_superframes(Rig& rig, uint32_t from) {
    std::vector<uint32_t> out;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (is_param_op(e.opcode) && e.superframe >= from) {
            out.push_back(e.superframe - from);
        }
    }
    return out;
}

// What one plug-in against one backlog cost each side, in SUPERFRAMES. The first two are counted
// from the superframe it happened in.
struct Delays {
    uint32_t discovered; // when the module reached Discovered
    uint32_t backlog;    // when the last queued operation went out; 0 for an empty backlog
    uint32_t stall;      // the longest the backlog went from one operation to the next
};

// Which of the two had the last contested turn before the module was plugged in, and so which of
// them goes second now.
enum class Last { Parameters, Discovery };

Delays plug_in_against(size_t depth, const Descriptor& d, Last last = Last::Parameters) {
    Rig rig;
    bring_up_with_spare_slot(rig);
    if (last == Last::Discovery) {
        // A module of the model already cached comes and goes: one IDENTIFY.
        const Descriptor cached = make_descriptor();
        const uint8_t id = plug_in(rig, cached);
        rig.run_until(
            [&] { return rig.engine().discovery_state(id) == DiscoveryState::Discovered; }, 40u);
        rig.install(kSpareBackplane, 1, 0x00u);
        report_slot(rig, kSpareBackplane, false);
        REQUIRE_FALSE(rig.engine().node_in_use(id));
    }
    // Both at a superframe's first status poll, so neither has had a demand slot of it yet.
    const uint32_t from = open_next_superframe(rig);
    queue_backlog(rig, depth);
    const uint8_t id = plug_in(rig, d);
    rig.run_until([&] { return rig.engine().discovery_state(id) == DiscoveryState::Discovered; },
                  400u);
    Delays out{rig.transcript().last_superframe() - from, 0, 0};
    if (depth > 0u) {
        rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 400u);
        for (const uint32_t at : param_superframes(rig, from)) {
            out.stall = at - out.backlog > out.stall ? at - out.backlog : out.stall;
            out.backlog = at;
        }
    }
    return out;
}

} // namespace

TEST_CASE("US1 AS3/FR-004/FR-020: how long a newly occupied slot waits for its discovery while a "
          "parameter backlog is queued, and the backlog for it [scheduler][us2]") {
    // #1511. WHAT IS COUNTED: superframes, read off the transcript. The issue's first figures (195,
    // 3197 and 4000) are 10 us steps of test_core_params.cpp's run_until() and not superframes: a
    // step there is one byte time, a superframe's period is TRUNK_T_poll_us, 2000 us.
    //
    // The turns are BY CONSTRUCTION of CoreEngine::issue_non_event_demand(), and the cases after
    // this one demonstrate them. The figures here are MEASURED on this rig.
    //
    // Two descriptors: §4.1's minimum, two chunks, and LIMIT_max_descriptor_bytes, 37 chunks at the
    // chunk size the host asks for (R-09). MockL3Node always serves a whole chunk; a module that
    // answers with module_bus_chunk bytes needs 74, which nothing here measures.
    struct Row {
        size_t bytes;
        size_t depth;
        Delays want;
    };
    const size_t largest = omgp::LIMIT_max_descriptor_bytes;
    const size_t full = omgp::LIMIT_max_nodes; // the parameter ring's capacity
    // Before #1511 the module waited for the backlog: 2, 5, 21 and 65 superframes to Discovered at
    // depths 1, 8, 40 and 128 with the small descriptor, 37, 40, 56 and 100 with the large one. The
    // backlog, two operations to a superframe, was done in 0, 3, 19 and 63 with either and never
    // stalled for more than one. Now it is the backlog that waits, for the module's IDENTIFY and
    // then for its descriptor, whose chunks go ahead of the parameter ring as they always did.
    const Row rows[] = {
        {0, 0, {1, 0, 0}},           {0, 1, {1, 2, 2}},
        {0, 8, {1, 5, 2}},           {0, 40, {1, 21, 2}},
        {0, full, {1, 65, 2}},       {largest, 0, {36, 0, 0}},
        {largest, 1, {36, 37, 37}},  {largest, 8, {36, 40, 37}},
        {largest, 40, {36, 56, 37}}, {largest, full, {36, 100, 37}},
    };
    for (const Row& row : rows) {
        const Delays got = plug_in_against(row.depth, make_descriptor(0x5151, row.bytes));
        INFO("descriptor padded to " << row.bytes << " bytes, backlog of " << row.depth);
        CHECK(got.discovered == row.want.discovered);
        CHECK(got.backlog == row.want.backlog);
        CHECK(got.stall == row.want.stall);
    }
    // The bound (maintainer ruling 2026-12-26, item 8). A discovery with nothing else in progress
    // contests ONE slot with the parameter ring, its IDENTIFY's: a chunk goes ahead of that ring
    // already (R-07). Taking turns costs a contested slot at most the one superframe the
    // operations have first, whatever the depth.
    constexpr uint32_t kBacklogAddsAtMost = 1u;
    for (const size_t bytes : {size_t{0}, largest}) {
        const Descriptor d = make_descriptor(0x5151, bytes);
        const uint32_t alone = plug_in_against(0, d).discovered;
        for (const size_t depth : {size_t{1}, size_t{8}, size_t{40}, full}) {
            for (const Last last : {Last::Parameters, Last::Discovery}) {
                INFO("descriptor padded to " << bytes << " bytes, backlog of " << depth);
                INFO("discovery had the last turn: " << (last == Last::Discovery));
                CHECK(plug_in_against(depth, d, last).discovered <= alone + kBacklogAddsAtMost);
            }
        }
    }
}

namespace {

// The spare backplane and a second like it, so that two slots can want different things.
constexpr uint8_t kOtherSpareBackplane = kSpareBackplane + 1u;

// What superframe `sf`'s first demand request was for: E an event, C a channel switch, R a
// descriptor chunk, P a parameter operation, I an IDENTIFY; - with none.
char first_demand(Rig& rig, uint32_t sf) {
    for (const uint8_t op : rig.transcript().opcodes_in(sf)) {
        switch (op) {
        case omgp::OP_GET_EVENT:
            return 'E';
        case omgp::OP_SELECT_CHANNEL:
            return 'C';
        case omgp::OP_READ_DESC:
            return 'R';
        case omgp::OP_SET_PARAM:
            return 'P';
        case omgp::OP_IDENTIFY:
            return 'I';
        default:
            break; // a status poll or the probe
        }
    }
    return '-';
}

// `span` superframes with the parameter ring never empty, one letter each. `each_step` runs after
// every step, for whatever else the case holds in place.
template <typename EachStep>
std::string first_demands(Rig& rig, uint32_t span, EachStep each_step) {
    const uint8_t target = rig.discovered_ids()[0];
    const auto refill = [&] {
        while (Bk::param_queued(rig.engine()) < 4u) {
            REQUIRE(rig.engine().set_param(target, 1, 0, 1) == CoreStatus::Ok);
        }
        each_step();
    };
    refill();
    const uint32_t from = open_next_superframe(rig);
    rig.run_until(
        [&] {
            refill();
            return rig.transcript().last_superframe() >= from + span;
        },
        span + 2u);
    std::string out;
    for (uint32_t sf = from; sf < from + span; ++sf) {
        out += first_demand(rig, sf);
    }
    return out;
}

// Whether `s` is `unit` over and over, from any point in it.
bool repeats(const std::string& s, const std::string& unit) {
    std::string whole;
    while (whole.size() < s.size() + unit.size()) {
        whole += unit;
    }
    return whole.find(s) != std::string::npos;
}

// The spare rig with both spare slots enrolled, empty, on scripts whose modules never get as far as
// Discovered: `unidentified` answers every IDENTIFY with trunk §8's ERR_UNKNOWN_TARGET,
// `unreadable` identifies itself and answers every READ_DESC with it.
void bring_up_two_spare_slots(Rig& rig) {
    rig.install(kOtherSpareBackplane, 1, 0x00u);
    bring_up_with_spare_slot(rig);
    rig.run_until([&] { return rig.engine().backplane_enrolled(kOtherSpareBackplane); }, 40u);
}

uint8_t plug_in_unidentified(Rig& rig) {
    rig.install_failing(kOtherSpareBackplane, nullptr);
    return occupy(rig, kOtherSpareBackplane);
}

uint8_t plug_in_unreadable(Rig& rig, const Descriptor& d) {
    rig.install_failing(kSpareBackplane, &d);
    const uint8_t id = occupy(rig, kSpareBackplane);
    // Its read has stalled, so only the retry pass serves it from here on.
    rig.run_until([&] { return Bk::node(rig.engine(), id).desc_stalled_superframe != 0u; }, 40u);
    return id;
}

} // namespace

TEST_CASE("#1511/FR-020: discovery work and queued parameter operations take turns at a "
          "superframe's first demand slot, whichever pass has the discovery work "
          "[scheduler][us2]") {
    // Maintainer ruling 2026-12-26, item 8, and its clarification on #1511: "a discovery pass" is
    // the recovery sweep, the stalled-read retry and the IDENTIFY scan. Each is given work that
    // never ends here, against a parameter ring that never empties, so an order that preferred
    // either side would show as a run of one letter.
    Rig rig;
    const Descriptor own = make_descriptor(0x5151, omgp::LIMIT_max_descriptor_bytes);
    bring_up_two_spare_slots(rig);

    SECTION("the IDENTIFY scan") {
        plug_in_unidentified(rig);
        const std::string got = first_demands(rig, 24u, [] {});
        INFO(got);
        CHECK(repeats(got, "PI"));
    }
    SECTION("the stalled-read retry, which leaves room for an operation behind it") {
        plug_in_unreadable(rig, own);
        const std::string got = first_demands(rig, 24u, [] {});
        INFO(got);
        CHECK(repeats(got, "PR"));
    }
    SECTION("the recovery sweep") {
        const uint8_t id = plug_in(rig, own);
        rig.run_until(
            [&] { return rig.engine().discovery_state(id) == DiscoveryState::ReadingDescriptor; },
            40u);
        // Interrupted at the start of every superframe: nothing is queued for a read in progress.
        uint32_t opened = 0;
        const std::string got = first_demands(rig, 16u, [&] {
            if (rig.transcript().last_superframe() != opened) {
                opened = rig.transcript().last_superframe();
                Bk::forget_chunks(rig.engine());
            }
        });
        INFO(got);
        CHECK(rig.engine().discovery_state(id) == DiscoveryState::ReadingDescriptor);
        CHECK(repeats(got, "PR"));
    }
}

TEST_CASE("#1511/US1 AS3: with one demand item to a superframe, the turns reach every kind of work "
          "that never ends [scheduler][us2]") {
    // Each target costed at a whole period, so a superframe admits its first item and no other. A
    // turn that always came in superframes of one parity would hand every one of discovery's to the
    // same pass, for issue_discovery() alternates the retry and the IDENTIFY scan by that parity.
    Rig rig;
    const Descriptor own = make_descriptor(0x5151);
    bring_up_two_spare_slots(rig);
    std::vector<uint8_t> ids = rig.discovered_ids();
    const uint8_t loaded = ids[1];
    const auto costly = [&] {
        for (const uint8_t id : ids) {
            Bk::node(rig.engine(), id).last_measured_duration_us = omgp::TRUNK_T_poll_us;
        }
    };
    const auto costly_with_events = [&] {
        costly();
        if (Bk::event_queued(rig.engine()) == 0u) {
            REQUIRE(Bk::push_event(rig.engine(), loaded));
        }
    };

    SECTION("a module nobody can identify and one nobody can read, neither ahead of the other") {
        ids.push_back(plug_in_unidentified(rig));
        ids.push_back(plug_in_unreadable(rig, own));
        const std::string got = first_demands(rig, 32u, costly);
        INFO(got);
        CHECK(repeats(got, "PRPI"));
    }
    SECTION("with events pending too, the event floor's share is what the turns divide") {
        ids.push_back(plug_in_unidentified(rig));
        const std::string got = first_demands(rig, 32u, costly_with_events);
        INFO(got);
        CHECK(repeats(got, "EPEI"));
    }
    SECTION("and all four at once") {
        ids.push_back(plug_in_unidentified(rig));
        ids.push_back(plug_in_unreadable(rig, own));
        const std::string got = first_demands(rig, 40u, costly_with_events);
        INFO(got);
        CHECK(repeats(got, "EPEREPEI"));
    }
}

TEST_CASE("#1511/R-07: a queued backlog waits for one new module's descriptor at a time, and has a "
          "superframe between two of them [scheduler][us2]") {
    // The operations' side of the ruling. A chunk goes ahead of the parameter ring (R-07, not
    // changed by it), so a read in progress holds the backlog until it ends; the turn after the
    // read is the backlog's, so the next module's cannot follow straight on.
    Rig rig;
    const Descriptor first = make_descriptor(0x5151, omgp::LIMIT_max_descriptor_bytes);
    const Descriptor second = make_descriptor(0x6161, omgp::LIMIT_max_descriptor_bytes);
    bring_up_two_spare_slots(rig);
    const uint32_t from = open_next_superframe(rig);
    queue_backlog(rig, 40u);
    const uint8_t a = plug_in(rig, first);
    rig.install(kOtherSpareBackplane, 1, 0x01u, second);
    const uint8_t b = occupy(rig, kOtherSpareBackplane);
    rig.run_until(
        [&] {
            return rig.engine().discovery_state(a) == DiscoveryState::Discovered &&
                   rig.engine().discovery_state(b) == DiscoveryState::Discovered;
        },
        400u);
    const uint32_t both = rig.transcript().last_superframe() - from;
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 400u);
    // MEASURED: one chunk to a superframe, so 37 superframes for each read, and 74 for both.
    CHECK(both == 74u);
    const std::vector<uint32_t> at = param_superframes(rig, from);
    REQUIRE(at.size() == 40u);
    CHECK(at[0] == 37u); // the two that go between the reads
    CHECK(at[1] == 37u);
    CHECK(at[2] == 75u);
    CHECK(at[39] == 93u);
}

TEST_CASE("#1511: discovery work that can send nothing costs the parameter ring no slot, and has "
          "the first turn once it can [scheduler][us2]") {
    Rig rig;
    bring_up_two_spare_slots(rig);
    const uint8_t id = plug_in_unidentified(rig);
    // trunk §7's ERR_BUSY back-off (#157), held in place.
    Bk::node(rig.engine(), id).busy.backoff = true;
    Bk::node(rig.engine(), id).busy.until_us = UINT64_MAX;
    const std::string held = first_demands(rig, 12u, [] {});
    INFO(held);
    CHECK(repeats(held, "P"));
    Bk::node(rig.engine(), id).busy.backoff = false;
    const std::string free = first_demands(rig, 12u, [] {});
    INFO(free);
    CHECK(repeats(free, "IP"));
}

TEST_CASE("#1511: a turn the budget refuses goes to the other side for that superframe, and is "
          "still owed [scheduler][us2]") {
    // A channel switch in every superframe takes its first demand item, the one the budget never
    // refuses. What leads behind it has to fit in what is left, and one side here never does.
    Rig rig;
    bring_up_two_spare_slots(rig);
    const uint8_t target = rig.discovered_ids()[0];
    const uint8_t switched = rig.discovered_ids()[1];
    const uint8_t unidentified = plug_in_unidentified(rig);
    constexpr uint64_t kCheapUs = 200;
    bool switching = true;
    uint8_t dear = 0;
    const auto hold = [&] {
        // A module that never answered has no measured cost, and the estimate for one does not fit.
        Bk::node(rig.engine(), unidentified).last_measured_duration_us = kCheapUs;
        Bk::node(rig.engine(), dear).last_measured_duration_us = omgp::TRUNK_T_poll_us;
        if (switching) {
            (void)rig.engine().select_channel(switched, 1); // refused while one is pending
        }
    };
    // Both parities: a lead that wrongly alternated would come out right after one of them.
    const uint32_t kSpan = GENERATE(20u, 21u);
    // How many of the `kSpan` superframes run by one call carried `opcode`.
    const auto superframes_with = [&](uint8_t opcode) {
        const uint32_t end = rig.transcript().last_superframe();
        uint32_t with = 0;
        for (uint32_t sf = end - kSpan; sf < end; ++sf) {
            const std::vector<uint8_t> ops = rig.transcript().opcodes_in(sf);
            with += std::count(ops.begin(), ops.end(), opcode) != 0 ? 1u : 0u;
        }
        return with;
    };
    const auto run_switching = [&] {
        const std::string first = first_demands(rig, kSpan, hold);
        INFO(first);
        CHECK(repeats(first, "C")); // the premise
    };

    SECTION("discovery does not fit: the operations go") {
        dear = unidentified;
        run_switching();
        CHECK(superframes_with(omgp::OP_SET_PARAM) == kSpan);
        CHECK(superframes_with(omgp::OP_IDENTIFY) == 0u);
        // Every one of those turns was discovery's, so the first free slot is too.
        switching = false;
        const std::string after = first_demands(rig, 8u, hold);
        INFO(after);
        REQUIRE(after.find_first_not_of('C') != std::string::npos);
        CHECK(after.substr(after.find_first_not_of('C'), 2) == "IP");
    }
    SECTION("the operations do not fit: discovery goes") {
        dear = target;
        run_switching();
        CHECK(superframes_with(omgp::OP_IDENTIFY) == kSpan);
        CHECK(superframes_with(omgp::OP_SET_PARAM) == 0u);
        switching = false;
        const std::string after = first_demands(rig, 8u, hold);
        INFO(after);
        REQUIRE(after.find_first_not_of('C') != std::string::npos);
        CHECK(after.substr(after.find_first_not_of('C'), 2) == "PI");
    }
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

// --- #1127: trunk §6's two status-poll regimes ---------------------------------------------------
//
// trunk §6 "Status-poll capacity and staleness" (two-regime rule ruled 2026-12-20, `docs/
// OPEN-QUESTIONS.md` "#155 … trunk §6's poll regime is ruled"; spec 003 FR-002, FR-028, SC-003
// and SC-007 amended 2026-12-22): at N <= P every enrolled backplane is polled every superframe;
// above P the polls go round-robin, P per superframe, every backplane at least once in every
// ⌈N / P⌉ consecutive superframes, which §6's second sentence calls a staleness bound of
// ⌈N / P⌉ x T_poll on "a backplane's status and `event_pending` count". The POLL bound holds; the
// STATUS one is 2 x ⌈N / P⌉ x T_poll, because §6 step 1 alternates GET_STATUS with BP_SLOT_MAP —
// the two cases below measure the two quantities separately, and the second carries the record of
// that divergence (docs/OPEN-QUESTIONS.md, 2026-12-26, #1127). P is
// tests/support/trunk6_capacity.hpp's oracle, anchored to the document's own figures by the
// first case below — never read back from core/.

namespace {

using omgp_test::ceil_div;
using omgp_test::trunk6_capacity;
using omgp_test::Trunk6Capacity;

// One status poll (GET_STATUS or BP_SLOT_MAP) as the transcript recorded it.
struct PollLine {
    uint32_t superframe;
    uint8_t dst;
    uint8_t opcode;
    uint64_t at_us;
};

std::vector<PollLine> polls_between(const Transcript& t, uint32_t first, uint32_t last) {
    std::vector<PollLine> out;
    for (size_t i = 0; i < t.lines.size(); ++i) {
        const TranscriptEntry& e = t.lines[i];
        if (e.superframe >= first && e.superframe <= last && is_status_poll(e.opcode)) {
            out.push_back(PollLine{e.superframe, e.dst, e.opcode, t.at_us[i]});
        }
    }
    return out;
}

size_t polls_in(const std::vector<PollLine>& polls, uint32_t sf) {
    size_t n = 0;
    for (const PollLine& p : polls) {
        if (p.superframe == sf) {
            ++n;
        }
    }
    return n;
}

size_t polls_of_in(const std::vector<PollLine>& polls, uint8_t dst, uint32_t first, uint32_t last) {
    size_t n = 0;
    for (const PollLine& p : polls) {
        if (p.dst == dst && p.superframe >= first && p.superframe <= last) {
            ++n;
        }
    }
    return n;
}

std::vector<PollLine> polls_of(const std::vector<PollLine>& polls, uint8_t dst) {
    std::vector<PollLine> out;
    for (const PollLine& p : polls) {
        if (p.dst == dst) {
            out.push_back(p);
        }
    }
    return out;
}

uint8_t bp_at(size_t i) {
    return static_cast<uint8_t>(omgp::ADDR_backplane_min + i);
}

constexpr size_t kBackplaneAddrs =
    static_cast<size_t>(omgp::ADDR_backplane_max) - omgp::ADDR_backplane_min + 1u;

// The superframes a run of `n` covers, every one of them COMPLETE: the run stops the instant the
// superframe after the range issues its first line, and the range starts after whatever
// superframe the previous run stopped inside.
struct Span {
    uint32_t first;
    uint32_t last;
};
Span run_complete(Rig& rig, uint32_t n) {
    const uint32_t first = rig.transcript().last_superframe() + 1u;
    rig.run_superframes(n + 1u);
    return Span{first, first + n - 1u};
}

// Every enrolled backplane at least once in EVERY window of `w` consecutive superframes inside
// `span` — every offset, not only windows aligned to its start.
void check_every_window(const std::vector<PollLine>& polls, Span span, size_t n, size_t w) {
    REQUIRE(span.last - span.first + 1u >= w);
    for (uint32_t o = span.first; o + w - 1u <= span.last; ++o) {
        const uint32_t end = static_cast<uint32_t>(o + w - 1u);
        for (size_t i = 0; i < n; ++i) {
            INFO("backplane " << static_cast<unsigned>(bp_at(i)) << ", window from " << o);
            INFO("to " << end << ", N " << n << ", window width " << w);
            CHECK(polls_of_in(polls, bp_at(i), o, end) >= 1u);
        }
    }
}

} // namespace

TEST_CASE("#1127/trunk §6: this suite's P oracle reproduces the document's own figures "
          "[scheduler][rotation]") {
    // trunk §6 verbatim: 480 us per status poll at maximum turnaround, 380 us per unanswered
    // probe, 1820 us at N = 3 and 2300 us at N = 4 ("which exceeds T_poll"), P = 3 at the
    // reference rate, 10 ms staleness for the 15-address maximum; and at the fallback rate "a
    // single status poll already exceeds T_poll". Literals here on purpose: they are the
    // document's numbers, and this case is what ties the oracle every case below uses to them.
    const Trunk6Capacity ref = trunk6_capacity(omgp::TRUNK_bit_rate);
    CHECK(ref.poll_us == 480u);
    CHECK(ref.probe_us == 380u);
    CHECK(3u * ref.poll_us + ref.probe_us == 1820u);
    CHECK(4u * ref.poll_us + ref.probe_us == 2300u);
    CHECK(4u * ref.poll_us + ref.probe_us > omgp::TRUNK_T_poll_us);
    CHECK(ref.p == 3u);
    CHECK(kBackplaneAddrs == 15u);
    CHECK(ceil_div(kBackplaneAddrs, ref.p) * omgp::TRUNK_T_poll_us == 10000u);
    const Trunk6Capacity fb = trunk6_capacity(omgp::TRUNK_bit_rate_fallback);
    CHECK(fb.poll_us > omgp::TRUNK_T_poll_us);
    CHECK(fb.p == 1u);
}

TEST_CASE("#1127/trunk §6 regime 1: at N <= P every enrolled backplane is polled exactly once in "
          "every superframe [scheduler][rotation]") {
    // Byte-for-byte the behaviour before #1127 at these N: the rotation must not touch a rig that
    // fits. 20 consecutive complete superframes at each of N = 1, 2, 3.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = static_cast<uint8_t>(GENERATE(1, 2, 3));
    REQUIRE(n <= cap.p);
    Rig rig;
    bring_up_n(rig, n);
    const Span span = run_complete(rig, 20u);
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        INFO("N " << static_cast<unsigned>(n) << ", superframe " << sf);
        CHECK(polls_in(polls, sf) == n);
        for (uint8_t i = 0; i < n; ++i) {
            CHECK(polls_of_in(polls, bp_at(i), sf, sf) == 1u);
        }
    }
}

TEST_CASE("#1127/trunk §6 regime 2: above P at most P status polls per superframe, and every "
          "backplane within every window of ceil(N/P) superframes [scheduler][rotation]") {
    // The cap is the one assertion poll-all fails: at N = 4 it issues four. The window is
    // checked at EVERY offset over ten windows' worth of superframes (the issue asks for at least
    // three), so a rotation that satisfied only windows aligned to its own start fails.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = static_cast<uint8_t>(GENERATE(4, 5, 8, 15));
    REQUIRE(n > cap.p);
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    const Span span = run_complete(rig, static_cast<uint32_t>(10u * w));
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        INFO("N " << static_cast<unsigned>(n) << ", superframe " << sf);
        CHECK(polls_in(polls, sf) <= cap.p);
        // FR-002 as amended: "each superframe MUST issue P status polls" — on a healthy rig
        // every backplane is due, so the cap is also met, never undershot.
        CHECK(polls_in(polls, sf) == cap.p);
    }
    check_every_window(polls, span, n, w);
}

TEST_CASE("#1127/trunk §6: at the 15-backplane maximum the ceil(N/P) POLL bound holds in FakeClock "
          "time, and no backplane is starved or favoured [scheduler][rotation]") {
    // POLL bound: `polls_of()` filters by address only, so every status poll the rotation emits,
    // GET_STATUS and BP_SLOT_MAP alike, counts here. That is §6's "polled at least once every
    // ⌈N / P⌉ superframes", in time rather than in count. §6's staleness sentence names a narrower
    // quantity — a backplane's STATUS and `event_pending`, which only GET_STATUS carries — and
    // that one is measured by the case below, where the bound is twice this one.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const size_t n = kBackplaneAddrs;
    const size_t w = ceil_div(n, cap.p);
    const uint64_t bound_us = static_cast<uint64_t>(w) * omgp::TRUNK_T_poll_us; // 10 ms
    Rig rig;
    bring_up_n(rig, static_cast<uint8_t>(n));
    const Span span = run_complete(rig, static_cast<uint32_t>(10u * w));
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);

    size_t fewest = SIZE_MAX;
    size_t most = 0;
    for (size_t i = 0; i < n; ++i) {
        const std::vector<PollLine> mine = polls_of(polls, bp_at(i));
        INFO("backplane " << static_cast<unsigned>(bp_at(i)));
        REQUIRE(mine.size() >= 2u);
        for (size_t k = 1; k < mine.size(); ++k) {
            INFO("poll " << k << " at " << mine[k].at_us << ", previous at " << mine[k - 1].at_us
                         << ", bound " << bound_us);
            CHECK(mine[k].at_us - mine[k - 1].at_us <= bound_us);
        }
        fewest = mine.size() < fewest ? mine.size() : fewest;
        most = mine.size() > most ? mine.size() : most;
    }
    INFO("fewest polls " << fewest << ", most " << most << " over " << 10u * w << " superframes");
    CHECK(most - fewest <= 1u);
}

TEST_CASE("#1127/trunk §6: a backplane's STATUS and event_pending refresh every 2 x ceil(N/P) "
          "superframes — TWICE the figure §6's staleness sentence states [scheduler][rotation]") {
    // THE QUANTITY §6'S STALENESS SENTENCE NAMES, measured for the first time here. The case above
    // measures the gap between status polls of EITHER opcode — §6's ⌈N / P⌉ POLL bound, which
    // holds. This one filters to GET_STATUS, because `state`, `fault_code`, `uptime_s` and
    // `event_pending` travel only in the GET_STATUS response (protocol/omgp-protocol.yaml
    // PAYLOAD_INFO; BP_SLOT_MAP's response is slot_count + bitmaps and carries no status block,
    // and reconcile_status() reads event_pending from the status block alone). The bound it
    // satisfies is 2 x ⌈N / P⌉ x T_poll — 20 ms at N = 15, against the "10 ms for the 15-address
    // maximum" §6 states for exactly this quantity.
    //
    // THAT IS A DOCUMENT INCONSISTENCY, NOT A SCHEDULER BUG, and the factor is the alternation §6
    // itself mandates: step 1 makes a status poll "GET_STATUS or BP_SLOT_MAP alternating", so a
    // backplane's status arrives on every second poll OF ITS OWN whatever the regime. The two
    // sentences are jointly unsatisfiable for any schedule that keeps BP_SLOT_MAP in the rotation.
    // At N <= P the same arithmetic gives 2 x T_poll, which is what `main` has always done and
    // what test_core_events.cpp's sc002_bound_us() has always assumed; above P this PR carries the
    // factor into the round-robin. Recorded, with the amendment §6 needs, in docs/OPEN-QUESTIONS.md
    // (2026-12-26, #1127, "§6's staleness bound names status, which alternation refreshes at half
    // the poll rate"); not resolved here, and no bound in this suite is relaxed by it —
    // nothing measured this quantity before. Raised as a BLOCKING finding by the red-team pass at
    // 6e2cbab, and independently reproduced: with `w` in place of `2 * w` below, this case fails at
    // N = 15 (0 >= 1 for backplane 1 in the window from superframe 29, and 100+ more).
    //
    // Asserted as an UPPER bound only, deliberately: if a human rules that the engine must meet
    // §6's 10 ms (BP_SLOT_MAP leaves the rotation for a discovery cadence of its own), every
    // assertion here still holds, and only the comment above goes stale.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = static_cast<uint8_t>(GENERATE(2, 4, 6, 15));
    const size_t w = ceil_div(n, cap.p);
    const size_t sw = 2u * w; // §6 step 1's alternation: status on every second poll of its own
    const uint64_t bound_us = static_cast<uint64_t>(sw) * omgp::TRUNK_T_poll_us;
    Rig rig;
    bring_up_n(rig, n);
    const Span span = run_complete(rig, static_cast<uint32_t>(6u * sw));
    const std::vector<PollLine> all = polls_between(rig.transcript(), span.first, span.last);
    std::vector<PollLine> status;
    for (const PollLine& p : all) {
        if (p.opcode == omgp::OP_GET_STATUS) {
            status.push_back(p);
        }
    }
    // In count, at every window offset and at every N — so a schedule meeting it only on windows
    // aligned to its own start fails.
    check_every_window(status, span, n, sw);
    // And in FakeClock time, which is what "staleness" means — but only at N = 15, where a
    // superframe measures T_poll exactly. MEASURED, not assumed: at 4 <= N <= 6 this rig's
    // superframe runs ~2280 us, over T_poll's 2000, because three polls and one UNANSWERED
    // enrolment probe (T_resp, by construction, since every free address is silent here) cost more
    // than the period; at N = 15 no address is free, next_probe() has no candidate, and the
    // overrun disappears. The time check is therefore asserted where the document states its
    // figure and where the premise holds, and the count check above carries every other N.
    // The overrun is pre-existing and strictly smaller here than on `main` (where N polls per
    // superframe at N = 6 cost about twice T_poll), so it is not this change's to fix; it is the
    // "depends on superframes not overrunning T_poll, which is assumed, not enforced" caveat in
    // the PR description, now measured rather than assumed.
    if (n == kBackplaneAddrs) {
        for (size_t i = 0; i < n; ++i) {
            const std::vector<PollLine> mine = polls_of(status, bp_at(i));
            INFO("N " << static_cast<unsigned>(n) << ", backplane "
                      << static_cast<unsigned>(bp_at(i)));
            REQUIRE(mine.size() >= 2u);
            for (size_t k = 1; k < mine.size(); ++k) {
                INFO("GET_STATUS " << k << " at " << mine[k].at_us << ", previous at "
                                   << mine[k - 1].at_us << ", bound " << bound_us << " us");
                CHECK(mine[k].at_us - mine[k - 1].at_us <= bound_us);
            }
        }
    }
}

TEST_CASE("#1127: GET_STATUS and BP_SLOT_MAP alternate PER BACKPLANE under rotation, so slot-map "
          "discovery survives it [scheduler][rotation]") {
    // Before #1127 the opcode followed global superframe parity. Under rotation at N = 6, P = 3 a
    // backplane's turn recurs every second superframe, so its parity would never change and it
    // would receive only one of the two opcodes for ever — BP_SLOT_MAP never, for half the rig.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = static_cast<uint8_t>(GENERATE(4, 6, 15));
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    const Span span = run_complete(rig, static_cast<uint32_t>(6u * w));
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    for (uint8_t i = 0; i < n; ++i) {
        const std::vector<PollLine> mine = polls_of(polls, bp_at(i));
        INFO("N " << static_cast<unsigned>(n) << ", backplane " << static_cast<unsigned>(bp_at(i)));
        REQUIRE(mine.size() >= 2u);
        for (size_t k = 1; k < mine.size(); ++k) {
            INFO("poll " << k << " in superframe " << mine[k].superframe);
            CHECK(mine[k].opcode != mine[k - 1].opcode);
        }
        bool status = false;
        bool slot_map = false;
        for (const PollLine& p : mine) {
            if (p.superframe <= span.first + 2u * w - 1u) {
                status = status || p.opcode == omgp::OP_GET_STATUS;
                slot_map = slot_map || p.opcode == omgp::OP_BP_SLOT_MAP;
            }
        }
        CHECK(status);
        CHECK(slot_map);
    }
}

TEST_CASE("#1127/trunk §6: at the fallback rate a superframe carries at most one status poll, "
          "still one enrolment probe, and the rate alone demotes nothing [scheduler][rotation]") {
    // "At the fallback rate a single status poll already exceeds T_poll and §7 governs." P is
    // derived at the rate IN USE, so the same two-backplane rig that is in regime 1 at the
    // reference rate rotates one poll per superframe once the fallback rate is selected.
    const Trunk6Capacity fb = trunk6_capacity(omgp::TRUNK_bit_rate_fallback);
    REQUIRE(fb.p == 1u);
    Rig rig;
    bring_up_n(rig, 2u);
    rig.run_superframes(10u); // let discovery's own demand traffic finish at the reference rate
    rig.engine().drain_callbacks(512);
    rig.recorder().lifecycle.clear();

    Bk::select_rate(rig.engine(), omgp::TRUNK_bit_rate_fallback);
    REQUIRE(rig.node().bit_rate() == omgp::TRUNK_bit_rate_fallback);
    const Span span = run_complete(rig, 20u);
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        INFO("superframe " << sf);
        CHECK(polls_in(polls, sf) <= fb.p);
        size_t probes = 0;
        for (const TranscriptEntry& e : rig.transcript().entries_in(sf)) {
            probes += e.opcode == omgp::OP_PING ? 1u : 0u;
        }
        CHECK(probes == 1u); // FR-003: unconditional, outside the rotation
    }
    check_every_window(polls, span, 2u, ceil_div(2u, fb.p));
    rig.engine().drain_callbacks(512);
    for (uint8_t i = 0; i < 2u; ++i) {
        INFO("backplane " << static_cast<unsigned>(bp_at(i)) << " measured "
                          << Bk::backplane(rig.engine(), bp_at(i)).last_measured_duration_us
                          << " us against a share of " << Bk::fair_share_us(rig.engine()));
        CHECK(Bk::health(rig.engine()).state(bp_at(i)) == omgp::link::HealthState::ENROLLED);
        CHECK(Bk::backplane(rig.engine(), bp_at(i)).demoted == false);
    }
    CHECK(backplane_demotions(rig.recorder()) == 0u);
}

TEST_CASE("#1127/trunk §7: a SUSPECT backplane takes a rotation slot only in a superframe it is "
          "actually polled in [scheduler][rotation]") {
    // N = 4 with one backplane SUSPECT (polled once per 10 superframes, link::HealthTracker::
    // poll_due()): in the superframes it is not due the three healthy ones are EACH polled —
    // a rotation that counted it as an occupant of its turn regardless would drop one of them.
    // In the superframe it IS polled the cap still binds (trunk §6: P per superframe), so one
    // healthy backplane waits one superframe, inside the ⌈N / P⌉ window.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = 4u;
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    const uint8_t suspect = bp_at(3);
    L3Step silence = L3Step::of(SilenceStep{});
    rig.node().set_script(suspect, &silence, 1);
    omgp::link::HealthTracker& health = Bk::health(rig.engine());
    rig.run_until([&] { return health.state(suspect) == omgp::link::HealthState::SUSPECT; }, 60u);

    const Span span = run_complete(rig, 40u);
    REQUIRE(Bk::health(rig.engine()).state(suspect) == omgp::link::HealthState::SUSPECT);
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        INFO("superframe " << sf);
        CHECK(polls_in(polls, sf) <= cap.p);
        if (polls_of_in(polls, suspect, sf, sf) == 0u) {
            for (uint8_t i = 0; i < 3u; ++i) {
                CHECK(polls_of_in(polls, bp_at(i), sf, sf) == 1u);
            }
        }
    }
    check_every_window(polls, span, 3u, w);
    // F3 obligation 2: mark_polled() once per poll ACTUALLY issued, read back through the cadence
    // poll_due() then reports — the SUSPECT backplane is polled, and never again before its
    // trunk §7 period has elapsed since the last one.
    const std::vector<PollLine> mine = polls_of(polls, suspect);
    REQUIRE(mine.size() >= 2u);
    for (size_t k = 1; k < mine.size(); ++k) {
        CHECK(mine[k].at_us - mine[k - 1].at_us >= omgp::link::kSuspectPollPeriod_us);
    }
}

TEST_CASE("#1127/trunk §7: a backplane inside its ERR_BUSY back-off consumes no rotation slot and "
          "does not push the rotation past a backplane that was due [scheduler][rotation]") {
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = 4u;
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    rig.run_superframes(4u);
    // The back-off is STIPULATED through the record rather than earned with eight ERR_BUSY
    // answers: what is under test is what the poll phase does with a hold, and earning it would
    // re-test the budget test_core_busy_budget.cpp owns. Stipulated while the one outstanding
    // transaction is addressed ELSEWHERE: a valid non-busy answer from the held backplane is
    // exactly what ends a back-off (trunk §7), so one already in flight would clear it at once.
    const uint8_t held = bp_at(0);
    rig.run_until([&] { return Bk::tx_addr(rig.engine()) != held; }, 4u);
    const uint64_t until = rig.now_us() + 12u * omgp::TRUNK_T_poll_us;
    Bk::backplane(rig.engine(), held).busy.backoff = true;
    Bk::backplane(rig.engine(), held).busy.until_us = until;

    const Span span = run_complete(rig, 24u);
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    uint32_t released = 0;
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        REQUIRE_FALSE(rig.transcript().entries_in(sf).empty());
        bool held_throughout = true;
        for (size_t i = 0; i < rig.transcript().lines.size(); ++i) {
            if (rig.transcript().lines[i].superframe == sf && rig.transcript().at_us[i] >= until) {
                held_throughout = false;
            }
        }
        if (held_throughout) {
            INFO("superframe " << sf << " (held)");
            CHECK(polls_of_in(polls, held, sf, sf) == 0u);
            for (uint8_t i = 1; i < n; ++i) {
                CHECK(polls_of_in(polls, bp_at(i), sf, sf) == 1u);
            }
        } else if (released == 0u) {
            released = sf;
        }
    }
    REQUIRE(released != 0u);
    REQUIRE(released + w <= span.last);
    INFO("released in superframe " << released);
    // Back in the rotation within one window of the hold ending, at the latest the superframe
    // after the one that straddles the release instant.
    CHECK(polls_of_in(polls, held, released, static_cast<uint32_t>(released + w)) >= 1u);
}

TEST_CASE("#1127/trunk §6+§7: at the 15-backplane maximum the hold a trunk §7 back-off puts on one "
          "backplane adds at most one ceil(N/P) window to ITS OWN staleness and costs the other "
          "fourteen no window of their own [scheduler][rotation]") {
    // The composition trunk §6's staleness sentence does not state, and what the red-team pass on
    // PR #1482 measured: "polled at least once every ⌈N / P⌉ superframes" governs a backplane
    // while it is DUE. While trunk §7 holds one — an ERR_BUSY back-off here, the SUSPECT cadence in
    // the case two above — the rotation passes it, so once it is due again it waits for its turn,
    // and that wait is ADDED to the hold. The engine's guarantee is therefore "within ⌈N / P⌉
    // superframes of becoming due", not "within ⌈N / P⌉ superframes, full stop"; §6's own §7
    // cadences already exceed the latter at every N (kSuspectPollPeriod_us is 10 superframes
    // against a bound of 1 at N <= P), which is why the sentence needs the exception recorded, with
    // the amendment proposed, in docs/OPEN-QUESTIONS.md (2026-12-23, #1127 staleness entry).
    // The case above asserts the same composition at N = 4, where the added tail is 2 superframes.
    // This one asserts it at the 15-address maximum, where it is longest — w = 5, 10 ms — and
    // where nothing else in this suite combines the maximum N with a held backplane.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = static_cast<uint8_t>(kBackplaneAddrs);
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    rig.run_superframes(2u * static_cast<uint32_t>(w));
    // Stipulated through the record for the reason the N = 4 case above gives, and while the one
    // outstanding transaction is addressed elsewhere — a non-busy answer from the held backplane
    // would end the back-off at once (trunk §7).
    const uint8_t held = bp_at(0);
    rig.run_until([&] { return Bk::tx_addr(rig.engine()) != held; }, 4u);
    const uint64_t until = rig.now_us() + 16u * omgp::TRUNK_T_poll_us;
    Bk::backplane(rig.engine(), held).busy.backoff = true;
    Bk::backplane(rig.engine(), held).busy.until_us = until;

    const Span span = run_complete(rig, 44u);
    const std::vector<PollLine> polls = polls_between(rig.transcript(), span.first, span.last);
    uint32_t first_held = 0;
    uint32_t last_held = 0;
    uint32_t released = 0;
    for (uint32_t sf = span.first; sf <= span.last; ++sf) {
        REQUIRE_FALSE(rig.transcript().entries_in(sf).empty());
        bool held_throughout = true;
        for (size_t i = 0; i < rig.transcript().lines.size(); ++i) {
            if (rig.transcript().lines[i].superframe == sf && rig.transcript().at_us[i] >= until) {
                held_throughout = false;
            }
        }
        INFO("superframe " << sf << (held_throughout ? " (held)" : " (released)"));
        CHECK(polls_in(polls, sf) <= cap.p);
        if (held_throughout) {
            CHECK(polls_of_in(polls, held, sf, sf) == 0u);
            first_held = first_held == 0u ? sf : first_held;
            last_held = sf;
        } else if (released == 0u) {
            released = sf;
        }
    }
    REQUIRE(first_held != 0u);
    REQUIRE(released != 0u);
    REQUIRE(released + w <= span.last);
    INFO("held from " << first_held << " to " << last_held << ", released in " << released);
    // Its own staleness: back in the rotation within ONE window of the hold ending — the tail the
    // red-team pass measured, bounded here at the maximum N, not merely at N = 4.
    CHECK(polls_of_in(polls, held, released, static_cast<uint32_t>(released + w)) >= 1u);
    // And no further: the hold does not cost any of the other fourteen a window of its own. ⌈14/P⌉
    // is also w, so every window of w superframes inside the hold still covers all fourteen. What
    // this catches, by construction from the assertion: any superframe in which the scan stops at
    // the held address instead of walking past it, and any cursor move that carries the rotation
    // over a backplane that was due while a slot was still free. Not mutant-probed (CLAUDE.md
    // rule 11) — tools/mutate.sh owns that, weekly.
    REQUIRE(last_held - first_held + 1u >= w);
    for (uint32_t o = first_held; o + w - 1u <= last_held; ++o) {
        const uint32_t end = static_cast<uint32_t>(o + w - 1u);
        for (size_t i = 1; i < n; ++i) {
            INFO("backplane " << static_cast<unsigned>(bp_at(i)) << ", held window " << o << " to "
                              << end);
            CHECK(polls_of_in(polls, bp_at(i), o, end) >= 1u);
        }
    }
}

TEST_CASE("#1127/trunk §7: a declared bus fault issues no status poll and does not advance the "
          "rotation [scheduler][rotation]") {
    // contracts/core-cpp.md F3 obligation 1: no status polls while health_.bus_fault(). And the
    // rotation cursor stands still, so the backplane that was next is still next when it clears.
    Rig rig;
    bring_up_n(rig, 6u);
    L3Step silence = L3Step::of(SilenceStep{});
    for (uint8_t i = 0; i < 6u; ++i) {
        rig.node().set_script(bp_at(i), &silence, 1);
    }
    rig.run_until([&] { return Bk::health(rig.engine()).bus_fault(); }, 600u);
    const uint8_t cursor = Bk::poll_cursor(rig.engine());
    const size_t from = rig.transcript().lines.size();
    rig.run_superframes(12u);
    REQUIRE(Bk::health(rig.engine()).bus_fault());
    size_t polls = 0;
    for (size_t i = from; i < rig.transcript().lines.size(); ++i) {
        polls += is_status_poll(rig.transcript().lines[i].opcode) ? 1u : 0u;
    }
    CHECK(polls == 0u);
    CHECK(Bk::poll_cursor(rig.engine()) == cursor);
}

TEST_CASE("#1127 SC-003/FR-002: above P a 40-operation burst never displaces a status poll the "
          "rotation owes, and the order stays polls, demand, probe [scheduler][rotation]") {
    // SC-003 as amended: a burst never causes a superframe to skip a status poll its rotation
    // owed. With six healthy backplanes every superframe owes exactly P, all of them ahead of its
    // first demand item, and the one enrolment probe (FR-003) last — trunk §6's order, which this
    // task does not touch (docs/OPEN-QUESTIONS.md 2026-12-22, FR-004 ordering, ruling pending).
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = 6u;
    Rig rig;
    bring_up_n(rig, n);
    const std::vector<uint8_t> ids = rig.discovered_ids();
    REQUIRE(ids.size() == n);
    const uint32_t first = rig.transcript().last_superframe() + 1u;
    for (size_t i = 0; i < 40u; ++i) {
        REQUIRE(rig.engine().set_param(ids[i % ids.size()], static_cast<uint8_t>(i), 0,
                                       static_cast<uint16_t>(i)) == CoreStatus::Ok);
    }
    rig.run_until([&] { return Bk::param_queued(rig.engine()) == 0u; }, 200u);
    const uint32_t last = rig.transcript().last_superframe() - 1u; // the last COMPLETE one

    size_t with_params = 0;
    for (uint32_t sf = first; sf <= last; ++sf) {
        const std::vector<uint8_t> ops = rig.transcript().opcodes_in(sf);
        INFO("superframe " << sf);
        REQUIRE_FALSE(ops.empty());
        size_t leading_polls = 0;
        while (leading_polls < ops.size() && is_status_poll(ops[leading_polls])) {
            ++leading_polls;
        }
        CHECK(leading_polls == cap.p);
        size_t probes = 0;
        for (size_t k = leading_polls; k < ops.size(); ++k) {
            CHECK_FALSE(is_status_poll(ops[k])); // no poll after the first demand item
            probes += ops[k] == omgp::OP_PING ? 1u : 0u;
        }
        CHECK(probes == 1u);
        CHECK(ops.back() == omgp::OP_PING);
        bool params = false;
        for (const uint8_t op : ops) {
            params = params || is_param_op(op);
        }
        with_params += params ? 1u : 0u;
    }
    CHECK(with_params > 0u);
}

TEST_CASE("#1127 FR-027/FR-028: the fair share divides the period by the polls a superframe "
          "CARRIES, so it stops falling at P [scheduler][rotation]") {
    // Above P only P polls and the demand slot compete for the period, so the share at the
    // 15-backplane maximum is the share at P — not period / 16, floored.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    Rig at_p;
    bring_up_n(at_p, static_cast<uint8_t>(cap.p));
    Rig at_max;
    bring_up_n(at_max, static_cast<uint8_t>(kBackplaneAddrs));
    const uint64_t share_p = Bk::fair_share_us(at_p.engine());
    const uint64_t share_max = Bk::fair_share_us(at_max.engine());
    INFO("share at P " << share_p << ", at 15 " << share_max);
    CHECK(share_max == share_p);
    CHECK(share_p == omgp::TRUNK_T_poll_us / (cap.p + 1u));
}

TEST_CASE("#1127 SC-007: above P an expensive backplane is still demoted within a bounded number "
          "of superframes, and every backplane keeps its rotation turn throughout "
          "[scheduler][rotation]") {
    // SC-007 as amended: "every other enrolled backplane continues receiving its own status poll
    // as FR-002 schedules it" — at N > P, its round-robin turn within every ⌈N / P⌉ window. The
    // bound: three overrunning GET_STATUS answers (kDemoteAfterOverrunSuperframes, private to
    // core/), GET_STATUS on every second turn of that backplane, a turn every ⌈N / P⌉
    // superframes — so 2 x 3 x ⌈N / P⌉ superframes, the N = 3 case's 6 scaled by the window.
    const Trunk6Capacity cap = trunk6_capacity(omgp::TRUNK_bit_rate);
    const uint8_t n = 6u;
    const size_t w = ceil_div(n, cap.p);
    Rig rig;
    bring_up_n(rig, n);
    rig.engine().drain_callbacks(512);
    rig.recorder().lifecycle.clear();
    const uint8_t expensive = bp_at(0);
    REQUIRE(Bk::backplane(rig.engine(), expensive).demoted == false);

    rig.make_expensive(expensive);
    const uint32_t from = rig.transcript().last_superframe();
    rig.run_until([&] { return Bk::backplane(rig.engine(), expensive).demoted; },
                  static_cast<uint32_t>(4u * 3u * w));
    const uint32_t demoted_at = rig.transcript().last_superframe();
    INFO("demoted at superframe " << demoted_at << ", cost became expensive after " << from);
    CHECK(demoted_at - from <= 2u * 3u * w);
    rig.engine().drain_callbacks(512);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::Demoted);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == expensive);
    CHECK(ev->demoted_is_backplane == true);
    for (uint8_t i = 1; i < n; ++i) {
        CHECK(Bk::backplane(rig.engine(), bp_at(i)).demoted == false);
    }
    // Every backplane, the demoted one included, within every window up to the demotion.
    if (demoted_at > from + w) {
        const Span span{from + 1u, demoted_at - 1u};
        check_every_window(polls_between(rig.transcript(), span.first, span.last), span, n, w);
    }
    // And after it: demotion touches demand priority, never the rotation (FR-028).
    const Span after = run_complete(rig, static_cast<uint32_t>(4u * w));
    check_every_window(polls_between(rig.transcript(), after.first, after.last), after, n, w);
}
