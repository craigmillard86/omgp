// CoreEngine::set_param()/get_param() — spec FR-023/FR-024 end to end: the ENQUEUE side
// (tasks.md T026, made to pass by T027) and, below the `--- T030 ---` banner, the REPORTING side
// (T026's remaining cases, made to pass by T030). Driven against a real CoreEngine over the real
// link::Master and link::HealthTracker it owns, answered by MockL3Node (R-08) on a FakeClock: no
// hand-built frames, no wall clock (CLAUDE.md rule 3).
// Spec: specs/003-host-core-engine/spec.md FR-023 (a failed parameter operation is REPORTED,
// never dropped), FR-024 (GET_PARAM returns immediately with a correlation tag), FR-021 (no
// callback from run_superframe()); data-model.md §6 (ParamOpItem), §8 (ParamRequestId/
// ParamResult), §8a (the pending-delivery rings); research.md R-07 (three fixed rings), R-10
// (the opaque, reusable request id); contracts/core-cpp.md §Engine (set_param/get_param).
//
// WHAT THIS FILE IS AN ORACLE FOR, AND WHAT IT IS NOT (CLAUDE.md rule 11). The cases above the
// `--- T030 ---` banner are about what the two API calls ACCEPT, REFUSE and QUEUE, and about the
// request-id pool; what they assert about the wire is the negative FR-024 needs, that accepting an
// operation writes nothing. The cases below that banner are about the OUTCOME of an operation that
// has been issued: one scripted answer per transaction (MockL3Node's ParamStep) or none at all
// (SilenceStep), and the delivery it produces. Still NOT an oracle here: the REQUEST payload's own
// bytes (nothing reads a SET_PARAM off the wire, so a param_id carried wrongly into the request is
// invisible to this file unless the answer's echo disagrees with it — which the `an answer for a
// parameter or scope nobody asked about` case below does pin, since the double echoes the
// request's own fields back); the channel-switch and event paths (US3/US4); and anything about
// L2 retry policy, which is link::Master's and is consumed here, never asserted.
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

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::CoreStatus;
using omgp::core::DiscoveryState;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
using omgp::core::ParamOpItem;
using omgp::core::ParamRequestId;
using omgp::core::ParamResult;
using omgp::core::TranscriptEntry;
using omgp_test::DescChunkStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::ParamStep;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

// The private members these cases read. CoreEngineTestSeam is forward-declared and friended by
// core_engine.hpp precisely so a test can name them without a public setter existing; each test
// binary defines the accessors it needs (core_engine.hpp:82).
namespace omgp::core {
struct CoreEngineTestSeam {
    // The parameter ring itself: its depth is what "refuses, never drops" is asserted against,
    // and popping from it is how a case reaches the state the drain loop (T029) will create —
    // an operation no longer queued whose request id is still outstanding.
    static bool pop_param(CoreEngine& engine, ParamOpItem& out) {
        return engine.param_queue_.pop(out);
    }
    static size_t param_queued(CoreEngine& engine) {
        return engine.param_queue_.size();
    }
    // #1355: the suppression counter itself, so a case can stand it at its ceiling.
    static uint32_t& suppressed_param_reports(CoreEngine& engine) {
        return engine.suppressed_param_reports_;
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    // #1470: every request the engine begins, one line each (T023's sink).
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    // #1470: leaves the shared §8a lifecycle ring with no room, by the engine's own producer.
    static void fill_lifecycle(CoreEngine& engine) {
        while (!engine.pending_lifecycle_.full()) {
            REQUIRE(engine.enqueue_lifecycle(LifecycleEvent{}));
        }
    }
    // The producer T030 is on the real path: a decoded answer enqueued against its request id.
    // Used directly by the cases that want to reach delivery — and so the release of the id —
    // without an issued transaction, and to FILL the §8a ring to its capacity.
    static bool enqueue_param_result(CoreEngine& engine, ParamRequestId id,
                                     const ParamResult& result) {
        return engine.enqueue_param_result(id, result);
    }
    // The two §8a rings' depths, read WITHOUT delivering anything. This is what makes spec
    // FR-021's two halves separable: that a superframe ENQUEUED an outcome, and that it invoked
    // no callback while doing so. Reading them by draining would conflate the two.
    static size_t results_pending(CoreEngine& engine) {
        return engine.pending_param_results_.size();
    }
    static size_t lifecycle_pending(CoreEngine& engine, LifecycleKind kind) {
        size_t n = 0;
        for (size_t i = 0; i < engine.pending_lifecycle_.size(); ++i) {
            if (engine.pending_lifecycle_.at(i).kind == kind) {
                ++n;
            }
        }
        return n;
    }
    // The answer decoders themselves (protocol-l3 §3.1), called with bytes no MockL3Node script
    // can produce: the double answers every parameter request with that request's own response
    // opcode or an ERROR, so a truncated message, an unexpected opcode and an echo for the wrong
    // parameter are reachable only here. Same instrument, and the same reason, as
    // CoreEngine::reconcile_slot_map() being public — "for tests that want to hand the engine a
    // response the wire cannot carry" (core_engine.hpp).
    static ParamResult decode_get_answer(CoreEngine& engine, const uint8_t* resp, size_t len,
                                         uint8_t param_id, uint8_t scope) {
        return engine.decode_get_answer(resp, len, param_id, scope);
    }
    static ParamResult decode_set_answer(CoreEngine& engine, const uint8_t* resp, size_t len) {
        return engine.decode_set_answer(resp, len);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

// data-model.md §6/§8a: the parameter ring and the request-id space are both LIMIT_max_nodes
// deep (core_types.hpp's static_assert ties the id type to that capacity). By its symbol, never
// the literal (CLAUDE.md rule 4).
constexpr size_t kParamCapacity = omgp::LIMIT_max_nodes;

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// --- what the application sees -----------------------------------------------------------------

// Records every delivery, so a case can assert that NOTHING arrived during a superframe and
// then that exactly what was expected arrives on the following drain_callbacks() (spec FR-021).
struct Recorder {
    std::vector<LifecycleEvent> lifecycle;
    std::vector<ParamRequestId> result_ids;
    std::vector<ParamResult> results;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        static_cast<Recorder*>(ctx)->lifecycle.push_back(ev);
    }
    static void on_param_result(void* ctx, ParamRequestId id, ParamResult result) {
        Recorder* self = static_cast<Recorder*>(ctx);
        self->result_ids.push_back(id);
        self->results.push_back(result);
    }
    size_t deliveries() const {
        return lifecycle.size() + result_ids.size();
    }
    void clear() {
        lifecycle.clear();
        result_ids.clear();
        results.clear();
    }
    // Counted by KIND, not by ring depth: a case that silences a backplane to fail a parameter
    // transaction also earns that backplane's own BackplaneSuspect notices (R-03), which are a
    // different report about a different thing. Filtering is what keeps "exactly one
    // ParamSetFailed" an assertion about FR-023 and not about the health stream.
    size_t count(LifecycleKind kind) const {
        size_t n = 0;
        for (const LifecycleEvent& ev : lifecycle) {
            if (ev.kind == kind) {
                ++n;
            }
        }
        return n;
    }
    // The first delivered event of `kind`, or nullptr — so a case names the event it asserts on
    // rather than indexing a position the health stream could shift.
    const LifecycleEvent* first(LifecycleKind kind) const {
        for (const LifecycleEvent& ev : lifecycle) {
            if (ev.kind == kind) {
                return &ev;
            }
        }
        return nullptr;
    }
};

// --- the rig -----------------------------------------------------------------------------------

// A descriptor a real module could serve: built with the real DescriptorWriter, so the IDENTIFY
// response this rig scripts advertises a length and CRC the engine's own reassembly accepts.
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
    const char* name = "param-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x1234, 1, 1}) == omgp::l3::Status::Ok);
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    return d;
}

class Rig {
  public:
    Rig() : node_(clock_), descriptor_(make_descriptor()) {
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(node_, clock_, omgp::ADDR_host, callbacks_);
        // Every trunk address is ABSENT until scripted: an unscripted MockL3Node answers
        // ERR_UNKNOWN_OPCODE to everything, which is a valid L2 answer and would enrol all
        // fifteen addresses (contracts/mock-l3-node.md's unset-class rule).
        for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
            absent_[addr] = L3Step::of(SilenceStep{});
            node_.set_script(addr, &absent_[addr], 1);
        }
    }

    // One backplane with `slots` occupied slots, each answering IDENTIFY and READ_DESC from the
    // same descriptor — so every module reaches Discovered and is a legal parameter target.
    void install(uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        bp_addr_ = addr;
        slot_count_ = slot_count;
        occupied_ = occupied;
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify_for(descriptor_)}));
        steps.push_back(L3Step::of(DescChunkStep{descriptor_.bytes.data(),
                                                 static_cast<uint16_t>(descriptor_.bytes.size())}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    // Appends the answers this address gives to parameter requests, in order — one ParamStep per
    // SET_PARAM/GET_PARAM request, taken by the Param opcode class's own cursor
    // (contracts/mock-l3-node.md: "steps consumed in order per opcode class"), and the last one
    // repeating once they are spent. Re-installing the script resets every cursor, which is
    // harmless here: install()'s four discovery steps are then re-offered, and a rig whose modules
    // are already Discovered issues no further IDENTIFY or READ_DESC. Deliberately NO wildcard in
    // this script — a SilenceStep or ErrorStep is taken by the first request of ANY class, so the
    // status poll that opens every superframe would consume it before any parameter request could.
    void arm_params(const ParamStep* params, size_t count) {
        std::vector<L3Step>& steps = scripts_[bp_addr_];
        REQUIRE(steps.size() + count <= MockL3Node::kMaxScript);
        for (size_t i = 0; i < count; ++i) {
            steps.push_back(L3Step::of(params[i]));
        }
        node_.set_script(bp_addr_, steps.data(), steps.size());
    }
    void arm_params(const ParamStep& one) {
        arm_params(&one, 1);
    }

    // The backplane goes on answering for itself and gives nothing for a parameter request: the
    // wildcard is what a class with no step of its own falls back to, so not after arm_params().
    void arm_param_silence() {
        std::vector<L3Step>& steps = scripts_[bp_addr_];
        steps.push_back(L3Step::of(SilenceStep{}));
        node_.set_script(bp_addr_, steps.data(), steps.size());
    }

    // Makes this backplane answer NOTHING at all, so a transaction addressed to it or to one of
    // its modules ends in link::Master's own retry exhaustion (trunk §7) rather than in an L3
    // answer. A one-step {SilenceStep} script: the wildcard is the NODE's disposition, so every
    // opcode class falls back to it (contracts/mock-l3-node.md, and MockL3Node::set_script()'s
    // own note). Its modules keep their DiscoveryState — nothing un-discovers a node on a failed
    // transaction — so a queued parameter operation is still issued to one.
    void go_silent() {
        scripts_[bp_addr_].assign(1, L3Step::of(SilenceStep{}));
        node_.set_script(bp_addr_, scripts_[bp_addr_].data(), 1);
    }

    // Empties one slot UNDER whatever is queued for its module (spec FR-010). Two halves,
    // because either alone leaves the rig in a state no hardware reaches: the backplane's own
    // scripted slot-map answer is rewritten in place — leaving arm_params()' answers and the
    // discovery steps alone — so no later BP_SLOT_MAP poll re-reports the slot occupied and
    // re-discovers the module; and the engine is handed that same map AT ONCE, rather than at
    // the next T_poll, so the demand drain cannot issue the queued operation first. Calling
    // reconcile_slot_map() directly is what contracts/core-cpp.md makes it public for.
    void unplug_slot(uint8_t slot) {
        set_slot(slot, false);
    }

    // The MIRROR of unplug_slot(): a module appears in a slot that was empty, by the same two
    // halves and for the same reasons. This is how a case observes whether the engine can still
    // DISCOVER a slot (User Story 1 AS3) while something else is parked on a demand ring;
    // install() leaves a slot spare for it by counting more slots than it fills.
    void plug_slot(uint8_t slot) {
        set_slot(slot, true);
    }

    // #1355: the backplane reports a different slot_count, by the same two halves as
    // set_slot(). Slots past the new count are dropped from the occupancy, so a shrink releases
    // their ids through the slot_count path of reconcile_slot_map(), not the emptied-slot one.
    void resize(uint8_t slot_count) {
        slot_count_ = slot_count;
        occupied_ &= (1u << slot_count) - 1u;
        set_slot(0, (occupied_ & 1u) != 0u);
    }

    void set_slot(uint8_t slot, bool occupied) {
        std::vector<L3Step>& steps = scripts_[bp_addr_];
        REQUIRE(!steps.empty());
        if (occupied) {
            occupied_ |= (1u << slot);
        } else {
            occupied_ &= ~(1u << slot);
        }
        steps[0] = L3Step::of(SlotMapStep{slot_count_, occupied_, occupied_});
        node_.set_script(bp_addr_, steps.data(), steps.size());

        uint8_t bits[4] = {};
        const uint8_t bitmap_len = static_cast<uint8_t>((slot_count_ + 7u) / 8u);
        REQUIRE(bitmap_len <= sizeof bits);
        for (uint8_t i = 0; i < bitmap_len; ++i) {
            bits[i] = static_cast<uint8_t>((occupied_ >> (8u * i)) & 0xFFu);
        }
        omgp::l3::BpSlotMapResp resp{};
        resp.slot_count = slot_count_;
        resp.occupied.data = bits;
        resp.occupied.len = bitmap_len;
        resp.changed.data = bits;
        resp.changed.len = bitmap_len;
        engine_->reconcile_slot_map(bp_addr_, resp, now_us_);
    }

    // Drives superframes until `done()`, failing by NAME at the budget rather than leaving a
    // later assertion to report the absence. The budget is in superframe steps, not in time: a
    // parameter transaction concludes inside link::Master's own retry window and this rig never
    // waits on a clock reading (CLAUDE.md rule 3).
    template <typename Done> void run_until(const char* what, Done done) {
        for (uint64_t i = 0; i < kSettleSteps; ++i) {
            if (done()) {
                return;
            }
            step(byte_us());
        }
        if (!done()) {
            FAIL("timed out after " << kSettleSteps << " superframes waiting for " << what);
        }
    }

    // Advance the simulated clock, let the double release what is due, hand the engine the same
    // instant. The only place time moves in this file (CLAUDE.md rule 3).
    void step(uint64_t step_us) {
        now_us_ += step_us;
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
    }

    // Drives until `want` modules are Discovered, or fails naming what it got. Bounded by a
    // stall check rather than a flat step budget: a rig that stops making progress fails here,
    // at the stall, instead of spending the whole budget first.
    void run_until_discovered(size_t want) {
        size_t seen = discovered_count();
        uint64_t idle = 0;
        while (seen < want) {
            step(byte_us());
            const size_t now = discovered_count();
            if (now != seen) {
                seen = now;
                idle = 0;
            } else if (++idle >= kStallSteps) {
                FAIL("discovery stalled with " << seen << " of " << want << " modules discovered");
            }
        }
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

    // The first Discovered module id, which the cases use as their parameter target.
    uint8_t a_discovered_node() const {
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            if (engine_->discovery_state(static_cast<uint8_t>(id)) == DiscoveryState::Discovered) {
                return static_cast<uint8_t>(id);
            }
        }
        FAIL("no module reached Discovered");
        return 0;
    }

    // An id inside the module window that no slot is occupying, so it is a legal uint8_t the
    // engine must refuse as NotDiscovered rather than a malformed one.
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
    // A generous bound on run_until_discovered()'s no-progress window: three status polls, a
    // handful of demand items and one enrolment probe, at one engine call per byte time.
    static constexpr uint64_t kStallSteps = 1200;
    // run_until()'s budget. Generous against the longest wait any case here asks for: a parameter
    // transaction that gets no answer, behind a status poll that got none either, is two full
    // link::Master retry windows (trunk §7, MEASURED ~1270 us each) at one engine call per byte
    // time. Well inside TRUNK_offline_after_suspect_ms, so a silenced backplane in these cases
    // never reaches a declared bus fault — which would stop demand traffic (FR-003) and so stop
    // the very transaction the case is waiting on.
    static constexpr uint64_t kSettleSteps = 4000;

    static omgp::l3::StatusBlock ready_status() {
        omgp::l3::StatusBlock b{};
        b.state = omgp::STATE_READY; // protocol-l3 §3.3: a value the codec's range check accepts
        b.active_channel = 0;
        b.bypass = 0;
        b.fault_code = 0;
        b.uptime_s = 1;
        b.event_pending = 0;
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
    Recorder recorder_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
    std::vector<L3Step> scripts_[omgp::link::kAddrCount];
    L3Step absent_[omgp::link::kAddrCount];
    uint64_t now_us_ = 0;
    uint8_t bp_addr_ = omgp::ADDR_backplane_min; // the one install() scripted
    uint8_t slot_count_ = 0;                     // install()'s own, so unplug_slot() can rebuild
    uint32_t occupied_ = 0;                      // the scripted map's current occupancy
};

// One backplane, four modules, all Discovered — the parameter target of every case below.
// Takes the Rig by reference rather than returning one: the engine holds a reference to the
// Rig's own MockL3Node, so a Rig that moved after construction would leave it dangling.
void bring_up(Rig& rig) {
    rig.install(omgp::ADDR_backplane_min, 4, 0x0Fu);
    rig.run_until_discovered(4);
}

// bring_up() plus a clean slate: discovery's own NodeDiscovered events delivered and forgotten,
// and nothing left queued on either §8a ring, so what a case then reads off those rings is its
// own parameter traffic and not User Story 1's.
void bring_up_quiet(Rig& rig) {
    bring_up(rig);
    rig.engine().drain_callbacks();
    REQUIRE(rig.engine().dropped_deliveries() == 0u);
    REQUIRE(Bk::results_pending(rig.engine()) == 0u);
    rig.recorder().clear();
}

// bring_up_quiet() on a backplane with FIVE slots and only four of them filled, so a case can
// plug a module into the fifth later and ask whether the engine still discovers it.
void bring_up_quiet_with_spare(Rig& rig) {
    rig.install(omgp::ADDR_backplane_min, 5, 0x0Fu);
    rig.run_until_discovered(4);
    rig.engine().drain_callbacks();
    REQUIRE(rig.engine().dropped_deliveries() == 0u);
    REQUIRE(Bk::results_pending(rig.engine()) == 0u);
    rig.recorder().clear();
}

// How many Sets strand_a_ring_of_sets() queues: as many as the §8a lifecycle ring has slots for a
// ParamSetFailed. The ring keeps its last kLifecycleReserveSlots for presence and health notices
// (#1348), so this is that much short of its capacity.
constexpr size_t kStrandedSets = omgp::LIMIT_max_nodes - omgp::core::kLifecycleReserveSlots;

// Queues kStrandedSets Sets for slot `slot`'s module, empties that slot under them (FR-010) and
// runs the resulting drop burst to a standstill with NO application drain — the real path's own
// timing, for the reason the `WHOLE RING` case states. Leaves the shared §8a lifecycle ring with no
// room for another ParamSetFailed (the departure's own NodeRemoved plus every report that fitted)
// and one item carried over in the parameter ring with nowhere to report. Returns what is still
// queued, which every caller asserts is exactly one.
size_t strand_a_ring_of_sets(Rig& rig, uint8_t slot) {
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0}); // the module WOULD answer, were it there
    for (size_t i = 0; i < kStrandedSets; ++i) {
        REQUIRE(engine.set_param(target, static_cast<uint8_t>(i & 0x7Fu), 0, 100) ==
                CoreStatus::Ok);
    }
    REQUIRE(Bk::param_queued(engine) == kStrandedSets);

    rig.unplug_slot(slot);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);
    rig.run_until("the drop burst to start", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) > 0u;
    });
    for (int i = 0; i < 64; ++i) { // every pass the burst can make, run to a standstill
        rig.step(byte_us());
    }
    REQUIRE(engine.dropped_deliveries() == 0u); // nothing counted away; see the `WHOLE RING` case
    return Bk::param_queued(engine);
}

} // namespace

