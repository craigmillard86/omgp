// Which bridged answer is EVIDENCE that a module is alive — #1350 (maintainer ruling 2026-12-22,
// docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core backlog", item 2), the allowlist in
// core/core_engine.cpp's classify_module_answer(). Driven against a real CoreEngine over the real
// link::Master it owns, answered by MockL3Node (research.md R-08) on a FakeClock: no hand-built
// frames on the wire, no wall clock (CLAUDE.md rule 3).
//
// trunk §8 is the section at issue: a backplane answers "the applicable protocol error ... on the
// module's behalf", so an ERROR frame reaching the host says nothing by itself about WHICH party
// produced it. Only a code that shows the module parsed the request — ERR_BAD_PAYLOAD,
// ERR_UNKNOWN_OPCODE, ERR_NOT_PERMITTED — is proof of life. ERR_INTERNAL and any code this build
// does not allocate are neutral; ERR_BUSY (trunk §8) and ERR_UNKNOWN_TARGET (protocol-l3 §3.1's
// "unknown param/channel", per-opcode) keep the readings they already had, and their cases stay
// where they are, in tests/unit/test_core_lifecycle.cpp.
//
// WHY THIS IS ITS OWN BINARY, rather than three more cases at the foot of test_core_lifecycle.cpp
// (which is where they were first written, commit aaa4b89):
//   * tools/mutate.sh dispatches its mutation ORACLE by test binary, and runs the binaries whose
//     test source the diff ADDS first, "because new source lines needed an oracle" (its own
//     comment). The classifier tables below assert one verdict per (TxKind, allocated ERROR code)
//     pair — classify_module_answer()'s whole input space for a well-formed ERROR answer — so any
//     change to WHICH codes the allowlist holds, or to whether it consults the request kind at
//     all, fails a row. That makes this the binary the gate should reach first and cheapest for
//     those lines (proved by construction over the table's inputs; it is NOT a claim about the
//     function's other arms: the decode-failure path has no row here, and the non-ERROR-opcode
//     path is the #1396 sweep's, further down). The per-kind half of the table was added at
//     review-fix(3): the first version drove every code through TxKind::EventDrain alone, and
//     the red-team pass at fcf73d8 showed a one-line narrowing of the allowlist to event drains
//     (its mutant M5) surviving all four core binaries.
//   * MEASURED, and the direct reason this file exists: test_core_lifecycle is the most expensive
//     oracle binary in the suite (1.006 s of this host's `ctest`, against test_core_events' 0.900 s
//     and a 5.08 s total over core/'s twelve), and under Mull's instrumented -O0 build it does not
//     finish inside tools/mutate.cfg's `timeout_ms` (20 s): CI runs 51128298656 and 51145428262
//     both logged `Original test failed (warmup run)` for it after 20.1 s, wrote no report, and so
//     counted four mutants this PR's own cases kill as unlabelled survivors. `timeout_ms` is a T3
//     constant and pipeline.sh's UNIT_TEST_FLOOR forbids buying time by executing fewer checks, so
//     the lever left is WHICH BINARY carries which cases. The cases here are the same cases, with
//     the same assertions, in a binary that costs ~0.03 s.
//   * What that does NOT fix, stated rather than left to be found (CLAUDE.md rule 11):
//     test_core_lifecycle's own warmup is still over `timeout_ms`, so a future diff that touches
//     it and core/ together is in the same position unless a cheaper added oracle kills its
//     mutants first. That is pre-existing (it predates #1350: the early stop in tools/mutate.sh
//     has simply never reached that binary before) and is filed, not fixed here.
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT.
//   * It is an oracle for the VERDICT classify_module_answer() returns per bridged ERROR code, and
//     for the two application-facing consequences that verdict has for a module the application
//     has already been told is OFFLINE: whether NodeRecovered is delivered, and what happens to the
//     module's failure run.
//   * Since review-fix(3) it is also an oracle for the VERDICT the ERR_UNKNOWN_TARGET per-opcode
//     switch returns, one row per kind — that falls out of a complete (kind, code) table, which is
//     what makes the allowlist's kind-independence falsifiable. #1350 changed none of that switch;
//     its CONSEQUENCES (which lifecycle event a module-absent reading delivers, and the failure
//     accounting behind it) stay tests/unit/test_core_lifecycle.cpp's.
//   * It is NOT an oracle for the ERR_BUSY budget or note_module_outcome() itself. Those are
//     tests/unit/test_core_busy_budget.cpp's and test_core_lifecycle.cpp's, and #1350 changed
//     neither.
//   * It is NOT a rig-level oracle. The scenario runner, VirtualTransport and the virtual rig are
//     F4's and do not exist (sim/, cli/, transport/ are empty); MockL3Node is a message-level
//     double, not a rig substitute (R-08). tests/scenarios/f3-bridged-error-not-alive.yaml carries
//     the same discriminating pair at rig level and is checked for SHAPE only today, as its own
//     header says.
//
// The rig, the recorder and the descriptor are tests/unit/test_core_lifecycle.cpp's, copied and
// cut down to what these cases drive, as every test_core_*.cpp file carries its own (each binary
// friends CoreEngineTestSeam on its own).
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"
#include "required_records.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::DiscoveryState;
using omgp::core::kModuleOfflineAfterSuspectUs;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp_test::DescChunkStep;
using omgp_test::ErrorStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

