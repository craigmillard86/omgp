// Unit tests for the trunk §5 / protocol-l3 §2 receiver rule in host-core (#158, #110 F5).
//
// docs/trunk-link-layer.md §5 (amended 2026-09-06): "the host accepts a response only if the L3
// node_id it carries is the answering frame's L2 src itself, or a module node ID the host assigned
// to a slot of that src. Any other response is discarded and counted." docs/protocol-l3.md §2
// states the same rule. One case per acceptance row of #158, driving the real CoreEngine against
// MockL3Node; MockL3Node::set_answer_node_id() is how a backplane is made to answer as a node it is
// not. The scenario files tests/scenarios/f05-node-id-foreign.yaml and f05-node-id-own-slot.yaml
// state the same two rig-level outcomes; until F4's scenario_runner exists they are linted only,
// and these cases are the evidence (maintainer evidence ruling, 2026-12-20, on #158).
//
// The rig, the recorder and the descriptor are tests/unit/test_core_lifecycle.cpp's, copied, as
// every test_core_*.cpp file carries its own (each binary friends CoreEngineTestSeam on its own).

#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_header.hpp"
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
using omgp::core::kModuleOfflineAfterSuspectUs;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp::link::Notice;
using omgp_test::DescChunkStep;
using omgp_test::ErrorStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::ParamStep;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

