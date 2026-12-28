// User Story 1 — a newly powered rig discovers itself (spec 003 T017, #688). The four
// Acceptance Scenarios of specs/003-host-core-engine/spec.md User Story 1, plus SC-001 and
// SC-005, driven against a REAL omgp::core::CoreEngine over MockL3Node (T012, contracts/
// mock-l3-node.md) and F2's FakeClock — no stubbed engine, no pre-decoded messages, every byte
// of every request and answer built by the real l3/ and link/ codecs.
//
// trunk §6 is the schedule under test: each superframe issues one status poll per enrolled
// backplane (GET_STATUS and BP_SLOT_MAP on alternate superframes) before anything else, then
// demand traffic under the budget, then exactly one enrolment probe. trunk §5 is the addressing
// (0x01-0x0F backplanes; module ids never appear as L2 addresses, so every module request is
// addressed to its backplane and bridged by L3 node id, §8). protocol-l3 §3.1 is the message
// set (IDENTIFY, READ_DESC, GET_STATUS, BP_SLOT_MAP, PING) and §4 the descriptor TLV bytes.
//
// Time is explicit (CLAUDE.md rule 3): this file includes no <chrono>, calls nothing that
// sleeps, and reads no wall clock — simulated time enters only through FakeClock, and every
// decision the engine makes reaches it as run_superframe()'s own now_us argument. Every
// protocol value is a generated symbol (rule 4); the STATIC_REQUIREs below pin that for the two
// this file derives rather than names.
//
// WHAT THIS FILE IS AN ORACLE FOR, and what it is not (CLAUDE.md rule 11). Every claim here is
// about discovery: enrolment, node-id assignment, IDENTIFY, the descriptor read and cache, the
// presence half of the lifecycle stream, and the determinism of the resulting transcript. It is
// NOT the oracle for the superframe budget under load (T025), parameter traffic (T026), channel
// switching (T033), event latency (T038) or the SUSPECT/OFFLINE/BusFault contract (T041) —
// each of those has its own test_core_*.cpp and this file asserts none of them.
//
// TWO PLACES WHERE THE ACCEPTANCE CRITERIA AND THE AVAILABLE INSTRUMENT DIVERGE, stated rather
// than papered over (both are in the PR body too):
//
//   1. "one slot's module scripted SilenceStep for IDENTIFY" (AS3) is not expressible.
//      MockL3Node scripts one trunk ADDRESS, not one slot (set_script() takes `node <
//      kAddrCount`), and SilenceStep is a node-wide wildcard — a SilenceStep in a backplane's
//      script silences that backplane's status polls too, which is a different scenario.
//      trunk §8 also forbids the behaviour it would model: a backplane "MUST begin its response
//      within T_turn ... with the module's reply if it is ready, otherwise ERR_BUSY ... or
//      ERR_UNKNOWN_TARGET for a slot with no live module", and "MUST NOT stall the trunk". So
//      the unanswering module is scripted the way trunk §8 says a real one appears: its
//      backplane answers ERR_UNKNOWN_TARGET on its behalf, for ever. What AS3 asks to be
//      OBSERVED is asserted unchanged — that node stays Identifying, the other eleven reach
//      Discovered, and it is retried at distinct superframes rather than abandoned. A genuine
//      trunk-level timeout is exercised separately, by a backplane that goes silent.
//
//   2. SC-005's clock granularity is exercised over granularities that divide one byte time.
//      spec FR-027 requires the demand budget to be computed from the MEASURED duration of the
//      superframe's own traffic, so a cadence coarse enough to change those measurements
//      changes how many demand items a superframe admits — and with it which superframe a
//      given request lands in. The two requirements are in tension; the tension is recorded in
//      docs/OPEN-QUESTIONS.md (2026-09-28). This file fixes the wire's own event instants (all
//      steps divide the byte time) and varies only the caller's cadence, which is what
//      discriminates a scheduler that reads elapsed time or call counts from one that reads
//      only its now_us argument. That is a labelled control, not a proof of SC-005 at every
//      cadence.
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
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

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

// --- the test-only transcript seam (T023) ------------------------------------------------------
// core/core_engine.hpp declares `struct CoreEngineTestSeam;` and befriends it without defining
// it; this is that definition, and it installs the transcript sink and nothing else. Deliberately
// not a public setter: the transcript is a test instrument, and a friend declaration emits no
// code for a build that never defines this type.
namespace omgp {
namespace core {
struct CoreEngineTestSeam {
    static void set_transcript(CoreEngine& engine, TranscriptFn fn, void* ctx) {
        engine.transcript_ = fn;
        engine.transcript_ctx_ = ctx;
    }
    // The one hostile READ_DESC answer MockL3Node cannot express: its build_desc_chunk() echoes
    // the REQUEST's own offset (tests/support/mock_l3_node.cpp, contracts/mock-l3-node.md), so a
    // node answering an offset it was not asked for is not scriptable, and protocol-l3 §3.1's
    // offset-continuity rule — which lives in on_desc_chunk() and nowhere else — would otherwise
    // be asserted by comment only. `ev` is a real, codec-encoded response: the same input
    // link::Master hands the engine, built by the same l3/ encoders. What this does NOT exercise,
    // stated rather than implied: the L2 path that would carry such a frame to the engine.
    static void deliver_desc_chunk(CoreEngine& engine, const link::MasterEvent& ev,
                                   uint64_t now_us) {
        engine.on_desc_chunk(ev, now_us);
    }
    // Whether the transaction currently outstanding at link::Master is a READ_DESC (trunk §3:
    // one at a time), so a case can inject the answer above at the only instant a real one could
    // arrive, rather than inferring that instant from the transcript.
    static bool read_desc_outstanding(const CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::ReadDesc;
    }
    // The descriptor cache itself (spec FR-008, R-12), for the one property no rig-level run can
    // pin as a PROPERTY rather than as a symptom: which entry claim_descriptor() is willing to
    // hand out. A rig shows the consequence (a module losing its reassembly buffer); these show
    // the rule. Read-only apart from claim(), which is the very call under test.
    static DescriptorCacheEntry* claim(CoreEngine& engine, uint8_t module_type, uint16_t desc_len,
                                       uint16_t crc) {
        return engine.claim_descriptor(module_type, desc_len, crc);
    }
    static DescriptorCacheEntry* find(CoreEngine& engine, uint8_t module_type, uint16_t desc_len,
                                      uint16_t crc) {
        return engine.find_descriptor(module_type, desc_len, crc);
    }
    static size_t cache_entries(const CoreEngine& engine) {
        return sizeof engine.descriptors_ / sizeof engine.descriptors_[0];
    }
    static const DescriptorCacheEntry& entry(const CoreEngine& engine, size_t i) {
        return engine.descriptors_[i];
    }
    // A node record put straight into the state a chunked READ_DESC leaves it in. Not a shortcut
    // around the wire: the rig-level cases above reach this state through real IDENTIFY and
    // READ_DESC traffic, and this seam only lets a case reach it for all 32 cache entries at once,
    // which no scriptable rig can (MockL3Node scripts one identity per trunk address).
    static void put_reading(CoreEngine& engine, uint8_t node_id, uint8_t module_type,
                            uint16_t desc_len, uint16_t crc) {
        NodeRecord& node = engine.nodes_[CoreEngine::node_index(node_id)];
        node.in_use = true;
        node.backplane_addr = ADDR_backplane_min;
        node.module_type = module_type;
        node.desc_len = desc_len;
        node.desc_crc = crc;
        node.discovery = DiscoveryState::ReadingDescriptor;
    }

    // --- mutation-kill accessors -------------------------------------------------------------
    // Reference-returning views of the tables and cursors the engine's bookkeeping lives in, so a
    // case can pin a field a rig-level run only reaches by coincidence (a stored value that every
    // downstream read happens to tolerate). Test-only for the same reason the seam above is: this
    // type is defined by this binary alone, so no other build carries any of it.
    static uint8_t& turn_wait(CoreEngine& engine) { // #1352
        return engine.turn_wait_;
    }
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static omgp::core::BackplaneRecord& backplane(CoreEngine& engine, uint8_t addr) {
        return engine.backplanes_[CoreEngine::backplane_index(addr)];
    }
    static DescriptorCacheEntry& entry_mut(CoreEngine& engine, size_t i) {
        return engine.descriptors_[i];
    }
    static omgp::core::SuperframeBudget& budget(CoreEngine& engine) {
        return engine.budget_;
    }
    static uint32_t& superframe(CoreEngine& engine) {
        return engine.superframe_;
    }
    static bool& demand_issued(CoreEngine& engine) {
        return engine.demand_issued_;
    }
    static bool& probe_issued(CoreEngine& engine) {
        return engine.probe_issued_;
    }
    static bool& superframe_open(CoreEngine& engine) {
        return engine.superframe_open_;
    }
    static bool& desc_held(CoreEngine& engine) {
        return engine.desc_held_;
    }
    static omgp::core::DescChunkItem& desc_hold(CoreEngine& engine) {
        return engine.desc_hold_;
    }
    static uint8_t& l3_seq(CoreEngine& engine) {
        return engine.l3_seq_;
    }
    static uint8_t& identify_cursor(CoreEngine& engine) {
        return engine.identify_cursor_;
    }
    static uint8_t& desc_retry_cursor(CoreEngine& engine) {
        return engine.desc_retry_cursor_;
    }
    static uint8_t& poll_cursor(CoreEngine& engine) {
        return engine.poll_cursor_;
    }
    static uint32_t& wire_rate(CoreEngine& engine) {
        return engine.wire_rate_;
    }
    static uint16_t& tx_offset(CoreEngine& engine) {
        return engine.tx_offset_;
    }
    static uint8_t& tx_node(CoreEngine& engine) {
        return engine.tx_node_;
    }
    static uint64_t& tx_issued_us(CoreEngine& engine) {
        return engine.tx_issued_us_;
    }
    static uint8_t& tx_addr(CoreEngine& engine) {
        return engine.tx_addr_;
    }
    static omgp::link::HealthTracker& health(CoreEngine& engine) {
        return engine.health_;
    }
    // link::Master's own attempt counter for the transaction currently open (trunk §7: a retry
    // re-sends the same seq, so attempts() > 1 is a RETRANSMISSION and not a second
    // transaction). The only reason this seam reaches the engine's Master at all, and read-only:
    // "an L2 retry adds no transcript line" is a claim about what L2 did underneath a single
    // core/ decision, and nothing on the core/ side of the boundary can witness it.
    static uint8_t master_attempts(const CoreEngine& engine) {
        return engine.master_.attempts();
    }
    // Puts the engine in the state begin_request() leaves it in for a transaction of `kind`
    // (CoreEngine::TxKind is private: 0 None, 1 StatusPoll, 2 SlotMap, 3 Probe, 4 Identify, 5
    // ReadDesc), so complete_request() can be driven for any of them without a wire.
    static void set_tx(CoreEngine& engine, int kind, uint8_t addr, uint8_t node, uint16_t offset,
                       uint64_t issued_us) {
        engine.tx_kind_ = static_cast<CoreEngine::TxKind>(kind);
        engine.tx_addr_ = addr;
        engine.tx_node_ = node;
        engine.tx_offset_ = offset;
        engine.tx_issued_us_ = issued_us;
    }
    // 0 None, 1 StatusPoll, 2 SlotMap, 3 Probe, 4 Identify, 5 ReadDesc.
    static int tx_kind(const CoreEngine& engine) {
        return static_cast<int>(engine.tx_kind_);
    }
    static bool tx_idle(const CoreEngine& engine) {
        return engine.tx_kind_ == CoreEngine::TxKind::None;
    }
    static bool phase_closed(const CoreEngine& engine) {
        return engine.phase_ == CoreEngine::Phase::Closed;
    }
    static size_t desc_queue_size(const CoreEngine& engine) {
        return engine.desc_queue_.size();
    }
    static bool push_desc(CoreEngine& engine, uint8_t node_id, uint16_t offset) {
        return engine.desc_queue_.push(omgp::core::DescChunkItem{node_id, offset});
    }
    static bool pop_desc(CoreEngine& engine, omgp::core::DescChunkItem& out) {
        return engine.desc_queue_.pop(out);
    }

    // Wrappers over the private operations a case drives directly. Each returns what the
    // operation returns; none adds behaviour.
    static uint64_t cost_estimate(const CoreEngine& engine, uint64_t last_measured_us) {
        return engine.cost_estimate(last_measured_us);
    }
    static bool admit_demand(const CoreEngine& engine, uint64_t estimate) {
        return engine.admit_demand(estimate);
    }
    static void mark_discovered(CoreEngine& engine, NodeRecord& node, uint8_t node_id,
                                const DescriptorCacheEntry& entry) {
        engine.mark_discovered(node, node_id, entry);
    }
    static void release_descriptor(CoreEngine& engine, NodeRecord& node) {
        engine.release_descriptor(node);
    }
    static void attach_descriptor(CoreEngine& engine, DescriptorCacheEntry& entry) {
        engine.attach_descriptor(entry);
    }
    static bool has_reader(const CoreEngine& engine, const DescriptorCacheEntry& entry) {
        return engine.descriptor_has_reader(entry);
    }
    static void on_identify(CoreEngine& engine, const link::MasterEvent& ev, uint64_t now_us) {
        engine.on_identify(ev, now_us);
    }
    // An Answered event is stamped with the src link::Master would report for it: Master accepts an
    // answer only from the open transaction's own dst (link/master.cpp, `f.src == dst_`), so
    // src IS tx_addr_ on every real Answered event. A forged event left at src 0 (the host's own
    // address) is one the wire can never deliver, and since #158 host-core's receiver rule reads
    // src (trunk §5), so it is set here once rather than in every case.
    static void complete_request(CoreEngine& engine, const link::MasterEvent& ev, uint64_t now_us) {
        link::MasterEvent stamped = ev;
        if (stamped.kind == link::MasterEvent::Answered) {
            stamped.response.src = engine.tx_addr_;
        }
        engine.complete_request(stamped, now_us);
    }
    static bool begin_request(CoreEngine& engine, uint8_t dst, uint8_t node_id, uint8_t opcode,
                              const uint8_t* payload, uint8_t len, uint64_t now_us) {
        return engine.begin_request(dst, node_id, opcode, payload, len,
                                    CoreEngine::TxKind::ReadDesc, now_us);
    }
    static bool begin_desc_chunk(CoreEngine& engine, uint8_t node_id, uint16_t offset,
                                 uint64_t now_us) {
        return engine.begin_desc_chunk(node_id, offset, now_us);
    }
    // 0 = Nothing, 1 = Issued, 2 = Refused: CoreEngine::Resume is private to the engine.
    static int resume_desc_read(CoreEngine& engine, uint8_t node_id, uint64_t now_us) {
        return static_cast<int>(engine.resume_desc_read(node_id, node(engine, node_id), now_us));
    }
    static int scan_identify(CoreEngine& engine, uint64_t now_us) {
        return static_cast<int>(engine.scan_identify(now_us));
    }
    static int retry_stalled_desc(CoreEngine& engine, uint64_t now_us) {
        return static_cast<int>(engine.retry_stalled_desc(now_us));
    }
    static bool issue_demand(CoreEngine& engine, uint64_t now_us) {
        return engine.issue_demand(now_us);
    }
    static void open_superframe(CoreEngine& engine, uint64_t now_us) {
        engine.open_superframe(now_us);
    }
};
} // namespace core
} // namespace omgp

using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;
using omgp::core::DiscoveryState;
using omgp::core::LifecycleEvent;
using omgp::core::LifecycleKind;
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

namespace {

// research.md R-09 as corrected 2026-09-21: READ_DESC's response is `u16 offset, u8 len,
// u8[len]`, so the largest chunk is what is left of LIMIT_max_l3_payload after that 3-byte
// head. Derived, never restated — the number has already moved once (61 -> 56).
constexpr uint8_t kDescChunkMax = static_cast<uint8_t>(omgp::LIMIT_max_l3_payload - 3);

// CLAUDE.md rule 4, made checkable rather than asserted in prose: the two values this file
// derives are derived from generated symbols, and a YAML edit that moves either moves these.
static_assert(kDescChunkMax + 3 == omgp::LIMIT_max_l3_payload,
              "the READ_DESC chunk size is LIMIT_max_l3_payload minus its own response head");
static_assert(omgp::ADDR_module_min > omgp::ADDR_backplane_max,
              "this file's rigs assume module ids and backplane addresses do not overlap "
              "(protocol-l3 §2)");

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

// --- descriptors (protocol-l3 §4) --------------------------------------------------------------

// A descriptor blob plus the CRC an IDENTIFY response must advertise for it (§4.1: desc_crc is
// l3::descriptor_crc over the whole blob exactly as READ_DESC serves it). Built with the real
// DescriptorWriter, so a blob this file scripts is one a real module could serve.
struct Descriptor {
    std::vector<uint8_t> bytes;
    uint16_t crc = 0;
    uint16_t vendor = 0, hw_rev = 0, fw_rev = 0;
};

// Builds a descriptor of EXACTLY `total_len` bytes. The exact length matters: the READ_DESC
// coverage case counts chunks against it, and a length that is an exact multiple of the R-09
// chunk size is what makes that count sensitive to the chunk size at all — at a length that is
// not, ceil(len / max_len) is the same for max_len and max_len - 1, and an off-by-one chunk
// request would go unnoticed (measured: with the first draft's arbitrary lengths, a max_len of
// kDescChunkMax - 1 left every case green).
Descriptor make_descriptor(uint16_t vendor, uint16_t hw_rev, uint16_t fw_rev, uint8_t module_type,
                           size_t total_len) {
    uint8_t buf[omgp::LIMIT_max_descriptor_bytes];
    omgp::l3::DescriptorWriter writer(buf, sizeof buf);
    REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == omgp::l3::Status::Ok);
    REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{module_type}) == omgp::l3::Status::Ok);
    const char* name = "unit-under-test";
    REQUIRE(writer.add_name(omgp::l3::Str{reinterpret_cast<const uint8_t*>(name),
                                          static_cast<uint8_t>(__builtin_strlen(name))}) ==
            omgp::l3::Status::Ok);
    const char* maker = "OMGP";
    REQUIRE(writer.add_manufacturer(omgp::l3::Str{reinterpret_cast<const uint8_t*>(maker),
                                                  static_cast<uint8_t>(__builtin_strlen(maker))}) ==
            omgp::l3::Status::Ok);
    REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{vendor, hw_rev, fw_rev}) ==
            omgp::l3::Status::Ok);
    // §4's forward-compatibility rule cuts both ways: an unknown record type is skipped by
    // length, so it is the honest way to make a descriptor a chosen number of bytes long
    // without inventing values for records whose ranges the codecs police. One record is
    // `u8 type, u8 len, u8[len]`, so padding to an exact total costs 2 bytes of head per record.
    // #1257: the engine admits only a descriptor the streaming validator accepts, so the
    // records this fixture does not care about are completed with §4.1's required set.
    omgp_test::add_missing_required(writer, buf);
    REQUIRE(total_len >= writer.size() + 2u);
    size_t remaining = total_len - writer.size();
    const std::vector<uint8_t> pad(remaining, 0xA5);
    while (remaining > 0) {
        REQUIRE(remaining >= 2u); // a 1-byte tail is not expressible: every record has a head
        size_t body = remaining - 2u;
        if (body > 200u) {
            body = 200u;
            if (remaining - (body + 2u) == 1u) {
                --body; // leave a tail another whole record can carry
            }
        }
        REQUIRE(writer.add_raw(0xF0, pad.data(), static_cast<uint8_t>(body)) ==
                omgp::l3::Status::Ok);
        remaining -= body + 2u;
    }
    REQUIRE(writer.size() == total_len);
    Descriptor d;
    d.bytes.assign(buf, buf + writer.size());
    d.crc = omgp::l3::descriptor_crc(d.bytes.data(), d.bytes.size());
    d.vendor = vendor;
    d.hw_rev = hw_rev;
    d.fw_rev = fw_rev;
    return d;
}

omgp::l3::IdentifyResp identify_for(const Descriptor& d, uint8_t module_type) {
    omgp::l3::IdentifyResp r{};
    r.major = 1;
    r.minor = 0;
    r.module_type = module_type;
    r.desc_len = static_cast<uint16_t>(d.bytes.size());
    r.desc_crc = d.crc;
    return r;
}

// The step that answers every READ_DESC for a backplane against this blob, honouring the
// request's own offset and max_len (contracts/mock-l3-node.md).
L3Step desc_step(const Descriptor& d) {
    return L3Step::of(DescChunkStep{d.bytes.data(), static_cast<uint16_t>(d.bytes.size())});
}

omgp::l3::StatusBlock ready_status() {
    omgp::l3::StatusBlock b{};
    b.state = omgp::STATE_READY; // protocol-l3 §3.3: a value the codec's own range check accepts
    b.active_channel = 0;
    b.bypass = 0;
    b.fault_code = 0;
    b.uptime_s = 1;
    b.event_pending = 0;
    return b;
}

// --- the transcript (T023) ---------------------------------------------------------------------

struct Transcript {
    std::vector<TranscriptEntry> lines;

    static void record(void* ctx, const TranscriptEntry& entry) {
        static_cast<Transcript*>(ctx)->lines.push_back(entry);
    }

    // One line per Master::begin: superframe number, opcode, dst, node_id. Compared as a whole
    // ORDERED string, never as a multiset and never by line count (AS2/SC-001).
    std::string text() const {
        std::string out;
        char buf[64];
        for (const TranscriptEntry& e : lines) {
            std::snprintf(buf, sizeof buf, "sf=%06u op=%02X dst=%02X node=%02X\n",
                          static_cast<unsigned>(e.superframe), static_cast<unsigned>(e.opcode),
                          static_cast<unsigned>(e.dst), static_cast<unsigned>(e.node_id));
            out += buf;
        }
        return out;
    }

    // The same lines with the superframe number dropped: the SEQUENCE OF OPERATIONS alone.
    std::string operations() const {
        std::string out;
        char buf[48];
        for (const TranscriptEntry& e : lines) {
            std::snprintf(buf, sizeof buf, "op=%02X dst=%02X node=%02X\n",
                          static_cast<unsigned>(e.opcode), static_cast<unsigned>(e.dst),
                          static_cast<unsigned>(e.node_id));
            out += buf;
        }
        return out;
    }

    size_t count(uint8_t opcode) const {
        size_t n = 0;
        for (const TranscriptEntry& e : lines) {
            if (e.opcode == opcode)
                ++n;
        }
        return n;
    }
    // The same, for ONE node id: "this module was asked to identify itself exactly once" is a
    // per-node claim, and a rig-wide count cannot make it (another backplane's retries would
    // swamp it).
    size_t count_for(uint8_t opcode, uint8_t node_id) const {
        size_t n = 0;
        for (const TranscriptEntry& e : lines) {
            if (e.opcode == opcode && e.node_id == node_id)
                ++n;
        }
        return n;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().superframe;
    }
};

// --- the lifecycle recorder (spec FR-021, R-04) ------------------------------------------------

// Counts its OWN invocations, which is the whole point: run_superframe() must never reach it.
struct Recorder {
    unsigned calls = 0;
    std::vector<LifecycleEvent> events;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        Recorder* self = static_cast<Recorder*>(ctx);
        ++self->calls;
        self->events.push_back(ev);
    }
    size_t count(LifecycleKind kind) const {
        size_t n = 0;
        for (const LifecycleEvent& e : events) {
            if (e.kind == kind)
                ++n;
        }
        return n;
    }
};

// --- the scripted rig --------------------------------------------------------------------------

// One backplane's script. Every step array lives in the Rig (MockL3Node::set_script() keeps the
// caller's pointer), and the four-step shape is the same for every answering backplane:
//   SlotMapStep   — its occupancy, answered to every BP_SLOT_MAP (steady state after the first)
//   StatusStep    — its status block, answered to every GET_STATUS
//   IdentifyStep  — the identity every one of its modules reports (they are like-for-like)
//   DescChunkStep — the descriptor blob every READ_DESC is served from, honouring offset/max_len
// PING (the enrolment probe) matches no step kind and no wildcard, so the double answers
// ERR_UNKNOWN_OPCODE — a valid L2 answer, which is what enrols the backplane (trunk §6).
struct BackplaneScript {
    uint8_t addr = 0;
    uint8_t slot_count = 0;
    uint32_t occupied = 0;
    uint8_t module_type = omgp::MODULE_TYPE_CODES[0];
    const Descriptor* descriptor = nullptr;
    // trunk §8: the backplane answers on a slot's behalf when the module does not. With no
    // IdentifyStep of its own, every IDENTIFY falls back to this wildcard, for ever.
    bool modules_unanswering = false;
    bool absent = false; // scripted {SilenceStep}: nothing at this address at all
};

