// Unit tests for trunk §7's ERR_BUSY budget (#157, #110 F1b; values ruled 2026-12-20, #1128).
//
// trunk §7: "8 consecutive ERR_BUSY answers to the same request count as one failed transaction,
// after which the host backs off exponentially for that node and reports it". Rulings 2026-12-21
// on #157: "the same request" is the same opcode and payload to the same node, whatever its seq;
// any valid non-ERR_BUSY answer from the node resets every count and the interval and leaves the
// back-off. Ruling 2026-12-20 (#1132): once a request's budget is exhausted, further ERR_BUSY
// answers are not valid responses for trunk §7's SUSPECT -> OFFLINE rule.
//
// Most cases feed complete_request() one transaction at a time through the seam (transact()), so
// a count can be stepped exactly; the cadence case drives the real scheduler against the mock rig.
// The scenario file tests/scenarios/f01b-busy-forever.yaml states the rig-level outcome; until F4's
// scenario_runner exists it is linted only (maintainer evidence ruling 2026-12-20).
//
// The rig, the recorder and the descriptor helper are tests/unit/test_core_lifecycle.cpp's, copied,
// as every test_core_*.cpp file carries its own.

#include <algorithm>

#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_header.hpp"
#include "l3/l3_payload.hpp"
#include "l3/l3_types.hpp"
#include "link/byte_wire.hpp"
#include "link/frame.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"
#include "required_records.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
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
    // #157: whether the scheduler would hold `node` off at `now_us`.
    static bool backoff_holds(const CoreEngine& engine, uint8_t node, uint64_t now_us) {
        return engine.busy_backoff_holds(node, now_us);
    }
    // #157: the health tracker the busy budget's hint reaches.
    static omgp::link::HealthTracker& health(CoreEngine& engine) {
        return engine.health_;
    }
    // #157: one transaction of `kind` to (addr, node) carrying `opcode`/`req`, completed with
    // `msg` as its answer (or as a link failure when msg == nullptr) — the exact state
    // begin_request() leaves and the exact call link::Master's terminal event makes. Lets a case
    // count busy answers one by one instead of through the scheduler's cadence.
    enum class Kind { StatusPoll, SlotMap, EventDrain, SelectChannel };
    static void transact(CoreEngine& engine, Kind kind, uint8_t addr, uint8_t node, uint8_t opcode,
                         const uint8_t* req, uint8_t req_len, const uint8_t* msg, size_t msg_len,
                         uint64_t now_us) {
        engine.tx_kind_ = kind == Kind::StatusPoll      ? CoreEngine::TxKind::StatusPoll
                          : kind == Kind::SlotMap       ? CoreEngine::TxKind::SlotMap
                          : kind == Kind::SelectChannel ? CoreEngine::TxKind::SelectChannel
                                                        : CoreEngine::TxKind::EventDrain;
        engine.tx_addr_ = addr;
        engine.tx_node_ = node;
        engine.tx_issued_us_ = now_us;
        engine.note_request_signature(opcode, req, req_len);
        omgp::link::MasterEvent ev{};
        if (msg == nullptr) {
            ev.kind = omgp::link::MasterEvent::Failed;
            ev.reason = omgp::link::MasterEvent::Timeout;
        } else {
            ev.kind = omgp::link::MasterEvent::Answered;
            ev.response.src = addr;
            ev.response.dst = omgp::ADDR_host;
            ev.response.response = true;
            ev.response.payload = msg;
            ev.response.len = static_cast<uint8_t>(msg_len);
        }
        engine.complete_request(ev, now_us);
    }
    // #1367: account_busy()'s VERDICT on one answer to a request `opcode` of `addr`'s own, read
    // rather than inferred from the end state. An enumerator not named here is "another verdict",
    // so a case can say which verdicts an answer must NOT get.
    static const char* verdict(CoreEngine& engine, uint8_t addr, uint8_t opcode, const uint8_t* msg,
                               size_t msg_len, uint64_t now_us) {
        engine.tx_addr_ = addr;
        engine.tx_node_ = addr;
        engine.note_request_signature(opcode, nullptr, 0);
        omgp::link::FrameFields f{};
        f.src = addr;
        f.dst = omgp::ADDR_host;
        f.response = true;
        f.payload = msg;
        f.len = static_cast<uint8_t>(msg_len);
        switch (engine.account_busy(f, now_us)) {
        case CoreEngine::BusyVerdict::NotBusy:
            return "NotBusy";
        case CoreEngine::BusyVerdict::Undecodable:
            return "Undecodable";
        case CoreEngine::BusyVerdict::UndecodableRun:
            return "UndecodableRun";
        case CoreEngine::BusyVerdict::NotAnAnswer:
            return "NotAnAnswer";
        case CoreEngine::BusyVerdict::NotAnAnswerRun:
            return "NotAnAnswerRun";
        default:
            return "another verdict";
        }
    }
    // #1534: a full lifecycle ring, through the production enqueue.
    static bool enqueue_lifecycle(CoreEngine& engine, const LifecycleEvent& ev) {
        return engine.enqueue_lifecycle(ev);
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

// --- a wire that can answer with a frame nobody can read (#1240) --------------------------------
//
// MockL3Node answers through the real codecs, which refuse to build a message that is not one. This
// passes everything through to it, except that while garble(addr) is in force every request to
// `addr` is answered here instead, by a frame L2 accepts (right addresses and seq, good CRC, inside
// T_resp) whose L3 content is an OP_ERROR with no body to hold a code. Off until garble() is
// called, so every case that does not call it runs on MockL3Node's own bytes.
class GarblingWire final : public omgp::link::ByteWire {
  public:
    GarblingWire(MockL3Node& inner, FakeClock& clock) : inner_(inner), clock_(clock) {}

    void garble(uint8_t addr) {
        addr_ = addr;
    }
    // #1367: from here on `addr` answers ERR_BUSY to everything, except that every `every`-th
    // answer is an ERROR whose flags say error but not response (protocol-l3 §3.1).
    void busy_with_non_responses(uint8_t addr, uint32_t every) {
        addr_ = addr;
        every_ = every;
    }
    size_t non_responses() const {
        return non_responses_;
    }
    // Requests answered unreadably: to the trunk address itself, and to a module behind it.
    size_t own_garbled() const {
        return own_;
    }
    size_t bridged_garbled() const {
        return bridged_;
    }

    uint64_t transmit(const uint8_t* bytes, size_t n, uint64_t now_us) override {
        omgp::link::Deframer parser;
        omgp::link::FrameView view{};
        for (size_t i = 0; i < n; ++i) {
            if (parser.feed(bytes[i], view) && addr_ != omgp::ADDR_host && view.f.dst == addr_) {
                const uint64_t tx_end = now_us + n * wire_byte_us();
                answer(view.f, tx_end + omgp::TRUNK_T_turn_min_us);
                return tx_end;
            }
        }
        return inner_.transmit(bytes, n, now_us);
    }
    bool receive(uint8_t& byte, uint64_t& start_us) override {
        if (pos_ == len_) {
            return inner_.receive(byte, start_us);
        }
        const uint64_t at = t0_ + pos_ * wire_byte_us();
        if (at > clock_.now_us()) {
            return false;
        }
        byte = buf_[pos_++];
        start_us = at;
        return true;
    }
    uint32_t bit_rate() const override {
        return inner_.bit_rate();
    }
    void set_bit_rate(uint32_t bps) override {
        inner_.set_bit_rate(bps);
    }

  private:
    uint64_t wire_byte_us() const {
        return omgp::link::byte_time_us(inner_.bit_rate());
    }
    void answer(const omgp::link::FrameFields& req, uint64_t at) {
        omgp::l3::Header h{};
        omgp::l3::Bytes body{};
        REQUIRE(omgp::l3::decode_message(req.payload, req.len, h, body) == omgp::l3::Status::Ok);
        ++(h.node_id == addr_ ? own_ : bridged_);
        h.opcode = omgp::OP_ERROR;
        h.flags = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);
        h.payload_len = every_ == 0u ? 0u : 1u;
        const bool non_response = every_ != 0u && ++answered_ % every_ == 0u;
        if (non_response) {
            ++non_responses_;
            h.flags = omgp::FLAG_error;
        }
        uint8_t msg[omgp::LIMIT_max_l3_message];
        size_t msg_len = 0;
        REQUIRE(omgp::l3::encode_header(h, msg, sizeof msg, msg_len) == omgp::l3::Status::Ok);
        if (every_ != 0u) {
            msg[msg_len++] = non_response ? omgp::ERR_INTERNAL : omgp::ERR_BUSY;
        }
        omgp::link::FrameFields f{};
        f.dst = req.src;
        f.src = req.dst;
        f.response = true;
        f.seq = req.seq;
        f.len = static_cast<uint8_t>(msg_len);
        f.payload = msg;
        REQUIRE(omgp::link::encode_frame(f, buf_, sizeof buf_, len_) == omgp::link::Status::Ok);
        pos_ = 0;
        t0_ = at;
    }

    MockL3Node& inner_;
    FakeClock& clock_;
    uint8_t addr_ = omgp::ADDR_host; // ADDR_host: nobody
    size_t own_ = 0, bridged_ = 0;
    uint32_t every_ = 0, answered_ = 0; // #1367; every_ == 0: garble() is in force
    size_t non_responses_ = 0;
    uint8_t buf_[omgp::link::kMaxWire] = {};
    size_t len_ = 0, pos_ = 0;
    uint64_t t0_ = 0;
};