// The private state these cases read. CoreEngineTestSeam is forward-declared and friended by
// core_engine.hpp so a test can name it without a public setter existing; each test binary defines
// the accessors it needs. Nothing here pushes onto a delivery ring: every event below is produced
// by the production path from a scripted answer.
namespace omgp::core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static uint32_t superframe(CoreEngine& engine) {
        return engine.superframe_;
    }
    // trunk §7's one time-only module transition (SUSPECT -> OFFLINE), driven directly at an
    // EXACT instant. run_superframe() calls it once per superframe from open_superframe(), but
    // only on a call that actually opens one — which no test can place on a chosen microsecond,
    // since whether a superframe opens depends on what link::Master is doing. The cases below
    // cross it on purpose here; that the production path calls it at all is demonstrated by
    // `US5 AS4: the production superframe reaches NodeOffline on its own, with no seam` in
    // tests/unit/test_core_lifecycle.cpp, which never touches this accessor.
    static void tick_liveness(CoreEngine& engine, uint64_t now_us) {
        engine.tick_node_liveness(now_us);
    }
    // #1350: the request kinds classify_module_answer() takes, re-exported. TxKind is private to
    // CoreEngine and this struct is its friend, so a public alias here is how a case names one
    // without the enum becoming part of the engine's API.
    using TxKind = CoreEngine::TxKind;
    // #1350: classify_module_answer() by name, so a case can pin the classifier's verdict on a
    // frame the mock cannot script (an ERROR code this build does not allocate:
    // l3::encode_error_resp() refuses to emit one, by design) and for a request kind the mock
    // cannot aim at an already-OFFLINE module. `request_opcode` is the opcode of the request the
    // answer is judged against (#1367, #1396).
    static const char* classify(CoreEngine& engine, TxKind kind, uint8_t request_opcode,
                                const uint8_t* resp, size_t len) {
        engine.note_request_signature(request_opcode, nullptr, 0);
        switch (engine.classify_module_answer(kind, resp, len)) {
        case CoreEngine::ModuleEvidence::Alive:
            return "Alive";
        case CoreEngine::ModuleEvidence::Unreachable:
            return "Unreachable";
        case CoreEngine::ModuleEvidence::Inconclusive:
            return "Inconclusive";
        }
        return "?";
    }
    // #1367: one GET_EVENT to (addr, node) concluded with `msg` as its answer: the state
    // begin_request() leaves and the call link::Master's terminal event makes. For the answers the
    // mock cannot build, whose flags always conform.
    static void answer_get_event(CoreEngine& engine, uint8_t addr, uint8_t node, const uint8_t* msg,
                                 size_t len) {
        open_get_event(engine, addr, node);
        omgp::link::MasterEvent ev{};
        ev.kind = omgp::link::MasterEvent::Answered;
        ev.response.src = addr;
        ev.response.dst = omgp::ADDR_host;
        ev.response.response = true;
        ev.response.payload = msg;
        ev.response.len = static_cast<uint8_t>(len);
        engine.complete_request(ev, engine.tx_issued_us_);
    }
    // #1396: one GET_EVENT to (addr, node) that nothing answered, after link::Master's retries.
    static void silent_get_event(CoreEngine& engine, uint8_t addr, uint8_t node) {
        open_get_event(engine, addr, node);
        omgp::link::MasterEvent ev{};
        ev.kind = omgp::link::MasterEvent::Failed;
        ev.reason = omgp::link::MasterEvent::Timeout;
        engine.complete_request(ev, engine.tx_issued_us_);
    }

  private:
    static void open_get_event(CoreEngine& engine, uint8_t addr, uint8_t node) {
        engine.tx_kind_ = CoreEngine::TxKind::EventDrain;
        engine.tx_addr_ = addr;
        engine.tx_node_ = node;
        engine.note_request_signature(OP_GET_EVENT, nullptr, 0);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// The lowest code ERROR_CODES does not allocate, derived so allocating it in the YAML moves the
// cases that use it on instead of silently testing a known code.
uint8_t lowest_unallocated_error_code() {
    uint8_t unallocated = 0;
    for (unsigned c = 1u; c <= 0xFFu && unallocated == 0u; ++c) {
        bool known = false;
        for (const uint8_t k : omgp::ERROR_CODES) {
            known = known || k == static_cast<uint8_t>(c);
        }
        if (!known) {
            unallocated = static_cast<uint8_t>(c);
        }
    }
    REQUIRE(unallocated != 0u);
    return unallocated;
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

// --- the rig ------------------------------------------------------------------------------------
//
// ONE MODULE PER BACKPLANE, for the reason contracts/mock-l3-node.md gives: a module is addressed
// through its backplane's own trunk address, so two modules behind one backplane share one script
// and no case could then say which of them answered.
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
    // (events here) falls back to this wildcard once it has been consumed, for ever —
    // contracts/mock-l3-node.md's "a wildcard is the NODE's disposition". That is how a module
    // stops answering while its slot stays occupied and its backplane stays healthy at L2.
    //
    // Its status block reports a standing event_pending, which is what keeps the engine addressing
    // GET_EVENTs to the slot (FR-015) — the request these cases count, because GET_EVENT names no
    // parameter and no channel and so has only trunk §8's reading of ERR_UNKNOWN_TARGET available
    // to it (tests/unit/test_core_lifecycle.cpp's header note states the divergence in full).
    void arm_bridged_error(uint8_t addr, uint8_t code) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{1, 0x01u, 0x00u}));
        steps.push_back(L3Step::of(StatusStep{ready_status(1)}));
        steps.push_back(L3Step::of(ErrorStep{code}));
        node_.set_script(addr, steps.data(), steps.size());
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
        engine_->drain_callbacks();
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
    Recorder& recorder() {
        return recorder_;
    }

  private:
    static constexpr uint64_t kStallSteps = 1200;

    // `event_pending` is what makes the engine address GET_EVENTs to this backplane's slot at all
    // (spec FR-015/FR-002: one EventDrainItem per poll that reports a NONZERO count), which is the
    // module-addressed traffic these cases are counted from. Zero everywhere else, so a case that
    // does not want background module traffic gets none.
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
};