class Rig {
  public:
    Rig() : node_(clock_) {
        callbacks_.ctx = &recorder_;
        callbacks_.on_lifecycle = &Recorder::on_lifecycle;
        engine_ = std::make_unique<CoreEngine>(node_, clock_, omgp::ADDR_host, callbacks_);
        omgp::core::CoreEngineTestSeam::set_transcript(*engine_, &Transcript::record, &transcript_);
        // Every trunk address starts ABSENT. An unscripted MockL3Node answers
        // ERR_UNKNOWN_OPCODE to everything (contracts/mock-l3-node.md's unset-class rule), which
        // is a valid L2 answer and would enrol all fifteen addresses; {SilenceStep} is how the
        // double models "there is nothing there".
        for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
            install_absent(addr);
        }
    }

    void install(const BackplaneScript& script) {
        if (script.absent) {
            install_absent(script.addr);
            return;
        }
        std::vector<L3Step>& steps = scripts_[script.addr];
        steps.clear();
        steps.push_back(
            L3Step::of(SlotMapStep{script.slot_count, script.occupied, script.occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        if (script.modules_unanswering) {
            // protocol-l3 §3.1 / trunk §8: ERR_UNKNOWN_TARGET is what a backplane answers for a
            // slot with no live module. The enrolment probe (PING) consumes this wildcard, and
            // from then on it is the disposition every class with no step of its own falls back
            // to — which is exactly the IDENTIFY class here.
            steps.push_back(L3Step::of(ErrorStep{omgp::ERR_UNKNOWN_TARGET}));
        } else {
            REQUIRE(script.descriptor != nullptr);
            steps.push_back(
                L3Step::of(IdentifyStep{identify_for(*script.descriptor, script.module_type)}));
            steps.push_back(desc_step(*script.descriptor));
        }
        node_.set_script(script.addr, steps.data(), steps.size());
    }

    // Replaces a backplane's slot map, leaving the rest of its script as it was. Used for the
    // occupancy-loss case: re-installing resets the double's own cursors, which is harmless —
    // every class's steady state is the same answer it was already giving.
    void reoccupy(const BackplaneScript& script, uint32_t occupied, uint32_t changed) {
        BackplaneScript s = script;
        s.occupied = occupied;
        std::vector<L3Step>& steps = scripts_[s.addr];
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{s.slot_count, occupied, changed}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        REQUIRE(s.descriptor != nullptr);
        steps.push_back(L3Step::of(IdentifyStep{identify_for(*s.descriptor, s.module_type)}));
        steps.push_back(desc_step(*s.descriptor));
        node_.set_script(s.addr, steps.data(), steps.size());
    }

    // One call of the caller's loop: advance the simulated clock, let the double release whatever
    // is due, hand the engine the same instant. The only place time moves in this file — nothing
    // sleeps and nothing reads a wall clock (CLAUDE.md rule 3).
    void step(uint64_t step_us) {
        now_us_ += step_us;
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
    }

    // Drives the engine at `step_us` of simulated time per call until `done()` holds, checked
    // after every step. Fails when `horizon` more superframes open without it holding, and
    // fails at a STALL: one per-superframe bound of steps (kStepsPerSuperframeBound) in which
    // no new superframe opens. The stall check is what keeps a broken scheduler cheap: a
    // budget of `horizon` bounds let a mutant that stops discovery run the whole budget before
    // FAIL() — 1.7 to 19 s per AS3 case at -O0, a 20 s Mull timeout for 77 of PR #871's 448
    // core/ mutants — where the stall itself is one bound away. The loop is finite by
    // construction: every step either returns, counts towards the stall bound, or opens a
    // superframe, of which `horizon` + 1 end it.
    template <typename Done> void run_until(Done done, uint32_t horizon, uint64_t step_us) {
        const uint64_t bound = kStepsPerSuperframeBound * (byte_us() / step_us + 1u);
        uint32_t last = transcript_.last_superframe();
        const uint32_t limit = last + horizon;
        uint64_t idle = 0;
        for (;;) {
            step(step_us);
            if (done()) {
                return;
            }
            const uint32_t sf = transcript_.last_superframe();
            if (sf != last) {
                last = sf;
                idle = 0;
            } else if (++idle >= bound) {
                FAIL("the engine opened no superframe after " << last << " within " << bound
                                                              << " steps");
            }
            if (sf > limit) {
                FAIL("superframe " << limit << " passed before the condition held");
            }
        }
    }

    // Drives the engine at `step_us` of simulated time per call until `target` superframes have
    // been opened.
    void run_to_superframe(uint32_t target, uint64_t step_us) {
        run_until([&] { return transcript_.last_superframe() > target; }, target, step_us);
    }

    size_t discovered_count() const {
        size_t n = 0;
        for (uint8_t id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            if (engine_->discovery_state(id) == DiscoveryState::Discovered)
                ++n;
        }
        return n;
    }
    size_t in_use_count() const {
        size_t n = 0;
        // The whole uint8_t range, not just the module window: "exactly 12 ids are in use" is
        // only a real count if an id outside the pool cannot have quietly been assigned one.
        for (unsigned id = 0; id <= 0xFFu; ++id) {
            if (engine_->node_in_use(static_cast<uint8_t>(id)))
                ++n;
        }
        return n;
    }
    std::vector<uint8_t> in_use_ids() const {
        std::vector<uint8_t> ids;
        for (unsigned id = 0; id <= 0xFFu; ++id) {
            if (engine_->node_in_use(static_cast<uint8_t>(id)))
                ids.push_back(static_cast<uint8_t>(id));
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
    // A generous per-superframe bound on run_until()'s loop: three status polls, a handful of
    // demand items and one enrolment probe whose worst case is trunk §7's full retry set. It
    // bounds the LOOP, not the engine — a scheduler that stalls fails by FAIL() there, at the
    // stall, rather than by hanging the suite (User Story 1 AS3's "the run still terminates").
    static constexpr uint64_t kStepsPerSuperframeBound = 1200;

    void install_absent(uint8_t addr) {
        std::vector<L3Step>& steps = scripts_[addr];
        steps.clear();
        steps.push_back(L3Step::of(SilenceStep{}));
        node_.set_script(addr, steps.data(), steps.size());
    }

    FakeClock clock_;
    MockL3Node node_;
    Recorder recorder_;
    Transcript transcript_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
    std::vector<L3Step> scripts_[omgp::link::kAddrCount];
    uint64_t now_us_ = 0;
};

// The rig SC-001 and User Story 1 AS1/AS2 name: 3 backplanes, 12 modules. Each backplane's four
// slots hold like-for-like modules (one identity, one descriptor per backplane), which is what a
// real FX backplane full of one model looks like and what makes the descriptor cache observable
// in the transcript: one full READ_DESC sweep per DISTINCT descriptor, not per module.
struct ThreeBackplanes {
    // Two exact multiples of the R-09 chunk size and one that is not: the multiples make the
    // chunk COUNT sensitive to the chunk size (see make_descriptor's note), and the odd one
    // exercises a short final chunk.
    Descriptor a = make_descriptor(0x1001, 1, 1, omgp::MODULE_TYPE_CODES[0], 2u * kDescChunkMax);
    Descriptor b = make_descriptor(0x1002, 1, 2, omgp::MODULE_TYPE_CODES[1], 3u * kDescChunkMax);
    Descriptor c =
        make_descriptor(0x1003, 2, 1, omgp::MODULE_TYPE_CODES[2], 2u * kDescChunkMax - 9);

    BackplaneScript bp1{0x01, 4, 0b1111u, omgp::MODULE_TYPE_CODES[0], &a, false, false};
    BackplaneScript bp2{0x02, 4, 0b1111u, omgp::MODULE_TYPE_CODES[1], &b, false, false};
    BackplaneScript bp3{0x03, 4, 0b1111u, omgp::MODULE_TYPE_CODES[2], &c, false, false};

    void install(Rig& rig) const {
        rig.install(bp1);
        rig.install(bp2);
        rig.install(bp3);
    }
};

// How many superframes the three-backplane rig is given to converge, and how many further ones
// AS1's "nothing more is discoverable" is observed over. Both are bounds on the TEST, not
// thresholds the engine reads.
// The three-backplane rig is fully discovered by superframe 18 (measured), so 45 is 2.5x that and
// is what every case that just waits for discovery to finish is given. The four cases that assert a
// stalled or unanswering module is RETRIED rather than abandoned keep the longer horizon: what
// they observe is the engine's behaviour over a long stall, which is the point of them.
constexpr uint32_t kConvergeSuperframes = 45;
constexpr uint32_t kStallHorizonSuperframes = 90;
constexpr uint32_t kSettleSuperframes = 20;

// SC-005 replays the cold boot once per cadence, and its finest cadence (1 us) makes 10 engine
// calls per byte time, so it is by far the most expensive case in this file — and the file is the
// mutation oracle, run once per mutant. Measured, not derived: this rig has all twelve modules
// discovered by superframe 18, so 40 compares the whole discovery plus a steady state longer than
// one full enrolment-probe rotation (15 addresses). A bound on the TEST, not a threshold the
// engine reads; the case still REQUIREs twelve discovered at the end of every run.
constexpr uint32_t kGranularitySuperframes = 40;

} // namespace

// --- AS1: a cold rig discovers itself completely -----------------------------------------------

TEST_CASE("AS1: a cold CoreEngine enrols 3 backplanes, assigns 12 node ids and discovers every "
          "one of them [discovery][us1]") {
    const ThreeBackplanes topo;
    Rig rig;
    topo.install(rig);

    rig.run_to_superframe(kConvergeSuperframes, byte_us());

    // Every backplane enrolled — and only the three that are actually there. The other twelve
    // addresses are scripted silent, so a rotation that enrolled an address on nothing but its
    // own optimism would be caught here.
    for (uint8_t addr = omgp::ADDR_backplane_min; addr <= omgp::ADDR_backplane_max; ++addr) {
        // addr is already >= ADDR_backplane_min (0x01) by the loop bound; only the upper edge
        // of the three-backplane rig discriminates (CodeQL: the dropped half was a tautology).
        const bool expected = addr <= 0x03;
        INFO("backplane address " << static_cast<unsigned>(addr));
        REQUIRE(rig.engine().backplane_enrolled(addr) == expected);
    }

    // Exactly twelve ids in use, every one of them inside the R-06 pool, all distinct (a set of
    // ids by construction — each is read once from its own accessor), and every one Discovered.
    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 12u);
    for (uint8_t id : ids) {
        INFO("node id " << static_cast<unsigned>(id));
        REQUIRE(id >= omgp::ADDR_module_min);
        REQUIRE(id <= omgp::ADDR_module_max);
        REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    }
    REQUIRE(rig.discovered_count() == 12u);

    // Identified exactly once each: twelve IDENTIFY lines carrying twelve distinct node ids,
    // each addressed to the backplane that owns that slot (trunk §5/§8).
    const Transcript& t = rig.transcript();
    REQUIRE(t.count(omgp::OP_IDENTIFY) == 12u);
    std::vector<uint8_t> identified;
    for (const TranscriptEntry& e : t.lines) {
        if (e.opcode != omgp::OP_IDENTIFY)
            continue;
        REQUIRE(e.dst >= omgp::ADDR_backplane_min);
        REQUIRE(e.dst <= 0x03);
        REQUIRE(e.node_id >= omgp::ADDR_module_min);
        for (uint8_t seen : identified) {
            REQUIRE(seen != e.node_id);
        }
        identified.push_back(e.node_id);
    }
    REQUIRE(identified.size() == 12u);
}

TEST_CASE("AS1: the descriptor of every distinct module is read whole — READ_DESC offsets cover "
          "[0, desc_len) contiguously at the R-09 chunk size [discovery][us1]") {
    const ThreeBackplanes topo;
    Rig rig;
    topo.install(rig);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 12u);

    // One sweep per BACKPLANE, because each backplane's four modules are like-for-like: the
    // first one's read fills the cache entry and the other three are served from it (spec
    // FR-008). The assertion is against the SCRIPTED blob length, so a truncated or skipped
    // chunk fails rather than merely shortening the transcript.
    struct Expect {
        uint8_t dst;
        size_t len;
    };
    const Expect expected[] = {
        {0x01, topo.a.bytes.size()}, {0x02, topo.b.bytes.size()}, {0x03, topo.c.bytes.size()}};
    size_t total_chunks = 0;
    for (const Expect& ex : expected) {
        INFO("backplane " << static_cast<unsigned>(ex.dst) << ", descriptor " << ex.len
                          << " bytes");
        // Two independent halves make up "covers [0, desc_len) contiguously". (1) COUNT: the
        // transcript carries no offset (T023 fixes its four fields), so the chunk count is
        // compared against the SCRIPTED blob length — reading [0, len) in kDescChunkMax-sized
        // steps takes exactly this many, and two of the three lengths here are exact multiples
        // of that chunk size so the count moves if the chunk size does. (2) CONTENT: the engine
        // only reaches Discovered after l3::descriptor_crc over the REASSEMBLED blob matches the
        // desc_crc the scripted IdentifyResp advertised (core/core_engine.cpp), and AS1's case
        // above asserts all twelve reach it — so a skipped, duplicated or misplaced chunk could
        // not have produced this state. Neither half alone would do: the count would pass on a
        // wrongly-ordered read, and the CRC would pass on any chunking that happened to
        // reassemble correctly.
        const size_t want = (ex.len + kDescChunkMax - 1u) / kDescChunkMax;
        size_t got = 0;
        for (const TranscriptEntry& e : rig.transcript().lines) {
            if (e.opcode == omgp::OP_READ_DESC && e.dst == ex.dst)
                ++got;
        }
        REQUIRE(want > 1u); // the case would not exercise chunking at all otherwise
        REQUIRE(got == want);
        total_chunks += got;
    }
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) == total_chunks);
}

TEST_CASE("AS1: past the fixed point nothing further is discoverable — no node id, no state and "
          "no IDENTIFY or READ_DESC is added [discovery][us1]") {
    const ThreeBackplanes topo;
    Rig rig;
    topo.install(rig);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 12u);

    const std::vector<uint8_t> ids_before = rig.in_use_ids();
    const size_t identify_before = rig.transcript().count(omgp::OP_IDENTIFY);
    const size_t read_desc_before = rig.transcript().count(omgp::OP_READ_DESC);
    const size_t lines_before = rig.transcript().lines.size();

    rig.run_to_superframe(kConvergeSuperframes + kSettleSuperframes, byte_us());

    REQUIRE(rig.in_use_ids() == ids_before);
    for (uint8_t id : ids_before) {
        REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    }
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) == identify_before);
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) == read_desc_before);
    // The traffic that DID continue is trunk §6's mandatory half and nothing else: status polls
    // and the enrolment probe. Asserted positively so "nothing was added" cannot be satisfied by
    // an engine that simply stopped.
    REQUIRE(rig.transcript().lines.size() > lines_before);
    for (size_t i = lines_before; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i];
        INFO("transcript line " << i << " opcode " << static_cast<unsigned>(e.opcode));
        REQUIRE((e.opcode == omgp::OP_GET_STATUS || e.opcode == omgp::OP_BP_SLOT_MAP ||
                 e.opcode == omgp::OP_PING));
    }
}

// --- T023 / trunk §7: one transcript line per TRANSACTION, not per transmission ----------------

TEST_CASE("trunk §7: an L2 retry of an already-begun transaction adds no further transcript line "
          "[discovery][us1]") {
    // Every trunk address is scripted {SilenceStep} by Rig's own constructor, so the first
    // enrolment probe (trunk §6) is never answered and link::Master retransmits it with the same
    // seq (trunk §7, contracts/link-cpp.md: up to three transmissions per transaction).
    Rig rig;
    // MockL3Node counts every REQUEST FRAME it decodes, retransmissions included
    // (tests/support/mock_l3_node.cpp `++requests_seen_`, before any step dispatch, so a silent
    // node still counts the frame). Two frames reached the double; link::Master runs one
    // transaction at a time (trunk §3) and begin_request() is the engine's only begin() call
    // site, so with attempts() == 2 below the second frame is a retry of the FIRST transaction
    // and not a second one.
    rig.run_until([&] { return rig.node().requests_seen() >= 2u; }, 4, byte_us());

    REQUIRE(rig.node().requests_seen() == 2u);
    // The retry demonstrably happened — without this the line-count assertion below would hold
    // vacuously on an engine that had simply issued nothing twice.
    REQUIRE(omgp::core::CoreEngineTestSeam::master_attempts(rig.engine()) == 2u);
    // …and the probe is still the open transaction.
    REQUIRE(omgp::core::CoreEngineTestSeam::tx_kind(rig.engine()) == 3);
    // …and it added nothing: one begin() call, one line, whatever L2 did underneath it.
    REQUIRE(rig.transcript().lines.size() == 1u);
    REQUIRE(rig.transcript().lines[0].opcode == omgp::OP_PING);
}

// --- AS2 / SC-001: determinism -----------------------------------------------------------------

TEST_CASE("AS2: two runs of the same script from the same cold start produce identical "
          "transcripts [discovery][us1]") {
    const ThreeBackplanes topo;
    std::string first;
    std::string second;
    {
        Rig rig;
        topo.install(rig);
        rig.run_to_superframe(kConvergeSuperframes, byte_us());
        REQUIRE(rig.discovered_count() == 12u);
        first = rig.transcript().text();
    }
    {
        Rig rig;
        topo.install(rig);
        rig.run_to_superframe(kConvergeSuperframes, byte_us());
        REQUIRE(rig.discovered_count() == 12u);
        second = rig.transcript().text();
    }
    REQUIRE(!first.empty());
    // Whole ordered strings — not multisets, not line counts (SC-001).
    REQUIRE(first == second);
}

// --- SC-005: the same scenario at a different clock granularity ---------------------------------

TEST_CASE("SC-005: the transcript and the end state do not depend on how finely the caller "
          "advances the clock between run_superframe() calls [discovery][us1][clock-granularity]") {
    const ThreeBackplanes topo;
    // Every step divides one byte time, so the WIRE's own event instants are identical across
    // the three runs and only the caller's cadence differs — see this file's header note 2 for
    // why that is the regime this case fixes, and what it therefore does and does not establish.
    const uint64_t steps[] = {byte_us(), byte_us() / 2u, byte_us() / 5u, 1u};
    std::string reference;
    std::vector<uint8_t> reference_ids;
    for (uint64_t step : steps) {
        REQUIRE(step >= 1u);
        REQUIRE(byte_us() % step == 0u);
        Rig rig;
        topo.install(rig);
        rig.run_to_superframe(kGranularitySuperframes, step);
        INFO("clock step " << step << " us");
        REQUIRE(rig.discovered_count() == 12u);
        if (reference.empty()) {
            reference = rig.transcript().text();
            reference_ids = rig.in_use_ids();
            REQUIRE(!reference.empty());
            continue;
        }
        REQUIRE(rig.transcript().text() == reference);
        REQUIRE(rig.in_use_ids() == reference_ids);
    }
}

// --- FR-002: the status polls come first, every superframe -------------------------------------

TEST_CASE("FR-002: in every superframe each enrolled backplane's status poll precedes every "
          "discovery transaction of that superframe [discovery][us1]") {
    const ThreeBackplanes topo;
    Rig rig;
    topo.install(rig);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 12u);

    uint32_t current = 0;
    bool discovery_seen = false;
    size_t superframes_with_discovery = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.superframe != current) {
            current = e.superframe;
            discovery_seen = false;
        }
        const bool is_poll = e.opcode == omgp::OP_GET_STATUS || e.opcode == omgp::OP_BP_SLOT_MAP;
        const bool is_discovery = e.opcode == omgp::OP_IDENTIFY || e.opcode == omgp::OP_READ_DESC;
        if (is_discovery && !discovery_seen) {
            discovery_seen = true;
            ++superframes_with_discovery;
        }
        INFO("superframe " << current << " opcode " << static_cast<unsigned>(e.opcode));
        // A status poll after a discovery transaction in the SAME superframe is the failure
        // this case exists to catch.
        REQUIRE(!(is_poll && discovery_seen));
    }
    // Non-vacuous: the ordering was actually exercised in superframes that had both.
    REQUIRE(superframes_with_discovery > 0u);
}

// --- AS3: a module that never answers IDENTIFY blocks nothing and is retried --------------------

namespace {

// 3 backplanes as before plus a fourth carrying one module; twelve modules in total, of which
// eleven answer. The fourth backplane is the variable: `unanswering` makes it answer
// ERR_UNKNOWN_TARGET for its one slot, for ever (see this file's header note 1).
struct FourBackplanes {
    Descriptor a = make_descriptor(0x2001, 1, 1, omgp::MODULE_TYPE_CODES[0], 2u * kDescChunkMax);
    // #1257: b, c and d were one chunk shorter (kDescChunkMax, + 7, - 5) before every fixture
    // carried protocol-l3 §4.1's required records, which do not fit in one chunk. One chunk is
    // added to each, so the mix (an exact multiple, one past a multiple, one short of one) is kept.
    Descriptor b = make_descriptor(0x2002, 1, 2, omgp::MODULE_TYPE_CODES[1], 2u * kDescChunkMax);
    Descriptor c =
        make_descriptor(0x2003, 2, 1, omgp::MODULE_TYPE_CODES[2], 2u * kDescChunkMax + 7u);
    Descriptor d =
        make_descriptor(0x2004, 2, 2, omgp::MODULE_TYPE_CODES[3], 2u * kDescChunkMax - 5u);

    void install(Rig& rig, bool unanswering) const {
        rig.install(
            BackplaneScript{0x01, 4, 0b1111u, omgp::MODULE_TYPE_CODES[0], &a, false, false});
        rig.install(
            BackplaneScript{0x02, 4, 0b1111u, omgp::MODULE_TYPE_CODES[1], &b, false, false});
        rig.install(BackplaneScript{0x03, 3, 0b111u, omgp::MODULE_TYPE_CODES[2], &c, false, false});
        rig.install(BackplaneScript{0x04, 1, 0b1u, omgp::MODULE_TYPE_CODES[3],
                                    unanswering ? nullptr : &d, unanswering, false});
    }
};

} // namespace

TEST_CASE("AS3: a slot whose module never answers IDENTIFY blocks no other slot or backplane, "
          "and is retried rather than abandoned [discovery][us1]") {
    const FourBackplanes topo;

    // The control: the same rig with every module answering. Its convergence point is the bound
    // the unanswering rig's own eleven must also meet — "the same bounded superframe count".
    uint32_t control_superframe = 0;
    {
        Rig rig;
        topo.install(rig, false);
        rig.run_to_superframe(kStallHorizonSuperframes, byte_us());
        REQUIRE(rig.discovered_count() == 12u);
        control_superframe = rig.transcript().last_superframe();
        REQUIRE(control_superframe > 0u);
    }

    Rig rig;
    topo.install(rig, true);
    rig.run_to_superframe(kStallHorizonSuperframes, byte_us());

    // Twelve slots occupied, twelve ids assigned: the unanswering module is not skipped at
    // assignment time — its slot is occupied and FR-009 gives it an id.
    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 12u);
    // Eleven reach Discovered; the twelfth stays Identifying (data-model.md §2: IDENTIFY in
    // flight or unanswered).
    REQUIRE(rig.discovered_count() == 11u);
    uint8_t stuck = 0;
    for (uint8_t id : ids) {
        if (rig.engine().discovery_state(id) != DiscoveryState::Discovered) {
            REQUIRE(stuck == 0); // exactly one, not "at least one"
            REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Identifying);
            stuck = id;
        }
    }
    REQUIRE(stuck != 0);
    // It belongs to the fourth backplane, which is the one scripted to answer for it.
    // (Established from the transcript rather than from a new accessor: every IDENTIFY line for
    // this id names the backplane the engine addressed it through.)
    size_t attempts = 0;
    uint32_t first_sf = 0;
    uint32_t last_sf = 0;
    for (const TranscriptEntry& e : rig.transcript().lines) {
        if (e.opcode != omgp::OP_IDENTIFY || e.node_id != stuck)
            continue;
        REQUIRE(e.dst == 0x04);
        if (attempts == 0)
            first_sf = e.superframe;
        last_sf = e.superframe;
        ++attempts;
    }
    // Retried, not abandoned: two or more attempts, at DISTINCT superframes.
    REQUIRE(attempts >= 2u);
    REQUIRE(last_sf > first_sf);
    // And the id is never released while its slot stays occupied (FR-009).
    REQUIRE(rig.engine().node_in_use(stuck));

    // The other eleven were not held up: this rig ran at least as far as the control did, and
    // by that point every one of them is Discovered. A scheduler that let the unanswering
    // module's retries take the demand slot its siblings needed would leave some of them short.
    REQUIRE(rig.transcript().last_superframe() >= control_superframe);
    for (uint8_t id : ids) {
        if (id == stuck)
            continue;
        REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    }
}

TEST_CASE("AS3: a backplane that goes silent at the trunk level holds up no other backplane's "
          "discovery, and the run still terminates [discovery][us1]") {
    const ThreeBackplanes topo;
    Rig rig;
    topo.install(rig);
    // The third backplane answers nothing at all — a genuine trunk-level timeout on every
    // transaction (trunk §3's T_resp, §7's two retries), not an answer this engine can read.
    rig.install(BackplaneScript{0x03, 0, 0, omgp::MODULE_TYPE_CODES[2], nullptr, false, true});

    rig.run_to_superframe(kConvergeSuperframes, byte_us());

    // The eight modules behind the two live backplanes are fully discovered, and no id was
    // assigned behind the silent one (it never answered a BP_SLOT_MAP, so it reported no slots).
    REQUIRE(rig.in_use_ids().size() == 8u);
    REQUIRE(rig.discovered_count() == 8u);
    REQUIRE(rig.engine().backplane_enrolled(0x01));
    REQUIRE(rig.engine().backplane_enrolled(0x02));
    REQUIRE(!rig.engine().backplane_enrolled(0x03));
}

// --- #1341: an unknown module type is an ANSWER, not a silence ----------------------------------

TEST_CASE("#1341: a node whose IDENTIFY answer carries a module_type this build does not know "
          "leaves Identifying on that answer and is discovered [discovery][us1]") {
    // protocol-l3 §4.2 "Unallocated enum codes" (maintainer ruling 2026-12-22,
    // docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core backlog", item 16): "The IDENTIFY
    // response stays readable". An answer that does not decode leaves the node Identifying,
    // retried for ever (AS3 above) — right for a module that says nothing, wrong for this one.
    constexpr uint8_t kFutureType = 0x7F;
    for (uint8_t code : omgp::MODULE_TYPE_CODES) {
        REQUIRE(code != kFutureType);
    }
    const Descriptor desc = make_descriptor(0x7F01, 1, 1, kFutureType, 2u * kDescChunkMax);
    Rig rig;
    rig.install(BackplaneScript{0x01, 1, 0b1u, kFutureType, &desc, false, false});
    rig.run_to_superframe(kConvergeSuperframes, byte_us());

    const uint8_t id = omgp::ADDR_module_min;
    REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    // Recorded verbatim, not mapped to a known class.
    REQUIRE(omgp::core::CoreEngineTestSeam::node(rig.engine(), id).module_type == kFutureType);
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, id) == 1u);
    REQUIRE(rig.transcript().count_for(omgp::OP_READ_DESC, id) == 2u);

    // Not re-IDENTIFYed on later superframes, and reported once.
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes, byte_us());
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, id) == 1u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 0u);
}