// --- the rig ------------------------------------------------------------------------------------
//
// ONE MODULE PER BACKPLANE in every case that scripts module answers, for the reason
// contracts/mock-l3-node.md gives: a module is addressed through its backplane's own trunk
// address, so two modules behind one backplane share one script and no case could then say which
// of them answered.
class Rig {
  public:
    Rig() : node_(clock_), wire_(node_, clock_), descriptor_(make_descriptor()) {
        recorder_.superframe = &delivered_superframe_;
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        callbacks_.on_param_result = &Recorder::on_param_result;
        engine_ = std::make_unique<CoreEngine>(wire_, clock_, omgp::ADDR_host, callbacks_);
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

    // #157: installs an arbitrary script at `addr`, kept alive by the rig.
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
    GarblingWire& wire() {
        return wire_;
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
    GarblingWire wire_;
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

constexpr uint32_t kBudget = omgp::TRUNK_busy_budget;
constexpr uint64_t kBaseUs = static_cast<uint64_t>(omgp::TRUNK_busy_backoff_base_ms) * 1000u;
constexpr uint64_t kCeilingUs = static_cast<uint64_t>(omgp::TRUNK_busy_backoff_ceiling_ms) * 1000u;
constexpr uint8_t kBp = omgp::ADDR_backplane_min;
using Kind = Bk::Kind;

// One L3 RESPONSE from `node`: opcode + payload, encoded by the real codecs.
struct Msg {
    uint8_t bytes[omgp::LIMIT_max_l3_message] = {};
    size_t len = 0;
};
Msg response(uint8_t node, uint8_t opcode, const uint8_t* payload, size_t payload_len) {
    Msg m;
    omgp::l3::Header h{};
    h.opcode = opcode;
    h.node_id = node;
    h.flags = omgp::FLAG_response;
    h.payload_len = static_cast<uint8_t>(payload_len);
    REQUIRE(omgp::l3::encode_header(h, m.bytes, sizeof m.bytes, m.len) == omgp::l3::Status::Ok);
    for (size_t i = 0; i < payload_len; ++i) {
        m.bytes[m.len + i] = payload[i];
    }
    m.len += payload_len;
    return m;
}
Msg busy_from(uint8_t node) {
    omgp::l3::ErrorResp e{};
    e.code = omgp::ERR_BUSY;
    uint8_t p[omgp::LIMIT_max_l3_payload];
    size_t n = 0;
    REQUIRE(omgp::l3::encode_error_resp(e, p, sizeof p, n) == omgp::l3::Status::Ok);
    return response(node, omgp::OP_ERROR, p, n);
}
Msg status_from(uint8_t node) {
    omgp::l3::StatusBlock b{};
    b.state = omgp::STATE_READY;
    b.uptime_s = 1;
    uint8_t p[omgp::LIMIT_max_l3_payload];
    size_t n = 0;
    REQUIRE(omgp::l3::encode_status_block(b, p, sizeof p, n) == omgp::l3::Status::Ok);
    return response(node, omgp::OP_GET_STATUS, p, n);
}

// A backplane's own status poll (request A) and slot-map read (request B), answered `m`.
void poll(Rig& rig, const Msg& m, uint64_t now_us) {
    Bk::transact(rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS, nullptr, 0, m.bytes,
                 m.len, now_us);
}
void slot_map(Rig& rig, const Msg& m, uint64_t now_us) {
    Bk::transact(rig.engine(), Kind::SlotMap, kBp, kBp, omgp::OP_BP_SLOT_MAP, nullptr, 0, m.bytes,
                 m.len, now_us);
}
void poll_times_out(Rig& rig, uint64_t now_us) {
    Bk::transact(rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS, nullptr, 0, nullptr,
                 0, now_us);
}

const omgp::core::BusyState& bp_busy(Rig& rig) {
    return Bk::backplane(rig.engine(), kBp).busy;
}
uint8_t count_for(const omgp::core::BusyState& s, uint8_t opcode) {
    for (const omgp::core::BusyRequestCount& r : s.requests) {
        if (r.used && r.opcode == opcode) {
            return r.count;
        }
    }
    return 0;
}
omgp::link::HealthState bp_health(Rig& rig) {
    return Bk::health(rig.engine()).state(kBp);
}

// A rig with kBp enrolled and its module discovered, deliveries cleared, and a clock origin far
// enough past the rig's own that the seam's instants never run backwards.
struct BusyRig {
    Rig rig;
    uint8_t module = 0;
    uint64_t t0 = 0;
    BusyRig() {
        module = rig.bring_up(kBp);
        rig.engine().drain_callbacks(64);
        rig.recorder().clear();
        t0 = rig.now_us() + 1000u;
    }
    size_t reports(LifecycleKind k) {
        rig.engine().drain_callbacks(64);
        return rig.recorder().count(k);
    }
};

} // namespace

// =================================================================================================
// The budget and its boundary
// =================================================================================================

TEST_CASE("#157 (trunk §7): budget-1 busy answers to one request leave the node enrolled at normal "
          "cadence with nothing reported; the budget-th enters back-off") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, b.t0 + i);
    }
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 0u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);

    poll(b.rig, busy, b.t0 + kBudget);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(bp_busy(b.rig).interval_us == kBaseUs);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
    CHECK(b.rig.recorder().first(LifecycleKind::NodeBusyBackoff).ev.node_id == kBp);
    // One failed transaction, not an immediate SUSPECT.
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
}

TEST_CASE("#157: busy answers are counted per request — a different request starts its own count "
          "and does not reset the first") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, b.t0 + i); // request A: budget-1 busies
    }
    slot_map(b.rig, busy, b.t0 + 100u); // request B
    CHECK(count_for(bp_busy(b.rig), omgp::OP_BP_SLOT_MAP) == 1u);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 0u);
    // A's count survived B: one more to A exhausts it.
    poll(b.rig, busy, b.t0 + 200u);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
}

TEST_CASE(
    "#157 (ruling 2026-12-21): a valid non-busy answer to ANY request resets every count, the "
    "interval, and leaves back-off, reported once") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, b.t0 + i);
    }
    slot_map(b.rig, busy, b.t0 + 50u);
    poll(b.rig, status_from(kBp), b.t0 + 60u); // valid, non-busy
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == 0u);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_BP_SLOT_MAP) == 0u);

    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, b.t0 + 100u + i);
    }
    REQUIRE(bp_busy(b.rig).backoff);
    poll(b.rig, status_from(kBp), b.t0 + 1000u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    CHECK(bp_busy(b.rig).interval_us == 0u);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 1u);
    poll(b.rig, status_from(kBp), b.t0 + 2000u);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 1u);
}

TEST_CASE("#157 [timing:busy_backoff]: the back-off interval doubles per further busy from "
          "TRUNK_busy_backoff_base_ms and saturates at TRUNK_busy_backoff_ceiling_ms") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(bp_busy(b.rig).backoff);
    uint64_t want = kBaseUs;
    CHECK(bp_busy(b.rig).interval_us == want);
    CHECK(bp_busy(b.rig).until_us == t - 1u + want);
    int at_ceiling = 0;
    while (at_ceiling < 2) {
        poll(b.rig, busy, t);
        want = want * 2u > kCeilingUs ? kCeilingUs : want * 2u;
        CHECK(bp_busy(b.rig).interval_us == want);
        CHECK(bp_busy(b.rig).until_us == t + want);
        if (want == kCeilingUs) {
            ++at_ceiling;
        }
        t += want;
    }
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u); // one report for the whole episode
}

TEST_CASE("#157: one busy then one valid answer leaves the count at zero — a non-ERROR answer is "
          "never counted as busy") {
    BusyRig b;
    poll(b.rig, busy_from(kBp), b.t0);
    REQUIRE(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == 1u);
    poll(b.rig, status_from(kBp), b.t0 + 1u);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == 0u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
}

// =================================================================================================
// An answer is not evidence unless it DECODES (trunk §7/§8; red team round 1 on PR #1228)
//
// trunk §7 conditions every recovery on a "valid response": "Such a node recovers as any OFFLINE
// node does, on its first valid response", and §6's enrolment rule says the same. An answer L2
// accepted, whose L3 node id passes the §5 receiver rule (#158), but of which no reader can make an
// L3 message at all, is not one — so it resets no busy count, ends no back-off, and is not a failed
// transaction either (trunk §7 lists those: a timeout, a CRC failure, an exhausted busy budget).
// It is therefore scored as NEITHER, exactly as a busy past an exhaustion is (#1132).
//
// "No reader can make a message of it" is narrow on purpose: a bad header, a payload_len that does
// not match, or an OP_ERROR with no body to hold a code. An ERROR whose code is merely unallocated,
// or whose detail runs past LIMIT_error_detail_max, IS an answer — see the next section.
// =================================================================================================

namespace {
// A well-formed header naming the answering node whose payload is no message: an OP_ERROR response
// with no error body at all, so there is not even a code byte. The shape a merely buggy module
// produces, not only a hostile one.
Msg undecodable_from(uint8_t node) {
    return response(node, omgp::OP_ERROR, nullptr, 0);
}
} // namespace

TEST_CASE("#157 (trunk §7): an answer whose payload does not decode is not a valid response — it "
          "resets no busy count and the budget still exhausts") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    poll(b.rig, undecodable_from(kBp), t++);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    poll(b.rig, busy, t++); // the budget-th busy to the SAME request
    CHECK(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
}

TEST_CASE("#157 (trunk §7): an answer too short to hold a header resets no busy count") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    static const uint8_t runt[2] = {0x00u, 0x00u};
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    Bk::transact(b.rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS, nullptr, 0, runt,
                 sizeof runt, t++);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    poll(b.rig, busy, t++);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
}

TEST_CASE("#157 (trunk §7): an answer that does not decode does not end an active back-off and "
          "reports no NodeBusyBackoffCleared") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(bp_busy(b.rig).backoff);
    const uint32_t interval = bp_busy(b.rig).interval_us;
    const uint64_t until = bp_busy(b.rig).until_us;
    REQUIRE(Bk::backoff_holds(b.rig.engine(), kBp, t));
    poll(b.rig, undecodable_from(kBp), t++);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(bp_busy(b.rig).interval_us == interval);
    CHECK(bp_busy(b.rig).until_us == until);
    CHECK(Bk::backoff_holds(b.rig.engine(), kBp, t));
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 0u);
}

TEST_CASE("#157 (trunk §7, ruling 2026-12-20 #1132): a node that interleaves an undecodable answer "
          "with its busies still reaches SUSPECT, and then OFFLINE") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    // Rounds of (budget-1) busies and one undecodable answer — the evasion the red team found.
    // The undecodable answer scores as neither, so the exhaustions are CONSECUTIVE failed
    // transactions and the third of them declares SUSPECT; four rounds is the whole of it.
    uint64_t suspect_at = 0;
    for (uint32_t round = 0; round < 4u && suspect_at == 0u; ++round) {
        for (uint32_t i = 0; i + 1u < kBudget && suspect_at == 0u; ++i) {
            poll(b.rig, busy, t++);
            if (bp_health(b.rig) == omgp::link::HealthState::SUSPECT) {
                suspect_at = t - 1u;
            }
        }
        if (suspect_at == 0u) {
            poll(b.rig, undecodable_from(kBp), t++);
        }
    }
    REQUIRE(suspect_at != 0u);
    // Nor does it rescue the node from the SUSPECT dwell: §7's 1 s runs on a VALID response.
    poll(b.rig, undecodable_from(kBp), t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint64_t offline_at =
        suspect_at + static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u;
    Bk::health(b.rig.engine()).tick(offline_at - 1u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(offline_at);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
}

TEST_CASE("#1566 (ruling 2026-12-28): a response under an opcode the host did not ask for is no "
          "answer, so it does not reset the budget, known opcode or not") {
    const uint8_t opcode = GENERATE(uint8_t{0xFEu}, omgp::OP_IDENTIFY, omgp::OP_GET_EVENT);
    CAPTURE(static_cast<unsigned>(opcode));
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    // Until 2026-12-28 any opcode reset it (ruling 2026-12-21, #1148), so one stray response per
    // budget window hid a node that is always busy.
    poll(b.rig, response(kBp, opcode, nullptr, 0), t++);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    poll(b.rig, busy, t++);
    CHECK(bp_busy(b.rig).backoff);
    poll(b.rig, response(kBp, opcode, nullptr, 0), t++);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 0u);
    // CONTROL: the answer the host did ask for.
    poll(b.rig, status_from(kBp), t++);
    CHECK_FALSE(bp_busy(b.rig).backoff);
}

// =================================================================================================
// What makes an ERROR answer READABLE for §7 (red team round 2 on PR #1228, findings 1 and 2)
//
// §7's "valid response" asks whether the NODE ANSWERED, and protocol-l3 §3.1 puts the error code
// in byte 0 of an ERROR body — so that question is settled by the code byte alone. It is NOT
// settled by whether this build's generated ERROR_CODES table allocates the value (CLAUDE.md rule
// 7: an unallocated code is a FUTURE code, exactly as an unknown opcode is a future opcode), nor
// by whether the detail fits LIMIT_error_detail_max. l3::decode_error_resp() enforces both —
// correctly, for an SDK that must not hand a caller a code it cannot name — which makes it the
// wrong oracle here. Using it, a node answering every poll promptly with a future error code was
// scored "no answer at all" and driven to OFFLINE, and an ERR_BUSY with a five-byte detail evaded
// §7's bound outright.
// =================================================================================================