TEST_CASE("set_param/get_param: an operation naming a node that is not Discovered is refused, "
          "and nothing is queued [params][us2]") {
    // spec FR-023's precondition and contracts/core-cpp.md's CoreStatus::NotDiscovered: a
    // parameter operation is addressed to a module whose descriptor is known. Refused, not
    // queued against an id whose meaning may change before the item is issued.
    Rig rig;
    bring_up(rig);
    const uint8_t absent = rig.an_undiscovered_node();
    const size_t queued_before = Bk::param_queued(rig.engine());

    ParamRequestId id = 0;
    CHECK(rig.engine().set_param(absent, 1, 0, 100) == CoreStatus::NotDiscovered);
    CHECK(rig.engine().get_param(absent, 1, 0, id) == CoreStatus::NotDiscovered);
    CHECK(Bk::param_queued(rig.engine()) == queued_before);

    SECTION("an id outside the module window is refused the same way, not indexed into the table") {
        // CLAUDE.md rule 7 at the API boundary: every uint8_t is an input here, including the
        // backplane addresses below the module window and the broadcast address above it.
        CHECK(rig.engine().set_param(omgp::ADDR_backplane_min, 1, 0, 100) ==
              CoreStatus::NotDiscovered);
        CHECK(rig.engine().set_param(0xFF, 1, 0, 100) == CoreStatus::NotDiscovered);
        CHECK(rig.engine().get_param(0x00, 1, 0, id) == CoreStatus::NotDiscovered);
        CHECK(Bk::param_queued(rig.engine()) == queued_before);
    }
}

TEST_CASE("set_param: a value the protocol cannot carry is refused at the API boundary, not "
          "queued to fail later [params][us2]") {
    // protocol/omgp-protocol.yaml gives SET_PARAM's value `max: 4095` and l3::encode_set_param
    // returns Status::OutOfRange above it. Refusing at the boundary is what makes the refusal
    // REACH the caller: an item queued with such a value could only fail at issue time, where
    // the sole report channel is FR-023's ParamSetFailed — a report about the application's own
    // programming error, delivered superframes later. The bound is the generated symbol
    // (CLAUDE.md rule 4), so a YAML change moves this case with it.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();
    const size_t queued_before = Bk::param_queued(rig.engine());

    CHECK(rig.engine().set_param(node, 1, 0, omgp::LIMIT_param_value_max + 1) ==
          CoreStatus::InvalidValue);
    CHECK(Bk::param_queued(rig.engine()) == queued_before);
    CHECK(rig.engine().set_param(node, 1, 0, 0xFFFFu) == CoreStatus::InvalidValue);
    CHECK(Bk::param_queued(rig.engine()) == queued_before);

    SECTION(
        "the greatest value the protocol CAN carry is accepted, so the bound is not off by one") {
        CHECK(rig.engine().set_param(node, 1, 0, omgp::LIMIT_param_value_max) == CoreStatus::Ok);
        CHECK(Bk::param_queued(rig.engine()) == queued_before + 1);
    }
}

TEST_CASE("get_param: the request id is returned by the call itself, before any superframe and "
          "with nothing written to the wire [params][us2]") {
    // spec FR-024: "A GET_PARAM call MUST return immediately having queued the request". The
    // discriminating half is the wire: a call that transacted would have written bytes, so the
    // byte count taken either side of it is what tells "queued" from "sent".
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();
    const size_t requests_before = rig.node().requests_seen();

    ParamRequestId id = 0xA5; // a value the call must overwrite, not leave as it found it
    const CoreStatus st = rig.engine().get_param(node, 2, 0, id);

    CHECK(st == CoreStatus::Ok);
    CHECK(Bk::param_queued(rig.engine()) == 1u);
    CHECK(rig.node().requests_seen() == requests_before);
    // The id space is the FIFO's capacity (data-model.md §8), so every issued id is addressable
    // within it — the property a delivery correlating against the id pool depends on.
    CHECK(id < kParamCapacity);

    SECTION("set_param likewise queues without transacting") {
        CHECK(rig.engine().set_param(node, 2, 0, 1) == CoreStatus::Ok);
        CHECK(Bk::param_queued(rig.engine()) == 2u);
        CHECK(rig.node().requests_seen() == requests_before);
    }
}

TEST_CASE("get_param: two outstanding requests for the same node, parameter and scope get "
          "distinct ids [params][us2]") {
    // research.md R-10's whole reason for an opaque id: keying by (node_id, param_id) would make
    // two outstanding calls for the same pair indistinguishable to the caller on delivery.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();

    ParamRequestId first = 0, second = 0;
    REQUIRE(rig.engine().get_param(node, 7, 0, first) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 7, 0, second) == CoreStatus::Ok);

    CHECK(first != second);
    CHECK(Bk::param_queued(rig.engine()) == 2u);

    SECTION("and each queued item carries its own id, in arrival order (R-07 FIFO)") {
        ParamOpItem item{};
        REQUIRE(Bk::pop_param(rig.engine(), item));
        CHECK(item.kind == ParamOpItem::Kind::Get);
        CHECK(item.node_id == node);
        CHECK(item.param_id == 7u);
        CHECK(item.scope == 0u);
        CHECK(item.request_id == first);
        REQUIRE(Bk::pop_param(rig.engine(), item));
        CHECK(item.request_id == second);
    }
}

TEST_CASE("set_param: the queued item carries every field the caller passed, and no other "
          "[params][us2]") {
    // What the drain loop (T029) will encode is this item, so each field is asserted against a
    // value distinct from the others AND from 42 — the constant Mull's cxx_assign_const stores,
    // which an assertion against a field's default or against 42 itself could not tell apart
    // from the real assignment.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();

    REQUIRE(rig.engine().set_param(node, 7, 3, 1234) == CoreStatus::Ok);

    ParamOpItem item{};
    REQUIRE(Bk::pop_param(rig.engine(), item));
    CHECK(item.node_id == node);
    CHECK(item.kind == ParamOpItem::Kind::Set);
    CHECK(item.param_id == 7u);
    CHECK(item.scope == 3u);
    CHECK(item.value == 1234u);
    // data-model.md §6: a Set carries no request id, so nothing was taken from R-10's pool —
    // the property the "every id outstanding" case below relies on to keep Sets admissible.
    CHECK(item.request_id == 0u);

    SECTION("two identical calls queue two identically-encoding items (CLAUDE.md rule 2)") {
        // L3 sets are ABSOLUTE: the queued value is the caller's, never a delta computed from a
        // value read back, so a retry at any layer is safe.
        REQUIRE(rig.engine().set_param(node, 7, 3, 1234) == CoreStatus::Ok);
        REQUIRE(rig.engine().set_param(node, 7, 3, 1234) == CoreStatus::Ok);
        ParamOpItem a{}, b{};
        REQUIRE(Bk::pop_param(rig.engine(), a));
        REQUIRE(Bk::pop_param(rig.engine(), b));
        CHECK(a.node_id == b.node_id);
        CHECK(a.param_id == b.param_id);
        CHECK(a.scope == b.scope);
        CHECK(a.value == b.value);
        CHECK(a.kind == b.kind);
    }
}

TEST_CASE("get_param: a request id is released when its result is delivered, and only then "
          "[params][us2]") {
    // R-10's "reused once its result has been delivered", which is the whole reason the pool is
    // a uint8_t sized against the FIFO rather than a growing counter. The release point is
    // drain_callbacks(), so this case exhausts the pool, delivers ONE result through the §8a
    // ring (the producer T030 will be), and shows the freed id — and only it — comes back.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();
    // Discovery's own NodeDiscovered events are still queued, and drain_callbacks() ALTERNATES
    // between the two §8a rings — so a budget of one spent while the lifecycle ring is
    // non-empty may serve that ring instead. Emptied here so the single delivery below is
    // unambiguously the parameter result's.
    rig.engine().drain_callbacks(kParamCapacity * 2u);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);

    std::vector<ParamRequestId> ids;
    for (size_t i = 0; i < kParamCapacity; ++i) {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, 3, 0, id) == CoreStatus::Ok);
        ids.push_back(id);
        ParamOpItem item{};
        REQUIRE(Bk::pop_param(rig.engine(), item)); // in flight: dequeued, result still pending
    }
    ParamRequestId fresh = 0xA5;
    REQUIRE(rig.engine().get_param(node, 3, 0, fresh) == CoreStatus::RequestIdReused);

    // Queued but NOT yet delivered: the id is still outstanding, so the pool is still empty.
    ParamResult result{};
    result.ok = true;
    result.value = 7;
    REQUIRE(Bk::enqueue_param_result(rig.engine(), ids[3], result));
    CHECK(rig.engine().get_param(node, 3, 0, fresh) == CoreStatus::RequestIdReused);

    // Delivered: now that id, and no other, is available again.
    rig.recorder().result_ids.clear();
    rig.engine().drain_callbacks(1);
    REQUIRE(rig.recorder().result_ids.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == ids[3]);

    REQUIRE(rig.engine().get_param(node, 3, 0, fresh) == CoreStatus::Ok);
    CHECK(fresh == ids[3]);
    // And the pool is empty again: one released, one taken.
    ParamRequestId again = 0xA5;
    CHECK(rig.engine().get_param(node, 3, 0, again) == CoreStatus::RequestIdReused);
    CHECK(again == 0xA5);
}