TEST_CASE("#1341: an unknown module_type is still a component of the descriptor cache key "
          "[discovery][us1]") {
    // spec FR-008. Two modules serving the SAME bytes (so the same desc_len and desc_crc), whose
    // IDENTIFY answers differ in module_type alone, do not share an entry: each reads its own.
    constexpr uint8_t kFutureType = 0x7F;
    const Descriptor desc = make_descriptor(0x7F02, 1, 1, kFutureType, 2u * kDescChunkMax);
    const uint16_t len = static_cast<uint16_t>(desc.bytes.size());
    for (uint8_t other : {omgp::MODULE_TYPE_CODES[0], uint8_t{0x80}, kFutureType}) {
        INFO("the other module's type " << static_cast<int>(other));
        Rig rig;
        rig.install(BackplaneScript{0x01, 1, 0b1u, kFutureType, &desc, false, false});
        rig.install(BackplaneScript{0x02, 1, 0b1u, other, &desc, false, false});
        rig.run_to_superframe(kConvergeSuperframes, byte_us());
        REQUIRE(rig.discovered_count() == 2u);

        using Seam = omgp::core::CoreEngineTestSeam;
        const auto* a = Seam::find(rig.engine(), kFutureType, len, desc.crc);
        const auto* b = Seam::find(rig.engine(), other, len, desc.crc);
        REQUIRE(a != nullptr);
        REQUIRE(b != nullptr);
        // The third value is the control: with the types equal, one entry and one read serve both.
        const bool same_key = other == kFutureType;
        REQUIRE((a == b) == same_key);
        REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) == (same_key ? 2u : 4u));
    }
}

// --- AS4: a backplane attached after cold boot --------------------------------------------------

TEST_CASE("AS4: a backplane attached after cold boot is enrolled within 15 superframes and its "
          "slots discovered, without re-running the already-enrolled ones [discovery][us1]") {
    const ThreeBackplanes topo;
    Descriptor late = make_descriptor(0x3001, 3, 1, omgp::MODULE_TYPE_CODES[3], 2u * kDescChunkMax);
    Rig rig;
    topo.install(rig);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 12u);

    const std::vector<uint8_t> original = rig.in_use_ids();
    const size_t identify_before = rig.transcript().count(omgp::OP_IDENTIFY);
    const size_t read_desc_before = rig.transcript().count(omgp::OP_READ_DESC);
    const uint32_t attached_at = rig.transcript().last_superframe();

    // The fourth backplane becomes answerable. Nothing else about the rig changes.
    rig.install(BackplaneScript{0x04, 2, 0b11u, omgp::MODULE_TYPE_CODES[3], &late, false, false});

    // spec FR-003: the enrolment rotation reaches it within 15 superframes of its becoming
    // answerable — there are 15 backplane addresses and one probe per superframe, so 15 is the
    // whole rotation. (FR-003 bounds ENROLMENT; discovering its slots then follows on the
    // ordinary schedule, which is what AS4 itself says: "when the next enrolment probes reach
    // it ... discovered the same way a cold-boot backplane is".)
    rig.run_to_superframe(attached_at + 15u, byte_us());
    REQUIRE(rig.engine().backplane_enrolled(0x04));

    rig.run_to_superframe(attached_at + 15u + kConvergeSuperframes, byte_us());
    REQUIRE(rig.in_use_ids().size() == 14u);
    REQUIRE(rig.discovered_count() == 14u);

    // The twelve that were already Discovered kept their ids and were not re-identified or
    // re-read: exactly two more IDENTIFYs, and READ_DESC only for the new descriptor.
    for (uint8_t id : original) {
        REQUIRE(rig.engine().node_in_use(id));
        REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    }
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) == identify_before + 2u);
    const size_t want_chunks = (late.bytes.size() + kDescChunkMax - 1u) / kDescChunkMax;
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) == read_desc_before + want_chunks);
    for (size_t i = 0; i < rig.transcript().lines.size(); ++i) {
        const TranscriptEntry& e = rig.transcript().lines[i];
        if (e.superframe <= attached_at)
            continue;
        if (e.opcode != omgp::OP_IDENTIFY && e.opcode != omgp::OP_READ_DESC)
            continue;
        INFO("post-attachment discovery traffic at superframe " << e.superframe);
        REQUIRE(e.dst == 0x04); // never to an already-discovered node's backplane
    }
}

// --- FR-021: presence outcomes are QUEUED by the scheduler, never delivered by it ---------------

TEST_CASE("FR-021: NodeDiscovered and NodeRemoved are observed only through drain_callbacks() "
          "[discovery][us1]") {
    Descriptor desc = make_descriptor(0x4001, 1, 1, omgp::MODULE_TYPE_CODES[0],
                                      2u * kDescChunkMax + 3u); // #1257: was kDescChunkMax + 3
    const BackplaneScript bp{0x01, 2, 0b11u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    Rig rig;
    rig.install(bp);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 2u);

    // However many superframes have run, the application has not been called once.
    REQUIRE(rig.recorder().calls == 0u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().calls >= 2u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 2u);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 0u);

    // One slot empties. The `changed` bit is set for it too, but the reconciliation is against
    // absolute `occupied` (ruled 2026-09-22, docs/OPEN-QUESTIONS.md) — this case asserts the
    // OUTCOME, which both readings agree on.
    const unsigned calls_before = rig.recorder().calls;
    rig.reoccupy(bp, 0b01u, 0b10u);
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes, byte_us());

    REQUIRE(rig.recorder().calls == calls_before); // still nothing delivered by the scheduler
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 1u);
    REQUIRE(rig.in_use_ids().size() == 1u);
    // FR-009: the surviving slot's id is untouched by its neighbour's removal.
    REQUIRE(rig.engine().node_in_use(omgp::ADDR_module_min));
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) == DiscoveryState::Discovered);
}

// --- CLAUDE.md rule 7: a hostile or malformed slot map is survived, not followed ----------------

namespace {

// A BP_SLOT_MAP response built by hand rather than by the codec, so the engine's own bound can
// be exercised independently of l3::decode_bp_slot_map_resp's (which refuses an over-cap
// slot_count outright, l3/l3_payload.cpp — so the wire path cannot deliver one and this is
// reachable only by calling reconcile_slot_map() directly, as contracts/core-cpp.md allows).
omgp::l3::BpSlotMapResp raw_slot_map(uint8_t slot_count, const uint8_t* occupied,
                                     const uint8_t* changed, uint8_t bitmap_len) {
    omgp::l3::BpSlotMapResp r{};
    r.slot_count = slot_count;
    r.occupied.data = occupied;
    r.occupied.len = bitmap_len;
    r.changed.data = changed;
    r.changed.len = bitmap_len;
    return r;
}

} // namespace

TEST_CASE("rule 7: a slot map over LIMIT_bp_slot_map_max_slots, or with bits set past its own "
          "slot_count, leaves the engine running and every other slot unaffected "
          "[discovery][us1][robustness]") {
    Descriptor desc = make_descriptor(0x5001, 1, 1, omgp::MODULE_TYPE_CODES[0],
                                      2u * kDescChunkMax + 3u); // #1257: was kDescChunkMax + 3
    const BackplaneScript bp{0x01, 2, 0b11u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    Rig rig;
    rig.install(bp);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 2u);
    const std::vector<uint8_t> before = rig.in_use_ids();

    SECTION("a slot_count above the wire cap is clamped, not followed") {
        // Every bitmap byte set, but a bitmap far shorter than the claimed slot_count implies:
        // an engine that trusted slot_count would read past `occupied` and write past
        // node_id_by_slot. Under the native ASan/UBSan build either is a finding, not a pass.
        uint8_t bits[4];
        for (uint8_t& b : bits)
            b = 0xFF;
        const omgp::l3::BpSlotMapResp hostile = raw_slot_map(0xFF, bits, bits, sizeof bits);
        rig.engine().reconcile_slot_map(0x02, hostile, rig.now_us());
        // Address 0x02 is not a backplane this rig has, but it is a legal backplane address, so
        // the response is reconciled: of the 32 slots the bitmaps DO cover, as many get ids as one
        // backplane may have (#1558), and the 223 slots they do not are read as unoccupied rather
        // than overrun.
        REQUIRE(rig.in_use_ids().size() == before.size() + omgp::LIMIT_max_slots_per_backplane);
    }

    SECTION("bits set at or past slot_count are ignored") {
        uint8_t bits[1];
        bits[0] = 0xFF; // slots 0..7 claimed occupied, but slot_count says there are only 3
        const omgp::l3::BpSlotMapResp padded = raw_slot_map(3, bits, bits, sizeof bits);
        rig.engine().reconcile_slot_map(0x03, padded, rig.now_us());
        REQUIRE(rig.in_use_ids().size() == before.size() + 3u);
    }

    SECTION("an address that is not a backplane names no record at all") {
        uint8_t bits[1];
        bits[0] = 0xFF;
        const omgp::l3::BpSlotMapResp anywhere = raw_slot_map(4, bits, bits, sizeof bits);
        rig.engine().reconcile_slot_map(omgp::ADDR_host, anywhere, rig.now_us());
        rig.engine().reconcile_slot_map(omgp::ADDR_module_min, anywhere, rig.now_us());
        rig.engine().reconcile_slot_map(0xFF, anywhere, rig.now_us());
        REQUIRE(rig.in_use_ids() == before);
    }

    // Whatever the section did, the engine is still running: the original two nodes keep their
    // ids and their state, and further superframes still poll and probe.
    for (uint8_t id : before) {
        REQUIRE(rig.engine().node_in_use(id));
        REQUIRE(rig.engine().discovery_state(id) == DiscoveryState::Discovered);
    }
    const size_t lines = rig.transcript().lines.size();
    rig.run_to_superframe(rig.transcript().last_superframe() + 3u, byte_us());
    REQUIRE(rig.transcript().lines.size() > lines);
}

TEST_CASE("a descriptor read whose reader's slot empties mid-read is taken over by another node "
          "waiting on the same descriptor, not stranded [discovery][us1][robustness]") {
    // Six chunks, so the read spans several superframes and the slot can be emptied while it is
    // genuinely in progress rather than in a race with its completion.
    Descriptor desc = make_descriptor(0x6001, 1, 1, omgp::MODULE_TYPE_CODES[0], 6u * kDescChunkMax);
    const BackplaneScript bp{0x01, 2, 0b11u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    Rig rig;
    rig.install(bp);

    // Run only as far as the first READ_DESC: the lower of the two ids is reading, and the
    // other has not been identified yet (descriptor chunks outrank the IDENTIFY scan).
    rig.run_until(
        [&] {
            return rig.transcript().count(omgp::OP_READ_DESC) > 0u &&
                   rig.transcript().count(omgp::OP_READ_DESC) < 6u;
        },
        kConvergeSuperframes, byte_us());
    REQUIRE(rig.engine().node_in_use(omgp::ADDR_module_min));
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) ==
            DiscoveryState::ReadingDescriptor);

    // Slot 0 empties under the reader (spec FR-010).
    rig.reoccupy(bp, 0b10u, 0b01u);
    rig.run_to_superframe(rig.transcript().last_superframe() + kConvergeSuperframes, byte_us());

    // The surviving slot's module is fully discovered: the descriptor it was waiting on was
    // taken over and finished rather than left half-read for ever.
    REQUIRE(rig.in_use_ids().size() == 1u);
    const uint8_t survivor = rig.in_use_ids().front();
    REQUIRE(rig.engine().discovery_state(survivor) == DiscoveryState::Discovered);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 1u);
}

TEST_CASE("R-06: the node-id pool is never wrapped onto a live id — exhaustion is reported for "
          "the slot instead [discovery][us1][robustness]") {
    Rig rig;
    // Eight backplanes of 16 slots, the most one of them is given ids for (#1558), is 128 occupied
    // slots against a pool of ADDR_module_max - ADDR_module_min + 1 = 112 ids, so the last sixteen
    // find none.
    constexpr uint8_t kSlots = static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
    uint8_t bits[(kSlots + 7) / 8];
    for (uint8_t& b : bits)
        b = 0xFF;
    const omgp::l3::BpSlotMapResp full = raw_slot_map(kSlots, bits, bits, sizeof bits);
    for (uint8_t addr = 0x01; addr <= 0x08; ++addr) {
        rig.engine().reconcile_slot_map(addr, full, 0);
    }
    const size_t pool = static_cast<size_t>(omgp::ADDR_module_max) -
                        static_cast<size_t>(omgp::ADDR_module_min) + 1u;
    REQUIRE(rig.in_use_ids().size() == pool);
    for (uint8_t id : rig.in_use_ids()) {
        REQUIRE(id >= omgp::ADDR_module_min);
        REQUIRE(id <= omgp::ADDR_module_max);
    }
    REQUIRE(rig.recorder().calls == 0u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == 8u * kSlots - pool);
}

// --- AS3, the case the highest-id rig cannot show: the unanswering module holds the LOWEST id ---

TEST_CASE("AS3: an unanswering module at the LOWEST node id blocks no other slot either — the "
          "IDENTIFY scan does not starve on it [discovery][us1]") {
    // AS3's own rig above puts the unanswering module on the LAST backplane, so it holds the
    // highest node id and the scan reaches every other node before it. That arrangement cannot
    // observe the failure mode this case is for: a node stays in Identifying until it answers
    // with an identity, so a scan that always restarted at ADDR_module_min would hand every
    // demand slot of every superframe to the lowest such id and never identify anyone else.
    // Backplane 0x01 is reconciled first, so its one unanswering slot takes ADDR_module_min and
    // the four honest modules on 0x02 take the ids above it.
    Descriptor honest =
        make_descriptor(0x8001, 1, 1, omgp::MODULE_TYPE_CODES[0], 2u * kDescChunkMax);
    Rig rig;
    rig.install(BackplaneScript{0x01, 1, 0b1u, omgp::MODULE_TYPE_CODES[3], nullptr, true, false});
    rig.install(
        BackplaneScript{0x02, 4, 0b1111u, omgp::MODULE_TYPE_CODES[0], &honest, false, false});
    rig.run_to_superframe(kStallHorizonSuperframes, byte_us());

    REQUIRE(rig.in_use_ids().size() == 5u);
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) == DiscoveryState::Identifying);
    // The four behind it are fully discovered, and each was reported once.
    REQUIRE(rig.discovered_count() == 4u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 4u);
    // The unanswering one is still retried rather than abandoned (AS3's other half).
    const size_t identifies = rig.transcript().count(omgp::OP_IDENTIFY);
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes, byte_us());
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) > identifies);
    REQUIRE(rig.discovered_count() == 4u); // and nothing regresses while it is retried
}

// --- R-06: a STANDING id shortage is reported once per transition, not once per sweep ----------

TEST_CASE("R-06: a standing node-id shortage is reported once per slot, and the presence events "
          "behind it are still delivered [discovery][us1][robustness]") {
    // The condition R-06's exhaustion outcome reports is a STANDING one: an over-full rig
    // re-reports the same occupancy on every BP_SLOT_MAP, for as long as it stays over-full. The
    // notice must therefore be edge-triggered — data-model.md §8a's pending ring holds
    // LIMIT_max_nodes items and is drop-NEWEST, so one notice per unassignable slot per sweep
    // would fill it with repeats of one unchanged condition and then refuse the NodeRemoved /
    // NodeDiscovered behind them (spec FR-017's presence reporting would stop for good).
    //
    // Two backplanes with more occupied slots than one of them is given ids for (#1558),
    // reconciled directly (the wire path cannot carry a 232-slot map — see raw_slot_map's note).
    // The first is over by exactly what §8a's ring takes of a kind that is not reserved, so one
    // sweep's notices all fit; the second claims the protocol's own slot cap.
    Rig rig;
    uint8_t all_occupied[(omgp::LIMIT_bp_slot_map_max_slots + 7) / 8];
    for (uint8_t& b : all_occupied)
        b = 0xFF;
    const omgp::l3::BpSlotMapResp full =
        raw_slot_map(static_cast<uint8_t>(omgp::LIMIT_bp_slot_map_max_slots), all_occupied,
                     all_occupied, static_cast<uint8_t>(sizeof all_occupied));
    const size_t cap = omgp::LIMIT_max_slots_per_backplane;
    const size_t unassignable = omgp::LIMIT_max_nodes - omgp::core::kLifecycleReserveSlots;
    const uint8_t first_slots = static_cast<uint8_t>(cap + unassignable);
    const omgp::l3::BpSlotMapResp first_map = raw_slot_map(
        first_slots, all_occupied, all_occupied, static_cast<uint8_t>(sizeof all_occupied));

    // Sweep 1: ids go to the first `cap` slots; every slot after that transitions into the
    // shortage, and each is reported exactly once.
    rig.engine().reconcile_slot_map(0x01, first_map, 0);
    rig.engine().drain_callbacks();
    REQUIRE(rig.in_use_ids().size() == cap);
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == unassignable);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);

    // Sweeps 2 and 3: the SAME occupancy, nothing changed. Not one further notice — and with the
    // ring no longer re-flooded, nothing is dropped.
    for (uint64_t now = 1; now <= 2; ++now) {
        rig.engine().reconcile_slot_map(0x01, first_map, now);
    }
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == unassignable);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);

    // A second over-full backplane: 232 more slots, 216 of them unassignable, each its own first
    // transition. 216 is MORE than §8a's ring holds (LIMIT_max_nodes == 128), so this one sweep
    // cannot deliver them all — the drop-newest ring refuses the tail of them.
    //
    // What must NOT happen then: a slot whose notice the ring REFUSED counting as reported. The
    // dedupe bit records "the application has been told", so it may only be set when the enqueue
    // actually succeeded; set unconditionally, the refused slots are silent for ever, even while
    // the shortage stands and the application drains every superframe. Edge-triggering dedupes
    // what was DELIVERED, never what was dropped.
    rig.engine().reconcile_slot_map(0x02, full, 3);
    rig.engine().drain_callbacks();
    const size_t reported_after_second = rig.recorder().count(LifecycleKind::NodeIdPoolExhausted);
    REQUIRE(reported_after_second > unassignable);
    REQUIRE(reported_after_second < unassignable + omgp::LIMIT_bp_slot_map_max_slots - cap);
    REQUIRE(rig.engine().dropped_deliveries() > 0u); // the ring turned the rest away

    // Repeat sweeps of the SAME map, each followed by a drain, re-offer exactly the refused
    // slots — so an application that keeps draining learns about every one of the 216 — and then
    // go quiet: once every slot has actually been reported, no later sweep of the unchanged map
    // adds anything. Both halves matter; the second is the one that keeps a standing shortage
    // from re-flooding the ring sweep after sweep.
    for (uint64_t now = 4; now <= 8; ++now) {
        rig.engine().reconcile_slot_map(0x02, full, now);
        rig.engine().drain_callbacks();
    }
    const size_t all_reported = rig.recorder().count(LifecycleKind::NodeIdPoolExhausted);
    REQUIRE(all_reported == unassignable + omgp::LIMIT_bp_slot_map_max_slots - cap);
    rig.engine().reconcile_slot_map(0x02, full, 9);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == all_reported);

    // The presence half still works on an over-full rig: slot 0 of 0x01 empties, and its
    // NodeRemoved is delivered rather than lost behind a re-flood of exhaustion notices.
    const uint32_t dropped_before = rig.engine().dropped_deliveries();
    uint8_t minus_slot0[sizeof all_occupied];
    for (size_t i = 0; i < sizeof minus_slot0; ++i)
        minus_slot0[i] = 0xFF;
    minus_slot0[0] = 0xFE; // slot 0 leaves; every other slot unchanged
    const omgp::l3::BpSlotMapResp gone = raw_slot_map(first_slots, minus_slot0, minus_slot0,
                                                      static_cast<uint8_t>(sizeof minus_slot0));
    rig.engine().reconcile_slot_map(0x01, gone, 10);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 1u);
    REQUIRE(rig.engine().dropped_deliveries() == dropped_before);
    // The freed id went to the lowest still-unassigned occupied slot (R-06 first fit), so both
    // backplanes stay at their cap and no id was wrapped onto a live one.
    REQUIRE(rig.in_use_ids().size() == 2u * cap);

    // Edge-triggered, not one-shot: slot 0 is re-occupied while the rig is still over-full, which
    // is a NEW transition into the shortage and is reported again.
    const size_t before_reoccupy = rig.recorder().count(LifecycleKind::NodeIdPoolExhausted);
    rig.engine().reconcile_slot_map(0x01, first_map, 11);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == before_reoccupy + 1u);
}

// --- R-09 / rule 7: the two bounds on a hostile READ_DESC answer -------------------------------

namespace {

// A backplane whose IDENTIFY advertises `advertised_len` bytes but whose READ_DESC serves from a
// LONGER blob: the engine asks for kDescChunkMax every time (begin_desc_chunk), so the final
// chunk of a descriptor whose length is not a multiple of it comes back carrying more bytes than
// the advertised length has room for. MockL3Node answers min(max_len, blob_len - offset)
// (contracts/mock-l3-node.md), which is exactly how a node over-serving its own advertised
// desc_len behaves on the wire — no change to the double is needed to express it.
struct OverServingBackplane {
    Descriptor blob;
    omgp::l3::IdentifyResp identify{};
    std::vector<L3Step> steps;

    OverServingBackplane(uint16_t advertised_len, uint8_t module_type)
        : blob(make_descriptor(0x7001, 1, 1, module_type,
                               static_cast<size_t>(advertised_len) + kDescChunkMax)) {
        identify.major = 1;
        identify.minor = 0;
        identify.module_type = module_type;
        identify.desc_len = advertised_len;
        // The CRC of exactly the bytes the advertised length covers, so the ONLY thing wrong with
        // this node is the over-long final chunk: a reader that silently truncated it would
        // compute a matching CRC over those first advertised_len bytes and credit the node with a
        // descriptor it never promised, which is what makes the bound observable at all.
        identify.desc_crc = omgp::l3::descriptor_crc(blob.bytes.data(), advertised_len);
    }

    void install(Rig& rig, uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify}));
        const uint16_t served_len = static_cast<uint16_t>(blob.bytes.size());
        steps.push_back(L3Step::of(DescChunkStep{blob.bytes.data(), served_len}));
        rig.node().set_script(addr, steps.data(), steps.size());
    }
};

} // namespace

TEST_CASE("rule 7: a READ_DESC chunk carrying more bytes than the advertised desc_len has room "
          "for is refused, and the node retried from IDENTIFY [discovery][us1][robustness]") {
    // An advertised length that is NOT a multiple of the chunk size: two chunks of kDescChunkMax
    // are asked for, the second has room for only a fraction of one, and the double serves a full
    // one from its longer blob. At desc_len == LIMIT_max_descriptor_bytes the same surplus would
    // land past DescriptorCacheEntry::blob entirely; the length here is small only so the case
    // converges quickly — the code path is the same one.
    const uint16_t advertised = static_cast<uint16_t>(kDescChunkMax + kDescChunkMax / 2u);
    REQUIRE(advertised % kDescChunkMax != 0u);
    OverServingBackplane liar(advertised, omgp::MODULE_TYPE_CODES[0]);
    // An honest backplane alongside it: a hostile answer must not cost anyone else discovery.
    // It is backplane 0x01 and the liar 0x02, so the honest modules hold the LOWER node ids.
    // The OPPOSITE arrangement — the liar at the lowest id — is the starvation case, and it is
    // covered on its own: by issue_demand()'s rotating identify_cursor_ for the IDENTIFY scan and
    // its per-node desc_stalled_superframe bound for the chunk ring, asserted by the ERR_BUSY
    // case at the end of this file. This case fixes the ids the other way round so that what it
    // measures is the refusal itself and not the scheduler's fairness.
    Descriptor honest =
        make_descriptor(0x7002, 1, 1, omgp::MODULE_TYPE_CODES[1], 2u * kDescChunkMax);
    const BackplaneScript bp1{0x01, 2, 0b11u, omgp::MODULE_TYPE_CODES[1], &honest, false, false};

    Rig rig;
    rig.install(bp1);
    liar.install(rig, 0x02, 1, 0b1u);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());

    // The liar's one module is never credited with a descriptor: it is read, refused, and retried
    // from IDENTIFY for as long as it keeps over-serving.
    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 3u); // two slots on 0x01, one on 0x02
    const uint8_t liar_id = ids.back();
    REQUIRE(rig.engine().discovery_state(liar_id) != DiscoveryState::Discovered);
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) > 3u); // retried, not abandoned
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) > 2u);

    // The honest backplane's two modules are unaffected, and the rig keeps running.
    REQUIRE(rig.discovered_count() == 2u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 2u);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);
    const size_t lines = rig.transcript().lines.size();
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes, byte_us());
    REQUIRE(rig.transcript().lines.size() > lines);
}

