// The application always knows which nodes are live — spec 003 User Story 5 (tasks.md T041,
// made to pass by T042 and T043 in the same PR). Driven against a real CoreEngine over the real
// link::Master and link::HealthTracker it owns, answered by MockL3Node (research.md R-08) on a
// FakeClock: no hand-built frames, no wall clock (CLAUDE.md rule 3).
// trunk §7: the retry/timeout rules and the ENROLLED/SUSPECT/OFFLINE lifecycle this file forwards
// stay inside link::HealthTracker, which this file never reaches past (core/ sees no frame byte);
// §6 is the superframe whose polls and demand slots produce the outcomes below; §5 is why a module
// address never appears at L2 at all, and therefore why module liveness is DERIVED here rather
// than forwarded; §8 is what a backplane answers on an unanswering slot's behalf.
// protocol-l3 §3.1 (SET_PARAM/GET_PARAM and the ERROR response the backplane bridges back),
// §3.3 (the status block each poll carries).
// Spec: spec.md US5 Acceptance Scenarios 1-6, FR-017 (presence transitions reported), FR-022
// (each health transition its own event, separate from a slot-reported presence change), FR-018
// (all time from the harness's own source), FR-021 (callbacks never fire from run_superframe());
// data-model.md §3 (NodeRecord's liveness fields), §4 (BackplaneRecord::enrolled), §7
// (LifecycleKind), §8a (the pending-delivery rings); research.md R-03 (forwarded backplane health
// vs. derived module liveness) and R-04 (pending rings, not inline calls);
// contracts/core-cpp.md §Engine (`on_notice` override, `drain_callbacks()`,
// `reconcile_slot_map()`); contracts/mock-l3-node.md (SilenceStep / ErrorStep);
// quickstart.md §7 (this binary's own expected output).
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT (CLAUDE.md rule 11).
//   * It is an oracle for the APPLICATION-FACING lifecycle stream: which LifecycleKind arrives,
//     how many times, carrying which node_id, and in what order relative to the others. Every
//     expectation is stated against a generated symbol (TRUNK_suspect_after_failures,
//     TRUNK_offline_after_suspect_ms via omgp::core::kModuleOfflineAfterSuspectUs,
//     TRUNK_T_poll_us) and never as a literal count or period (rule 4).
//   * It is NOT a second oracle for link::HealthTracker's own state machine. trunk §6/§7's
//     transition table, the declare and clear rules and the SC-006 "exactly one notice per
//     transition" guarantee are feature 002's, pinned by tests/unit/test_link_health.cpp and
//     tests/unit/test_link_busfault.cpp. What the AS6 cases below assert is that core/ FORWARDS
//     what the tracker announces, 1:1 and once each (R-03).
//   * THE ONE PLACE THE ACCEPTANCE CRITERIA AND THE AVAILABLE INSTRUMENT DIVERGE, stated rather
//     than papered over (it is in the PR body too). AS4 asks for "a module that stops answering
//     its status polls" while its slot stays occupied. MockL3Node scripts one trunk ADDRESS, not
//     one slot (set_script() takes `node < kAddrCount`), and SilenceStep is a node-wide wildcard,
//     so a SilenceStep in a backplane's script silences that backplane's own polls too — which is
//     AS6, a different scenario. trunk §8 also forbids the behaviour it would model: a backplane
//     "MUST begin its response within T_turn ... with the module's reply if it is ready, otherwise
//     ERR_BUSY ... or ERR_UNKNOWN_TARGET for a slot with no live module", and "MUST NOT stall the
//     trunk" (CLAUDE.md rule 6). So the unanswering module is scripted the way trunk §8 says a
//     real one appears — its backplane answers ERR_UNKNOWN_TARGET on its behalf, for ever — and
//     that is the module-addressed FAILURE the AS4 cases count. The same divergence, for the same
//     reason, is recorded in tests/unit/test_core_discovery.cpp's own header note 1. A genuine
//     trunk-level timeout for a module-addressed request IS exercised too (by a silent backplane),
//     but there it is inseparable from the backplane's own L2 failure, which is the cascade case,
//     not AS4.
//   * WHICH REQUEST the AS4 failures are counted from, and why it is not a parameter operation.
//     `protocol/omgp-protocol.yaml` defines ERR_UNKNOWN_TARGET (0x03) as "unknown param/channel",
//     so for a GET_PARAM or SET_PARAM that answer is AMBIGUOUS — it is equally a live module
//     declining a parameter it never declared, which is evidence of life, and core/ validates
//     neither param_id nor scope against the descriptor. The failure cases therefore drive
//     GET_EVENT (Rig::module_drain_transaction()), which names no parameter and no channel and so
//     has only trunk §8's reading available to it; the ambiguous shape has a case of its own
//     (`US5 AS4: a module-addressed ERR_UNKNOWN_TARGET to a PARAMETER operation ...`). Recovery is
//     still driven by a parameter operation (Rig::module_transaction()), where a GetParamResp is
//     an answer only the module could have produced.
//   * It is NOT a rig-level oracle. The scenario runner, VirtualTransport and the virtual rig are
//     F4's and do not exist (sim/, cli/, transport/ are empty); MockL3Node is a message-level
//     double, not a rig substitute (R-08). Rig-level evidence for User Story 5 is owed when F4
//     lands; the scenario YAML that is committed for it — tests/scenarios/f3-settle-timeout.yaml,
//     and f3-bridged-error-not-alive.yaml for the #1350 ERROR allowlist, whose cases are
//     tests/unit/test_core_evidence.cpp's — is checked for SHAPE only today, and says so in its
//     own header.
//   * "No callback fires from inside run_superframe()" is PROVED BY CONSTRUCTION only for the
//     ring mechanism (data-model.md §8a: drain_callbacks() holds the only two call sites). That no
//     producer bypasses it is DEMONSTRATED BY `FR-021: ...` below over the superframes that
//     produce every kind this file covers — a control over the current contents of core/, not a
//     guarantee about code not yet written.
//   * "on_notice() re-enters no HealthTracker method" (link/health.hpp:25-31) is PROVED BY
//     CONSTRUCTION from the body, which names no member of health_. It is additionally
//     DEMONSTRATED, indirectly, by the AS6 cases: every notice there is delivered from inside
//     health_.on_result() / health_.tick(), and the tracker's own SC-006 counts (each transition
//     reported exactly once) are asserted on the far side of that re-entrant call. No spy is
//     possible — link::HealthTracker is a concrete type the engine owns by value, with no virtual
//     surface to intercept.
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"
#include "required_records.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::CoreStatus;
using omgp::core::DiscoveryState;
using omgp::core::kModuleOfflineAfterSuspectUs;
using omgp::core::kUnreachableTurnSuperframes;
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
// the accessors it needs. Every event a case below asserts on is produced by the production path
// from a scripted answer or from a real link::Notice; the one ring writer, fill_lifecycle(), pushes
// only filler, to create #1066's full-ring precondition.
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
    // #1066's precondition — a FULL §8a lifecycle ring at the moment a health transition is
    // reported — made reachable without an application having to fall ~LIMIT_max_nodes deliveries
    // behind through real traffic. The ONE seam in this file that pushes onto a delivery ring, and
    // it pushes only filler (kFillerNodeId, a value no module address takes) so a case can tell the
    // filler apart from anything the production path reports. Returns how many it pushed.
    static constexpr uint8_t kFillerNodeId = 0xFE;
    // #1113: a module at a CHOSEN id, which discovery alone cannot place in this binary. R-06
    // assigns the first FREE id (reconcile_slot_map()'s first-fit scan reads one field, `in_use`),
    // so the only way a case can put a module on ADDR_module_max — the one record a walk that
    // stops one short of the range's end never visits — is to spend the ids below it first, and
    // doing that through discovery would mean scripting the whole 112-id pool. This reserves ONE
    // such id and nothing else: Discovered is what keeps the reserved record inert (nothing owes it
    // an IDENTIFY — scan_identify() takes Undiscovered and Identifying only; its backplane_addr
    // stays NodeRecord's own "no backplane" 0 sentinel, so no per-backplane cascade selects it;
    // both report pairs stay clear, so it owes no health report and reoffer_node_health() skips it
    // on the comparison alone). It is not a node-state API: the module the case then asserts on is
    // discovered, degraded, refused and re-offered entirely by the production path.
    static void reserve_id(CoreEngine& engine, uint8_t node_id) {
        NodeRecord& record = engine.nodes_[CoreEngine::node_index(node_id)];
        record.in_use = true;
        record.discovery = DiscoveryState::Discovered;
    }
    // #1352: one event drain queued for `node_id`, as a status poll reporting a count would leave
    // it (FR-015) — the flag that stops a second poll queuing another included. A seam because the
    // backplane whose poll would do it is the one that is down.
    static bool push_event(CoreEngine& engine, uint8_t node_id) {
        EventDrainItem item{};
        item.node_id = node_id;
        engine.nodes_[CoreEngine::node_index(node_id)].event_drain_pending = true;
        return engine.event_queue_.push(item);
    }
    // #1352: superframes counted towards the next turn; at kUnreachableTurnSuperframes, due.
    static uint8_t& turn_wait(CoreEngine& engine) {
        return engine.turn_wait_;
    }
    static size_t events_queued_for(CoreEngine& engine, uint8_t node_id) {
        size_t n = 0;
        for (size_t i = 0; i < engine.event_queue_.size(); ++i) {
            n += engine.event_queue_.at(i).node_id == node_id ? 1u : 0u;
        }
        return n;
    }
    static size_t params_queued_for(CoreEngine& engine, uint8_t node_id) {
        size_t n = 0;
        for (size_t i = 0; i < engine.param_queue_.size(); ++i) {
            n += engine.param_queue_.at(i).node_id == node_id ? 1u : 0u;
        }
        return n;
    }
    // `leave_free` slots stay open (#1461).
    static size_t fill_lifecycle(CoreEngine& engine, size_t leave_free = 0) {
        const size_t target = engine.pending_lifecycle_.capacity() - leave_free;
        size_t pushed = 0;
        LifecycleEvent filler{};
        filler.kind = LifecycleKind::NodeRemoved;
        filler.node_id = kFillerNodeId;
        while (engine.pending_lifecycle_.size() < target) {
            REQUIRE(engine.enqueue_lifecycle(filler));
            ++pushed;
        }
        return pushed;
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
    // `slot_count` is 1 except in the #1351 cases, which put several silent slots behind one
    // bridge.
    void install_live(uint8_t addr, uint32_t occupied, uint8_t slot_count = 1) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied | 0x01u}));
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
    // `occupied` and `slot_count` are what its slot map reports meanwhile (#1351, #1075).
    void arm_bridged_silence(uint8_t addr, uint8_t event_pending = 1, uint32_t occupied = 0x01u,
                             uint8_t slot_count = 1) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, 0x00u}));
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

    // The same for a backplane with several slots: every module behind it, in id order.
    std::vector<uint8_t> bring_up_slots(uint8_t addr, uint8_t slot_count) {
        install_live(addr, (1u << slot_count) - 1u, slot_count);
        const size_t before = discovered_ids().size();
        run_until([&] { return discovered_ids().size() == before + slot_count; }, 200u);
        std::vector<uint8_t> ids;
        for (const uint8_t id : discovered_ids()) {
            if (Bk::node(*engine_, id).backplane_addr == addr) {
                ids.push_back(id);
            }
        }
        return ids;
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

} // namespace

// =================================================================================================
// Presence: AS1, AS2, AS3 and their order (spec FR-017, data-model.md §7)
// =================================================================================================

TEST_CASE("US5 AS1: a module reaching Discovered is reported live exactly once, and not at "
          "slot-occupancy time") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.install_live(bp, 0x01u);

    // The slot is reported occupied by the FIRST BP_SLOT_MAP answer, which is what assigns the id
    // (FR-009) — but data-model.md §7 fires NodeDiscovered on reaching DiscoveryState::Discovered
    // ("fully identified and described"), not on presence. So at the moment an id exists and
    // IDENTIFY has not yet been answered, nothing has been reported.
    rig.run_until([&] { return rig.engine().node_in_use(omgp::ADDR_module_min); }, 60u);
    CHECK(rig.engine().discovery_state(omgp::ADDR_module_min) != DiscoveryState::Discovered);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);

    rig.run_until([&] { return rig.discovered_ids().size() == 1u; }, 200u);
    const uint8_t node = rig.discovered_ids().front();
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeDiscovered).ev.node_id == node);
    // Still one several superframes later: discovery is an edge, not a level.
    rig.run_superframes(10);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeRediscovered) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeRemoved) == 0u);
}