// The private state these cases read. CoreEngineTestSeam is forward-declared and friended by
// core_engine.hpp so a test can name it without a public setter existing; each test binary defines
// the accessors it needs. Nothing here pushes onto a delivery ring: every event below is produced
// by the production path from a scripted answer or from a real link::Notice.
namespace omgp::core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static BackplaneRecord& backplane(CoreEngine& engine, uint8_t addr) {
        return engine.backplanes_[CoreEngine::backplane_index(addr)];
    }
    static uint32_t superframe(CoreEngine& engine) {
        return engine.superframe_;
    }
    // trunk §7's one time-only module transition (SUSPECT -> OFFLINE), driven directly at an
    // EXACT instant. run_superframe() calls it once per superframe from open_superframe(), but
    // only on a call that actually opens one — which no test can place on a chosen microsecond,
    // since whether a superframe opens depends on what link::Master is doing. The boundary cases
    // below therefore cross it on purpose here; that the production path calls it at all is
    // demonstrated by the rig-level AS4 case, which never touches this accessor.
    static void tick_liveness(CoreEngine& engine, uint64_t now_us) {
        engine.tick_node_liveness(now_us);
    }
    // #158: the receiver rule's one entry point, handed a response MockL3Node could not script
    // (a `src` no transaction of this engine's can have, a payload_len past the codec's limit, or
    // a header with the L3 response flag clear — all of them wire-reachable, since link::Master
    // accepts an answer on its L2 fields alone and L2 never interprets a payload, trunk §4).
    static bool screen_response(CoreEngine& engine, const omgp::link::FrameFields& f) {
        return engine.screen_response(f);
    }
    // #1356: the addressee check's one entry point, for a transaction of `kind` (CoreEngine::TxKind
    // is private: 0 None, 1 StatusPoll, 2 SlotMap, 3 Probe, 4 Identify, 5 ReadDesc, 6 EventDrain,
    // 7 ParamSet, 8 ParamGet, 9 SelectChannel) addressed to `node`.
    static bool screen_addressee(CoreEngine& engine, int kind, uint8_t node,
                                 const omgp::link::FrameFields& f) {
        engine.tx_node_ = node;
        return engine.screen_addressee(static_cast<CoreEngine::TxKind>(kind), f);
    }
    // #1530: one GET_EVENT to (addr, node) concluded with `msg` as its answer, the way
    // link::Master's terminal event concludes it.
    static void answer_get_event(CoreEngine& engine, uint8_t addr, uint8_t node,
                                 const std::vector<uint8_t>& msg) {
        engine.tx_kind_ = CoreEngine::TxKind::EventDrain;
        engine.tx_addr_ = addr;
        engine.tx_node_ = node;
        engine.note_request_signature(OP_GET_EVENT, nullptr, 0);
        omgp::link::MasterEvent ev{};
        ev.kind = omgp::link::MasterEvent::Answered;
        ev.response.src = addr;
        ev.response.dst = omgp::ADDR_host;
        ev.response.response = true;
        ev.response.payload = msg.data();
        ev.response.len = static_cast<uint8_t>(msg.size());
        engine.complete_request(ev, engine.tx_issued_us_);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// --- the transcript (T023) --------------------------------------------------------------------

struct Transcript {
    std::vector<TranscriptEntry> lines;

    static void record(void* ctx, const TranscriptEntry& e) {
        static_cast<Transcript*>(ctx)->lines.push_back(e);
    }
    size_t count_for(uint8_t opcode, uint8_t node_id) const {
        size_t n = 0;
        for (const TranscriptEntry& l : lines) {
            if (l.opcode == opcode && l.node_id == node_id) {
                ++n;
            }
        }
        return n;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().superframe;
    }
};

// --- deliveries (data-model.md §8a: only drain_callbacks() ever calls back) ---------------------

struct Delivery {
    LifecycleEvent ev{};
    uint32_t superframe = 0; // the superframe in force when it was DELIVERED
};

struct Recorder {
    std::vector<Delivery> deliveries;
    std::vector<ParamRequestId> result_ids;
    const uint32_t* superframe = nullptr;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        Recorder* self = static_cast<Recorder*>(ctx);
        Delivery d{};
        d.ev = ev;
        d.superframe = self->superframe == nullptr ? 0u : *self->superframe;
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
    // Where `kind` first appears in the delivered stream, or deliveries.size() if it never does.
    size_t index_of(LifecycleKind kind) const {
        for (size_t i = 0; i < deliveries.size(); ++i) {
            if (deliveries[i].ev.kind == kind) {
                return i;
            }
        }
        return deliveries.size();
    }
    Delivery first(LifecycleKind kind) const {
        for (const Delivery& d : deliveries) {
            if (d.ev.kind == kind) {
                return d;
            }
        }
        FAIL("no delivery of the requested kind");
        return Delivery{};
    }
    // The kinds delivered so far, in order, as a vector a case can compare against the exact
    // sequence AS1-AS3 require.
    std::vector<LifecycleKind> kinds() const {
        std::vector<LifecycleKind> out;
        for (const Delivery& d : deliveries) {
            out.push_back(d.ev.kind);
        }
        return out;
    }
    void clear() {
        deliveries.clear();
        result_ids.clear();
    }
};

// --- the descriptor every module in this file answers with -------------------------------------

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
    const char* name = "lifecycle-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x5150, 7, 1}) == omgp::l3::Status::Ok);
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

// The parameter this file drives module-addressed traffic with. Any id and scope will do: no case
// here asserts anything about the parameter itself — the request is only a way to make the engine
// address a transaction to a MODULE, which is the one thing a module's own liveness can be
// derived from (R-03; trunk §5 — the host never addresses a module at L2).
constexpr uint8_t kParamId = 7;
constexpr uint8_t kParamScope = 0;
constexpr uint16_t kParamValue = 1234;

// --- the rig ------------------------------------------------------------------------------------
//
// ONE MODULE PER BACKPLANE in every case that scripts module answers, for the reason
// contracts/mock-l3-node.md gives: a module is addressed through its backplane's own trunk
// address, so two modules behind one backplane share one script and no case could then say which
// of them answered.
class Rig {
  public:
    Rig() : node_(clock_), descriptor_(make_descriptor()) {
        recorder_.superframe = &delivered_superframe_;
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(node_, clock_, omgp::ADDR_host, callbacks_);
        Bk::set_transcript(*engine_, &Transcript::record, &transcript_);
        // Every trunk address starts ABSENT. An unscripted MockL3Node answers ERR_UNKNOWN_OPCODE
        // to everything (contracts/mock-l3-node.md's unset-class rule), which is a valid L2 answer
        // and would enrol all fifteen addresses; {SilenceStep} is how the double models "there is
        // nothing there".
        for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
            absent_[addr] = L3Step::of(SilenceStep{});
            node_.set_script(addr, &absent_[addr], 1);
        }
    }

    // A backplane with `occupied` as its slot bitmap over one slot, answering IDENTIFY and
    // READ_DESC for whatever that bitmap says is there.
    void install_live(uint8_t addr, uint32_t occupied, uint8_t slots = 1) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slots, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // trunk §8: the backplane keeps answering its OWN polls and answers `code` on its slot's
    // behalf for everything else. With no step of their own kinds, every module-addressed class
    // (events and parameters here) falls back to this wildcard once it has been consumed, for
    // ever — contracts/mock-l3-node.md's "a wildcard is the NODE's disposition". That is how a
    // module stops answering while its slot stays occupied and its backplane stays healthy at L2.
    //
    // Its status block reports a standing event_pending, which is what keeps the engine addressing
    // GET_EVENTs to the slot (FR-015) — the request the failure cases below count, because
    // GET_EVENT names no parameter and no channel and so has only trunk §8's reading of
    // ERR_UNKNOWN_TARGET available to it (see this file's header note).
    void arm_bridged_error(uint8_t addr, uint8_t code) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x00u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(1)}));
        steps.push_back(L3Step::of(ErrorStep{code}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // A live backplane whose slot's MODULE answers parameter operations with ERROR/`code` and
    // everything else normally: a ParamStep is the Param class's OWN step (not a wildcard), so no
    // other opcode class is touched by it. The shape of an application asking a healthy module for
    // something it does not have, as opposed to a backplane disowning the slot.
    void arm_param_error(uint8_t addr, uint8_t code) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x00u}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(ParamStep{false, 0, code}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // trunk §8 BROKEN THE OTHER WAY: the backplane answers its OWN polls for ever (its slot map and
    // its status, the latter with a standing event_pending) and answers NOTHING AT ALL for its
    // slot — every module-addressed request falls back to the wildcard SilenceStep and ends in
    // link::Master's retry exhaustion. §8 forbids this of a working bridge ("MUST begin its
    // response within T_turn ... otherwise ERR_BUSY ... or ERR_UNKNOWN_TARGET", "MUST NOT stall the
    // trunk"), and the host can see which party is at fault: the bridge demonstrably answered for
    // itself on both sides of the silence, so what produced nothing is the slot behind it.
    // Distinct from go_silent(), where the backplane's own polls fail too and the silence is the
    // trunk address's (the cascade case).
    // `event_pending` is 1 by default, which is what keeps the ENGINE addressing GET_EVENTs to the
    // slot with no application traffic at all; 0 instead leaves the application's own parameter
    // operations as the only module-addressed traffic.
    void arm_bridged_silence(uint8_t addr, uint8_t event_pending = 1) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x00u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(event_pending)}));
        steps.push_back(L3Step::of(SilenceStep{}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // The module answers parameter operations again. Deliberately NO wildcard: a SilenceStep or
    // ErrorStep is taken by the first request of ANY class, so the status poll that opens every
    // superframe would consume it before a parameter request could.
    void arm_answering(uint8_t addr) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x00u}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(ParamStep{true, kParamValue, 0}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // Nothing at this address answers at all, so every transaction to it — its own polls and every
    // request bridged to one of its slots — ends in link::Master's retry exhaustion (trunk §7).
    void go_silent(uint8_t addr) {
        scripts_[addr].assign(1, L3Step::of(SilenceStep{}));
        node_.set_script(addr, scripts_[addr].data(), 1);
    }

    // #158: `addr` answers EVERYTHING as `node_id` from now on (MockL3Node::set_answer_node_id).
    void forge(uint8_t addr, uint8_t node_id) {
        node_.set_answer_node_id(addr, node_id);
    }
    // Every answer is ERR_BUSY, the bridge's "try again" (trunk §8), and nothing else.
    void arm_all_busy(uint8_t addr) {
        scripts_[addr].assign(1, L3Step::of(ErrorStep{omgp::ERR_BUSY}));
        node_.set_script(addr, scripts_[addr].data(), 1);
    }

    // Brings `addr`'s single slot all the way to Discovered and answers its module's node id.
    uint8_t bring_up(uint8_t addr) {
        install_live(addr, 0x01u);
        const size_t before = discovered_ids().size();
        run_until([&] { return discovered_ids().size() == before + 1u; }, 200u);
        for (const uint8_t id : discovered_ids()) {
            if (Bk::node(*engine_, id).backplane_addr == addr) {
                return id;
            }
        }
        FAIL("no discovered module behind backplane " << static_cast<unsigned>(addr));
        return 0;
    }

    void step() {
        now_us_ += byte_us();
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
        delivered_superframe_ = Bk::superframe(*engine_);
        if (drain_each_step_) {
            engine_->drain_callbacks();
        }
    }

    // Engine-only step: no callback drain and no transcript, for the rule-5 cases — the test's own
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

    void run_superframes(uint32_t n) {
        const uint32_t target = transcript_.last_superframe() + n;
        run_until([&] { return transcript_.last_superframe() >= target; }, n + 2u);
    }

    // Runs for `span_us` of simulated time, whatever the engine does in it — the idiom the cases
    // waiting for a THRESHOLD to elapse need, where what is waited for is a span and not a
    // transaction.
    void run_for(uint64_t span_us) {
        const uint64_t until = now_us_ + span_us;
        while (now_us_ < until) {
            step();
        }
    }

    // ONE module-addressed transaction, driven to its conclusion: a GET_PARAM is used because its
    // outcome is reported through on_param_result whether it succeeded or failed (spec FR-024,
    // R-10), so the caller knows exactly how many module-addressed transactions have concluded —
    // which is what the AS4 counting cases must know to assert "after EXACTLY
    // TRUNK_suspect_after_failures failures".
    // `horizon` is the stall budget in superframes. The default is the one every case against a
    // HEALTHY backplane needs; a case driving one that is silent at L2 passes a larger one,
    // because there every transaction of the superframe — the mandatory status poll included —
    // spends trunk §7's whole retry window before concluding, so one parameter operation takes
    // many more superframes to reach its result than it does on an answering trunk.
    void module_transaction(uint8_t node_id, uint32_t horizon = 80u) {
        ParamRequestId id = 0;
        REQUIRE(engine_->get_param(node_id, kParamId, kParamScope, id) == CoreStatus::Ok);
        const size_t before = recorder_.result_ids.size();
        run_until([&] { return recorder_.result_ids.size() > before; }, horizon);
    }

    // ONE module-addressed GET_EVENT, driven to its conclusion — the request the FAILURE cases
    // count, for the reason arm_bridged_error() gives. There is no on_param_result equivalent for
    // an event drain, so the conclusion is read off the transcript instead: link::Master carries
    // ONE transaction at a time, so the next transcript line after this GET_EVENT's own could not
    // have been issued until it concluded. Exactly one conclusion per call — the engine issues at
    // most one GET_EVENT per node per superframe (FR-025) and a new one only on the next poll that
    // reports a count, so the line that follows is the next superframe's own poll, never a second
    // drain of this node.
    void module_drain_transaction(uint8_t node_id) {
        const size_t before = transcript_.count_for(omgp::OP_GET_EVENT, node_id);
        run_until([&] { return transcript_.count_for(omgp::OP_GET_EVENT, node_id) > before; }, 80u);
        const size_t at_issue = transcript_.lines.size();
        run_until([&] { return transcript_.lines.size() > at_issue; }, 80u);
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

    // `event_pending` is what makes the engine address GET_EVENTs to this backplane's slot at all
    // (spec FR-015/FR-002: one EventDrainItem per poll that reports a NONZERO count), which is the
    // module-addressed traffic the failure cases below are counted from. Zero everywhere else, so
    // a case that does not want background module traffic gets none.
    static omgp::l3::StatusBlock ready_status(uint8_t event_pending = 0) {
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
    uint32_t delivered_superframe_ = 0;
    bool drain_each_step_ = true;
};

// Every counter the engine keeps for the rule: the sixteen per-address entries and the bus-level
// one.
uint32_t total_discards(const CoreEngine& engine) {
    uint32_t n = engine.discarded_responses_unattributed();
    for (unsigned a = 0; a <= omgp::ADDR_backplane_max; ++a) {
        n += engine.discarded_responses(static_cast<uint8_t>(a));
    }
    return n;
}

// The same for #1356's own counter.
uint32_t total_misaddressed(const CoreEngine& engine) {
    uint32_t n = engine.misaddressed_answers_unattributed();
    for (unsigned a = 0; a <= 0xFFu; ++a) {
        n += engine.misaddressed_answers(static_cast<uint8_t>(a));
    }
    return n;
}

// Every delivery that names `node_id`, of any kind.
size_t deliveries_naming(const Recorder& r, uint8_t node_id) {
    size_t n = 0;
    for (const Delivery& d : r.deliveries) {
        if (d.ev.node_id == node_id) {
            ++n;
        }
    }
    return n;
}

constexpr uint8_t kBp1 = 0x01;
constexpr uint8_t kBp2 = 0x02;
constexpr uint32_t kHorizon = 400u;

} // namespace

// =================================================================================================
// Accepted: the two shapes the rule allows
// =================================================================================================

TEST_CASE("#158 receiver rule: a response whose node_id IS the answering src is accepted") {
    // Backplane 0x01 answering as itself — every one of its own answers already does, and here
    // EVERY answer it gives says 0x01, its bridged ones included, which the rule also accepts.
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    rig.recorder().clear();
    rig.forge(kBp1, kBp1);
    rig.run_superframes(60u);
    CHECK(total_discards(rig.engine()) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), module).suspect_or_worse);
}