TEST_CASE("protocol-l3 §3.1: a READ_DESC chunk whose offset does not continue the reassembly is "
          "dropped, not written at the cursor [discovery][us1][robustness]") {
    // Amended for #161: §3.1's READ_DESC response rule (2026-09-06, #110 F8) makes an answer at an
    // offset that was not asked a MODULE FAULT that abandons the read, where this case was written
    // against "drop it and carry on". What it guards is unchanged: the forged bytes go nowhere.
    // Three chunks, so a forged answer can arrive with a real read genuinely in progress.
    Descriptor desc = make_descriptor(0x7003, 1, 1, omgp::MODULE_TYPE_CODES[0], 3u * kDescChunkMax);
    const BackplaneScript bp{0x01, 1, 0b1u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    Rig rig;
    rig.install(bp);

    // Run until a READ_DESC is outstanding: that is the state in which a lying answer could
    // arrive, and it fixes which node on_desc_chunk() attributes the forged chunk to.
    rig.run_until(
        [&] { return omgp::core::CoreEngineTestSeam::read_desc_outstanding(rig.engine()); },
        kConvergeSuperframes, byte_us());
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) ==
            DiscoveryState::ReadingDescriptor);

    // A well-formed READ_DESC response for an offset the engine is NOT at, carrying a full chunk
    // of bytes that belong nowhere in this descriptor. Encoded by the real l3/ codecs.
    uint8_t forged_bytes[kDescChunkMax];
    for (uint8_t& b : forged_bytes)
        b = 0xAA;
    omgp::l3::ReadDescResp lying{};
    lying.offset = static_cast<uint16_t>(2u * kDescChunkMax + 1u); // never a cursor value here
    lying.bytes.data = forged_bytes;
    lying.bytes.len = static_cast<uint8_t>(sizeof forged_bytes);
    uint8_t payload[omgp::LIMIT_max_l3_payload];
    size_t payload_len = 0;
    REQUIRE(omgp::l3::encode_read_desc_resp(lying, payload, sizeof payload, payload_len) ==
            omgp::l3::Status::Ok);
    // protocol-l3 §3's five-byte header, as a RESPONSE (FLAG_response set), then the payload —
    // exactly the layout link::Master would have handed up.
    omgp::l3::Header hdr{};
    hdr.opcode = omgp::OP_READ_DESC;
    hdr.node_id = omgp::ADDR_module_min;
    hdr.seq = 0;
    hdr.flags = omgp::FLAG_response;
    hdr.payload_len = static_cast<uint8_t>(payload_len);
    uint8_t message[omgp::LIMIT_max_l3_message];
    size_t message_len = 0;
    REQUIRE(omgp::l3::encode_header(hdr, message, sizeof message, message_len) ==
            omgp::l3::Status::Ok);
    for (size_t i = 0; i < payload_len; ++i) {
        message[message_len + i] = payload[i];
    }
    message_len += payload_len;
    omgp::link::MasterEvent forged{};
    forged.kind = omgp::link::MasterEvent::Answered;
    forged.response.payload = message;
    forged.response.len = static_cast<uint8_t>(message_len);
    omgp::core::CoreEngineTestSeam::deliver_desc_chunk(rig.engine(), forged, rig.now_us());

    // protocol-l3 §3.1 (#161): a module fault. The read is abandoned at once, before any byte of
    // the forged chunk could be written, and the node goes back to IDENTIFY.
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) == DiscoveryState::Identifying);
    // The forged bytes went nowhere: the read is made again and completes, and the reassembled
    // blob matches the desc_crc IDENTIFY advertised — the engine's own oracle for "these are the
    // right bytes in the right order". Exactly ONE more IDENTIFY: the abandoned read, not a CRC
    // failure on a blob the forged chunk had polluted (which would cost a third).
    rig.run_to_superframe(rig.transcript().last_superframe() + kConvergeSuperframes, byte_us());
    REQUIRE(rig.engine().discovery_state(omgp::ADDR_module_min) == DiscoveryState::Discovered);
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) == 2u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
}

// --- trunk §8 / AS3: a REFUSED READ_DESC must not starve the rest of the rig --------------------

namespace {

// A backplane that identifies its one module honestly and then answers ERR_BUSY to every
// READ_DESC, for ever. This is not a hostile shape: trunk §8 MANDATES that answer ("MUST begin
// its response within T_turn ... with the module's reply if it is ready, otherwise ERR_BUSY",
// "MUST NOT stall the trunk") and it is CLAUDE.md rule 6's own prescription for a bridge whose
// module bus is not ready, while trunk §10.5 records that a persistent busy is unbounded at L2.
// With no DescChunkStep of its own in the script, the ErrorStep is the wildcard every READ_DESC
// falls back to once the enrolment PING has consumed it (contracts/mock-l3-node.md).
struct BusyDescBackplane {
    Descriptor blob;
    omgp::l3::IdentifyResp identify{};
    std::vector<L3Step> steps;

    explicit BusyDescBackplane(uint8_t module_type)
        : blob(make_descriptor(0x9001, 1, 1, module_type, 2u * kDescChunkMax)) {
        identify = identify_for(blob, module_type);
    }

    void install(Rig& rig, uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify}));
        steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY}));
        rig.node().set_script(addr, steps.data(), steps.size());
    }
};

} // namespace

TEST_CASE("trunk §8: a backplane answering ERR_BUSY to every READ_DESC blocks no other slot's "
          "discovery [discovery][us1][robustness]") {
    // User Story 1 AS3: a slot whose module does not answer "does not block the discovery of any
    // other slot or backplane". An ERROR answer to a descriptor chunk is RE-QUEUED for the same
    // offset (READ_DESC is idempotent, CLAUDE.md rule 2) — so without a per-superframe bound on
    // that retry, one permanently-busy node keeps issue_demand()'s chunk ring non-empty for ever;
    // the ring is drained BEFORE the IDENTIFY scan, so the scan's own rotation cursor is never
    // reached at all. Measured before the bound existed: 893 READ_DESC to the busy backplane in
    // 301 superframes, 0 IDENTIFY to the honest one, 0 of 4 honest modules discovered.
    //
    // The busy backplane holds the LOWER trunk address and so the LOWER node id, deliberately:
    // that is the arrangement in which a head-of-queue monopoly is observable at all.
    BusyDescBackplane busy(omgp::MODULE_TYPE_CODES[0]);
    Descriptor honest =
        make_descriptor(0x9002, 1, 1, omgp::MODULE_TYPE_CODES[1], 2u * kDescChunkMax);
    const BackplaneScript bp2{0x02, 4, 0b1111u, omgp::MODULE_TYPE_CODES[1], &honest, false, false};

    Rig rig;
    busy.install(rig, 0x01, 1, 0b1u);
    rig.install(bp2);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());

    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 5u); // one slot on 0x01, four on 0x02
    // The four honest modules are discovered, and their lifecycle events are delivered.
    REQUIRE(rig.discovered_count() == 4u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 4u);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);

    // The busy node itself is neither discovered nor abandoned: it keeps being asked, which is
    // AS3's "retried, not abandoned", and the honest backplane's own traffic happened alongside
    // that retrying rather than behind it.
    const uint8_t busy_id = ids.front();
    REQUIRE(rig.engine().discovery_state(busy_id) != DiscoveryState::Discovered);
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) > 2u);

    // And it stays that way: the busy node does not take the whole demand budget of every later
    // superframe either, so the rig keeps running and nothing already discovered regresses.
    const size_t lines = rig.transcript().lines.size();
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes, byte_us());
    REQUIRE(rig.transcript().lines.size() > lines);
    REQUIRE(rig.discovered_count() == 4u);
}

// --- the same two starvations TOGETHER: a stalled read AND a slot that never answers IDENTIFY ---

namespace {

// Identifies its one module honestly, answers ERR_BUSY to the FIRST READ_DESC only (trunk §8's
// mandated answer for a bridge whose module bus is not ready), then serves the descriptor
// honestly for ever. Two ErrorSteps because the enrolment PING — OpClass::Other, with no step of
// its own — consumes the first wildcard it reaches (contracts/mock-l3-node.md); the second is
// the one refused chunk, and the DescChunkStep behind it is the Desc class's steady state from
// then on. A single transient ERR_BUSY is the cheapest possible fault, so a module lost to one
// is a module lost to nothing at all.
struct BrieflyBusyBackplane {
    Descriptor blob;
    omgp::l3::IdentifyResp identify{};
    std::vector<L3Step> steps;

    explicit BrieflyBusyBackplane(uint8_t module_type)
        : blob(make_descriptor(0x9003, 1, 1, module_type, 2u * kDescChunkMax)) {
        identify = identify_for(blob, module_type);
    }

    void install(Rig& rig, uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify}));
        steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY}));
        steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY}));
        steps.push_back(desc_step(blob));
        rig.node().set_script(addr, steps.data(), steps.size());
    }
};

} // namespace

TEST_CASE("AS3: a stalled READ_DESC is still retried while another slot never answers IDENTIFY "
          "[discovery][us1][robustness]") {
    // The two deprioritisations of this file have to hold in BOTH directions at once, and each
    // of the two cases above exercises only one of them: the ERR_BUSY case has no node that stays
    // Identifying, and the AS3 case has no stalled descriptor read. Put both faults in one rig and
    // the question becomes whether a pass that runs AFTER the IDENTIFY scan runs at all — the scan
    // never runs out of candidates, because a module that does not answer is RETRIED and stays in
    // Identifying for ever (User Story 1 AS3), so "after the scan" would mean "never".
    BusyDescBackplane busy(omgp::MODULE_TYPE_CODES[0]);
    Descriptor honest =
        make_descriptor(0x9004, 1, 1, omgp::MODULE_TYPE_CODES[1], 2u * kDescChunkMax);

    Rig rig;
    busy.install(rig, 0x01, 1, 0b1u);
    rig.install(
        BackplaneScript{0x02, 4, 0b1111u, omgp::MODULE_TYPE_CODES[1], &honest, false, false});
    // trunk §8's ERR_UNKNOWN_TARGET slot: occupied, given an id (FR-009), never identified.
    rig.install(BackplaneScript{0x03, 1, 0b1u, omgp::MODULE_TYPE_CODES[2], nullptr, true, false});
    rig.run_to_superframe(kStallHorizonSuperframes, byte_us());

    REQUIRE(rig.in_use_ids().size() == 6u); // 1 busy + 4 honest + 1 unanswering
    REQUIRE(rig.discovered_count() == 4u);

    const size_t reads_before = rig.transcript().count(omgp::OP_READ_DESC);
    const size_t identifies_before = rig.transcript().count(omgp::OP_IDENTIFY);
    // Amended for #157: the busy module is now BACKED OFF (trunk §7's ERR_BUSY budget) for up to
    // TRUNK_busy_backoff_ceiling_ms at a time, so a window of kSettleSuperframes alone can fall
    // wholly inside one back-off interval. The window is lengthened by one ceiling's worth of
    // superframes; the assertions below are unchanged — the refused read is still retried, at
    // the back-off's pace rather than every superframe.
    const uint32_t ceiling_superframes =
        static_cast<uint32_t>((static_cast<uint64_t>(omgp::TRUNK_busy_backoff_ceiling_ms) * 1000u) /
                              omgp::TRUNK_T_poll_us);
    rig.run_to_superframe(rig.transcript().last_superframe() + kSettleSuperframes +
                              ceiling_superframes + 1u,
                          byte_us());

    // AS3 in both directions, over the SAME stretch of superframes: the refused read keeps being
    // attempted, and the unidentified slot keeps being asked. Neither fault silences the other.
    REQUIRE(rig.transcript().count(omgp::OP_READ_DESC) > reads_before);
    REQUIRE(rig.transcript().count(omgp::OP_IDENTIFY) > identifies_before);
    REQUIRE(rig.discovered_count() == 4u);
}

namespace {

// Serves the FIRST chunk of its descriptor honestly and then goes busy for a stretch — ERR_BUSY to
// whatever it is asked next, which trunk §8 allows a bridge for any request it cannot serve yet —
// before answering honestly again. Partial progress before the refusals is the whole point: it is
// the state in which this node's cache entry holds bytes that a reclaim would DESTROY, and a
// stretch of refusals rather than one keeps the node stalled — its ring item dropped by
// issue_demand() — across enough superframes that the parity alternation is certain to give
// scan_identify() a turn while it is in that state.
// ErrorStep is a WILDCARD (contracts/mock-l3-node.md): the steps below are consumed in script
// order by whichever class asks next, so the enrolment PING takes the first and this backplane's
// own status and slot-map polls take some of the rest. Only two of them reach the descriptor read,
// which is why the stretch is six and not two.
struct StallsMidReadBackplane {
    Descriptor blob;
    omgp::l3::IdentifyResp identify{};
    std::vector<L3Step> steps;

    explicit StallsMidReadBackplane(uint8_t module_type)
        : blob(make_descriptor(0x9005, 1, 1, module_type, 3u * kDescChunkMax)) {
        identify = identify_for(blob, module_type);
    }

    void install(Rig& rig, uint8_t addr, uint8_t slot_count, uint32_t occupied) {
        steps.clear();
        steps.push_back(L3Step::of(SlotMapStep{slot_count, occupied, occupied}));
        steps.push_back(L3Step::of(StatusStep{ready_status()}));
        steps.push_back(L3Step::of(IdentifyStep{identify}));
        steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY})); // the enrolment PING's
        steps.push_back(desc_step(blob));                       // chunk 0, honestly
        for (int i = 0; i < 6; ++i) {
            steps.push_back(L3Step::of(ErrorStep{omgp::ERR_BUSY})); // stalled, and stays stalled
        }
        steps.push_back(desc_step(blob)); // then honest for ever
        rig.node().set_script(addr, steps.data(), steps.size());
    }
};

} // namespace

TEST_CASE("data-model.md §5: a module identifying on another backplane does not take the cache "
          "entry a stalled read is still filling [discovery][us1][robustness]") {
    // A stalled descriptor read is the ONE state in which this engine holds an incomplete cache
    // entry with no chunk queued for it: issue_demand() drops a stalled node's ring item, so the
    // ring goes empty and scan_identify() runs — while the stalled node's entry still holds every
    // byte it has read. If claim_descriptor() treats that entry as reusable, the next module with a
    // DIFFERENT descriptor key takes it, and the stalled node loses its reassembly buffer: its
    // retry finds no entry for its key and sends it back to IDENTIFY (core_engine.cpp's
    // resume_desc_read), so its read restarts from offset 0 rather than resuming. That contradicts
    // what this engine claims of a stalled read in core/core_types.hpp — "resumed at the bytes its
    // cache entry already holds" — and it is a module losing work to another backplane's arrival,
    // which User Story 1 AS3 forbids in that direction too.
    //
    // The second module's type is DIFFERENT deliberately: a same-key IDENTIFY never reaches
    // claim_descriptor() at all (on_identify() finds the entry and waits on it), which is why every
    // other rig in this file — like-for-like modules per backplane — cannot observe this.
    StallsMidReadBackplane stalls(omgp::MODULE_TYPE_CODES[0]);
    Descriptor other =
        make_descriptor(0x9006, 1, 1, omgp::MODULE_TYPE_CODES[1], 2u * kDescChunkMax);

    Rig rig;
    stalls.install(rig, 0x01, 1, 0b1u); // the lower node id: it identifies and claims first
    rig.install(BackplaneScript{0x02, 1, 0b1u, omgp::MODULE_TYPE_CODES[1], &other, false, false});
    rig.run_to_superframe(kConvergeSuperframes + kSettleSuperframes, byte_us());

    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 2u);
    const uint8_t stalled_id = ids.front();
    const uint8_t other_id = ids.back();

    // Both modules end up described — the stalled one by resuming, not by starting over, which is
    // what the IDENTIFY count pins: one IDENTIFY means its read was never sent back to the
    // beginning. A second one is the signature of a stolen entry.
    REQUIRE(rig.engine().discovery_state(stalled_id) == DiscoveryState::Discovered);
    REQUIRE(rig.engine().discovery_state(other_id) == DiscoveryState::Discovered);
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, stalled_id) == 1u);
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, other_id) == 1u);
    // Five READ_DESC for this node and no more: the three chunks of a three-chunk descriptor plus
    // the two refusals the read itself received. A read restarted from offset 0 needs more than
    // five, so this pins the resumption as well as the IDENTIFY count above does.
    REQUIRE(rig.transcript().count_for(omgp::OP_READ_DESC, stalled_id) == 5u);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 2u);
    REQUIRE(rig.engine().dropped_deliveries() == 0u);
}

TEST_CASE("data-model.md §5: claim_descriptor() reuses no entry a node is still reading, and "
          "prefers a never-used one [discovery][us1][cache]") {
    // The rule behind the rig-level case above, asserted as a rule. A node in ReadingDescriptor
    // points at its entry BY KEY (find_descriptor is that pointer) and holds no refcount — the
    // count is taken in mark_discovered(), which only a COMPLETE entry reaches — so "no node still
    // pointing at it" cannot be read off refcount alone.
    using Seam = omgp::core::CoreEngineTestSeam;
    Rig rig;
    CoreEngine& engine = rig.engine();
    const size_t entries = Seam::cache_entries(engine);
    REQUIRE(entries > 1u);

    // One in-flight read per cache entry, each a DISTINCT key, each mid-reassembly. Distinct keys
    // are the point: a second claim for a key already present never reaches claim_descriptor() at
    // all (on_identify() waits on the entry it found instead).
    for (size_t i = 0; i < entries; ++i) {
        const uint8_t module_type = static_cast<uint8_t>(i + 1u);
        const uint8_t node_id = static_cast<uint8_t>(omgp::ADDR_module_min + i);
        omgp::core::DescriptorCacheEntry* claimed = Seam::claim(engine, module_type, 2000, 0xBEEF);
        REQUIRE(claimed != nullptr);
        // A never-used entry is preferred: each of these claims must land on a DIFFERENT entry, so
        // the i-th claim is the i-th entry and none of the previous ones was recycled.
        REQUIRE(claimed == &Seam::entry(engine, i));
        Seam::put_reading(engine, node_id, module_type, 2000, 0xBEEF);
    }
    // Every one of them is still findable by its own key: the capacity is 32 in-flight reads, not
    // one.
    for (size_t i = 0; i < entries; ++i) {
        REQUIRE(Seam::find(engine, static_cast<uint8_t>(i + 1u), 2000, 0xBEEF) ==
                &Seam::entry(engine, i));
    }
    // With every entry held by a live reader, a further distinct key gets R-12's graceful
    // degradation — a null, which on_identify() turns into "back to Identifying, retry later" —
    // never another node's buffer.
    REQUIRE(Seam::claim(engine, 0xF1, 300, 0x1234) == nullptr);
    for (size_t i = 0; i < entries; ++i) {
        REQUIRE(Seam::find(engine, static_cast<uint8_t>(i + 1u), 2000, 0xBEEF) ==
                &Seam::entry(engine, i));
    }
}

TEST_CASE("R-12: a cached descriptor nobody is using is not evicted while an entry has never been "
          "used [discovery][us1][cache]") {
    // The other half of the claim rule, and the reason the never-used pass exists rather than the
    // reader check alone: an entry that is complete with refcount 0 IS reclaimable — that is what
    // makes the table a cache — but reclaiming it FIRST throws away a descriptor the rig may be
    // about to need again (SC-004's "no descriptor read at all" on a re-seated module of a type
    // already seen) for nothing, while 31 entries have never been touched.
    using Seam = omgp::core::CoreEngineTestSeam;
    Rig rig;
    CoreEngine& engine = rig.engine();
    REQUIRE(Seam::cache_entries(engine) > 1u);

    omgp::core::DescriptorCacheEntry* cached = Seam::claim(engine, 0x41, 8, 0x0101);
    REQUIRE(cached == &Seam::entry(engine, 0));
    // Complete, and no node pointing at it: the state an entry is left in when the module that was
    // read is removed from its slot (reconcile_slot_map releases the refcount, R-06).
    cached->received = cached->len;
    cached->complete = true;

    REQUIRE(Seam::claim(engine, 0x42, 8, 0x0202) == &Seam::entry(engine, 1));
    // The cached descriptor is still there, still complete, and still findable by its own key.
    REQUIRE(Seam::find(engine, 0x41, 8, 0x0101) == &Seam::entry(engine, 0));
    REQUIRE(Seam::entry(engine, 0).complete);
}

TEST_CASE("AS3: one transient ERR_BUSY chunk does not lose a module when another slot never "
          "answers IDENTIFY [discovery][us1][robustness]") {
    BrieflyBusyBackplane brief(omgp::MODULE_TYPE_CODES[0]);

    Rig rig;
    brief.install(rig, 0x01, 1, 0b1u);
    rig.install(BackplaneScript{0x02, 1, 0b1u, omgp::MODULE_TYPE_CODES[2], nullptr, true, false});
    rig.run_to_superframe(kStallHorizonSuperframes + kSettleSuperframes, byte_us());

    // The one refused chunk costs the module a place in the chunk ring, not its read: it resumes
    // at the bytes already read (READ_DESC is idempotent, CLAUDE.md rule 2) and reaches Discovered.
    const std::vector<uint8_t> ids = rig.in_use_ids();
    REQUIRE(ids.size() == 2u);
    REQUIRE(rig.engine().discovery_state(ids.front()) == DiscoveryState::Discovered);
    rig.engine().drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
}

// =================================================================================================
// Mutation-kill cases (PR #871, deep-verify-mutate). Each case below pins a field or a boundary
// that the rig-level cases above reach only by coincidence: a stored value every downstream read
// happens to tolerate. They drive the engine's own operations directly through the seam, so each
// is cheap; this file is the mutation oracle and runs once per surviving mutant.
// =================================================================================================

namespace {

using Bk = omgp::core::CoreEngineTestSeam;
using omgp::core::BackplaneRecord;
using omgp::core::DescriptorCacheEntry;
using omgp::core::NodeRecord;

bool exhaustion_bit(const BackplaneRecord& bp, unsigned slot) {
    return ((bp.exhaustion_reported[slot / 8u] >> (slot % 8u)) & 1u) != 0u;
}

// A complete cache entry keyed (module_type, len, crc) carrying a recognisable MODEL_ID.
DescriptorCacheEntry& complete_entry(CoreEngine& engine, size_t i, uint8_t module_type,
                                     uint16_t len, uint16_t crc) {
    DescriptorCacheEntry& e = Bk::entry_mut(engine, i);
    e = DescriptorCacheEntry{};
    e.in_use = true;
    e.complete = true;
    e.module_type = module_type;
    e.len = len;
    e.received = len;
    e.desc_crc = crc;
    e.model_vendor = 0x1234;
    e.model_hw_rev = 0x5678;
    e.model_fw_rev = 0x9ABC;
    return e;
}

} // namespace

TEST_CASE("mark_discovered: the node takes the entry's model and one reference, and reports its "
          "own id and slot, NodeDiscovered then NodeRediscovered [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x21, 100, 0xBEEF);
    const uint8_t id = static_cast<uint8_t>(omgp::ADDR_module_min + 3u);
    NodeRecord& node = Bk::node(engine, id);
    node.in_use = true;
    node.slot = 7;

    Bk::mark_discovered(engine, node, id, entry);
    REQUIRE(node.descriptor == &entry);
    REQUIRE(node.model_vendor == 0x1234);
    REQUIRE(node.model_hw_rev == 0x5678);
    REQUIRE(node.model_fw_rev == 0x9ABC);
    REQUIRE(entry.refcount == 1u);
    REQUIRE(node.discovery == DiscoveryState::Discovered);
    REQUIRE(node.ever_discovered);

    // Reaching Discovered a second time is a re-arrival: the id has history now.
    Bk::mark_discovered(engine, node, id, entry);
    REQUIRE(entry.refcount == 2u);
    engine.drain_callbacks();
    REQUIRE(rig.recorder().events.size() == 2u);
    REQUIRE(rig.recorder().events[0].kind == LifecycleKind::NodeDiscovered);
    REQUIRE(rig.recorder().events[0].node_id == id);
    REQUIRE(rig.recorder().events[0].slot == 7u);
    REQUIRE(rig.recorder().events[1].kind == LifecycleKind::NodeRediscovered);
    REQUIRE(rig.recorder().events[1].node_id == id);
}

TEST_CASE("release_descriptor: gives back exactly one reference, never below zero, and detaches "
          "the node [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x21, 100, 0xBEEF);
    NodeRecord& node = Bk::node(engine, omgp::ADDR_module_min);

    entry.refcount = 2;
    node.descriptor = &entry;
    Bk::release_descriptor(engine, node);
    REQUIRE(entry.refcount == 1u);
    REQUIRE(node.descriptor == nullptr);

    // A node that holds no entry releases nothing.
    Bk::release_descriptor(engine, node);
    REQUIRE(entry.refcount == 1u);

    // A count already at zero stays at zero rather than wrapping.
    entry.refcount = 0;
    node.descriptor = &entry;
    Bk::release_descriptor(engine, node);
    REQUIRE(entry.refcount == 0u);
    REQUIRE(node.descriptor == nullptr);
}

TEST_CASE("reconcile_slot_map: a first assignment records the backplane's slot count and each "
          "node's own slot, and keeps the id's history [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    // The id first-fit will pick has been discovered before, on some earlier slot.
    Bk::node(engine, omgp::ADDR_module_min).ever_discovered = true;

    const uint8_t bits[1] = {0b10101};
    engine.reconcile_slot_map(omgp::ADDR_backplane_max, raw_slot_map(5, bits, bits, 1), 0);

    BackplaneRecord& bp = Bk::backplane(engine, omgp::ADDR_backplane_max);
    REQUIRE(bp.slot_count == 5u);
    const uint8_t expect_slot[3] = {0, 2, 4};
    for (uint8_t k = 0; k < 3; ++k) {
        const uint8_t id = static_cast<uint8_t>(omgp::ADDR_module_min + k);
        const NodeRecord& n = Bk::node(engine, id);
        REQUIRE(n.in_use);
        REQUIRE(n.backplane_addr == omgp::ADDR_backplane_max);
        REQUIRE(n.slot == expect_slot[k]);
        REQUIRE(n.discovery == DiscoveryState::Undiscovered);
        REQUIRE(bp.node_id_by_slot[expect_slot[k]] == id);
    }
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).ever_discovered);
    REQUIRE_FALSE(Bk::node(engine, omgp::ADDR_module_min + 1).ever_discovered);
}

TEST_CASE("reconcile_slot_map: an emptied slot releases its id and descriptor reference, reports "
          "NodeRemoved with that id and slot, and keeps the id's history [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t bits3[1] = {0b111};
    engine.reconcile_slot_map(0x02, raw_slot_map(3, bits3, bits3, 1), 0);
    const uint8_t id0 = omgp::ADDR_module_min;
    const uint8_t id1 = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
    const uint8_t id2 = static_cast<uint8_t>(omgp::ADDR_module_min + 2u);
    DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x21, 100, 0xBEEF);
    entry.refcount = 1;
    NodeRecord& middle = Bk::node(engine, id1);
    middle.ever_discovered = true;
    middle.descriptor = &entry;
    middle.discovery = DiscoveryState::Discovered;

    const uint8_t bits_no_middle[1] = {0b101};
    engine.reconcile_slot_map(0x02, raw_slot_map(3, bits_no_middle, bits_no_middle, 1), 0);

    REQUIRE_FALSE(Bk::node(engine, id1).in_use);
    REQUIRE(Bk::node(engine, id0).in_use);
    REQUIRE(Bk::node(engine, id2).in_use);
    REQUIRE(entry.refcount == 0u);
    REQUIRE(Bk::node(engine, id1).ever_discovered);
    REQUIRE(Bk::backplane(engine, 0x02).node_id_by_slot[1] == 0u);
    engine.drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 1u);
    const LifecycleEvent& removed = rig.recorder().events.back();
    REQUIRE(removed.kind == LifecycleKind::NodeRemoved);
    REQUIRE(removed.node_id == id1);
    REQUIRE(removed.slot == 1u);
}