TEST_CASE("US5 AS2: a slot reported unoccupied is reported gone exactly once and the id leaves "
          "use") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    REQUIRE(rig.engine().node_in_use(node));

    // The backplane now reports the slot empty. `occupied` is ABSOLUTE state and `changed` only a
    // hint (docs/OPEN-QUESTIONS.md 2026-09-22, item 3), so the engine learns this from the next
    // BP_SLOT_MAP poll of its own accord — nothing is handed to it.
    rig.install_live(bp, 0x00u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);

    CHECK_FALSE(rig.engine().node_in_use(node));
    CHECK(rig.engine().discovery_state(node) != DiscoveryState::Discovered);
    CHECK(rig.recorder().first(LifecycleKind::NodeRemoved).ev.node_id == node);
    rig.run_superframes(10);
    CHECK(rig.recorder().count(LifecycleKind::NodeRemoved) == 1u);
}

TEST_CASE("US5 AS3: a slot re-occupied is reported rediscovered, never discovered a second time") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);

    rig.install_live(bp, 0x00u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    rig.install_live(bp, 0x01u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRediscovered) == 1u; },
                  200u);

    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeRediscovered).ev.node_id == node);
    CHECK(rig.engine().discovery_state(node) == DiscoveryState::Discovered);
}

TEST_CASE("US5 AS1-AS3: occupied, vacant and occupied again within a few superframes delivers all "
          "three, in that order and with nothing coalesced") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.install_live(bp, 0x00u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    rig.install_live(bp, 0x01u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRediscovered) == 1u; },
                  200u);

    // Edge Cases, spec.md: slot flapping is never coalesced — all three arrive, in the order the
    // rig produced them. A de-bouncing engine that reported only the net effect would deliver one.
    const std::vector<LifecycleKind> kinds = rig.recorder().kinds();
    REQUIRE(kinds.size() == 3u);
    CHECK(kinds[0] == LifecycleKind::NodeDiscovered);
    CHECK(kinds[1] == LifecycleKind::NodeRemoved);
    CHECK(kinds[2] == LifecycleKind::NodeRediscovered);
    for (const Delivery& d : rig.recorder().deliveries) {
        CHECK(d.ev.node_id == node);
    }
}

// =================================================================================================
// AS4/AS5: derived module liveness (research.md R-03, trunk §7's thresholds one layer up)
// =================================================================================================

TEST_CASE("US5 AS4: a module that stops answering while its slot stays occupied is reported "
          "NodeSuspect after exactly TRUNK_suspect_after_failures failed transactions") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // trunk §8: the slot stays occupied and the backplane keeps answering its own polls; only the
    // module is gone, which the backplane reports on its behalf (see this file's header note).
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);

    for (unsigned i = 1; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
        INFO("after " << i << " failed module-addressed transactions");
        CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    }
    rig.module_drain_transaction(node); // the TRUNK_suspect_after_failures-th
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeSuspect).ev.node_id == node);

    // An edge, not a level: further failures do not re-report it.
    rig.module_drain_transaction(node);
    rig.module_drain_transaction(node);
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    // And the backplane itself never transitioned — every poll of it was answered, so this is a
    // MODULE-level report with no backplane-level report beside it (FR-022's distinctness).
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneOffline) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BusFault) == 0u);
    CHECK(rig.engine().backplane_enrolled(bp));
}

TEST_CASE("US5 AS4: a module-addressed ERR_BUSY is a valid answer, not a failed transaction "
          "(trunk §8)") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // trunk §8 MANDATES ERR_BUSY while the module bus is still working, and CLAUDE.md rule 6 makes
    // it the correct answer rather than a stall. Counting it would make a healthy-but-loaded
    // backplane's own correct behaviour report its modules unreachable.
    rig.arm_bridged_error(bp, omgp::ERR_BUSY);
    for (unsigned i = 0; i < 2u * omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_transaction(node);
    }
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);
}

TEST_CASE("US5 AS4: a SUSPECT module is reported NodeOffline after exactly "
          "TRUNK_offline_after_suspect_ms of simulated time, and not a microsecond before") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    const uint64_t since = Bk::node(rig.engine(), node).suspect_since_us;
    REQUIRE(since != 0u);

    // The boundary, crossed on purpose (see the seam's own note on tick_liveness).
    Bk::tick_liveness(rig.engine(), since + kModuleOfflineAfterSuspectUs - 1u);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    Bk::tick_liveness(rig.engine(), since + kModuleOfflineAfterSuspectUs);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeOffline).ev.node_id == node);
    // Reported once, however many more ticks pass.
    Bk::tick_liveness(rig.engine(), since + 4u * kModuleOfflineAfterSuspectUs);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
}

TEST_CASE("US5 AS4: the production superframe reaches NodeOffline on its own, with no seam") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);

    // Nothing but simulated time passes here: no further module-addressed request is issued, so
    // the only thing that can produce NodeOffline is the once-per-superframe time-only step.
    rig.run_for(kModuleOfflineAfterSuspectUs + static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeOffline).ev.node_id == node);
}

TEST_CASE("US5 AS5: an unreachable module that answers again is reported NodeRecovered exactly "
          "once") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);

    rig.arm_answering(bp);
    rig.module_transaction(node);
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeRecovered).ev.node_id == node);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);

    // Further good answers do not re-report recovery, and the node can fault again from scratch.
    rig.module_transaction(node);
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 1u);
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 2u);
}

TEST_CASE("US5 AS4: a module-addressed ERR_UNKNOWN_TARGET to a PARAMETER operation is not evidence "
          "the slot is empty — 0x03 is \"unknown param/channel\"") {
    // protocol/omgp-protocol.yaml's error_codes table gives ERR_UNKNOWN_TARGET as "unknown
    // param/channel" and docs/protocol-l3.md §3.1's table says the same, so a LIVE module answers
    // it itself for a parameter it never declared — and core/ validates neither param_id nor scope
    // against the descriptor (get_param() admits any pair for an in-use Discovered node). trunk §8
    // offers the same code as the answer a bridge gives "for a slot with no live module", so for
    // SET_PARAM/GET_PARAM the two readings are indistinguishable and the engine must not pick the
    // one that reports a module that answered every single request unreachable.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // The MODULE's own refusal: a ParamStep is the Param class's own step, so the backplane's
    // polls and every other class are untouched by it.
    rig.arm_param_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < 2u * omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_transaction(node);
    }
    // The request itself failed to the application — that is spec FR-023/FR-024's business and it
    // happened (one result per transaction, asserted so this case cannot pass vacuously).
    CHECK(rig.recorder().result_ids.size() == 2u * omgp::TRUNK_suspect_after_failures);
    // The module's LIVENESS is untouched: not suspect, not offline, not even counted.
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
}

TEST_CASE("US5 AS5: a bridged ERR_BUSY never reverses a delivered NodeOffline — the bridge "
          "answered, the module did not (trunk §8)") {
    // trunk §8 makes ERR_BUSY the answer a backplane returns INSTEAD of reaching the module, so it
    // is evidence about the bridge and about nothing behind it. US5 AS5 is "an OFFLINE module that
    // ANSWERS A POLL again"; telling the application a module it was already told was OFFLINE is
    // live again, on an answer that module never gave, is a false positive on this story's central
    // guarantee.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET); // the module dies
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    rig.run_for(kModuleOfflineAfterSuspectUs + static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);

    // Only the BACKPLANE's answer changes. The module is exactly as absent as it was.
    rig.arm_bridged_error(bp, omgp::ERR_BUSY);
    for (unsigned i = 0; i < 2u * omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    INFO("the module answered nothing; only its backplane said ERR_BUSY");
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
    CHECK(Bk::node(rig.engine(), node).offline);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
    // Nor is it re-reported: ERR_BUSY advances nothing either (the unbounded-busy consequence
    // docs/OPEN-QUESTIONS.md leaves open — trunk §10.5, #157 — is that it holds the count still).
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
}

TEST_CASE("US5 AS5: a module the cascade degraded is reported NodeRecovered when its backplane "
          "recovers, without the application generating any traffic") {
    // The cascade's inverse. core/ issues no module-addressed request of its own once a module's
    // discovery and demand work are done, so a module degraded ONLY because its backplane went
    // quiet has no route back to live unless its backplane's RECOVERED provides one — it would sit
    // reported OFFLINE indefinitely, and AS5 ("told it is live again") would hold for the
    // counter path and fail for the cascade path.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    // Its own counter never condemned it: nothing module-addressed was ever issued.
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);
    const size_t offline_before = rig.recorder().count_for(LifecycleKind::NodeOffline, node);

    // The backplane answers its own polls again. No get_param(), no application traffic at all.
    rig.arm_answering(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  400u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK_FALSE(Bk::node(rig.engine(), node).offline);

    // And it stays recovered: the dwell it is no longer serving out produces no later NodeOffline,
    // and nothing re-reports the recovery.
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == offline_before);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
}

TEST_CASE("US5 AS5: a backplane's RECOVERED restores ONLY the modules its cascade degraded — a "
          "module with no open episode is reported nothing, however often the notice arrives") {
    // R-03's restore rule is ONLY, not exactly: being behind the backplane with a counter below
    // TRUNK_suspect_after_failures is NECESSARY, not sufficient. The second necessary condition is
    // restore_nodes_behind()'s `!node.suspect_or_worse` skip — a NodeRecovered closes an episode
    // the application was told about (one NodeSuspect), so a module with no open episode must be
    // reported nothing. Both modules below have consecutive_failures == 0, i.e. they satisfy the
    // counter half exactly; the skip is the whole of what makes the restore silent for them.
    // Without this case the skip is unpinned: deleting it leaves all 30 unit binaries green
    // (mutation M4, #1151 red-team round 1, finding 1(a)) while a healthy module behind every
    // recovering backplane would be reported NodeRecovered — breaking the monotone pairing in
    // core/core_engine.hpp and SC-006's once-per-transition rule.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    CoreEngine& engine = rig.engine();

    SECTION("the same RECOVERED delivered again, after the episode it opened is closed") {
        // The reachable route in, and CLAUDE.md rule 2's: a replayed notice must be safe. One
        // cascade, one restore, then the notice again and again.
        engine.on_notice(Notice::SUSPECT, bp);
        engine.on_notice(Notice::RECOVERED, bp);
        engine.drain_callbacks();
        REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
        REQUIRE(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
        REQUIRE_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
        REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);

        for (unsigned i = 0; i < 4u; ++i) {
            engine.on_notice(Notice::RECOVERED, bp);
            engine.drain_callbacks();
        }
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    }

    SECTION("a RECOVERED whose cascade never ran at all") {
        // The predicate read on a module that was never degraded: discovered, behind bp, counter
        // clean. "Exactly those" would report it live; the engine reports it nothing.
        REQUIRE_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
        REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);
        engine.on_notice(Notice::RECOVERED, bp);
        engine.drain_callbacks();
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
        // The BACKPLANE's own report is untouched — this rule is about the modules behind it.
        CHECK(rig.recorder().count_for(LifecycleKind::BackplaneRecovered, bp) == 1u);
    }
}

TEST_CASE("US5 AS5: a module whose own run reached the threshold and then ANSWERED is restored by "
          "a later cascade — the restore reads the counter as it STANDS, not as it ever was") {
    // Why R-03's predicate is "stands below TRUNK_suspect_after_failures when the notice arrives"
    // and not "never reached" it: NodeRecord keeps the counter's CURRENT value and no history of
    // it, and note_module_outcome()'s Alive path clears the run because the module ANSWERED. So a
    // run the module itself closed is spent, and a later episode opened purely by the cascade is
    // the cascade's to close — a module that once condemned itself is not barred from the restore
    // for ever. The case below it is the other ordering: a run still OPEN at the notice.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // 1. Its own polling condemns it.
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures ==
            omgp::TRUNK_suspect_after_failures);

    // 2. It answers for itself: that run is closed and the counter stands at 0 again.
    rig.arm_answering(bp);
    rig.module_transaction(node);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);

    // 3. A fresh episode, opened by the cascade alone — and closed by the cascade's inverse.
    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 2u);
    rig.engine().on_notice(Notice::RECOVERED, bp);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 2u);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
}