TEST_CASE("#158 receiver rule: a response whose node_id is assigned to a slot of the answering src "
          "is accepted") {
    // The accepted-path twin of the F5 reproducer (tests/scenarios/f05-node-id-own-slot.yaml):
    // 0x01 answers everything — its own status polls included — as the module in its own slot 0.
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    REQUIRE(Bk::node(rig.engine(), module).backplane_addr == kBp1);
    rig.recorder().clear();
    rig.forge(kBp1, module);
    rig.run_superframes(60u);
    CHECK(total_discards(rig.engine()) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), module).suspect_or_worse);
    CHECK(rig.engine().discovery_state(module) == DiscoveryState::Discovered);
}

// =================================================================================================
// Discarded and counted: every other node_id
// =================================================================================================

TEST_CASE("#158 receiver rule (#110 F5): a response naming a module on ANOTHER backplane is "
          "discarded, counted against the answering src, and attributes nothing to that module") {
    // The F5 reproducer (tests/scenarios/f05-node-id-foreign.yaml). #158 names 0x7F as the id
    // assigned to 0x02; this engine hands out ids first-free (R-06), so the module behind 0x02 is
    // whatever id it was given. The rule does not depend on which id it is.
    Rig rig;
    const uint8_t mine = rig.bring_up(kBp1);
    const uint8_t theirs = rig.bring_up(kBp2);
    REQUIRE(Bk::node(rig.engine(), theirs).backplane_addr == kBp2);
    REQUIRE(mine != theirs);
    const omgp::core::NodeRecord before = Bk::node(rig.engine(), theirs);
    rig.recorder().clear();

    rig.forge(kBp1, theirs);
    rig.run_until([&] { return rig.engine().discarded_responses(kBp1) >= 1u; }, kHorizon);

    // Counted against the answering src, and nowhere else.
    for (unsigned a = 0; a <= omgp::ADDR_backplane_max; ++a) {
        INFO("trunk address " << a);
        if (a != kBp1) {
            CHECK(rig.engine().discarded_responses(static_cast<uint8_t>(a)) == 0u);
        }
    }
    CHECK(rig.engine().discarded_responses_unattributed() == 0u);
    // Nothing attributed to the module 0x01 claimed to be: no event, no status, no fault.
    CHECK(deliveries_naming(rig.recorder(), theirs) == 0u);
    const omgp::core::NodeRecord& after = Bk::node(rig.engine(), theirs);
    CHECK(after.suspect_or_worse == before.suspect_or_worse);
    CHECK(after.offline == before.offline);
    CHECK(after.consecutive_failures == before.consecutive_failures);
    CHECK(after.discovery == before.discovery);
    CHECK(after.backplane_addr == kBp2);
}