namespace {
// The lowest value this build's ERROR_CODES table does not allocate — what a future protocol
// revision assigns. Derived from the generated table so that allocating 0x07 in the YAML moves
// these cases to the next free value instead of silently making them test a known code.
uint8_t unallocated_error_code() {
    for (unsigned c = 1u; c <= 0xFFu; ++c) {
        bool known = false;
        for (const uint8_t k : omgp::ERROR_CODES) {
            known = known || k == static_cast<uint8_t>(c);
        }
        if (!known) {
            return static_cast<uint8_t>(c);
        }
    }
    return 0u; // unreachable: ERROR_CODES has 6 entries and cannot cover 1..255
}
// A structurally PERFECT ERROR body — one code byte, no detail — carrying that future code. Built
// by hand because l3::encode_error_resp() refuses, by design, to emit a code this build cannot
// name.
Msg future_error_code_from(uint8_t node) {
    const uint8_t p[1] = {unallocated_error_code()};
    return response(node, omgp::OP_ERROR, p, sizeof p);
}
// ERR_BUSY with a detail longer than LIMIT_error_detail_max (4) and well inside
// LIMIT_max_l3_payload (59): an ERR_BUSY answer in substance that decode_error_resp() refuses.
Msg fat_busy_from(uint8_t node) {
    uint8_t p[1u + omgp::LIMIT_error_detail_max + 1u] = {};
    p[0] = omgp::ERR_BUSY;
    for (size_t i = 1; i < sizeof p; ++i) {
        p[i] = static_cast<uint8_t>(i);
    }
    return response(node, omgp::OP_ERROR, p, sizeof p);
}
} // namespace

TEST_CASE("#157 (CLAUDE.md rule 7): an ERROR carrying a code this build does not allocate is a "
          "valid non-busy answer — it resets the budget and ends the back-off") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    poll(b.rig, future_error_code_from(kBp), t++);
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == 0u);
    CHECK_FALSE(bp_busy(b.rig).backoff);

    // And it ends an ACTIVE back-off, reported once, as any other valid non-busy answer does.
    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(bp_busy(b.rig).backoff);
    poll(b.rig, future_error_code_from(kBp), t++);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    CHECK(bp_busy(b.rig).interval_us == 0u);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 1u);
}

TEST_CASE("#157 (trunk §7): a SUSPECT node that answers every poll with a future error code "
          "recovers on the first of them and never reaches OFFLINE") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        poll_times_out(b.rig, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint64_t suspect_at = t - 1u;
    // trunk §7: "recovers as any OFFLINE node does, on its first valid response". A well-formed
    // ERROR with an unallocated code is an answer, so §7's closed failed-transaction list (a
    // timeout, a CRC failure, an exhausted budget) does not cover it either.
    poll(b.rig, future_error_code_from(kBp), t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    for (uint32_t i = 0; i < 20u; ++i) {
        poll(b.rig, future_error_code_from(kBp), t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    const uint64_t offline_at =
        suspect_at + static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u;
    Bk::health(b.rig.engine()).tick(offline_at + 1u);
    CHECK(bp_health(b.rig) != omgp::link::HealthState::OFFLINE);
}

TEST_CASE("#157 CONTROL: the same shape with an ALLOCATED code (ERR_INTERNAL) recovers the SUSPECT "
          "node too — the only difference between the two frames is one payload byte") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        poll_times_out(b.rig, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint8_t known[1] = {omgp::ERR_INTERNAL};
    poll(b.rig, response(kBp, omgp::OP_ERROR, known, sizeof known), t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
}

TEST_CASE("#157 (trunk §7): an ERR_BUSY whose detail exceeds LIMIT_error_detail_max is still an "
          "ERR_BUSY answer — it is counted, backed off, and reaches SUSPECT") {
    BusyRig b;
    const Msg fat = fat_busy_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        poll(b.rig, fat, t++);
    }
    CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    poll(b.rig, fat, t++);
    CHECK(bp_busy(b.rig).backoff);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
    // §7's bound is reached by this answer exactly as it is by a bare ERR_BUSY: the remaining two
    // exhaustions declare SUSPECT, and the dwell then runs to OFFLINE.
    for (uint32_t i = 0; i < 2u * kBudget; ++i) {
        poll(b.rig, fat, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint64_t offline_at =
        (t - 1u) + static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u;
    Bk::health(b.rig.engine()).tick(offline_at);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
}

TEST_CASE("#157 [timing:busy_backoff]: the back-off holds up to, and not at, the instant its "
          "interval ends") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, b.t0 + i);
    }
    const uint64_t until = bp_busy(b.rig).until_us;
    REQUIRE(until == b.t0 + kBudget - 1u + kBaseUs);
    CHECK(Bk::backoff_holds(b.rig.engine(), kBp, until - 1u));
    CHECK_FALSE(Bk::backoff_holds(b.rig.engine(), kBp, until));
}

// =================================================================================================
// Health: one failed transaction per exhaustion; persistent busy reaches OFFLINE
// =================================================================================================

TEST_CASE("#157 (trunk §7, ruling 2026-12-20 #1132): a busy inside the budget is a valid response; "
          "after an exhaustion it is not — SUSPECT on the third exhaustion, OFFLINE "
          "TRUNK_offline_after_suspect_ms later") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    uint64_t t = b.t0;
    // Inside the budget a busy counts as valid: it brings a SUSPECT backplane back.
    for (uint32_t i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        poll_times_out(b.rig, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    poll(b.rig, busy, t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);

    // That was busy 1 of the first budget. Exhaustions 1 and 2: still enrolled.
    for (uint32_t i = 1; i < 2u * kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    // Exhaustion 3 is the third failed transaction.
    for (uint32_t i = 0; i < kBudget; ++i) {
        poll(b.rig, busy, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint64_t suspect_at = t - 1u;

    // Busies after an exhaustion are not valid responses: the SUSPECT dwell runs out.
    poll(b.rig, busy, t++);
    const uint64_t offline_at =
        suspect_at + static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u;
    Bk::health(b.rig.engine()).tick(offline_at - 1u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(offline_at);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
}

TEST_CASE("#157: a MODULE's exhausted budget is one failed transaction of the module's, not of the "
          "backplane that bridged the busy answers") {
    BusyRig b;
    const Msg busy = busy_from(b.module);
    const uint8_t none = 0;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < kBudget; ++i) {
        Bk::transact(b.rig.engine(), Kind::EventDrain, kBp, b.module, omgp::OP_GET_EVENT, &none, 0,
                     busy.bytes, busy.len, t++);
    }
    CHECK(Bk::node(b.rig.engine(), b.module).busy.backoff);
    CHECK(Bk::node(b.rig.engine(), b.module).consecutive_failures == 1u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    for (uint32_t i = 0; i < 2u * kBudget; ++i) {
        Bk::transact(b.rig.engine(), Kind::EventDrain, kBp, b.module, omgp::OP_GET_EVENT, &none, 0,
                     busy.bytes, busy.len, t++);
    }
    CHECK(b.reports(LifecycleKind::NodeSuspect) == 1u);
    CHECK(b.rig.recorder().first(LifecycleKind::NodeSuspect).ev.node_id == b.module);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
}

// =================================================================================================
// The scheduler: back-off defers the node, and nobody else
// =================================================================================================

TEST_CASE("#157: a backplane answering ERR_BUSY to everything is backed off and reported, while "
          "another backplane keeps its poll every superframe") {
    Rig rig;
    const uint8_t bp1 = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    rig.bring_up(bp1);
    rig.bring_up(bp2);
    rig.engine().drain_callbacks(64);
    rig.install(bp1, {L3Step::of(ErrorStep{omgp::ERR_BUSY})});
    const uint32_t from = rig.transcript().last_superframe() + 1u;
    rig.run_superframes(200u);
    const uint32_t to = rig.transcript().last_superframe();
    rig.engine().drain_callbacks(64);

    CHECK(rig.recorder().count(LifecycleKind::NodeBusyBackoff) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeBusyBackoff).ev.node_id == bp1);
    // bp2: one poll (status or slot map) in every superframe of the window.
    size_t bp2_polls = 0, bp1_polls = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.superframe < from || e.superframe > to) {
            continue;
        }
        const bool own_poll = e.opcode == omgp::OP_GET_STATUS || e.opcode == omgp::OP_BP_SLOT_MAP;
        if (own_poll && e.node_id == bp2) {
            ++bp2_polls;
        }
        if (own_poll && e.node_id == bp1) {
            ++bp1_polls;
        }
    }
    CHECK(bp2_polls == static_cast<size_t>(to - from + 1u));
    // bp1 was polled far less often: the back-off held it off.
    CHECK(bp1_polls < bp2_polls / 2u);
}

TEST_CASE("#157 (ruling 2026-12-21): the same opcode with a different PAYLOAD is a different "
          "request; the same payload is the same request") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    const uint8_t p1 = 1, p2 = 2;
    auto ask = [&](const uint8_t* p, uint64_t t) {
        Bk::transact(b.rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS, p, 1u,
                     busy.bytes, busy.len, t);
    };
    for (uint32_t i = 0; i + 1u < kBudget; ++i) {
        ask(&p1, b.t0 + i);
    }
    ask(&p2, b.t0 + 100u);
    CHECK_FALSE(bp_busy(b.rig).backoff);
    ask(&p1, b.t0 + 200u); // p1's budget-th
    CHECK(bp_busy(b.rig).backoff);
}

TEST_CASE("#157: when every request slot is in use, the LOWEST count gives way") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    // kBusyRequestSlots + 1 distinct requests; request i is refused (slots - i) times, so request 0
    // has the highest count and the last slot-holder the lowest.
    const size_t slots = omgp::core::kBusyRequestSlots;
    uint64_t t = b.t0;
    uint8_t payload[omgp::core::kBusyRequestSlots + 1] = {};
    for (size_t i = 0; i <= slots; ++i) {
        payload[i] = static_cast<uint8_t>(i + 1u);
    }
    for (size_t i = 0; i < slots; ++i) {
        for (size_t n = 0; n < slots - i; ++n) {
            Bk::transact(b.rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS,
                         &payload[i], 1u, busy.bytes, busy.len, t++);
        }
    }
    Bk::transact(b.rig.engine(), Kind::StatusPoll, kBp, kBp, omgp::OP_GET_STATUS, &payload[slots],
                 1u, busy.bytes, busy.len, t++);
    uint8_t counts[omgp::core::kBusyRequestSlots] = {};
    size_t i = 0;
    for (const omgp::core::BusyRequestCount& r : bp_busy(b.rig).requests) {
        REQUIRE(r.used);
        counts[i++] = r.count;
    }
    std::sort(counts, counts + slots);
    // The count-1 holder was replaced by the new request's 1; the highest counts all survive.
    for (size_t k = 0; k < slots; ++k) {
        CHECK(counts[k] == (k == 0 ? 1u : static_cast<uint8_t>(k + 1u)));
    }
    size_t highest = 0;
    for (const omgp::core::BusyRequestCount& r : bp_busy(b.rig).requests) {
        if (r.count == slots) {
            ++highest;
        }
    }
    CHECK(highest == 1u); // request 0, the most refused, kept its count
}

// =================================================================================================
// The scheduler, module side: IDENTIFY, READ_DESC retry and event drain are each held off
// =================================================================================================

namespace {
// Requests of `opcode` addressed to `node` in superframes [from, to].
size_t requests_in(Rig& rig, uint8_t opcode, uint8_t node, uint32_t from, uint32_t to) {
    size_t n = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode == opcode && e.node_id == node && e.superframe >= from && e.superframe <= to) {
            ++n;
        }
    }
    return n;
}
// After the back-off has saturated, a window of this many superframes holds at most a handful of
// requests to a node answering busy for ever; without the back-off it would hold one every one or
// two superframes.
constexpr uint32_t kWindow = 600;
constexpr size_t kHeldOff = 20;
} // namespace

TEST_CASE("#157: a module answering IDENTIFY busy for ever is backed off: IDENTIFY is held off") {
    Rig rig;
    const uint8_t module = omgp::ADDR_module_min;
    omgp::l3::StatusBlock st{};
    st.state = omgp::STATE_READY;
    st.uptime_s = 1;
    rig.install(kBp, {L3Step::of(SlotMapStep{1, 0x01u, 0x01u}), L3Step::of(StatusStep{st}),
                      L3Step::of(ErrorStep{omgp::ERR_BUSY})});
    rig.run_superframes(kWindow);
    rig.engine().drain_callbacks(64);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeBusyBackoff) >= 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeBusyBackoff).ev.node_id == module);
    const uint32_t from = rig.transcript().last_superframe();
    rig.run_superframes(kWindow);
    const size_t n = requests_in(rig, omgp::OP_IDENTIFY, module, from, from + kWindow);
    CHECK(n >= 1u); // still retried, never abandoned (AS3)
    CHECK(n <= kHeldOff);
}