TEST_CASE("US5 AS5: a module that went unreachable on its OWN account is NOT recovered by its "
          "backplane recovering") {
    // The other half of the restore rule, and the discriminating one: R-03 recovers a module when
    // "both its backplane and its own polling say so". A module whose own TRUNK_suspect_after_
    // failures ran out has to answer for itself — its backplane answering says nothing about the
    // slot behind it, which is the same argument that makes ERR_BUSY inconclusive.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures ==
            omgp::TRUNK_suspect_after_failures);

    // Now the BACKPLANE goes down and comes back, while its slot stays just as empty.
    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  400u);

    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
}

// --- #1352 (#1067): demand held for an unreachable module ----------------------------------------
//
// Maintainer ruling 2026-12-22 (docs/OPEN-QUESTIONS.md, "Maintainer rulings on the f3-core
// backlog", item 4): such demand is held and rotated past — never dropped, served after
// NodeRecovered. The ring mechanics are tests/unit/test_core_scheduler.cpp's; these cases follow
// one held item across the module's own episode.

namespace {

// Keeps reachable work in both rings, two items of each so that issuing one never leaves a ring to
// the unreachable module: a ring whose every target is unreachable serves its head anyway.
void keep_busy(Rig& rig, uint8_t up) {
    while (Bk::params_queued_for(rig.engine(), up) < 2u) {
        REQUIRE(rig.engine().set_param(up, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    }
    while (Bk::events_queued_for(rig.engine(), up) < 2u) {
        REQUIRE(Bk::push_event(rig.engine(), up));
    }
}

void run_busy(Rig& rig, uint8_t up, uint32_t superframes) {
    const uint32_t target = rig.transcript().last_superframe() + superframes;
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            return rig.transcript().last_superframe() >= target;
        },
        superframes + 2u);
}

// `bp`'s module condemned by its own polling (US5 AS4) while its backplane stays healthy, then
// left silent with no event reported, so the only demand for it is what the case queues.
void condemn_module(Rig& rig, uint8_t bp, uint8_t node) {
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    rig.arm_bridged_silence(bp, 0);
    rig.run_superframes(4u);
    rig.run_until([&] { return !Bk::node(rig.engine(), node).event_drain_pending; }, 20u);
    REQUIRE(Bk::node(rig.engine(), node).suspect_or_worse);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
}

size_t addressed_to(Rig& rig, uint8_t node) {
    size_t n = 0;
    for (const TranscriptEntry& l : rig.transcript().lines) {
        n += l.node_id == node ? 1u : 0u;
    }
    return n;
}

} // namespace

TEST_CASE("#1352/US5 AS5: demand held through a backplane outage is served after NodeRecovered, as "
          "the same operations it was queued as") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t up = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    rig.recorder().clear();
    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, down) == 1u);

    ParamRequestId id = 0;
    REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(down, kParamId, kParamScope, id) == CoreStatus::Ok);
    REQUIRE(Bk::push_event(rig.engine(), down));
    const size_t before = addressed_to(rig, down);
    keep_busy(rig, up);
    run_busy(rig, up, 40u);

    // Held: nothing went to the module, and nothing about the items was reported — a held
    // operation has not failed.
    CHECK(addressed_to(rig, down) == before);
    CHECK(Bk::params_queued_for(rig.engine(), down) == 2u);
    CHECK(Bk::events_queued_for(rig.engine(), down) == 1u);
    CHECK(rig.recorder().result_ids.empty());
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);

    rig.arm_answering(bp);
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            return rig.recorder().count_for(LifecycleKind::NodeRecovered, down) == 1u;
        },
        400u);
    CHECK(addressed_to(rig, down) == before); // not one transaction until the episode closed
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            return Bk::params_queued_for(rig.engine(), down) == 0u &&
                   Bk::events_queued_for(rig.engine(), down) == 0u &&
                   !rig.recorder().result_ids.empty();
        },
        60u);
    run_busy(rig, up, 10u); // and no second one of anything afterwards

    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, down) == 1u);
    CHECK(rig.transcript().count_for(omgp::OP_GET_PARAM, down) == 1u);
    CHECK(rig.transcript().count_for(omgp::OP_GET_EVENT, down) == 1u);
    CHECK(rig.recorder().result_ids == std::vector<ParamRequestId>{id});
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
}

TEST_CASE("#1352/US5 AS4: a module unreachable on its OWN account has one turn per 10 superframes "
          "while reachable work never ends, and recovers on the first one it answers") {
    // Maintainer ruling 2026-12-27: "Let one held-back request through every 10 rounds."
    REQUIRE(kUnreachableTurnSuperframes == 10u);
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t up = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    rig.recorder().clear();
    condemn_module(rig, bp, down);

    // Three writes, so that the two its silent turns spend still leave one held. Each turn's
    // superframe is compared exactly: neither starved nor served more often than the ruling allows.
    for (unsigned i = 0; i < 3u; ++i) {
        REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    }
    const size_t before = addressed_to(rig, down);
    std::vector<uint32_t> turns;
    const auto next_turn = [&] {
        const size_t had = addressed_to(rig, down);
        rig.run_until(
            [&] {
                keep_busy(rig, up);
                return addressed_to(rig, down) > had;
            },
            kUnreachableTurnSuperframes + 1u);
        turns.push_back(rig.transcript().last_superframe());
    };
    next_turn();
    next_turn();
    run_busy(rig, up, kUnreachableTurnSuperframes - 1u);
    CHECK(turns[1] - turns[0] == kUnreachableTurnSuperframes);
    CHECK(addressed_to(rig, down) == before + 2u);
    CHECK(Bk::params_queued_for(rig.engine(), down) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::ParamSetFailed, down) == 2u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, down) == 0u);

    rig.arm_answering(bp);
    next_turn();
    CHECK(turns[2] - turns[1] == kUnreachableTurnSuperframes);
    run_busy(rig, up, 2u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, down) == 1u);
    CHECK(Bk::params_queued_for(rig.engine(), down) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::ParamSetFailed, down) == 2u);
}

TEST_CASE("#1352: an endless honest event backlog on another module does not hold an unreachable "
          "module off the trunk for ever") {
    // Red team PR #1527 round 3, finding 1: 0 transactions in 200 superframes and no NodeRecovered,
    // for a module whose bridge answers every request. The control is the same rig without the
    // backlog, so what the first section measures is the competition and nothing else.
    const bool backlog = GENERATE(true, false);
    CAPTURE(backlog);
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t up = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    rig.recorder().clear();
    condemn_module(rig, bp, down);
    rig.arm_answering(bp);
    REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    const size_t before = addressed_to(rig, down);
    const size_t drains = rig.transcript().count_for(omgp::OP_GET_EVENT, up);
    const uint32_t target = rig.transcript().last_superframe() + 2u * kUnreachableTurnSuperframes;
    rig.run_until(
        [&] {
            while (backlog && Bk::events_queued_for(rig.engine(), up) < 2u) {
                REQUIRE(Bk::push_event(rig.engine(), up));
            }
            return rig.transcript().last_superframe() >= target;
        },
        2u * kUnreachableTurnSuperframes + 2u);
    CHECK(addressed_to(rig, down) == before + 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, down) == 1u);
    CHECK(Bk::params_queued_for(rig.engine(), down) == 0u);
    CHECK((rig.transcript().count_for(omgp::OP_GET_EVENT, up) > drains) == backlog);
}

TEST_CASE("#1352: several unreachable modules take turns, and one module's rings take turns within "
          "its own") {
    // Three modules that never answer and always have an event, a parameter write and a channel
    // switch owed, so any ring or any module that kept its place would take every turn. The bound:
    // N modules each have a turn in every 10 x N superframes, and each kind within 3 of its own.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    std::vector<uint8_t> down;
    for (uint8_t i = 0; i < 3u; ++i) {
        down.push_back(rig.bring_up(static_cast<uint8_t>(bp + i)));
    }
    const uint8_t up_bp = static_cast<uint8_t>(bp + 3u);
    const uint8_t up = rig.bring_up(up_bp);
    rig.arm_answering(up_bp);
    rig.recorder().clear();
    for (uint8_t i = 0; i < 3u; ++i) {
        rig.arm_bridged_silence(static_cast<uint8_t>(bp + i), 0);
        Bk::node(rig.engine(), down[i]).suspect_or_worse = true;
    }
    const size_t from = rig.transcript().lines.size();
    const uint32_t target =
        rig.transcript().last_superframe() + 9u * kUnreachableTurnSuperframes + 1u;
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            for (const uint8_t id : down) {
                if (Bk::params_queued_for(rig.engine(), id) == 0u) {
                    (void)rig.engine().set_param(id, kParamId, kParamScope, kParamValue);
                }
                if (Bk::events_queued_for(rig.engine(), id) == 0u) {
                    (void)Bk::push_event(rig.engine(), id);
                }
                (void)rig.engine().select_channel(id, 0); // refused while one is outstanding
            }
            return rig.transcript().last_superframe() >= target;
        },
        9u * kUnreachableTurnSuperframes + 3u);

    std::vector<TranscriptEntry> turns;
    for (size_t i = from; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i];
        if (e.node_id == down[0] || e.node_id == down[1] || e.node_id == down[2]) {
            turns.push_back(e);
        }
    }
    REQUIRE(turns.size() == 9u);
    unsigned kinds[3] = {}; // one bit per kind seen, per module
    for (size_t i = 0; i < turns.size(); ++i) {
        CAPTURE(i);
        CHECK(turns[i].node_id == down[i % 3u]);
        if (i > 0) {
            CHECK(turns[i].superframe - turns[i - 1u].superframe == kUnreachableTurnSuperframes);
        }
        kinds[i % 3u] |= turns[i].opcode == omgp::OP_SELECT_CHANNEL ? 1u
                         : turns[i].opcode == omgp::OP_GET_EVENT    ? 2u
                         : turns[i].opcode == omgp::OP_SET_PARAM    ? 4u
                                                                    : 8u;
    }
    CHECK(kinds[0] == 7u);
    CHECK(kinds[1] == 7u);
    CHECK(kinds[2] == 7u);
}

TEST_CASE("#1352/CLAUDE.md rule 5: an unreachable module's turn allocates nothing") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t up = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    condemn_module(rig, bp, down);
    REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    rig.set_drain_each_step(false);
    rig.detach_transcript();
    // More than the superframes below can serve, so reachable work outlasts them and only a turn
    // can take the held write.
    for (unsigned i = 0; i < 6u * kUnreachableTurnSuperframes; ++i) {
        REQUIRE(rig.engine().set_param(up, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    }
    const uint32_t until = Bk::superframe(rig.engine()) + kUnreachableTurnSuperframes + 1u;
    HEAP_FREE_SCOPE({
        while (Bk::superframe(rig.engine()) < until) {
            rig.step_bare();
        }
    });
    CHECK(Bk::params_queued_for(rig.engine(), down) == 0u); // not vacuous: the turn was taken
    CHECK(Bk::params_queued_for(rig.engine(), up) > 0u);
}

TEST_CASE("#1352/FR-010: an operation held for an unreachable module that then leaves its slot is "
          "reported exactly once, and is never issued") {
    // Holding adds no drop path of its own: the one there is stays FR-010's, and it still reports
    // (FR-023/FR-024) for an item that has been rotated past any number of times.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t up = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    rig.recorder().clear();
    condemn_module(rig, bp, down);

    // One event drain first, to spend the turn the module is due (ruling 2026-12-27): the next is
    // 10 superframes on, and everything below fits before it.
    REQUIRE(Bk::push_event(rig.engine(), down));
    keep_busy(rig, up);
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            return Bk::events_queued_for(rig.engine(), down) == 0u;
        },
        kUnreachableTurnSuperframes + 1u);
    const uint32_t spent = rig.transcript().last_superframe();

    ParamRequestId id = 0;
    REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(down, kParamId, kParamScope, id) == CoreStatus::Ok);
    const size_t before = addressed_to(rig, down);
    run_busy(rig, up, 4u);
    REQUIRE(Bk::params_queued_for(rig.engine(), down) == 2u);

    rig.install_live(bp, 0x00u); // the slot reports empty
    rig.run_until(
        [&] {
            keep_busy(rig, up);
            return Bk::params_queued_for(rig.engine(), down) == 0u;
        },
        40u);
    REQUIRE(rig.transcript().last_superframe() < spent + kUnreachableTurnSuperframes);
    run_busy(rig, up, 10u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRemoved, down) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::ParamSetFailed, down) == 1u);
    CHECK(rig.recorder().result_ids == std::vector<ParamRequestId>{id});
    CHECK(addressed_to(rig, down) == before);
}