TEST_CASE("#158 receiver rule: a response naming the HOST (0x00) is discarded and counted") {
    Rig rig;
    rig.bring_up(kBp1);
    rig.forge(kBp1, omgp::ADDR_host);
    rig.run_until([&] { return rig.engine().discarded_responses(kBp1) >= 1u; }, kHorizon);
    CHECK(rig.engine().discarded_responses(omgp::ADDR_host) == 0u);
}

TEST_CASE("#158 receiver rule: a response naming a RESERVED id is discarded and counted, at both "
          "boundaries of the reserved range") {
    const uint8_t reserved = GENERATE(uint8_t{omgp::ADDR_reserved_min}, uint8_t{0xFF});
    INFO("node_id " << static_cast<unsigned>(reserved));
    Rig rig;
    rig.bring_up(kBp1);
    rig.forge(kBp1, reserved);
    rig.run_until([&] { return rig.engine().discarded_responses(kBp1) >= 1u; }, kHorizon);
    CHECK(total_discards(rig.engine()) == rig.engine().discarded_responses(kBp1));
}

TEST_CASE("#158 receiver rule: a response naming an in-range module id assigned to NO slot is "
          "discarded and counted") {
    Rig rig;
    const uint8_t mine = rig.bring_up(kBp1);
    REQUIRE(mine != omgp::ADDR_module_max);
    REQUIRE_FALSE(Bk::node(rig.engine(), omgp::ADDR_module_max).in_use);
    rig.forge(kBp1, omgp::ADDR_module_max);
    rig.run_until([&] { return rig.engine().discarded_responses(kBp1) >= 1u; }, kHorizon);
    CHECK(total_discards(rig.engine()) == rig.engine().discarded_responses(kBp1));
}