TEST_CASE("get_param: a ring that is full of gets is refused as QueueFull, not RequestIdReused "
          "[params][us2]") {
    // The two refusals are reachable together — every queued Get holds an id, so a ring filled
    // with Gets exhausts the pool at the same moment — and the ring is checked FIRST, so that
    // is the status the caller sees. Pinned because the alternative order is observationally
    // different only in this state, and it is the state a parameter burst actually reaches.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();

    for (size_t i = 0; i < kParamCapacity; ++i) {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, 3, 0, id) == CoreStatus::Ok);
    }
    REQUIRE(Bk::param_queued(rig.engine()) == kParamCapacity);

    ParamRequestId refused = 0xA5;
    CHECK(rig.engine().get_param(node, 3, 0, refused) == CoreStatus::QueueFull);
    CHECK(refused == 0xA5);
}

TEST_CASE("set_param: a full parameter ring refuses the next operation and queues nothing "
          "[params][us2]") {
    // data-model.md §6/§8a's drop-newest rule at the API boundary: CoreStatus::QueueFull is a
    // refusal the caller can act on, where a silent drop would make FR-023's "never dropped"
    // false before the operation ever reached the wire. Fills by its generated capacity symbol.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();

    for (size_t i = 0; i < kParamCapacity; ++i) {
        REQUIRE(rig.engine().set_param(node, 1, 0, 1) == CoreStatus::Ok);
    }
    REQUIRE(Bk::param_queued(rig.engine()) == kParamCapacity);

    CHECK(rig.engine().set_param(node, 1, 0, 1) == CoreStatus::QueueFull);
    CHECK(Bk::param_queued(rig.engine()) == kParamCapacity);

    SECTION("get_param is refused by the same ring, and takes no request id when it is") {
        // The id pool must not leak on a refused call: an id claimed and then abandoned is one
        // the pool never gets back, since R-10 releases an id only when its result is delivered.
        ParamRequestId id = 0;
        CHECK(rig.engine().get_param(node, 1, 0, id) == CoreStatus::QueueFull);
        CHECK(Bk::param_queued(rig.engine()) == kParamCapacity);

        ParamOpItem item{};
        REQUIRE(Bk::pop_param(rig.engine(), item));
        CHECK(rig.engine().get_param(node, 1, 0, id) == CoreStatus::Ok);
        CHECK(id < kParamCapacity);
    }
}

TEST_CASE("get_param: with every request id outstanding the next call is refused, and an id is "
          "reusable once its result has been delivered [params][us2]") {
    // R-10: the id space is scoped to OUTSTANDING requests and sized against the FIFO's
    // capacity, so it can only be exhausted once items have left the ring while their results
    // are still undelivered — the state the drain loop (T029) creates and this case reaches by
    // popping the ring through the seam. CoreStatus::RequestIdReused is that refusal.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();

    std::vector<ParamRequestId> ids;
    for (size_t i = 0; i < kParamCapacity; ++i) {
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, 3, 0, id) == CoreStatus::Ok);
        ids.push_back(id);
        ParamOpItem item{};
        REQUIRE(Bk::pop_param(rig.engine(), item)); // in flight: dequeued, result still pending
    }
    // Every id is distinct, which is what makes the pool exhausted rather than merely busy.
    for (size_t i = 0; i < ids.size(); ++i) {
        for (size_t j = i + 1; j < ids.size(); ++j) {
            REQUIRE(ids[i] != ids[j]);
        }
    }
    REQUIRE(Bk::param_queued(rig.engine()) == 0u);

    ParamRequestId refused = 0xA5;
    CHECK(rig.engine().get_param(node, 3, 0, refused) == CoreStatus::RequestIdReused);
    CHECK(refused == 0xA5); // untouched on refusal
    CHECK(Bk::param_queued(rig.engine()) == 0u);

    SECTION("a set_param is still accepted: it takes no id, so the pool does not gate it") {
        CHECK(rig.engine().set_param(node, 3, 0, 1) == CoreStatus::Ok);
    }
}

TEST_CASE("FR-021: accepting a parameter operation and running superframes invokes no callback "
          "[params][us2]") {
    // spec FR-021 / data-model.md §8a: run_superframe() enqueues, drain_callbacks() delivers.
    // This is asserted here for the engine body at THIS head — with a parameter ring that
    // nothing drains yet — and is not a standing guard for the bodies T029/T030 add: their own
    // tests must re-assert it once a queued operation can complete.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.recorder().lifecycle.clear();
    rig.recorder().result_ids.clear();
    rig.recorder().results.clear();

    ParamRequestId id = 0;
    REQUIRE(rig.engine().set_param(node, 4, 0, 9) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 4, 0, id) == CoreStatus::Ok);
    for (int i = 0; i < 20; ++i) {
        rig.step(byte_us());
    }

    CHECK(rig.recorder().deliveries() == 0u);
}

// === --- T030 --- the REPORTING side: FR-023/FR-024, one outcome per operation, never silence ==

TEST_CASE("FR-024: a Get answered with a GET_PARAM response delivers that value under the id "
          "get_param returned [params][us2]") {
    // spec FR-024's later half (the immediate half is the `the request id is returned by the call
    // itself` case above): "the value or failure is delivered later, tagged for matching".
    // protocol-l3 §3.1: GET_PARAM's response carries param_id, scope and a u16 value, decoded
    // here by l3::decode_get_param_resp and by nothing hand-rolled (R-02).
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    // Distinct from each other, from the param_id and scope asked below, and from 42 (Mull's
    // cxx_assign_const constant), so a field or id carried from the wrong place is visible.
    rig.arm_params(ParamStep{true, 1234, 0});

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 7, 2, id) == CoreStatus::Ok);
    rig.run_until("the GET_PARAM answer to be enqueued",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });

    // spec FR-021: the superframes that issued and completed this transaction called back zero
    // times. Asserted BEFORE the drain, which is the only thing that can change it.
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    CHECK(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].value == 1234u);
    // data-model.md §8's other half: `reason` is meaningful only when !ok, so a delivered value
    // carries none. The mirror of `a failure never carries a value` (the TOTAL-decode case below):
    // an application that reads both fields must not find a failure cause beside a good value.
    CHECK(rig.recorder().results[0].reason == 0u);
    // A Get's outcome is a ParamResult, never a lifecycle event (data-model.md §7's own note on
    // ParamSetFailed: "Set only; a Get failure is a ParamResult").
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
}

TEST_CASE("FR-023: a Get answered ERROR is delivered as a not-ok result carrying that code, under "
          "the same id [params][us2]") {
    // spec FR-023: a module error response "MUST reach the application naming the operation and
    // the reason". protocol-l3 §3.1: the failure arrives as opcode OP_ERROR with flags.error set,
    // whose code l3::decode_error_resp reads. The code is a generated symbol (CLAUDE.md rule 1),
    // so a YAML renumbering moves this case with it.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_UNKNOWN_TARGET});

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 3, 0, id) == CoreStatus::Ok);
    rig.run_until("the ERROR answer to be enqueued",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    CHECK_FALSE(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].reason == omgp::ERR_UNKNOWN_TARGET);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
}

TEST_CASE("FR-023: a Get whose transaction never answers is delivered as a not-ok result, not "
          "left pending for ever [params][us2]") {
    // FR-023's "or exhaustion of the link layer's own retry": link::Master has already retried
    // this transaction per trunk §7 and given up, and no core-level retry exists (that policy is
    // L2's — docs/OPEN-QUESTIONS.md 2026-09-06). The report carries no L3 error code, because
    // there was no answer to read one from.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 5, 1, id) == CoreStatus::Ok);
    rig.go_silent(); // after queuing, so the operation is issued before the answers stop
    rig.run_until("the retry-exhausted Get to be reported",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    CHECK_FALSE(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].reason == omgp::core::kParamFailureNoErrorCode);
    // The reason is NOT a protocol error code dressed up as one: the two vocabularies stay
    // distinguishable, which is what lets an application tell "the module refused" from "the
    // module never answered" (data-model.md §8's "or a link/transaction-level failure").
    CHECK(rig.recorder().results[0].reason != omgp::ERR_BUSY);
    CHECK(rig.recorder().results[0].reason != omgp::ERR_INTERNAL);
}

TEST_CASE("FR-023: a Set answered ERROR enqueues exactly one ParamSetFailed naming the parameter "
          "and the reason [params][us2]") {
    // data-model.md §7: a Set's failure is a LifecycleEvent (ParamSetFailed, failed_param_id +
    // failed_reason), because a Set carries no request id to tag a ParamResult with (§6).
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});

    REQUIRE(rig.engine().set_param(node, 9, 1, 300) == CoreStatus::Ok);
    rig.run_until("the failed Set to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    CHECK(rig.recorder().deliveries() == 0u);
    // A Set takes no request id, so its failure must not arrive on the result ring under some
    // id the caller never saw.
    CHECK(Bk::results_pending(rig.engine()) == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == node);
    CHECK(ev->failed_param_id == 9u);
    CHECK(ev->failed_reason == omgp::ERR_NOT_PERMITTED);
    CHECK(rig.recorder().results.empty());
}

TEST_CASE("FR-023: a Set whose transaction never answers is reported too, with no L3 code "
          "[params][us2]") {
    // The second of FR-023's two routes for a Set, and the one a module cannot produce: trunk
    // §7's retries are spent inside link::Master and the transaction's own Failed event is the
    // only notice of it.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();

    REQUIRE(rig.engine().set_param(node, 11, 0, 7) == CoreStatus::Ok);
    rig.go_silent();
    rig.run_until("the retry-exhausted Set to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == node);
    CHECK(ev->failed_param_id == 11u);
    CHECK(ev->failed_reason == omgp::core::kParamFailureNoErrorCode);
    CHECK(rig.recorder().results.empty());
}

TEST_CASE("protocol-l3 §3.1: a Set accepted with the empty response is SILENT — nothing is "
          "delivered for it at all [params][us2]") {
    // §3.1: "a SET_PARAM success response is empty (acceptance); failures arrive as ERROR". A
    // Set carries no request id (data-model.md §6), so success has nothing to report against and
    // must report nothing — the other half of FR-023, which is about failures only.
    //
    // The DISCRIMINATING part is the Get queued behind it: without it, "no delivery yet" and "no
    // delivery ever" are the same observation. The Get's own result arrives only after the Set's
    // transaction has concluded (R-07's ring is FIFO), so one delivery in total is what proves
    // the accepted Set contributed none.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const ParamStep answers[] = {ParamStep{true, 0, 0},    // the Set: accepted
                                 ParamStep{true, 555, 0}}; // the Get behind it
    rig.arm_params(answers, 2);

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().set_param(node, 6, 0, 2048) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 6, 0, id) == CoreStatus::Ok);
    rig.run_until("the Get behind the accepted Set to be answered",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });

    CHECK(Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 0u);
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    CHECK(rig.recorder().results[0].value == 555u);
    CHECK(rig.recorder().deliveries() == 1u); // the Get's, and nothing else
}

TEST_CASE("FR-021/R-04: a Set failure and a Get value complete inside superframes that call back "
          "zero times, and idle superframes deliver nothing more [params][us2]") {
    // The FR-021 case above this banner is explicit that it guards only the engine body that
    // existed before a queued operation could complete, and that "their own tests must re-assert
    // it once a queued operation can complete". This is that re-assertion, with both report
    // channels in flight at once.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const ParamStep answers[] = {ParamStep{false, 0, omgp::ERR_INTERNAL}, ParamStep{true, 77, 0}};
    rig.arm_params(answers, 2);

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().set_param(node, 8, 0, 1) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 8, 0, id) == CoreStatus::Ok);
    rig.run_until("both parameter operations to be reported", [&] {
        return Bk::results_pending(rig.engine()) == 1u &&
               Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().results[0].value == 77u);

    // And the delivery count does not grow with idle superframes: one outcome per operation, not
    // one per superframe that observes the operation's record.
    const size_t delivered = rig.recorder().deliveries();
    for (int i = 0; i < 40; ++i) {
        rig.step(byte_us());
    }
    rig.engine().drain_callbacks();
    CHECK(rig.recorder().deliveries() == delivered);
}

TEST_CASE("R-10: two Gets outstanding for the same node, parameter and scope are delivered under "
          "their own ids with their own values [params][us2]") {
    // The delivery half of the `two outstanding requests ... get distinct ids` case above: an
    // opaque id is only useful if the VALUE it carries is the one its own request asked for.
    // Keyed by (node_id, param_id) these two would be indistinguishable on delivery, which is
    // research.md R-10's whole reason for existing.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const ParamStep answers[] = {ParamStep{true, 111, 0}, ParamStep{true, 222, 0}};
    rig.arm_params(answers, 2);

    ParamRequestId first = 0, second = 0;
    REQUIRE(rig.engine().get_param(node, 7, 0, first) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 7, 0, second) == CoreStatus::Ok);
    REQUIRE(first != second);
    rig.run_until("both Gets to be answered",
                  [&] { return Bk::results_pending(rig.engine()) == 2u; });
    CHECK(rig.recorder().deliveries() == 0u);

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 2u);
    // R-07's ring is FIFO and the double answers in script order, so the first request's own
    // answer is 111 and the second's is 222 — the correlation, not merely two deliveries.
    CHECK(rig.recorder().result_ids[0] == first);
    CHECK(rig.recorder().results[0].value == 111u);
    CHECK(rig.recorder().result_ids[1] == second);
    CHECK(rig.recorder().results[1].value == 222u);
}