TEST_CASE("#1352/FR-023: an operation whose report has nowhere to go does not keep an unreachable "
          "module from its fallback turn") {
    // The drop above against a FULL §8a ring: the departed module's item is rotated to the back to
    // wait for room, for as long as the application does not drain. It is not demand any module
    // can serve, so it must not count as something better than the unreachable module's own item.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp + 1u);
    const uint8_t down = rig.bring_up(bp);
    const uint8_t gone = rig.bring_up(bp2);
    rig.arm_answering(bp2);
    rig.recorder().clear();
    condemn_module(rig, bp, down);

    rig.set_drain_each_step(false);
    REQUIRE(rig.engine().set_param(gone, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(down, kParamId, kParamScope, kParamValue) == CoreStatus::Ok);
    Bk::node(rig.engine(), gone).discovery = DiscoveryState::DescriptorUnreadable;
    REQUIRE(Bk::fill_lifecycle(rig.engine()) > 0u);
    // The fallback and not the turn (ruling 2026-12-27), which would serve the item either way: the
    // turn is further off than this runs.
    Bk::turn_wait(rig.engine()) = 0;
    static_assert(kUnreachableTurnSuperframes > 7u, "the run below must end before a turn is due");
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_SET_PARAM, down) == 1u; }, 6u);
    CHECK(Bk::params_queued_for(rig.engine(), gone) == 1u); // still waiting for room
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, gone) == 0u);
}

TEST_CASE("US5 AS5: a module that goes unreachable on its own account AFTER the cascade degraded "
          "it is NOT recovered by its backplane recovering") {
    // The ORDERING the case above does not cover, and the one that matters: there, the module's
    // own TRUNK_suspect_after_failures ran out BEFORE the backplane notice, so whatever the
    // restore rule reads had already been written. Here the cascade latches first and the module
    // dies during the outage — every module-addressed request it is given answers trunk §8's "a
    // slot with no live module" (ERR_UNKNOWN_TARGET to GET_EVENT, which names no parameter and no
    // channel, so this is the unambiguous reading; see this file's header note). The two orderings
    // carry IDENTICAL module evidence and differ only in which latch was set first, so AS5's "a
    // module that went unreachable on its OWN account is not recovered by its backplane
    // recovering" must not depend on the order.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // 1. The backplane degrades first. The cascade degrades the module with its own count clean.
    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.engine().on_notice(Notice::OFFLINE, bp);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);

    // 2. The slot now has no live module, for more than the threshold's worth of requests. Its own
    //    polling says so every single time, and must be heard: a count that stops counting while
    //    the node is degraded cannot later distinguish this module from one that answered nothing
    //    because nothing was ever asked of it.
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures + 2u; ++i) {
        rig.module_drain_transaction(node);
    }
    CHECK(Bk::node(rig.engine(), node).consecutive_failures >= omgp::TRUNK_suspect_after_failures);
    // Still reported exactly once each: the count advancing while degraded must not re-report the
    // transition it already reported (spec FR-022 / SC-006's one event per transition).
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);

    // 3. The backplane answers for itself again. The module has answered nothing but "no live
    //    module", so its own polling HAS said otherwise and R-03's "both ... say so" is unmet.
    rig.recorder().clear();
    rig.engine().on_notice(Notice::RECOVERED, bp);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK(Bk::node(rig.engine(), node).offline);
}

TEST_CASE("US5 AS5: a module part-way through its own run when the cascade degrades it keeps "
          "counting, and is not recovered once that run completes") {
    // The in-between state: the module's own count is non-zero but below the threshold when the
    // cascade latches, so neither "its own polling never said anything bad" nor "its own polling
    // condemned it" is settled yet. Whichever way the restore rule reads the record, the answer has
    // to follow the evidence that arrives AFTER the latch, not the value frozen at it.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i + 1u < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures ==
            omgp::TRUNK_suspect_after_failures - 1u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);

    // The cascade latches mid-run; the run then completes while the module is degraded.
    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    rig.module_drain_transaction(node);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures >= omgp::TRUNK_suspect_after_failures);

    rig.recorder().clear();
    rig.engine().on_notice(Notice::RECOVERED, bp);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
}

TEST_CASE("US5 AS5: a module the cascade restored keeps its OWN part-finished run — a backplane "
          "blip launders no module failure") {
    // SUPERSEDES this case's round-2 form ("starts a FULL run again, not a part of one", commit
    // 8675b7b), which asserted the opposite: that the restore clears the run. Red team round 3
    // showed that assertion to be the defect — see the two cases below. The restore closes the
    // BACKPLANE's episode, and a backplane answering is not an answer from the module (the same
    // argument that makes a bridged ERR_BUSY inconclusive). A module that answered trunk §8's "no
    // live module" to every request it was given has handed the host no reason to forget those
    // failures, so the run survives the restore. What the Alive path's reset rests on —
    // note_module_outcome() — is an answer the module ACTUALLY gave; this path has none.
    // (docs/OPEN-QUESTIONS.md 2026-12-19 entry 4 and its 2026-12-20 follow-on.)
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // Its own run, one failure short of condemning it, then the cascade and the route back. The
    // slot stays just as empty across all of it: nothing below ever arms an answer.
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i + 1u < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures ==
            omgp::TRUNK_suspect_after_failures - 1u);
    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);

    rig.engine().on_notice(Notice::RECOVERED, bp);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures ==
          omgp::TRUNK_suspect_after_failures - 1u);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);

    // So the run completes on the module's very next failure of its own, which is trunk §7's count
    // read exactly once: neither spent twice nor thrown away.
    rig.module_drain_transaction(node);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == omgp::TRUNK_suspect_after_failures);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 2u);
}

TEST_CASE("US5 AS4/AS5: a flapping backplane never launders a dead module — it is re-condemned "
          "and reported NodeOffline, not reported live once per flap") {
    // The consequence the case above exists to prevent, driven end to end (red team round 3,
    // ATK-8). trunk §7 makes a marginal backplane flap: three consecutive L2 failures declare it
    // SUSPECT, one valid answer clears it. If each RECOVERED wiped the module's own run, a module
    // that answers trunk §8's "no live module" for ever could never complete a run again — the
    // application would be told NodeRecovered once per flap and NodeOffline never, which is AS4's
    // "told of each transition" and AS5's "answers a poll again" both unmet.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET); // the slot is dead for the whole case
    for (unsigned round = 0; round < 5u; ++round) {
        // One short of the threshold per round, so no round on its own condemns the module: only
        // the accumulated run can, and only if the restore leaves it alone.
        for (unsigned i = 0; i + 1u < omgp::TRUNK_suspect_after_failures; ++i) {
            rig.module_drain_transaction(node);
        }
        rig.engine().on_notice(Notice::SUSPECT, bp);
        rig.engine().on_notice(Notice::RECOVERED, bp);
        rig.engine().drain_callbacks();
    }
    INFO("NodeRecovered: " << rig.recorder().count_for(LifecycleKind::NodeRecovered, node)
                           << ", failures: "
                           << static_cast<unsigned>(
                                  Bk::node(rig.engine(), node).consecutive_failures));
    CHECK(Bk::node(rig.engine(), node).consecutive_failures >= omgp::TRUNK_suspect_after_failures);
    // Exactly one: the first flap's restore is earned (its own run was still short), every later
    // one is refused because by then its own polling has condemned it.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);

    // And the dwell it is now serving out reaches OFFLINE, so the application IS told (AS4).
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) >= 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
}

TEST_CASE("US5 AS4: a backplane answering its OWN polls while never answering for its slot "
          "condemns the MODULE — nothing answering is not nothing being told") {
    // The other end of the same question (red team round 4, ATK-A). The case below is right that
    // an unanswered module-addressed transaction is not, BY ITSELF, evidence about the module.
    // But "charge it to the backplane's own SUSPECT instead" only holds while the backplane's own
    // L2 run is actually running: link::HealthTracker declares on THREE CONSECUTIVE failures and
    // any ok resets the run (trunk §7), so a backplane that keeps answering its own polls and
    // never answers for its slot has that charge wiped every superframe. Read as "the module's
    // counter never advances either", the host observes an unbounded number of its own
    // transactions go unanswered and tells the application NOTHING — neither BackplaneSuspect nor
    // NodeSuspect — with AS4's "told of each transition" unmet in a reachable configuration.
    //
    // What this engine concludes instead is the narrow reading: a module-addressed silence
    // BRACKETED by the backplane's own answers (one before it, one after it) is the slot's,
    // because trunk §8 leaves a working bridge no way to produce nothing for its slot while
    // producing answers for itself. A silence with a failure of the backplane's own on either side
    // stays Inconclusive — which is the case below, unchanged.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_silence(bp);
    rig.run_until([&] { return rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u; },
                  400u);
    // The bridge itself was never at fault for more than one transaction in a row, so the tracker
    // never declared it — which is why the charge the case below relies on does not survive.
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneOffline, bp) == 0u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures >= omgp::TRUNK_suspect_after_failures);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);

    // AS4's second transition: the dwell is served out and the application is told OFFLINE too.
    // A SPAN, not a superframe count — the dwell is a period, and a superframe here is short
    // (one answered poll plus one silent drain), so 400 of them are not TRUNK_offline_after_
    // suspect_ms of simulated time.
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
}

TEST_CASE("US5 AS4: the same bracketing reads the APPLICATION's own bridged traffic — parameter "
          "operations a backplane never answers for its slot condemn the module") {
    // The second shape of the same finding (red team round 4, ATK-B): with no standing
    // event_pending the engine addresses the slot nothing of its own, and every module-addressed
    // transaction is a parameter operation the application submitted. Each one fails to it through
    // on_param_result (FR-024) and must also reach the module's own liveness, for the same AS4
    // reason — otherwise an application can watch an unbounded number of its own operations fail
    // and never be told the module is suspect.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_silence(bp, /*event_pending=*/0);
    // One more than the threshold: a silence settles on the backplane's NEXT own-behalf answer, so
    // the threshold-th failure is charged during the operation that follows it.
    for (unsigned i = 0; i <= omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_transaction(node, 400u);
    }
    INFO("failures=" << static_cast<unsigned>(Bk::node(rig.engine(), node).consecutive_failures));
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures >= omgp::TRUNK_suspect_after_failures);
}

TEST_CASE("US5 AS5: module-addressed traffic that the BACKPLANE never answered is not evidence "
          "about the module, so the cascade's route back still reaches it") {
    // The other side of the same confusion (review round 3). An unanswered module-addressed
    // transaction is the TRUNK ADDRESS failing to respond within T_resp after trunk §7's retries
    // — the backplane's own failure, which complete_request() has already charged to it through
    // health_.on_result(). trunk §8 forbids the only reading that would make it the module's: a
    // backplane "MUST begin its response within T_turn ... otherwise ERR_BUSY ... or
    // ERR_UNKNOWN_TARGET for a slot with no live module", and "MUST NOT stall the trunk"
    // (CLAUDE.md rule 6). So nothing about the slot behind it is observable here, and counting it
    // against the module would let the backplane's own silence disqualify the module from
    // restore_nodes_behind() — leaving it reported NodeOffline indefinitely, which is exactly the
    // state the cascade's route back exists to remove (this file's note above, and the AS5 case
    // on a silent backplane with no application traffic at all).
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    // A SECOND, healthy backplane, so that one backplane going quiet is not the whole trunk going
    // quiet: with a bus fault declared, probes are the only traffic trunk §7 allows and the demand
    // phase issues nothing at all (issue_demand()'s first guard), so no module-addressed request
    // could be outstanding during the outage — which is the one shape this case is about.
    const uint8_t healthy = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const uint8_t node = rig.bring_up(bp);
    rig.bring_up(healthy);
    rig.recorder().clear();

    // The trunk link to this backplane fails: its own polls AND every request bridged to its slot
    // end in link::Master's retry exhaustion. The application keeps asking across the outage.
    rig.go_silent(bp);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_transaction(node, 400u);
    }
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(Bk::node(rig.engine(), node).consecutive_failures == 0u);

    // The link returns. Its own polling never said anything bad about the slot, so R-03's "both
    // its backplane and its own polling say so" is met and the module is told live again.
    rig.arm_answering(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  400u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    CHECK_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK_FALSE(Bk::node(rig.engine(), node).offline);
}