// =================================================================================================
// Scope: responses only; the transaction's own fate; health
// =================================================================================================

TEST_CASE("#158 receiver rule: the L3 response flag does NOT exempt an answer from the rule — the "
          "rule is applied against the ANSWERING FRAME, not against the sender's own direction "
          "bit") {
    // trunk §5 conditions the rule on the answering frame: "applied where the L3 header is read,
    // against the L2 src the link layer reports for the answer". link::Master accepts an answer on
    // L2 fields alone (link/master.cpp: f.response && f.src == dst_ && f.dst == host_addr_ &&
    // f.seq == seq_) and copies the payload opaquely — L2 never interprets a payload (trunk §4).
    // The L3 flags byte therefore sits INSIDE a payload the answering station chooses freely, so
    // if bit0 clear meant "not this rule's to judge", one bit would turn the whole rule off for
    // every forged node_id — the same shape as the payload_len hole above. Both sections differ in
    // that one byte and in nothing else, and must reach the same verdict.
    // Handed to the rule's one entry point directly because MockL3Node always sets bit0 in an
    // answer; that the wire can carry a cleared one is link/master.cpp's acceptance test above,
    // read, not driven here.
    Rig rig;
    rig.bring_up(kBp1);
    uint8_t msg[8] = {};
    omgp::l3::Header h{};
    h.opcode = omgp::OP_GET_STATUS;
    h.node_id = omgp::ADDR_module_max; // assigned to no slot: a response saying this IS discarded
    h.seq = 1;
    h.payload_len = 0;
    const uint8_t flags = GENERATE(uint8_t{0}, static_cast<uint8_t>(omgp::FLAG_response));
    INFO("L3 flags " << static_cast<unsigned>(flags));
    h.flags = flags;
    size_t len = 0;
    REQUIRE(omgp::l3::encode_header(h, msg, sizeof msg, len) == omgp::l3::Status::Ok);
    omgp::link::FrameFields f{};
    f.dst = omgp::ADDR_host;
    f.src = kBp1;
    f.response = true;
    f.len = static_cast<uint8_t>(len);
    f.payload = msg;
    CHECK_FALSE(Bk::screen_response(rig.engine(), f));
    CHECK(rig.engine().discarded_responses(kBp1) == 1u);
    CHECK(total_discards(rig.engine()) == 1u);
}

TEST_CASE("#158 receiver rule: clearing the L3 response flag does not exempt an ACCEPTABLE id "
          "either — the verdict depends on the node_id and the answering src alone") {
    // The control beside the case above: the same two flag bytes over an id the rule accepts, so
    // that "the flag changes nothing" is shown on both verdicts and not only on the discard.
    Rig rig;
    const uint8_t mine = rig.bring_up(kBp1);
    uint8_t msg[8] = {};
    omgp::l3::Header h{};
    h.opcode = omgp::OP_GET_STATUS;
    h.node_id = mine;
    h.seq = 1;
    h.payload_len = 0;
    h.flags = GENERATE(uint8_t{0}, static_cast<uint8_t>(omgp::FLAG_response));
    INFO("L3 flags " << static_cast<unsigned>(h.flags));
    size_t len = 0;
    REQUIRE(omgp::l3::encode_header(h, msg, sizeof msg, len) == omgp::l3::Status::Ok);
    omgp::link::FrameFields f{};
    f.dst = omgp::ADDR_host;
    f.src = kBp1;
    f.response = true;
    f.len = static_cast<uint8_t>(len);
    f.payload = msg;
    CHECK(Bk::screen_response(rig.engine(), f));
    CHECK(total_discards(rig.engine()) == 0u);
}