TEST_CASE("reconcile_slot_map: a backplane that shrinks drops every slot past its new count, "
          "releasing ids and references and reporting each [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t bits4[1] = {0b1111};
    engine.reconcile_slot_map(0x03, raw_slot_map(4, bits4, bits4, 1), 0);
    const uint8_t id2 = static_cast<uint8_t>(omgp::ADDR_module_min + 2u);
    const uint8_t id3 = static_cast<uint8_t>(omgp::ADDR_module_min + 3u);
    DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x21, 100, 0xBEEF);
    entry.refcount = 1;
    Bk::node(engine, id2).ever_discovered = true;
    Bk::node(engine, id3).descriptor = &entry;
    // A bystander id that a mis-indexed release would clear instead.
    const uint8_t bystander = static_cast<uint8_t>(omgp::ADDR_module_min + 42u);
    Bk::node(engine, bystander).in_use = true;

    const uint8_t bits2[1] = {0b11};
    engine.reconcile_slot_map(0x03, raw_slot_map(2, bits2, bits2, 1), 0);

    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).in_use);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min + 1u).in_use);
    REQUIRE_FALSE(Bk::node(engine, id2).in_use);
    REQUIRE_FALSE(Bk::node(engine, id3).in_use);
    REQUIRE(Bk::node(engine, bystander).in_use);
    REQUIRE(entry.refcount == 0u);
    REQUIRE(Bk::node(engine, id2).ever_discovered);
    BackplaneRecord& bp = Bk::backplane(engine, 0x03);
    REQUIRE(bp.slot_count == 2u);
    REQUIRE(bp.node_id_by_slot[2] == 0u);
    REQUIRE(bp.node_id_by_slot[3] == 0u);
    engine.drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeRemoved) == 2u);
    REQUIRE(rig.recorder().events[0].kind == LifecycleKind::NodeRemoved);
    REQUIRE(rig.recorder().events[0].node_id == id2);
    REQUIRE(rig.recorder().events[0].slot == 2u);
    REQUIRE(rig.recorder().events[1].kind == LifecycleKind::NodeRemoved);
    REQUIRE(rig.recorder().events[1].node_id == id3);
    REQUIRE(rig.recorder().events[1].slot == 3u);
}

TEST_CASE("#1558: one backplane is given node ids for at most LIMIT_max_slots_per_backplane slots, "
          "whatever it claims, so it cannot spend the pool [discovery][us1][robustness]") {
    // docs/THREAT-MODEL.md §4.2: a backplane reports its own occupancy, so it can report modules
    // that are not there. Ruling 2026-12-28 (docs/OPEN-QUESTIONS.md "#1558: ...").
    constexpr uint8_t kCap = static_cast<uint8_t>(omgp::LIMIT_max_slots_per_backplane);
    constexpr uint8_t kWire = static_cast<uint8_t>(omgp::LIMIT_bp_slot_map_max_slots);
    Rig rig;
    CoreEngine& engine = rig.engine();
    uint8_t all[(omgp::LIMIT_bp_slot_map_max_slots + 7) / 8];
    for (uint8_t& b : all)
        b = 0xFF;
    const omgp::l3::BpSlotMapResp greedy = raw_slot_map(kWire, all, all, sizeof all);
    BackplaneRecord& bp = Bk::backplane(engine, 0x01);
    const auto holders = [](const BackplaneRecord& r) {
        std::vector<unsigned> slots;
        for (unsigned s = 0; s < omgp::LIMIT_bp_slot_map_max_slots; ++s) {
            if (r.node_id_by_slot[s] != 0u) {
                slots.push_back(s);
            }
        }
        return slots;
    };

    SECTION("the pool is left for the others, and the slots over the cap are reported") {
        engine.reconcile_slot_map(0x01, greedy, 0);
        CHECK(rig.in_use_ids().size() == kCap);
        CHECK(holders(bp).size() == kCap);
        CHECK(holders(bp).back() == kCap - 1u); // the lowest ones, in the response's own order
        engine.drain_callbacks();
        REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) >= 1u);
        CHECK(rig.recorder().events[0].kind == LifecycleKind::NodeIdPoolExhausted);
        CHECK(rig.recorder().events[0].node_id == 0x01u);
        CHECK(rig.recorder().events[0].slot == kCap);

        // The same claim again takes nothing more.
        engine.reconcile_slot_map(0x01, greedy, 1);
        CHECK(rig.in_use_ids().size() == kCap);

        // An honest full-size backplane still gets an id for every slot.
        engine.reconcile_slot_map(0x02, raw_slot_map(kCap, all, all, (kCap + 7) / 8), 2);
        CHECK(holders(Bk::backplane(engine, 0x02)).size() == kCap);
    }

    SECTION(
        "the cap counts modules, not slot numbers: the last slot of a big backplane is usable") {
        uint8_t last[sizeof all] = {};
        last[(kWire - 1u) / 8u] = static_cast<uint8_t>(1u << ((kWire - 1u) % 8u));
        engine.reconcile_slot_map(0x01, raw_slot_map(kWire, last, last, sizeof last), 0);
        CHECK(holders(bp) == std::vector<unsigned>{kWire - 1u});
        engine.drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == 0u);
    }

    SECTION("a slot past the response's own slot_count is not counted as keeping its id") {
        // Slots 1..16 hold the ids. The backplane shrinks to 16 slots, so slot 16 is gone although
        // its bit is still set (a bit at or past slot_count is ignored), and slot 0 fills.
        const uint8_t first[3] = {0xFE, 0xFF, 0x01};
        engine.reconcile_slot_map(0x01, raw_slot_map(24, first, first, 3), 0);
        REQUIRE(holders(bp).back() == kCap);
        const uint8_t shrunk[3] = {0xFF, 0xFF, 0x01};
        engine.reconcile_slot_map(0x01, raw_slot_map(kCap, shrunk, shrunk, 3), 1);
        CHECK(holders(bp).size() == kCap);
        CHECK(holders(bp).front() == 0u);
        CHECK(holders(bp).back() == kCap - 1u);
    }

    SECTION("a slot that empties makes room in the same response, wherever the two slots are") {
        // Slots 1..16 hold the ids. Slot 16 empties while slot 0 fills: the slot that fills comes
        // first in the response's order, and must not be refused for the one that is leaving.
        const uint8_t first[3] = {0xFE, 0xFF, 0x01};
        engine.reconcile_slot_map(0x01, raw_slot_map(24, first, first, 3), 0);
        REQUIRE(holders(bp).size() == kCap);
        REQUIRE(holders(bp).front() == 1u);
        const uint8_t moved[3] = {0xFF, 0xFF, 0x00};
        engine.reconcile_slot_map(0x01, raw_slot_map(24, moved, moved, 3), 1);
        CHECK(holders(bp).size() == kCap);
        CHECK(holders(bp).front() == 0u);
        engine.drain_callbacks();
        CHECK(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == 0u);
    }
}

TEST_CASE("reconcile_slot_map: a hostile slot_count is clamped to LIMIT_bp_slot_map_max_slots "
          "and the starved slots are reported with the backplane and slot [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    uint8_t bits[(omgp::LIMIT_bp_slot_map_max_slots + 7) / 8];
    for (uint8_t& b : bits)
        b = 0xFF;
    engine.reconcile_slot_map(0x01, raw_slot_map(0xFF, bits, bits, sizeof bits), 0);

    BackplaneRecord& bp = Bk::backplane(engine, 0x01);
    REQUIRE(bp.slot_count == omgp::LIMIT_bp_slot_map_max_slots);
    // #1558: ids for the first LIMIT_max_slots_per_backplane slots only. More slots than §8a's ring
    // takes in one sweep are left, so this sweep reports as many as fit, lowest slot first, and
    // marks exactly those as reported.
    const unsigned pool = omgp::LIMIT_max_slots_per_backplane;
    const unsigned starved = omgp::LIMIT_max_nodes - omgp::core::kLifecycleReserveSlots;
    REQUIRE(pool + starved < omgp::LIMIT_bp_slot_map_max_slots);
    engine.drain_callbacks();
    REQUIRE(rig.recorder().count(LifecycleKind::NodeIdPoolExhausted) == starved);
    for (unsigned k = 0; k < starved; ++k) {
        const LifecycleEvent& e = rig.recorder().events[k];
        REQUIRE(e.kind == LifecycleKind::NodeIdPoolExhausted);
        REQUIRE(e.node_id == 0x01u);
        REQUIRE(e.slot == pool + k);
        REQUIRE(exhaustion_bit(bp, pool + k));
    }
    REQUIRE_FALSE(exhaustion_bit(bp, 0));
    REQUIRE_FALSE(exhaustion_bit(bp, pool + starved));
}

TEST_CASE("reconcile_slot_map: a standing exhaustion bit is cleared the moment its slot is "
          "assigned, reports empty, or falls past slot_count [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    BackplaneRecord& bp = Bk::backplane(engine, 0x01);
    for (uint8_t& b : bp.exhaustion_reported)
        b = 0xFF;

    // Slots 0-1 are occupied and get ids (cleared on assignment); slots 2-7 report empty
    // (cleared on emptiness); every slot from 8 up is past slot_count (cleared on shrink).
    const uint8_t bits[1] = {0b11};
    engine.reconcile_slot_map(0x01, raw_slot_map(8, bits, bits, 1), 0);
    for (unsigned i = 0; i < sizeof bp.exhaustion_reported; ++i) {
        REQUIRE(bp.exhaustion_reported[i] == 0u);
    }
}

TEST_CASE("reconcile_slot_map: ADDR_backplane_max is a backplane and the address past it is not "
          "[discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t bits[1] = {0b1};
    engine.reconcile_slot_map(omgp::ADDR_backplane_max, raw_slot_map(1, bits, bits, 1), 0);
    REQUIRE(rig.in_use_count() == 1u);
    REQUIRE(Bk::backplane(engine, omgp::ADDR_backplane_max).node_id_by_slot[0] != 0u);
    engine.reconcile_slot_map(static_cast<uint8_t>(omgp::ADDR_backplane_max + 1u),
                              raw_slot_map(1, bits, bits, 1), 0);
    REQUIRE(rig.in_use_count() == 1u);
}

TEST_CASE("claim_descriptor: a descriptor of exactly LIMIT_max_descriptor_bytes is claimable and "
          "one byte more is refused [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry* at_cap =
        Bk::claim(engine, 0x31, omgp::LIMIT_max_descriptor_bytes, 0x1111);
    REQUIRE(at_cap != nullptr);
    REQUIRE(at_cap->len == omgp::LIMIT_max_descriptor_bytes);
    REQUIRE(Bk::claim(engine, 0x32, omgp::LIMIT_max_descriptor_bytes + 1u, 0x2222) == nullptr);
    // The refusal claimed nothing: the one entry in use is still the first.
    REQUIRE(Bk::find(engine, 0x32, omgp::LIMIT_max_descriptor_bytes + 1u, 0x2222) == nullptr);
    REQUIRE(Bk::find(engine, 0x31, omgp::LIMIT_max_descriptor_bytes, 0x1111) == at_cap);
}

TEST_CASE("claim_descriptor: with every entry in use, the reclaim pass skips an entry a node "
          "holds a reference to and takes the first unreferenced one [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const size_t entries = Bk::cache_entries(engine);
    REQUIRE(entries > 2u);
    for (size_t i = 0; i < entries; ++i) {
        complete_entry(engine, i, static_cast<uint8_t>(0x40 + i), 100, static_cast<uint16_t>(i));
    }
    Bk::entry_mut(engine, 0).refcount = 1;

    DescriptorCacheEntry* reclaimed = Bk::claim(engine, 0xE0, 50, 0xAAAA);
    REQUIRE(reclaimed == &Bk::entry(engine, 1));
    REQUIRE(reclaimed->module_type == 0xE0);
    REQUIRE(reclaimed->len == 50u);
    REQUIRE(reclaimed->desc_crc == 0xAAAA);
    REQUIRE_FALSE(reclaimed->complete);
    // The referenced entry is untouched.
    REQUIRE(Bk::entry(engine, 0).module_type == 0x40);
    REQUIRE(Bk::entry(engine, 0).complete);

    // Every entry referenced: nothing is reclaimable.
    for (size_t i = 0; i < entries; ++i) {
        Bk::entry_mut(engine, i).refcount = 1;
    }
    REQUIRE(Bk::claim(engine, 0xE1, 50, 0xBBBB) == nullptr);
}

TEST_CASE("descriptor_has_reader: only a node reading the entry's own (module_type, len, crc) "
          "counts [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& exact = complete_entry(engine, 0, 0x50, 200, 0x0A0A);
    DescriptorCacheEntry& other_type = complete_entry(engine, 1, 0x51, 200, 0x0A0A);
    DescriptorCacheEntry& other_len = complete_entry(engine, 2, 0x50, 201, 0x0A0A);
    DescriptorCacheEntry& other_crc = complete_entry(engine, 3, 0x50, 200, 0x0A0B);

    REQUIRE_FALSE(Bk::has_reader(engine, exact));
    NodeRecord& reader = Bk::node(engine, omgp::ADDR_module_min);
    reader.in_use = true;
    reader.discovery = DiscoveryState::ReadingDescriptor;
    reader.module_type = 0x50;
    reader.desc_len = 200;
    reader.desc_crc = 0x0A0A;

    REQUIRE(Bk::has_reader(engine, exact));
    REQUIRE_FALSE(Bk::has_reader(engine, other_type));
    REQUIRE_FALSE(Bk::has_reader(engine, other_len));
    REQUIRE_FALSE(Bk::has_reader(engine, other_crc));

    // The same key on a node that is not reading, or not in use, is not a reader.
    reader.discovery = DiscoveryState::Discovered;
    REQUIRE_FALSE(Bk::has_reader(engine, exact));
    reader.discovery = DiscoveryState::ReadingDescriptor;
    reader.in_use = false;
    REQUIRE_FALSE(Bk::has_reader(engine, exact));
}

TEST_CASE("attach_descriptor: every node id from ADDR_module_min to ADDR_module_max reading this "
          "key reaches Discovered, and no other node does [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x60, 300, 0x0C0C);

    const uint8_t matching[4] = {omgp::ADDR_module_min,
                                 static_cast<uint8_t>(omgp::ADDR_module_min + 1u), 0x40,
                                 omgp::ADDR_module_max};
    auto reading = [&](uint8_t id, uint8_t type, uint16_t len, uint16_t crc) -> NodeRecord& {
        NodeRecord& n = Bk::node(engine, id);
        n.in_use = true;
        n.slot = static_cast<uint8_t>(id & 0x0F);
        n.discovery = DiscoveryState::ReadingDescriptor;
        n.module_type = type;
        n.desc_len = len;
        n.desc_crc = crc;
        return n;
    };
    for (const uint8_t id : matching) {
        reading(id, 0x60, 300, 0x0C0C);
    }
    // Decoys: one field off each, a node already Discovered, and a key-matching node not in use.
    reading(0x20, 0x61, 300, 0x0C0C);
    reading(0x21, 0x60, 301, 0x0C0C);
    reading(0x22, 0x60, 300, 0x0C0D);
    reading(0x23, 0x60, 300, 0x0C0C).discovery = DiscoveryState::Discovered;
    reading(0x24, 0x60, 300, 0x0C0C).in_use = false;

    Bk::attach_descriptor(engine, entry);

    for (const uint8_t id : matching) {
        const NodeRecord& n = Bk::node(engine, id);
        REQUIRE(n.discovery == DiscoveryState::Discovered);
        REQUIRE(n.descriptor == &entry);
    }
    REQUIRE(entry.refcount == 4u);
    for (const uint8_t id : {0x20, 0x21, 0x22}) {
        REQUIRE(Bk::node(engine, static_cast<uint8_t>(id)).discovery ==
                DiscoveryState::ReadingDescriptor);
        REQUIRE(Bk::node(engine, static_cast<uint8_t>(id)).descriptor == nullptr);
    }
    REQUIRE(Bk::node(engine, 0x23).descriptor == nullptr);
    REQUIRE(Bk::node(engine, 0x24).descriptor == nullptr);
    REQUIRE(Bk::node(engine, 0x24).discovery == DiscoveryState::ReadingDescriptor);
}

TEST_CASE("descriptor read: the MODEL_ID record is found among the others and lands in the cache "
          "entry and the node [discovery][mutation]") {
    Descriptor desc =
        make_descriptor(0x7A01, 0x0B02, 0x0C03, omgp::MODULE_TYPE_CODES[0], 2u * kDescChunkMax);
    const BackplaneScript bp{0x01, 1, 0b1u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    Rig rig;
    rig.install(bp);
    rig.run_to_superframe(kConvergeSuperframes, byte_us());
    REQUIRE(rig.discovered_count() == 1u);

    const NodeRecord& n = Bk::node(rig.engine(), omgp::ADDR_module_min);
    REQUIRE(n.discovery == DiscoveryState::Discovered);
    REQUIRE(n.model_vendor == 0x7A01);
    REQUIRE(n.model_hw_rev == 0x0B02);
    REQUIRE(n.model_fw_rev == 0x0C03);
    REQUIRE(n.descriptor != nullptr);
    REQUIRE(n.descriptor->model_vendor == 0x7A01);
    REQUIRE(n.descriptor->model_hw_rev == 0x0B02);
    REQUIRE(n.descriptor->model_fw_rev == 0x0C03);
}

// --- group 4a: begin_request / complete_request / on_identify / on_desc_chunk -------------------
// The request path and the answer path, driven directly. Every answer below is a real, codec-
// encoded response in the exact shape link::Master hands the engine; what is forged is only the
// instant and the content, which MockL3Node cannot script (its answers echo the request).

namespace {

using omgp::core::DescChunkItem;

struct ForgedAnswer {
    uint8_t message[omgp::LIMIT_max_l3_message] = {};
    omgp::link::MasterEvent ev{};
    ForgedAnswer() = default;
    ForgedAnswer(const ForgedAnswer&) = delete;
    ForgedAnswer& operator=(const ForgedAnswer&) = delete;

    void set(uint8_t opcode, uint8_t node_id, const uint8_t* payload, size_t payload_len) {
        omgp::l3::Header hdr{};
        hdr.opcode = opcode;
        hdr.node_id = node_id;
        hdr.seq = 0;
        hdr.flags = omgp::FLAG_response;
        hdr.payload_len = static_cast<uint8_t>(payload_len);
        size_t written = 0;
        REQUIRE(omgp::l3::encode_header(hdr, message, sizeof message, written) ==
                omgp::l3::Status::Ok);
        for (size_t i = 0; i < payload_len; ++i) {
            message[written + i] = payload[i];
        }
        ev = omgp::link::MasterEvent{};
        ev.kind = omgp::link::MasterEvent::Answered;
        ev.response.payload = message;
        ev.response.len = static_cast<uint8_t>(written + payload_len);
    }
    void set_chunk(uint8_t node_id, uint16_t offset, const uint8_t* bytes, uint8_t n) {
        omgp::l3::ReadDescResp resp{};
        resp.offset = offset;
        resp.bytes.data = bytes;
        resp.bytes.len = n;
        uint8_t payload[omgp::LIMIT_max_l3_payload];
        size_t len = 0;
        REQUIRE(omgp::l3::encode_read_desc_resp(resp, payload, sizeof payload, len) ==
                omgp::l3::Status::Ok);
        set(omgp::OP_READ_DESC, node_id, payload, len);
    }
    void set_identify(uint8_t node_id, uint8_t module_type, uint16_t desc_len, uint16_t crc) {
        omgp::l3::IdentifyResp resp{};
        resp.major = 1;
        resp.minor = 0;
        resp.module_type = module_type;
        resp.desc_len = desc_len;
        resp.desc_crc = crc;
        uint8_t payload[omgp::LIMIT_max_l3_payload];
        size_t len = 0;
        REQUIRE(omgp::l3::encode_identify_resp(resp, payload, sizeof payload, len) ==
                omgp::l3::Status::Ok);
        set(omgp::OP_IDENTIFY, node_id, payload, len);
    }
};

// Records what the engine puts on the wire; never answers.
struct CaptureWire final : omgp::link::ByteWire {
    std::vector<uint8_t> sent;
    uint32_t rate = omgp::TRUNK_bit_rate;
    uint64_t transmit(const uint8_t* bytes, size_t n, uint64_t now_us) override {
        sent.insert(sent.end(), bytes, bytes + n);
        return now_us + n * omgp::link::byte_time_us(rate);
    }
    bool receive(uint8_t&, uint64_t&) override {
        return false;
    }
    uint32_t bit_rate() const override {
        return rate;
    }
    void set_bit_rate(uint32_t bps) override {
        rate = bps;
    }
};

struct Seam4 {
    CaptureWire wire;
    FakeClock clock;
    CoreEngine engine;
    Seam4() : engine(wire, clock, omgp::ADDR_host, CoreCallbacks{}) {}
};

// A cache entry claimed for `d` and a node reading it, as IDENTIFY leaves them.
DescriptorCacheEntry& start_read(CoreEngine& engine, uint8_t node_id, const Descriptor& d,
                                 uint8_t module_type) {
    Bk::put_reading(engine, node_id, module_type, static_cast<uint16_t>(d.bytes.size()), d.crc);
    DescriptorCacheEntry* e =
        Bk::claim(engine, module_type, static_cast<uint16_t>(d.bytes.size()), d.crc);
    REQUIRE(e != nullptr);
    e->filler_node = node_id; // #1362: on_identify() names the node that claimed
    return *e;
}

bool next_queued(CoreEngine& engine, uint8_t& node_id, uint16_t& offset) {
    DescChunkItem item{};
    if (!Bk::pop_desc(engine, item)) {
        return false;
    }
    node_id = item.node_id;
    offset = item.offset;
    return true;
}

} // namespace

TEST_CASE("begin_request: the transmitted L3 message is the header and payload verbatim, up to "
          "LIMIT_max_l3_payload, and a refusal leaves no trace [discovery][mutation]") {
    Seam4 rig;
    uint8_t payload[omgp::LIMIT_max_l3_payload];
    for (size_t i = 0; i < sizeof payload; ++i) {
        payload[i] = static_cast<uint8_t>(0x80u + i);
    }
    std::vector<TranscriptEntry> seen;
    Bk::set_transcript(
        rig.engine,
        [](void* ctx, const TranscriptEntry& e) {
            static_cast<std::vector<TranscriptEntry>*>(ctx)->push_back(e);
        },
        &seen);
    Bk::l3_seq(rig.engine) = 7;
    Bk::superframe(rig.engine) = 41;

    REQUIRE(Bk::begin_request(rig.engine, omgp::ADDR_backplane_min, 0x2B, omgp::OP_READ_DESC,
                              payload, sizeof payload, 1000));

    REQUIRE(Bk::l3_seq(rig.engine) == 8u);
    REQUIRE(Bk::tx_kind(rig.engine) == 5);
    REQUIRE(Bk::tx_addr(rig.engine) == omgp::ADDR_backplane_min);
    REQUIRE(Bk::tx_node(rig.engine) == 0x2B);
    REQUIRE(Bk::tx_issued_us(rig.engine) == 1000u);
    REQUIRE(seen.size() == 1u);
    REQUIRE(seen[0].superframe == 41u);
    REQUIRE(seen[0].opcode == omgp::OP_READ_DESC);
    REQUIRE(seen[0].dst == omgp::ADDR_backplane_min);
    REQUIRE(seen[0].node_id == 0x2B);

    // What went on the wire, decoded by the real deframer and the real L3 decoder.
    REQUIRE_FALSE(rig.wire.sent.empty());
    omgp::link::Deframer deframer;
    omgp::link::FrameView view{};
    bool framed = false;
    for (const uint8_t b : rig.wire.sent) {
        framed = deframer.feed(b, view) || framed;
    }
    REQUIRE(framed);
    REQUIRE(view.f.dst == omgp::ADDR_backplane_min);
    REQUIRE(view.f.src == omgp::ADDR_host);
    REQUIRE_FALSE(view.f.response);
    omgp::l3::Header hdr{};
    omgp::l3::Bytes body{};
    REQUIRE(omgp::l3::decode_message(view.f.payload, view.f.len, hdr, body) ==
            omgp::l3::Status::Ok);
    REQUIRE(hdr.opcode == omgp::OP_READ_DESC);
    REQUIRE(hdr.node_id == 0x2B);
    REQUIRE(hdr.seq == 7u);
    REQUIRE(hdr.flags == 0u); // a request: FLAG_response clear, no reserved bit
    REQUIRE(hdr.payload_len == sizeof payload);
    REQUIRE(body.len == sizeof payload);
    for (size_t i = 0; i < sizeof payload; ++i) {
        REQUIRE(body.data[i] == payload[i]);
    }

    // One byte past the L3 payload limit is refused by the encoder before anything is begun.
    Seam4 other;
    std::vector<TranscriptEntry> none;
    Bk::set_transcript(
        other.engine,
        [](void* ctx, const TranscriptEntry& e) {
            static_cast<std::vector<TranscriptEntry>*>(ctx)->push_back(e);
        },
        &none);
    uint8_t too_long[omgp::LIMIT_max_l3_payload + 1u] = {};
    Bk::l3_seq(other.engine) = 3;
    REQUIRE_FALSE(Bk::begin_request(other.engine, omgp::ADDR_backplane_min, 0x10,
                                    omgp::OP_READ_DESC, too_long, sizeof too_long, 5));
    REQUIRE(Bk::l3_seq(other.engine) == 3u);
    REQUIRE(Bk::tx_idle(other.engine));
    REQUIRE(other.wire.sent.empty());
    REQUIRE(none.empty()); // nothing was issued, so nothing is transcribed
}

TEST_CASE("begin_request: a request the link refuses (transaction open) is not recorded as issued "
          "[discovery][mutation]") {
    Seam4 rig;
    uint8_t payload[3] = {1, 2, 3};
    // The transcript (T023) records REQUESTS ISSUED, not calls attempted: a begin() link::Master
    // refuses put nothing on the wire and nothing in the engine's outstanding-transaction state,
    // so there is no transaction for a line to describe and the four fields carry no Status that
    // could distinguish one (contracts/core-cpp.md §Operation transcript; ruling on #694).
    std::vector<TranscriptEntry> seen;
    Bk::set_transcript(
        rig.engine,
        [](void* ctx, const TranscriptEntry& e) {
            static_cast<std::vector<TranscriptEntry>*>(ctx)->push_back(e);
        },
        &seen);
    REQUIRE(Bk::begin_request(rig.engine, omgp::ADDR_backplane_min, 0x10, omgp::OP_READ_DESC,
                              payload, sizeof payload, 10));
    REQUIRE(Bk::l3_seq(rig.engine) == 1u);
    REQUIRE(seen.size() == 1u);
    // link::Master runs one transaction at a time (trunk §3): a second begin() is refused.
    REQUIRE_FALSE(
        Bk::begin_request(rig.engine, 0x02, 0x11, omgp::OP_READ_DESC, payload, sizeof payload, 20));
    REQUIRE(Bk::l3_seq(rig.engine) == 1u);
    REQUIRE(Bk::tx_addr(rig.engine) == omgp::ADDR_backplane_min);
    REQUIRE(Bk::tx_node(rig.engine) == 0x10);
    REQUIRE(Bk::tx_issued_us(rig.engine) == 10u);
    REQUIRE(seen.size() == 1u); // the refused call left the transcript exactly as it was
    REQUIRE(seen[0].dst == omgp::ADDR_backplane_min);
    REQUIRE(seen[0].node_id == 0x10);
}

TEST_CASE("complete_request: with nothing outstanding a terminal event changes nothing "
          "[discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    Bk::budget(engine).remaining_us = 1000;
    Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us = 999;
    Bk::set_tx(engine, 0, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 0, 100);
    ForgedAnswer answer;
    answer.set(omgp::OP_IDENTIFY, omgp::ADDR_module_min, nullptr, 0);

    Bk::complete_request(engine, answer.ev, 400);

    REQUIRE(Bk::budget(engine).remaining_us == 1000u);
    REQUIRE(Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us == 999u);
    REQUIRE_FALSE(engine.backplane_enrolled(omgp::ADDR_backplane_min));
    REQUIRE(Bk::tx_idle(engine));
}

TEST_CASE("complete_request: the budget is debited by the measured duration, floored at zero, and "
          "a rewound clock debits nothing [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    ForgedAnswer answer;
    answer.set(omgp::OP_GET_STATUS, omgp::ADDR_backplane_min, nullptr, 0);

    struct Case {
        uint64_t remaining, issued, now, want_remaining, want_duration;
    };
    const Case cases[] = {
        {1000, 100, 400, 700, 300}, // ordinary debit
        {1000, 400, 400, 1000, 0},  // zero elapsed
        {300, 100, 400, 0, 300},    // duration == remaining
        {200, 100, 400, 0, 300},    // duration > remaining: floored, not wrapped
        {1000, 400, 100, 1000, 0},  // clock behind the issue instant: nothing debited
    };
    for (const Case& c : cases) {
        Bk::budget(engine).remaining_us = c.remaining;
        Bk::set_tx(engine, 1, omgp::ADDR_backplane_min, 0, 0, c.issued);
        Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us = 12345;
        Bk::complete_request(engine, answer.ev, c.now);
        INFO("remaining=" << c.remaining << " issued=" << c.issued << " now=" << c.now);
        REQUIRE(Bk::budget(engine).remaining_us == c.want_remaining);
        REQUIRE(Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us ==
                c.want_duration);
        REQUIRE(Bk::tx_idle(engine));
    }
}

TEST_CASE("complete_request: the measured duration lands on the backplane and on the node, each "
          "only when the id names one [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    ForgedAnswer answer;
    answer.set(omgp::OP_ERROR, omgp::ADDR_module_min, nullptr, 0);

    Bk::budget(engine).remaining_us = 5000;
    Bk::set_tx(engine, 3, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 0, 100);
    Bk::complete_request(engine, answer.ev, 350);
    REQUIRE(Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us == 250u);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).last_measured_duration_us == 250u);

    // A transaction addressed to the host's own id records on neither table.
    Bk::set_tx(engine, 3, omgp::ADDR_host, 0, 0, 100);
    Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us = 7;
    Bk::node(engine, omgp::ADDR_module_min).last_measured_duration_us = 8;
    Bk::complete_request(engine, answer.ev, 900);
    REQUIRE(Bk::backplane(engine, omgp::ADDR_backplane_min).last_measured_duration_us == 7u);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).last_measured_duration_us == 8u);
}

