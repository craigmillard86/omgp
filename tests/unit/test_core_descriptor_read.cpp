// Unit tests for host-core's descriptor read against protocol-l3 §3.1's READ_DESC response rule
// and §4's read budget (#161, #110 F8).
//
// §3.1 (amended 2026-09-06): "a READ_DESC response MUST carry the requested offset, and MUST be
// non-empty (len >= 1) while descriptor bytes remain beyond that offset. A violation of either is a
// module fault, not a retry condition." §4: "The host has a fixed attempt budget per descriptor
// read. When it is exhausted the node enters a descriptor-unreadable state, is reported, and is not
// read again until it is physically re-attached: the host performs one full read per physical
// attach. A desc_crc that changes without a re-insertion is itself a fault signal, not a cue to
// re-read. The budget is limits.desc_read_attempt_budget (128 READ_DESC requests per read)."
//
// The budget counts READ_DESC REQUESTS for the attach, as §4 states it, not only faulted ones: an
// honest 2048-byte read needs 37 of them at this engine's chunk size, which is the margin §4's
// value is chosen against. The scenario files tests/scenarios/f08-*.yaml state the same rig-level
// outcomes; until F4's scenario_runner exists they are linted only and these cases are the
// evidence (maintainer evidence ruling 2026-12-20, on #161).
//
// The rig, the recorder and the descriptor helper are tests/unit/test_core_lifecycle.cpp's, copied,
// as every test_core_*.cpp file carries its own.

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
    void install_live(uint8_t addr, uint32_t occupied) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, occupied, 0x01u}));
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

    // #161: installs an arbitrary script at `addr`, kept alive by the rig (the double holds a
    // pointer to it).
    void install(uint8_t addr, const std::vector<L3Step>& steps) {
        scripts_[addr] = steps;
        node_.set_script(addr, scripts_[addr].data(), scripts_[addr].size());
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

// --- this file's own helpers --------------------------------------------------------------------

// The chunk this engine asks for: R-09's `max_len`, the most a READ_DESC response's `u16 offset, u8
// len, u8[len]` layout carries inside LIMIT_max_l3_payload (protocol-l3 §3.1). Derived from the
// symbol, as core/core_engine.cpp's kDescChunkMax is.
constexpr size_t kChunk = omgp::LIMIT_max_l3_payload - 3u;
constexpr uint32_t kBudget = omgp::LIMIT_desc_read_attempt_budget;
constexpr uint8_t kBp = omgp::ADDR_backplane_min;
constexpr uint8_t kNode = omgp::ADDR_module_min; // the first id R-06 hands out

// A VALID descriptor of exactly `total` bytes: make_descriptor()'s records, then VENDOR (0x7E)
// records padding it out. protocol-l3 §4: a reader skips what it does not interpret by length, and
// this engine reads only MODEL_ID out of a descriptor, so the padding is inert.
Descriptor descriptor_of(size_t total) {
    Descriptor d = make_descriptor();
    REQUIRE(d.bytes.size() + 4u <= total);
    while (d.bytes.size() < total) {
        const size_t left = total - d.bytes.size();
        // One record carries at most 255 value bytes; never leave a remainder too short for a
        // record's own 2-byte header plus VENDOR's 2-byte vendor id.
        size_t value = left - 2u;
        if (value > 255u) {
            value = (left - 2u - 255u < 4u) ? 250u : 255u;
        }
        REQUIRE(value >= 2u);
        d.bytes.push_back(0x7E);
        d.bytes.push_back(static_cast<uint8_t>(value));
        for (size_t i = 0; i < value; ++i) {
            d.bytes.push_back(static_cast<uint8_t>(i));
        }
    }
    REQUIRE(d.bytes.size() == total);
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

omgp::l3::StatusBlock ready() {
    omgp::l3::StatusBlock b{};
    b.state = omgp::STATE_READY;
    b.uptime_s = 1;
    return b;
}

IdentifyStep identify(uint16_t desc_len, uint16_t crc) {
    omgp::l3::IdentifyResp r{};
    r.major = 1;
    r.minor = 0;
    r.module_type = omgp::MODULE_TYPE_CODES[0];
    r.desc_len = desc_len;
    r.desc_crc = crc;
    return IdentifyStep{r};
}

// One slot on `kBp`, occupied (or not), answering IDENTIFY with `ids` in order (the last repeats)
// and every READ_DESC with `chunk`.
std::vector<L3Step> slot_script(uint32_t occupied, const std::vector<IdentifyStep>& ids,
                                const DescChunkStep& chunk) {
    std::vector<L3Step> s;
    s.push_back(L3Step::of(SlotMapStep{1, occupied, 0x01u}));
    s.push_back(L3Step::of(StatusStep{ready()}));
    for (const IdentifyStep& i : ids) {
        s.push_back(L3Step::of(i));
    }
    s.push_back(L3Step::of(chunk));
    return s;
}

// The READ_DESC requests the engine has addressed to `node`, and the offsets they asked for, in
// order, read from the transcript (T023) and the double's own decode of each request.
size_t read_desc_count(Rig& rig, uint8_t node) {
    return rig.transcript().count_for(omgp::OP_READ_DESC, node);
}

// The opcode of the first request to `node` issued after its n-th READ_DESC (1-based), or 0 if
// there is none yet.
uint8_t opcode_after_nth_read(Rig& rig, uint8_t node, size_t n) {
    size_t seen = 0;
    const std::vector<TranscriptEntry>& lines = rig.transcript().lines;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].node_id != node) {
            continue;
        }
        if (seen == n) {
            return lines[i].opcode;
        }
        if (lines[i].opcode == omgp::OP_READ_DESC) {
            ++seen;
        }
    }
    return 0;
}

} // namespace