TEST_CASE("#158 receiver rule: a payload_len past LIMIT_max_l3_payload does not exempt a response "
          "from the rule — the node_id byte is present and is judged; only a buffer shorter than "
          "HEADER_LEN has no node_id to read") {
    // decode_header() (l3/l3_header.cpp) fails for two different reasons and the rule must not
    // treat them alike. Truncated: fewer than HEADER_LEN bytes arrived, so in[1] does not exist
    // and there is no claim to judge. OutOfRange: the whole header is present and only
    // payload_len is out of range, so the node_id byte is right there. L2 never interprets a
    // payload (trunk §4), so a hostile backplane picks payload_len freely — if both reasons meant
    // "accept", one byte would turn the rule off for every forged id. These headers are
    // hand-written because encode_header() refuses to emit payload_len > LIMIT_max_l3_payload.
    Rig rig;
    const uint8_t mine = rig.bring_up(kBp1);
    REQUIRE(mine != omgp::ADDR_module_max);
    REQUIRE_FALSE(Bk::node(rig.engine(), omgp::ADDR_module_max).in_use);
    uint8_t msg[omgp::l3::HEADER_LEN] = {};
    msg[0] = omgp::OP_ERROR;
    msg[1] = omgp::ADDR_module_max; // foreign: assigned to no slot of kBp1
    msg[2] = 1;
    msg[3] = static_cast<uint8_t>(omgp::FLAG_response);

    omgp::link::FrameFields f{};
    f.dst = omgp::ADDR_host;
    f.src = kBp1;
    f.response = true;
    f.len = static_cast<uint8_t>(sizeof msg);
    f.payload = msg;

    SECTION("a foreign node_id is discarded and counted whatever payload_len says") {
        // 0 and LIMIT_max_l3_payload are the control: the same answer with a legal payload_len,
        // so that byte is the only variable across the four cases. LIMIT_max_l3_payload + 1 is
        // the smallest value that leaves the legal range, so this is not an 0xFF curiosity.
        const uint8_t plen =
            GENERATE(uint8_t{0}, static_cast<uint8_t>(omgp::LIMIT_max_l3_payload),
                     static_cast<uint8_t>(omgp::LIMIT_max_l3_payload + 1u), uint8_t{0xFF});
        INFO("payload_len " << static_cast<unsigned>(plen));
        msg[4] = plen;
        CHECK_FALSE(Bk::screen_response(rig.engine(), f));
        CHECK(rig.engine().discarded_responses(kBp1) == 1u);
        CHECK(total_discards(rig.engine()) == 1u);
    }
    SECTION("an acceptable node_id stays accepted with an over-long payload_len: the rule judges "
            "who answered, and the payload remains the per-opcode decoders' to refuse") {
        msg[1] = mine;
        msg[4] = 0xFF;
        CHECK(Bk::screen_response(rig.engine(), f));
        CHECK(total_discards(rig.engine()) == 0u);
    }
    SECTION("fewer than HEADER_LEN bytes: no node_id exists, so this rule does not judge it") {
        const uint8_t len = GENERATE(uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4});
        INFO("len " << static_cast<unsigned>(len));
        msg[4] = 0xFF;
        f.len = len;
        CHECK(Bk::screen_response(rig.engine(), f));
        CHECK(total_discards(rig.engine()) == 0u);
    }
}

TEST_CASE("#158 receiver rule: a backplane answering ONLY with foreign ids reaches SUSPECT after "
          "TRUNK_suspect_after_failures discarded answers — each is a failed transaction, never a "
          "success, and no new health state") {
    Rig rig;
    const uint8_t mine = rig.bring_up(kBp1);
    rig.recorder().clear();
    rig.forge(kBp1, omgp::ADDR_module_max);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  kHorizon);
    // trunk §7's ordinary path: exactly the threshold's worth of failed transactions, each one a
    // discarded answer, and SUSPECT is the state it produces.
    CHECK(rig.engine().discarded_responses(kBp1) == omgp::TRUNK_suspect_after_failures);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, kBp1) == 1u);
    // R-03's cascade follows as for any SUSPECT backplane.
    CHECK(Bk::node(rig.engine(), mine).suspect_or_worse);
}

TEST_CASE("#158 receiver rule: an ERR_BUSY answer with a foreign node_id is discarded like any "
          "other and never counts as the valid response a busy answer otherwise is (trunk §8)") {
    Rig rig;
    rig.bring_up(kBp1);
    rig.recorder().clear();
    rig.arm_all_busy(kBp1);

    SECTION("control: a FAITHFUL busy answer is a valid response, so no SUSPECT") {
        rig.run_superframes(60u);
        CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
        CHECK(total_discards(rig.engine()) == 0u);
    }
    SECTION("forged: discarded and counted, so the backplane goes SUSPECT on trunk §7's path") {
        rig.forge(kBp1, omgp::ADDR_module_max);
        rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                      kHorizon);
        CHECK(rig.engine().discarded_responses(kBp1) == omgp::TRUNK_suspect_after_failures);
    }
}