// A module taken to a delivered NodeOffline by its backplane disowning the slot, then answered on
// every further GET_EVENT with ERROR/`code`. Returns the module's id.
//
// The dwell is crossed through the tick_liveness SEAM, at the exact instant it expires, rather
// than by running the engine for a second of simulated time. What these two cases are an oracle
// for is what a LATER bridged answer does to a NodeOffline the application has already been told
// about, so the PRECONDITION they need is a delivered NodeOffline and nothing else, and it is
// REQUIREd below either way. That the production superframe reaches NodeOffline on its own, with
// no seam, is DEMONSTRATED BY the `US5 AS4: the production superframe reaches NodeOffline on its
// own, with no seam` case in tests/unit/test_core_lifecycle.cpp, which is written for exactly that
// and touches no accessor; the exact-instant boundary is that file's `US5 AS4: a SUSPECT module is
// reported NodeOffline after exactly TRUNK_offline_after_suspect_ms`, whose idiom this is.
uint8_t offline_then_answered_with(Rig& rig, uint8_t code) {
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET); // the module dies
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    const uint64_t since = Bk::node(rig.engine(), node).suspect_since_us;
    REQUIRE(since != 0u);
    // trunk §7's dwell, expired to the microsecond. tick_node_liveness() stamps nothing from the
    // instant it is handed, so the rig's own clock — which the drains below go on advancing from
    // where it stands — is left consistent; an already-offline node is skipped by that same
    // function, so no later tick re-reports it either (asserted by both callers).
    Bk::tick_liveness(rig.engine(), since + kModuleOfflineAfterSuspectUs);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
    rig.arm_bridged_error(bp, code);
    return node;
}

} // namespace