// #1351 (maintainer ruling 2026-12-22, item 3): one silence, one party. A silent transaction spends
// trunk §7's whole retry window, so one superframe holds one of them. What lets three land between
// two polls of the same backplane is trunk §6's round-robin: with many enrolled, each is polled
// every few superframes only.
constexpr uint8_t kSilentSlots = 3;
constexpr uint8_t kOtherBackplanes = 8;

// `ops` parameter operations, handed to `nodes` in turn: the traffic that keeps their slots
// addressed.
void queue_params(Rig& rig, const std::vector<uint8_t>& nodes, unsigned ops) {
    for (unsigned i = 0; i < ops; ++i) {
        ParamRequestId request = 0;
        REQUIRE(rig.engine().get_param(nodes[i % nodes.size()], kParamId, kParamScope, request) ==
                CoreStatus::Ok);
    }
}

TEST_CASE(
    "#1351/US5 AS4: three modules falling silent together behind a bridge that answers its own "
    "polls are each condemned once, and the bridge never is") {
    const uint8_t others = GENERATE(uint8_t{0}, kOtherBackplanes);
    CAPTURE(others);
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const std::vector<uint8_t> nodes = rig.bring_up_slots(bp, kSilentSlots);
    REQUIRE(nodes.size() == kSilentSlots);
    for (uint8_t i = 1; i <= others; ++i) {
        rig.bring_up(static_cast<uint8_t>(bp + i));
    }
    rig.recorder().clear();

    rig.arm_bridged_silence(bp, 1, 0b111u, kSilentSlots);
    queue_params(rig, nodes, 30u);
    const size_t from = rig.transcript().lines.size();
    rig.run_until(
        [&] {
            for (const uint8_t id : nodes) {
                if (Bk::node(rig.engine(), id).consecutive_failures <
                    omgp::TRUNK_suspect_after_failures) {
                    return false;
                }
            }
            return true;
        },
        400u);
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));

    // The shape the case is about, not assumed: how many went unanswered between two of its polls.
    unsigned run = 0;
    unsigned longest = 0;
    for (size_t i = from; i < rig.transcript().lines.size(); ++i) {
        const uint8_t to = rig.transcript().lines[i].node_id;
        if (to == bp) {
            run = 0;
        } else if (std::find(nodes.begin(), nodes.end(), to) != nodes.end()) {
            longest = std::max(longest, ++run);
        }
    }
    CHECK((longest >= omgp::TRUNK_suspect_after_failures) == (others != 0u));

    for (const uint8_t id : nodes) {
        CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, id) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, id) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, id) == 0u);
    }
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneOffline) == 0u);
}

TEST_CASE(
    "#1351/US5 AS5: three modules behind a backplane that is silent itself are not charged for "
    "it, and come back with it") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    // A second, healthy one: with every backplane down, trunk §7 allows probes only.
    const uint8_t healthy = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const std::vector<uint8_t> nodes = rig.bring_up_slots(bp, kSilentSlots);
    rig.bring_up(healthy);
    rig.recorder().clear();

    rig.go_silent(bp);
    for (const uint8_t id : nodes) {
        ParamRequestId request = 0;
        REQUIRE(rig.engine().get_param(id, kParamId, kParamScope, request) == CoreStatus::Ok);
    }
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    REQUIRE(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 1u);
    for (const uint8_t id : nodes) {
        CHECK(Bk::node(rig.engine(), id).consecutive_failures == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, id) == 1u); // the cascade's
    }

    rig.install_live(bp, 0b111u, kSilentSlots);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  400u);
    for (const uint8_t id : nodes) {
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, id) == 1u);
    }
}

TEST_CASE(
    "#1351: silences held open when the backplane's own next poll fails are its own, and count "
    "as failed transactions in its run") {
    // Two silences and one failed poll make trunk §7's three. Drop the two instead of charging them
    // and the backplane is declared two polls later than before #1351.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const std::vector<uint8_t> nodes = rig.bring_up_slots(bp, 2);
    for (uint8_t i = 1; i <= kOtherBackplanes; ++i) {
        rig.bring_up(static_cast<uint8_t>(bp + i));
    }
    rig.recorder().clear();

    // Its polls answer until both slots have been asked and have not answered.
    rig.arm_bridged_silence(bp, 1, 0b11u, 2);
    queue_params(rig, nodes, 30u);
    rig.run_until(
        [&] {
            return Bk::node(rig.engine(), nodes[0]).silence_unattributed &&
                   Bk::node(rig.engine(), nodes[1]).silence_unattributed;
        },
        20u);
    const uint8_t charged[2] = {Bk::node(rig.engine(), nodes[0]).consecutive_failures,
                                Bk::node(rig.engine(), nodes[1]).consecutive_failures};
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);

    rig.go_silent(bp);
    rig.run_until([&] { return !Bk::node(rig.engine(), nodes[0]).silence_unattributed; }, 20u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 1u);
    CHECK(Bk::node(rig.engine(), nodes[0]).consecutive_failures == charged[0]);
    CHECK(Bk::node(rig.engine(), nodes[1]).consecutive_failures == charged[1]);
}

TEST_CASE(
    "#1075/US5 AS4: one slot map that both settles a silence and reports the slot empty tells "
    "the application SUSPECT and then REMOVED") {
    // The one way a slot-reported removal is preceded by a liveness report: a silence was still
    // open. `removed, never silent` below is the removal with none open.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_silence(bp);
    rig.run_until(
        [&] {
            return Bk::node(rig.engine(), node).consecutive_failures ==
                       omgp::TRUNK_suspect_after_failures - 1u &&
                   Bk::node(rig.engine(), node).silence_unattributed;
        },
        60u);
    REQUIRE(rig.recorder().deliveries.empty());
    // The silence that settles next is the last of its run. Whichever own poll comes first settles
    // it, and only a slot map can empty the slot, so wait for one that is due.
    const uint32_t maps =
        static_cast<uint32_t>(rig.transcript().count_for(omgp::OP_BP_SLOT_MAP, bp));
    const uint32_t polls =
        static_cast<uint32_t>(rig.transcript().count_for(omgp::OP_GET_STATUS, bp));
    rig.arm_bridged_silence(bp, 1, 0x00u);
    rig.run_until([&] { return rig.recorder().deliveries.size() >= 2u; }, 20u);
    INFO("maps before " << maps << ", status polls before " << polls);
    CHECK(rig.transcript().count_for(omgp::OP_GET_STATUS, bp) == polls);
    CHECK(rig.recorder().kinds() ==
          std::vector<LifecycleKind>{LifecycleKind::NodeSuspect, LifecycleKind::NodeRemoved});
    rig.run_for(kModuleOfflineAfterSuspectUs + static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().deliveries.size() == 2u);
    CHECK_FALSE(rig.engine().node_in_use(node));
}

TEST_CASE("US5 AS1/AS4: no liveness is reported for a module the application was never told was "
          "discovered") {
    // spec US5 AS4 is scoped to "an ENROLLED module" and AS1 makes NodeDiscovered the first thing
    // an application hears about a node. A slot reported occupied whose IDENTIFY the backplane
    // answers ERR_UNKNOWN_TARGET for ever (tests/unit/test_core_discovery.cpp's own header note 1)
    // gets a node id (FR-009) and is retried, but the application has never heard of it — so
    // NodeSuspect and NodeOffline for that id would be health events about a node with no presence
    // event to attach them to.
    Rig rig;
    rig.arm_bridged_error(omgp::ADDR_backplane_min, omgp::ERR_UNKNOWN_TARGET);
    rig.run_superframes(40u);

    INFO("NodeDiscovered=" << rig.recorder().count(LifecycleKind::NodeDiscovered)
                           << " NodeSuspect=" << rig.recorder().count(LifecycleKind::NodeSuspect));
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeRecovered) == 0u);
    // The id really was assigned and really was being asked — otherwise this case would pass over
    // an engine that never addressed the slot at all.
    REQUIRE(rig.engine().node_in_use(omgp::ADDR_module_min));
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, omgp::ADDR_module_min) >= 1u);
    CHECK(rig.engine().discovery_state(omgp::ADDR_module_min) != DiscoveryState::Discovered);
}

TEST_CASE("US5 AS4: a silent-but-present module is never reported removed, and a slot-reported "
          "removal is never reported suspect or offline (spec FR-022)") {
    SECTION("silent but present") {
        Rig rig;
        const uint8_t bp = omgp::ADDR_backplane_min;
        const uint8_t node = rig.bring_up(bp);
        rig.recorder().clear();
        rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
        for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
            rig.module_drain_transaction(node);
        }
        rig.run_for(kModuleOfflineAfterSuspectUs + static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
        CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);
        CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 1u);
        // The slot never emptied, so presence never changed: the node id is still in use and
        // nothing was reported removed.
        CHECK(rig.recorder().count(LifecycleKind::NodeRemoved) == 0u);
        CHECK(rig.engine().node_in_use(node));
    }
    SECTION("removed, never silent") {
        Rig rig;
        const uint8_t bp = omgp::ADDR_backplane_min;
        const uint8_t node = rig.bring_up(bp);
        rig.recorder().clear();
        rig.install_live(bp, 0x00u);
        rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
        rig.run_for(kModuleOfflineAfterSuspectUs + static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
        CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::NodeOffline) == 0u);
        CHECK_FALSE(rig.engine().node_in_use(node));
    }
}

// =================================================================================================
// AS6: forwarded backplane and bus health (research.md R-03, trunk §6/§7)
// =================================================================================================

TEST_CASE("US5 AS6: a backplane going quiet at L2 is reported BackplaneSuspect then "
          "BackplaneOffline, each exactly once and carrying its own trunk address") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.bring_up(bp);
    rig.recorder().clear();

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; }, 80u);
    CHECK(rig.recorder().first(LifecycleKind::BackplaneSuspect).ev.node_id == bp);

    rig.run_for(static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u +
                4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count(LifecycleKind::BackplaneOffline) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::BackplaneOffline).ev.node_id == bp);
    // SC-006, forwarded verbatim: one report per transition, however many superframes pass.
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u);
    CHECK(rig.recorder().index_of(LifecycleKind::BackplaneSuspect) <
          rig.recorder().index_of(LifecycleKind::BackplaneOffline));
    // A backplane is never reported with a module-level kind.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, bp) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, bp) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRemoved, bp) == 0u);
}

TEST_CASE("US5 AS6: with every enrolled backplane down the bus fault is reported once, with "
          "node_id 0 and distinct from any one backplane's own transition") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.bring_up(bp);
    rig.recorder().clear();

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BusFault) == 1u; }, 80u);
    const Delivery fault = rig.recorder().first(LifecycleKind::BusFault);
    // data-model.md §7: BusFault/BusRecovered are bus-level and name no node.
    CHECK(fault.ev.node_id == 0u);
    // Distinct from the backplane's own transition: both arrive, neither replaces the other.
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u);
    rig.run_superframes(20);
    CHECK(rig.recorder().count(LifecycleKind::BusFault) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::BusRecovered) == 0u);
}

TEST_CASE("US5 AS6: the clear is reported BusRecovered and the backplane BackplaneRecovered") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.bring_up(bp);
    rig.recorder().clear();
    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BusFault) == 1u; }, 80u);

    // trunk §7: the fault clears on the first valid answer to a fault-time probe. The engine
    // issues one probe per superframe (spec FR-003) and, while a fault is declared, SUSPECT
    // addresses are candidates too — so simply answering again is enough.
    rig.arm_answering(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BusRecovered) == 1u; }, 200u);
    CHECK(rig.recorder().first(LifecycleKind::BusRecovered).ev.node_id == 0u);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  200u);
    CHECK(rig.recorder().first(LifecycleKind::BackplaneRecovered).ev.node_id == bp);
    rig.run_superframes(20);
    CHECK(rig.recorder().count(LifecycleKind::BusRecovered) == 1u);
}