TEST_CASE("FR-023: an ERR_BUSY answer is REPORTED, not retried, and leaves the parameter ring "
          "empty [params][us2]") {
    // trunk §8/§10.5 leave the persistent-busy bound at L2 (docs/OPEN-QUESTIONS.md 2026-09-06),
    // and no core-level retry, backoff or coalescing policy exists. So ERR_BUSY is an ANSWER
    // here: one report, and the operation is over. A re-queue would be visible as a non-empty
    // ring, and would be the start of a core-level retry policy nobody ruled.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_BUSY});

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 4, 0, id) == CoreStatus::Ok);
    rig.run_until("the ERR_BUSY answer to be reported",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });

    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK_FALSE(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].reason == omgp::ERR_BUSY);
    CHECK(Bk::param_queued(rig.engine()) == 0u);

    SECTION("and stays empty: no later superframe re-issues it") {
        for (int i = 0; i < 200; ++i) {
            rig.step(byte_us());
        }
        CHECK(Bk::param_queued(rig.engine()) == 0u);
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().results.size() == 1u);
    }
}

TEST_CASE("data-model.md §8a: a full result ring refuses the NEWEST arrival and counts it, never "
          "evicting a queued delivery [params][us2]") {
    // §8a's drop-newest rule on the reporting side. Filled through the seam rather than by 128
    // real transactions, because what is under test is the enqueue point's behaviour on a full
    // ring, not the wire. The ARRIVAL is a real one: a Get answered over the wire, so the
    // refusal happens where T030's own enqueue is.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 1234, 0});

    for (size_t i = 0; i < kParamCapacity; ++i) {
        ParamResult filler{};
        filler.ok = true;
        filler.value = static_cast<uint16_t>(0x100u + i); // distinct from the real answer's 1234
        REQUIRE(Bk::enqueue_param_result(rig.engine(), static_cast<ParamRequestId>(i), filler));
    }
    REQUIRE(Bk::results_pending(rig.engine()) == kParamCapacity);
    const uint32_t dropped_before = rig.engine().dropped_deliveries();

    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 7, 2, id) == CoreStatus::Ok);
    rig.run_until("the answered Get to be refused by the full ring",
                  [&] { return rig.engine().dropped_deliveries() == dropped_before + 1u; });

    // Nothing was evicted to make room: the ring is still exactly as deep as it was, and the
    // OLDEST filler is still the first thing delivered.
    CHECK(Bk::results_pending(rig.engine()) == kParamCapacity);
    rig.engine().drain_callbacks(1);
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().results[0].value == 0x100u);
}

namespace {
// Fills the §8a result ring through the seam with deliveries that all carry ONE id, the last in
// the pool. Not a real request's: what a case below needs is a ring that is FULL while the pool
// still has ids to hand out, and only the seam can make that state (the ring and the pool are
// both LIMIT_max_nodes deep and a claimed id yields at most one result, so a real ring is never
// full of other requests' results while one of its own is in flight). One shared id keeps the
// fillers from aliasing the ids the cases DO claim: draining a filler releases only that id,
// which get_param()'s first-free scan reaches last.
void fill_result_ring_with_one_id(CoreEngine& engine) {
    const ParamRequestId filler_id = static_cast<ParamRequestId>(kParamCapacity - 1u);
    for (size_t i = 0; i < kParamCapacity; ++i) {
        ParamResult filler{};
        filler.ok = true;
        filler.value = static_cast<uint16_t>(0x100u + i);
        REQUIRE(Bk::enqueue_param_result(engine, filler_id, filler));
    }
    REQUIRE(Bk::results_pending(engine) == kParamCapacity);
}
} // namespace

TEST_CASE("R-10 (ruling 2026-12-20): a Get result the full ring refuses gives its id back, so "
          "LIMIT_max_nodes + 1 refusals never wedge get_param() [params][us2]") {
    // docs/OPEN-QUESTIONS.md 2026-12-20, item 3: a ParamRequestId is released when its result is
    // delivered OR WHEN THAT DELIVERY IS REFUSED by the §8a ring. Before the ruling a refused
    // result retired its id for the life of the engine, so LIMIT_max_nodes refusals left
    // get_param() answering RequestIdReused for ever. Here the ring is held full for one more
    // Get than the pool has ids: every get_param() must still succeed, and every refusal must
    // still be counted exactly once.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 1234, 0}); // the last step repeats: every Get is answered
    fill_result_ring_with_one_id(engine);
    const uint32_t dropped_before = engine.dropped_deliveries();

    for (size_t i = 0; i < kParamCapacity + 1u; ++i) {
        INFO("Get " << i << " of " << kParamCapacity + 1u);
        ParamRequestId id = 0xEE;
        REQUIRE(engine.get_param(node, 7, 2, id) == CoreStatus::Ok);
        rig.run_until("this Get's answer to be refused by the full ring", [&] {
            return engine.dropped_deliveries() == dropped_before + static_cast<uint32_t>(i) + 1u;
        });
    }
    // Each refusal counted once, none evicting a filler.
    CHECK(engine.dropped_deliveries() ==
          dropped_before + static_cast<uint32_t>(kParamCapacity) + 1u);
    CHECK(Bk::results_pending(engine) == kParamCapacity);
}

TEST_CASE("R-10 (ruling 2026-12-20): an id released by a refusal and reused carries only the new "
          "request's result — nothing of the refused one is ever delivered [params][us2]") {
    // The property R-10 exists for is NO ALIASING, and releasing on refusal is safe only because
    // the refused request is over: its outcome is gone and counted, and no queued record still
    // names the id. Shown by reuse: request A is refused and B is handed A's very id, and the
    // only result ever delivered under it is B's.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    // A is answered 1111, B 2222: two steps in order, armed together because re-arming would
    // reset the double's cursor and answer B with A's step again.
    const ParamStep answers[] = {ParamStep{true, 1111, 0}, ParamStep{true, 2222, 0}};
    rig.arm_params(answers, 2);
    fill_result_ring_with_one_id(engine);
    const uint32_t dropped_before = engine.dropped_deliveries();

    ParamRequestId id_a = 0xEE;
    REQUIRE(engine.get_param(node, 7, 2, id_a) == CoreStatus::Ok);
    rig.run_until("A's answer to be refused by the full ring",
                  [&] { return engine.dropped_deliveries() == dropped_before + 1u; });

    // One delivery's worth of room: the oldest filler goes out (releasing only the fillers' id).
    engine.drain_callbacks(1);
    REQUIRE(rig.recorder().results.size() == 1u);
    rig.recorder().clear();

    ParamRequestId id_b = 0xEE;
    REQUIRE(engine.get_param(node, 7, 2, id_b) == CoreStatus::Ok);
    // The reuse is what makes this case about aliasing at all: A's id came back, and B got it.
    CHECK(id_b == id_a);
    rig.run_until("B's answer to be enqueued",
                  [&] { return Bk::results_pending(engine) == kParamCapacity; });

    engine.drain_callbacks(kParamCapacity * 2u);
    size_t under_b = 0;
    for (size_t i = 0; i < rig.recorder().results.size(); ++i) {
        INFO("delivery " << i << " id=" << static_cast<unsigned>(rig.recorder().result_ids[i])
                         << " value=" << rig.recorder().results[i].value);
        CHECK(rig.recorder().results[i].value != 1111u); // nothing of A, under any id
        if (rig.recorder().result_ids[i] == id_b) {
            ++under_b;
            CHECK(rig.recorder().results[i].value == 2222u);
        }
    }
    CHECK(under_b == 1u);
    CHECK(engine.dropped_deliveries() == dropped_before + 1u); // only A's, once
}

TEST_CASE("FR-024: a queued Get whose node leaves the rig before it is issued is REPORTED, and "
          "its request id comes back [params][us2]") {
    // The drain loop (T029) DROPS a queued item whose node is no longer Discovered rather than
    // misaddress it — correct, and the one route to an operation that never becomes a
    // transaction at all. FR-024 still owes the caller the value "or its failure per FR-023",
    // and R-10 still owes the pool the id: an operation the engine accepted and then discarded
    // in silence is exactly what FR-023 forbids, and the id it holds would be retired for the
    // life of the engine (LIMIT_max_nodes of them wedge get_param() for ever). Ordinary
    // hardware behaviour — a module unplugged while one parameter op is queued — not a
    // hostile-input case. Red team, PR #973 round 3, finding 1.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 1234, 0}); // the module WOULD answer normally, were it there

    ParamRequestId id = 0xFF;
    REQUIRE(engine.get_param(target, 7, 2, id) == CoreStatus::Ok);
    rig.unplug_slot(0);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);

    rig.run_until("the dropped Get to be reported",
                  [&] { return Bk::results_pending(engine) == 1u; });
    CHECK(Bk::param_queued(engine) == 0u); // dropped, not left to be re-tried for ever

    engine.drain_callbacks(kParamCapacity * 2u);
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id); // under the id get_param() returned (R-10)
    CHECK_FALSE(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].value == 0u);
    CHECK(rig.recorder().results[0].reason == omgp::core::kParamFailureNoErrorCode);
    // Reported, so not counted as a delivery the application never gets (§8a).
    CHECK(engine.dropped_deliveries() == 0u);

    SECTION("and the id is back in the pool: the whole id space is claimable again") {
        // R-10 releases an id when its result is DELIVERED, which the drain above did. If the
        // dropped Get had leaked its id instead, the pool would be one short and the last claim
        // below would be refused RequestIdReused. The three surviving modules are the targets;
        // each claim is popped through the seam so the ring (same depth as the pool) is never
        // what refuses.
        const uint8_t other = rig.a_discovered_node();
        REQUIRE(other != target);
        for (size_t i = 0; i < kParamCapacity; ++i) {
            ParamRequestId fresh = 0xFF;
            REQUIRE(engine.get_param(other, 3, 0, fresh) == CoreStatus::Ok);
            ParamOpItem item{};
            REQUIRE(Bk::pop_param(engine, item));
        }
    }
}

TEST_CASE("FR-024: a dropped Get with a NON-ZERO request id is reported under its OWN id, not "
          "under the outstanding transaction's [params][us2]") {
    // The DISCRIMINATING version of the case above, whose `result_ids[0] == id` cannot fail on
    // the obvious bug: `tx_request_id_` initialises to 0 and is never written when nothing is
    // ever issued, and claim_request_id() hands out the first free index — so `id == 0` there
    // too, and an implementation that read the stale tx_* correlation state instead of the item's
    // own request id would pass. Here id 0 is PARKED on a live, undelivered operation first, so
    // the dropped Get holds a different id and the two are separable. Red team, PR #973 round 4,
    // F3 (raised as a follow-up; adopted because it strengthens an oracle this PR added).
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 1234, 0});

    ParamRequestId parked = 0xFF;
    REQUIRE(engine.get_param(target, 3, 0, parked) == CoreStatus::Ok);
    ParamOpItem sunk{};
    REQUIRE(Bk::pop_param(engine, sunk)); // off the ring, so it is never issued and never reported
    REQUIRE(parked == 0u);                // the id the stale tx_request_id_ would read as

    ParamRequestId id = 0xFF;
    REQUIRE(engine.get_param(target, 7, 2, id) == CoreStatus::Ok);
    REQUIRE(id != parked);
    rig.unplug_slot(0);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);

    rig.run_until("the dropped Get to be reported",
                  [&] { return Bk::results_pending(engine) == 1u; });
    engine.drain_callbacks(kParamCapacity * 2u);
    REQUIRE(rig.recorder().result_ids.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);     // its own id (R-10)
    CHECK(rig.recorder().result_ids[0] != parked); // not the parked one, nor tx_request_id_'s 0
    CHECK_FALSE(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].reason == omgp::core::kParamFailureNoErrorCode);
}

TEST_CASE("FR-023: a queued Set whose node leaves the rig before it is issued is reported, not "
          "dropped in silence [params][us2]") {
    // The Set half of the case above: no request id to tag, so FR-023's report is the §7
    // LifecycleKind::ParamSetFailed naming the parameter and a reason — the same shape a Set
    // that was issued and failed produces, because the application cannot act on the difference
    // between "the module refused this write" and "the module was gone before it was sent".
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0});

    REQUIRE(engine.set_param(target, 7, 2, 100) == CoreStatus::Ok);
    rig.unplug_slot(0);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);

    rig.run_until("the dropped Set to be reported", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) == 1u;
    });
    CHECK(Bk::param_queued(engine) == 0u);

    engine.drain_callbacks(kParamCapacity * 2u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == target);
    CHECK(ev->failed_param_id == 7u);
    CHECK(ev->failed_reason == omgp::core::kParamFailureNoErrorCode);

    SECTION("and exactly one: no later superframe reports it again") {
        for (int i = 0; i < 200; ++i) {
            rig.step(byte_us());
        }
        engine.drain_callbacks(kParamCapacity * 2u);
        CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    }
}