TEST_CASE(
    "#1350: a bridged ERR_INTERNAL never reverses a delivered NodeOffline — trunk §8 lets the "
    "backplane send it on the module's behalf") {
    Rig rig;
    const uint8_t node = offline_then_answered_with(rig, omgp::ERR_INTERNAL);
    const uint8_t failures_before = Bk::node(rig.engine(), node).consecutive_failures;
    for (unsigned i = 0; i < 2u * omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
    CHECK(Bk::node(rig.engine(), node).offline);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
    // Neutral, not a failure either: the run stands exactly where it stood.
    CHECK(static_cast<unsigned>(Bk::node(rig.engine(), node).consecutive_failures) ==
          static_cast<unsigned>(failures_before));
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
}

TEST_CASE("#1350: a bridged ERR_BAD_PAYLOAD from the same offline module IS proof of life — "
          "reported NodeRecovered once, its run cleared") {
    // The discriminating twin of the case above: the byte-identical shape, one payload byte
    // apart, reaching the opposite state.
    Rig rig;
    const uint8_t node = offline_then_answered_with(rig, omgp::ERR_BAD_PAYLOAD);
    rig.module_drain_transaction(node);
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u);
    CHECK_FALSE(Bk::node(rig.engine(), node).offline);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u); // once, not once per answer
}

TEST_CASE("#1350 (CLAUDE.md rule 7): the classifier's verdict per bridged ERROR code, including a "
          "code this build does not allocate") {
    Rig rig;
    const uint8_t node = omgp::ADDR_module_min;
    const uint8_t unallocated = lowest_unallocated_error_code();
    struct Row {
        uint8_t code;
        const char* expect;
    };
    const Row rows[] = {
        {omgp::ERR_BAD_PAYLOAD, "Alive"},
        {omgp::ERR_UNKNOWN_OPCODE, "Alive"},
        {omgp::ERR_NOT_PERMITTED, "Alive"},
        {omgp::ERR_INTERNAL, "Inconclusive"},
        {omgp::ERR_BUSY, "Inconclusive"},
        {omgp::ERR_UNKNOWN_TARGET, "Unreachable"}, // GET_EVENT: trunk §8's reading only
        {unallocated, "Inconclusive"},
    };
    for (const Row& r : rows) {
        INFO("code 0x" << std::hex << static_cast<unsigned>(r.code));
        // A whole L3 message, header + one code byte, in a heap buffer sized EXACTLY, so an
        // over-read is an ASan finding rather than a silent pass.
        const std::vector<uint8_t> msg = {omgp::OP_ERROR, node, 0x00u, 0x03u, 0x01u, r.code};
        std::unique_ptr<uint8_t[]> exact(new uint8_t[msg.size()]);
        std::memcpy(exact.get(), msg.data(), msg.size());
        CHECK(std::string(Bk::classify(rig.engine(), Bk::TxKind::EventDrain, omgp::OP_GET_EVENT,
                                       exact.get(), msg.size())) == r.expect);
    }
}