TEST_CASE("complete_request: an answer enrols the trunk address with the health tracker and a "
          "timeout does not [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    ForgedAnswer answer;
    // Answering as ITSELF. Until #158 this answer named ADDR_module_min, which is assigned to no
    // slot of 0x02; trunk §5's receiver rule now discards that as a failed transaction, so it
    // could no longer be the "answer" half of this case. The assertions are unchanged.
    answer.set(omgp::OP_ERROR, 0x02, nullptr, 0);
    omgp::link::MasterEvent timeout{};
    timeout.kind = omgp::link::MasterEvent::Failed;

    Bk::set_tx(engine, 3, 0x02, 0, 0, 0);
    Bk::complete_request(engine, timeout, 50);
    REQUIRE_FALSE(engine.backplane_enrolled(0x02));

    Bk::set_tx(engine, 3, 0x02, 0, 0, 0);
    Bk::complete_request(engine, answer.ev, 100);
    REQUIRE(engine.backplane_enrolled(0x02));
}

TEST_CASE("complete_request: an unanswered READ_DESC spends the node's attempt and re-queues the "
          "same chunk; no other transaction does [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    omgp::link::MasterEvent timeout{};
    timeout.kind = omgp::link::MasterEvent::Failed;
    Bk::superframe(engine) = 17;
    Bk::put_reading(engine, omgp::ADDR_module_min, 0x01, 100, 0x1111);
    Bk::node(engine, omgp::ADDR_module_min).desc_stalled_superframe = 0;

    // Identify (4) unanswered: re-queues nothing, stalls nothing.
    Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 33, 0);
    Bk::complete_request(engine, timeout, 10);
    REQUIRE(Bk::desc_queue_size(engine) == 0u);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).desc_stalled_superframe == 0u);

    // ReadDesc (5) unanswered, for an id that names no node: nothing to stall or re-queue.
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, 0, 33, 0);
    Bk::complete_request(engine, timeout, 10);
    REQUIRE(Bk::desc_queue_size(engine) == 0u);

    // ReadDesc unanswered, for a node: stalled this superframe, same offset re-queued.
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 33, 0);
    Bk::complete_request(engine, timeout, 10);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).desc_stalled_superframe == 17u);
    uint8_t id = 0;
    uint16_t offset = 0;
    REQUIRE(next_queued(engine, id, offset));
    REQUIRE(id == omgp::ADDR_module_min);
    REQUIRE(offset == 33u);
    REQUIRE_FALSE(next_queued(engine, id, offset));
}

TEST_CASE("complete_request: an answer is routed to the handler for what was asked "
          "[discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    Descriptor desc = make_descriptor(0x1, 0x2, 0x3, 0x01, 100);
    Bk::put_reading(engine, omgp::ADDR_module_min, 0, 0, 0);
    Bk::node(engine, omgp::ADDR_module_min).discovery = DiscoveryState::Identifying;
    ForgedAnswer identify;
    identify.set_identify(omgp::ADDR_module_min, 0x01, static_cast<uint16_t>(desc.bytes.size()),
                          desc.crc);
    Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 0, 0);
    Bk::complete_request(engine, identify.ev, 10);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).module_type == 0x01);
    REQUIRE(Bk::node(engine, omgp::ADDR_module_min).discovery == DiscoveryState::ReadingDescriptor);

    ForgedAnswer chunk;
    chunk.set_chunk(omgp::ADDR_module_min, 0, desc.bytes.data(), 40);
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 0, 0);
    Bk::complete_request(engine, chunk.ev, 20);
    const DescriptorCacheEntry* e =
        Bk::find(engine, 0x01, static_cast<uint16_t>(desc.bytes.size()), desc.crc);
    REQUIRE(e != nullptr);
    REQUIRE(e->received == 40u);
}

TEST_CASE("on_identify: what an IdentifyResp teaches the node, and what each refusal leaves "
          "alone [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t id = omgp::ADDR_module_min;
    ForgedAnswer answer;
    auto fresh_node = [&] {
        Bk::put_reading(engine, id, 0, 0, 0);
        NodeRecord& n = Bk::node(engine, id);
        n.discovery = DiscoveryState::Identifying;
        n.desc_stalled_superframe = 9;
        Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, id, 0, 0);
        return &n;
    };

    SECTION("a node that is not in use ignores the answer") {
        NodeRecord* n = fresh_node();
        n->in_use = false;
        answer.set_identify(id, 0x02, 50, 0xAAAA);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->module_type == 0u);
        REQUIRE(n->desc_len == 0u);
        REQUIRE(Bk::find(engine, 0x02, 50, 0xAAAA) == nullptr);
    }
    SECTION("an undecodable answer and a wrong-opcode answer teach nothing") {
        NodeRecord* n = fresh_node();
        answer.set(omgp::OP_ERROR, id, nullptr, 0);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::Identifying);
        REQUIRE(n->module_type == 0u);
        const uint8_t one_byte[1] = {1};
        answer.set(omgp::OP_IDENTIFY, id, one_byte, sizeof one_byte); // too short for IdentifyResp
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::Identifying);
        REQUIRE(n->module_type == 0u);
        REQUIRE(n->desc_stalled_superframe == 9u);
        omgp::link::MasterEvent short_frame{};
        short_frame.kind = omgp::link::MasterEvent::Answered;
        short_frame.response.payload = answer.message;
        short_frame.response.len = 2; // shorter than an L3 header
        Bk::on_identify(engine, short_frame, 10);
        REQUIRE(n->discovery == DiscoveryState::Identifying);
    }
    SECTION("a first sight claims an entry, queues the first chunk and un-stalls the node") {
        NodeRecord* n = fresh_node();
        answer.set_identify(id, 0x03, 100, 0xBBBB);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->module_type == 0x03);
        REQUIRE(n->desc_len == 100u);
        REQUIRE(n->desc_crc == 0xBBBB);
        REQUIRE(n->discovery == DiscoveryState::ReadingDescriptor);
        REQUIRE(n->desc_stalled_superframe == 0u);
        DescriptorCacheEntry* e = Bk::find(engine, 0x03, 100, 0xBBBB);
        REQUIRE(e != nullptr);
        REQUIRE_FALSE(e->complete);
        uint8_t qid = 0;
        uint16_t qoff = 99;
        REQUIRE(next_queued(engine, qid, qoff));
        REQUIRE(qid == id);
        REQUIRE(qoff == 0u);
        REQUIRE_FALSE(next_queued(engine, qid, qoff));
    }
    SECTION("a complete cache hit goes straight to Discovered with no read") {
        NodeRecord* n = fresh_node();
        DescriptorCacheEntry& e = complete_entry(engine, 3, 0x04, 120, 0xCCCC);
        answer.set_identify(id, 0x04, 120, 0xCCCC);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::Discovered);
        REQUIRE(n->descriptor == &e);
        REQUIRE(Bk::desc_queue_size(engine) == 0u);
    }
    SECTION("an entry another node is still reading is waited on, not read twice") {
        NodeRecord* n = fresh_node();
        DescriptorCacheEntry& e = complete_entry(engine, 3, 0x05, 120, 0xDDDD);
        e.complete = false;
        answer.set_identify(id, 0x05, 120, 0xDDDD);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::ReadingDescriptor);
        REQUIRE(n->desc_stalled_superframe == 0u);
        REQUIRE(Bk::desc_queue_size(engine) == 0u);
    }
    SECTION("with no cache entry to claim the node falls back to Identifying") {
        NodeRecord* n = fresh_node();
        for (size_t i = 0; i < Bk::cache_entries(engine); ++i) {
            complete_entry(engine, i, static_cast<uint8_t>(0x60 + i), 10, 0);
            Bk::entry_mut(engine, i).refcount = 1;
        }
        answer.set_identify(id, 0x06, 120, 0xEEEE);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::Identifying);
        REQUIRE(n->module_type == 0x06);
        REQUIRE(Bk::desc_queue_size(engine) == 0u);
    }
    SECTION("an empty descriptor is rejected on arrival, never cached (#1257)") {
        // Converted from "an empty descriptor is complete on arrival" on the maintainer ruling of
        // 2026-12-21: the engine runs l3::validate_descriptor on EVERY descriptor before admitting
        // it, and zero bytes carry none of protocol-l3 §4.1's required records. Premise asserted,
        // not assumed.
        omgp::l3::DescriptorReport report{};
        REQUIRE(omgp::l3::validate_descriptor(nullptr, 0, report) != omgp::l3::Status::Ok);
        NodeRecord* n = fresh_node();
        answer.set_identify(id, 0x07, 0, omgp::l3::descriptor_crc(nullptr, 0));
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::DescriptorRejected);
        REQUIRE(n->descriptor == nullptr);
        REQUIRE(Bk::find(engine, 0x07, 0, omgp::l3::descriptor_crc(nullptr, 0)) == nullptr);
        REQUIRE(Bk::desc_queue_size(engine) == 0u);
    }
    SECTION("a full chunk ring returns the claimed entry and the node to Identifying") {
        NodeRecord* n = fresh_node();
        while (Bk::push_desc(engine, 0x7F, 0)) {
        }
        answer.set_identify(id, 0x08, 100, 0x1234);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(n->discovery == DiscoveryState::Identifying);
        REQUIRE(Bk::find(engine, 0x08, 100, 0x1234) == nullptr);
    }
}

TEST_CASE("on_desc_chunk: refusals leave the reassembly alone and spend the node's attempt "
          "[discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    Descriptor desc = make_descriptor(0x11, 0x22, 0x33, 0x09, 100);
    const uint8_t id = omgp::ADDR_module_min;
    DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x09);
    Bk::superframe(engine) = 23;
    NodeRecord& node = Bk::node(engine, id);
    ForgedAnswer answer;
    uint8_t qid = 0;
    uint16_t qoff = 0;

    // The node is not in use: ignored whole.
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 0, 0);
    node.in_use = false;
    answer.set_chunk(id, 0, desc.bytes.data(), kDescChunkMax);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    node.in_use = true;
    REQUIRE(entry.received == 0u);

    // An ERROR answer: same offset re-queued, attempt spent, nothing written.
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 17, 0);
    answer.set(omgp::OP_ERROR, id, nullptr, 0);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(node.desc_stalled_superframe == 23u);
    REQUIRE(next_queued(engine, qid, qoff));
    REQUIRE(qid == id);
    REQUIRE(qoff == 17u);
    REQUIRE(entry.received == 0u);

    // A READ_DESC answer whose body is too short for its own head: spent, but not re-queued.
    node.desc_stalled_superframe = 0;
    const uint8_t stub[2] = {0, 0};
    answer.set(omgp::OP_READ_DESC, id, stub, sizeof stub);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(node.desc_stalled_superframe == 23u);
    REQUIRE(Bk::desc_queue_size(engine) == 0u);

    // An undecodable L3 frame: re-queued as above.
    node.desc_stalled_superframe = 0;
    omgp::link::MasterEvent shortf{};
    shortf.kind = omgp::link::MasterEvent::Answered;
    shortf.response.payload = answer.message;
    shortf.response.len = 2;
    Bk::deliver_desc_chunk(engine, shortf, 10);
    REQUIRE(node.desc_stalled_superframe == 23u);
    REQUIRE(next_queued(engine, qid, qoff));

    // An offset other than the one ASKED (17 above): protocol-l3 §3.1's READ_DESC response rule
    // (#161, #110 F8) — a module fault. The read is abandoned: nothing written, nothing queued,
    // the entry freed and the node back in Identifying. (Amended for #161: this answer was
    // re-queued at the cursor under the rule this replaces.)
    entry.received = 10;
    node.desc_stalled_superframe = 0;
    answer.set_chunk(id, 11, desc.bytes.data(), 8);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(entry.received == 10u);
    REQUIRE(Bk::desc_queue_size(engine) == 0u);
    REQUIRE_FALSE(entry.in_use);
    REQUIRE(entry.filler_node == 0u); // #1362: a freed entry names nobody
    REQUIRE(node.discovery == DiscoveryState::Identifying);
    entry.in_use = true;
    entry.filler_node = id;
    node.discovery = DiscoveryState::ReadingDescriptor;

    // The ASKED offset echoed, but the reassembly does not stand there (a request queued for a
    // read of this node's that was abandoned and begun again): not a module fault, so the rule
    // above does not apply. Re-queued at the entry's own cursor, attempt spent, nothing written —
    // the case's original assertions.
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 11, 0);
    node.desc_stalled_superframe = 0;
    answer.set_chunk(id, 11, desc.bytes.data(), 8);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(node.desc_stalled_superframe == 23u);
    REQUIRE(next_queued(engine, qid, qoff));
    REQUIRE(qid == id);
    REQUIRE(qoff == 10u);
    REQUIRE(entry.received == 10u);

    // A completed entry (reclaimed or finished while in flight) is not written to.
    entry.complete = true;
    answer.set_chunk(id, 10, desc.bytes.data() + 10, 8);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(entry.received == 10u);
}

TEST_CASE("on_desc_chunk: a chunk lands at the cursor, progress un-stalls the node, and an "
          "over-long or empty chunk abandons the read [discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    Descriptor desc = make_descriptor(0x11, 0x22, 0x33, 0x09, 100);
    const uint8_t id = omgp::ADDR_module_min;
    DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x09);
    NodeRecord& node = Bk::node(engine, id);
    node.desc_stalled_superframe = 9;
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 0, 0);
    ForgedAnswer answer;

    answer.set_chunk(id, 0, desc.bytes.data(), kDescChunkMax);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE(entry.received == kDescChunkMax);
    REQUIRE(node.desc_stalled_superframe == 0u);
    for (size_t i = 0; i < kDescChunkMax; ++i) {
        REQUIRE(entry.blob[i] == desc.bytes[i]);
    }
    REQUIRE(entry.blob[kDescChunkMax] == 0u); // nothing written past the chunk
    uint8_t qid = 0;
    uint16_t qoff = 0;
    REQUIRE(next_queued(engine, qid, qoff));
    REQUIRE(qid == id);
    REQUIRE(qoff == kDescChunkMax);

    // An empty chunk short of the advertised length abandons the read.
    answer.set_chunk(id, kDescChunkMax, desc.bytes.data(), 0);
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    REQUIRE_FALSE(entry.in_use);
    REQUIRE(node.discovery == DiscoveryState::Identifying);
}

TEST_CASE("on_desc_chunk: more bytes than the advertised length has room for abandons the read, "
          "exactly the room completes it [discovery][mutation]") {
    Descriptor desc = make_descriptor(0x11, 0x22, 0x33, 0x0A, 100);
    const uint8_t id = omgp::ADDR_module_min;
    const uint16_t first = kDescChunkMax;
    const uint8_t rest = static_cast<uint8_t>(desc.bytes.size() - first);

    SECTION("one byte more than the room") {
        Rig rig;
        CoreEngine& engine = rig.engine();
        DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x0A);
        entry.received = first;
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, first, 0);
        std::vector<uint8_t> over(desc.bytes.begin() + first, desc.bytes.end());
        over.push_back(0xEE);
        ForgedAnswer answer;
        answer.set_chunk(id, first, over.data(), static_cast<uint8_t>(over.size()));
        Bk::deliver_desc_chunk(engine, answer.ev, 10);
        REQUIRE_FALSE(entry.in_use);
        REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::Identifying);
    }
    SECTION("exactly the room, with the right CRC, completes and attaches") {
        Rig rig;
        CoreEngine& engine = rig.engine();
        DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x0A);
        for (uint16_t i = 0; i < first; ++i) {
            entry.blob[i] = desc.bytes[i];
        }
        entry.received = first;
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, first, 0);
        ForgedAnswer answer;
        answer.set_chunk(id, first, desc.bytes.data() + first, rest);
        Bk::deliver_desc_chunk(engine, answer.ev, 10);
        REQUIRE(entry.complete);
        REQUIRE(entry.model_vendor == 0x11);
        REQUIRE(entry.model_hw_rev == 0x22);
        REQUIRE(entry.model_fw_rev == 0x33);
        REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::Discovered);
        REQUIRE(Bk::node(engine, id).descriptor == &entry);
    }
    SECTION("the full length with a wrong CRC is discarded") {
        Rig rig;
        CoreEngine& engine = rig.engine();
        DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x0A);
        for (uint16_t i = 0; i < first; ++i) {
            entry.blob[i] = desc.bytes[i];
        }
        entry.received = first;
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, first, 0);
        std::vector<uint8_t> bad(desc.bytes.begin() + first, desc.bytes.end());
        bad[0] ^= 0xFF;
        ForgedAnswer answer;
        answer.set_chunk(id, first, bad.data(), rest);
        Bk::deliver_desc_chunk(engine, answer.ev, 10);
        REQUIRE_FALSE(entry.complete);
        REQUIRE_FALSE(entry.in_use);
        REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::Identifying);
    }
    SECTION("a full chunk ring abandons a read that has more to ask for") {
        Rig rig;
        CoreEngine& engine = rig.engine();
        DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x0A);
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 0, 0);
        while (Bk::push_desc(engine, 0x7F, 0)) {
        }
        ForgedAnswer answer;
        answer.set_chunk(id, 0, desc.bytes.data(), kDescChunkMax);
        Bk::deliver_desc_chunk(engine, answer.ev, 10);
        REQUIRE_FALSE(entry.in_use);
        REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::Identifying);
    }
}

// --- group 4b: the schedule's own bookkeeping — cost seed, probe, tick, poll, demand order -------
// Direct drives of the scheduler on a wire that never answers (Seam4), so each case pins one
// decision the rig-level runs reach only by coincidence. Node ids avoid 0x2A: Mull's
// cxx_assign_const stores 42, and a test value equal to it cannot tell the mutant from the code.

namespace {

using omgp::link::HealthState;

constexpr uint64_t kT0 = 1000;

void enrol(CoreEngine& engine, uint8_t addr, uint64_t now) {
    Bk::health(engine).on_result(addr, true, now);
}

void fail_to_suspect(CoreEngine& engine, uint8_t addr, uint64_t now) {
    for (unsigned i = 0; i < omgp::TRUNK_suspect_after_failures; ++i) {
        Bk::health(engine).on_result(addr, false, now);
    }
}

NodeRecord& undiscovered(CoreEngine& engine, uint8_t id) {
    NodeRecord& n = Bk::node(engine, id);
    n.in_use = true;
    n.backplane_addr = omgp::ADDR_backplane_min;
    n.discovery = DiscoveryState::Undiscovered;
    return n;
}

// A node reading the descriptor keyed (type, len, crc), with that entry claimed and incomplete.
DescriptorCacheEntry& reading(CoreEngine& engine, uint8_t id, uint8_t type, uint16_t len,
                              uint16_t crc) {
    Bk::put_reading(engine, id, type, len, crc);
    DescriptorCacheEntry* e = Bk::claim(engine, type, len, crc);
    REQUIRE(e != nullptr);
    e->filler_node = id; // #1362, as in start_read()
    return *e;
}

} // namespace

TEST_CASE("cost_estimate: an unmeasured target costs two worst-case frames plus T_turn_min and "
          "T_gap at the rate in use; a measured one costs what was measured "
          "[discovery][mutation]") {
    Seam4 rig;
    for (const uint32_t rate : {omgp::TRUNK_bit_rate, omgp::TRUNK_bit_rate_fallback}) {
        Bk::wire_rate(rig.engine) = rate;
        const uint64_t frame_us =
            static_cast<uint64_t>(omgp::link::kMaxWire) * omgp::link::byte_time_us(rate);
        REQUIRE(Bk::cost_estimate(rig.engine, 0) ==
                2u * frame_us + omgp::TRUNK_T_turn_min_us + omgp::TRUNK_T_gap_us);
    }
    REQUIRE(Bk::cost_estimate(rig.engine, 777) == 777u);
}

TEST_CASE("admit_demand: after the first item, an estimate equal to what is left is admitted and "
          "one more is not [discovery][mutation]") {
    Seam4 rig;
    REQUIRE(Bk::admit_demand(rig.engine, 1000000));
    Bk::demand_issued(rig.engine) = true;
    Bk::budget(rig.engine).remaining_us = 500;
    REQUIRE(Bk::admit_demand(rig.engine, 500));
    REQUIRE_FALSE(Bk::admit_demand(rig.engine, 501));
}

TEST_CASE("reconcile_slot_map: an emptied slot clears only its own exhaustion bit "
          "[discovery][mutation]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    BackplaneRecord& bp = Bk::backplane(engine, 0x01);
    bp.exhaustion_reported[0] = 0b11;
    bp.node_id_by_slot[0] = omgp::ADDR_module_min;
    const uint8_t occupied[1] = {0b01};
    engine.reconcile_slot_map(0x01, raw_slot_map(2, occupied, occupied, 1), 0);
    REQUIRE(bp.exhaustion_reported[0] == 0b01);
}

TEST_CASE("run_superframe: the first call opens superframe 1 and ends it with the one enrolment "
          "probe [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    Transcript tr;
    Bk::set_transcript(engine, Transcript::record, &tr);

    engine.run_superframe(kT0);

    REQUIRE(tr.lines.size() == 1u);
    REQUIRE(tr.lines[0].opcode == omgp::OP_PING);
    REQUIRE(tr.lines[0].dst == omgp::ADDR_backplane_min);
    REQUIRE(Bk::tx_kind(engine) == 3);
    REQUIRE(Bk::probe_issued(engine));
    REQUIRE(Bk::phase_closed(engine));
    REQUIRE(Bk::superframe_open(engine));
    REQUIRE(Bk::wire_rate(engine) == omgp::TRUNK_bit_rate);
    REQUIRE(rig.wire.rate == omgp::TRUNK_bit_rate);
}