TEST_CASE("R-03 cascade: a module behind a backplane that goes SUSPECT is reported unreachable in "
          "that same superframe, without waiting out its own counter") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    // Its own counter is clean: nothing module-addressed has failed.
    REQUIRE(Bk::node(rig.engine(), node).consecutive_failures == 0u);

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; }, 80u);
    const Delivery bp_suspect = rig.recorder().first(LifecycleKind::BackplaneSuspect);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    // Same superframe, not some later one, and adjacent in the delivered stream — the cascade is
    // enqueued by the same on_notice() call that enqueued the backplane's own report. A module
    // whose own TRUNK_suspect_after_failures counter had to run out first would be reported
    // superframes afterwards, and on this rig would never be reported at all: a silent backplane
    // carries no module-addressed traffic, so nothing could advance that counter (which is what
    // makes the REQUIRE above the discriminating check, not this one).
    CHECK(rig.recorder().first(LifecycleKind::NodeSuspect).superframe == bp_suspect.superframe);
    CHECK(rig.recorder().index_of(LifecycleKind::NodeSuspect) ==
          rig.recorder().index_of(LifecycleKind::BackplaneSuspect) + 1u);
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
    // Still exactly one once the backplane goes OFFLINE too, plus its own NodeOffline.
    rig.run_for(static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u +
                4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
}

TEST_CASE("R-03 cascade: a backplane's SUSPECT degrades ITS OWN modules and no others") {
    // The cascade's one discriminating line is `node.backplane_addr != backplane_addr`. Every
    // other case in this file runs ONE backplane, where dropping that line changes nothing
    // observable — a rig with no second backplane has no module that could be wrongly degraded.
    // Two live backplanes, one module each (the Rig's own contract), is the smallest rig that can
    // tell "the modules behind THIS backplane" from "every module".
    Rig rig;
    const uint8_t bp1 = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    const uint8_t n1 = rig.bring_up(bp1);
    const uint8_t n2 = rig.bring_up(bp2);
    REQUIRE(n1 != n2);
    REQUIRE(Bk::node(rig.engine(), n2).backplane_addr == bp2);
    rig.recorder().clear();

    rig.go_silent(bp1);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    REQUIRE(rig.recorder().first(LifecycleKind::BackplaneSuspect).ev.node_id == bp1);
    // bp1's module: cascaded, as the case above asserts.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, n1) == 1u);
    // bp2's module: nothing at all. Its backplane is answering every poll, so no notice about bp1
    // may reach it — and with bp2 still answering no BUS_FAULT is declared either, which is what
    // keeps this a per-backplane question rather than a bus-level one.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, n2) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, n2) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), n2).suspect_or_worse);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp2) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BusFault) == 0u);

    // Still true once bp1 is OFFLINE as well: the to_offline cascade is selective too.
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeOffline, n1) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, n2) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, n2) == 0u);
    CHECK_FALSE(Bk::node(rig.engine(), n2).suspect_or_worse);
}

// =================================================================================================
// #1113 (#1066): a health transition the full §8a lifecycle ring refuses is owed, not lost
// (spec FR-022 "each as its own distinct event", US5 AS4/AS5; data-model.md §8a drop-newest)
// =================================================================================================

namespace {

// The filler fill_lifecycle() pushed, drained away by one default drain so a case starts its
// assertions from an empty recorder. Asserts the drain really delivered only filler, so a case
// cannot mistake a production report that slipped in before the fill for a re-offer.
void drain_filler(Rig& rig, size_t filler) {
    rig.recorder().clear();
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().deliveries.size() == filler);
    for (const Delivery& d : rig.recorder().deliveries) {
        REQUIRE(d.ev.node_id == Bk::kFillerNodeId);
    }
    rig.recorder().clear();
}

} // namespace

TEST_CASE("#1066: a NodeSuspect the full §8a ring refuses is re-offered, not latched as reported") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // The application stops draining and the ring is full when the cascade degrades the module.
    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    const uint32_t dropped_before = rig.engine().dropped_deliveries();
    rig.go_silent(bp);
    rig.run_until([&] { return Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    // The ring really was full when the cascade ran: this is the precondition, not the property.
    // What the count moved for is the BackplaneSuspect that came with the same notice — a one-shot
    // report, refused and genuinely lost. The module's NodeSuspect is owed, so §8a's counters do
    // not move for it (offer_node_health(); asserted exactly by the #1066/#1061 counting case).
    REQUIRE(rig.engine().dropped_deliveries() > dropped_before);

    // The application drains: only filler comes out — the NodeSuspect was refused.
    drain_filler(rig, filler);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);

    // One superframe later, with room, the owed NodeSuspect is delivered — exactly once.
    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
}

TEST_CASE("#1066: the application never sees NodeOffline for a module whose NodeSuspect the ring "
          "refused") {
    // core/core_engine.hpp's degrade_node() note: "the application never sees NodeOffline for a
    // module it was never told was suspect". The ring is full when the suspect notice is enqueued
    // and has room when the offline one is (tick_node_liveness(), one dwell later).
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.go_silent(bp);
    rig.run_until([&] { return Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    REQUIRE_FALSE(Bk::node(rig.engine(), node).offline);
    drain_filler(rig, filler);

    rig.set_drain_each_step(true);
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    // And in trunk §7's order: SUSPECT before OFFLINE in the delivered stream.
    const size_t none = rig.recorder().deliveries.size();
    size_t suspect_at = none;
    size_t offline_at = none;
    for (size_t i = 0; i < none; ++i) {
        const LifecycleEvent& ev = rig.recorder().deliveries[i].ev;
        if (ev.node_id != node) {
            continue;
        }
        if (ev.kind == LifecycleKind::NodeSuspect && suspect_at == none) {
            suspect_at = i;
        }
        if (ev.kind == LifecycleKind::NodeOffline && offline_at == none) {
            offline_at = i;
        }
    }
    CHECK(suspect_at < offline_at);
}

TEST_CASE("#1066: with room throughout, NodeSuspect and NodeOffline are still reported exactly "
          "once per episode") {
    // Regression guard on the fix, NOT red evidence (it passes before the fix too): the re-offer
    // must not turn the monotone, once-per-episode report into a report every superframe.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  400u);
    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    rig.run_for(2u * kModuleOfflineAfterSuspectUs);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
    CHECK(rig.engine().dropped_deliveries() == 0u);
}

TEST_CASE("#1066: a NodeRecovered the full §8a ring refuses does not leave the module silently "
          "restored") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // The degrade is delivered normally: the application KNOWS the module is suspect.
    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u; },
                  400u);

    // Then the ring is full when the backplane's RECOVERED restores it (restore_nodes_behind()).
    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.arm_answering(bp);
    rig.run_until([&] { return !Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    drain_filler(rig, filler);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);

    // With room again, the owed NodeRecovered closes the episode the application was told of.
    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
}

TEST_CASE("#1066: an episode whose NodeSuspect was refused and that closed before the re-offer is "
          "reported nothing — no NodeRecovered for a suspect the application never heard of") {
    // The other half of keeping the application's view well formed: NodeRecovered closes a
    // NodeSuspect the application RECEIVED (US5 AS5), so an episode that opened and closed
    // entirely while the ring was full owes no report at all. Nothing is counted for it either:
    // the reports were never offered into the full ring (offer_node_health()), and the
    // application's view of this module never diverged from the engine's. One member of the
    // cancelled-owed-report class stated in dropped_lifecycle_deliveries()'s contract — the two
    // `... CANCELLED by ...` cases below cover the other two shapes.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.go_silent(bp);
    rig.run_until([&] { return Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    rig.arm_answering(bp);
    rig.run_until([&] { return !Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    drain_filler(rig, filler);

    rig.set_drain_each_step(true);
    rig.run_superframes(4);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
}

TEST_CASE("#1066: the module's OWN liveness path shares the fix — a NodeSuspect its own failures "
          "raise against a full ring is re-offered") {
    // note_module_outcome()'s threshold crossing, not the cascade: the backplane stays healthy at
    // L2 and answers ERR_UNKNOWN_TARGET for its slot (trunk §8).
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.run_until([&] { return Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    drain_filler(rig, filler);

    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
}

TEST_CASE("#1066/#1061: an owed health report is never counted as a lost delivery — neither by a "
          "later transition of the same episode nor by the per-superframe re-offer") {
    // The counting half of the owe mechanism, asserted EXACTLY rather than as an inequality: a
    // report the ring has no room for is owed, so it is offered only into a ring with room
    // (offer_node_health()) and §8a's drop count — "deliveries the application will never get" —
    // must not move for it. Without that, the SAME owed NodeSuspect is counted again on every
    // later offer: once per transition of the episode (degrade_node()) and once per superframe
    // (reoffer_node_health()), making dropped_lifecycle_deliveries() a false-positive generator
    // for the very question #1061 added it to answer.
    //
    // The two notices are injected directly, as in R-03, because that is what makes the arithmetic
    // exact: each costs exactly ONE refusal of its own — the Backplane* report, enqueued
    // unconditionally by on_notice() and genuinely lost — so any further increment is an owed
    // module report being counted.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());

    const uint32_t d0 = rig.engine().dropped_lifecycle_deliveries();
    rig.engine().on_notice(Notice::SUSPECT, bp);
    REQUIRE(Bk::node(rig.engine(), node).suspect_or_worse);
    const uint32_t d1 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d1 - d0) == 1u); // BackplaneSuspect, refused and lost; the NodeSuspect is owed

    rig.engine().on_notice(Notice::OFFLINE, bp);
    REQUIRE(Bk::node(rig.engine(), node).offline);
    const uint32_t d2 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d2 - d1) == 1u); // BackplaneOffline only — NOT the still-owed NodeSuspect again

    // The ring stays full across several superframes, so the re-offer runs several times. It must
    // count nothing at all: the reports are still coming.
    rig.run_superframes(3);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d2);

    // And the proof that nothing was in fact lost: once the application drains, both owed reports
    // arrive, exactly once each, in trunk §7's order — with the count still where it was.
    drain_filler(rig, filler);
    rig.set_drain_each_step(true);
    rig.run_superframes(3);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d2);
    // #1061's sum identity, over a run where both streams were exercised.
    CHECK(rig.engine().dropped_lifecycle_deliveries() +
              rig.engine().dropped_param_result_deliveries() ==
          rig.engine().dropped_deliveries());
}

TEST_CASE("#1066/#1061: an owed NodeOffline CANCELLED by the module's recovery is reported nowhere "
          "and counted nowhere — the application's view still converges") {
    // Red team round 2, ATK-1, committed as the guard it asked for. The episode OPENS with room,
    // so the application really is told NodeSuspect; the ring then fills, the module degrades to
    // OFFLINE (that report is owed) and the episode CLOSES before the application ever drains.
    // The owed NodeOffline is cancelled: nothing is reported for it and none of the three §8a
    // counters moves. That is the engine's ruling, not an accident — the whole class of cancelled
    // owed reports is uncounted (dropped_lifecycle_deliveries()'s contract; recorded in
    // docs/OPEN-QUESTIONS.md 2026-12-22 for a maintainer to overturn), and what replaces the count
    // is the convergence asserted at the end: once the ring has room, what the application has been
    // TOLD equals what the engine has LATCHED, so there is nothing for it to re-read. This case is
    // the falsifier for both halves: counting the cancellation trips the count CHECKs, and leaving
    // the told state behind trips the convergence CHECKs.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.run_superframes(2);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).reported_suspect);

    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    const uint32_t d0 = rig.engine().dropped_lifecycle_deliveries();

    // Degraded to OFFLINE against a full ring: the NodeOffline is owed, so the count moves only for
    // the one-shot BackplaneOffline that came with the same notice.
    rig.engine().on_notice(Notice::OFFLINE, bp);
    REQUIRE(Bk::node(rig.engine(), node).offline);
    REQUIRE_FALSE(Bk::node(rig.engine(), node).reported_offline);
    const uint32_t d1 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d1 - d0) == 1u);

    // ... and the episode closes before the application drains, which cancels that owed report.
    rig.engine().on_notice(Notice::RECOVERED, bp);
    REQUIRE_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
    const uint32_t d2 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d2 - d1) == 1u); // BackplaneRecovered only — the cancelled NodeOffline costs nothing

    drain_filler(rig, filler);
    rig.set_drain_each_step(true);
    rig.run_superframes(4);

    // The NodeOffline is never delivered, and never counted either.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 0u);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d2);
    // What the application DOES get is the close of the episode it was told of ...
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    // ... and the two views agree about the module afterwards: told == latched, both ways.
    CHECK(Bk::node(rig.engine(), node).reported_suspect ==
          Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK(Bk::node(rig.engine(), node).reported_offline == Bk::node(rig.engine(), node).offline);
    CHECK(rig.engine().dropped_lifecycle_deliveries() +
              rig.engine().dropped_param_result_deliveries() ==
          rig.engine().dropped_deliveries());
}