TEST_CASE("#1350: the allowlist does not consult the request kind — one verdict per (TxKind, "
          "allocated ERROR code), so narrowing it to one kind of request fails a row") {
    // WHY: the allowlist at core/core_engine.cpp:3926 sits ABOVE the per-opcode
    // ERR_UNKNOWN_TARGET switch and reads only err.code, so a module that answers SET_PARAM,
    // SELECT_CHANNEL or IDENTIFY with ERR_BAD_PAYLOAD/ERR_UNKNOWN_OPCODE/ERR_NOT_PERMITTED is
    // proof of life exactly as a GET_EVENT answer is. The case above drives every code through
    // TxKind::EventDrain only, so a one-line narrowing of the allowlist to event drains — e.g.
    // `kind == TxKind::EventDrain && (err.code == ...)` — left every case in core/ green (found
    // by the red-team pass at fcf73d8, mutant M5). Then a module refusing every parameter write
    // it is sent would keep a failure run the allowlist exists to clear, and could be carried to
    // SUSPECT and OFFLINE while answering: the very false positive the arm prevents. Each row
    // below is one (kind, code) pair of classify_module_answer()'s whole input space for a
    // well-formed ERROR answer.
    Rig rig;
    const uint8_t node = omgp::ADDR_module_min;
    const uint8_t unallocated = lowest_unallocated_error_code();
    struct KindRow {
        Bk::TxKind kind;
        const char* name;
        uint8_t request_opcode; // what begin_request() sends for this kind (None sends nothing)
        // ERR_UNKNOWN_TARGET is the ONE code whose verdict depends on the request (trunk §8 vs
        // protocol-l3 §3.1's "unknown param/channel"); every other column is the same for every
        // kind, which is the property this case pins.
        const char* unknown_target;
        // False for the four kinds complete_request() never routes here (node_index() is
        // kNoNodeIndex for a backplane address, so a status poll, slot map or probe answer never
        // reaches the classifier). Their rows record only that the allowlist ignores the kind;
        // no application-visible behaviour depends on them.
        bool module_addressed;
    };
    // Named one by one rather than iterated over an integer range: TxKind has no sentinel, so a
    // kind added to the enum has to be added here by hand — the same reason the classifier's own
    // switch lists all ten instead of defaulting.
    const KindRow kinds[] = {
        {Bk::TxKind::None, "None", 0x00u, "Inconclusive", false},
        {Bk::TxKind::StatusPoll, "StatusPoll", omgp::OP_GET_STATUS, "Inconclusive", false},
        {Bk::TxKind::SlotMap, "SlotMap", omgp::OP_BP_SLOT_MAP, "Inconclusive", false},
        {Bk::TxKind::Probe, "Probe", omgp::OP_PING, "Inconclusive", false},
        {Bk::TxKind::Identify, "Identify", omgp::OP_IDENTIFY, "Unreachable", true},
        {Bk::TxKind::ReadDesc, "ReadDesc", omgp::OP_READ_DESC, "Unreachable", true},
        {Bk::TxKind::EventDrain, "EventDrain", omgp::OP_GET_EVENT, "Unreachable", true},
        {Bk::TxKind::ParamSet, "ParamSet", omgp::OP_SET_PARAM, "Inconclusive", true},
        {Bk::TxKind::ParamGet, "ParamGet", omgp::OP_GET_PARAM, "Inconclusive", true},
        {Bk::TxKind::SelectChannel, "SelectChannel", omgp::OP_SELECT_CHANNEL, "Inconclusive", true},
    };
    struct CodeRow {
        uint8_t code;
        const char* expect; // nullptr: the per-kind column above answers for this code
    };
    const CodeRow codes[] = {
        {omgp::ERR_BAD_PAYLOAD, "Alive"},     // the allowlist, whatever was asked
        {omgp::ERR_UNKNOWN_OPCODE, "Alive"},  //
        {omgp::ERR_NOT_PERMITTED, "Alive"},   //
        {omgp::ERR_INTERNAL, "Inconclusive"}, // trunk §8: either party may have sent it
        {omgp::ERR_BUSY, "Inconclusive"},     // trunk §8: the bridge answered, not the module
        {omgp::ERR_UNKNOWN_TARGET, nullptr},  // the one per-kind code
        {unallocated, "Inconclusive"},        // CLAUDE.md rule 7
    };
    unsigned module_addressed_alive = 0;
    for (const KindRow& k : kinds) {
        for (const CodeRow& c : codes) {
            const char* expect = c.expect == nullptr ? k.unknown_target : c.expect;
            INFO("kind " << k.name << ", code 0x" << std::hex << static_cast<unsigned>(c.code));
            // A whole L3 message, header + one code byte, in a heap buffer sized EXACTLY, so an
            // over-read is an ASan finding rather than a silent pass.
            const std::vector<uint8_t> msg = {omgp::OP_ERROR, node, 0x00u, 0x03u, 0x01u, c.code};
            std::unique_ptr<uint8_t[]> exact(new uint8_t[msg.size()]);
            std::memcpy(exact.get(), msg.data(), msg.size());
            CHECK(std::string(Bk::classify(rig.engine(), k.kind, k.request_opcode, exact.get(),
                                           msg.size())) == expect);
            if (k.module_addressed && std::string(expect) == "Alive") {
                ++module_addressed_alive;
            }
        }
    }
    // The rows that carry the property: three allowlisted codes for each of the six
    // module-addressed kinds. A narrowing that leaves fewer of them Alive fails above; this
    // counts that the table still ASKS for all eighteen.
    CHECK(module_addressed_alive == 18u);
}