TEST_CASE("run_superframe: a probe at a rate the wire is not using switches the wire and the "
          "engine's record of it [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    Bk::health(engine).set_bit_rate(omgp::TRUNK_bit_rate_fallback);

    engine.run_superframe(kT0);

    REQUIRE(Bk::tx_kind(engine) == 3);
    REQUIRE_FALSE(rig.wire.sent.empty());
    REQUIRE(rig.wire.rate == omgp::TRUNK_bit_rate_fallback);
    REQUIRE(Bk::wire_rate(engine) == omgp::TRUNK_bit_rate_fallback);
}

TEST_CASE("open_superframe: runs the health tick, so a SUSPECT node that has waited out "
          "TRUNK_offline_after_suspect_ms goes OFFLINE [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    enrol(engine, 0x01, kT0);
    enrol(engine, 0x02, kT0);
    fail_to_suspect(engine, 0x01, kT0);
    REQUIRE(Bk::health(engine).state(0x01) == HealthState::SUSPECT);
    REQUIRE_FALSE(Bk::health(engine).bus_fault());

    Bk::open_superframe(engine, kT0 + omgp::TRUNK_offline_after_suspect_ms * 1000ull + 1u);

    REQUIRE(Bk::health(engine).state(0x01) == HealthState::OFFLINE);
    REQUIRE(Bk::health(engine).state(0x02) == HealthState::ENROLLED);
}

TEST_CASE("status poll phase: the highest backplane address is polled, and GET_STATUS and "
          "BP_SLOT_MAP alternate by superframe parity [discovery][mutation]") {
    SECTION("ADDR_backplane_max is polled") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Transcript tr;
        Bk::set_transcript(engine, Transcript::record, &tr);
        enrol(engine, omgp::ADDR_backplane_max, kT0);

        engine.run_superframe(kT0);

        REQUIRE(tr.lines.size() == 1u);
        REQUIRE(tr.lines[0].dst == omgp::ADDR_backplane_max);
        REQUIRE(tr.lines[0].opcode == omgp::OP_BP_SLOT_MAP);
    }
    SECTION("an odd superframe polls BP_SLOT_MAP") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Transcript tr;
        Bk::set_transcript(engine, Transcript::record, &tr);
        enrol(engine, 0x01, kT0);

        engine.run_superframe(kT0);

        REQUIRE(Bk::superframe(engine) == 1u);
        REQUIRE(tr.lines.size() == 1u);
        REQUIRE(tr.lines[0].opcode == omgp::OP_BP_SLOT_MAP);
        REQUIRE(Bk::tx_kind(engine) == 2);
    }
    SECTION("an even superframe polls GET_STATUS") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Transcript tr;
        Bk::set_transcript(engine, Transcript::record, &tr);
        enrol(engine, 0x01, kT0);
        Bk::superframe(engine) = 1;

        engine.run_superframe(kT0);

        REQUIRE(Bk::superframe(engine) == 2u);
        REQUIRE(tr.lines.size() == 1u);
        REQUIRE(tr.lines[0].opcode == omgp::OP_GET_STATUS);
        REQUIRE(Bk::tx_kind(engine) == 1);
    }
}

TEST_CASE("status poll phase: a poll that is issued is marked polled, so a SUSPECT backplane is "
          "not due again straight away [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    Transcript tr;
    Bk::set_transcript(engine, Transcript::record, &tr);
    enrol(engine, 0x01, kT0);
    enrol(engine, 0x02, kT0);
    fail_to_suspect(engine, 0x01, kT0);
    const uint64_t now = kT0 + omgp::link::kSuspectPollPeriod_us + 1u;
    REQUIRE(Bk::health(engine).poll_due(0x01, now));

    engine.run_superframe(now);

    REQUIRE(tr.lines.size() == 1u);
    REQUIRE(tr.lines[0].dst == 0x01);
    REQUIRE(Bk::health(engine).state(0x01) == HealthState::SUSPECT);
    REQUIRE_FALSE(Bk::health(engine).poll_due(0x01, now));
    REQUIRE(Bk::health(engine).poll_due(0x02, now));
}

TEST_CASE(
    "descriptor read #1257: a CRC-correct blob holding only an unrecognised record (so no "
    "MODEL_ID, nor any other required record) is rejected, not cached [discovery][mutation]") {
    // Converted on the maintainer ruling of 2026-12-21 (#1257): the engine runs
    // l3::validate_descriptor before admitting, and this blob fails its required-record check.
    // Before the ruling the same bytes completed and attached with zero MODEL_ID keys. The
    // unknown record itself is still skipped by length (protocol-l3 §4, CLAUDE.md rule 7) — that
    // is what the validator does with it — so what rejects the blob is what is MISSING.
    const uint8_t id = omgp::ADDR_module_min + 4u;
    Descriptor desc;
    desc.bytes = {0xF0, 2, 0xA5, 0xA5};
    desc.crc = omgp::l3::descriptor_crc(desc.bytes.data(), desc.bytes.size());
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(desc.bytes.data(), desc.bytes.size(), report) ==
            omgp::l3::Status::MissingRequired);
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x09);
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 0, 0);
    ForgedAnswer answer;
    answer.set_chunk(id, 0, desc.bytes.data(), static_cast<uint8_t>(desc.bytes.size()));

    Bk::deliver_desc_chunk(engine, answer.ev, 10);

    REQUIRE_FALSE(entry.complete);
    REQUIRE_FALSE(entry.in_use);
    REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::DescriptorRejected);
    REQUIRE(Bk::node(engine, id).descriptor == nullptr);
}

TEST_CASE("issue_demand: a queued chunk is issued for its own node at its own offset, and with a "
          "bus fault declared nothing is issued [discovery][mutation]") {
    SECTION("the queued chunk goes out") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        reading(engine, 0x10, 0x05, 100, 0x1111);
        REQUIRE(Bk::push_desc(engine, 0x10, 17));

        REQUIRE(Bk::issue_demand(engine, kT0));

        REQUIRE(Bk::tx_kind(engine) == 5);
        REQUIRE(Bk::tx_node(engine) == 0x10);
        REQUIRE(Bk::tx_offset(engine) == 17u);
        REQUIRE(Bk::desc_queue_size(engine) == 0u);
        REQUIRE_FALSE(Bk::desc_held(engine));
        REQUIRE(Bk::demand_issued(engine));
    }
    SECTION("a bus fault silences demand traffic") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        enrol(engine, 0x01, kT0);
        fail_to_suspect(engine, 0x01, kT0);
        REQUIRE(Bk::health(engine).bus_fault());
        undiscovered(engine, 0x10);

        REQUIRE_FALSE(Bk::issue_demand(engine, kT0));

        REQUIRE(rig.wire.sent.empty());
        REQUIRE(Bk::node(engine, 0x10).discovery == DiscoveryState::Undiscovered);
    }
}

TEST_CASE("issue_demand: an item the budget cannot admit is held at the head and issued once it "
          "can be [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    reading(engine, 0x10, 0x05, 100, 0x1111).received = 7;
    Bk::node(engine, 0x10).last_measured_duration_us = 500;
    Bk::demand_issued(engine) = true;
    Bk::budget(engine).remaining_us = 100;
    REQUIRE(Bk::push_desc(engine, 0x10, 7));

    REQUIRE_FALSE(Bk::issue_demand(engine, kT0));
    REQUIRE(Bk::desc_held(engine));
    REQUIRE(Bk::desc_queue_size(engine) == 0u);
    REQUIRE(rig.wire.sent.empty());

    Bk::budget(engine).remaining_us = 1000;
    REQUIRE(Bk::issue_demand(engine, kT0));
    REQUIRE_FALSE(Bk::desc_held(engine));
    REQUIRE(Bk::tx_node(engine) == 0x10);
    REQUIRE(Bk::tx_offset(engine) == 7u);
    REQUIRE_FALSE(rig.wire.sent.empty());
}

TEST_CASE("resume_desc_read: no entry sends the node back to IDENTIFY, a complete entry "
          "discovers it, and an incomplete one resumes at what it holds if the budget admits it "
          "[discovery][mutation]") {
    SECTION("no entry") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Bk::put_reading(engine, 0x10, 0x05, 100, 0x1111);
        REQUIRE(Bk::resume_desc_read(engine, 0x10, kT0) == 0);
        REQUIRE(Bk::node(engine, 0x10).discovery == DiscoveryState::Identifying);
        REQUIRE(rig.wire.sent.empty());
    }
    SECTION("a complete entry") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        DescriptorCacheEntry& entry = complete_entry(engine, 0, 0x05, 100, 0x1111);
        Bk::put_reading(engine, 0x10, 0x05, 100, 0x1111);
        REQUIRE(Bk::resume_desc_read(engine, 0x10, kT0) == 0);
        REQUIRE(Bk::node(engine, 0x10).discovery == DiscoveryState::Discovered);
        REQUIRE(Bk::node(engine, 0x10).descriptor == &entry);
        REQUIRE(entry.refcount == 1u);
        REQUIRE(rig.wire.sent.empty());
    }
    SECTION("an incomplete entry") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        reading(engine, 0x10, 0x05, 100, 0x1111).received = 17;
        Bk::node(engine, 0x10).last_measured_duration_us = 500;
        Bk::demand_issued(engine) = true;
        Bk::budget(engine).remaining_us = 100;
        REQUIRE(Bk::resume_desc_read(engine, 0x10, kT0) == 2);
        REQUIRE(rig.wire.sent.empty());

        Bk::budget(engine).remaining_us = 1000;
        REQUIRE(Bk::resume_desc_read(engine, 0x10, kT0) == 1);
        REQUIRE(Bk::tx_node(engine) == 0x10);
        REQUIRE(Bk::tx_offset(engine) == 17u);
        REQUIRE_FALSE(rig.wire.sent.empty());
    }
}

TEST_CASE("issue_demand: the recovery sweep reaches ADDR_module_max, stops at the first node it "
          "issues for, and carries on past one that issues nothing [discovery][mutation]") {
    SECTION("the last id in the pool") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        reading(engine, omgp::ADDR_module_max, 0x05, 100, 0x1111);

        REQUIRE(Bk::issue_demand(engine, kT0));
        REQUIRE(Bk::tx_node(engine) == omgp::ADDR_module_max);
        REQUIRE(Bk::tx_kind(engine) == 5);
    }
    SECTION("a node with no entry is passed over for the next") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Bk::put_reading(engine, 0x10, 0x05, 100, 0x1111);
        reading(engine, 0x11, 0x06, 100, 0x2222);

        REQUIRE(Bk::issue_demand(engine, kT0));
        REQUIRE(Bk::tx_node(engine) == 0x11);
        REQUIRE(Bk::node(engine, 0x10).discovery == DiscoveryState::Identifying);
    }
}

TEST_CASE("issue_demand: a chunk HELD for an unreachable target does not withhold the recovery "
          "sweep from another node whose read was interrupted [discovery][mutation]") {
    // #1352, red team PR #1527 round 1, finding 1. The hold keeps an unreachable module's own
    // chunk off the trunk; it must not keep the sweep — the ONLY pass that serves a node left in
    // ReadingDescriptor with NOTHING queued — from every other node, which is User Story 1 AS3's
    // "does not block the discovery of any other slot or backplane".
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    const uint8_t down = omgp::ADDR_module_min;
    const uint8_t up = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
    // `down`: unreachable on its own account, its chunk queued and its entry incomplete — so the
    // sweep WOULD resume it, and the assertions below can tell the skip from a sweep that simply
    // found nothing to do.
    reading(engine, down, 0x05, 100, 0x1111).received = 7;
    Bk::node(engine, down).suspect_or_worse = true;
    Bk::node(engine, down).last_measured_duration_us = 10;
    REQUIRE(Bk::push_desc(engine, down, 7));
    // `up`: reachable, in ReadingDescriptor with no entry of its own and nothing queued — what an
    // abandoned read leaves behind (resume_desc_read() sends such a node back to IDENTIFY).
    Bk::put_reading(engine, up, 0x06, 100, 0x2222);
    Bk::node(engine, up).last_measured_duration_us = 10;
    // Room for either node's transaction, so it is the hold and not the budget that decides.
    Bk::budget(engine).remaining_us = 1000;

    SECTION("this superframe has already issued demand traffic, so the hold is in force") {
        Bk::demand_issued(engine) = true;

        (void)Bk::issue_demand(engine, kT0);

        CHECK(Bk::node(engine, up).discovery == DiscoveryState::Identifying);
        // And the held module was still not addressed: the sweep skips it exactly as the ring
        // does, rather than being withheld on its account.
        CHECK_FALSE(Bk::read_desc_outstanding(engine));
        CHECK(Bk::desc_queue_size(engine) == 1u);
        CHECK(Bk::node(engine, down).discovery == DiscoveryState::ReadingDescriptor);
    }
    SECTION("CONTROL 1: with nothing issued yet, the REACHABLE node's own work still goes first") {
        // The same fixture with the one input that differs, so a sweep that never ran for any
        // other reason cannot be read as the finding above. Reachable work of ANY pass outranks
        // the fallback, not only an earlier RING's (#1352, red team PR #1527 round 2, finding 1):
        // the sweep sends `up`'s abandoned read back to IDENTIFY and that IDENTIFY is this
        // superframe's one demand item, with the chunk held exactly as above.
        Bk::demand_issued(engine) = false;

        REQUIRE(Bk::issue_demand(engine, kT0));

        CHECK(Bk::tx_node(engine) == up);
        CHECK_FALSE(Bk::read_desc_outstanding(engine));
        CHECK(Bk::desc_queue_size(engine) == 1u);
        CHECK(Bk::node(engine, down).discovery == DiscoveryState::ReadingDescriptor);
    }
    SECTION("CONTROL 2: with nothing issued yet and no reachable work anywhere, the held chunk "
            "takes its fallback turn") {
        // The second input: `up` already identified and discovered, so the sweep and the IDENTIFY
        // scan both have nothing, and the hold is the only thing that was keeping the chunk back.
        // Together with CONTROL 1 this isolates both of the engine's inputs, and it is what makes
        // the section above a HOLD rather than a ring the engine never reached.
        Bk::demand_issued(engine) = false;
        Bk::node(engine, up).discovery = DiscoveryState::Discovered;

        REQUIRE(Bk::issue_demand(engine, kT0));

        CHECK(Bk::tx_node(engine) == down);
        CHECK(Bk::read_desc_outstanding(engine));
    }
}

TEST_CASE("issue_demand: a reachable module's chunk is found behind any number of held ones "
          "[discovery][mutation]") {
    // #1352: the rotation looks at the whole chunk ring. The recovery sweep would read from `up`
    // too, without its queued item, so it is the ring that shows which of them did.
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    const uint8_t down = omgp::ADDR_module_min;
    const uint8_t up = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
    reading(engine, down, 0x05, 100, 0x1111).received = 7;
    Bk::node(engine, down).suspect_or_worse = true;
    reading(engine, up, 0x06, 100, 0x2222).received = 7;
    for (size_t i = 0; i + 1u < omgp::LIMIT_max_nodes; ++i) {
        REQUIRE(Bk::push_desc(engine, down, 7));
    }
    REQUIRE(Bk::push_desc(engine, up, 7));
    REQUIRE(Bk::issue_demand(engine, kT0));
    CHECK(Bk::tx_node(engine) == up);
    CHECK(Bk::read_desc_outstanding(engine));
    CHECK(Bk::desc_queue_size(engine) == omgp::LIMIT_max_nodes - 1u);
}

TEST_CASE("issue_demand: a turn goes to the unreachable module's own demand, the interrupted read "
          "the recovery sweep serves included, and to nobody else's [discovery][mutation]") {
    // #1352, maintainer ruling 2026-12-27. `down` unreachable on its own account, `up` owed an
    // IDENTIFY that would otherwise take every superframe's slot.
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    const uint8_t down = omgp::ADDR_module_min;
    const uint8_t up = static_cast<uint8_t>(omgp::ADDR_module_min + 1u);
    reading(engine, down, 0x05, 100, 0x1111).received = 7;
    Bk::node(engine, down).suspect_or_worse = true;
    undiscovered(engine, up);
    Bk::turn_wait(engine) = omgp::core::kUnreachableTurnSuperframes;

    SECTION("an interrupted read with nothing queued is resumed") {
        REQUIRE(Bk::issue_demand(engine, kT0));
        CHECK(Bk::tx_node(engine) == down);
        CHECK(Bk::read_desc_outstanding(engine));
        CHECK(Bk::turn_wait(engine) == 0u);
    }
    SECTION("and so is one whose last chunk made no progress, which a failed turn leaves") {
        Bk::node(engine, down).desc_stalled_superframe = 5;
        REQUIRE(Bk::issue_demand(engine, kT0));
        CHECK(Bk::tx_node(engine) == down);
        CHECK(Bk::read_desc_outstanding(engine));
        CHECK(Bk::turn_wait(engine) == 0u);
    }
    SECTION("CONTROL: before the turn is due, the reachable module's IDENTIFY goes out") {
        Bk::turn_wait(engine) = omgp::core::kUnreachableTurnSuperframes - 1u;
        REQUIRE(Bk::issue_demand(engine, kT0));
        CHECK(Bk::tx_node(engine) == up);
    }
    SECTION("with nothing owed to it, the slot is the reachable module's and the turn stays due") {
        Bk::node(engine, down).discovery = DiscoveryState::Discovered;
        REQUIRE(Bk::issue_demand(engine, kT0));
        CHECK(Bk::tx_node(engine) == up);
        CHECK(Bk::turn_wait(engine) == omgp::core::kUnreachableTurnSuperframes);
    }
}

TEST_CASE("issue_demand: IDENTIFY and the stalled-read retry alternate by superframe parity, and "
          "the second is tried when the first has nothing [discovery][mutation]") {
    auto stalled_and_undiscovered = [](Seam4& rig, uint32_t superframe) {
        CoreEngine& engine = rig.engine;
        reading(engine, 0x10, 0x05, 100, 0x1111);
        Bk::node(engine, 0x10).desc_stalled_superframe = 5;
        undiscovered(engine, 0x11);
        Bk::superframe(engine) = superframe;
    };
    SECTION("an odd superframe retries the stalled read first") {
        Seam4 rig;
        stalled_and_undiscovered(rig, 3);
        REQUIRE(Bk::issue_demand(rig.engine, kT0));
        REQUIRE(Bk::tx_kind(rig.engine) == 5);
        REQUIRE(Bk::tx_node(rig.engine) == 0x10);
    }
    SECTION("an even superframe identifies first") {
        Seam4 rig;
        stalled_and_undiscovered(rig, 4);
        REQUIRE(Bk::issue_demand(rig.engine, kT0));
        REQUIRE(Bk::tx_kind(rig.engine) == 4);
        REQUIRE(Bk::tx_node(rig.engine) == 0x11);
    }
    SECTION("an odd superframe with nothing stalled still identifies") {
        Seam4 rig;
        undiscovered(rig.engine, 0x11);
        Bk::superframe(rig.engine) = 3;
        REQUIRE(Bk::issue_demand(rig.engine, kT0));
        REQUIRE(Bk::tx_kind(rig.engine) == 4);
        REQUIRE(Bk::tx_node(rig.engine) == 0x11);
    }
    SECTION("an even superframe's retry pass sends a stalled node with no entry back to "
            "Identifying, and that is all it issues") {
        Seam4 rig;
        Bk::put_reading(rig.engine, 0x10, 0x05, 100, 0x1111);
        Bk::node(rig.engine, 0x10).desc_stalled_superframe = 5;
        Bk::superframe(rig.engine) = 4;
        REQUIRE_FALSE(Bk::issue_demand(rig.engine, kT0));
        REQUIRE(Bk::node(rig.engine, 0x10).discovery == DiscoveryState::Identifying);
        REQUIRE(rig.wire.sent.empty());
    }
    SECTION("an even superframe with nothing to identify still retries the stalled read") {
        Seam4 rig;
        reading(rig.engine, 0x10, 0x05, 100, 0x1111);
        Bk::node(rig.engine, 0x10).desc_stalled_superframe = 5;
        Bk::superframe(rig.engine) = 4;
        REQUIRE(Bk::issue_demand(rig.engine, kT0));
        REQUIRE(Bk::tx_kind(rig.engine) == 5);
        REQUIRE(Bk::tx_node(rig.engine) == 0x10);
    }
}

TEST_CASE("scan_identify: the scan starts at its cursor, wraps the id pool, and leaves the cursor "
          "one past the id it issued for [discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    const uint8_t target = omgp::ADDR_module_min + 3u;
    undiscovered(engine, target);
    undiscovered(engine, omgp::ADDR_module_min + 85u);
    Bk::identify_cursor(engine) = 100;

    REQUIRE(Bk::scan_identify(engine, kT0) == 1);

    REQUIRE(Bk::tx_node(engine) == target);
    REQUIRE(Bk::tx_kind(engine) == 4);
    REQUIRE(Bk::identify_cursor(engine) == 4u);
}

TEST_CASE("retry_stalled_desc: the retry starts at its cursor, wraps the id pool, leaves the "
          "cursor one past the node it served, and passes over a node that has nothing to resume "
          "[discovery][mutation]") {
    SECTION("wrapping from a high cursor") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        const uint8_t target = omgp::ADDR_module_min + 3u;
        reading(engine, target, 0x05, 100, 0x1111);
        reading(engine, omgp::ADDR_module_min + 85u, 0x06, 100, 0x2222);
        Bk::node(engine, target).desc_stalled_superframe = 5;
        Bk::node(engine, omgp::ADDR_module_min + 85u).desc_stalled_superframe = 5;
        Bk::desc_retry_cursor(engine) = 100;

        REQUIRE(Bk::retry_stalled_desc(engine, kT0) == 1);

        REQUIRE(Bk::tx_node(engine) == target);
        REQUIRE(Bk::desc_retry_cursor(engine) == 4u);
    }
    SECTION("from the start of the pool") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        const uint8_t target = omgp::ADDR_module_min + 5u;
        reading(engine, target, 0x05, 100, 0x1111);
        Bk::node(engine, target).desc_stalled_superframe = 5;
        Bk::desc_retry_cursor(engine) = 0;

        REQUIRE(Bk::retry_stalled_desc(engine, kT0) == 1);

        REQUIRE(Bk::tx_node(engine) == target);
        REQUIRE(Bk::desc_retry_cursor(engine) == 6u);
    }
    SECTION("a stalled node with no entry does not end the pass") {
        Seam4 rig;
        CoreEngine& engine = rig.engine;
        Bk::put_reading(engine, omgp::ADDR_module_min + 1u, 0x05, 100, 0x1111);
        Bk::node(engine, omgp::ADDR_module_min + 1u).desc_stalled_superframe = 5;
        const uint8_t second = omgp::ADDR_module_min + 2u;
        reading(engine, second, 0x06, 100, 0x2222);
        Bk::node(engine, second).desc_stalled_superframe = 5;

        REQUIRE(Bk::retry_stalled_desc(engine, kT0) == 1);

        REQUIRE(Bk::tx_node(engine) == second);
        REQUIRE(Bk::node(engine, omgp::ADDR_module_min + 1u).discovery ==
                DiscoveryState::Identifying);
    }
}

TEST_CASE("begin_desc_chunk: the offset asked for is the offset recorded for the answer "
          "[discovery][mutation]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    undiscovered(engine, 0x10);
    REQUIRE(Bk::begin_desc_chunk(engine, 0x10, 17, kT0));
    REQUIRE(Bk::tx_offset(engine) == 17u);
    REQUIRE(Bk::tx_node(engine) == 0x10);
    REQUIRE(Bk::demand_issued(engine));
}

// =================================================================================================
// #1356: IDENTIFY and BP_SLOT_MAP answers are accepted only from the node that was asked
// =================================================================================================
//
// protocol-l3 §3: a response's node_id is its source. Both forged ids below name a module in the
// answering backplane's own slots, which #158's receiver rule (trunk §5) accepts.

namespace {

constexpr uint32_t kForgedSuperframes = 12;

} // namespace

TEST_CASE("#1356: an IDENTIFY answer naming another slot's module teaches the asked node nothing; "
          "the node stays Identifying, is asked again, and a faithful answer then identifies it") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t bp = omgp::ADDR_backplane_min;
    // Two DIFFERENT descriptors, so a foreign identity would start a read rather than hit the
    // cache.
    const Descriptor first = make_descriptor(0x1356, 1, 1, omgp::MODULE_TYPE_CODES[0], 80);
    const Descriptor second = make_descriptor(0x1357, 1, 1, omgp::MODULE_TYPE_CODES[1], 90);
    BackplaneScript script{bp, 2, 0b01u, omgp::MODULE_TYPE_CODES[0], &first, false, false};
    rig.install(script);
    rig.run_until([&] { return rig.discovered_count() == 1u; }, kConvergeSuperframes, byte_us());
    const uint8_t other = rig.in_use_ids().at(0);

    // The module in slot 1 arrives; every answer from here names slot 0's module.
    script.module_type = omgp::MODULE_TYPE_CODES[1];
    script.descriptor = &second;
    rig.reoccupy(script, 0b11u, 0b10u);
    const uint8_t bits[1] = {0b11u};
    omgp::l3::BpSlotMapResp map{};
    map.slot_count = 2;
    map.occupied.data = bits;
    map.occupied.len = 1;
    map.changed.data = bits;
    map.changed.len = 1;
    engine.reconcile_slot_map(bp, map, rig.now_us());
    REQUIRE(rig.in_use_count() == 2u);
    const uint8_t asked = rig.in_use_ids().at(1);
    REQUIRE(asked != other);
    rig.node().set_answer_node_id(bp, other);

    rig.run_to_superframe(rig.transcript().last_superframe() + kForgedSuperframes, byte_us());

    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, asked) >= 2u); // asked, and asked again
    const NodeRecord& node = Bk::node(engine, asked);
    CHECK(engine.discovery_state(asked) == DiscoveryState::Identifying);
    CHECK(node.module_type == 0u);
    CHECK(node.desc_len == 0u);
    CHECK(node.desc_crc == 0u);
    CHECK_FALSE(node.attach_crc_known);
    CHECK(node.attach_crc == 0u);
    CHECK(Bk::find(engine, omgp::MODULE_TYPE_CODES[1], static_cast<uint16_t>(second.bytes.size()),
                   second.crc) == nullptr);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, asked) == 0u);
    CHECK(engine.discarded_responses(bp) == 0u); // #158's rule refused none of them

    // The accepted-path twin: the same rig, answering faithfully.
    rig.node().clear_answer_node_id(bp);
    rig.run_until([&] { return engine.discovery_state(asked) == DiscoveryState::Discovered; },
                  kConvergeSuperframes, byte_us());
    CHECK(node.module_type == omgp::MODULE_TYPE_CODES[1]);
    CHECK(node.desc_crc == second.crc);
}