TEST_CASE(
    "#157: a module answering READ_DESC busy for ever is backed off: the stalled read's retry "
    "is held off") {
    Rig rig;
    const uint8_t module = omgp::ADDR_module_min;
    const Descriptor d = make_descriptor();
    omgp::l3::StatusBlock st{};
    st.state = omgp::STATE_READY;
    st.uptime_s = 1;
    omgp::l3::IdentifyResp id{};
    id.major = 1;
    id.module_type = omgp::MODULE_TYPE_CODES[0];
    id.desc_len = static_cast<uint16_t>(d.bytes.size());
    id.desc_crc = d.crc;
    rig.install(kBp, {L3Step::of(SlotMapStep{1, 0x01u, 0x01u}), L3Step::of(StatusStep{st}),
                      L3Step::of(IdentifyStep{id}), L3Step::of(ErrorStep{omgp::ERR_BUSY})});
    rig.run_superframes(kWindow);
    rig.engine().drain_callbacks(64);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeBusyBackoff) >= 1u);
    const uint32_t from = rig.transcript().last_superframe();
    rig.run_superframes(kWindow);
    const size_t n = requests_in(rig, omgp::OP_READ_DESC, module, from, from + kWindow);
    CHECK(n >= 1u);
    CHECK(n <= kHeldOff);
}

TEST_CASE(
    "#157: a discovered module whose GET_EVENT is answered busy for ever is backed off: event "
    "drains to it are held off") {
    Rig rig;
    const uint8_t module = rig.bring_up(kBp);
    rig.engine().drain_callbacks(64);
    rig.recorder().clear();
    rig.arm_bridged_error(kBp, omgp::ERR_BUSY); // status reports an event pending, for ever
    rig.run_superframes(kWindow);
    rig.engine().drain_callbacks(64);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeBusyBackoff) >= 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeBusyBackoff).ev.node_id == module);
    const uint32_t from = rig.transcript().last_superframe();
    rig.run_superframes(kWindow);
    const size_t n = requests_in(rig, omgp::OP_GET_EVENT, module, from, from + kWindow);
    CHECK(n <= kHeldOff);
}

// =================================================================================================
// A node that answers nothing but undecodable frames is bounded (#1240)
//
// trunk §7 "Undecodable answers" (amended 2026-12-22, #1240): one such answer is neither a valid
// response nor a failed transaction, but `link_trunk.suspect_after_failures` of them from the same
// node in a row, with no readable answer between them, count as ONE failed transaction — "so a node
// that answers nothing but undecodable frames reaches SUSPECT and then OFFLINE like a silent one".
//
// The divisor and the SUSPECT threshold are the same generated symbol (§7 names it), so SUSPECT
// takes kRun charges of kRun answers each.
// =================================================================================================

namespace {
constexpr uint32_t kRun = omgp::TRUNK_suspect_after_failures;
constexpr uint32_t kAnswersToSuspect = kRun * kRun;
constexpr uint64_t kOfflineAfterUs =
    static_cast<uint64_t>(omgp::TRUNK_offline_after_suspect_ms) * 1000u;

// How many failed transactions the tracker currently holds against kBp, measured through its own
// threshold: each timeout is exactly one more, so the number still needed to declare SUSPECT is
// what was missing. Destructive (it leaves kBp SUSPECT), so it is the last thing a case does.
uint32_t failures_held(Rig& rig, uint64_t& t) {
    uint32_t needed = 0;
    while (bp_health(rig) == omgp::link::HealthState::ENROLLED && needed < kRun) {
        poll_times_out(rig, t++);
        ++needed;
    }
    REQUIRE(bp_health(rig) == omgp::link::HealthState::SUSPECT);
    return kRun - needed;
}

void bridged(Rig& rig, uint8_t module, const Msg& m, uint64_t now_us) {
    const uint8_t none = 0;
    Bk::transact(rig.engine(), Kind::EventDrain, kBp, module, omgp::OP_GET_EVENT, &none, 0, m.bytes,
                 m.len, now_us);
}
Msg internal_error_from(uint8_t node) {
    const uint8_t p[1] = {omgp::ERR_INTERNAL};
    return response(node, omgp::OP_ERROR, p, sizeof p);
}
// The other two shapes no L3 message can be read from (undecodable_from() is the third).
Msg runt_from(uint8_t node) {
    Msg m = status_from(node);
    m.len = 2;
    return m;
}
Msg wrong_length_from(uint8_t node) {
    Msg m = status_from(node);
    m.len -= 1; // the header still announces the byte that is gone
    return m;
}
} // namespace

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): a node answering only undecodable frames is "
          "ENROLLED after its 8th and SUSPECT on its 9th — suspect_after_failures squared") {
    const Msg shapes[] = {undecodable_from(kBp), runt_from(kBp), wrong_length_from(kBp)};
    for (size_t shape = 0; shape < 3u; ++shape) {
        CAPTURE(shape);
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t i = 0; i + 1u < kAnswersToSuspect; ++i) {
            poll(b.rig, shapes[shape], t++);
        }
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
        CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);
        poll(b.rig, shapes[shape], t++);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
        CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 1u);
        // It is not a busy answer: no back-off is entered or reported for it.
        CHECK_FALSE(bp_busy(b.rig).backoff);
        CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 0u);
    }
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): that node then reaches OFFLINE exactly "
          "TRUNK_offline_after_suspect_ms after SUSPECT, and only a readable answer recovers it") {
    BusyRig b;
    const Msg garbage = undecodable_from(kBp);
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
        poll(b.rig, garbage, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    const uint64_t offline_at = (t - 1u) + kOfflineAfterUs;
    // Still answering, still unreadably, through the dwell: completed runs neither rescue it nor
    // hurry it.
    for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
        poll(b.rig, garbage, t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(offline_at - 1u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(offline_at);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
    for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
        poll(b.rig, garbage, offline_at + 1u + i);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
    poll(b.rig, status_from(kBp), offline_at + 100u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): a completed run is exactly ONE failed "
          "transaction, not one per answer, and an incomplete one is none") {
    for (uint32_t answers = 0; answers < kAnswersToSuspect; ++answers) {
        CAPTURE(answers);
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t i = 0; i < answers; ++i) {
            poll(b.rig, undecodable_from(kBp), t++);
        }
        CHECK(failures_held(b.rig, t) == answers / kRun);
    }
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): any readable answer, ERR_BUSY included, restarts "
          "the run from zero") {
    struct Readable {
        const char* what;
        Msg msg;
    };
    const Readable readable[] = {
        {"a status block", status_from(kBp)},
        {"an allocated error code", internal_error_from(kBp)},
        {"an unallocated error code", future_error_code_from(kBp)},
        {"an ERR_BUSY", busy_from(kBp)},
        {"an ERR_BUSY with an over-long detail", fat_busy_from(kBp)},
    };
    for (const Readable& r : readable) {
        CAPTURE(r.what);
        for (uint32_t after = 0; after <= kRun; ++after) {
            CAPTURE(after);
            BusyRig b;
            uint64_t t = b.t0;
            for (uint32_t i = 0; i + 1u < kRun; ++i) {
                poll(b.rig, undecodable_from(kBp), t++);
            }
            poll(b.rig, r.msg, t++);
            for (uint32_t i = 0; i < after; ++i) {
                poll(b.rig, undecodable_from(kBp), t++);
            }
            // Only a WHOLE run after the readable answer is charged; had the earlier answers
            // survived it, after == 1 would already hold a failure.
            CHECK(failures_held(b.rig, t) == after / kRun);
        }
    }
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): a node one short of a run before every readable "
          "answer never leaves ENROLLED, however long it goes on") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t round = 0; round < 200u; ++round) {
        for (uint32_t i = 0; i + 1u < kRun; ++i) {
            poll(b.rig, undecodable_from(kBp), t++);
        }
        poll(b.rig, status_from(kBp), t++);
        REQUIRE(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    }
    CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): undecodable answers, a completed run included, "
          "leave the busy counts, the interval, the back-off and the exhausted flag alone") {
    // Two rigs given the same busies at the same instants; one is also given undecodable answers.
    // Before exhaustion, at it, and with a doubled interval.
    for (const uint32_t busies : {kBudget - 1u, kBudget, kBudget + 2u}) {
        CAPTURE(busies);
        BusyRig plain;
        BusyRig mixed;
        REQUIRE(plain.t0 == mixed.t0);
        uint64_t t = plain.t0;
        for (uint32_t i = 0; i < busies; ++i) {
            poll(plain.rig, busy_from(kBp), t);
            poll(mixed.rig, busy_from(kBp), t++);
            // One short of a run, so the next busy also has a run to reset.
            for (uint32_t k = 0; k + 1u < kRun; ++k) {
                poll(mixed.rig, undecodable_from(kBp), t++);
            }
        }
        for (uint32_t k = 0; k < kRun; ++k) { // and one completed run
            poll(mixed.rig, undecodable_from(kBp), t++);
        }
        const omgp::core::BusyState& p = bp_busy(plain.rig);
        const omgp::core::BusyState& m = bp_busy(mixed.rig);
        CHECK(count_for(m, omgp::OP_GET_STATUS) == count_for(p, omgp::OP_GET_STATUS));
        CHECK(m.backoff == p.backoff);
        CHECK(m.exhausted == p.exhausted);
        CHECK(m.interval_us == p.interval_us);
        CHECK(m.until_us == p.until_us);
        CHECK(mixed.reports(LifecycleKind::NodeBusyBackoff) ==
              plain.reports(LifecycleKind::NodeBusyBackoff));
        CHECK(mixed.reports(LifecycleKind::NodeBusyBackoffCleared) == 0u);
    }
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): a timeout is not a readable answer — it does not "
          "restart the run, and is charged as its own failed transaction only") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kRun; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
    }
    poll_times_out(b.rig, t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    poll(b.rig, undecodable_from(kBp), t++); // completes the run across the timeout
    // One for the timeout, one for the run. Restarted by the timeout, it would hold one.
    CHECK(failures_held(b.rig, t) == 2u);
}

TEST_CASE("#1240 (trunk §8): undecodable answers BRIDGED for a module charge the backplane "
          "nothing") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < 2u * kAnswersToSuspect; ++i) {
        bridged(b.rig, b.module, undecodable_from(b.module), t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    // Nor do they count towards the backplane's OWN run: it still takes a whole one.
    for (uint32_t i = 0; i + 1u < kRun; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
    }
    CHECK(failures_held(b.rig, t) == 0u);
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): a backplane whose own AND bridged answers are all "
          "undecodable still reaches SUSPECT — a bridged one is not a valid response either") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kAnswersToSuspect; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
        bridged(b.rig, b.module, undecodable_from(b.module), t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    poll(b.rig, undecodable_from(kBp), t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
}

TEST_CASE(
    "#1240 (ruling 2026-12-27): readable bridged answers keep a backplane ENROLLED though its "
    "own answers are all undecodable — and without them it goes SUSPECT") {
    // Pins the ruled reading, not a wish. What the application is told instead: `#1534: ...`.
    const bool bridges = GENERATE(true, false); // `false` is the control
    INFO("bridges " << bridges);
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t round = 0; round < 100u; ++round) {
        for (uint32_t i = 0; i < kRun; ++i) {
            poll(b.rig, undecodable_from(kBp), t++);
        }
        if (bridges) {
            bridged(b.rig, b.module, internal_error_from(b.module), t++);
        }
    }
    CHECK(bp_health(b.rig) ==
          (bridges ? omgp::link::HealthState::ENROLLED : omgp::link::HealthState::SUSPECT));
    CHECK(b.reports(LifecycleKind::BackplaneSuspect) == (bridges ? 0u : 1u));
}