// =================================================================================================
// #1367: protocol-l3 §3.1's response/error-flag rules at the classifier. A message with bit0 clear
// "is not a response and is not read as an answer", and one carrying the request's own opcode with
// bit1 set is malformed. Neither proves the module alive, nor absent.
// =================================================================================================

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): the classifier's verdict per flags byte — a "
          "message that is not an answer is Inconclusive for every module-addressed request") {
    const uint8_t rsp = omgp::FLAG_response;
    const uint8_t err = omgp::FLAG_error;
    const uint8_t both = static_cast<uint8_t>(rsp | err);
    struct Request {
        Bk::TxKind kind;
        const char* name;
        uint8_t opcode;
        const char* unknown_target; // the per-request reading of ERR_UNKNOWN_TARGET, unchanged
    };
    const Request requests[] = {
        {Bk::TxKind::Identify, "Identify", omgp::OP_IDENTIFY, "Unreachable"},
        {Bk::TxKind::ReadDesc, "ReadDesc", omgp::OP_READ_DESC, "Unreachable"},
        {Bk::TxKind::EventDrain, "EventDrain", omgp::OP_GET_EVENT, "Unreachable"},
        {Bk::TxKind::ParamSet, "ParamSet", omgp::OP_SET_PARAM, "Inconclusive"},
        {Bk::TxKind::ParamGet, "ParamGet", omgp::OP_GET_PARAM, "Inconclusive"},
        {Bk::TxKind::SelectChannel, "SelectChannel", omgp::OP_SELECT_CHANNEL, "Inconclusive"},
    };
    const uint8_t not_a_response[] = {0x00u, err, 0xFEu};
    Rig rig;
    const uint8_t node = omgp::ADDR_module_min;
    for (const Request& r : requests) {
        auto verdict = [&](uint8_t opcode, uint8_t flags, const std::vector<uint8_t>& payload) {
            std::vector<uint8_t> msg = {opcode, node, 0x00u, flags,
                                        static_cast<uint8_t>(payload.size())};
            msg.insert(msg.end(), payload.begin(), payload.end());
            // Sized EXACTLY, so an over-read is an ASan finding rather than a silent pass.
            std::unique_ptr<uint8_t[]> exact(new uint8_t[msg.size()]);
            std::memcpy(exact.get(), msg.data(), msg.size());
            return std::string(
                Bk::classify(rig.engine(), r.kind, r.opcode, exact.get(), msg.size()));
        };
        const std::vector<uint8_t> alive_code = {omgp::ERR_BAD_PAYLOAD};
        const std::vector<uint8_t> absent_code = {omgp::ERR_UNKNOWN_TARGET};
        for (const uint8_t flags : not_a_response) {
            INFO("request " << r.name << ", flags " << static_cast<unsigned>(flags));
            CHECK(verdict(r.opcode, flags, {}) == "Inconclusive");
            CHECK(verdict(0xFEu, flags, {}) == "Inconclusive");
            CHECK(verdict(omgp::OP_ERROR, flags, alive_code) == "Inconclusive");
            CHECK(verdict(omgp::OP_ERROR, flags, absent_code) == "Inconclusive");
        }
        for (const uint8_t flags : {both, uint8_t{0xFFu}}) {
            INFO("request " << r.name << ", MALFORMED flags " << static_cast<unsigned>(flags));
            CHECK(verdict(r.opcode, flags, {}) == "Inconclusive");
        }
        // CONTROLS: the same bytes as conforming answers. The classifier reads the opcode, not the
        // payload, so an empty one stands for every success payload.
        for (const uint8_t flags : {rsp, uint8_t{0xFDu}}) {
            INFO("CONTROL: request " << r.name << ", flags " << static_cast<unsigned>(flags));
            CHECK(verdict(r.opcode, flags, {}) == "Alive");
            // "Alive" until #1396: an answer to some other request proves nothing about this one.
            CHECK(verdict(0xFEu, flags, {}) == "Inconclusive");
        }
        for (const uint8_t flags : {rsp, both, uint8_t{0xFDu}, uint8_t{0xFFu}}) {
            INFO("CONTROL: request " << r.name << ", ERROR flags " << static_cast<unsigned>(flags));
            CHECK(verdict(omgp::OP_ERROR, flags, alive_code) == "Alive");
            CHECK(verdict(omgp::OP_ERROR, flags, absent_code) == r.unknown_target);
            CHECK(verdict(omgp::OP_ERROR, flags, {lowest_unallocated_error_code()}) ==
                  "Inconclusive");
            CHECK(verdict(omgp::OP_ERROR, flags,
                          std::vector<uint8_t>(omgp::LIMIT_error_detail_max + 2u,
                                               omgp::ERR_BAD_PAYLOAD)) == "Inconclusive");
        }
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a message that is not an answer revives no "
          "delivered NodeOffline and clears no failure run; the conforming twin does") {
    const uint8_t rsp = omgp::FLAG_response;
    const uint8_t err = omgp::FLAG_error;
    const uint8_t both = static_cast<uint8_t>(rsp | err);
    struct Shape {
        const char* what;
        uint8_t opcode;
        uint8_t flags;
        uint8_t control_flags;
        std::vector<uint8_t> payload;
    };
    const std::vector<uint8_t> empty_queue = {omgp::EVT_NONE, 0x00u};
    const Shape shapes[] = {
        {"an ERROR with bit1 only", omgp::OP_ERROR, err, both, {omgp::ERR_BAD_PAYLOAD}},
        {"an event with neither bit", omgp::OP_GET_EVENT, 0x00u, rsp, empty_queue},
        {"MALFORMED: an event with both bits", omgp::OP_GET_EVENT, both, rsp, empty_queue},
    };
    for (const Shape& s : shapes) {
        CAPTURE(s.what);
        Rig rig;
        const uint8_t node = offline_then_answered_with(rig, omgp::ERR_INTERNAL); // neutral
        const unsigned failures = Bk::node(rig.engine(), node).consecutive_failures;
        std::vector<uint8_t> msg = {s.opcode, node, 0x00u, s.flags,
                                    static_cast<uint8_t>(s.payload.size())};
        msg.insert(msg.end(), s.payload.begin(), s.payload.end());
        Bk::answer_get_event(rig.engine(), omgp::ADDR_backplane_min, node, msg.data(), msg.size());
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
        CHECK(Bk::node(rig.engine(), node).offline);
        CHECK(Bk::node(rig.engine(), node).consecutive_failures == failures);

        msg[3] = s.control_flags;
        Bk::answer_get_event(rig.engine(), omgp::ADDR_backplane_min, node, msg.data(), msg.size());
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u);
        CHECK_FALSE(Bk::node(rig.engine(), node).offline);
        CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);
    }
}