TEST_CASE("FR-023: a WHOLE RING of queued Sets whose node leaves is reported to the last one, "
          "none lost to a full lifecycle ring [params][us2]") {
    // The case above with the ring FULL, which is where reporting a drop and §8a's drop-newest
    // rule meet. drain_params() discards every item whose node has gone in ONE pass (passes ==
    // ring size, no demand-budget cost), so a single departure can push up to LIMIT_max_nodes
    // ParamSetFailed events at pending_lifecycle_ inside one run_superframe() call — and that
    // ring is LIMIT_max_nodes deep and SHARED with the health/discovery stream, which the same
    // departure has already put its own NodeRemoved into. Unlike the §8a case at :1033, no drain
    // cadence the application can choose creates room mid-burst, so a refused push here is an
    // accepted operation ending in silence: exactly what FR-023 forbids. The drop must therefore
    // be BOUNDED by the room there is, with the unreportable item keeping its place in the ring
    // (FR-005's carry-over by identity, as admit_demand()'s own refusal already does).
    // Red team, PR #973 round 4, finding F1.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0}); // the module WOULD answer, were it there

    size_t queued = 0;
    for (size_t i = 0; i < kParamCapacity; ++i) {
        // Distinct param_ids, so a report names the operation it belongs to rather than being
        // indistinguishable from its neighbours.
        if (engine.set_param(target, static_cast<uint8_t>(i & 0x7Fu), 0, 100) != CoreStatus::Ok) {
            break;
        }
        ++queued;
    }
    REQUIRE(queued == kParamCapacity);
    REQUIRE(Bk::param_queued(engine) == kParamCapacity);

    rig.unplug_slot(0);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);

    // PHASE 1 — the burst, with NO drain interleaved, which is the real path's own timing rather
    // than a slack application: on hardware the slot map arrives INSIDE run_superframe(), so the
    // departure's own NodeRemoved event and every drop it causes are enqueued by ONE call and no
    // drain cadence, however tight, can create room between them. unplug_slot() hands the engine
    // that map directly (so a case can be written at all), which is why the drain is withheld
    // here instead: with it, the departure event is gone before the burst and all 128 reports
    // happen to fit, and the case would assert nothing.
    rig.run_until("the drop burst to start", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) > 0u;
    });
    for (int i = 0; i < 64; ++i) { // every pass the burst can make, run to a standstill
        rig.step(byte_us());
    }
    // Nothing was refused: a report the shared ring has no room for leaves its operation IN the
    // ring (FR-005's carry-over by identity) rather than being counted away under §8a.
    CHECK(engine.dropped_deliveries() == 0u);

    // PHASE 2 — the application drains, which is the only thing that can make room, and the
    // superframes that follow finish the ring off.
    for (uint64_t i = 0; i < 4000u && Bk::param_queued(engine) != 0u; ++i) {
        engine.drain_callbacks(kParamCapacity * 4u);
        rig.step(byte_us());
    }
    REQUIRE(Bk::param_queued(engine) == 0u); // every item left the ring, reported
    engine.drain_callbacks(kParamCapacity * 4u);

    // One report per accepted operation, and no outcome counted as undeliverable.
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == queued);
    CHECK(engine.dropped_deliveries() == 0u);
}

TEST_CASE("User Story 1 AS3: an unreportable dropped operation does not stop the engine "
          "discovering another slot [params][us2]") {
    // The COST of the carry-over above, and the bound on it. An item whose report has nowhere to
    // go keeps its place in the parameter ring — correct — but drain_params() must not then tell
    // issue_demand() that the superframe's DEMAND BUDGET is spent, because the budget is not
    // what ran out and the whole demand phase after the parameter ring is withheld with it: the
    // descriptor-recovery sweep, retry_stalled_desc() and scan_identify() all sit behind that
    // return. Its clearing condition is OUTSIDE the engine (only drain_callbacks() frees a §8a
    // slot), so an application that drains in blocks loses IDENTIFY for the whole window and one
    // that never drains loses it for ever — a module plugged in is then never discovered at all.
    // That is verbatim the criterion issue_demand() is built around and cites twice: a slot
    // whose module does not answer "does not block the discovery of any other slot or
    // backplane". Red team/review, PR #973 rounds 6 and 7, finding F1.
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t departed = rig.a_discovered_node();
    REQUIRE(strand_a_ring_of_sets(rig, 0) == 1u); // one item parked, no room for its report
    const size_t discovered_before = rig.discovered_count();

    // A module appears in the spare slot, and the application has still not drained — so the
    // parked item is still parked for every superframe this takes.
    rig.plug_slot(4);
    rig.run_until("the module in the spare slot to be discovered",
                  [&] { return rig.discovered_count() > discovered_before; });
    CHECK(rig.discovered_count() == discovered_before + 1u);

    // The SECOND half, and the reason this case is also the oracle for misaddressing: FR-010
    // returns a departed module's node id to the pool at once and the next newly occupied slot
    // takes the lowest free one, so the module just discovered in slot 4 holds the very id the
    // parked Set names. The parked item must still be parked — not issued to a module that
    // never asked for it, and not counted away under §8a to make room for the discovery. Both
    // properties hold together, which is what distinguishes this from simply dropping the
    // report; with ParamOpItem::retired not consulted, this is the assertion that fails.
    CHECK(engine.discovery_state(departed) == DiscoveryState::Discovered); // the id was REUSED
    CHECK(Bk::param_queued(engine) == 1u);
    // The discovery this case forced has its own presence event, and the application has still not
    // drained. There is no room left for a ParamSetFailed, but the slots §8a reserves are still
    // free, so the presence event is queued and nothing at all has been counted away (#1348; before
    // the reserve it was refused, and this case could not assert zero).
    CHECK(engine.dropped_deliveries() == 0u);
    CHECK(Bk::lifecycle_pending(engine, LifecycleKind::NodeRediscovered) == 1u);
    // The oracle for the parameter stream is suppressed_param_reports() below: every report here
    // names a re-assigned id, so the count DELIVERED is zero by design (#1355).

    // And it is still reportable once the application drains: parked, never lost.
    for (uint64_t i = 0; i < 4000u && Bk::param_queued(engine) != 0u; ++i) {
        engine.drain_callbacks(kParamCapacity * 4u);
        rig.step(byte_us());
    }
    REQUIRE(Bk::param_queued(engine) == 0u);
    engine.drain_callbacks(kParamCapacity * 4u);
    // #1355 (maintainer ruling 2026-12-22, item 12, option (a); this assertion's change authorised
    // by the maintainer in session, naming this case): every report names `departed`, whose id is
    // now held by the module in slot 4. None is delivered against that module; each is suppressed
    // and counted instead, never silently dropped.
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
    CHECK(engine.suppressed_param_reports() == kStrandedSets); // every one of them
}

TEST_CASE("FR-005: a queued operation for a HEALTHY node is issued while an unreportable drop is "
          "carried over [params][us2]") {
    // The same return, read the other way. The carried-over item is PEEKED at the head of the
    // ring, so stopping the drain on it also starves every parameter operation behind it —
    // including one for a module that is present and answering, which has nothing to do with the
    // departed slot or with the full §8a ring. An item whose report has nowhere to go therefore
    // loses its PLACE and keeps its turn, exactly as FR-028's demoted target does in
    // rotate_past_deferred(): rotated to the back, so the ring still makes progress.
    // Red team, PR #973 round 6, finding F2.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    REQUIRE(strand_a_ring_of_sets(rig, 0) == 1u);

    // a_discovered_node() now names a SURVIVING module: slot 0's left the rig above.
    const uint8_t healthy = rig.a_discovered_node();
    REQUIRE(engine.set_param(healthy, 9, 0, 42) == CoreStatus::Ok);
    REQUIRE(Bk::param_queued(engine) == 2u);

    rig.run_until("the healthy node's Set to be issued past the carried-over drop",
                  [&] { return Bk::param_queued(engine) < 2u; });
    // Exactly one item left: the healthy Set went out and was accepted (§3.1's empty response,
    // so SILENT and no further demand on the full ring), and the parked drop is still parked.
    CHECK(Bk::param_queued(engine) == 1u);
    CHECK(engine.dropped_deliveries() == 0u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u); // nothing delivered yet
}