TEST_CASE("#1240 (trunk §6): an undecodable answer enrols nobody, however many there are") {
    BusyRig b;
    const uint8_t stranger = static_cast<uint8_t>(kBp + 1u);
    const Msg garbage = undecodable_from(stranger);
    for (uint32_t i = 0; i < 2u * kAnswersToSuspect; ++i) {
        Bk::transact(b.rig.engine(), Kind::StatusPoll, stranger, stranger, omgp::OP_GET_STATUS,
                     nullptr, 0, garbage.bytes, garbage.len, b.t0 + i);
    }
    CHECK(Bk::health(b.rig.engine()).state(stranger) == omgp::link::HealthState::UNENROLLED);
}

TEST_CASE("#1240 (red team round 2, BLOCKING-01): undecodable answers for ids with NO busy record "
          "move no health record and do not reset the run of the address that has one") {
    // The finding: account_busy()'s `s == nullptr` arm returns Untracked, which
    // complete_request()'s `undecodable` test does not cover, so health_.on_result(tx_addr_,
    // /*ok=*/true, ...) is reached and scores an answer no reader can read a SUCCESS — resetting
    // the tracker's consecutive-failure run, the evasion #1228 and #1240 exist to close.
    //
    // The oracle is the DAMAGE, not the call. Asserting state(addr) == UNENROLLED for these ids
    // would be vacuous: HealthTracker::state() returns UNENROLLED for a non-node address through
    // the same is_node_addr() guard that makes the hint a no-op, so the assertion reads the same
    // either way and would be evidence of nothing (CLAUDE.md "state what the output would have
    // been if the claim were false"). So kBp is left one failed transaction short of SUSPECT
    // first, every record the tracker keeps is snapshotted, and the storm must leave both alone —
    // which fails if such a hint lands on any record, kBp's included, and (under ASan) if it
    // lands outside the table.
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kRun; ++i) {
        poll_times_out(b.rig, t++);
    }
    REQUIRE(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    omgp::link::HealthState before[omgp::link::kAddrCount];
    for (size_t a = 0; a < omgp::link::kAddrCount; ++a) {
        before[a] = Bk::health(b.rig.engine()).state(static_cast<uint8_t>(a));
    }

    for (unsigned id = 0; id <= 0xFFu; ++id) {
        const uint8_t addr = static_cast<uint8_t>(id);
        const bool backplane = addr >= omgp::ADDR_backplane_min && addr <= omgp::ADDR_backplane_max;
        const bool module_in_use = addr >= omgp::ADDR_module_min && addr <= omgp::ADDR_module_max &&
                                   Bk::node(b.rig.engine(), addr).in_use;
        if (backplane || module_in_use) {
            continue; // busy_state() has a record for it: not the arm under test
        }
        CAPTURE(id);
        const Msg garbage = undecodable_from(addr);
        // Own-behalf (tx_addr_ == tx_node_ == addr), the leg the finding is about, and enough
        // answers to complete several runs if they were being counted for it.
        for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
            Bk::transact(b.rig.engine(), Kind::StatusPoll, addr, addr, omgp::OP_GET_STATUS, nullptr,
                         0, garbage.bytes, garbage.len, t++);
        }
    }

    for (size_t a = 0; a < omgp::link::kAddrCount; ++a) {
        CAPTURE(a);
        CHECK(Bk::health(b.rig.engine()).state(static_cast<uint8_t>(a)) == before[a]);
    }
    // kBp's own run survived the storm intact: kRun - 1 failed transactions still held, so one
    // more timeout declares. A success credited to it would have reset the run to 0.
    CHECK(failures_held(b.rig, t) == kRun - 1u);
}

TEST_CASE("#1240 CONTROL: the same OP_ERROR in the same position with a one-byte allocated code "
          "(ERR_INTERNAL) leaves the node ENROLLED — the body is what makes it readable") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < 2u * kAnswersToSuspect; ++i) {
        poll(b.rig, internal_error_from(kBp), t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(failures_held(b.rig, t) == 0u);
}

TEST_CASE("#1240 (trunk §7, amended 2026-12-22): through the real scheduler and link::Master, a "
          "backplane that turns unreadable goes SUSPECT then OFFLINE and its neighbour does not") {
    // Two rigs: bp1's module already Discovered (its polls are the only traffic to bp1), and one
    // still being asked to IDENTIFY, so unreadable BRIDGED answers fall between the unreadable
    // polls. §7's bound may not depend on which.
    for (const bool identifying : {false, true}) {
        CAPTURE(identifying);
        Rig rig;
        const uint8_t bp1 = omgp::ADDR_backplane_min;
        const uint8_t bp2 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
        rig.bring_up(bp2);
        if (identifying) {
            omgp::l3::StatusBlock st{};
            st.state = omgp::STATE_READY;
            // IDENTIFY has no step of its own, so it is answered ERR_UNKNOWN_OPCODE and retried.
            rig.install(bp1,
                        {L3Step::of(SlotMapStep{1, 0x01u, 0x01u}), L3Step::of(StatusStep{st})});
            const uint8_t module = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
            rig.run_until(
                [&] { return rig.transcript().count_for(omgp::OP_IDENTIFY, module) >= 2u; }, 200u);
        } else {
            rig.bring_up(bp1);
        }
        rig.engine().drain_callbacks(64);
        rig.recorder().clear();
        REQUIRE(Bk::health(rig.engine()).state(bp1) == omgp::link::HealthState::ENROLLED);

        rig.wire().garble(bp1);
        rig.run_until(
            [&] {
                return rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp1) == 1u ||
                       rig.wire().own_garbled() > 2u * kAnswersToSuspect;
            },
            200u);
        CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp1) == 1u);
        CHECK(rig.wire().own_garbled() == kAnswersToSuspect);
        CHECK((rig.wire().bridged_garbled() > 0u) == identifying); // each rig is what it claims
        CHECK(rig.recorder().count_for(LifecycleKind::BackplaneOffline, bp1) == 0u);

        rig.run_for(kOfflineAfterUs + 2u * omgp::TRUNK_T_poll_us);
        CHECK(rig.recorder().count_for(LifecycleKind::BackplaneOffline, bp1) == 1u);
        CHECK(Bk::health(rig.engine()).state(bp1) == omgp::link::HealthState::OFFLINE);
        CHECK(Bk::health(rig.engine()).state(bp2) == omgp::link::HealthState::ENROLLED);
        CHECK(rig.recorder().count_for(LifecycleKind::BackplaneSuspect, bp2) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::BusFault) == 0u);
    }
}

// =================================================================================================
// A message that decodes but is not an ANSWER (#1367)
//
// protocol-l3 §3.1 "Response and error flags" (amended 2026-12-22, ruling item 11): "a message with
// bit1 set and bit0 clear is not a response and is not read as an answer", and "a response that
// carries the request's own opcode with bit1 set is malformed". Neither is a "valid response", on
// which trunk §7 keys every recovery, so neither resets the busy budget nor scores the node a
// success. Until #1367 any decodable message did both.
//
// What the host learns from one is what it learns from bytes it cannot read: nothing. So it is
// counted in the same bound — trunk §7 "Undecodable answers" (amended 2026-12-22, #1240):
// TRUNK_suspect_after_failures of them in a row are ONE failed transaction, and any valid answer
// restarts the run. ONE run for both classes, so alternating the two shapes is bounded too (red
// team BLOCKING-02/03 on PR #1538; before that nothing at all bounded a node sending only these,
// and an ERR_BUSY with bit0 clear lost the bound it had before #1367).
//
// Every shape below is paired with its CONTROL: the identical bytes with the flags a conforming
// answer carries, which must keep the outcome they always had. Without it a case here would be
// evidence about the frame's shape and not about its flags.
// =================================================================================================