// =================================================================================================
// An honest module
// =================================================================================================

TEST_CASE("#161: an honest module serves a 2048-byte descriptor in ceil(2048 / chunk) READ_DESCs, "
          "and the assembled blob's CRC is the one IDENTIFY advertised") {
    Rig rig;
    const Descriptor d = descriptor_of(omgp::LIMIT_max_descriptor_bytes);
    rig.install(kBp,
                slot_script(0x01u, {identify(static_cast<uint16_t>(d.bytes.size()), d.crc)},
                            DescChunkStep{d.bytes.data(), static_cast<uint16_t>(d.bytes.size())}));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  600u);
    const size_t want = (omgp::LIMIT_max_descriptor_bytes + kChunk - 1u) / kChunk;
    CHECK(read_desc_count(rig, kNode) == want);
    CHECK(want <= kBudget); // the margin §4's value is chosen against
    const omgp::core::NodeRecord& n = Bk::node(rig.engine(), kNode);
    REQUIRE(n.descriptor != nullptr);
    CHECK(omgp::l3::descriptor_crc(n.descriptor->blob, n.descriptor->len) == d.crc);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 0u);
}

// =================================================================================================
// The response rule: a violation is a module fault and ABORTS the read
// =================================================================================================

TEST_CASE("#161 (protocol-l3 §3.1): a READ_DESC answer at an offset other than the one asked is a "
          "module fault — the read is aborted, not re-asked at that offset") {
    // Below, above and beyond desc_len. "Below" needs a request past offset 0, so the first chunk
    // is honest and the SECOND is answered with the wrong offset
    // (MockL3Node::set_desc_offset_fault).
    const Descriptor d = descriptor_of(3u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    struct Variant {
        const char* name;
        uint16_t answered; // the offset the faulty answer carries
    };
    const Variant v =
        GENERATE(Variant{"below", 0u}, Variant{"above", static_cast<uint16_t>(2u * kChunk)},
                 Variant{"beyond desc_len", static_cast<uint16_t>(3u * kChunk + 10u)});
    INFO(v.name);
    Rig rig;
    rig.install(kBp,
                slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), len}));
    rig.node().set_desc_offset_fault(kBp, 1u, v.answered); // keyed by the bridge

    // The faulty answer is to the SECOND READ_DESC (at offset kChunk).
    rig.run_until([&] { return opcode_after_nth_read(rig, kNode, 2u) != 0u; }, 400u);
    // The next request to this node is IDENTIFY: the read was abandoned. Before #161 it was a
    // READ_DESC re-asking the same offset.
    CHECK(opcode_after_nth_read(rig, kNode, 2u) == omgp::OP_IDENTIFY);
}

TEST_CASE("#161 (protocol-l3 §3.1): an EMPTY READ_DESC answer while bytes remain is a module fault "
          "and aborts the read") {
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    // A blob of zero bytes behind an IDENTIFY that advertises `len`: every answer is len = 0.
    rig.install(kBp, slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), 0u}));
    rig.run_until([&] { return opcode_after_nth_read(rig, kNode, 1u) != 0u; }, 400u);
    CHECK(opcode_after_nth_read(rig, kNode, 1u) == omgp::OP_IDENTIFY);
}