TEST_CASE("#1356: a BP_SLOT_MAP answer naming one of the backplane's own modules is not reconciled "
          "— it assigns no slot and releases none; the faithful answer then does") {
    // What the forged map says, and how many ids are in use once a faithful one is believed.
    struct Case {
        uint32_t occupied;
        size_t in_use_after;
    };
    const Case c = GENERATE(Case{0b11u, 2u}, Case{0b00u, 0u});
    INFO("forged occupancy " << c.occupied);
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t bp = omgp::ADDR_backplane_min;
    const Descriptor desc = make_descriptor(0x1356, 1, 1, omgp::MODULE_TYPE_CODES[0], 80);
    const BackplaneScript script{bp, 2, 0b01u, omgp::MODULE_TYPE_CODES[0], &desc, false, false};
    rig.install(script);
    rig.run_until([&] { return rig.discovered_count() == 1u; }, kConvergeSuperframes, byte_us());
    const uint8_t module = rig.in_use_ids().at(0);

    rig.reoccupy(script, c.occupied, 0b11u);
    rig.node().set_answer_node_id(bp, module);
    const size_t polls_before = rig.transcript().count_for(omgp::OP_BP_SLOT_MAP, bp);
    rig.run_to_superframe(rig.transcript().last_superframe() + kForgedSuperframes, byte_us());

    REQUIRE(rig.transcript().count_for(omgp::OP_BP_SLOT_MAP, bp) >= polls_before + 2u);
    CHECK(rig.in_use_count() == 1u);
    CHECK(engine.node_in_use(module));
    CHECK(engine.discovery_state(module) == DiscoveryState::Discovered);
    CHECK(engine.discarded_responses(bp) == 0u);

    rig.node().clear_answer_node_id(bp); // the accepted-path twin
    rig.run_until([&] { return rig.in_use_count() == c.in_use_after; }, kConvergeSuperframes,
                  byte_us());
}

TEST_CASE("#1356: scope boundary — a READ_DESC answer naming the backplane, not the module asked, "
          "is still accepted") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const Descriptor desc = make_descriptor(0x1, 0x2, 0x3, 0x01, 100);
    const uint16_t len = static_cast<uint16_t>(desc.bytes.size());
    Bk::put_reading(engine, omgp::ADDR_module_min, 0x01, len, desc.crc);
    DescriptorCacheEntry* e = Bk::claim(engine, 0x01, len, desc.crc);
    REQUIRE(e != nullptr);
    e->filler_node = omgp::ADDR_module_min; // #1362, as in start_read()
    ForgedAnswer chunk;
    chunk.set_chunk(omgp::ADDR_backplane_min, 0, desc.bytes.data(), 40);
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, omgp::ADDR_module_min, 0, 0);
    Bk::complete_request(engine, chunk.ev, 20);
    CHECK(e->received == 40u);
}

// =================================================================================================
// #1362 (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
// design choices", item 2): one module fills a descriptor cache entry at a time. What the waiting
// module's record, the chunk ring and the entry do, one decision at a time; the rig-level outcomes
// are test_core_descriptor_admission.cpp's `#1362: ...` cases.
// =================================================================================================

namespace {

constexpr uint8_t kFiller = 0x10;
constexpr uint8_t kWaiter = 0x11;

// kFiller filling the entry keyed (0x05, 100, 0x1111), 17 bytes in, and kWaiter waiting on it.
DescriptorCacheEntry& filled_and_waited_on(CoreEngine& engine) {
    DescriptorCacheEntry& entry = reading(engine, kFiller, 0x05, 100, 0x1111);
    entry.received = 17;
    Bk::put_reading(engine, kWaiter, 0x05, 100, 0x1111);
    return entry;
}

} // namespace

TEST_CASE("#1362: resume_desc_read() issues nothing for a waiter, charges it nothing and leaves it "
          "waiting; the filler's own read resumes [discovery]") {
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    DescriptorCacheEntry& entry = filled_and_waited_on(engine);

    CHECK(Bk::resume_desc_read(engine, kWaiter, kT0) == 0);
    CHECK(rig.wire.sent.empty());
    CHECK(Bk::node(engine, kWaiter).desc_requests == 0u);
    CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
    CHECK(entry.in_use);
    CHECK(entry.received == 17u);

    // protocol-l3 §4's budget is asked about only where a READ_DESC would be issued, so one that
    // an earlier read of this attach has spent does not end the wait.
    Bk::node(engine, kWaiter).desc_requests = omgp::LIMIT_desc_read_attempt_budget;
    CHECK(Bk::resume_desc_read(engine, kWaiter, kT0) == 0);
    CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
    CHECK(entry.in_use);

    CHECK(Bk::resume_desc_read(engine, kFiller, kT0) == 1);
    CHECK(Bk::tx_node(engine) == kFiller);
    CHECK(Bk::tx_offset(engine) == 17u);
    CHECK(Bk::node(engine, kFiller).desc_requests == 1u);
}

TEST_CASE(
    "#1362: a waiter abandons the read of a filler whose backplane is down, unless its own is "
    "down too [discovery]") {
    // #1352 may send such a filler nothing, so protocol-l3 §4's budget would not bound the wait.
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    DescriptorCacheEntry& entry = filled_and_waited_on(engine);
    enrol(engine, 0x01, kT0);
    enrol(engine, 0x02, kT0);
    REQUIRE(Bk::node(engine, kFiller).backplane_addr == 0x01);
    fail_to_suspect(engine, 0x01, kT0);
    REQUIRE(Bk::health(engine).state(0x01) == HealthState::SUSPECT);
    REQUIRE(Bk::health(engine).state(0x02) == HealthState::ENROLLED);

    SECTION("the waiter can read: the entry is freed and it starts from IDENTIFY") {
        Bk::node(engine, kWaiter).backplane_addr = 0x02;
        CHECK(Bk::resume_desc_read(engine, kWaiter, kT0) == 0);
        CHECK_FALSE(entry.in_use);
        CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::Identifying);
    }
    SECTION("the waiter is behind the same backplane: the bytes read so far are kept") {
        CHECK(Bk::resume_desc_read(engine, kWaiter, kT0) == 0);
        CHECK(entry.in_use);
        CHECK(entry.received == 17u);
        CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
    }
    CHECK(rig.wire.sent.empty());
}

TEST_CASE("#1362: a queued chunk naming a node that only waits on the entry is dropped, and the "
          "filler's own is issued [discovery]") {
    // What an abandoned read leaves in the ring when its module then joins another's read.
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    filled_and_waited_on(engine);
    Bk::node(engine, kWaiter).desc_requests = omgp::LIMIT_desc_read_attempt_budget;
    REQUIRE(Bk::push_desc(engine, kWaiter, 17));
    REQUIRE(Bk::push_desc(engine, kFiller, 17));

    REQUIRE(Bk::issue_demand(engine, kT0));

    CHECK(Bk::tx_node(engine) == kFiller);
    CHECK(Bk::tx_offset(engine) == 17u);
    CHECK(Bk::desc_queue_size(engine) == 0u);
    // Dropped before the budget is asked about: the waiter is not made unreadable by it.
    CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
}

TEST_CASE(
    "#1362: on_desc_chunk() writes nothing, frees nothing and queues nothing on the answer of "
    "a node that is not filling the entry [discovery]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = filled_and_waited_on(engine);
    const std::vector<uint8_t> bytes(kDescChunkMax, 0xABu);
    ForgedAnswer answer;
    Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, kWaiter, 17, 0);
    SECTION("the very chunk the entry wants next") {
        answer.set_chunk(kWaiter, 17, bytes.data(), 10);
    }
    SECTION("an offset nobody asked for") {
        answer.set_chunk(kWaiter, 18, bytes.data(), 10);
    }
    SECTION("an empty chunk while bytes remain") {
        answer.set_chunk(kWaiter, 17, bytes.data(), 0);
    }
    SECTION("more bytes than the entry has room for") {
        entry.received = 90;
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, kWaiter, 90, 0);
        answer.set_chunk(kWaiter, 90, bytes.data(), 11);
    }
    SECTION("an ERROR") {
        const uint8_t busy[1] = {omgp::ERR_BUSY};
        answer.set(omgp::OP_ERROR, kWaiter, busy, sizeof busy);
    }
    const uint16_t held = entry.received;
    Bk::deliver_desc_chunk(engine, answer.ev, 10);
    CHECK(entry.in_use);
    CHECK_FALSE(entry.complete);
    CHECK(entry.received == held);
    CHECK(entry.blob[held] == 0u);
    CHECK(Bk::desc_queue_size(engine) == 0u);
    CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
    CHECK(Bk::node(engine, kFiller).discovery == DiscoveryState::ReadingDescriptor);
}

TEST_CASE("#1362: a module made unreadable by a changed desc_crc does not take the entry another "
          "module is filling under its old key [discovery]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    DescriptorCacheEntry& entry = filled_and_waited_on(engine);
    NodeRecord& changed = Bk::node(engine, kWaiter);
    changed.discovery = DiscoveryState::Identifying; // its own read of this key was abandoned
    changed.attach_crc_known = true;
    changed.attach_crc = 0x1111;
    ForgedAnswer answer;
    answer.set_identify(kWaiter, 0x05, 100, 0x2222);
    Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, kWaiter, 0, 0);
    Bk::on_identify(engine, answer.ev, 10);
    REQUIRE(changed.discovery == DiscoveryState::DescriptorUnreadable);
    CHECK(entry.in_use);
    CHECK(entry.received == 17u);
    CHECK(Bk::node(engine, kFiller).discovery == DiscoveryState::ReadingDescriptor);
}

TEST_CASE("#1362/FR-010: a departing filler frees the entry it was filling and no other; a "
          "departing waiter frees nothing [discovery]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const uint8_t all[1] = {0b111};
    engine.reconcile_slot_map(0x01, raw_slot_map(3, all, all, 1), 0);
    const uint8_t other = 0x12;
    REQUIRE(Bk::backplane(engine, 0x01).node_id_by_slot[0] == kFiller);
    REQUIRE(Bk::backplane(engine, 0x01).node_id_by_slot[1] == kWaiter);
    REQUIRE(Bk::backplane(engine, 0x01).node_id_by_slot[2] == other);

    SECTION("slots reporting empty") {
        DescriptorCacheEntry& entry = filled_and_waited_on(engine);
        DescriptorCacheEntry& others = reading(engine, other, 0x06, 100, 0x2222);
        const uint8_t waiter_gone[1] = {0b101};
        engine.reconcile_slot_map(0x01, raw_slot_map(3, waiter_gone, waiter_gone, 1), 0);
        REQUIRE_FALSE(Bk::node(engine, kWaiter).in_use);
        CHECK(entry.in_use);
        const uint8_t filler_gone[1] = {0b100};
        engine.reconcile_slot_map(0x01, raw_slot_map(3, filler_gone, filler_gone, 1), 0);
        REQUIRE_FALSE(Bk::node(engine, kFiller).in_use);
        CHECK_FALSE(entry.in_use);
        CHECK(others.in_use);
    }
    SECTION("slots past a slot_count that shrank") {
        // The roles the other way round, because it is the higher slot that goes first here.
        DescriptorCacheEntry& entry = reading(engine, kWaiter, 0x05, 100, 0x1111);
        DescriptorCacheEntry& kept = reading(engine, kFiller, 0x06, 100, 0x2222);
        Bk::put_reading(engine, other, 0x05, 100, 0x1111); // waits on `entry`
        engine.reconcile_slot_map(0x01, raw_slot_map(2, all, all, 1), 0);
        REQUIRE_FALSE(Bk::node(engine, other).in_use);
        CHECK(entry.in_use);
        engine.reconcile_slot_map(0x01, raw_slot_map(1, all, all, 1), 0);
        REQUIRE_FALSE(Bk::node(engine, kWaiter).in_use);
        CHECK_FALSE(entry.in_use);
        CHECK(kept.in_use);
    }
    SECTION("a COMPLETE entry outlives the module it was read from (SC-004)") {
        DescriptorCacheEntry& entry = filled_and_waited_on(engine);
        entry.complete = true;
        entry.filler_node = 0; // as finish_descriptor() leaves it (the case below)
        const uint8_t filler_gone[1] = {0b110};
        engine.reconcile_slot_map(0x01, raw_slot_map(3, filler_gone, filler_gone, 1), 0);
        REQUIRE_FALSE(Bk::node(engine, kFiller).in_use);
        CHECK(entry.in_use);
    }
}

TEST_CASE("#1362: an entry names the node that claimed it from the claim until the read ends, and "
          "nobody after [discovery]") {
    Rig rig;
    CoreEngine& engine = rig.engine();
    const Descriptor desc = make_descriptor(0x11, 0x22, 0x33, 0x09, 100);
    const uint16_t len = static_cast<uint16_t>(desc.bytes.size());
    REQUIRE(len > kDescChunkMax);
    REQUIRE(len <= 2u * kDescChunkMax);
    const auto identify = [&](uint8_t id) {
        Bk::put_reading(engine, id, 0, 0, 0);
        Bk::node(engine, id).discovery = DiscoveryState::Identifying;
        ForgedAnswer answer;
        answer.set_identify(id, 0x09, len, desc.crc);
        Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, id, 0, 0);
        Bk::on_identify(engine, answer.ev, 10);
        REQUIRE(Bk::node(engine, id).discovery == DiscoveryState::ReadingDescriptor);
    };
    const auto chunk = [&](uint8_t id, uint16_t offset, const std::vector<uint8_t>& bytes) {
        ForgedAnswer answer;
        const size_t n = std::min<size_t>(kDescChunkMax, len - offset);
        answer.set_chunk(id, offset, bytes.data() + offset, static_cast<uint8_t>(n));
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, offset, 0);
        Bk::deliver_desc_chunk(engine, answer.ev, 10);
    };

    identify(kFiller);
    DescriptorCacheEntry* entry = Bk::find(engine, 0x09, len, desc.crc);
    REQUIRE(entry != nullptr);
    CHECK(entry->filler_node == kFiller);
    identify(kWaiter); // the same key: it joins, and the entry still names the first
    CHECK(Bk::find(engine, 0x09, len, desc.crc) == entry);
    CHECK(entry->filler_node == kFiller);
    chunk(kFiller, 0, desc.bytes);
    CHECK(entry->received == kDescChunkMax);

    SECTION("admitted: complete, filled by nobody, shared by both") {
        chunk(kFiller, kDescChunkMax, desc.bytes);
        CHECK(entry->complete);
        CHECK(entry->filler_node == 0u);
        CHECK(entry->refcount == 2u);
        CHECK(Bk::node(engine, kFiller).discovery == DiscoveryState::Discovered);
        CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::Discovered);
    }
    SECTION("abandoned: free, and the SAME entry then names the waiter that claims it") {
        // The re-keyed slot of the table is what tells a record of who claimed from a comparison of
        // keys: index and key are what they were, and the old filler no longer fills it.
        std::vector<uint8_t> wrong = desc.bytes;
        wrong.back() ^= 0xFFu; // fails the content-CRC comparison
        chunk(kFiller, kDescChunkMax, wrong);
        CHECK_FALSE(entry->in_use);
        CHECK(entry->filler_node == 0u);
        CHECK(Bk::node(engine, kFiller).discovery == DiscoveryState::Identifying);
        CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::ReadingDescriptor);
        identify(kWaiter);
        REQUIRE(Bk::find(engine, 0x09, len, desc.crc) == entry);
        CHECK(entry->filler_node == kWaiter);
        identify(kFiller);
        chunk(kFiller, 0, desc.bytes);
        CHECK(entry->received == 0u);
        chunk(kWaiter, 0, desc.bytes);
        CHECK(entry->received == kDescChunkMax);
    }
}

TEST_CASE("#1362: a waiter does not wait on an incomplete entry that names no filler [discovery]") {
    // No path of the engine leaves one; the wait must still end if one ever did.
    Seam4 rig;
    CoreEngine& engine = rig.engine;
    DescriptorCacheEntry& entry = filled_and_waited_on(engine);
    entry.filler_node = 0;
    CHECK(Bk::resume_desc_read(engine, kWaiter, kT0) == 0);
    CHECK_FALSE(entry.in_use);
    CHECK(Bk::node(engine, kWaiter).discovery == DiscoveryState::Identifying);
}

// =================================================================================================
// #1367: protocol-l3 §3.1's response/error-flag rules at the three discovery handlers. "A message
// with bit1 set and bit0 clear is not a response and is not read as an answer", and one carrying
// the request's own opcode with bit1 set is malformed: its payload is not interpreted. Each refused
// shape is the control's own bytes with only the flags byte changed.
// =================================================================================================

namespace {

constexpr uint8_t kFlagsBoth = static_cast<uint8_t>(omgp::FLAG_response | omgp::FLAG_error);
// The first three have bit0 clear; the last two are bit0 AND bit1 on the request's own opcode.
constexpr uint8_t kRefusedFlags[] = {0x00u, omgp::FLAG_error, 0xFEu, kFlagsBoth, 0xFFu};
// An ordinary answer, without and with the reserved bits a receiver ignores (protocol-l3 §3).
constexpr uint8_t kOrdinaryFlags[] = {omgp::FLAG_response, 0xFDu};

// The flags byte is the header's fourth (protocol-l3 §3). Written over the encoded message because
// encode_header() refuses to emit a reserved bit.
void set_flags(ForgedAnswer& a, uint8_t flags) {
    a.message[3] = flags;
    omgp::l3::Header h{};
    omgp::l3::Bytes body{};
    REQUIRE(omgp::l3::decode_message(a.ev.response.payload, a.ev.response.len, h, body) ==
            omgp::l3::Status::Ok);
    REQUIRE(h.flags == flags); // the premise: the message DECODES
}

// Every conforming answer that carries no payload these handlers read. Each keeps the outcome it
// had before #1367.
struct ConformingAnswer {
    const char* what;
    uint8_t opcode;
    uint8_t flags;
    std::vector<uint8_t> payload;
};
std::vector<ConformingAnswer> conforming_answers() {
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
        {"an ERROR with bit0 only", omgp::OP_ERROR, omgp::FLAG_response, {omgp::ERR_BUSY}},
        {"an ERROR with bit0 and bit1", omgp::OP_ERROR, kFlagsBoth, {omgp::ERR_BUSY}},
        {"an unknown opcode with bit0", 0xFEu, omgp::FLAG_response, {0x01u, 0x01u}},
        {"an ERROR with an unallocated code", omgp::OP_ERROR, kFlagsBoth, {unallocated}},
        {"an ERROR with an over-long detail", omgp::OP_ERROR, kFlagsBoth,
         std::vector<uint8_t>(omgp::LIMIT_error_detail_max + 2u, omgp::ERR_INTERNAL)},
    };
}

} // namespace

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a BP_SLOT_MAP answer that is not a response, "
          "or carries the error flag, reconciles nothing — no slot assigned, none released") {
    const uint8_t bp = omgp::ADDR_backplane_min;
    // Slot 0 is occupied when the answer arrives, which says either "slot 1 too" (would assign) or
    // "nothing" (would release).
    for (const uint8_t claimed : {uint8_t{0b11u}, uint8_t{0b00u}}) {
        auto in_use_after = [&](uint8_t flags, const ConformingAnswer* other) {
            Rig rig;
            CoreEngine& engine = rig.engine();
            const uint8_t before[1] = {0b01u};
            omgp::l3::BpSlotMapResp map{};
            map.slot_count = 2;
            map.occupied.data = before;
            map.occupied.len = 1;
            map.changed = map.occupied;
            engine.reconcile_slot_map(bp, map, 0);
            REQUIRE(rig.in_use_count() == 1u);

            ForgedAnswer answer;
            if (other != nullptr) {
                answer.set(other->opcode, bp, other->payload.data(), other->payload.size());
            } else {
                map.occupied.data = &claimed;
                map.changed.data = &claimed;
                uint8_t payload[omgp::LIMIT_max_l3_payload];
                size_t len = 0;
                REQUIRE(omgp::l3::encode_bp_slot_map_resp(map, payload, sizeof payload, len) ==
                        omgp::l3::Status::Ok);
                answer.set(omgp::OP_BP_SLOT_MAP, bp, payload, len);
            }
            set_flags(answer, flags);
            Bk::set_tx(engine, 2, bp, bp, 0, 0);
            Bk::complete_request(engine, answer.ev, 10);
            return rig.in_use_count();
        };
        CAPTURE(static_cast<unsigned>(claimed));
        for (const uint8_t flags : kRefusedFlags) {
            INFO("flags " << static_cast<unsigned>(flags));
            CHECK(in_use_after(flags, nullptr) == 1u);
        }
        for (const uint8_t flags : kOrdinaryFlags) {
            INFO("CONTROL: flags " << static_cast<unsigned>(flags));
            CHECK(in_use_after(flags, nullptr) == (claimed == 0u ? 0u : 2u));
        }
        for (const ConformingAnswer& c : conforming_answers()) {
            INFO("CONTROL: " << c.what);
            CHECK(in_use_after(c.flags, &c) == 1u);
        }
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): an IDENTIFY answer that is not a response, or "
          "carries the error flag, teaches the node nothing and it stays Identifying") {
    const uint8_t id = omgp::ADDR_module_min;
    auto check = [&](uint8_t flags, const ConformingAnswer* other, bool taught) {
        Rig rig;
        CoreEngine& engine = rig.engine();
        Bk::put_reading(engine, id, 0, 0, 0);
        NodeRecord& n = Bk::node(engine, id);
        n.discovery = DiscoveryState::Identifying;
        ForgedAnswer answer;
        if (other != nullptr) {
            answer.set(other->opcode, id, other->payload.data(), other->payload.size());
        } else {
            answer.set_identify(id, 0x03, 100, 0xBBBB);
        }
        set_flags(answer, flags);
        Bk::set_tx(engine, 4, omgp::ADDR_backplane_min, id, 0, 0);
        Bk::complete_request(engine, answer.ev, 10);
        CHECK(n.discovery ==
              (taught ? DiscoveryState::ReadingDescriptor : DiscoveryState::Identifying));
        CHECK(n.module_type == (taught ? 0x03u : 0u));
        CHECK(n.desc_len == (taught ? 100u : 0u));
        CHECK(n.desc_crc == (taught ? 0xBBBBu : 0u));
        CHECK(n.attach_crc_known == taught);
        CHECK((Bk::find(engine, 0x03, 100, 0xBBBB) != nullptr) == taught);
        CHECK(Bk::desc_queue_size(engine) == (taught ? 1u : 0u));
    };
    for (const uint8_t flags : kRefusedFlags) {
        INFO("flags " << static_cast<unsigned>(flags));
        check(flags, nullptr, false);
    }
    for (const uint8_t flags : kOrdinaryFlags) {
        INFO("CONTROL: flags " << static_cast<unsigned>(flags));
        check(flags, nullptr, true);
    }
    for (const ConformingAnswer& c : conforming_answers()) {
        INFO("CONTROL: " << c.what);
        check(c.flags, &c, false);
    }
}

TEST_CASE("#1367 (protocol-l3 §3.1, ruling item 11): a READ_DESC answer that is not a response, or "
          "carries the error flag, adds no descriptor byte and is asked for again") {
    // The disposition of an ERROR answer (trunk §8): the same offset is asked for again, and the
    // node's one attempt of this superframe is spent. The §4 read budget is charged when a request
    // is ISSUED, so the answer moves it in neither direction.
    const uint8_t id = omgp::ADDR_module_min;
    const Descriptor desc = make_descriptor(0x11, 0x22, 0x33, 0x09, 100);
    REQUIRE(desc.bytes[8] != 0u); // or "no byte written" could not be told from "written"
    auto check = [&](uint8_t flags, const ConformingAnswer* other, bool accepted) {
        Rig rig;
        CoreEngine& engine = rig.engine();
        DescriptorCacheEntry& entry = start_read(engine, id, desc, 0x09);
        entry.received = 8;
        NodeRecord& n = Bk::node(engine, id);
        n.desc_requests = 5;
        Bk::superframe(engine) = 23;
        ForgedAnswer answer;
        if (other != nullptr) {
            answer.set(other->opcode, id, other->payload.data(), other->payload.size());
        } else {
            answer.set_chunk(id, 8, desc.bytes.data() + 8, 16);
        }
        set_flags(answer, flags);
        Bk::set_tx(engine, 5, omgp::ADDR_backplane_min, id, 8, 0);
        Bk::complete_request(engine, answer.ev, 10);
        CHECK(entry.received == (accepted ? 24u : 8u));
        CHECK(entry.blob[8] == (accepted ? desc.bytes[8] : 0u));
        CHECK(n.desc_requests == 5u);
        CHECK(n.discovery == DiscoveryState::ReadingDescriptor);
        CHECK(n.desc_stalled_superframe == (accepted ? 0u : 23u));
        uint8_t qid = 0;
        uint16_t qoff = 0;
        REQUIRE(next_queued(engine, qid, qoff));
        CHECK(qid == id);
        CHECK(qoff == (accepted ? 24u : 8u));
        CHECK_FALSE(next_queued(engine, qid, qoff));
    };
    for (const uint8_t flags : kRefusedFlags) {
        INFO("flags " << static_cast<unsigned>(flags));
        check(flags, nullptr, false);
    }
    for (const uint8_t flags : kOrdinaryFlags) {
        INFO("CONTROL: flags " << static_cast<unsigned>(flags));
        check(flags, nullptr, true);
    }
    for (const ConformingAnswer& c : conforming_answers()) {
        INFO("CONTROL: " << c.what);
        check(c.flags, &c, false);
    }
}