namespace {
constexpr uint8_t kRsp = omgp::FLAG_response;
constexpr uint8_t kErr = omgp::FLAG_error;
constexpr uint8_t kBoth = static_cast<uint8_t>(kRsp | kErr);

// `m` with its L3 flags byte replaced. Written over the encoded bytes (protocol-l3 §3: opcode,
// node_id, seq, flags, payload_len) because encode_header() refuses to emit a reserved bit.
Msg with_flags(Msg m, uint8_t flags) {
    m.bytes[3] = flags;
    omgp::l3::Header h{};
    omgp::l3::Bytes body{};
    REQUIRE(omgp::l3::decode_message(m.bytes, m.len, h, body) == omgp::l3::Status::Ok);
    REQUIRE(h.flags == flags); // the premise of every case below: it DECODES
    return m;
}

struct NonAnswer {
    const char* what;
    Msg msg;     // not an answer
    Msg control; // conforming: the same bytes with other flags, or the status block asked for
};
// To a GET_STATUS from `node`.
std::vector<NonAnswer> non_answers(uint8_t node) {
    const Msg error = internal_error_from(node);
    const Msg status = status_from(node);
    const Msg unknown = response(node, 0xFEu, nullptr, 0);
    const Msg identify = response(node, omgp::OP_IDENTIFY, nullptr, 0);
    return {
        {"an ERROR with bit1 only", with_flags(error, kErr), with_flags(error, kBoth)},
        {"an ERROR with neither bit", with_flags(error, 0u), error},
        {"an ERROR with every bit but bit0", with_flags(error, 0xFEu), with_flags(error, 0xFFu)},
        {"a status block with bit1 only", with_flags(status, kErr), status},
        {"a status block with neither bit", with_flags(status, 0u), status},
        {"a status block with every bit but bit0", with_flags(status, 0xFEu),
         with_flags(status, 0xFDu)},
        {"an unknown opcode with bit1 only", with_flags(unknown, kErr), status},
        {"MALFORMED: the request's own opcode with bit0 and bit1", with_flags(status, kBoth),
         status},
        {"MALFORMED: that with every reserved bit too", with_flags(status, 0xFFu),
         with_flags(status, 0xFDu)},
        // #1540: neither ERROR nor the request's own opcode, malformed in the same way.
        {"MALFORMED: another opcode with bit0 and bit1", with_flags(unknown, kBoth), status},
        {"MALFORMED: another opcode with bit0, bit1 and every reserved bit",
         with_flags(unknown, 0xFFu), status},
        {"MALFORMED: another opcode, an allocated one, with bit0 and bit1",
         with_flags(identify, kBoth), status},
        // #1566: the same opcodes with conforming flags. The host did not ask for them.
        {"another opcode with bit0", unknown, status},
        {"another opcode with bit0 and every reserved bit", with_flags(unknown, 0xFDu), status},
        {"another opcode, an allocated one, with bit0", identify, status},
    };
}

bool same_busy_state(const omgp::core::BusyState& a, const omgp::core::BusyState& b) {
    for (size_t i = 0; i < omgp::core::kBusyRequestSlots; ++i) {
        const omgp::core::BusyRequestCount& x = a.requests[i];
        const omgp::core::BusyRequestCount& y = b.requests[i];
        if (x.used != y.used || x.opcode != y.opcode || x.payload_len != y.payload_len ||
            x.payload_crc != y.payload_crc || x.count != y.count) {
            return false;
        }
    }
    return a.backoff == b.backoff && a.exhausted == b.exhausted && a.interval_us == b.interval_us &&
           a.until_us == b.until_us && a.undecodable_run == b.undecodable_run;
}
} // namespace

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a message that is not an answer resets no "
          "busy count, ends no back-off, clears no exhaustion and reports no "
          "NodeBusyBackoffCleared") {
    for (const NonAnswer& n : non_answers(kBp)) {
        CAPTURE(n.what);
        for (const uint32_t busies : {kBudget - 1u, kBudget, kBudget + 2u}) {
            CAPTURE(busies);
            BusyRig b;
            uint64_t t = b.t0;
            for (uint32_t i = 0; i < busies; ++i) {
                poll(b.rig, busy_from(kBp), t++);
            }
            const omgp::core::BusyState before = bp_busy(b.rig);
            REQUIRE(before.backoff == (busies >= kBudget));
            // Everything the budget is made of is untouched; the ONE field that moves is §7's run
            // of answers the host cannot read as answers, which this message joins (#1538).
            omgp::core::BusyState after = before;
            after.undecodable_run = static_cast<uint8_t>(before.undecodable_run + 1u);
            poll(b.rig, n.msg, t++);
            CHECK(same_busy_state(bp_busy(b.rig), after));
            CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 0u);

            poll(b.rig, n.control, t++);
            CHECK(same_busy_state(bp_busy(b.rig), omgp::core::BusyState{}));
            CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) ==
                  (busies >= kBudget ? 1u : 0u));
        }
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): an ERR_BUSY without the response flag is not "
          "a busy answer — it is not counted and does not lengthen the back-off") {
    for (const uint8_t flags : {uint8_t{0u}, kErr, uint8_t{0xFEu}}) {
        CAPTURE(static_cast<unsigned>(flags));
        BusyRig b;
        const Msg busy = busy_from(kBp);
        uint64_t t = b.t0;
        for (uint32_t i = 0; i + 1u < kBudget; ++i) {
            poll(b.rig, busy, t++);
        }
        poll(b.rig, with_flags(busy, flags), t++);
        CHECK(count_for(bp_busy(b.rig), omgp::OP_GET_STATUS) == kBudget - 1u);
        CHECK_FALSE(bp_busy(b.rig).backoff);
        // CONTROL: with both bits, the encoding tests/vectors/msg_error_resp_busy.json pins, it is
        // the budget-th.
        poll(b.rig, with_flags(busy, kBoth), t++);
        CHECK(bp_busy(b.rig).backoff);
        CHECK(bp_busy(b.rig).interval_us == kBaseUs);
        poll(b.rig, with_flags(busy, flags), t++);
        CHECK(bp_busy(b.rig).interval_us == kBaseUs);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): budget-1 busies and one ERROR without the "
          "response flag, repeated, still reach SUSPECT at the third exhaustion and OFFLINE after "
          "the dwell") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    const Msg not_a_response = with_flags(internal_error_from(kBp), kErr);
    uint64_t t = b.t0;
    uint32_t busies = 0;
    uint64_t suspect_at = 0;
    while (suspect_at == 0u && busies < 10u * kBudget) {
        for (uint32_t i = 0; i + 1u < kBudget && suspect_at == 0u; ++i) {
            poll(b.rig, busy, t++);
            ++busies;
            if (bp_health(b.rig) == omgp::link::HealthState::SUSPECT) {
                suspect_at = t - 1u;
            }
        }
        if (suspect_at == 0u) {
            poll(b.rig, not_a_response, t++);
        }
    }
    REQUIRE(suspect_at != 0u);
    CHECK(busies == omgp::TRUNK_suspect_after_failures * kBudget); // the THIRD exhaustion
    CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 1u);
    CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 0u);
    poll(b.rig, not_a_response, t++);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(suspect_at + kOfflineAfterUs - 1u);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    Bk::health(b.rig.engine()).tick(suspect_at + kOfflineAfterUs);
    CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a message that is not an answer is no valid "
          "response — it recovers neither a SUSPECT nor an OFFLINE node and enrols nobody") {
    const uint8_t stranger = static_cast<uint8_t>(kBp + 1u);
    const std::vector<NonAnswer> from_bp = non_answers(kBp);
    const std::vector<NonAnswer> from_stranger = non_answers(stranger);
    for (size_t i = 0; i < from_bp.size(); ++i) {
        const NonAnswer& n = from_bp[i];
        CAPTURE(n.what);
        for (const bool offline : {false, true}) {
            CAPTURE(offline);
            BusyRig b;
            uint64_t t = b.t0;
            for (uint32_t k = 0; k < kRun; ++k) {
                poll_times_out(b.rig, t++);
            }
            if (offline) {
                t += kOfflineAfterUs;
                Bk::health(b.rig.engine()).tick(t);
            }
            const omgp::link::HealthState down = bp_health(b.rig);
            REQUIRE(down == (offline ? omgp::link::HealthState::OFFLINE
                                     : omgp::link::HealthState::SUSPECT));
            poll(b.rig, n.msg, t++);
            CHECK(bp_health(b.rig) == down);
            poll(b.rig, n.control, t++);
            CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
        }
        BusyRig b;
        auto ask_stranger = [&](const Msg& m, uint64_t at) {
            Bk::transact(b.rig.engine(), Kind::StatusPoll, stranger, stranger, omgp::OP_GET_STATUS,
                         nullptr, 0, m.bytes, m.len, at);
        };
        ask_stranger(from_stranger[i].msg, b.t0);
        CHECK(Bk::health(b.rig.engine()).state(stranger) == omgp::link::HealthState::UNENROLLED);
        ask_stranger(from_stranger[i].control, b.t0 + 1u);
        CHECK(Bk::health(b.rig.engine()).state(stranger) == omgp::link::HealthState::ENROLLED);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): one such message is no failed transaction of "
          "its own and wipes none, and a RUN of them is exactly one, not one per message") {
    for (const NonAnswer& n : non_answers(kBp)) {
        CAPTURE(n.what);
        // An INCOMPLETE run charges nothing and wipes nothing the tracker already held.
        for (uint32_t held = 0; held < kRun; ++held) {
            CAPTURE(held);
            for (uint32_t messages = 0; messages + 1u < kRun; ++messages) {
                CAPTURE(messages);
                BusyRig b;
                uint64_t t = b.t0;
                for (uint32_t i = 0; i < held; ++i) {
                    poll_times_out(b.rig, t++);
                }
                for (uint32_t i = 0; i < messages; ++i) {
                    poll(b.rig, n.msg, t++);
                }
                CHECK(failures_held(b.rig, t) == held);
            }
        }
        // trunk §7 (#1240), the class this one joins (#1538): one charge per completed run, so a
        // node answering nothing else fails once per run and not once per answer.
        for (uint32_t messages = 0; messages < kAnswersToSuspect; ++messages) {
            CAPTURE(messages);
            BusyRig b;
            uint64_t t = b.t0;
            for (uint32_t i = 0; i < messages; ++i) {
                poll(b.rig, n.msg, t++);
            }
            CHECK(failures_held(b.rig, t) == messages / kRun);
        }
        BusyRig b; // CONTROL: the conforming twin does wipe them
        uint64_t t = b.t0;
        poll_times_out(b.rig, t++);
        poll(b.rig, n.control, t++);
        CHECK(failures_held(b.rig, t) == 0u);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): one BRIDGED for a module credits the "
          "backplane with nothing and leaves the module's own busy budget alone") {
    const uint8_t none = 0;
    const uint8_t module = omgp::ADDR_module_min; // checked against each rig below
    // The request is a GET_EVENT, so that opcode is the malformed shape's.
    omgp::l3::GetEventResp empty{};
    empty.event_type = omgp::EVT_NONE;
    uint8_t p[omgp::LIMIT_max_l3_payload];
    size_t p_len = 0;
    REQUIRE(omgp::l3::encode_get_event_resp(empty, p, sizeof p, p_len) == omgp::l3::Status::Ok);
    const Msg event = response(module, omgp::OP_GET_EVENT, p, p_len);
    const Msg error = internal_error_from(module);
    const Msg identify = response(module, omgp::OP_IDENTIFY, nullptr, 0);
    const NonAnswer shapes[] = {
        {"an ERROR with bit1 only", with_flags(error, kErr), error},
        {"an event with neither bit", with_flags(event, 0u), event},
        {"MALFORMED: an event with bit0 and bit1", with_flags(event, kBoth), event},
        {"MALFORMED: another opcode with bit0 and bit1 (#1540)", with_flags(identify, kBoth),
         event},
        {"another opcode with bit0 (#1566)", identify, event},
    };
    for (const NonAnswer& n : shapes) {
        CAPTURE(n.what);
        for (const bool conforming : {false, true}) { // `true` is the control
            CAPTURE(conforming);
            BusyRig b;
            REQUIRE(b.module == module);
            const Msg busy = busy_from(module);
            uint64_t t = b.t0;
            for (uint32_t i = 0; i < kBudget; ++i) {
                Bk::transact(b.rig.engine(), Kind::EventDrain, kBp, module, omgp::OP_GET_EVENT,
                             &none, 0, busy.bytes, busy.len, t++);
            }
            REQUIRE(Bk::node(b.rig.engine(), module).busy.backoff);
            poll_times_out(b.rig, t++);
            bridged(b.rig, module, conforming ? n.control : n.msg, t++);
            CHECK(Bk::node(b.rig.engine(), module).busy.backoff == !conforming);
            CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == (conforming ? 1u : 0u));
            CHECK(failures_held(b.rig, t) == (conforming ? 0u : 1u));
        }
    }
}

TEST_CASE(
    "#1367 (trunk §7/§8): whole RUNS of them BRIDGED for a module neither charge the backplane "
    "nor credit it") {
    const uint8_t module = omgp::ADDR_module_min; // checked against each rig below
    std::vector<Msg> shapes;
    for (const NonAnswer& n : non_answers(module)) {
        shapes.push_back(n.msg); // a malformed GET_STATUS is another opcode's here (#1540)
    }
    REQUIRE(shapes.size() == 15u);
    // bridged() asks GET_EVENT: the malformed shape under the request's own opcode.
    shapes.push_back(with_flags(response(module, omgp::OP_GET_EVENT, nullptr, 0), kBoth));
    for (size_t shape = 0; shape < shapes.size(); ++shape) {
        CAPTURE(shape);
        const Msg& msg = shapes[shape];
        BusyRig b;
        REQUIRE(b.module == module);
        uint64_t t = b.t0;
        for (uint32_t i = 0; i < 2u * kAnswersToSuspect; ++i) {
            bridged(b.rig, b.module, msg, t++);
        }
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED); // not charged
        // Not credited: the one failure the backplane then earns survives a completed run.
        poll_times_out(b.rig, t++);
        for (uint32_t i = 0; i < kRun; ++i) {
            bridged(b.rig, b.module, msg, t++);
        }
        REQUIRE(Bk::node(b.rig.engine(), b.module).busy.undecodable_run == 0u); // it completed
        CHECK(failures_held(b.rig, t) == 1u);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): its verdict is its own, not trunk §7's "
          "undecodable one and not a valid answer's, and it advances §7's run to the charge") {
    for (const NonAnswer& n : non_answers(kBp)) {
        CAPTURE(n.what);
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t i = 0; i < kRun; ++i) {
            const std::string v =
                Bk::verdict(b.rig.engine(), kBp, omgp::OP_GET_STATUS, n.msg.bytes, n.msg.len, t++);
            // Its OWN verdict: the two classes stay apart in what the host read (one message, no
            // answer) even though they share §7's counter.
            CHECK(v != "Undecodable");
            CHECK(v != "UndecodableRun");
            CHECK(v != "NotBusy");
            CHECK(v == (i + 1u < kRun ? "NotAnAnswer" : "NotAnAnswerRun"));
            CHECK(bp_busy(b.rig).undecodable_run == (i + 1u < kRun ? i + 1u : 0u));
        }
        // §7: "with no readable answer between them". This is no answer, so it does not end a run —
        // it COMPLETES one, so the two shapes cannot be alternated to escape the bound (red team
        // BLOCKING-03 on PR #1538).
        for (uint32_t i = 0; i + 1u < kRun; ++i) {
            poll(b.rig, undecodable_from(kBp), t++);
        }
        REQUIRE(bp_busy(b.rig).undecodable_run == kRun - 1u);
        poll(b.rig, n.msg, t++);
        CHECK(bp_busy(b.rig).undecodable_run == 0u); // the run completed on it
        // A valid answer, by contrast, restarts it from zero without charging anything.
        for (uint32_t i = 0; i + 1u < kRun; ++i) {
            poll(b.rig, n.msg, t++);
        }
        REQUIRE(bp_busy(b.rig).undecodable_run == kRun - 1u);
        poll(b.rig, n.control, t++);
        CHECK(bp_busy(b.rig).undecodable_run == 0u);
        CHECK(std::string(Bk::verdict(b.rig.engine(), kBp, omgp::OP_GET_STATUS, n.control.bytes,
                                      n.control.len, t++)) == "NotBusy");
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11; red team BLOCKING-01/02 on PR #1538): a node "
          "answering nothing but messages that are not answers reaches SUSPECT on its 9th and "
          "OFFLINE after the dwell, an ERR_BUSY with bit0 clear included") {
    std::vector<NonAnswer> shapes = non_answers(kBp);
    // The one shape that was bounded BEFORE #1367 — it was counted against the busy budget — and
    // so the one whose bound this change must not lose.
    shapes.push_back({"an ERR_BUSY with bit1 only", with_flags(busy_from(kBp), kErr),
                      with_flags(busy_from(kBp), kBoth)});
    for (const NonAnswer& n : shapes) {
        CAPTURE(n.what);
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t i = 0; i + 1u < kAnswersToSuspect; ++i) {
            poll(b.rig, n.msg, t++);
        }
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
        CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);
        poll(b.rig, n.msg, t++);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
        CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 1u);
        // Not a busy answer, whatever its body says: no back-off is entered or reported for it.
        CHECK_FALSE(bp_busy(b.rig).backoff);
        CHECK(b.reports(LifecycleKind::NodeBusyBackoff) == 0u);
        // trunk §7 "Node dead": none of these is a valid response, so the dwell runs out.
        const uint64_t offline_at = (t - 1u) + kOfflineAfterUs;
        for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
            poll(b.rig, n.msg, t++);
        }
        Bk::health(b.rig.engine()).tick(offline_at - 1u);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
        Bk::health(b.rig.engine()).tick(offline_at);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::OFFLINE);
        // CONTROL: its conforming twin recovers it at once.
        poll(b.rig, n.control, offline_at + 100u);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1; trunk §7, #1240; red team BLOCKING-03 on PR #1538): "
          "alternating an undecodable answer with one that is not an answer is bounded — one run "
          "counts both") {
    const Msg not_an_answer = with_flags(internal_error_from(kBp), kErr);
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
        poll(b.rig, (i % 2u) == 0u ? undecodable_from(kBp) : not_an_answer, t++);
    }
    CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
}