TEST_CASE("#161: a read that reaches desc_len ends there — no READ_DESC is ever asked at offset "
          "desc_len, so the 'terminating empty reply' boundary is never a fault") {
    // protocol-l3 §3.1's non-empty rule applies "while bytes remain". This engine stops asking at
    // bytes_read == desc_len, so it never solicits the empty reply at all: the boundary holds by
    // construction, shown here by the request count and the absence of any fault.
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    rig.install(kBp,
                slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), len}));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    CHECK(read_desc_count(rig, kNode) == 2u);
    rig.run_superframes(20u);
    CHECK(read_desc_count(rig, kNode) == 2u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 0u);
}

// =================================================================================================
// The budget, descriptor-unreadable, and its report
// =================================================================================================

TEST_CASE("#161 (protocol-l3 §4): the READ_DESC budget — B requests leave the node still trying, "
          "the would-be B+1th makes it descriptor-unreadable instead, reported exactly once") {
    // #110 F8's livelock: a module answering every READ_DESC with len = 0. Each one is a fault that
    // aborts the read; the node is IDENTIFYed again and asked again. Before #161 that never ended.
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    rig.install(kBp, slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), 0u}));

    // B requests issued and answered: still trying, nothing reported.
    rig.run_until([&] { return read_desc_count(rig, kNode) == kBudget; }, 4000u);
    CHECK(rig.engine().discovery_state(kNode) != DiscoveryState::DescriptorUnreadable);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 0u);

    // The B+1th is never issued: the node becomes descriptor-unreadable in its place.
    rig.run_until(
        [&] { return rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u; }, 400u);
    CHECK(read_desc_count(rig, kNode) == kBudget);
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::DescriptorUnreadable);
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorUnreadable).ev.node_id == kNode);

    // And it stays there: no READ_DESC, no IDENTIFY, no second report, however long it runs.
    const size_t identifies = rig.transcript().count_for(omgp::OP_IDENTIFY, kNode);
    rig.run_superframes(100u);
    CHECK(read_desc_count(rig, kNode) == kBudget);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == identifies);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u);
}

TEST_CASE("#161 (protocol-l3 §4): READ_DESC refused ERR_BUSY for ever spends the same budget — "
          "the retried read ends descriptor-unreadable after B requests, not never") {
    // trunk §8 mandates ERR_BUSY for a bridge whose module bus is not ready, and a refused chunk
    // STALLS the read (NodeRecord::desc_stalled_superframe): it is retried by
    // retry_stalled_desc() through resume_desc_read(), not by the chunk ring. §4 budgets READ_DESC
    // requests per read, retries included ("128 leaves margin for retries"), so this path
    // reaches the same end as the empty-chunk livelock.
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    // READ_DESC has no step of its own class here, so every one falls to the wildcard ERROR;
    // IDENTIFY and the status poll keep their own steps.
    std::vector<L3Step> s;
    s.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x01u}));
    s.push_back(L3Step::of(StatusStep{ready()}));
    s.push_back(L3Step::of(identify(len, d.crc)));
    s.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY}));
    rig.install(kBp, s);

    // Amended at the #157 merge (maintainer ruling 2026-12-21: pre-spend the budget). trunk §7's
    // ERR_BUSY back-off now spaces these refused reads up to TRUNK_busy_backoff_ceiling_ms apart,
    // so spending all B of them takes ~B seconds of rig time — past tools/mutate.cfg's per-run
    // timeout. After the FIRST refused read, the node's per-attach count is set so that exactly
    // kTail requests remain. kTail spans the TRUNK_busy_budget busies before the back-off, the
    // doubling from TRUNK_busy_backoff_base_ms and requests at the ceiling, so the budget is
    // still spent THROUGH the back-off. Asserted: exactly kTail more requests, then
    // descriptor-unreadable, reported once, and nothing after.
    constexpr uint32_t kTail = 2u * omgp::TRUNK_busy_budget;
    static_assert(kTail < kBudget, "the tail must leave a pre-spent part");
    rig.run_until([&] { return read_desc_count(rig, kNode) == 1u; }, 4u * kBudget + 400u);
    omgp::core::NodeRecord& node = Bk::node(rig.engine(), kNode);
    REQUIRE(node.desc_requests == 1u); // the one refused read, charged by begin_desc_chunk()
    node.desc_requests = static_cast<uint16_t>(kBudget - kTail);
    const size_t before = read_desc_count(rig, kNode);

    // The rig's superframes are shorter than T_poll (measured ~1.52 ms); the horizon ASSUMES none
    // is shorter than T_poll / 2, hence the factor 2 per ceiling.
    const uint32_t ceiling_superframes =
        static_cast<uint32_t>((static_cast<uint64_t>(omgp::TRUNK_busy_backoff_ceiling_ms) * 1000u) /
                              omgp::TRUNK_T_poll_us);
    rig.run_until(
        [&] { return rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u; },
        4u * kBudget + 400u + kTail * (2u * ceiling_superframes + 1u));
    CHECK(read_desc_count(rig, kNode) - before == kTail);
    CHECK(rig.recorder().count(LifecycleKind::NodeBusyBackoff) == 1u); // the tail crossed it
    // One IDENTIFY: a refusal is not an abandoned read, so every request after the first was a
    // stalled-read retry.
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == 1u);
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::DescriptorUnreadable);
    const size_t at_end = read_desc_count(rig, kNode);
    rig.run_superframes(50u);
    CHECK(read_desc_count(rig, kNode) == at_end);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u);
}