TEST_CASE("CLAUDE.md rule 7: an answer that is not this request's own response yields a not-ok "
          "result, never a fabricated value [params][us2]") {
    // TOTAL for any bytes (spec FR-030's forward-compatibility rule): the decoders below are
    // called with messages MockL3Node cannot produce — it answers every parameter request with
    // that request's own response opcode or an ERROR. Run under the native preset's ASan/UBSan,
    // so an over-read on a truncated or arbitrary message fails the case rather than passing it.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();

    // A well-formed GET_PARAM response, built by the real encoders, as the control: the same
    // bytes that DO decode to an ok result are then mutated below, so each case's failure is
    // attributable to its own mutation and not to the message being wrong all along.
    uint8_t good[omgp::LIMIT_max_l3_message] = {};
    size_t good_len = 0;
    {
        omgp::l3::GetParamResp r{};
        r.param_id = 7;
        r.scope = 2;
        r.value = 1234;
        uint8_t payload[omgp::LIMIT_max_l3_payload] = {};
        size_t plen = 0;
        REQUIRE(omgp::l3::encode_get_param_resp(r, payload, sizeof payload, plen) ==
                omgp::l3::Status::Ok);
        omgp::l3::Header h{};
        h.opcode = omgp::OP_GET_PARAM;
        h.node_id = rig.a_discovered_node();
        h.seq = 1;
        h.flags = omgp::FLAG_response;
        h.payload_len = static_cast<uint8_t>(plen);
        REQUIRE(omgp::l3::encode_header(h, good, sizeof good, good_len) == omgp::l3::Status::Ok);
        for (size_t i = 0; i < plen; ++i) {
            good[good_len + i] = payload[i];
        }
        good_len += plen;
    }
    const ParamResult control = Bk::decode_get_answer(engine, good, good_len, 7, 2);
    REQUIRE(control.ok);
    REQUIRE(control.value == 1234u);
    // data-model.md §8: `reason` is meaningful only when !ok. The decoder normalises it on the ok
    // path for the same reason param_failure() clears `value` on every failure one — so neither
    // field can be read as having come from the answer when it did not.
    REQUIRE(control.reason == 0u);

    SECTION("an answer for a parameter or scope nobody asked about is not that request's value") {
        const ParamResult wrong_param = Bk::decode_get_answer(engine, good, good_len, 8, 2);
        CHECK_FALSE(wrong_param.ok);
        CHECK(wrong_param.value == 0u);
        CHECK(wrong_param.reason == omgp::core::kParamFailureNoErrorCode);
        const ParamResult wrong_scope = Bk::decode_get_answer(engine, good, good_len, 7, 3);
        CHECK_FALSE(wrong_scope.ok);
        CHECK(wrong_scope.value == 0u);
    }

    SECTION("a truncated message at every length short of the whole is not ok") {
        for (size_t n = 0; n < good_len; ++n) {
            const ParamResult r = Bk::decode_get_answer(engine, good, n, 7, 2);
            CHECK_FALSE(r.ok);
            CHECK(r.value == 0u);
        }
    }

    SECTION("an unexpected opcode is not ok, and a GET_PARAM response is not a Set acceptance") {
        // The decoders are each scoped to their OWN request's opcode: a Get's answer read as a
        // Set's acceptance, or the reverse, is an answer to a question that was not asked.
        CHECK_FALSE(Bk::decode_set_answer(engine, good, good_len).ok);
        uint8_t empty_set[omgp::LIMIT_max_l3_message] = {};
        size_t empty_len = 0;
        omgp::l3::Header h{};
        h.opcode = omgp::OP_SET_PARAM;
        h.node_id = rig.a_discovered_node();
        h.seq = 2;
        h.flags = omgp::FLAG_response;
        h.payload_len = 0;
        REQUIRE(omgp::l3::encode_header(h, empty_set, sizeof empty_set, empty_len) ==
                omgp::l3::Status::Ok);
        // The positive control for the pair: an EMPTY SET_PARAM response IS the acceptance
        // (protocol-l3 §3.1). Its whole shape is pinned, not just `ok` — a Set answer carries no
        // value (data-model.md §8: `value` is meaningful only when a Get asked for one) and an
        // acceptance carries no `reason`, so both read 0 and neither can arrive holding something
        // from the message or from an earlier result.
        const ParamResult accepted = Bk::decode_set_answer(engine, empty_set, empty_len);
        CHECK(accepted.ok);
        CHECK(accepted.value == 0u);
        CHECK(accepted.reason == 0u);
        CHECK_FALSE(Bk::decode_get_answer(engine, empty_set, empty_len, 7, 2).ok);
    }

    SECTION("a message with the response flag CLEAR is not an answer, whatever its opcode") {
        // protocol-l3 §3: flags bit0 is the response bit, and an answer to a host request IS a
        // response. core/ is the only layer that can test this — L2 is opaque to L3 by the
        // architecture invariant, and l3::decode_message validates length, not direction — so a
        // request's own bytes arriving where an answer belongs must be refused here. Each message
        // below differs from one that decodes to an ok/coded result ONLY in that flags byte.
        uint8_t req_shaped[omgp::LIMIT_max_l3_message] = {};
        size_t req_len = 0;
        {
            omgp::l3::GetParamResp r{};
            r.param_id = 7;
            r.scope = 2;
            r.value = 1234;
            uint8_t payload[omgp::LIMIT_max_l3_payload] = {};
            size_t plen = 0;
            REQUIRE(omgp::l3::encode_get_param_resp(r, payload, sizeof payload, plen) ==
                    omgp::l3::Status::Ok);
            omgp::l3::Header h{};
            h.opcode = omgp::OP_GET_PARAM;
            h.node_id = rig.a_discovered_node();
            h.seq = 1;
            h.flags = 0; // the only difference from `good`, whose result is the control above
            h.payload_len = static_cast<uint8_t>(plen);
            REQUIRE(omgp::l3::encode_header(h, req_shaped, sizeof req_shaped, req_len) ==
                    omgp::l3::Status::Ok);
            for (size_t i = 0; i < plen; ++i) {
                req_shaped[req_len + i] = payload[i];
            }
            req_len += plen;
        }
        const ParamResult got = Bk::decode_get_answer(engine, req_shaped, req_len, 7, 2);
        CHECK_FALSE(got.ok);
        CHECK(got.value == 0u);
        CHECK(got.reason == omgp::core::kParamFailureNoErrorCode);

        // The same question on the Set side: §3.1's empty acceptance payload, flag clear, is not
        // an acceptance — otherwise a flags-cleared SET_PARAM would report a write as accepted.
        uint8_t set_shaped[omgp::LIMIT_max_l3_message] = {};
        size_t set_len = 0;
        omgp::l3::Header hs{};
        hs.opcode = omgp::OP_SET_PARAM;
        hs.node_id = rig.a_discovered_node();
        hs.seq = 2;
        hs.flags = 0;
        hs.payload_len = 0;
        REQUIRE(omgp::l3::encode_header(hs, set_shaped, sizeof set_shaped, set_len) ==
                omgp::l3::Status::Ok);
        const ParamResult set_got = Bk::decode_set_answer(engine, set_shaped, set_len);
        CHECK_FALSE(set_got.ok);
        CHECK(set_got.reason == omgp::core::kParamFailureNoErrorCode);

        // And an ERROR with the flag clear is not a failure REPORT either (§3.1: ERROR is N→H
        // with flags.error set on a response), so its code is not read back as this request's
        // reason — the failure is still reported, with the one core constant instead.
        uint8_t err_shaped[omgp::LIMIT_max_l3_message] = {};
        size_t err_len = 0;
        uint8_t err_payload[omgp::LIMIT_max_l3_payload] = {};
        size_t err_plen = 0;
        omgp::l3::ErrorResp err{};
        err.code = omgp::ERR_BAD_PAYLOAD;
        err.detail.data = nullptr;
        err.detail.len = 0;
        REQUIRE(omgp::l3::encode_error_resp(err, err_payload, sizeof err_payload, err_plen) ==
                omgp::l3::Status::Ok);
        omgp::l3::Header he{};
        he.opcode = omgp::OP_ERROR;
        he.node_id = rig.a_discovered_node();
        he.seq = 3;
        he.flags = omgp::FLAG_error; // an error, but not marked a response
        he.payload_len = static_cast<uint8_t>(err_plen);
        REQUIRE(omgp::l3::encode_header(he, err_shaped, sizeof err_shaped, err_len) ==
                omgp::l3::Status::Ok);
        for (size_t i = 0; i < err_plen; ++i) {
            err_shaped[err_len + i] = err_payload[i];
        }
        err_len += err_plen;
        const ParamResult err_got = Bk::decode_get_answer(engine, err_shaped, err_len, 7, 2);
        CHECK_FALSE(err_got.ok);
        CHECK(err_got.reason == omgp::core::kParamFailureNoErrorCode);
    }

    SECTION("a response with the ERROR flag SET is a failure, whatever its own opcode says") {
        // protocol-l3 §3: flags bit1 is the error bit. A response carrying this REQUEST's own
        // opcode with bit1 set is a module declaring the operation FAILED, so reading §3.1's
        // empty SET_PARAM payload as the acceptance — or a GET_PARAM echo as a reading — would
        // deliver the one outcome FR-023 rules out: a failure the module declared, reported to
        // the application as a success. Each message below differs from one that decodes to an
        // ok result ONLY in that flags byte. Red team, PR #973 round 3, finding 2.
        uint8_t flagged[omgp::LIMIT_max_l3_message] = {};
        size_t flagged_len = 0;
        const uint8_t both = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);
        {
            omgp::l3::GetParamResp r{};
            r.param_id = 7;
            r.scope = 2;
            r.value = 1234;
            uint8_t payload[omgp::LIMIT_max_l3_payload] = {};
            size_t plen = 0;
            REQUIRE(omgp::l3::encode_get_param_resp(r, payload, sizeof payload, plen) ==
                    omgp::l3::Status::Ok);
            omgp::l3::Header h{};
            h.opcode = omgp::OP_GET_PARAM;
            h.node_id = rig.a_discovered_node();
            h.seq = 1;
            h.flags = both; // the only difference from `good`, whose result is the control above
            h.payload_len = static_cast<uint8_t>(plen);
            REQUIRE(omgp::l3::encode_header(h, flagged, sizeof flagged, flagged_len) ==
                    omgp::l3::Status::Ok);
            for (size_t i = 0; i < plen; ++i) {
                flagged[flagged_len + i] = payload[i];
            }
            flagged_len += plen;
        }
        const ParamResult got = Bk::decode_get_answer(engine, flagged, flagged_len, 7, 2);
        CHECK_FALSE(got.ok);
        CHECK(got.value == 0u); // the flagged reading is not delivered
        // No code of its own: the module set the error bit but named no error code, and an
        // ERROR is where a code travels. core/ does not invent one (FR-023's reason field).
        CHECK(got.reason == omgp::core::kParamFailureNoErrorCode);

        // The Set side: §3.1's empty acceptance payload with the error bit set is not an
        // acceptance, otherwise a write the module refused is reported as having been made.
        uint8_t set_flagged[omgp::LIMIT_max_l3_message] = {};
        size_t set_len = 0;
        omgp::l3::Header hs{};
        hs.opcode = omgp::OP_SET_PARAM;
        hs.node_id = rig.a_discovered_node();
        hs.seq = 2;
        hs.flags = both;
        hs.payload_len = 0;
        REQUIRE(omgp::l3::encode_header(hs, set_flagged, sizeof set_flagged, set_len) ==
                omgp::l3::Status::Ok);
        const ParamResult set_got = Bk::decode_set_answer(engine, set_flagged, set_len);
        CHECK_FALSE(set_got.ok);
        CHECK(set_got.reason == omgp::core::kParamFailureNoErrorCode);

        // AND when that response's payload is itself a well-formed ERROR body, the code it
        // carries is still NOT read back as this request's reason. Pinned, not inherited: this is
        // a DELIBERATE refusal to interpret an undefined shape, and the cost is real — a bridge
        // answering ERR_BUSY this way (golden rule 6) loses the one reason a host most wants.
        // protocol-l3 §3.1 defines no own-opcode-plus-bit1 message at all, so what its payload
        // holds is undefined, and reading byte 0 as an error code is a guess that MISREPORTS on
        // the Get side: a GET_PARAM response body starts with param_id, so `param_id ==
        // ERR_BUSY` would deliver a reason the module never named — the fabrication this whole
        // case exists to rule out. The failure is reported either way (FR-023); only the reason
        // is withheld. Recorded for ruling in docs/OPEN-QUESTIONS.md (2026-11-24, fourth entry).
        // Red team, PR #973 round 4, finding F2.
        uint8_t coded[omgp::LIMIT_max_l3_message] = {};
        size_t coded_len = 0;
        uint8_t coded_payload[omgp::LIMIT_max_l3_payload] = {};
        size_t coded_plen = 0;
        omgp::l3::ErrorResp busy{};
        busy.code = omgp::ERR_BUSY;
        busy.detail.data = nullptr;
        busy.detail.len = 0;
        REQUIRE(omgp::l3::encode_error_resp(busy, coded_payload, sizeof coded_payload,
                                            coded_plen) == omgp::l3::Status::Ok);
        omgp::l3::Header hc{};
        hc.opcode = omgp::OP_SET_PARAM; // this request's OWN opcode, not OP_ERROR
        hc.node_id = rig.a_discovered_node();
        hc.seq = 4;
        hc.flags = both;
        hc.payload_len = static_cast<uint8_t>(coded_plen);
        REQUIRE(omgp::l3::encode_header(hc, coded, sizeof coded, coded_len) ==
                omgp::l3::Status::Ok);
        for (size_t i = 0; i < coded_plen; ++i) {
            coded[coded_len + i] = coded_payload[i];
        }
        coded_len += coded_plen;
        const ParamResult coded_got = Bk::decode_set_answer(engine, coded, coded_len);
        CHECK_FALSE(coded_got.ok);
        CHECK(coded_got.reason == omgp::core::kParamFailureNoErrorCode);
        // The CONFORMING way to say the same thing — OP_ERROR, flags response|error — does
        // deliver the code, so nothing above withholds a reason a module stated per §3.1. The
        // section below asserts that route in full; this is the contrast that makes the refusal
        // above a shape decision rather than a lost capability.
        uint8_t proper[omgp::LIMIT_max_l3_message] = {};
        size_t proper_len = 0;
        omgp::l3::Header hp{};
        hp.opcode = omgp::OP_ERROR;
        hp.node_id = rig.a_discovered_node();
        hp.seq = 5;
        hp.flags = both;
        hp.payload_len = static_cast<uint8_t>(coded_plen);
        REQUIRE(omgp::l3::encode_header(hp, proper, sizeof proper, proper_len) ==
                omgp::l3::Status::Ok);
        for (size_t i = 0; i < coded_plen; ++i) {
            proper[proper_len + i] = coded_payload[i];
        }
        proper_len += coded_plen;
        const ParamResult proper_got = Bk::decode_set_answer(engine, proper, proper_len);
        CHECK_FALSE(proper_got.ok);
        CHECK(proper_got.reason == omgp::ERR_BUSY);
    }

    SECTION("an ERROR answer carries its own code through, and an unallocated one does not") {
        uint8_t msg[omgp::LIMIT_max_l3_message] = {};
        size_t len = 0;
        uint8_t payload[omgp::LIMIT_max_l3_payload] = {};
        size_t plen = 0;
        omgp::l3::ErrorResp err{};
        err.code = omgp::ERR_BAD_PAYLOAD;
        err.detail.data = nullptr;
        err.detail.len = 0;
        REQUIRE(omgp::l3::encode_error_resp(err, payload, sizeof payload, plen) ==
                omgp::l3::Status::Ok);
        omgp::l3::Header h{};
        h.opcode = omgp::OP_ERROR;
        h.node_id = rig.a_discovered_node();
        h.seq = 3;
        h.flags = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);
        h.payload_len = static_cast<uint8_t>(plen);
        REQUIRE(omgp::l3::encode_header(h, msg, sizeof msg, len) == omgp::l3::Status::Ok);
        for (size_t i = 0; i < plen; ++i) {
            msg[len + i] = payload[i];
        }
        len += plen;
        const ParamResult reported = Bk::decode_get_answer(engine, msg, len, 7, 2);
        CHECK_FALSE(reported.ok);
        CHECK(reported.reason == omgp::ERR_BAD_PAYLOAD);
        CHECK(Bk::decode_set_answer(engine, msg, len).reason == omgp::ERR_BAD_PAYLOAD);

        // An ERROR whose code this protocol version does not allocate: l3::decode_error_resp
        // refuses it (OutOfRange), so there is no code to report and the failure falls back to
        // the one core constant. Forward compatibility, not a crash (CLAUDE.md rule 7).
        msg[len - plen] = 0x5A; // over the encoded code byte; no code in ERROR_CODES
        const ParamResult unknown = Bk::decode_get_answer(engine, msg, len, 7, 2);
        CHECK_FALSE(unknown.ok);
        CHECK(unknown.reason == omgp::core::kParamFailureNoErrorCode);
    }

    SECTION("arbitrary bytes at every length never decode to an ok result") {
        // A deterministic sweep, not a random one (rule 3's sibling: nothing here reads a clock
        // or a seed). One xorshift sequence over every length a response can have — the fuzz
        // targets in tests/ own the deeper search; this is the engine-level bound.
        uint32_t x = 0x12345678u;
        uint8_t buf[omgp::LIMIT_max_l3_message] = {};
        for (size_t len = 0; len <= sizeof buf; ++len) {
            for (int trial = 0; trial < 8; ++trial) {
                for (size_t i = 0; i < len; ++i) {
                    x ^= x << 13;
                    x ^= x >> 17;
                    x ^= x << 5;
                    buf[i] = static_cast<uint8_t>(x);
                }
                const ParamResult g = Bk::decode_get_answer(engine, buf, len, 7, 2);
                if (g.ok) {
                    // Not a failure in itself — arbitrary bytes CAN form a well-formed GET_PARAM
                    // response for exactly this request, and refusing one would be wrong. What
                    // must hold is that an ok result's value came from the MESSAGE: checked here
                    // with the same l3 codecs, independently of the engine's own call.
                    omgp::l3::Header hdr{};
                    omgp::l3::Bytes pl{};
                    REQUIRE(omgp::l3::decode_message(buf, len, hdr, pl) == omgp::l3::Status::Ok);
                    REQUIRE(hdr.opcode == omgp::OP_GET_PARAM);
                    // ...and that it was a RESPONSE (protocol-l3 §3, flags bit0), not a request's
                    // bytes read as one. Reserved bits are not policed: §4's skip-the-unknown
                    // rule applies to them, so only bit0 is required of an answer.
                    CHECK((hdr.flags & omgp::FLAG_response) != 0u);
                    omgp::l3::GetParamResp r{};
                    REQUIRE(omgp::l3::decode_get_param_resp(pl.data, pl.len, r) ==
                            omgp::l3::Status::Ok);
                    CHECK(r.param_id == 7u);
                    CHECK(r.scope == 2u);
                    CHECK(g.value == r.value);
                }
                const ParamResult s = Bk::decode_set_answer(engine, buf, len);
                // A Set acceptance is an EMPTY SET_PARAM response, which arbitrary bytes can
                // legitimately form — what must never happen is a crash or an over-read, which
                // the sanitizers decide. So this half asserts only that the value is not
                // fabricated (a Set answer carries none).
                CHECK(s.value == 0u);
            }
        }
    }
}

TEST_CASE("CLAUDE.md rule 5: completing and reporting a parameter operation allocates nothing "
          "[params][us2]") {
    // rule 5 across the whole reporting path — the superframes that issue the transaction,
    // decode its answer and enqueue the delivery — in the same shape
    // tests/unit/test_link_master.cpp:149 uses one layer down. Separate from the API-boundary
    // case below, which covers only the two calls.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const ParamStep answers[] = {ParamStep{false, 0, omgp::ERR_INTERNAL}, ParamStep{true, 99, 0}};
    rig.arm_params(answers, 2);

    ParamRequestId id = 0;
    REQUIRE(rig.engine().set_param(node, 2, 0, 5) == CoreStatus::Ok);
    REQUIRE(rig.engine().get_param(node, 2, 0, id) == CoreStatus::Ok);
    HEAP_FREE_SCOPE({
        rig.run_until("both operations to be reported", [&] {
            return Bk::results_pending(rig.engine()) == 1u &&
                   Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
        });
    });
}

TEST_CASE("CLAUDE.md rule 5: neither API call allocates [params][us2]") {
    // rule 5 for the embedded path, demonstrated rather than asserted in prose: the counting
    // heap guard fails the case on any malloc/new reaching the wrapped allocators while the two
    // calls run — including the refusal paths, where an early return is the easiest place for a
    // container to have been built.
    Rig rig;
    bring_up(rig);
    const uint8_t node = rig.a_discovered_node();
    const uint8_t absent = rig.an_undiscovered_node();

    HEAP_FREE_SCOPE({
        ParamRequestId id = 0;
        REQUIRE(rig.engine().set_param(node, 5, 0, 3) == CoreStatus::Ok);
        REQUIRE(rig.engine().get_param(node, 5, 0, id) == CoreStatus::Ok);
        REQUIRE(rig.engine().set_param(absent, 5, 0, 3) == CoreStatus::NotDiscovered);
        REQUIRE(rig.engine().set_param(node, 5, 0, omgp::LIMIT_param_value_max + 1) ==
                CoreStatus::InvalidValue);
    });
}

// =================================================================================================
// #1354 / #996 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on the
// f3-core backlog", item 10, option (a)): a ParamSetFailed names the SCOPE it failed for, so two
// failed Sets of one param_id at different scopes are distinguishable. data-model.md §7.
// =================================================================================================