// =================================================================================================
// #1396: an answer proves the module alive only under the opcode of the request it answers.
// protocol-l3 §3.1 defines each response format for its own opcode, so any other opcode but ERROR
// is no conforming answer to this request: evidence of nothing (CLAUDE.md rule 7), not of absence.
// =================================================================================================

TEST_CASE("#1396 (protocol-l3 §3/§3.1): of the 256 opcodes an answer can carry, only the request's "
          "own and ERROR are evidence, for every module-addressed request") {
    struct Request {
        Bk::TxKind kind;
        const char* name;
        uint8_t opcode;
        const char* unknown_target; // ERR_UNKNOWN_TARGET's per-request reading (#1350), unchanged
    };
    const Request requests[] = {
        {Bk::TxKind::Identify, "Identify", omgp::OP_IDENTIFY, "Unreachable"},
        {Bk::TxKind::ReadDesc, "ReadDesc", omgp::OP_READ_DESC, "Unreachable"},
        {Bk::TxKind::EventDrain, "EventDrain", omgp::OP_GET_EVENT, "Unreachable"},
        {Bk::TxKind::ParamSet, "ParamSet", omgp::OP_SET_PARAM, "Inconclusive"},
        {Bk::TxKind::ParamGet, "ParamGet", omgp::OP_GET_PARAM, "Inconclusive"},
        {Bk::TxKind::SelectChannel, "SelectChannel", omgp::OP_SELECT_CHANNEL, "Inconclusive"},
    };
    // An empty body, and one byte an ERROR reads as its code. The bytes are the same for all 256
    // opcodes, so the opcode alone decides.
    const std::vector<uint8_t> payloads[] = {
        {}, {omgp::ERR_BAD_PAYLOAD}, {omgp::ERR_UNKNOWN_TARGET}};
    // 0xFD: every reserved flag bit set as well. They are ignored (protocol-l3 §3, rule 7).
    const uint8_t flag_bytes[] = {omgp::FLAG_response, 0xFDu};
    const uint8_t node = omgp::ADDR_module_min;
    Rig rig;
    for (const Request& r : requests) {
        for (const uint8_t flags : flag_bytes) {
            for (const std::vector<uint8_t>& payload : payloads) {
                for (unsigned op = 0; op <= 0xFFu; ++op) {
                    std::string expect = "Inconclusive";
                    if (op == r.opcode) {
                        expect = "Alive";
                    } else if (op == omgp::OP_ERROR && !payload.empty()) {
                        expect = payload[0] == omgp::ERR_BAD_PAYLOAD ? "Alive" : r.unknown_target;
                    }
                    std::vector<uint8_t> msg = {static_cast<uint8_t>(op), node, 0x00u, flags,
                                                static_cast<uint8_t>(payload.size())};
                    msg.insert(msg.end(), payload.begin(), payload.end());
                    // Sized EXACTLY, so an over-read is an ASan finding, not a silent pass.
                    std::unique_ptr<uint8_t[]> exact(new uint8_t[msg.size()]);
                    std::memcpy(exact.get(), msg.data(), msg.size());
                    INFO("request " << r.name << ", answer opcode " << op << ", flags "
                                    << static_cast<unsigned>(flags) << ", payload bytes "
                                    << payload.size());
                    CHECK(std::string(Bk::classify(rig.engine(), r.kind, r.opcode, exact.get(),
                                                   msg.size())) == expect);
                }
            }
        }
    }
}