TEST_CASE("#1367 CONTROL (trunk §7, #1240): an OP_ERROR with no body stays UNDECODABLE whatever "
          "its flags say — the flag rule takes nothing out of that class") {
    // Otherwise clearing one bit would take a node that answers nothing but unreadable frames back
    // out of §7's bound.
    for (const uint8_t flags : {uint8_t{0u}, kErr, kRsp, kBoth}) {
        CAPTURE(static_cast<unsigned>(flags));
        BusyRig b;
        const Msg m = with_flags(undecodable_from(kBp), flags);
        uint64_t t = b.t0;
        for (uint32_t i = 0; i + 1u < kAnswersToSuspect; ++i) {
            poll(b.rig, m, t++);
        }
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
        poll(b.rig, m, t++);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
    }
}

TEST_CASE("#1367 CONTROL (protocol-l3 §3.1/§3): every CONFORMING answer still resets the budget, "
          "ends the back-off and recovers a SUSPECT node, reserved flag bits or none") {
    const Msg error = internal_error_from(kBp);
    const Msg future = future_error_code_from(kBp);
    const uint8_t long_detail[1u + omgp::LIMIT_error_detail_max + 1u] = {omgp::ERR_INTERNAL};
    const Msg fat = response(kBp, omgp::OP_ERROR, long_detail, sizeof long_detail);
    struct Row {
        const char* what;
        Kind kind;
        uint8_t request;
        Msg msg;
    };
    const Row rows[] = {
        {"an empty acceptance payload with bit0", Kind::SelectChannel, omgp::OP_SELECT_CHANNEL,
         response(kBp, omgp::OP_SELECT_CHANNEL, nullptr, 0)},
        {"an ERROR with bit0 only", Kind::StatusPoll, omgp::OP_GET_STATUS, error},
        {"an ERROR with bit0 and bit1", Kind::StatusPoll, omgp::OP_GET_STATUS,
         with_flags(error, kBoth)},
        {"an ERROR with an unallocated code", Kind::StatusPoll, omgp::OP_GET_STATUS,
         with_flags(future, kBoth)},
        {"an ERROR with an over-long detail", Kind::StatusPoll, omgp::OP_GET_STATUS,
         with_flags(fat, kBoth)},
        {"a status block with bit0 and every reserved bit", Kind::StatusPoll, omgp::OP_GET_STATUS,
         with_flags(status_from(kBp), 0xFDu)},
    };
    for (const Row& r : rows) {
        CAPTURE(r.what);
        BusyRig b;
        auto ask = [&](uint64_t at) {
            Bk::transact(b.rig.engine(), r.kind, kBp, kBp, r.request, nullptr, 0, r.msg.bytes,
                         r.msg.len, at);
        };
        uint64_t t = b.t0;
        for (uint32_t i = 0; i < kBudget; ++i) {
            poll(b.rig, busy_from(kBp), t++);
        }
        REQUIRE(bp_busy(b.rig).backoff);
        ask(t++);
        CHECK(same_busy_state(bp_busy(b.rig), omgp::core::BusyState{}));
        CHECK(b.reports(LifecycleKind::NodeBusyBackoffCleared) == 1u);
        for (uint32_t i = 0; i < kRun; ++i) {
            poll_times_out(b.rig, t++);
        }
        REQUIRE(bp_health(b.rig) == omgp::link::HealthState::SUSPECT);
        ask(t++);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): through the real scheduler and link::Master, "
          "a backplane slipping an ERROR without the response flag between its busies is backed "
          "off once and stays backed off") {
    Rig rig;
    const uint8_t bp1 = omgp::ADDR_backplane_min;
    const uint8_t bp2 = static_cast<uint8_t>(omgp::ADDR_backplane_min + 1u);
    rig.bring_up(bp1);
    rig.bring_up(bp2);
    rig.engine().drain_callbacks(64);
    rig.recorder().clear();

    rig.wire().busy_with_non_responses(bp1, kBudget);
    rig.run_superframes(400u);
    rig.engine().drain_callbacks(64);

    CHECK(rig.wire().non_responses() >= 2u); // the rig is what it claims
    CHECK(rig.recorder().count_for(LifecycleKind::NodeBusyBackoff, bp1) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeBusyBackoffCleared) == 0u);
    CHECK(Bk::backplane(rig.engine(), bp1).busy.backoff);
    CHECK(Bk::health(rig.engine()).state(bp2) == omgp::link::HealthState::ENROLLED);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeBusyBackoff, bp2) == 0u);
}

// =================================================================================================
// #1534 (maintainer ruling 2026-12-29): a backplane that counts as working, but whose own answers
// cannot be used or which answers for its modules under the wrong id, is reported after
// TRUNK_suspect_after_failures such answers in a row, and once more when usable ones come again.
// =================================================================================================

namespace {
constexpr LifecycleKind kFault = LifecycleKind::BackplaneAnswerFault;
constexpr LifecycleKind kFaultOver = LifecycleKind::BackplaneAnswerFaultCleared;
// An id trunk §5's receiver rule discards: no module of kBp's has it in these rigs.
constexpr uint8_t kForeign = omgp::ADDR_module_max;

// A slot map of two slots, bit n of `occupied` for slot n.
Msg slot_map_from(uint8_t node, uint8_t occupied) {
    const uint8_t changed = 0;
    omgp::l3::BpSlotMapResp r{2, {&occupied, 1}, {&changed, 1}};
    uint8_t p[omgp::LIMIT_max_l3_payload];
    size_t n = 0;
    REQUIRE(omgp::l3::encode_bp_slot_map_resp(r, p, sizeof p, n) == omgp::l3::Status::Ok);
    return response(node, omgp::OP_BP_SLOT_MAP, p, n);
}
// A well-formed message under the right opcode whose payload is one byte short.
Msg cut_short(uint8_t opcode, const Msg& whole) {
    return response(kBp, opcode, whole.bytes + omgp::l3::HEADER_LEN,
                    whole.len - omgp::l3::HEADER_LEN - 1u);
}
Msg without_response_flag(Msg m) {
    omgp::l3::Header h{};
    REQUIRE(omgp::l3::decode_header(m.bytes, m.len, h) == omgp::l3::Status::Ok);
    h.flags = 0;
    size_t n = 0;
    REQUIRE(omgp::l3::encode_header(h, m.bytes, sizeof m.bytes, n) == omgp::l3::Status::Ok);
    return m;
}
// Puts a second module behind kBp and answers its id.
uint8_t second_module(BusyRig& b, uint64_t now_us) {
    slot_map(b.rig, slot_map_from(kBp, 0x03u), now_us);
    const uint8_t id = Bk::backplane(b.rig.engine(), kBp).node_id_by_slot[1];
    REQUIRE(id != 0u);
    REQUIRE(id != b.module);
    return id;
}
} // namespace

TEST_CASE("#1534: a backplane whose own status answers cannot be used, while it passes readable "
          "ones on, is reported at the third in a row and again when it is over, once each") {
    const Msg shapes[] = {undecodable_from(kBp), without_response_flag(status_from(kBp)),
                          cut_short(omgp::OP_GET_STATUS, status_from(kBp)), status_from(kForeign)};
    for (size_t shape = 0; shape < sizeof shapes / sizeof shapes[0]; ++shape) {
        CAPTURE(shape);
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t i = 1; i <= 4u * kRun; ++i) {
            CAPTURE(i);
            poll(b.rig, shapes[shape], t++);
            bridged(b.rig, b.module, internal_error_from(b.module), t++);
            CHECK(b.reports(kFault) == (i < kRun ? 0u : 1u));
        }
        CHECK(b.rig.recorder().first(kFault).ev.node_id == kBp);
        CHECK(bp_health(b.rig) == omgp::link::HealthState::ENROLLED); // its state is left alone
        CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);

        CHECK(b.reports(kFaultOver) == 0u);
        poll(b.rig, status_from(kBp), t++);
        CHECK(b.reports(kFaultOver) == 1u);
        CHECK(b.rig.recorder().first(kFaultOver).ev.node_id == kBp);
        poll(b.rig, status_from(kBp), t++);
        CHECK(b.reports(kFaultOver) == 1u);

        // A new episode takes a whole run again, and is reported again.
        for (uint32_t i = 1; i <= kRun; ++i) {
            CHECK(b.reports(kFault) == 1u);
            poll(b.rig, shapes[shape], t++);
        }
        CHECK(b.reports(kFault) == 2u);
    }
}

TEST_CASE("#1534: a usable answer between them, a refusal included, starts the count again; a "
          "timeout does not") {
    const Msg usable[] = {status_from(kBp), busy_from(kBp), internal_error_from(kBp)};
    for (const Msg& m : usable) {
        BusyRig b;
        uint64_t t = b.t0;
        for (uint32_t round = 0; round < 4u; ++round) {
            for (uint32_t i = 0; i + 1u < kRun; ++i) {
                poll(b.rig, undecodable_from(kBp), t++);
            }
            poll(b.rig, m, t++);
        }
        CHECK(b.reports(kFault) == 0u);
    }
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i + 1u < kRun; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
    }
    poll_times_out(b.rig, t++); // no answer: neither counted ...
    CHECK(b.reports(kFault) == 0u);
    poll(b.rig, undecodable_from(kBp), t++); // ... nor a new start
    CHECK(b.reports(kFault) == 1u);
    poll_times_out(b.rig, t++);
    CHECK(b.reports(kFaultOver) == 0u);
}