namespace {

constexpr uint8_t kScopeModule = 0xFF; // protocol-l3 §4.1 PARAM.scope: 0xFF = module-scoped

std::vector<LifecycleEvent> set_failures(const Recorder& r) {
    std::vector<LifecycleEvent> out;
    for (const LifecycleEvent& ev : r.lifecycle) {
        if (ev.kind == LifecycleKind::ParamSetFailed) {
            out.push_back(ev);
        }
    }
    return out;
}

// Two Sets of `param_id` on one node at scopes `a` then `b`, both answered ERROR; returns the two
// delivered reports in delivery order.
std::vector<LifecycleEvent> two_failed_sets(Rig& rig, uint8_t param_id, uint8_t a, uint8_t b) {
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});
    REQUIRE(rig.engine().set_param(node, param_id, a, 300) == CoreStatus::Ok);
    REQUIRE(rig.engine().set_param(node, param_id, b, 300) == CoreStatus::Ok);
    rig.run_until("both failed Sets to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 2u;
    });
    rig.engine().drain_callbacks();
    const std::vector<LifecycleEvent> got = set_failures(rig.recorder());
    REQUIRE(got.size() == 2u);
    return got;
}

} // namespace

TEST_CASE(
    "#1354: two failed Sets of one param_id at different scopes are distinguishable, and only "
    "by failed_scope [params][us2]") {
    Rig rig;
    const std::vector<LifecycleEvent> got = two_failed_sets(rig, 9, kScopeModule, 1);
    // Every other field the application reads is equal: scope is the whole difference.
    CHECK(got[0].node_id == got[1].node_id);
    CHECK(got[0].failed_param_id == got[1].failed_param_id);
    CHECK(got[0].failed_reason == got[1].failed_reason);
    // In the order the calls were made.
    CHECK(got[0].failed_scope == kScopeModule);
    CHECK(got[1].failed_scope == 1u);
}

TEST_CASE("#1354: failed_scope is always written — channel 0 reads 0 and module-wide reads 0xFF in "
          "the same run [params][us2]") {
    // 0x00 is a valid channel index (protocol-l3 §4.1), so the field has no sentinel. A field that
    // was never assigned reads 0 for BOTH reports, so the 0xFF half is the half that discriminates.
    Rig rig;
    const std::vector<LifecycleEvent> got = two_failed_sets(rig, 9, 0, kScopeModule);
    CHECK(got[0].failed_scope == 0u);
    CHECK(got[1].failed_scope == kScopeModule);
}

TEST_CASE("#1354: a Set whose transaction never answers reports the scope it was issued for "
          "[params][us2]") {
    // report_param_outcome()'s Failed route: tx_param_scope_.
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    REQUIRE(rig.engine().set_param(node, 11, kScopeModule, 7) == CoreStatus::Ok);
    rig.go_silent();
    rig.run_until("the retry-exhausted Set to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    rig.engine().drain_callbacks();
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->failed_param_id == 11u);
    CHECK(ev->failed_scope == kScopeModule);
}

TEST_CASE("#1354: a queued Set whose node leaves before it is issued reports the scope it was "
          "queued for [params][us2]") {
    // report_param_dropped()'s route: item.scope. A scope of 0xFF, so an unassigned field (0)
    // cannot pass.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t target = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0});
    REQUIRE(engine.set_param(target, 7, kScopeModule, 100) == CoreStatus::Ok);
    rig.unplug_slot(0);
    REQUIRE(engine.discovery_state(target) != DiscoveryState::Discovered);
    rig.run_until("the dropped Set to be reported", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) == 1u;
    });
    engine.drain_callbacks(kParamCapacity * 2u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->failed_param_id == 7u);
    CHECK(ev->failed_scope == kScopeModule);
}

// =================================================================================================
// #1355 / #1062 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on the
// f3-core backlog", item 12, option (a)): a parameter report carries the enrolment generation its
// operation was accepted for. One whose node id is held by a DIFFERENT enrolment when it is
// delivered is suppressed and counted, never delivered against the wrong module.
// =================================================================================================

namespace {

// Empties slot 0 and fills spare slot 4, so slot 4's module takes slot 0's old id (FR-010: the
// lowest free id), and runs until it is discovered. Returns that id.
uint8_t hand_slot0_id_to_slot4(Rig& rig) {
    const uint8_t id = rig.a_discovered_node();
    const size_t before = rig.discovered_count();
    rig.unplug_slot(0);
    REQUIRE(rig.engine().discovery_state(id) != DiscoveryState::Discovered);
    rig.plug_slot(4);
    rig.run_until("the module in slot 4 to be discovered",
                  [&] { return rig.discovered_count() >= before; });
    REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered); // the id was REUSED
    return id;
}

} // namespace

TEST_CASE("#1355: a node id's enrolment generation changes on every re-assignment and survives the "
          "record reset [params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    const uint8_t id = rig.a_discovered_node();
    const uint8_t g1 = Bk::node(rig.engine(), id).enrol_generation;
    CHECK(g1 != 0u);

    SECTION("same slot, unplugged and plugged again") {
        rig.unplug_slot(0);
        rig.plug_slot(0);
        rig.run_until("the module to be rediscovered", [&] {
            return rig.engine().discovery_state(id) == DiscoveryState::Discovered;
        });
        CHECK(Bk::node(rig.engine(), id).enrol_generation != g1);
    }
    SECTION("the id handed to another slot") {
        REQUIRE(hand_slot0_id_to_slot4(rig) == id);
        CHECK(Bk::node(rig.engine(), id).enrol_generation != g1);
    }
}

TEST_CASE("#1355: a queued parameter operation captures the generation it was accepted for "
          "[params][us2]") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    REQUIRE(rig.engine().set_param(node, 3, 0, 10) == CoreStatus::Ok);
    ParamOpItem item{};
    REQUIRE(Bk::pop_param(rig.engine(), item));
    CHECK(item.enrol_generation != 0u);
    CHECK(item.enrol_generation == Bk::node(rig.engine(), node).enrol_generation);
}

TEST_CASE("#1355: a Set answered ERROR whose id is re-assigned before the drain is suppressed and "
          "counted, apart from dropped_deliveries() [params][us2]") {
    // report_param_outcome()'s site: the report is queued, then the id changes hands.
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});
    REQUIRE(engine.set_param(node, 9, 1, 300) == CoreStatus::Ok);
    rig.run_until("the failed Set to be reported", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) == 1u;
    });
    REQUIRE(hand_slot0_id_to_slot4(rig) == node);
    const uint32_t dropped_before = engine.dropped_deliveries();
    REQUIRE(engine.suppressed_param_reports() == 0u);

    engine.drain_callbacks(kParamCapacity * 4u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
    CHECK(engine.suppressed_param_reports() == 1u);
    // A distinct counter: a suppression is not a §8a ring refusal.
    CHECK(engine.dropped_deliveries() == dropped_before);
    // Nothing else about the id is suppressed: its own presence events are delivered.
    CHECK(rig.recorder().count(LifecycleKind::NodeRemoved) >= 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) +
              rig.recorder().count(LifecycleKind::NodeRediscovered) >=
          1u);
}

TEST_CASE("#1355: a failed Set whose id is NOT re-assigned is delivered as before, field by field "
          "[params][us2]") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});
    REQUIRE(rig.engine().set_param(node, 9, 1, 300) == CoreStatus::Ok);
    rig.run_until("the failed Set to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == node);
    CHECK(ev->failed_param_id == 9u);
    CHECK(ev->failed_reason == omgp::ERR_NOT_PERMITTED);
    CHECK(rig.engine().suppressed_param_reports() == 0u);
}

TEST_CASE(
    "#1355: a Get result is never suppressed — it names a request id, not a node — and its id "
    "is released [params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 42, 0});
    ParamRequestId id = 0;
    REQUIRE(engine.get_param(node, 3, 0, id) == CoreStatus::Ok);
    rig.run_until("the Get result to be queued", [&] { return Bk::results_pending(engine) == 1u; });
    REQUIRE(hand_slot0_id_to_slot4(rig) == node);

    engine.drain_callbacks(kParamCapacity * 4u);
    REQUIRE(rig.recorder().result_ids.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    CHECK(engine.suppressed_param_reports() == 0u);
    // Released exactly as before (R-10, #1125): a new Get is not refused RequestIdReused.
    ParamRequestId next = 0;
    CHECK(engine.get_param(node, 3, 0, next) == CoreStatus::Ok);
}

TEST_CASE("#1355: the generation advances by exactly one per assignment and skips 0 when it wraps "
          "[params][us2]") {
    // "Changed" is not enough: a release that overwrote the kept generation with any other value
    // would still read as changed. Exact values pin both the release sites' keeping and the
    // assignment's increment.
    Rig rig;
    bring_up_quiet_with_spare(rig);
    const uint8_t id = rig.a_discovered_node();
    const uint8_t g1 = Bk::node(rig.engine(), id).enrol_generation;
    REQUIRE(g1 == 1u);
    const auto cycle_slot0 = [&] {
        rig.unplug_slot(0);
        rig.plug_slot(0);
        rig.run_until("the module to be rediscovered", [&] {
            return rig.engine().discovery_state(id) == DiscoveryState::Discovered;
        });
    };
    cycle_slot0();
    CHECK(Bk::node(rig.engine(), id).enrol_generation == 2u);
    Bk::node(rig.engine(), id).enrol_generation = 255u; // 254 re-assignments, by the seam
    cycle_slot0();
    CHECK(Bk::node(rig.engine(), id).enrol_generation == 1u); // 0 means "never assigned"
}

TEST_CASE("#1355: a dropped Set whose id is still held by the SAME enrolment is delivered, not "
          "suppressed [params][us2]") {
    // Suppression keys on the enrolment, not on presence: report_param_dropped() fires whenever
    // the target is not Discovered, and an id still in use by the enrolment the Set was accepted
    // for is not a different module. The state is set through the seam (the record stays in use,
    // same generation, but not Discovered); whether a rig path reaches it is not shown here.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    REQUIRE(engine.set_param(node, 7, 0xFF, 5) == CoreStatus::Ok);
    Bk::node(engine, node).discovery = DiscoveryState::Undiscovered;
    rig.run_until("the dropped Set to be reported", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) == 1u;
    });
    REQUIRE(Bk::node(engine, node).in_use);
    engine.drain_callbacks(kParamCapacity * 4u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    CHECK(engine.suppressed_param_reports() == 0u);
}

TEST_CASE("#1355: the suppression counter saturates at UINT32_MAX and the report is still consumed "
          "[params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});
    REQUIRE(engine.set_param(node, 9, 1, 300) == CoreStatus::Ok);
    rig.run_until("the failed Set to be reported", [&] {
        return Bk::lifecycle_pending(engine, LifecycleKind::ParamSetFailed) == 1u;
    });
    REQUIRE(hand_slot0_id_to_slot4(rig) == node);
    Bk::suppressed_param_reports(engine) = UINT32_MAX;
    engine.drain_callbacks(kParamCapacity * 4u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
    CHECK(engine.suppressed_param_reports() == UINT32_MAX);
}

TEST_CASE("#1355: an id released by a backplane SHRINKING keeps its generation, so its next "
          "assignment is exactly one more [params][us2]") {
    // The third record reset: slots past a smaller slot_count are released through their own
    // path in reconcile_slot_map(), which must keep the generation as the emptied-slot path does.
    Rig rig;
    bring_up_quiet_with_spare(rig); // five slots, 0..3 filled
    uint8_t id = 0;
    for (unsigned n = omgp::ADDR_module_min; n <= omgp::ADDR_module_max; ++n) {
        const auto cand = static_cast<uint8_t>(n);
        if (rig.engine().discovery_state(cand) == DiscoveryState::Discovered &&
            Bk::node(rig.engine(), cand).slot == 3u) {
            id = cand;
        }
    }
    REQUIRE(id != 0u);
    const uint8_t g = Bk::node(rig.engine(), id).enrol_generation;
    rig.resize(3); // slot 3 is gone
    REQUIRE_FALSE(Bk::node(rig.engine(), id).in_use);
    rig.resize(5);
    rig.plug_slot(3);
    rig.run_until("slot 3's module to be rediscovered",
                  [&] { return rig.engine().discovery_state(id) == DiscoveryState::Discovered; });
    REQUIRE(Bk::node(rig.engine(), id).slot == 3u);
    CHECK(Bk::node(rig.engine(), id).enrol_generation == static_cast<uint8_t>(g + 1u));
}

// =================================================================================================
// #1470 (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
// design choices", item 7): a queued Set or Get is refused at ISSUE when its node id belongs to
// another enrolment than the one it was accepted for (spec FR-009/FR-010).
//
// HOW THE STATE IS REACHED: the hand-over is the engine's own reconcile_slot_map(), run between two
// superframes, but the new module's Discovered state is written through the seam. Discovering it by
// superframes would first drain the parameter ring, which drops the item while the record is still
// Undiscovered. So these cases show what the gate does in the state, not that a rig reaches it.
// =================================================================================================

namespace {

struct IssueLog {
    std::vector<TranscriptEntry> lines;
    static void record(void* ctx, const TranscriptEntry& entry) {
        static_cast<IssueLog*>(ctx)->lines.push_back(entry);
    }
    size_t count(uint8_t opcode, uint8_t node_id) const {
        size_t n = 0;
        for (const TranscriptEntry& e : lines) {
            n += (e.opcode == opcode && e.node_id == node_id) ? 1u : 0u;
        }
        return n;
    }
};

// Slot 0's id goes to a new enrolment, in `new_slot`, that is already Discovered, with no
// superframe run in between: whatever is queued for the id has not been examined.
void reassign_unexamined(Rig& rig, uint8_t id, uint8_t new_slot) {
    const uint8_t before = Bk::node(rig.engine(), id).enrol_generation;
    rig.unplug_slot(0);
    rig.plug_slot(new_slot);
    REQUIRE(Bk::node(rig.engine(), id).in_use);
    REQUIRE(Bk::node(rig.engine(), id).slot == new_slot);
    REQUIRE(Bk::node(rig.engine(), id).enrol_generation != before);
    Bk::node(rig.engine(), id).discovery = DiscoveryState::Discovered;
}

// Runs until the parameter ring is empty, then long enough for a transaction it issued to be
// answered and reported: an item that was issued and one that was refused both leave the ring.
void run_ring_out(Rig& rig) {
    rig.run_until("the parameter ring to empty",
                  [&] { return Bk::param_queued(rig.engine()) == 0u; });
    for (int i = 0; i < 400; ++i) {
        rig.step(byte_us());
    }
}

} // namespace

TEST_CASE("#1470: a queued Set whose id now belongs to another enrolment is not issued, and its "
          "report is suppressed and counted [params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    IssueLog log;
    Bk::set_transcript(engine, &IssueLog::record, &log);
    const uint8_t id = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0}); // the wrong module WOULD accept it
    REQUIRE(engine.set_param(id, 9, 1, 300) == CoreStatus::Ok);
    SECTION("the id went to a module in another slot") {
        reassign_unexamined(rig, id, 4);
    }
    SECTION("the same slot was emptied and filled again") {
        reassign_unexamined(rig, id, 0);
    }
    const uint32_t dropped_before = engine.dropped_deliveries();

    run_ring_out(rig);
    CHECK(log.count(omgp::OP_SET_PARAM, id) == 0u);

    engine.drain_callbacks(kParamCapacity * 4u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
    CHECK(engine.suppressed_param_reports() == 1u);
    CHECK(engine.dropped_deliveries() == dropped_before);
}