TEST_CASE("#1066/#1061: an owed NodeRecovered CANCELLED by a fresh degrade of the same module is "
          "reported nowhere and counted nowhere — the told state is already converged") {
    // The third member of the cancelled-report class, and the one no earlier case covered: the
    // application was told SUSPECT, the episode closed against a FULL ring (so the NodeRecovered is
    // owed), and the module is suspect again before the application drains. The owed NodeRecovered
    // is cancelled — the application was told "suspect" and the module is suspect, so there is
    // nothing left to report and nothing lost from its view of the module's current state. What it
    // never learns is that the module was briefly live. Same ruling, same falsifier shape as the
    // case above.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    rig.engine().on_notice(Notice::SUSPECT, bp);
    rig.run_superframes(2);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).reported_suspect);

    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    const uint32_t d0 = rig.engine().dropped_lifecycle_deliveries();

    rig.engine().on_notice(Notice::RECOVERED, bp);
    REQUIRE_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
    REQUIRE(Bk::node(rig.engine(), node).reported_suspect); // the NodeRecovered is OWED
    const uint32_t d1 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d1 - d0) == 1u); // BackplaneRecovered only

    rig.engine().on_notice(Notice::SUSPECT, bp);
    REQUIRE(Bk::node(rig.engine(), node).suspect_or_worse);
    const uint32_t d2 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d2 - d1) == 1u); // BackplaneSuspect only — the cancelled NodeRecovered costs nothing

    drain_filler(rig, filler);
    rig.set_drain_each_step(true);
    rig.run_superframes(4);

    // Neither report is delivered: the told state never needed to move.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d2);
    CHECK(Bk::node(rig.engine(), node).reported_suspect ==
          Bk::node(rig.engine(), node).suspect_or_worse);
    CHECK(Bk::node(rig.engine(), node).reported_offline == Bk::node(rig.engine(), node).offline);
}

TEST_CASE("#1113: the per-superframe re-offer walks the WHOLE module address range — a report "
          "owed by the module at ADDR_module_max is delivered, not left behind at the end of the "
          "walk") {
    // reoffer_node_health() iterates ADDR_module_min..ADDR_module_max INCLUSIVE and upwards. Both
    // halves of that are load-bearing and neither was observable before this case: every other
    // case in this file runs one module, which R-06 puts on ADDR_module_min — the one address a
    // walk that stopped one short of the top, or ran downwards from the bottom, would still visit.
    // So this case puts the owed module on the LAST address instead, and asserts the same owe
    // property the cases above assert at the first one.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    for (unsigned id = omgp::ADDR_module_min; id < omgp::ADDR_module_max; ++id) {
        Bk::reserve_id(rig.engine(), static_cast<uint8_t>(id));
    }
    const uint8_t node = rig.bring_up(bp);
    REQUIRE(node == omgp::ADDR_module_max); // the precondition, not the property
    rig.recorder().clear();

    // Same shape as the first #1066 case: the ring is full when the cascade degrades the module,
    // so its NodeSuspect is owed and only the per-superframe re-offer can still deliver it.
    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.engine().on_notice(Notice::SUSPECT, bp);
    REQUIRE(Bk::node(rig.engine(), node).suspect_or_worse);
    drain_filler(rig, filler);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);

    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
}

TEST_CASE("#1113: a module whose NodeSuspect was DELIVERED and whose NodeOffline the full ring "
          "refused is still owed that NodeOffline — the re-offer skips per REPORT, not per "
          "module") {
    // The state reoffer_node_health()'s skip has to get right one report at a time: the suspect
    // pair AGREES (the application was told, and the module is still suspect) while the offline
    // pair does NOT (the module is offline and the application has not been told). Both conditions
    // of the skip are read together, so a record owing only its NodeOffline must not be passed
    // over because its suspect half is settled. Every #1066 case above refuses the NodeSuspect
    // first, which leaves the suspect half DISAGREEING and so says nothing about this one; the
    // cancelled-report cases just above close the episode instead of ever delivering the owed
    // NodeOffline, so they do not reach this state either.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();

    // The SUSPECT half lands with room: the application IS told the module is suspect.
    rig.engine().on_notice(Notice::SUSPECT, bp);
    REQUIRE(Bk::node(rig.engine(), node).suspect_or_worse);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    REQUIRE(Bk::node(rig.engine(), node).reported_suspect);

    // The OFFLINE half meets a full ring, so it alone is owed.
    rig.set_drain_each_step(false);
    const size_t filler = Bk::fill_lifecycle(rig.engine());
    rig.recorder().clear();
    rig.engine().on_notice(Notice::OFFLINE, bp);
    REQUIRE(Bk::node(rig.engine(), node).offline);
    REQUIRE_FALSE(Bk::node(rig.engine(), node).reported_offline);
    drain_filler(rig, filler);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 0u);

    // With room again the owed NodeOffline arrives, exactly once, and the settled suspect half is
    // not reported a second time with it.
    rig.set_drain_each_step(true);
    rig.run_superframes(3);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    rig.run_superframes(3);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);
}

// =================================================================================================
// #1461: a presence event the full §8a ring refuses is owed, and the module's health reports wait
// for it (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
// design choices", item 6; spec US5 AS1/AS4, FR-017, FR-022; data-model.md §7 "Presence precedes
// health", §8a)
// =================================================================================================

namespace {

// Where `kind` first appears for `node_id` in the delivered stream, or the stream's length.
size_t index_for(Rig& rig, LifecycleKind kind, uint8_t node_id) {
    const std::vector<Delivery>& stream = rig.recorder().deliveries;
    for (size_t i = 0; i < stream.size(); ++i) {
        if (stream[i].ev.kind == kind && stream[i].ev.node_id == node_id) {
            return i;
        }
    }
    return stream.size();
}

// The precondition of every case below: `bp`'s module completes discovery while the application is
// not draining and the ring is full, so its presence event is refused. The ring is filled through
// the seam; the discovery, and the refusal, are the production path's.
uint8_t discover_into_full_ring(Rig& rig, uint8_t bp, size_t& filler) {
    rig.set_drain_each_step(false);
    filler = Bk::fill_lifecycle(rig.engine());
    return rig.bring_up(bp);
}

} // namespace

TEST_CASE("#1461: a presence event the full §8a ring refuses is re-offered until it lands, once, "
          "and counted once") {
    Rig rig;
    size_t filler = 0;
    const uint32_t d0 = rig.engine().dropped_lifecycle_deliveries();
    const uint8_t node = discover_into_full_ring(rig, omgp::ADDR_backplane_min, filler);

    // The refusal is counted once, when it happens. The ring then stays full for several
    // superframes, so the re-offer runs several times; it is not a new loss each time.
    const uint32_t d1 = rig.engine().dropped_lifecycle_deliveries();
    CHECK((d1 - d0) == 1u);
    rig.run_superframes(4);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d1);

    drain_filler(rig, filler); // asserts that only filler was queued: the event was refused
    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
    // An edge still: once told, the application is not told again.
    rig.run_superframes(4);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRediscovered, node) == 0u);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d1);
    CHECK(rig.engine().dropped_deliveries() == d1);
}

TEST_CASE("#1461: a module that fails while its presence event is owed is reported discovered, "
          "then suspect, then offline") {
    // The reproducer #1451 recorded as not built. Every transition is the production path's: the
    // module's own GET_EVENTs are answered ERR_UNKNOWN_TARGET (trunk §8) until its own count
    // crosses TRUNK_suspect_after_failures, and the dwell runs out by itself.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    size_t filler = 0;
    const uint8_t node = discover_into_full_ring(rig, bp, filler);
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    rig.run_until([&] { return Bk::node(rig.engine(), node).suspect_or_worse; }, 400u);
    drain_filler(rig, filler);

    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    REQUIRE(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
    CHECK(index_for(rig, LifecycleKind::NodeDiscovered, node) <
          index_for(rig, LifecycleKind::NodeSuspect, node));

    rig.run_for(kModuleOfflineAfterSuspectUs + 4u * static_cast<uint64_t>(omgp::TRUNK_T_poll_us));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(index_for(rig, LifecycleKind::NodeSuspect, node) <
          index_for(rig, LifecycleKind::NodeOffline, node));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 1u);
}

TEST_CASE("#1461: no health report is delivered for a module whose presence event is still owed, "
          "even into a ring with room") {
    // The hold itself, apart from the order of the two re-offers: the application drains, and the
    // module degrades before the next superframe opens. The ring has room, so only the hold stops
    // the NodeSuspect from going first. The notices are injected, as in the #1066/#1061 counting
    // case above, to place them exactly between a drain and the next superframe.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    size_t filler = 0;
    const uint8_t node = discover_into_full_ring(rig, bp, filler);
    drain_filler(rig, filler);

    SECTION("suspect and offline are held, and follow the presence event") {
        rig.engine().on_notice(Notice::SUSPECT, bp);
        rig.engine().on_notice(Notice::OFFLINE, bp);
        REQUIRE(Bk::node(rig.engine(), node).offline);
        rig.engine().drain_callbacks();
        // The ring took what it was offered, so an absent NodeSuspect was held and not refused.
        REQUIRE(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 0u);

        rig.recorder().clear();
        rig.set_drain_each_step(true);
        rig.run_superframes(2);
        const std::vector<LifecycleKind> expected = {
            LifecycleKind::NodeDiscovered, LifecycleKind::NodeSuspect, LifecycleKind::NodeOffline};
        CHECK(rig.recorder().kinds() == expected);
    }

    SECTION("an episode that closes before the presence event lands is reported nothing") {
        // The convergence the #1066 cases pin: a report the state has moved past is not owed.
        rig.engine().on_notice(Notice::SUSPECT, bp);
        rig.engine().on_notice(Notice::RECOVERED, bp);
        REQUIRE_FALSE(Bk::node(rig.engine(), node).suspect_or_worse);
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 0u);

        rig.recorder().clear();
        rig.set_drain_each_step(true);
        rig.run_superframes(3);
        const std::vector<LifecycleKind> expected = {LifecycleKind::NodeDiscovered};
        CHECK(rig.recorder().kinds() == expected);
    }
}

TEST_CASE("#1461: the first presence event the application receives for a node id is "
          "NodeDiscovered, whatever was refused before it") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;

    SECTION("the presence event of a module that has left is not re-offered, and the id's next "
            "arrival is NodeDiscovered") {
        size_t filler = 0;
        const uint8_t node = discover_into_full_ring(rig, bp, filler);
        // The module leaves while the ring is still full, so its NodeRemoved is refused as well.
        rig.install_live(bp, 0x00u);
        rig.run_until([&] { return !rig.engine().node_in_use(node); }, 60u);
        drain_filler(rig, filler);
        rig.set_drain_each_step(true);
        rig.run_superframes(4);
        CHECK(rig.recorder().deliveries.empty()); // nothing about a module that is not there

        REQUIRE(rig.bring_up(bp) == node);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRediscovered, node) == 0u);
    }

    SECTION("a module that leaves with its presence event owed and the ring drained is reported "
            "NodeRemoved, as ruled, and nothing after it") {
        // Regression guard, NOT red evidence (it passes before the fix too). NodeRemoved is
        // reported whether or not the module's presence was (data-model.md §7); what the fix must
        // not add is a presence event AFTER it, for a module that is gone.
        size_t filler = 0;
        const uint8_t node = discover_into_full_ring(rig, bp, filler);
        drain_filler(rig, filler);
        const uint8_t empty[1] = {0x00u};
        omgp::l3::BpSlotMapResp vacated{};
        vacated.slot_count = 1;
        vacated.occupied.data = empty;
        vacated.occupied.len = 1;
        vacated.changed = vacated.occupied;
        rig.engine().reconcile_slot_map(bp, vacated, rig.now_us());
        rig.install_live(bp, 0x00u);

        rig.set_drain_each_step(true);
        rig.run_superframes(4);
        REQUIRE_FALSE(rig.engine().node_in_use(node));
        const std::vector<LifecycleKind> expected = {LifecycleKind::NodeRemoved};
        CHECK(rig.recorder().kinds() == expected);
    }

    SECTION("a refused NodeRediscovered is delivered as NodeRediscovered") {
        const uint8_t node = rig.bring_up(bp);
        REQUIRE(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 1u);
        rig.install_live(bp, 0x00u);
        rig.run_until([&] { return !rig.engine().node_in_use(node); }, 60u);
        size_t filler = 0;
        REQUIRE(discover_into_full_ring(rig, bp, filler) == node);
        drain_filler(rig, filler);

        rig.set_drain_each_step(true);
        rig.run_superframes(2);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRediscovered, node) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, node) == 0u);
    }
}