// =================================================================================================
// The counter table
// =================================================================================================

TEST_CASE(
    "#158 receiver rule: a discard whose src has no entry in the per-address table is counted "
    "at bus level, never dropped; the accessor reads zero for every address it has no entry "
    "for") {
    Rig rig;
    rig.bring_up(kBp1);
    uint8_t msg[8] = {};
    omgp::l3::Header h{};
    h.opcode = omgp::OP_GET_STATUS;
    h.node_id = omgp::ADDR_module_max;
    h.seq = 1;
    h.flags = omgp::FLAG_response;
    size_t len = 0;
    REQUIRE(omgp::l3::encode_header(h, msg, sizeof msg, len) == omgp::l3::Status::Ok);
    // Both sides of the table's edge: 0x10 is the first address past trunk §5's 0x00..0x0F, and
    // 0x20 is well past it. No transaction of this engine's can be answered from either.
    const uint8_t outside = GENERATE(uint8_t{0x10}, uint8_t{0x20});
    INFO("src " << static_cast<unsigned>(outside));
    omgp::link::FrameFields f{};
    f.dst = omgp::ADDR_host;
    f.src = outside;
    f.response = true;
    f.len = static_cast<uint8_t>(len);
    f.payload = msg;

    CHECK_FALSE(Bk::screen_response(rig.engine(), f));
    CHECK(rig.engine().discarded_responses_unattributed() == 1u);
    for (unsigned a = 0; a <= 0xFFu; ++a) {
        INFO("address " << a);
        CHECK(rig.engine().discarded_responses(static_cast<uint8_t>(a)) == 0u);
    }
}

// =================================================================================================
// #1356: the addressee check, additional to the receiver rule above
// =================================================================================================

TEST_CASE(
    "#1356: refused answers are failed transactions — a backplane whose GET_PARAM answers all "
    "name itself, which #158 accepts, reaches SUSPECT on trunk §7's ordinary path") {
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    rig.arm_answering(kBp1);
    rig.recorder().clear();
    // Its own polls still name it faithfully, so every failure below is a refused Get.
    rig.forge(kBp1, kBp1);
    for (unsigned i = 0; i < 64u; ++i) {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(module, kParamId, kParamScope, id) == CoreStatus::Ok);
    }
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  kHorizon);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, kBp1) == 1u);
    CHECK(total_discards(rig.engine()) == 0u);
    CHECK(rig.engine().misaddressed_answers(kBp1) >= omgp::TRUNK_suspect_after_failures);
}

TEST_CASE(
    "#1356: scope boundary — a GET_STATUS answer naming a module in the backplane's own slot is "
    "still a valid response") {
    // BP_SLOT_MAP and GET_STATUS alternate, and the forged slot maps are refused. Refusing the
    // status answers as well would leave no success between them, and SUSPECT would follow.
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    rig.recorder().clear();
    rig.forge(kBp1, module);
    rig.run_superframes(60u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(total_discards(rig.engine()) == 0u);
}

TEST_CASE(
    "#1356: one refusal is counted once, against the answering src alone and apart from #158's "
    "discards; a faithful answer counts nothing") {
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    rig.arm_answering(kBp1);
    rig.module_transaction(module);
    CHECK(total_misaddressed(rig.engine()) == 0u);

    rig.forge(kBp1, kBp1); // accepted by #158; not the module the Get asks
    rig.module_transaction(module);

    CHECK(rig.engine().misaddressed_answers(kBp1) == 1u);
    CHECK(total_misaddressed(rig.engine()) == 1u); // so 0 for every other address
    CHECK(total_discards(rig.engine()) == 0u);
}

TEST_CASE("#1356: an answer #158 discards is counted by #158 alone") {
    Rig rig;
    const uint8_t module = rig.bring_up(kBp1);
    rig.arm_answering(kBp1);
    rig.forge(kBp1, omgp::ADDR_module_max); // assigned to no slot
    rig.module_transaction(module);
    CHECK(rig.engine().discarded_responses(kBp1) >= 1u);
    CHECK(total_misaddressed(rig.engine()) == 0u);
}

TEST_CASE(
    "#1356/#1530: the check is an equality with the addressee for GET/SET, IDENTIFY, BP_SLOT_MAP "
    "and GET_EVENT, over every node_id, and judges no other transaction kind") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    constexpr uint8_t kAsked = 0x11;
    uint8_t msg[omgp::l3::HEADER_LEN] = {omgp::OP_GET_PARAM, 0, 1, omgp::FLAG_response, 0};
    omgp::link::FrameFields f{};
    f.src = kBp1;
    f.response = true;
    f.len = static_cast<uint8_t>(sizeof msg);
    f.payload = msg;
    // A payload_len the codec refuses does not exempt an answer: the node_id byte is present.
    msg[4] = GENERATE(uint8_t{0}, uint8_t{0xFF});
    uint32_t refused = 0;
    for (int kind = 1; kind <= 9; ++kind) {
        const bool policed = kind == 2 || kind == 4 || kind == 6 || kind == 7 || kind == 8;
        for (unsigned id = 0; id <= 0xFFu; ++id) {
            INFO("kind " << kind << " node_id " << id);
            msg[1] = static_cast<uint8_t>(id);
            const bool want = !policed || id == kAsked;
            CHECK(Bk::screen_addressee(engine, kind, kAsked, f) == want);
            refused += want ? 0u : 1u;
        }
    }
    CHECK(engine.misaddressed_answers(kBp1) == refused);
    CHECK(total_misaddressed(engine) == refused);
}