TEST_CASE("#1470: a queued Get whose id now belongs to another enrolment is not issued, and fails "
          "under its own request id [params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    IssueLog log;
    Bk::set_transcript(engine, &IssueLog::record, &log);
    const uint8_t id = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 42, 0}); // the wrong module WOULD answer 42
    // Two, so that the second request id is not 0, the value an unwritten one would read as.
    ParamRequestId first = 0;
    ParamRequestId second = 0;
    REQUIRE(engine.get_param(id, 3, 0, first) == CoreStatus::Ok);
    REQUIRE(engine.get_param(id, 4, 0, second) == CoreStatus::Ok);
    REQUIRE(second != 0u);
    reassign_unexamined(rig, id, 4);

    run_ring_out(rig);
    CHECK(log.count(omgp::OP_GET_PARAM, id) == 0u);

    engine.drain_callbacks(kParamCapacity * 4u);
    REQUIRE(rig.recorder().result_ids == std::vector<ParamRequestId>{first, second});
    for (const ParamResult& r : rig.recorder().results) {
        CHECK_FALSE(r.ok);
        CHECK(r.value == 0u);
        CHECK(r.reason == 0u); // no L3 code: no module was asked
    }
    CHECK(engine.suppressed_param_reports() == 0u); // a Get's failure is delivered, not suppressed
    // R-10: both ids are back in the pool.
    ParamRequestId next = 0xFF;
    REQUIRE(engine.get_param(id, 3, 0, next) == CoreStatus::Ok);
    CHECK(next == first);
}

TEST_CASE("#1470: a refused Set whose report has no room is parked, and does not hold up another "
          "module's Set [params][us2]") {
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    IssueLog log;
    Bk::set_transcript(engine, &IssueLog::record, &log);
    const uint8_t id = rig.a_discovered_node();
    const auto healthy = static_cast<uint8_t>(id + 1u);
    REQUIRE(engine.discovery_state(healthy) == DiscoveryState::Discovered);
    rig.arm_params(ParamStep{true, 0, 0});
    REQUIRE(engine.set_param(id, 9, 1, 300) == CoreStatus::Ok);
    REQUIRE(engine.set_param(healthy, 9, 1, 300) == CoreStatus::Ok);
    reassign_unexamined(rig, id, 4);
    Bk::fill_lifecycle(engine);

    rig.run_until("the other module's Set to be issued",
                  [&] { return log.count(omgp::OP_SET_PARAM, healthy) == 1u; });
    for (int i = 0; i < 400; ++i) {
        rig.step(byte_us());
    }
    CHECK(log.count(omgp::OP_SET_PARAM, id) == 0u);
    CHECK(Bk::param_queued(engine) == 1u); // parked for its report

    engine.drain_callbacks(kParamCapacity * 4u);
    run_ring_out(rig);
    engine.drain_callbacks(kParamCapacity * 4u);
    CHECK(log.count(omgp::OP_SET_PARAM, id) == 0u);
    CHECK(engine.suppressed_param_reports() == 1u);
}

TEST_CASE("#1470: a parked Set is never issued, even to the SAME enrolment once it is Discovered "
          "again [params][us2]") {
    // What ParamOpItem::retired still decides on its own. Where the id changed hands, the
    // generation refuses the parked item too, so the AS3 case above no longer tells the two apart.
    // The state is set through the seam; whether a rig path reaches it is not shown here.
    Rig rig;
    bring_up_quiet(rig);
    CoreEngine& engine = rig.engine();
    IssueLog log;
    Bk::set_transcript(engine, &IssueLog::record, &log);
    const uint8_t id = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 0, 0});
    REQUIRE(engine.set_param(id, 9, 1, 300) == CoreStatus::Ok);
    Bk::fill_lifecycle(engine);
    // DescriptorRejected: not Discovered, and no pass moves a node out of it by itself.
    Bk::node(engine, id).discovery = DiscoveryState::DescriptorRejected;
    for (int i = 0; i < 400; ++i) {
        rig.step(byte_us());
    }
    REQUIRE(Bk::param_queued(engine) == 1u); // given up, and parked for its report
    Bk::node(engine, id).discovery = DiscoveryState::Discovered;
    for (int i = 0; i < 400; ++i) {
        rig.step(byte_us());
    }
    CHECK(log.count(omgp::OP_SET_PARAM, id) == 0u);
    CHECK(Bk::param_queued(engine) == 1u);
}

TEST_CASE("#1470: a queued Set and Get whose id is held by the SAME enrolment are both issued "
          "[params][us2]") {
    // The control, passing before the change too. The hand-over happens BEFORE the calls, so the
    // generation compared is not the first one.
    Rig rig;
    bring_up_quiet_with_spare(rig);
    CoreEngine& engine = rig.engine();
    const uint8_t id = hand_slot0_id_to_slot4(rig);
    engine.drain_callbacks(kParamCapacity * 4u);
    rig.recorder().clear();
    IssueLog log;
    Bk::set_transcript(engine, &IssueLog::record, &log);
    const ParamStep answers[] = {ParamStep{true, 0, 0}, ParamStep{true, 42, 0}};
    rig.arm_params(answers, 2);
    ParamRequestId req = 0;
    REQUIRE(engine.set_param(id, 9, 1, 300) == CoreStatus::Ok);
    REQUIRE(engine.get_param(id, 3, 0, req) == CoreStatus::Ok);

    run_ring_out(rig);
    CHECK(log.count(omgp::OP_SET_PARAM, id) == 1u);
    CHECK(log.count(omgp::OP_GET_PARAM, id) == 1u);
    engine.drain_callbacks(kParamCapacity * 4u);
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().results[0].ok);
    CHECK(rig.recorder().results[0].value == 42u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
}

// =================================================================================================
// #1356: a parameter answer is accepted only from the node that was asked
// =================================================================================================
//
// protocol-l3 §3: the header's node_id is the "target for requests, source for responses". #158's
// receiver rule (trunk §5) accepts any id in the answering backplane's own slots, so a backplane
// answering for the WRONG slot of its own rig passes it. These cases are the addressee half.

namespace {

// A second module behind the same backplane as `node`: an id #158's rule accepts from it.
uint8_t another_slots_module(Rig& rig, uint8_t node) {
    for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
        const uint8_t other = static_cast<uint8_t>(id);
        if (other != node && rig.engine().discovery_state(other) == DiscoveryState::Discovered) {
            REQUIRE(Bk::node(rig.engine(), other).backplane_addr ==
                    Bk::node(rig.engine(), node).backplane_addr);
            return other;
        }
    }
    FAIL("this rig has only one discovered module");
    return 0;
}

// One Get of (7, 2) for `node`, its answer's header naming `answered`; the delivered result.
ParamResult get_answered_as(Rig& rig, uint8_t node, uint8_t answered) {
    rig.node().set_answer_node_id(omgp::ADDR_backplane_min, answered);
    ParamRequestId id = 0xA5;
    REQUIRE(rig.engine().get_param(node, 7, 2, id) == CoreStatus::Ok);
    rig.run_until("the Get to be reported",
                  [&] { return Bk::results_pending(rig.engine()) == 1u; });
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().results.size() == 1u);
    CHECK(rig.recorder().result_ids[0] == id);
    return rig.recorder().results[0];
}

} // namespace

TEST_CASE("#1356: a GET_PARAM answer naming another slot's module is refused — reported not-ok "
          "under the request's own id, its value never delivered") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{true, 1234, 0});

    const ParamResult r = get_answered_as(rig, node, another_slots_module(rig, node));

    CHECK_FALSE(r.ok);
    CHECK(r.value == 0u);
    CHECK(r.reason == omgp::core::kParamFailureNoErrorCode);
    // #158's rule accepted every one of these answers: this refusal is not that one.
    CHECK(rig.engine().discarded_responses(omgp::ADDR_backplane_min) == 0u);
}

TEST_CASE("#1356: an ERROR answer naming another slot's module is refused too — its code is not "
          "reported as the asked module's reason") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    rig.arm_params(ParamStep{false, 0, omgp::ERR_NOT_PERMITTED});

    const ParamResult r = get_answered_as(rig, node, another_slots_module(rig, node));

    CHECK_FALSE(r.ok);
    CHECK(r.reason == omgp::core::kParamFailureNoErrorCode);
}

TEST_CASE("#1356: a GET_PARAM answer naming the host, a backplane, a reserved id or an unassigned "
          "module id is refused") {
    // protocol-l3 §2's ranges. ADDR_backplane_min is the answering backplane's OWN address, the
    // one id here that #158's rule accepts; the others are refused by either rule.
    const uint8_t answered = GENERATE(uint8_t{omgp::ADDR_host}, uint8_t{omgp::ADDR_backplane_min},
                                      uint8_t{omgp::ADDR_backplane_max}, uint8_t{0x80},
                                      uint8_t{0xFF}, uint8_t{omgp::ADDR_module_max});
    INFO("answered as " << static_cast<unsigned>(answered));
    Rig rig;
    bring_up_quiet(rig);
    REQUIRE_FALSE(Bk::node(rig.engine(), omgp::ADDR_module_max).in_use);
    rig.arm_params(ParamStep{true, 1234, 0});

    const ParamResult r = get_answered_as(rig, rig.a_discovered_node(), answered);

    CHECK_FALSE(r.ok);
    CHECK(r.value == 0u);
}

TEST_CASE("#1356: a SET_PARAM acceptance naming another slot's module does not complete the Set — "
          "ParamSetFailed is delivered for the node that was asked") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const uint8_t other = another_slots_module(rig, node);
    rig.arm_params(ParamStep{true, 0, 0});
    rig.node().set_answer_node_id(omgp::ADDR_backplane_min, other);

    REQUIRE(rig.engine().set_param(node, 9, 1, 300) == CoreStatus::Ok);
    rig.run_until("the refused Set to be reported", [&] {
        return Bk::lifecycle_pending(rig.engine(), LifecycleKind::ParamSetFailed) == 1u;
    });
    rig.engine().drain_callbacks();

    REQUIRE(rig.recorder().count(LifecycleKind::ParamSetFailed) == 1u);
    const LifecycleEvent* ev = rig.recorder().first(LifecycleKind::ParamSetFailed);
    REQUIRE(ev != nullptr);
    CHECK(ev->node_id == node);
    CHECK(ev->failed_param_id == 9u);
    CHECK(ev->failed_scope == 1u);
    CHECK(ev->failed_reason == omgp::core::kParamFailureNoErrorCode);
}

TEST_CASE("#1356: accepted-path twin — answers naming the node that was asked complete the Set "
          "silently and deliver the Get's value") {
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    const ParamStep answers[] = {ParamStep{true, 0, 0}, ParamStep{true, 1234, 0}};
    rig.arm_params(answers, 2);
    REQUIRE(rig.engine().set_param(node, 9, 1, 300) == CoreStatus::Ok);

    // Forged AS the addressee, so the header byte is the only thing the refused twins change.
    const ParamResult r = get_answered_as(rig, node, node);

    CHECK(r.ok);
    CHECK(r.value == 1234u);
    CHECK(rig.recorder().count(LifecycleKind::ParamSetFailed) == 0u);
}

TEST_CASE("#1356: a refused answer is no silence of the module's — the module is not reported "
          "suspect for an answer its backplane misaddressed") {
    // trunk §8's bracketing charges the module when its backplane answers for itself and gives
    // NOTHING for the slot. A misaddressed answer is something, under the wrong id. Two controls:
    // the same answer rightly addressed, and a slot that does give nothing, which IS charged.
    enum Answer { Right, Misaddressed, None };
    const Answer answer = GENERATE(Right, Misaddressed, None);
    INFO("answer " << answer);
    Rig rig;
    bring_up_quiet(rig);
    const uint8_t node = rig.a_discovered_node();
    if (answer == None) {
        rig.arm_param_silence();
    } else {
        rig.arm_params(ParamStep{true, 1234, 0});
    }
    rig.recorder().clear();
    if (answer == Misaddressed) {
        rig.node().set_answer_node_id(omgp::ADDR_backplane_min, omgp::ADDR_backplane_min);
    }
    const unsigned kGets = 3u * omgp::TRUNK_suspect_after_failures;
    for (unsigned i = 0; i < kGets; ++i) {
        // One at a time, so the backplane's own polls are answered between them.
        ParamRequestId id = 0;
        REQUIRE(rig.engine().get_param(node, 7, 2, id) == CoreStatus::Ok);
        rig.run_until("the Get to be reported",
                      [&] { return Bk::results_pending(rig.engine()) == 1u; });
        rig.engine().drain_callbacks();
        CHECK(rig.recorder().results.back().ok == (answer == Right));
    }
    CHECK(rig.engine().misaddressed_answers(omgp::ADDR_backplane_min) ==
          (answer == Misaddressed ? kGets : 0u));
    CHECK(rig.recorder().count(LifecycleKind::NodeSuspect) == (answer == None ? 1u : 0u));
    // Nor the backplane, whose own polls are answered in between: ruled 2026-12-27, until #1534.
    CHECK(rig.recorder().count(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(Bk::node(rig.engine(), node).silence_unattributed == (answer == None));
}