TEST_CASE("#1461: presence events owed at the first and the last module address land one at a "
          "time as room appears, and the one still waiting is not counted again") {
    // Two owed events, one free slot. The re-offer walks the whole module address range, and asks
    // for room before each event rather than once per walk.
    Rig rig;
    const uint8_t bp1 = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(bp1 + 1u);
    size_t filler = 0;
    const uint8_t first = discover_into_full_ring(rig, bp1, filler);
    for (unsigned id = omgp::ADDR_module_min + 1u; id < omgp::ADDR_module_max; ++id) {
        Bk::reserve_id(rig.engine(), static_cast<uint8_t>(id));
    }
    const uint8_t last = rig.bring_up(bp2);
    REQUIRE(first == omgp::ADDR_module_min);
    REQUIRE(last == omgp::ADDR_module_max);
    drain_filler(rig, filler);

    const size_t refilled = Bk::fill_lifecycle(rig.engine(), 1u);
    const uint32_t d0 = rig.engine().dropped_lifecycle_deliveries();
    rig.run_superframes(3);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d0);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().deliveries.size() == refilled + 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, first) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, last) == 0u);

    rig.set_drain_each_step(true);
    rig.run_superframes(2);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, first) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, last) == 1u);
    CHECK(rig.engine().dropped_lifecycle_deliveries() == d0);
}

TEST_CASE("R-03: every link::Notice reaches exactly one bounded core-side outcome") {
    // The forwarding MAP, enumerated over all seven values of link/link_types.hpp:99-107 — the
    // only way to state "none falls into a catch-all that discards it" as a check rather than as a
    // reading of the switch. That the tracker really produces these calls, from inside
    // on_result()/tick(), is the scripted AS6 cases' job, not this one's; this case calls the
    // listener directly, which is what makes it an oracle for the map alone.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    CoreEngine& engine = rig.engine();

    engine.on_notice(Notice::SUSPECT, bp);
    engine.on_notice(Notice::OFFLINE, bp);
    engine.on_notice(Notice::RECOVERED, bp);
    engine.on_notice(Notice::BUS_FAULT, 0);
    engine.on_notice(Notice::ALERT, 0);
    engine.on_notice(Notice::BUS_RECOVERED, 0);
    engine.drain_callbacks();

    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneOffline, bp) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::BackplaneRecovered, bp) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::BusFault, 0) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::BusRecovered, 0) == 1u);
    // ENROLLED is the seventh. data-model.md §7 allocates NO LifecycleKind for it: it is
    // BackplaneRecord::enrolled (§4), the precondition for this backplane's own status poll
    // (FR-002), and it is observable through backplane_enrolled() rather than as an event.
    CHECK(rig.engine().backplane_enrolled(bp));
    engine.on_notice(Notice::ENROLLED, omgp::ADDR_backplane_max);
    engine.drain_callbacks();
    CHECK(rig.engine().backplane_enrolled(omgp::ADDR_backplane_max));

    // ALERT is forwarded as nothing, DELIBERATELY and not as a catch-all: link/health.cpp:685-686
    // raises it in the same breath as BUS_FAULT ("one system alert per episode"), and
    // data-model.md §7 allocates no kind for it, so forwarding it could only duplicate the
    // BusFault already delivered — which spec US5 AS6's "told, distinct from any single node's own
    // transition" and SC-006's once-per-transition rule both forbid. Recorded in
    // docs/OPEN-QUESTIONS.md (2026-12-19). The check that it is silent: the six calls above
    // delivered exactly five lifecycle events plus the cascade below, and no sixth BusFault.
    CHECK(rig.recorder().count(LifecycleKind::BusFault) == 1u);

    // The cascade is part of the map, not a separate feature: SUSPECT/OFFLINE/BUS_FAULT each
    // degrade the modules behind that backplane and RECOVERED restores the ones they degraded
    // (R-03). Monotone WITHIN an episode, so the six calls above produce exactly two episodes for
    // this module — SUSPECT then OFFLINE then RECOVERED closes the first, and BUS_FAULT opens a
    // second with one more NodeSuspect (no NodeOffline: a bus fault degrades to SUSPECT, and
    // BUS_RECOVERED deliberately restores nothing, see on_notice()). This module's own counter is
    // clean, which is what makes it eligible for the restore in the first place.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, node) == 2u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, node) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, node) == 1u);
    CHECK(rig.recorder().index_of(LifecycleKind::NodeRecovered) <
          rig.recorder().index_of(LifecycleKind::BusFault));
    CHECK(Bk::node(rig.engine(), node).suspect_or_worse);
}

TEST_CASE("R-03: a bus-level notice names no node — the record at trunk address 0 is untouched") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.bring_up(bp);
    rig.recorder().clear();

    // ADDR_host is 0 (trunk §5) and is never a backplane, so a BUS_FAULT carrying addr 0 must not
    // be read as "the node at address 0 is suspect": every delivered bus-level event names node 0
    // because data-model.md §7 says it carries none, and no BackplaneRecord is mutated by it.
    rig.engine().on_notice(Notice::BUS_FAULT, 0);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneOffline) == 0u);
    CHECK_FALSE(rig.engine().backplane_enrolled(omgp::ADDR_host));
    CHECK(rig.recorder().count(LifecycleKind::BusFault) == 1u);

    // An address that is no backplane at all is ignored by bound, not followed into a table write.
    rig.recorder().clear();
    rig.engine().on_notice(Notice::SUSPECT, omgp::ADDR_host);
    rig.engine().on_notice(Notice::ENROLLED, omgp::ADDR_module_min);
    rig.engine().on_notice(Notice::OFFLINE, 0xFFu);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().deliveries.empty());
    CHECK_FALSE(rig.engine().backplane_enrolled(omgp::ADDR_module_min));
}

// =================================================================================================
// FR-021 and CLAUDE.md rules 3/5
// =================================================================================================

TEST_CASE("FR-021: run_superframe() invokes no callback, whatever it produces, and "
          "drain_callbacks(n) invokes at most n") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.set_drain_each_step(false);
    const uint8_t node = rig.bring_up(bp);

    // Presence, derived module liveness and forwarded backplane/bus health, all produced with no
    // drain at all in between.
    rig.install_live(bp, 0x00u);
    rig.run_superframes(6);
    rig.install_live(bp, 0x01u);
    rig.run_superframes(30);
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, kParamId, kParamScope, id) == CoreStatus::Ok);
        rig.run_superframes(6);
    }
    rig.go_silent(bp);
    rig.run_superframes(40);

    // Not one callback has fired: every outcome above is sitting on the §8a rings.
    REQUIRE(rig.recorder().deliveries.empty());
    REQUIRE(rig.recorder().result_ids.empty());
    CHECK(rig.engine().dropped_deliveries() == 0u);

    // A bounded drain invokes at most its budget.
    rig.engine().drain_callbacks(1);
    const size_t after_one = rig.recorder().deliveries.size() + rig.recorder().result_ids.size();
    CHECK(after_one <= 1u);
    rig.engine().drain_callbacks(2);
    CHECK(rig.recorder().deliveries.size() + rig.recorder().result_ids.size() <= after_one + 2u);

    // The rest arrive on an unbounded drain, and the run really did produce every kind this file
    // is about — a vacuous "no callback fired" would otherwise pass over an engine that produced
    // nothing at all.
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeRemoved) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeRediscovered) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::BusFault) >= 1u);
}

TEST_CASE("CLAUDE.md rule 5: the liveness and bus-fault paths allocate nothing after init") {
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    const uint8_t node = rig.bring_up(bp);
    rig.recorder().clear();
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        rig.module_drain_transaction(node);
    }
    REQUIRE(rig.recorder().count(LifecycleKind::NodeSuspect) == 1u);

    rig.set_drain_each_step(false);
    rig.detach_transcript();
    rig.recorder().deliveries.reserve(rig.recorder().deliveries.size() + 256u);
    rig.go_silent(bp);
    // Enough simulated time for the module's own OFFLINE step and the backplane's SUSPECT ->
    // OFFLINE -> BUS_FAULT sequence, all inside the guard.
    const int steps =
        static_cast<int>((kModuleOfflineAfterSuspectUs + 4u * omgp::TRUNK_T_poll_us) / byte_us());
    HEAP_FREE_SCOPE({
        for (int i = 0; i < steps; ++i) {
            rig.step_bare();
        }
        rig.engine().drain_callbacks(64);
    });
    // The guard would pass vacuously if nothing had happened.
    CHECK(rig.recorder().count(LifecycleKind::NodeOffline) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) >= 1u);
}

TEST_CASE("CLAUDE.md rule 4: the module thresholds ARE trunk §7's generated symbols") {
    // Not a behaviour check: the one place this file states, as a check, that the derived
    // module-level dwell is trunk §7's own period as the generated header gives it, in this
    // engine's own unit (research.md R-03, "for consistency of meaning"). What it catches is a
    // WRONG CONVERSION — ms read as us, or scaled by the wrong factor — rather than a boundary
    // case whose expected value was computed from the same mistake. What it does NOT catch is a
    // core/ that restated the period as a literal equal to the right answer: 1 000 000 us passes
    // this arithmetic exactly as the symbol does. The literal is tools/check_embedded.py's
    // business (./pipeline.sh quality), not this case's.
    //
    // The FACTOR is pinned here as a number on purpose. Written as
    // `TRUNK_offline_after_suspect_ms * kUsPerMs` the check would be core_types.hpp:102's own
    // definition restated — true for every value of kUsPerMs, including a wrong one — so it would
    // catch no wrong conversion at all. 1000 is the definition of a microsecond, not a protocol
    // value (rule 1/rule 4 reach the ms symbol, which IS taken from the generated header below).
    CHECK(omgp::core::kUsPerMs == 1000u);
    CHECK(kModuleOfflineAfterSuspectUs ==
          static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u);
    CHECK(omgp::TRUNK_suspect_after_failures > 1u);
}

TEST_CASE("US5 AS1/AS4 (#1353): a backplane outage reports no liveness for a module behind it the "
          "application was never told was discovered") {
    // The cascade path of :1287 above. degrade_nodes_behind() skips every node that is not
    // Discovered, so a backplane going SUSPECT/OFFLINE degrades only modules the application has
    // heard NodeDiscovered for. Without this case that gate was unpinned: removing it left all 35
    // unit binaries green (#1353 counterfactual run), while an occupied-but-unidentified slot
    // would be reported NodeSuspect/NodeOffline on its backplane's behalf.
    Rig rig;
    const uint8_t bp = omgp::ADDR_backplane_min;
    rig.arm_bridged_error(bp, omgp::ERR_UNKNOWN_TARGET);
    rig.run_superframes(40u);
    // Premise: the id is assigned, IDENTIFY was being asked, and the module was never discovered.
    REQUIRE(rig.engine().node_in_use(omgp::ADDR_module_min));
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, omgp::ADDR_module_min) >= 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
    rig.recorder().clear();

    rig.go_silent(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneOffline) == 1u; },
                  2000u);
    // The cascade really ran: the backplane itself was reported down.
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneOffline) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeSuspect, omgp::ADDR_module_min) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeOffline, omgp::ADDR_module_min) == 0u);

    rig.arm_answering(bp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u; },
                  400u);
    REQUIRE(rig.recorder().count(LifecycleKind::BackplaneRecovered) >= 1u);
    // Round-trip consistency only: this pins nothing on its own, because restore_nodes_behind()
    // returns early on !suspect_or_worse for a node the degrade path never touched, so it holds
    // however the restore gate is mutated. It is here so the case covers the whole blip, not
    // just the outage.
    CHECK(rig.recorder().count_for(LifecycleKind::NodeRecovered, omgp::ADDR_module_min) == 0u);
}