TEST_CASE(
    "#1530: a GET_EVENT answer under another id than the module asked is refused — no event is "
    "delivered as that module's and its channel switch is not completed") {
    // Two modules behind one backplane, so #158 accepts either id, and the backplane's own.
    Rig rig;
    rig.install_live(kBp1, 0x03u, 2);
    rig.run_until([&] { return rig.discovered_ids().size() == 2u; }, 200u);
    const uint8_t asked = rig.discovered_ids()[0];
    const uint8_t sibling = rig.discovered_ids()[1];
    constexpr uint8_t kChannel = 1;
    constexpr uint8_t kSeq = 0x5A;
    omgp::core::NodeRecord& node = Bk::node(rig.engine(), asked);
    auto answer = [&](uint8_t from, uint8_t event_type) {
        node.switch_outstanding = true;
        node.switch_issued = true;
        node.switch_channel = kChannel;
        node.switch_seq = kSeq;
        node.event_drain_pending = true;
        rig.recorder().clear();
        Bk::answer_get_event(
            rig.engine(), kBp1, asked,
            {omgp::OP_GET_EVENT, from, 0, omgp::FLAG_response, 4, event_type, 0, kChannel, kSeq});
        rig.engine().drain_callbacks();
    };
    uint32_t refused = 0;
    for (const uint8_t from : {sibling, kBp1}) {
        for (const uint8_t type : {omgp::EVT_CHANNEL_SETTLED, omgp::EVT_USER_DEFINED_MIN}) {
            INFO("from " << static_cast<unsigned>(from) << " event "
                         << static_cast<unsigned>(type));
            answer(from, type);
            CHECK(rig.recorder().count(LifecycleKind::ChannelSettled) == 0u);
            CHECK(rig.recorder().count(LifecycleKind::ModuleEvent) == 0u);
            CHECK(node.switch_outstanding);
            CHECK_FALSE(node.event_drain_pending); // the next poll may ask again (FR-015)
            CHECK(rig.engine().misaddressed_answers(kBp1) == ++refused);
        }
    }
    CHECK(total_discards(rig.engine()) == 0u);

    // CONTROL: the same bytes from the module that was asked.
    answer(asked, omgp::EVT_CHANNEL_SETTLED);
    CHECK(rig.recorder().count_for(LifecycleKind::ChannelSettled, asked) == 1u);
    CHECK_FALSE(node.switch_outstanding);
    answer(asked, omgp::EVT_USER_DEFINED_MIN);
    CHECK(rig.recorder().count_for(LifecycleKind::ModuleEvent, asked) == 1u);
    CHECK(rig.engine().misaddressed_answers(kBp1) == refused);
}

TEST_CASE("#1356: an answer too short to hold a header names no node and is left to the decoders") {
    Rig rig;
    const std::vector<uint8_t> bytes(omgp::l3::HEADER_LEN - 1u,
                                     0xFF); // exact, so ASan sees a read past
    omgp::link::FrameFields f{};
    f.src = kBp1;
    f.response = true;
    f.payload = bytes.data();
    for (size_t len = 0; len <= bytes.size(); ++len) {
        f.len = static_cast<uint8_t>(len);
        CHECK(Bk::screen_addressee(rig.engine(), 8, 0x11, f));
    }
    f.payload = nullptr;
    f.len = omgp::l3::HEADER_LEN;
    CHECK(Bk::screen_addressee(rig.engine(), 8, 0x11, f));
    CHECK(total_misaddressed(rig.engine()) == 0u);
}

TEST_CASE(
    "#1356: a refusal whose src has no entry in the per-address table is counted at bus level, "
    "and refusing allocates nothing") {
    const uint8_t outside = GENERATE(uint8_t{0x10}, uint8_t{0x20});
    INFO("src " << static_cast<unsigned>(outside));
    Rig rig;
    const uint8_t msg[omgp::l3::HEADER_LEN] = {omgp::OP_GET_PARAM, 0x12, 1, omgp::FLAG_response, 0};
    omgp::link::FrameFields f{};
    f.src = outside;
    f.response = true;
    f.len = static_cast<uint8_t>(sizeof msg);
    f.payload = msg;
    bool accepted = true;
    HEAP_FREE_SCOPE({ accepted = Bk::screen_addressee(rig.engine(), 8, 0x11, f); });
    CHECK_FALSE(accepted);
    CHECK(rig.engine().misaddressed_answers_unattributed() == 1u);
    CHECK(total_misaddressed(rig.engine()) == 1u);
}