TEST_CASE("#1396 (protocol-l3 §3.1, trunk §7/§8): an answer under another request's opcode revives "
          "no delivered NodeOffline, moves no failure run and drops no held silence; the same "
          "bytes under GET_EVENT do") {
    // Opcodes of other requests, and one this build does not allocate. The body is a valid
    // empty-queue GET_EVENT answer throughout, so only the opcode byte differs.
    const uint8_t foreign[] = {omgp::OP_IDENTIFY, omgp::OP_GET_STATUS, omgp::OP_SET_PARAM,
                               omgp::OP_PING, 0xFEu};
    const uint8_t bp = omgp::ADDR_backplane_min;
    for (const uint8_t opcode : foreign) {
        INFO("answer opcode " << static_cast<unsigned>(opcode));
        Rig rig;
        const uint8_t node = offline_then_answered_with(rig, omgp::ERR_INTERNAL); // neutral
        const unsigned failures = Bk::node(rig.engine(), node).consecutive_failures;
        REQUIRE(failures >= omgp::TRUNK_suspect_after_failures);
        // A silence held for its bracket: the backplane's own next outcome is to decide it.
        Bk::silent_get_event(rig.engine(), bp, node);
        REQUIRE(Bk::node(rig.engine(), node).silence_unattributed);

        std::vector<uint8_t> msg = {opcode, node,           0x00u, omgp::FLAG_response,
                                    0x02u,  omgp::EVT_NONE, 0x00u};
        for (unsigned i = 0; i < 2u * omgp::TRUNK_suspect_after_failures; ++i) {
            Bk::answer_get_event(rig.engine(), bp, node, msg.data(), msg.size());
        }
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
        CHECK(Bk::node(rig.engine(), node).offline);
        CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
        CHECK(Bk::node(rig.engine(), node).consecutive_failures == failures);
        CHECK(Bk::node(rig.engine(), node).silence_unattributed);
        CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
        CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);

        // CONTROL: one byte apart, the module's own answer to this very request.
        msg[0] = omgp::OP_GET_EVENT;
        Bk::answer_get_event(rig.engine(), bp, node, msg.data(), msg.size());
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u);
        CHECK_FALSE(Bk::node(rig.engine(), node).offline);
        CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);
        CHECK_FALSE(Bk::node(rig.engine(), node).silence_unattributed);
    }
}