TEST_CASE("#1534: slot-map answers that cannot be used are reported though every status answer "
          "between them is good, and only a good slot map ends it") {
    const Msg map = slot_map_from(kBp, 0x01u);
    BusyRig probe; // for the id of the module: the same in every rig
    const Msg shapes[] = {undecodable_from(kBp), cut_short(omgp::OP_BP_SLOT_MAP, map),
                          slot_map_from(probe.module, 0x01u), slot_map_from(kForeign, 0x01u)};
    for (size_t shape = 0; shape < sizeof shapes / sizeof shapes[0]; ++shape) {
        CAPTURE(shape);
        BusyRig b;
        REQUIRE(b.module == probe.module);
        uint64_t t = b.t0;
        for (uint32_t i = 1; i <= 2u * kRun; ++i) {
            CAPTURE(i);
            slot_map(b.rig, shapes[shape], t++);
            CHECK(b.reports(kFault) == (i < kRun ? 0u : 1u));
            poll(b.rig, status_from(kBp), t++);
            CHECK(b.reports(kFaultOver) == 0u);
        }
        slot_map(b.rig, map, t++);
        CHECK(b.reports(kFaultOver) == 1u);
        CHECK(b.reports(kFault) == 1u);
    }
}

TEST_CASE("#1534: unusable status and slot-map answers count together, and it is over when both "
          "are good") {
    const bool status_first = GENERATE(true, false);
    CAPTURE(status_first);
    BusyRig b;
    uint64_t t = b.t0;
    const Msg bad = undecodable_from(kBp);
    for (uint32_t i = 1; i <= kRun; ++i) {
        CHECK(b.reports(kFault) == 0u);
        if ((i % 2u == 0u) == status_first) {
            slot_map(b.rig, bad, t++);
        } else {
            poll(b.rig, bad, t++);
        }
    }
    CHECK(b.reports(kFault) == 1u);
    const Msg map = slot_map_from(kBp, 0x01u);
    if (status_first) {
        poll(b.rig, status_from(kBp), t++);
    } else {
        slot_map(b.rig, map, t++);
    }
    CHECK(b.reports(kFaultOver) == 0u);
    if (status_first) {
        slot_map(b.rig, map, t++);
    } else {
        poll(b.rig, status_from(kBp), t++);
    }
    CHECK(b.reports(kFaultOver) == 1u);
}

TEST_CASE("#1534: a status answer under a module's id, which the host does read, neither starts a "
          "warning nor ends one") {
    BusyRig b;
    uint64_t t = b.t0;
    for (uint32_t i = 0; i < 2u * kRun; ++i) {
        poll(b.rig, status_from(b.module), t++);
    }
    CHECK(b.reports(kFault) == 0u);
    for (uint32_t i = 0; i < kRun; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
    }
    CHECK(b.reports(kFault) == 1u);
    poll(b.rig, status_from(b.module), t++);
    CHECK(b.reports(kFaultOver) == 0u);
}

TEST_CASE("#1534 (#1356, #1351): a backplane answering for one module under an id the host refuses "
          "is reported, whatever it answers for itself and for the others") {
    const bool own_rig = GENERATE(true, false); // refused by §3's rule, or discarded by §5's
    CAPTURE(own_rig);
    BusyRig b;
    uint64_t t = b.t0;
    const uint8_t other = second_module(b, t++);
    const Msg wrong = internal_error_from(own_rig ? other : kForeign);
    for (uint32_t i = 1; i <= 2u * kRun; ++i) {
        CAPTURE(i);
        bridged(b.rig, b.module, wrong, t++);
        CHECK(b.reports(kFault) == (i < kRun ? 0u : 1u));
        poll(b.rig, status_from(kBp), t++);
        slot_map(b.rig, slot_map_from(kBp, 0x03u), t++);
        bridged(b.rig, other, internal_error_from(other), t++);
    }
    CHECK(b.rig.recorder().first(kFault).ev.node_id == kBp);
    CHECK(b.reports(LifecycleKind::BackplaneSuspect) == 0u);
    CHECK(b.reports(LifecycleKind::NodeSuspect) == 0u);
    CHECK(b.reports(kFaultOver) == 0u);

    // Bytes nobody can read are no proof that it uses the right id again. An answer is.
    bridged(b.rig, b.module, undecodable_from(b.module), t++);
    CHECK(b.reports(kFaultOver) == 0u);
    bridged(b.rig, b.module, internal_error_from(b.module), t++);
    CHECK(b.reports(kFaultOver) == 1u);
    CHECK(b.reports(kFault) == 1u);
}

TEST_CASE("#1534: a good answer for the module starts its count again, and two modules' counts are "
          "not added up") {
    BusyRig b;
    uint64_t t = b.t0;
    const uint8_t other = second_module(b, t++);
    for (uint32_t round = 0; round < 4u; ++round) {
        for (uint32_t i = 0; i + 1u < kRun; ++i) {
            bridged(b.rig, b.module, internal_error_from(kForeign), t++);
            bridged(b.rig, other, internal_error_from(kForeign), t++);
            poll(b.rig, status_from(kBp), t++);
        }
        bridged(b.rig, b.module, internal_error_from(b.module), t++);
        bridged(b.rig, other, internal_error_from(other), t++);
    }
    CHECK(b.reports(kFault) == 0u);
}

TEST_CASE("#1534: a warning about a module's answers is over when that module is removed") {
    BusyRig b;
    uint64_t t = b.t0;
    const uint8_t other = second_module(b, t++);
    for (uint32_t i = 0; i < kRun; ++i) {
        bridged(b.rig, other, internal_error_from(b.module), t++);
    }
    CHECK(b.reports(kFault) == 1u);
    slot_map(b.rig, slot_map_from(kBp, 0x01u), t++);
    poll(b.rig, status_from(kBp), t++);
    CHECK(b.reports(kFaultOver) == 1u);
}

TEST_CASE("#1534: the module with the highest id counts like any other") {
    BusyRig b;
    uint64_t t = b.t0;
    // Assigned by hand: the engine reaches this id only after every other one.
    omgp::core::NodeRecord& last = Bk::node(b.rig.engine(), omgp::ADDR_module_max);
    REQUIRE_FALSE(last.in_use);
    last.in_use = true;
    last.backplane_addr = kBp;
    for (uint32_t i = 0; i < kRun; ++i) {
        CHECK(b.reports(kFault) == 0u);
        bridged(b.rig, omgp::ADDR_module_max, internal_error_from(b.module), t++);
    }
    CHECK(b.reports(kFault) == 1u);
}

TEST_CASE("#1534: a module's fault behind one backplane is not reported of another") {
    Rig rig;
    const uint8_t bp2 = static_cast<uint8_t>(kBp + 1u);
    const uint8_t module = rig.bring_up(kBp);
    rig.bring_up(bp2);
    uint64_t t = rig.now_us() + 1000u;
    for (uint32_t i = 0; i < kRun; ++i) {
        bridged(rig, module, internal_error_from(kForeign), t++);
    }
    const Msg ok = status_from(bp2);
    Bk::transact(rig.engine(), Kind::StatusPoll, bp2, bp2, omgp::OP_GET_STATUS, nullptr, 0,
                 ok.bytes, ok.len, t++);
    rig.engine().drain_callbacks(64);
    CHECK(rig.recorder().count_for(kFault, kBp) == 1u);
    CHECK(rig.recorder().count(kFault) == 1u);
}

TEST_CASE("#1534: neither a module's own garbage nor an address that never enrolled is reported") {
    BusyRig b;
    uint64_t t = b.t0;
    const uint8_t stranger = static_cast<uint8_t>(kBp + 1u);
    const Msg garbage = undecodable_from(stranger);
    for (uint32_t i = 0; i < 4u * kRun; ++i) {
        bridged(b.rig, b.module, undecodable_from(b.module), t++);
        Bk::transact(b.rig.engine(), Kind::StatusPoll, stranger, stranger, omgp::OP_GET_STATUS,
                     nullptr, 0, garbage.bytes, garbage.len, t++);
    }
    CHECK(b.reports(kFault) == 0u);
}

TEST_CASE("#1534: a report the full lifecycle ring has no room for is made at a later answer") {
    BusyRig b;
    uint64_t t = b.t0;
    LifecycleEvent filler{};
    filler.kind = LifecycleKind::ModuleEvent;
    const auto fill = [&] {
        while (Bk::enqueue_lifecycle(b.rig.engine(), filler)) {
        }
    };
    const auto empty = [&] { b.rig.engine().drain_callbacks(); };
    fill();
    for (uint32_t i = 0; i < kRun; ++i) {
        poll(b.rig, undecodable_from(kBp), t++);
    }
    empty();
    CHECK(b.reports(kFault) == 0u);
    poll(b.rig, undecodable_from(kBp), t++);
    CHECK(b.reports(kFault) == 1u);

    fill();
    poll(b.rig, status_from(kBp), t++);
    empty();
    CHECK(b.reports(kFaultOver) == 0u);
    poll(b.rig, status_from(kBp), t++);
    CHECK(b.reports(kFaultOver) == 1u);
}

TEST_CASE("#1534: through the real scheduler and link::Master, a backplane that starts garbling is "
          "reported before it is SUSPECT, and once more when it answers properly again") {
    Rig rig;
    const uint8_t bp2 = static_cast<uint8_t>(kBp + 1u);
    rig.bring_up(kBp);
    rig.bring_up(bp2);
    rig.run_superframes(20u);
    CHECK(rig.recorder().count(kFault) == 0u); // the honest control
    rig.recorder().clear();

    rig.wire().garble(kBp);
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u; },
                  200u);
    CHECK(rig.recorder().count_for(kFault, kBp) == 1u);
    CHECK(rig.recorder().index_of(kFault) <
          rig.recorder().index_of(LifecycleKind::BackplaneSuspect));
    rig.wire().garble(omgp::ADDR_host); // nobody
    rig.run_superframes(20u);
    CHECK(rig.recorder().count(kFault) == 1u);
    CHECK(rig.recorder().count_for(kFaultOver, kBp) == 1u);
    CHECK(rig.recorder().count(kFaultOver) == 1u);
}

// =================================================================================================
// Rule 5
// =================================================================================================

TEST_CASE("CLAUDE.md rule 5: counting and charging undecodable runs allocates nothing after init "
          "(#1240)") {
    BusyRig b;
    const Msg garbage = undecodable_from(kBp);
    b.rig.recorder().deliveries.reserve(b.rig.recorder().deliveries.size() + 64u);
    uint64_t t = b.t0;
    HEAP_FREE_SCOPE({
        for (uint32_t i = 0; i < kAnswersToSuspect; ++i) {
            poll(b.rig, garbage, t++);
        }
        b.rig.engine().drain_callbacks(64);
    });
    // The scope above really did reach the charge, three times over.
    CHECK(b.rig.recorder().count(LifecycleKind::BackplaneSuspect) == 1u);
}

TEST_CASE(
    "CLAUDE.md rule 5: the busy budget, back-off and its reports allocate nothing after init") {
    BusyRig b;
    const Msg busy = busy_from(kBp);
    const Msg ok = status_from(kBp);
    b.rig.recorder().deliveries.reserve(b.rig.recorder().deliveries.size() + 64u);
    uint64_t t = b.t0;
    HEAP_FREE_SCOPE({
        for (uint32_t i = 0; i < 3u * kBudget; ++i) {
            poll(b.rig, busy, t++);
        }
        poll(b.rig, ok, t++);
        b.rig.engine().drain_callbacks(64);
    });
    CHECK(b.rig.recorder().count(LifecycleKind::NodeBusyBackoff) == 1u);
    CHECK(b.rig.recorder().count(LifecycleKind::NodeBusyBackoffCleared) == 1u);
}