TEST_CASE(
    "#161 (protocol-l3 §4): a desc_crc that changes without a re-insertion is a fault signal, "
    "reported once, and schedules ZERO further reads") {
    const Descriptor a = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(a.bytes.size());
    const uint16_t other_crc = static_cast<uint16_t>(a.crc ^ 0x5A5Au);
    Rig rig;
    // The first read faults (empty answer), so the node is IDENTIFYed again — and the second
    // IDENTIFY advertises a different desc_crc, with the slot never vacated in between.
    rig.install(kBp, slot_script(0x01u, {identify(len, a.crc), identify(len, other_crc)},
                                 DescChunkStep{a.bytes.data(), 0u}));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeDescriptorChanged) == 1u; },
                  600u);
    const size_t reads = read_desc_count(rig, kNode);
    CHECK(reads == 1u); // the first, faulted read; nothing for the new crc
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::DescriptorUnreadable);
    rig.run_superframes(100u);
    CHECK(read_desc_count(rig, kNode) == reads);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorChanged) == 1u);
}

TEST_CASE(
    "#161 (protocol-l3 §4): a detach then an attach resets the read state and permits exactly "
    "one full read; another attach with no detach starts no second read") {
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    rig.install(kBp, slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), 0u}));
    rig.run_until(
        [&] { return rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u; }, 4400u);

    // Physically removed...
    rig.install(kBp,
                slot_script(0x00u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), len}));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    CHECK(rig.engine().discovery_state(kNode) != DiscoveryState::DescriptorUnreadable);

    // ...and re-inserted, now serving honestly: one full read, from a fresh budget.
    const size_t before = read_desc_count(rig, kNode);
    rig.install(kBp,
                slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), len}));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    CHECK(read_desc_count(rig, kNode) - before == 2u);

    // The backplane reporting the slot occupied again, with no vacancy between, is not an attach.
    rig.install(kBp,
                slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), len}));
    rig.run_superframes(40u);
    CHECK(read_desc_count(rig, kNode) - before == 2u);
}

// =================================================================================================
// Rule 5
// =================================================================================================

TEST_CASE("CLAUDE.md rule 5: the read budget, its exhaustion and its report allocate nothing after "
          "init") {
    const Descriptor d = descriptor_of(2u * kChunk);
    const uint16_t len = static_cast<uint16_t>(d.bytes.size());
    Rig rig;
    rig.install(kBp, slot_script(0x01u, {identify(len, d.crc)}, DescChunkStep{d.bytes.data(), 0u}));
    // Get the node into its read before the guard opens.
    rig.run_until([&] { return read_desc_count(rig, kNode) >= 1u; }, 400u);
    rig.set_drain_each_step(false);
    rig.detach_transcript();
    rig.recorder().deliveries.reserve(rig.recorder().deliveries.size() + 256u);
    const int steps = static_cast<int>((static_cast<uint64_t>(kBudget) * 4u + 40u) *
                                       omgp::TRUNK_T_poll_us / byte_us());
    HEAP_FREE_SCOPE({
        for (int i = 0; i < steps; ++i) {
            rig.step_bare();
        }
        rig.engine().drain_callbacks(64);
    });
    // The guard would pass vacuously if nothing had happened.
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorUnreadable) == 1u);
}
