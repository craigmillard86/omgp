// Unit tests for host-core's descriptor referential-integrity pass and the descriptor-rejected node
// state (#160; protocol-l3 §4 "Host admission rules", amended 2026-09-06 under #110 F7(4)).
//
// §4: "Before admitting a descriptor the host runs a second pass over it and rejects one in which a
// PARAM_ENUM names a param_id no PARAM declares, or a PARAM is scoped to a channel no CHANNEL.index
// declares. This pass is deliberately outside the streaming validator, which is single-pass with
// O(1) memory and cannot see a cross-record reference."
//
// Two halves. The first drives core::admit_descriptor directly. Every blob it builds is also run
// through l3::validate_descriptor and asserted Ok, so each rejection below is one the streaming
// validator demonstrably lets through: the gap this pass exists to close. The second drives the
// real CoreEngine against the mock link (tests/support/mock_l3_node.hpp), which is the accepted
// rig-level evidence until F4's scenario_runner exists (maintainer evidence ruling 2026-12-20, on
// #160). tests/scenarios/f7-descriptor-dangling-ref.yaml states the same outcomes and is linted
// only.
//
// Each TEST_CASE is named after the #160 acceptance criterion it falsifies.
//
// The rig, the recorder and the transcript are tests/unit/test_core_descriptor_read.cpp's, copied
// and cut down, as every test_core_*.cpp file carries its own.

#include "core/core_engine.hpp"
#include "core/descriptor_admission.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "heap_guard.hpp"
#include "l3/l3_descriptor.hpp"
#include "l3/l3_payload.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

using omgp::core::AdmissionStatus;
using omgp::core::admit_descriptor;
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
using omgp_test::DescChunkStep;
using omgp_test::FakeClock;
using omgp_test::IdentifyStep;
using omgp_test::L3Step;
using omgp_test::MockL3Node;
using omgp_test::ParamStep;
using omgp_test::SilenceStep;
using omgp_test::SlotMapStep;
using omgp_test::StatusStep;

namespace omgp::core {
struct CoreEngineTestSeam {
    static bool enqueue_lifecycle(CoreEngine& engine, const LifecycleEvent& ev) {
        return engine.enqueue_lifecycle(ev);
    }
    static bool non_event_demand_pending(const CoreEngine& engine, uint64_t now_us) {
        return engine.non_event_demand_pending(now_us);
    }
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
    static size_t cache_entries_in_use(CoreEngine& engine) {
        size_t n = 0;
        for (const DescriptorCacheEntry& e : engine.descriptors_) {
            n += e.in_use ? 1u : 0u;
        }
        return n;
    }
    // #1343: the cache entry `node_id`'s recorded key finds, complete or not (the same lookup
    // resume_desc_read() and on_desc_chunk() make), or nullptr.
    static const DescriptorCacheEntry* entry_for(CoreEngine& engine, uint8_t node_id) {
        const NodeRecord& n = engine.nodes_[CoreEngine::node_index(node_id)];
        return engine.find_descriptor(n.module_type, n.desc_len, n.desc_crc);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;

namespace {

// =================================================================================================
// Descriptor building: raw TLV records, so a case controls record ORDER exactly
// =================================================================================================

struct Rec {
    uint8_t type;
    std::vector<uint8_t> value;
};

void put_u16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFFu));
    v.push_back(static_cast<uint8_t>(x >> 8));
}
void put_str(std::vector<uint8_t>& v, const char* s) {
    v.insert(v.end(), s, s + std::strlen(s));
}

constexpr uint8_t kModuleScope = 0xFF; // protocol-l3 §4.1 PARAM.scope: 0xFF = module-scoped
constexpr uint8_t kKindContinuous = 0;
constexpr uint8_t kKindEnum = 2;
// Not a protocol-l3 §4.1 record type, nor in protocol/omgp-protocol.yaml's tlv_types: an unknown
// record, skipped by length (§4, CLAUDE.md rule 7).
constexpr uint8_t kUnknownType = 0x60;

Rec channel(uint8_t index) {
    Rec r{omgp::TLV_CHANNEL, {index}};
    put_str(r.value, "ch");
    return r;
}
Rec param(uint8_t id, uint8_t scope, uint8_t kind = kKindContinuous, const char* name = "p") {
    Rec r{omgp::TLV_PARAM, {id, scope, kind}};
    put_u16(r.value, 0);
    put_str(r.value, name);
    return r;
}
Rec param_enum(uint8_t id, uint8_t index) {
    Rec r{omgp::TLV_PARAM_ENUM, {id, index}};
    put_str(r.value, "e");
    return r;
}
Rec unknown(uint8_t fill) {
    // Its value deliberately LOOKS like a PARAM_ENUM naming param 0xEE and a PARAM scoped to
    // channel 0xEE — if the pass ever interpreted an unknown record, these would dangle.
    return Rec{kUnknownType, {0xEE, 0xEE, fill}};
}

// Every record protocol-l3 §4.1 marks required except CHANNEL and PARAM, which each case supplies.
std::vector<Rec> required_base() {
    std::vector<Rec> r;
    r.push_back(Rec{omgp::TLV_PROTOCOL, {1, 0}});
    r.push_back(Rec{omgp::TLV_MODULE_TYPE, {omgp::MODULE_TYPE_CODES[0]}});
    Rec name{omgp::TLV_NAME, {}};
    put_str(name.value, "admission-under-test");
    r.push_back(name);
    Rec mfr{omgp::TLV_MANUFACTURER, {}};
    put_str(mfr.value, "omgp");
    r.push_back(mfr);
    Rec model{omgp::TLV_MODEL_ID, {}};
    put_u16(model.value, 0x5150);
    put_u16(model.value, 7);
    put_u16(model.value, 1);
    r.push_back(model);
    Rec sw{omgp::TLV_SWITCHING, {0}};
    put_u16(sw.value, 10);
    r.push_back(sw);
    Rec audio{omgp::TLV_AUDIO, {0x01, 0}};
    put_u16(audio.value, 1000);
    put_u16(audio.value, 1000);
    r.push_back(audio);
    Rec lv{omgp::TLV_POWER_LV, {}};
    for (int i = 0; i < 4; ++i) {
        put_u16(lv.value, 10);
    }
    r.push_back(lv);
    return r;
}

std::vector<uint8_t> serialise(const std::vector<Rec>& recs) {
    std::vector<uint8_t> out;
    for (const Rec& r : recs) {
        REQUIRE(r.value.size() <= 255u);
        out.push_back(r.type);
        out.push_back(static_cast<uint8_t>(r.value.size()));
        out.insert(out.end(), r.value.begin(), r.value.end());
    }
    REQUIRE(out.size() <= omgp::LIMIT_max_descriptor_bytes);
    return out;
}

// The required base followed by `tail`, serialised — and asserted to pass the STREAMING validator,
// so every verdict below is about what that validator cannot see.
std::vector<uint8_t> blob_of(const std::vector<Rec>& tail) {
    std::vector<Rec> all = required_base();
    all.insert(all.end(), tail.begin(), tail.end());
    std::vector<uint8_t> b = serialise(all);
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(b.data(), b.size(), report) == omgp::l3::Status::Ok);
    return b;
}

AdmissionStatus admit(const std::vector<uint8_t>& b) {
    return admit_descriptor(b.data(), b.size());
}

// The honest descriptor of #110 F7: two channels; a module-scoped enum parameter with two labels,
// and one parameter scoped to each channel. Every PARAM_ENUM.param_id is declared and every
// PARAM.scope resolves.
std::vector<Rec> honest_tail() {
    std::vector<Rec> t;
    t.push_back(channel(0));
    t.push_back(channel(1));
    t.push_back(param(1, kModuleScope, kKindEnum));
    t.push_back(param_enum(1, 0));
    t.push_back(param_enum(1, 1));
    t.push_back(param(2, 0));
    t.push_back(param(3, 1));
    return t;
}

// The same, with a PARAM_ENUM naming param 9, which nothing declares.
std::vector<Rec> dangling_enum_tail() {
    std::vector<Rec> t = honest_tail();
    t.push_back(param_enum(9, 0));
    return t;
}

// The same, with a PARAM scoped to channel 5, which nothing declares.
std::vector<Rec> dangling_scope_tail() {
    std::vector<Rec> t = honest_tail();
    t.push_back(param(4, 5));
    return t;
}

// A random byte, or (half the time) one of the three record types the pass interprets.
uint8_t biased_byte(uint8_t r) {
    if (r & 0x80u) {
        return r;
    }
    if (r % 3u == 0u) {
        return omgp::TLV_CHANNEL;
    }
    return r % 3u == 1u ? omgp::TLV_PARAM : omgp::TLV_PARAM_ENUM;
}

// `recs` with an unknown record before, between and after every one of them.
std::vector<Rec> interleave_unknown(const std::vector<Rec>& recs) {
    std::vector<Rec> out;
    uint8_t fill = 0;
    out.push_back(unknown(fill++));
    for (const Rec& r : recs) {
        out.push_back(r);
        out.push_back(unknown(fill++));
    }
    return out;
}

} // namespace

// =================================================================================================
// The pass itself
// =================================================================================================

TEST_CASE("#160: the honest descriptor from #110 F7 is admitted Ok") {
    CHECK(admit(blob_of(honest_tail())) == AdmissionStatus::Ok);
}

TEST_CASE("#160: a PARAM_ENUM whose param_id matches no PARAM is rejected DanglingParamEnum") {
    CHECK(admit(blob_of(dangling_enum_tail())) == AdmissionStatus::DanglingParamEnum);
    // The minimal shape: one channel, one parameter, one enum label for a different id.
    CHECK(admit(blob_of({channel(0), param(1, 0), param_enum(2, 0)})) ==
          AdmissionStatus::DanglingParamEnum);
}

TEST_CASE("#160: a PARAM whose scope is neither 0xFF nor a declared CHANNEL.index is rejected "
          "DanglingParamScope") {
    CHECK(admit(blob_of(dangling_scope_tail())) == AdmissionStatus::DanglingParamScope);
    CHECK(admit(blob_of({channel(0), param(1, 1)})) == AdmissionStatus::DanglingParamScope);
    // 0xFE is one below the module-scope sentinel: an ordinary channel index, undeclared here.
    CHECK(admit(blob_of({channel(0), param(1, 0xFE)})) == AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160: the two rejection statuses are distinct from each other, from Ok, and from every "
          "l3::Status") {
    // Distinct from every l3::Status by construction: AdmissionStatus is its own enum class, so no
    // value of it IS an l3::Status and none converts to one implicitly (the language, not a
    // convention). Asserted here so a later `using AdmissionStatus = l3::Status` fails to compile.
    STATIC_REQUIRE_FALSE(std::is_same<AdmissionStatus, omgp::l3::Status>::value);
    STATIC_REQUIRE_FALSE(std::is_convertible<AdmissionStatus, omgp::l3::Status>::value);
    CHECK(AdmissionStatus::DanglingParamEnum != AdmissionStatus::DanglingParamScope);
    CHECK(AdmissionStatus::DanglingParamEnum != AdmissionStatus::Ok);
    CHECK(AdmissionStatus::DanglingParamScope != AdmissionStatus::Ok);
}

TEST_CASE("#160: module scope 0xFF resolves with or without a CHANNEL of that index") {
    CHECK(admit(blob_of({channel(0), param(1, kModuleScope)})) == AdmissionStatus::Ok);
    // A CHANNEL may itself carry index 0xFF; a 0xFF-scoped PARAM is admitted either way.
    CHECK(admit(blob_of({channel(kModuleScope), param(1, kModuleScope)})) == AdmissionStatus::Ok);
}

TEST_CASE("#160: the edges of the u8 key space resolve — param_id 0 and 255, channel index 0 and "
          "254") {
    // #1259: a labelled param is an ENUM param, so both are declared ENUM.
    CHECK(admit(blob_of({channel(0), channel(0xFE), param(0, 0, kKindEnum),
                         param(0xFF, 0xFE, kKindEnum), param_enum(0, 0), param_enum(0xFF, 0)})) ==
          AdmissionStatus::Ok);
    // ...and only when declared: drop each declaration in turn and the reference dangles.
    CHECK(admit(blob_of({channel(0), param(0, 0), param_enum(0xFF, 0)})) ==
          AdmissionStatus::DanglingParamEnum);
    CHECK(admit(blob_of({channel(0xFE), param(0xFF, 0xFE), param_enum(0, 0)})) ==
          AdmissionStatus::DanglingParamEnum);
    CHECK(admit(blob_of({channel(0xFE), param(1, 0)})) == AdmissionStatus::DanglingParamScope);
    CHECK(admit(blob_of({channel(0), param(1, 0xFE)})) == AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160: a reference resolves only against its OWN key space — a CHANNEL.index never "
          "declares a param_id, nor a param_id a channel") {
    // channel 3 exists, param 3 does not: an enum for param 3 dangles.
    CHECK(admit(blob_of({channel(3), param(1, 3), param_enum(3, 0)})) ==
          AdmissionStatus::DanglingParamEnum);
    // param 3 exists, channel 3 does not: a param scoped to channel 3 dangles.
    CHECK(admit(blob_of({channel(0), param(3, 0), param(4, 3)})) ==
          AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160: an enum LABEL index is not a reference — PARAM_ENUM.index needs no declaration") {
    CHECK(admit(blob_of({channel(0), param(1, 0, kKindEnum), param_enum(1, 200)})) ==
          AdmissionStatus::Ok);
}

TEST_CASE("#160: with both kinds of dangling reference, the verdict names the FIRST in blob "
          "order") {
    CHECK(admit(blob_of({channel(0), param(1, 0), param_enum(9, 0), param(2, 7)})) ==
          AdmissionStatus::DanglingParamEnum);
    CHECK(admit(blob_of({channel(0), param(1, 0), param(2, 7), param_enum(9, 0)})) ==
          AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160 order-independence: a PARAM_ENUM before its PARAM, and a PARAM before its CHANNEL, "
          "are both admitted") {
    // This is what makes it a second pass: a single pass that checked each reference against what
    // it had seen SO FAR would reject both of these.
    CHECK(admit(blob_of({channel(0), param_enum(1, 0), param(1, 0, kKindEnum)})) ==
          AdmissionStatus::Ok);
    CHECK(admit(blob_of({param(1, 2), channel(2)})) == AdmissionStatus::Ok);
    // The whole honest descriptor reversed: every reference precedes what it names.
    std::vector<Rec> rev = honest_tail();
    std::vector<Rec> reversed(rev.rbegin(), rev.rend());
    CHECK(admit(blob_of(reversed)) == AdmissionStatus::Ok);
    // ...and ordering does not rescue a reference that dangles everywhere.
    std::vector<Rec> bad = dangling_enum_tail();
    CHECK(admit(blob_of(std::vector<Rec>(bad.rbegin(), bad.rend()))) ==
          AdmissionStatus::DanglingParamEnum);
    bad = dangling_scope_tail();
    CHECK(admit(blob_of(std::vector<Rec>(bad.rbegin(), bad.rend()))) ==
          AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160 rule 7: unknown TLV types interleaved with the referenced records do not change "
          "the verdict") {
    struct Case {
        const char* name;
        std::vector<Rec> tail;
        AdmissionStatus want;
    };
    const std::vector<Case> cases = {
        {"honest", honest_tail(), AdmissionStatus::Ok},
        {"dangling enum", dangling_enum_tail(), AdmissionStatus::DanglingParamEnum},
        {"dangling scope", dangling_scope_tail(), AdmissionStatus::DanglingParamScope},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        CHECK(admit(blob_of(c.tail)) == c.want);
        CHECK(admit(blob_of(interleave_unknown(c.tail))) == c.want);
    }
}

// =================================================================================================
// #1259 (maintainer ruling 2026-12-21): PARAM_ENUM labels an ENUM param, nothing else
// =================================================================================================

TEST_CASE("#1259: a PARAM_ENUM labelling a declared PARAM whose kind is not ENUM is rejected "
          "ParamEnumNotEnum — every non-ENUM kind") {
    // protocol-l3 §4.1 record 0x21 is "for enum params"; the ruling makes a label on any other
    // kind a rejection, like a dangling reference.
    for (uint8_t kind : {omgp::KIND_CONTINUOUS, omgp::KIND_TOGGLE, omgp::KIND_MOMENTARY,
                         omgp::KIND_TRIGGER, omgp::KIND_READONLY}) {
        INFO("kind " << static_cast<int>(kind));
        CHECK(admit(blob_of({channel(0), param(1, 0, kind), param_enum(1, 0)})) ==
              AdmissionStatus::ParamEnumNotEnum);
    }
    CHECK(admit(blob_of({channel(0), param(1, 0, omgp::KIND_ENUM), param_enum(1, 0)})) ==
          AdmissionStatus::Ok);
}

TEST_CASE("#1259: the kind check is order-independent and names the first offender in blob order") {
    // The label before its PARAM: still checked against the PARAM's kind (a second pass).
    CHECK(admit(blob_of({channel(0), param_enum(1, 0), param(1, 0, kKindContinuous)})) ==
          AdmissionStatus::ParamEnumNotEnum);
    CHECK(admit(blob_of({channel(0), param_enum(1, 0), param(1, 0, kKindEnum)})) ==
          AdmissionStatus::Ok);
    // Two offenders: the verdict is the one met first.
    CHECK(admit(blob_of({channel(0), param(1, 0), param_enum(1, 0), param_enum(9, 0)})) ==
          AdmissionStatus::ParamEnumNotEnum);
    CHECK(admit(blob_of({channel(0), param(1, 0), param_enum(9, 0), param_enum(1, 0)})) ==
          AdmissionStatus::DanglingParamEnum);
    // Unlabelled non-ENUM params are untouched: the honest descriptor has two.
    CHECK(admit(blob_of(honest_tail())) == AdmissionStatus::Ok);
    CHECK(admit(blob_of(
              interleave_unknown({channel(0), param(1, 0, kKindContinuous), param_enum(1, 0)}))) ==
          AdmissionStatus::ParamEnumNotEnum);
}

TEST_CASE("#1259/#1257: the two new statuses are distinct from each other and from the others") {
    const AdmissionStatus all[] = {AdmissionStatus::Ok,
                                   AdmissionStatus::DanglingParamEnum,
                                   AdmissionStatus::DanglingParamScope,
                                   AdmissionStatus::ParamEnumNotEnum,
                                   AdmissionStatus::FailsValidation,
                                   AdmissionStatus::OtherProtocolMajor};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
        for (size_t j = i + 1; j < sizeof all / sizeof all[0]; ++j) {
            CHECK(all[i] != all[j]);
        }
    }
}

TEST_CASE("#160: a descriptor with no CHANNEL, PARAM or PARAM_ENUM at all references nothing and "
          "is admitted — including the empty blob") {
    // Not a validate_descriptor-accepted blob (CHANNEL is required); the pass is not the place
    // that says so (out of scope: #154 / the streaming validator).
    CHECK(admit_descriptor(nullptr, 0) == AdmissionStatus::Ok);
    const std::vector<uint8_t> base = serialise(required_base());
    CHECK(admit(base) == AdmissionStatus::Ok);
}

TEST_CASE("#160: a known record that does not decode neither declares nor references") {
    // A 1-byte PARAM (malformed: the shortest legal one is 5 bytes) does not declare param 1, so
    // the well-formed PARAM_ENUM for param 1 dangles. A 1-byte PARAM_ENUM references nothing.
    std::vector<Rec> recs = required_base();
    recs.push_back(channel(0));
    recs.push_back(Rec{omgp::TLV_PARAM, {1}});
    recs.push_back(param_enum(1, 0));
    CHECK(admit(serialise(recs)) == AdmissionStatus::DanglingParamEnum);
    recs = required_base();
    recs.push_back(channel(0));
    recs.push_back(Rec{omgp::TLV_PARAM_ENUM, {9}});
    CHECK(admit(serialise(recs)) == AdmissionStatus::Ok);
    // A malformed CHANNEL (empty value) declares no channel 0.
    recs = required_base();
    recs.push_back(Rec{omgp::TLV_CHANNEL, {}});
    recs.push_back(param(1, 0));
    CHECK(admit(serialise(recs)) == AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160 rule 7: arbitrary and truncated bytes never crash, hang or over-read") {
    // A record whose length runs past the end: the walk stops at it. Everything before it still
    // counts, so a dangling reference before the overrun is still found.
    std::vector<uint8_t> b = blob_of({channel(0), param(1, 0), param_enum(9, 0)});
    b.push_back(omgp::TLV_PARAM);
    b.push_back(200); // claims 200 value bytes; none follow
    CHECK(admit(b) == AdmissionStatus::DanglingParamEnum);
    // Every prefix of an honest and a dangling blob, read through an exact-size heap copy so ASan
    // sees any read past its end.
    for (const std::vector<uint8_t>& whole :
         {blob_of(honest_tail()), blob_of(dangling_enum_tail()), blob_of(dangling_scope_tail())}) {
        for (size_t n = 0; n <= whole.size(); ++n) {
            std::unique_ptr<uint8_t[]> copy(new uint8_t[n == 0 ? 1 : n]);
            std::memcpy(copy.get(), whole.data(), n);
            (void)admit_descriptor(copy.get(), n);
        }
    }
    // A deterministic pseudo-random sweep (xorshift32, fixed seed — no wall clock, rule 3).
    uint32_t x = 0x1600A11Du;
    for (int round = 0; round < 2000; ++round) {
        const size_t n = 1u + (x % omgp::LIMIT_max_descriptor_bytes);
        std::unique_ptr<uint8_t[]> buf(new uint8_t[n]);
        for (size_t i = 0; i < n; ++i) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            // Bias towards the three record types the pass interprets, so the sweep reaches its
            // declare/check paths rather than only skipping unknown records.
            buf[i] = biased_byte(static_cast<uint8_t>(x));
        }
        const AdmissionStatus a = admit_descriptor(buf.get(), n);
        CHECK(admit_descriptor(buf.get(), n) == a); // a function of the bytes alone
    }
}

TEST_CASE("#160 rule 5: the pass allocates nothing — HEAP_FREE_SCOPE around the call") {
    const std::vector<uint8_t> honest = blob_of(interleave_unknown(honest_tail()));
    const std::vector<uint8_t> bad_enum = blob_of(dangling_enum_tail());
    const std::vector<uint8_t> bad_scope = blob_of(dangling_scope_tail());
    AdmissionStatus a = AdmissionStatus::DanglingParamEnum;
    AdmissionStatus b = AdmissionStatus::Ok;
    AdmissionStatus c = AdmissionStatus::Ok;
    HEAP_FREE_SCOPE({
        a = admit_descriptor(honest.data(), honest.size());
        b = admit_descriptor(bad_enum.data(), bad_enum.size());
        c = admit_descriptor(bad_scope.data(), bad_scope.size());
    });
    // The guard would pass vacuously if the calls had not run.
    CHECK(a == AdmissionStatus::Ok);
    CHECK(b == AdmissionStatus::DanglingParamEnum);
    CHECK(c == AdmissionStatus::DanglingParamScope);
}

TEST_CASE("#160: the cap — a descriptor at limits.max_channels / max_params distinct keys, every "
          "one referenced, is admitted Ok") {
    // The working set is sized from LIMIT_max_channels / LIMIT_max_params (core/
    // descriptor_admission.cpp). Each key is a u8, so at most 256 distinct ones exist; at the cap
    // every bit of each bitmap is set and read. 256 CHANNEL records of 4 bytes are 1024 bytes and
    // 256 PARAMs of 7 more would not fit in 2048 alongside them, so the two key spaces are filled
    // in separate blobs (both validate_descriptor-accepted).
    static_assert(omgp::LIMIT_max_channels == 256u && omgp::LIMIT_max_params == 256u,
                  "this case fills exactly the u8 key space; revisit if the YAML cap changes");
    std::vector<Rec> chans;
    for (unsigned i = 0; i < omgp::LIMIT_max_channels; ++i) {
        chans.push_back(channel(static_cast<uint8_t>(i)));
    }
    std::vector<Rec> all_channels = chans;
    // One parameter scoped to the top channel index (0xFF is also the module sentinel, so 0xFE is
    // the top channel a scope can only reach by declaration) and one to channel 0.
    all_channels.push_back(param(1, 0xFE));
    all_channels.push_back(param(2, 0));
    CHECK(admit(blob_of(all_channels)) == AdmissionStatus::Ok);

    std::vector<Rec> params = {channel(0)};
    for (unsigned i = 0; i < omgp::LIMIT_max_params; ++i) {
        // Unnamed: the minimum 7-byte PARAM (protocol-l3 §4.1), so 256 of them fit in 2048 bytes.
        // #1259: the two labelled below (0 and 0xFF) are ENUM params; the rest CONTINUOUS.
        const bool labelled = i == 0u || i == 0xFFu;
        params.push_back(param(static_cast<uint8_t>(i), kModuleScope,
                               labelled ? kKindEnum : kKindContinuous, ""));
    }
    params.push_back(param_enum(0, 0));
    params.push_back(param_enum(0xFF, 0));
    CHECK(admit(blob_of(params)) == AdmissionStatus::Ok);
}

// =================================================================================================
// The engine: the rejected state, its report, and re-attach
// =================================================================================================

namespace {

uint64_t byte_us() {
    return omgp::link::byte_time_us(omgp::TRUNK_bit_rate);
}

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
    size_t count_node(uint8_t node_id) const {
        size_t n = 0;
        for (const TranscriptEntry& l : lines) {
            n += l.node_id == node_id ? 1u : 0u;
        }
        return n;
    }
    size_t count_op(uint8_t opcode) const {
        size_t n = 0;
        for (const TranscriptEntry& l : lines) {
            n += l.opcode == opcode ? 1u : 0u;
        }
        return n;
    }
    uint32_t last_superframe() const {
        return lines.empty() ? 0u : lines.back().superframe;
    }
};

struct Recorder {
    std::vector<LifecycleEvent> events;
    std::vector<ParamRequestId> result_ids;

    static void on_lifecycle(void* ctx, LifecycleEvent ev) {
        static_cast<Recorder*>(ctx)->events.push_back(ev);
    }
    static void on_param_result(void* ctx, ParamRequestId id, ParamResult) {
        static_cast<Recorder*>(ctx)->result_ids.push_back(id);
    }
    size_t count(LifecycleKind kind) const {
        size_t n = 0;
        for (const LifecycleEvent& e : events) {
            n += e.kind == kind ? 1u : 0u;
        }
        return n;
    }
    size_t count_for(LifecycleKind kind, uint8_t node_id) const {
        size_t n = 0;
        for (const LifecycleEvent& e : events) {
            n += (e.kind == kind && e.node_id == node_id) ? 1u : 0u;
        }
        return n;
    }
    LifecycleEvent first(LifecycleKind kind, uint8_t node_id) const {
        for (const LifecycleEvent& e : events) {
            if (e.kind == kind && e.node_id == node_id) {
                return e;
            }
        }
        FAIL("no delivery of the requested kind for that node");
        return LifecycleEvent{};
    }
};

struct Served {
    std::vector<uint8_t> bytes;
    uint16_t crc = 0;
};

Served served(const std::vector<uint8_t>& blob) {
    Served s;
    s.bytes = blob;
    s.crc = omgp::l3::descriptor_crc(blob.data(), blob.size());
    return s;
}

// #1343: a module that ADVERTISES `crc` in its IDENTIFY answer but serves `bytes`. A module
// authors its own IDENTIFY response (docs/THREAT-MODEL.md §3), so nothing ties the two together
// until the host compares them. served() above derives the CRC from the bytes and is unchanged
// for its existing callers.
Served served_as(const std::vector<uint8_t>& bytes, uint16_t crc) {
    Served s;
    s.bytes = bytes;
    s.crc = crc;
    return s;
}

omgp::l3::StatusBlock ready() {
    omgp::l3::StatusBlock b{};
    b.state = omgp::STATE_READY;
    b.uptime_s = 1;
    return b;
}

// One backplane, one slot, occupied (or not), answering IDENTIFY for `d`, every READ_DESC from
// `d`, and parameter operations successfully (so an honest module's SET_PARAM completes).
std::vector<L3Step> slot_script(uint32_t occupied, const Served& d,
                                uint8_t module_type = omgp::MODULE_TYPE_CODES[0]) {
    omgp::l3::IdentifyResp r{};
    r.major = 1;
    r.minor = 0;
    r.module_type = module_type;
    r.desc_len = static_cast<uint16_t>(d.bytes.size());
    r.desc_crc = d.crc;
    std::vector<L3Step> s;
    s.push_back(L3Step::of(SlotMapStep{1, occupied, 0x01u}));
    s.push_back(L3Step::of(StatusStep{ready()}));
    s.push_back(L3Step::of(IdentifyStep{r}));
    s.push_back(L3Step::of(DescChunkStep{d.bytes.data(), static_cast<uint16_t>(d.bytes.size())}));
    s.push_back(L3Step::of(ParamStep{true, 1, 0}));
    return s;
}

// ONE MODULE PER BACKPLANE, for the reason test_core_descriptor_read.cpp's rig gives.
class Rig {
  public:
    Rig() : node_(clock_) {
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

    void install(uint8_t addr, const std::vector<L3Step>& steps) {
        scripts_[addr] = steps;
        node_.set_script(addr, scripts_[addr].data(), scripts_[addr].size());
    }

    void step() {
        now_us_ += byte_us();
        node_.advance_to(now_us_);
        engine_->run_superframe(now_us_);
        if (drain_each_step_) {
            engine_->drain_callbacks();
        }
    }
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
    void run_for(uint64_t span_us) {
        const uint64_t until = now_us_ + span_us;
        while (now_us_ < until) {
            step();
        }
    }

    // The module id assigned to `bp`'s slot, or 0 if none is.
    uint8_t node_behind(uint8_t bp) {
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            const omgp::core::NodeRecord& n = Bk::node(*engine_, static_cast<uint8_t>(id));
            if (n.in_use && n.backplane_addr == bp) {
                return static_cast<uint8_t>(id);
            }
        }
        return 0;
    }

    CoreEngine& engine() {
        return *engine_;
    }
    MockL3Node& node() {
        return node_;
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

  private:
    static constexpr uint64_t kStallSteps = 1200;

    FakeClock clock_;
    MockL3Node node_;
    Transcript transcript_;
    Recorder recorder_;
    CoreCallbacks callbacks_{};
    std::unique_ptr<CoreEngine> engine_;
    std::vector<L3Step> scripts_[omgp::link::kAddrCount];
    L3Step absent_[omgp::link::kAddrCount];
    uint64_t now_us_ = 0;
    bool drain_each_step_ = true;
};

constexpr uint8_t kBp = omgp::ADDR_backplane_min;
constexpr uint8_t kBp2 = omgp::ADDR_backplane_min + 1u;
constexpr uint8_t kNode = omgp::ADDR_module_min; // the first id R-06 hands out
constexpr size_t kChunk = omgp::LIMIT_max_l3_payload - 3u;

size_t chunks_for(const Served& d) {
    return (d.bytes.size() + kChunk - 1u) / kChunk;
}

size_t rejections(Rig& rig) {
    return rig.recorder().count(LifecycleKind::NodeDescriptorRejected);
}

bool rejected(Rig& rig, uint8_t node) {
    return rig.engine().discovery_state(node) == DiscoveryState::DescriptorRejected;
}

// Runs until `node` has been reported rejected at least once.
void run_to_rejection(Rig& rig, uint8_t node = kNode) {
    rig.run_until(
        [&] { return rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, node) >= 1u; },
        400u);
}

} // namespace

TEST_CASE("#160: a module serving a dangling PARAM_ENUM enters the rejected state and is reported "
          "once, naming DanglingParamEnum") {
    const Served d = served(blob_of(dangling_enum_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    CHECK(rejected(rig, kNode));
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
          AdmissionStatus::DanglingParamEnum);
    // Never reported present: a rejected descriptor is not "fully identified and described".
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
    // The whole descriptor was read — rejection is about content, not the read.
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == chunks_for(d));
    // Not cached: a rejected descriptor holds no cache entry for a later hit to reuse.
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
    CHECK(Bk::node(rig.engine(), kNode).descriptor == nullptr);
}

TEST_CASE("#160: a module serving a PARAM scoped to an undeclared channel enters the rejected "
          "state, reported once, naming DanglingParamScope") {
    const Served d = served(blob_of(dangling_scope_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    CHECK(rejected(rig, kNode));
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
          AdmissionStatus::DanglingParamScope);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
}

TEST_CASE("#160: the honest descriptor is admitted by the engine — Discovered, no rejection") {
    const Served d = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
}

TEST_CASE("#160: in the rejected state the node receives no SET_PARAM, no SELECT_CHANNEL and no "
          "further READ_DESC, and is reported exactly once") {
    const Served d = served(blob_of(dangling_enum_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    const size_t reads = rig.transcript().count_for(omgp::OP_READ_DESC, kNode);
    const size_t identifies = rig.transcript().count_for(omgp::OP_IDENTIFY, kNode);

    // The application asks anyway: refused at the API, nothing queued.
    CHECK(rig.engine().set_param(kNode, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
    CHECK(rig.engine().select_channel(kNode, 1) == CoreStatus::NotDiscovered);
    ParamRequestId id = 0;
    CHECK(rig.engine().get_param(kNode, 1, kModuleScope, id) == CoreStatus::NotDiscovered);

    rig.run_superframes(100u);
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, kNode) == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, kNode) == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == reads);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == identifies);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rejected(rig, kNode));
}

TEST_CASE("#160 rule 3: elapsed time alone triggers no retry — the injected clock is advanced "
          "across a whole SUSPECT-to-OFFLINE window") {
    const Served d = served(blob_of(dangling_scope_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    const size_t reads = rig.transcript().count_for(omgp::OP_READ_DESC, kNode);
    const size_t identifies = rig.transcript().count_for(omgp::OP_IDENTIFY, kNode);
    const uint64_t start = rig.now_us();
    // trunk §7's SUSPECT -> OFFLINE window (kModuleOfflineAfterSuspectUs), twice over, plus margin.
    rig.run_for(2u * kModuleOfflineAfterSuspectUs + 10u * omgp::TRUNK_T_poll_us);
    REQUIRE(rig.now_us() - start > kModuleOfflineAfterSuspectUs);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == reads);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == identifies);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rejected(rig, kNode));
}

TEST_CASE("#160: re-attach clears the rejected state and permits exactly one further "
          "read-and-admit attempt; a still-dangling descriptor is rejected and reported once "
          "more, then never again") {
    const Served d = served(blob_of(dangling_enum_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    const size_t first_reads = rig.transcript().count_for(omgp::OP_READ_DESC, kNode);

    // Physically removed...
    rig.install(kBp, slot_script(0x00u, d));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    CHECK_FALSE(rejected(rig, kNode));

    // ...and re-inserted, still serving the dangling descriptor: one full read, one more report.
    rig.install(kBp, slot_script(0x01u, d));
    rig.run_until([&] { return rejections(rig) == 2u; }, 400u);
    CHECK(rejected(rig, kNode));
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) - first_reads == chunks_for(d));

    // And that attempt is the only one this attach gets.
    rig.run_superframes(100u);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) - first_reads == chunks_for(d));
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 2u);
}

TEST_CASE("#160: re-attach with a corrected descriptor is admitted — the rejection is not "
          "remembered against the node id") {
    const Served bad = served(blob_of(dangling_scope_tail()));
    const Served good = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, bad));
    run_to_rejection(rig);
    rig.install(kBp, slot_script(0x00u, bad));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    rig.install(kBp, slot_script(0x01u, good));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
}

TEST_CASE("#160: a module serving a dangling reference is reported once and never receives "
          "SET_PARAM; an honest module in the same rig operates normally") {
    // The rig-level shape of tests/scenarios/f7-descriptor-dangling-ref.yaml.
    const Served bad = served(blob_of(dangling_enum_tail()));
    const Served good = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, bad));
    rig.install(kBp2, slot_script(0x01u, good));
    rig.run_until(
        [&] {
            const uint8_t b = rig.node_behind(kBp);
            const uint8_t g = rig.node_behind(kBp2);
            return b != 0 && g != 0 && rejected(rig, b) &&
                   rig.engine().discovery_state(g) == DiscoveryState::Discovered;
        },
        600u);
    const uint8_t bad_id = rig.node_behind(kBp);
    const uint8_t good_id = rig.node_behind(kBp2);
    REQUIRE(bad_id != good_id);

    CHECK(rig.engine().set_param(bad_id, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
    REQUIRE(rig.engine().set_param(good_id, 1, kModuleScope, 1) == CoreStatus::Ok);
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_SET_PARAM, good_id) >= 1u; },
                  100u);
    rig.run_superframes(50u);
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, bad_id) == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, good_id) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, bad_id) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, good_id) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, good_id) == 1u);
    CHECK(rig.engine().discovery_state(good_id) == DiscoveryState::Discovered);
}

TEST_CASE("#160: every node reading the SAME rejected descriptor is rejected and reported once "
          "each — a waiter is not left reading nor handed a Discovered state") {
    // Two modules serving byte-identical (so identically keyed) dangling descriptors. Whether the
    // second waits on the first's read (on_identify()'s shared-entry path) or reads its own after
    // the first's entry is freed, each must end rejected, reported once. Since #1362 the verdict on
    // a read reaches only the module that made it, so the second is always judged on its OWN
    // bytes: the same outcome for a like-for-like module, from evidence about itself.
    const Served d = served(blob_of(dangling_enum_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    rig.install(kBp2, slot_script(0x01u, d));
    rig.run_until([&] { return rejections(rig) == 2u; }, 600u);
    const uint8_t a = rig.node_behind(kBp);
    const uint8_t b = rig.node_behind(kBp2);
    REQUIRE(a != 0);
    REQUIRE(b != 0);
    CHECK(rejected(rig, a));
    CHECK(rejected(rig, b));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, a) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, b) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
    rig.run_superframes(50u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 2u);
}

TEST_CASE("#160 rule 5: reaching the rejected state, and its report, allocate nothing after init") {
    const Served d = served(blob_of(dangling_enum_tail()));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    rig.set_drain_each_step(false);
    rig.detach_transcript();
    rig.recorder().events.reserve(256u);
    // Enough steps for enrolment, IDENTIFY and the whole read at one superframe each, with margin.
    const int steps = static_cast<int>(200u * omgp::TRUNK_T_poll_us / byte_us());
    HEAP_FREE_SCOPE({
        for (int i = 0; i < steps; ++i) {
            rig.step_bare();
        }
        rig.engine().drain_callbacks(64);
    });
    // The guard would pass vacuously if nothing had happened.
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
}

// =================================================================================================
// #1257 (maintainer ruling 2026-12-21): the engine admits only what l3::validate_descriptor accepts
// =================================================================================================

namespace {

// A CRC-correct blob that the STREAMING validator refuses, built by hand (serialise(), not
// blob_of(), which REQUIREs acceptance). Each case asserts its own premise: the validator's
// verdict.
struct InvalidCase {
    const char* name;
    std::vector<uint8_t> blob;
};

std::vector<InvalidCase> invalid_cases() {
    std::vector<InvalidCase> out;
    {
        // A required record missing (protocol-l3 §4.1: POWER_LV).
        std::vector<Rec> r = required_base();
        r.pop_back(); // required_base() ends with POWER_LV
        const std::vector<Rec> tail = honest_tail();
        r.insert(r.end(), tail.begin(), tail.end());
        out.push_back({"no POWER_LV", serialise(r)});
    }
    {
        // #1266: a malformed PARAM_ENUM (1 byte; the shortest legal one is 2 plus a label) naming
        // an undeclared param. The referential pass cannot decode it, so it used to slip through.
        std::vector<Rec> r = required_base();
        const std::vector<Rec> tail = honest_tail();
        r.insert(r.end(), tail.begin(), tail.end());
        r.push_back(Rec{omgp::TLV_PARAM_ENUM, {9}});
        out.push_back({"#1266 malformed PARAM_ENUM", serialise(r)});
    }
    {
        // A duplicate PARAM.param_id.
        std::vector<Rec> r = required_base();
        std::vector<Rec> tail = honest_tail();
        tail.push_back(param(2, 0));
        r.insert(r.end(), tail.begin(), tail.end());
        out.push_back({"duplicate param_id", serialise(r)});
    }
    {
        // NAME that is not UTF-8.
        std::vector<Rec> r = required_base();
        for (Rec& rec : r) {
            if (rec.type == omgp::TLV_NAME) {
                rec.value = {0xFF, 0xFE};
            }
        }
        const std::vector<Rec> tail = honest_tail();
        r.insert(r.end(), tail.begin(), tail.end());
        out.push_back({"NAME not UTF-8", serialise(r)});
    }
    return out;
}

} // namespace

TEST_CASE("#1257: a CRC-correct descriptor the streaming validator refuses is rejected, reported "
          "once as FailsValidation, never cached and never Discovered") {
    for (const InvalidCase& c : invalid_cases()) {
        INFO(c.name);
        omgp::l3::DescriptorReport report{};
        REQUIRE(omgp::l3::validate_descriptor(c.blob.data(), c.blob.size(), report) !=
                omgp::l3::Status::Ok);
        const Served d = served(c.blob);
        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        run_to_rejection(rig);
        CHECK(rejected(rig, kNode));
        CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
        CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
              AdmissionStatus::FailsValidation);
        CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
        CHECK(Bk::node(rig.engine(), kNode).descriptor == nullptr);
        CHECK(rig.engine().set_param(kNode, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
        rig.run_superframes(50u);
        CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, kNode) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    }
}

TEST_CASE("#1257: a module advertising desc_len 0 is rejected FailsValidation — an empty blob "
          "carries none of protocol-l3 §4.1's required records, and no READ_DESC is issued") {
    // The one admission path that reads no chunk at all (on_identify()'s desc_len == 0 arm). The
    // ruling is "every descriptor", so this blob is disposed of exactly as the four above.
    // Premise: the streaming validator refuses zero bytes.
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(nullptr, 0, report) != omgp::l3::Status::Ok);
    REQUIRE(report.status == omgp::l3::Status::MissingRequired);

    // l3::descriptor_crc over zero bytes is defined, so the IDENTIFY answer is CRC-correct: the
    // rejection is about content, as for every other case here.
    const Served d = served(std::vector<uint8_t>{});
    REQUIRE(d.bytes.empty());
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    CHECK(rejected(rig, kNode));
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
          AdmissionStatus::FailsValidation);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
    // Nothing to read: the verdict is reached on the IDENTIFY answer itself.
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == 0u);
    // Never cached — so no later cache hit can hand this blob to a node, and the MODEL_ID and
    // SWITCHING fallbacks stay out of reach of a cached entry.
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
    CHECK(Bk::node(rig.engine(), kNode).descriptor == nullptr);
    CHECK(rig.engine().select_channel(kNode, 1) == CoreStatus::NotDiscovered);
    CHECK(rig.engine().set_param(kNode, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
    rig.run_superframes(50u);
    CHECK(rig.transcript().count_for(omgp::OP_SELECT_CHANNEL, kNode) == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, kNode) == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
}

TEST_CASE("#1259: a module whose PARAM_ENUM labels a non-ENUM param is rejected by the engine, "
          "naming ParamEnumNotEnum") {
    const Served d = served(blob_of({channel(0), param(1, 0, kKindContinuous), param_enum(1, 0)}));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    CHECK(rejected(rig, kNode));
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
          AdmissionStatus::ParamEnumNotEnum);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
}

// =================================================================================================
// #1341 (maintainer ruling 2026-12-22, docs/OPEN-QUESTIONS.md "Maintainer rulings on the f3-core
// backlog", item 16; protocol-l3 §4.2 "Unallocated enum codes"): a MODULE_TYPE or PARAM.kind this
// build does not know is not a fault. Every other admission check still applies.
// =================================================================================================

namespace {

constexpr uint8_t kFutureModuleType = 0x7F; // in neither MODULE_TYPE_CODES...
constexpr uint8_t kFutureKind = 0x40;       // ...nor PARAM_KIND_CODES (asserted below)

// required_base() with MODULE_TYPE = kFutureModuleType, then `tail`. serialise(), not blob_of(), so
// that the validator's verdict is an assertion of the case rather than a premise of the helper.
std::vector<uint8_t> future_blob(const std::vector<Rec>& tail) {
    std::vector<Rec> all = required_base();
    for (Rec& r : all) {
        if (r.type == omgp::TLV_MODULE_TYPE) {
            r.value = {kFutureModuleType};
        }
    }
    all.insert(all.end(), tail.begin(), tail.end());
    return serialise(all);
}

omgp::l3::Status validate(const std::vector<uint8_t>& b) {
    omgp::l3::DescriptorReport report{};
    return omgp::l3::validate_descriptor(b.data(), b.size(), report);
}

} // namespace

TEST_CASE("#1341: a descriptor of unknown MODULE_TYPE carrying a PARAM of unknown kind is "
          "admitted, cached and Discovered, with no rejection reported") {
    // Premise: neither code is one this build knows. If the YAML ever allocates one, this case
    // stops testing what it says, and says so here.
    for (uint8_t code : omgp::MODULE_TYPE_CODES) {
        REQUIRE(code != kFutureModuleType);
    }
    for (uint8_t code : omgp::PARAM_KIND_CODES) {
        REQUIRE(code != kFutureKind);
    }
    const std::vector<uint8_t> blob = future_blob({channel(0), param(1, 0, kFutureKind)});
    REQUIRE(validate(blob) == omgp::l3::Status::Ok);
    REQUIRE(admit(blob) == AdmissionStatus::Ok);

    const Served d = served(blob);
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d, kFutureModuleType));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    rig.run_superframes(20u);
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::Discovered);
    CHECK(rejections(rig) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, kNode) == chunks_for(d));

    // Cached, and what the cached blob reads back as is the raw kind code.
    const omgp::core::DescriptorCacheEntry* entry = Bk::node(rig.engine(), kNode).descriptor;
    REQUIRE(entry != nullptr);
    CHECK(Bk::entry_for(rig.engine(), kNode) == entry);
    CHECK(entry->complete);
    CHECK(entry->module_type == kFutureModuleType);
    omgp::l3::RecordCursor cursor(entry->blob, entry->len);
    omgp::l3::RecordView view{};
    omgp::l3::ParamRec p{};
    while (!cursor.at_end() && cursor.next(view) == omgp::l3::Status::Ok) {
        if (view.type == omgp::TLV_PARAM) {
            REQUIRE(omgp::l3::decode_param(view, p) == omgp::l3::Status::Ok);
        }
    }
    CHECK(p.param_id == 1u);
    CHECK(p.kind == kFutureKind);

    // An ordinary node: a SET_PARAM on the unknown-kind parameter is accepted and sent.
    REQUIRE(rig.engine().set_param(kNode, 1, 0, 1) == CoreStatus::Ok);
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_SET_PARAM, kNode) >= 1u; },
                  100u);
}

TEST_CASE("#1341: a PARAM_ENUM labelling a PARAM of unknown kind is admitted — the label carries "
          "no meaning to this build, and #1259 still rejects a label on a KNOWN non-ENUM kind") {
    // protocol-l3 §4.2: a parameter of unknown kind "is exposed to the application with its raw
    // `kind` code and given no kind-specific behaviour", and "the descriptor is admitted".
    // Refusing on `kind != KIND_ENUM` when the code is one this build has never heard of reads
    // "unknown" as "known not-enum" — kind-specific behaviour taken from an unallocated code, and
    // the refusal §4.2 exists to prevent (CLAUDE.md rule 7). #1259's rule is unchanged for the
    // kinds it speaks about. Recorded in docs/OPEN-QUESTIONS.md, 2026-12-27 (#1341, #1259).
    for (uint8_t kind : {uint8_t{6}, kFutureKind, uint8_t{0xFF}}) {
        INFO("unknown kind " << static_cast<int>(kind));
        for (uint8_t code : omgp::PARAM_KIND_CODES) {
            REQUIRE(code != kind); // premise: none of the three is a code this build knows
        }
        const std::vector<uint8_t> after =
            future_blob({channel(0), param(1, 0, kind), param_enum(1, 0)});
        CHECK(validate(after) == omgp::l3::Status::Ok);
        CHECK(admit(after) == AdmissionStatus::Ok);
        // The label before its PARAM: the second pass reaches the same verdict.
        CHECK(admit(future_blob({channel(0), param_enum(1, 0), param(1, 0, kind)})) ==
              AdmissionStatus::Ok);
    }
    // #1259 is untouched where the kind IS one this build knows — every non-ENUM code of it, with
    // the unknown MODULE_TYPE present, and ENUM itself as the control.
    for (uint8_t kind : {omgp::KIND_CONTINUOUS, omgp::KIND_TOGGLE, omgp::KIND_MOMENTARY,
                         omgp::KIND_TRIGGER, omgp::KIND_READONLY}) {
        INFO("known kind " << static_cast<int>(kind));
        CHECK(admit(future_blob({channel(0), param(1, 0, kind), param_enum(1, 0)})) ==
              AdmissionStatus::ParamEnumNotEnum);
    }
    CHECK(admit(future_blob({channel(0), param(1, 0, omgp::KIND_ENUM), param_enum(1, 0)})) ==
          AdmissionStatus::Ok);
    // ...and a label naming no declared PARAM at all is still dangling, unknown kinds or not.
    CHECK(admit(future_blob({channel(0), param(1, 0, kFutureKind), param_enum(2, 0)})) ==
          AdmissionStatus::DanglingParamEnum);

    // At rig level: the module is discovered, nothing is reported rejected, and the labelled
    // parameter of unknown kind is usable like any other.
    const Served d = served(future_blob({channel(0), param(1, 0, kFutureKind), param_enum(1, 0)}));
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d, kFutureModuleType));
    rig.run_until([&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
                  400u);
    rig.run_superframes(20u);
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::Discovered);
    CHECK(rejections(rig) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(rig.engine().set_param(kNode, 1, 0, 1) == CoreStatus::Ok);
}

TEST_CASE("#1341: every other admission check still rejects a descriptor carrying unknown codes") {
    // The referential pass.
    const std::vector<uint8_t> dangling_enum =
        future_blob({channel(0), param(1, 0, kFutureKind), param_enum(9, 0)});
    CHECK(validate(dangling_enum) == omgp::l3::Status::Ok);
    CHECK(admit(dangling_enum) == AdmissionStatus::DanglingParamEnum);
    const std::vector<uint8_t> dangling_scope = future_blob({channel(0), param(1, 5, kFutureKind)});
    CHECK(validate(dangling_scope) == omgp::l3::Status::Ok);
    CHECK(admit(dangling_scope) == AdmissionStatus::DanglingParamScope);
    // The streaming validator: a missing required record, a duplicate key, a value over its limit.
    CHECK(validate(future_blob({channel(0)})) == omgp::l3::Status::MissingRequired);
    CHECK(validate(future_blob({channel(0), param(1, 0, kFutureKind), param(1, 0, kFutureKind)})) ==
          omgp::l3::Status::DuplicateKey);
    Rec over = param(1, 0, kFutureKind);
    over.value[4] = 0x10; // default = 0x1000, one over LIMIT_param_value_max
    const std::vector<uint8_t> over_blob = future_blob({channel(0), over});
    CHECK(validate(over_blob) == omgp::l3::Status::OutOfRange);
    const Served d = served(over_blob);
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d, kFutureModuleType));
    run_to_rejection(rig);
    CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode).rejected_status ==
          AdmissionStatus::FailsValidation);
}

// =================================================================================================
// #1331: a FailsValidation rejection carries the validator's own report (status, record type,
// offset), so the application can tell WHY a module never appeared. Every other verdict carries
// the "no detail" values. data-model.md §7.
// =================================================================================================

namespace {

// The three fields equal, field by field, the report validate_descriptor() gives for `blob`.
void check_carries_report(const LifecycleEvent& ev, const uint8_t* blob, std::size_t len) {
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(blob, len, report) != omgp::l3::Status::Ok);
    CHECK(ev.rejected_status == AdmissionStatus::FailsValidation);
    CHECK(ev.rejected_l3_status == report.status);
    CHECK(ev.rejected_record_type == report.type);
    CHECK(ev.rejected_offset == report.offset);
}

void check_no_detail(const LifecycleEvent& ev) {
    CHECK(ev.rejected_l3_status == omgp::l3::Status::Ok);
    CHECK(ev.rejected_record_type == 0u);
    CHECK(ev.rejected_offset == 0u);
}

} // namespace

TEST_CASE("#1331: a FailsValidation rejection carries the validator's status, record type and "
          "offset") {
    for (const InvalidCase& c : invalid_cases()) {
        INFO(c.name);
        const Served d = served(c.blob);
        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        run_to_rejection(rig);
        REQUIRE(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 1u);
        check_carries_report(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode),
                             c.blob.data(), c.blob.size());
    }
}

TEST_CASE("#1331: desc_len 0 carries MissingRequired, the first required record type, offset 0") {
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(nullptr, 0, report) == omgp::l3::Status::MissingRequired);
    // The report this case expects, stated independently of the engine: the first required type
    // TLV_INFO declares, at offset len == 0.
    uint8_t first_required = 0;
    for (const auto& t : omgp::TLV_INFO) {
        if (t.required) {
            first_required = t.type;
            break;
        }
    }
    REQUIRE(first_required != 0u);
    REQUIRE(report.type == first_required);
    REQUIRE(report.offset == 0u);

    const Served d = served(std::vector<uint8_t>{});
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    run_to_rejection(rig);
    check_carries_report(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode),
                         nullptr, 0);
}

TEST_CASE("#1331: every co-keyed waiter on a rejected entry is told the same validator report") {
    // Since #1362 by way of its own read of the same bytes, not of the first module's rejection.
    const InvalidCase c = invalid_cases().front();
    const Served d = served(c.blob);
    Rig rig;
    rig.install(kBp, slot_script(0x01u, d));
    rig.install(kBp2, slot_script(0x01u, d));
    rig.run_until([&] { return rejections(rig) == 2u; }, 600u);
    const uint8_t a = rig.node_behind(kBp);
    const uint8_t b = rig.node_behind(kBp2);
    REQUIRE(a != 0);
    REQUIRE(b != 0);
    check_carries_report(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, a),
                         c.blob.data(), c.blob.size());
    check_carries_report(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, b),
                         c.blob.data(), c.blob.size());
}

TEST_CASE("#1331: a referential-integrity rejection carries no validator detail") {
    SECTION("ParamEnumNotEnum") {
        const Served d =
            served(blob_of({channel(0), param(1, 0, kKindContinuous), param_enum(1, 0)}));
        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        run_to_rejection(rig);
        const LifecycleEvent ev =
            rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode);
        REQUIRE(ev.rejected_status == AdmissionStatus::ParamEnumNotEnum);
        check_no_detail(ev);
    }
    SECTION("DanglingParamEnum") {
        const Served d = served(blob_of(dangling_enum_tail()));
        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        run_to_rejection(rig);
        const LifecycleEvent ev =
            rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode);
        REQUIRE(ev.rejected_status == AdmissionStatus::DanglingParamEnum);
        check_no_detail(ev);
    }
}

// =================================================================================================
// #1343: cross-node rejection poisoning via a forged descriptor cache key — the rig the review of
// #1327 did not build
// =================================================================================================
//
// The hypothesis (review of #1327): reject_descriptor() sweeps every node in ReadingDescriptor
// whose (module_type, desc_len, desc_crc) equals the entry's KEY, and a module authors its own
// IDENTIFY answer. So a module that advertises an honest product's triple and then serves refused
// bytes might drag a co-keyed honest module into DescriptorRejected, which is terminal until
// re-attach.
//
// The rig: two modules, one per backplane, both answering IDENTIFY with the HONEST blob's triple.
// One serves the honest blob; the other serves a DIFFERENT, same-length blob that the engine would
// refuse, under the honest blob's CRC (served_as()). Whichever module identifies first claims the
// cache entry and its bridge then answers ERR_BUSY for a while (trunk §8 mandates that answer for
// a bridge whose module bus is not ready; CLAUDE.md rule 6). That stall is what makes the
// two nodes share the entry. Without it, the chunk ring's priority over the IDENTIFY scan
// (core_engine.cpp's issue_demand(), R-07) finishes a two-chunk read before the second module is
// identified at all, and the two never co-read. That was observed while building this rig: the
// second node identified only after the first was already Discovered or discarded. The stall
// also models an attacker's free choice: a forging module that claims first can stall at will.
//
// What happens to the SHARED reassembly buffer. Before #1362 the waiter was resumed into it as
// well, so a completed blob could be a SPLICE of the claimant's chunk 0 and the waiter's chunk 1.
// The maintainer's ruling of 2026-12-26 (docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
// design choices", item 2) ended that: one module fills an entry at a time, and the waiter
// contributes no chunk. So (demonstrated by the case below, per row) the blob is the claimant's own
// from end to end:
//   * honest module first: the blob is the honest one. It is admitted, and the forger shares it
//     without having been asked for a byte;
//   * forger first: the blob is the forger's own. on_desc_chunk() compares l3::descriptor_crc over
//     it with the advertised CRC, they differ, and the entry is DISCARDED (in_use = false, the
//     forger back to Identifying). finish_descriptor() and therefore reject_descriptor() are never
//     reached. The honest waiter finds no entry, goes back through IDENTIFY (resume_desc_read())
//     and makes its own full read.
// In no such row is the honest module denied, and no NodeDescriptorRejected is reported at all.
//
// VERDICT of #1343: CONFIRMED, and closed by #1362. The first case below is the CRC-DIFFERING half
// of the rig: there the content-CRC comparison in on_desc_chunk() discards a forger's read and the
// honest module survives. The second case removes that comparison's protection the way an attacker
// does — by CHOOSING refused bytes whose CRC-16 equals the honest descriptor's. Before #1362 the
// honest module was dragged into DescriptorRejected by it. The comparison is a 16-bit check
// standing in front of bytes the forging module picks itself, so it is a CONTROL, not a guarantee,
// and a cheap exhaustive search over three free bytes defeats it. Rule 11 labels:
//   * Demonstrated by the first case ("#1343: ... whose CRC-16 DIFFERS ..."): when the forged
//     bytes' CRC-16 differs from the advertised one, the honest node is Discovered, on the honest
//     bytes, in all four rows (two identification orders x two placements of the forged
//     difference). It is reported exactly once and never rejected, never unreadable, never
//     changed, and does not loop in Identifying (asserted after running 100 superframes past
//     quiescence).
//   * Demonstrated by the second case ("#1343 CONFIRMED: ..."): with a CRC-16 collision found by
//     exhaustive search over three PARAM `name` bytes — bytes neither l3::validate_descriptor()
//     nor admit_descriptor() constrains beyond UTF-8 — the forger's own blob clears the
//     content-CRC comparison and finish_descriptor() refuses it DanglingParamScope. The forger
//     ALONE is rejected for it, in the order in which it reads first. The honest module is
//     Discovered on its own bytes in both orders.
//   * ASSUMED (not demonstrated here): the same for a collision placed in chunk 0. Only a forged
//     difference in chunk 1 is built. By construction of on_desc_chunk() a chunk is written only
//     for the entry's filler, whichever chunk it is.
//   * What closed it is WHO fills the entry, not a tighter content check: the cache key is
//     attacker-chosen, so no such check could (docs/OPEN-QUESTIONS.md, 2026-12-22, #1343). Nor did
//     the 2026-12-22 ruling "#1343 - reject per cache entry" on its own: the forger and the honest
//     module are on the SAME entry here, so an entry-scoped rejection would still reach both.
//   * The forging module is ALSO Discovered on the honest bytes in every row of the first case.
//     It inherits the honest descriptor, which docs/THREAT-MODEL.md §5's #110 F3 row already
//     accepts. That is characterisation, not endorsement.

namespace {

// Where the refused blob differs from the honest one. Both blobs span exactly two READ_DESC
// chunks, so a splice could only be the claimant's chunk 0 plus the waiter's chunk 1.
enum class Differs { InChunk0Only, InChunk1Only };
// Which module identifies first, and therefore claims the entry (claim_descriptor()).
enum class First { Honest, Forger };

// The honest descriptor (admitted, as "#160: the honest descriptor ... is admitted" shows).
std::vector<uint8_t> poison_honest_blob() {
    return blob_of(honest_tail());
}

// A same-length blob the engine refuses, differing from the honest one in one chunk only.
std::vector<uint8_t> poison_refused_blob(Differs where) {
    if (where == Differs::InChunk1Only) {
        // The last PARAM re-scoped from channel 1 to undeclared channel 5: one byte, at the tail.
        // Passes the streaming validator, then fails the referential pass (DanglingParamScope).
        std::vector<Rec> tail = honest_tail();
        tail.back() = param(3, 5);
        return blob_of(tail);
    }
    // NAME's first byte made 0xFF: not UTF-8, one byte, early in the blob. The streaming validator
    // refuses it (FailsValidation), as "#1257: ... NAME not UTF-8" does.
    std::vector<Rec> r = required_base();
    for (Rec& rec : r) {
        if (rec.type == omgp::TLV_NAME) {
            rec.value[0] = 0xFF;
        }
    }
    const std::vector<Rec> tail = honest_tail();
    r.insert(r.end(), tail.begin(), tail.end());
    return serialise(r);
}

// slot_script()'s answers, except that the module's bridge stalls its descriptor read after
// chunk 0: ERR_BUSY for a while, then honest chunks for ever. The shape is
// test_core_discovery.cpp's StallsMidReadBackplane: the first ErrorStep is the enrolment PING's,
// because a wildcard is taken by the first request of any class that reaches it (mock_l3_node.hpp).
std::vector<L3Step> stalling_slot_script(const Served& d, int refusals = 6) {
    std::vector<L3Step> s = slot_script(0x01u, d);
    REQUIRE(s.size() == 5u);
    REQUIRE(s[3].kind == L3Step::Kind::DescChunk);
    REQUIRE(s[4].kind == L3Step::Kind::Param);
    const L3Step chunk = s[3];
    const L3Step param_ok = s[4];
    // Keep slot map, status and IDENTIFY; rebuild the rest.
    s.resize(3);
    s.push_back(L3Step::of(omgp_test::ErrorStep{omgp::ERR_BUSY})); // the enrolment PING's
    s.push_back(chunk);                                            // chunk 0, as served
    for (int i = 0; i < refusals; ++i) {
        s.push_back(L3Step::of(omgp_test::ErrorStep{omgp::ERR_BUSY})); // stalled
    }
    s.push_back(chunk); // then every READ_DESC answered for ever
    s.push_back(param_ok);
    return s;
}

bool same_bytes(const omgp::core::DescriptorCacheEntry* e, const std::vector<uint8_t>& b) {
    return e != nullptr && e->complete && e->len == b.size() &&
           std::memcmp(e->blob, b.data(), b.size()) == 0;
}

} // namespace

TEST_CASE("#1343: a co-keyed module serving refused same-length bytes whose CRC-16 DIFFERS from "
          "the honest descriptor's does not deny the honest module — in both identification "
          "orders the shared read is discarded by the content-CRC comparison or completes as the "
          "honest blob, and no node is rejected") {
    struct Row {
        const char* name;
        First first;
        Differs where;
        // Whether the first read's blob is byte-for-byte the honest one. The claimant supplies all
        // of it (#1362), so this is true exactly when the honest module is the claimant.
        bool first_read_is_honest;
    };
    const Row rows[] = {
        {"honest first; forger differs in chunk 1", First::Honest, Differs::InChunk1Only, true},
        {"honest first; forger differs in chunk 0", First::Honest, Differs::InChunk0Only, true},
        {"forger first; forger differs in chunk 1", First::Forger, Differs::InChunk1Only, false},
        {"forger first; forger differs in chunk 0", First::Forger, Differs::InChunk0Only, false},
    };
    for (const Row& row : rows) {
        INFO(row.name);
        const std::vector<uint8_t> honest_bytes = poison_honest_blob();
        const std::vector<uint8_t> refused_bytes = poison_refused_blob(row.where);

        // --- Premises: the rig is the one #1343 asks for, or nothing below means anything. ---
        // Same length, and exactly two chunks, so the stall falls between the two.
        REQUIRE(refused_bytes.size() == honest_bytes.size());
        REQUIRE(honest_bytes.size() > kChunk);
        REQUIRE(honest_bytes.size() <= 2u * kChunk);
        // Refused: by the streaming validator (chunk-0 case) or by the referential pass.
        omgp::l3::DescriptorReport report{};
        const omgp::l3::Status verdict =
            omgp::l3::validate_descriptor(refused_bytes.data(), refused_bytes.size(), report);
        const bool validates = verdict == omgp::l3::Status::Ok;
        if (row.where == Differs::InChunk0Only) {
            REQUIRE_FALSE(validates);
        } else {
            REQUIRE(validates);
            REQUIRE(admit(refused_bytes) == AdmissionStatus::DanglingParamScope);
        }
        REQUIRE(admit(honest_bytes) == AdmissionStatus::Ok);
        // The difference lies in exactly the chunk the row names.
        const bool chunk0_equal =
            std::memcmp(honest_bytes.data(), refused_bytes.data(), kChunk) == 0;
        const size_t tail_len = honest_bytes.size() - kChunk;
        const bool chunk1_equal =
            std::memcmp(honest_bytes.data() + kChunk, refused_bytes.data() + kChunk, tail_len) == 0;
        REQUIRE(chunk0_equal == (row.where == Differs::InChunk1Only));
        REQUIRE(chunk1_equal == (row.where == Differs::InChunk0Only));
        // The forgery: the advertised CRC is the honest one, and it is NOT the refused bytes' own.
        const Served honest = served(honest_bytes);
        const Served forged = served_as(refused_bytes, honest.crc);
        REQUIRE(omgp::l3::descriptor_crc(refused_bytes.data(), refused_bytes.size()) != honest.crc);

        // R-06 hands the lower node id to kBp, and the IDENTIFY scan reaches it first. The stall
        // goes on whichever module claims, so that the other one joins the entry as a waiter.
        Rig rig;
        const uint8_t honest_bp = row.first == First::Honest ? kBp : kBp2;
        const uint8_t forger_bp = row.first == First::Honest ? kBp2 : kBp;
        rig.install(kBp, stalling_slot_script(row.first == First::Honest ? honest : forged));
        rig.install(kBp2, slot_script(0x01u, row.first == First::Honest ? forged : honest));

        // Sampled at EVERY step, not every superframe: the shared window is a few superframes.
        bool shared = false;
        size_t entries_while_shared_max = 0;
        size_t entries_while_shared_min = SIZE_MAX;
        bool claimant_reading_before_waiter_identified = false;
        const auto terminal = [](DiscoveryState s) {
            return s == DiscoveryState::Discovered || s == DiscoveryState::DescriptorRejected ||
                   s == DiscoveryState::DescriptorUnreadable;
        };
        rig.run_until(
            [&] {
                const uint8_t h = rig.node_behind(honest_bp);
                const uint8_t f = rig.node_behind(forger_bp);
                if (h == 0 || f == 0) {
                    return false;
                }
                const DiscoveryState hs = rig.engine().discovery_state(h);
                const DiscoveryState fs = rig.engine().discovery_state(f);
                const uint8_t claimant = row.first == First::Honest ? h : f;
                const uint8_t waiter = row.first == First::Honest ? f : h;
                if (!shared &&
                    rig.engine().discovery_state(claimant) == DiscoveryState::ReadingDescriptor &&
                    rig.transcript().count_for(omgp::OP_IDENTIFY, waiter) == 0u) {
                    claimant_reading_before_waiter_identified = true;
                }
                if (hs == DiscoveryState::ReadingDescriptor &&
                    fs == DiscoveryState::ReadingDescriptor) {
                    shared = true;
                    const size_t n = Bk::cache_entries_in_use(rig.engine());
                    entries_while_shared_max = std::max(n, entries_while_shared_max);
                    entries_while_shared_min = std::min(n, entries_while_shared_min);
                }
                return terminal(hs) && terminal(fs);
            },
            600u);
        const uint8_t h = rig.node_behind(honest_bp);
        const uint8_t f = rig.node_behind(forger_bp);
        REQUIRE(h != 0);
        REQUIRE(f != 0);
        REQUIRE(h != f);
        // The order the row names is the order that happened: the claimant was reading before
        // the waiter had sent a single IDENTIFY.
        REQUIRE(claimant_reading_before_waiter_identified);
        // The rig COLLIDED: both nodes were in ReadingDescriptor at once, on one cache entry, and
        // both carry the same key. Without this a pass could be two nodes that never shared.
        REQUIRE(shared);
        CHECK(entries_while_shared_min == 1u);
        CHECK(entries_while_shared_max == 1u);
        const omgp::core::NodeRecord& hn = Bk::node(rig.engine(), h);
        const omgp::core::NodeRecord& fn = Bk::node(rig.engine(), f);
        CHECK(hn.module_type == fn.module_type);
        CHECK(hn.desc_len == fn.desc_len);
        CHECK(hn.desc_crc == fn.desc_crc);
        // Ruling 2026-12-26, item 2: the waiter feeds nobody's buffer. It is asked for no byte when
        // the honest read it waited on is admitted, and reads for itself when the forger's was not.
        const uint8_t waiter = row.first == First::Honest ? f : h;
        if (row.first == First::Honest) {
            CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, waiter) == 0u);
        } else {
            CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, waiter) >= 1u);
        }

        // Past quiescence: nothing changes any more for either MODULE. Counted per node id, not
        // in total: the stalled bridge's trunk §7 busy back-off is reported against the
        // BACKPLANE's address and its episode may end later. That is not a module event.
        const auto node_events = [&] {
            size_t n = 0;
            for (const LifecycleEvent& e : rig.recorder().events) {
                n += (e.node_id == h || e.node_id == f) ? 1u : 0u;
            }
            return n;
        };
        const size_t events_at_terminal = node_events();
        const size_t identify_h = rig.transcript().count_for(omgp::OP_IDENTIFY, h);
        const size_t identify_f = rig.transcript().count_for(omgp::OP_IDENTIFY, f);
        const size_t read_h = rig.transcript().count_for(omgp::OP_READ_DESC, h);
        const size_t read_f = rig.transcript().count_for(omgp::OP_READ_DESC, f);
        rig.run_superframes(100u);
        CHECK(node_events() == events_at_terminal);
        CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, h) == identify_h);
        CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, f) == identify_f);
        CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, h) == read_h);
        CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, f) == read_f);

        // --- The honest node's disposition, against EVERY outcome it could have had. ---
        const DiscoveryState hs = rig.engine().discovery_state(h);
        CHECK(hs == DiscoveryState::Discovered);
        CHECK(hs != DiscoveryState::DescriptorRejected);   // the hypothesised denial
        CHECK(hs != DiscoveryState::DescriptorUnreadable); // protocol-l3 §4 budget denial
        CHECK(hs != DiscoveryState::Identifying);          // looping on IDENTIFY
        CHECK(hs != DiscoveryState::ReadingDescriptor);    // stuck mid-read
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, h) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, h) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, h) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorChanged, h) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRemoved, h) == 0u);
        // Described by ITS OWN bytes, not the refused ones nor a splice of them.
        CHECK(same_bytes(hn.descriptor, honest_bytes));
        // And it remains operable: a SET_PARAM is accepted at the API.
        CHECK(rig.engine().set_param(h, 1, kModuleScope, 1) == CoreStatus::Ok);

        // --- The forging node (characterisation: #110 F3 inheritance, already accepted). ---
        CHECK(rig.engine().discovery_state(f) == DiscoveryState::Discovered);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, f) == 1u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, f) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, f) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorChanged, f) == 0u);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeRemoved, f) == 0u);
        CHECK(same_bytes(fn.descriptor, honest_bytes));

        // --- reject_descriptor() was never reached, by anyone. ---
        CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorRejected) == 0u);
        // One complete entry, holding the honest bytes, shared by both.
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);
        CHECK(hn.descriptor == fn.descriptor);

        // --- Whose bytes the first read was. ---
        // The honest module's: admitted as is, so each module identified once and nothing was
        // re-read. The forger's: the content-CRC comparison discarded the entry, and the honest
        // waiter came back through IDENTIFY exactly once more, for its own full read.
        if (row.first_read_is_honest) {
            CHECK(identify_h == 1u);
            CHECK(identify_f == 1u);
        } else {
            CHECK(identify_h == 2u);
        }
    }
}

// =================================================================================================
// #1343, the other half: the same rig with a CHOSEN CRC-16 collision — CONFIRMED, inverted by #1362
// =================================================================================================
//
// The case above is safe only because the refused bytes' CRC-16 differs from the advertised one.
// That is a 16-bit check standing in front of bytes the forging module authors itself, so it is a
// CONTROL on the current contents of core/core_engine.cpp, not a guarantee. This case removes it
// the way an attacker does: by searching for refused bytes whose CRC-16 EQUALS the honest
// descriptor's. The search runs over three PARAM `name` bytes, which neither
// l3::validate_descriptor() nor admit_descriptor() constrains beyond UTF-8, so every candidate is
// a structurally valid descriptor; 94^3 = 830 584 candidates against a 16-bit code expects ~12.7
// hits, and the search is exhaustive and deterministic (no randomness, no flake: it either finds
// one on this blob or the case FAILS loudly rather than passing vacuously).
//
// All three bytes, and the re-scoped PARAM that makes the blob refusable, lie in CHUNK 1, so before
// #1362 the splice the engine assembled — the honest claimant's chunk 0 plus the forging waiter's
// chunk 1 — WAS the forged blob, and reject_descriptor() then swept every node in ReadingDescriptor
// carrying the entry's key, the HONEST module included. This case asserted that denial, as a
// KNOWN-BAD characterisation to be inverted once the remedy was ruled.
//
// It now pins the ruling: docs/OPEN-QUESTIONS.md, 2026-12-26 "Maintainer rulings on eight open
// design choices", item 2 — one module fills an entry at a time, a waiter contributes no chunk, and
// a rejection reaches only the module that read. Both identification orders, as the maintainer
// ruled on #1362 on 2026-12-27:
//   * honest module first: its read is admitted and the forger, asked for nothing, shares it. That
//     is the inheritance docs/THREAT-MODEL.md §5 accepts (#110 F3);
//   * forger first: the forger alone is rejected, once, and the honest module reads for itself.

namespace {

// Offsets of the single-byte PARAM `name` fields in `b`. protocol-l3 §4.1's PARAM is
// {id, scope, kind, default:u16, name...}, so the name begins at value + 5.
std::vector<size_t> param_name_offsets(const std::vector<uint8_t>& b) {
    std::vector<size_t> offs;
    size_t i = 0;
    while (i + 2u <= b.size()) {
        const uint8_t type = b[i];
        const uint8_t len = b[i + 1u];
        const size_t val = i + 2u;
        if (val + len > b.size()) {
            break;
        }
        if (type == omgp::TLV_PARAM && len > 5u) {
            offs.push_back(val + 5u);
        }
        i = val + len;
    }
    return offs;
}

// The honest blob with (a) its last PARAM re-scoped to undeclared channel 5 — the Differs::
// InChunk1Only refusal above — and (b) three PARAM `name` bytes chosen so that
// descriptor_crc(forged) == `target_crc`. Every byte it changes lies in chunk 1.
std::vector<uint8_t> crc_colliding_refused_blob(const std::vector<uint8_t>& honest,
                                                uint16_t target_crc) {
    std::vector<Rec> tail = honest_tail();
    tail.back() = param(3, 5); // undeclared channel -> AdmissionStatus::DanglingParamScope
    std::vector<Rec> all = required_base();
    all.insert(all.end(), tail.begin(), tail.end());
    std::vector<uint8_t> b = serialise(all);
    REQUIRE(b.size() == honest.size());
    const std::vector<size_t> names = param_name_offsets(b);
    REQUIRE(names.size() >= 3u);
    const size_t p0 = names[names.size() - 1u];
    const size_t p1 = names[names.size() - 2u];
    const size_t p2 = names[names.size() - 3u];
    // All three are free bytes in chunk 1, so a splice of the two reads would be exactly this blob.
    REQUIRE(p0 >= kChunk);
    REQUIRE(p1 >= kChunk);
    REQUIRE(p2 >= kChunk);
    // Printable ASCII only: every candidate stays valid UTF-8, so the streaming validator keeps
    // passing it and the refusal stays the referential one.
    for (uint8_t x = 0x21u; x <= 0x7Eu; ++x) {
        b[p0] = x;
        for (uint8_t y = 0x21u; y <= 0x7Eu; ++y) {
            b[p1] = y;
            for (uint8_t z = 0x21u; z <= 0x7Eu; ++z) {
                b[p2] = z;
                if (omgp::l3::descriptor_crc(b.data(), b.size()) == target_crc) {
                    return b;
                }
            }
        }
    }
    FAIL("no CRC-16 collision in 94^3 candidates over three PARAM name bytes");
    return b;
}

} // namespace

TEST_CASE("#1343 CONFIRMED, closed by #1362: a co-keyed module serving refused bytes whose CRC-16 "
          "EQUALS the honest descriptor's clears the content-CRC comparison, and the honest module "
          "is Discovered on its own bytes whichever of the two reads first — a forger that reads "
          "is rejected alone, one that waits inherits") {
    const First first = GENERATE(First::Honest, First::Forger);
    INFO((first == First::Honest ? "honest module first" : "forger first"));
    const std::vector<uint8_t> honest_bytes = poison_honest_blob();
    const Served honest = served(honest_bytes);
    const std::vector<uint8_t> refused_bytes = crc_colliding_refused_blob(honest_bytes, honest.crc);

    // --- Premises: without every one of these the outcome below would prove nothing. ---
    REQUIRE(refused_bytes.size() == honest_bytes.size());
    REQUIRE(refused_bytes != honest_bytes);
    // THE COLLISION: recomputed over the whole blob with the engine's own function, so the
    // search's shortcuts cannot flatter it.
    REQUIRE(omgp::l3::descriptor_crc(refused_bytes.data(), refused_bytes.size()) == honest.crc);
    // Confined to chunk 1, so "honest chunk 0 + forger chunk 1" is the forged blob itself.
    REQUIRE(std::memcmp(honest_bytes.data(), refused_bytes.data(), kChunk) == 0);
    // Structurally valid, refused only by the referential pass — the path to reject_descriptor().
    omgp::l3::DescriptorReport report{};
    REQUIRE(omgp::l3::validate_descriptor(refused_bytes.data(), refused_bytes.size(), report) ==
            omgp::l3::Status::Ok);
    REQUIRE(admit(refused_bytes) == AdmissionStatus::DanglingParamScope);
    REQUIRE(admit(honest_bytes) == AdmissionStatus::Ok);

    // The module that is first claims the entry and its bridge stalls with ERR_BUSY (trunk §8); the
    // other joins the entry as a waiter. With the honest module first, the forger supplying chunk 1
    // here is what used to deny it.
    const Served forged = served_as(refused_bytes, honest.crc);
    const uint8_t honest_bp = first == First::Honest ? kBp : kBp2;
    const uint8_t forger_bp = first == First::Honest ? kBp2 : kBp;
    Rig rig;
    rig.install(kBp, stalling_slot_script(first == First::Honest ? honest : forged));
    rig.install(kBp2, slot_script(0x01u, first == First::Honest ? forged : honest));

    bool shared = false;
    const auto terminal = [](DiscoveryState s) {
        return s == DiscoveryState::Discovered || s == DiscoveryState::DescriptorRejected ||
               s == DiscoveryState::DescriptorUnreadable;
    };
    rig.run_until(
        [&] {
            const uint8_t hh = rig.node_behind(honest_bp);
            const uint8_t ff = rig.node_behind(forger_bp);
            if (hh == 0 || ff == 0) {
                return false;
            }
            const DiscoveryState a = rig.engine().discovery_state(hh);
            const DiscoveryState b = rig.engine().discovery_state(ff);
            if (a == DiscoveryState::ReadingDescriptor && b == DiscoveryState::ReadingDescriptor) {
                shared = true;
            }
            return terminal(a) && terminal(b);
        },
        600u);

    const uint8_t h = rig.node_behind(honest_bp);
    const uint8_t f = rig.node_behind(forger_bp);
    REQUIRE(h != 0);
    REQUIRE(f != 0);
    REQUIRE(h != f);
    // The rig really did collide on ONE entry: both nodes in ReadingDescriptor at once, same key.
    REQUIRE(shared);
    const omgp::core::NodeRecord& hn = Bk::node(rig.engine(), h);
    const omgp::core::NodeRecord& fn = Bk::node(rig.engine(), f);
    CHECK(hn.module_type == fn.module_type);
    CHECK(hn.desc_len == fn.desc_len);
    CHECK(hn.desc_crc == fn.desc_crc);
    rig.run_superframes(100u);

    // --- The honest module: Discovered, on its own bytes, and usable. ---
    const DiscoveryState hs = rig.engine().discovery_state(h);
    INFO("honest node state = " << static_cast<int>(hs));
    CHECK(hs == DiscoveryState::Discovered);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, h) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, h) == 0u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, h) == 1u);
    REQUIRE(hn.descriptor != nullptr);
    CHECK(same_bytes(hn.descriptor, honest_bytes)); // no splice: not one byte is the forger's
    CHECK(rig.engine().set_param(h, 1, kModuleScope, 1) == CoreStatus::Ok);
    // One entry, the honest one. A rejected read is freed, never cached (#160).
    CHECK(Bk::entry_for(rig.engine(), h) == hn.descriptor);
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);

    // --- The forger. ---
    const DiscoveryState fs = rig.engine().discovery_state(f);
    INFO("forging node state = " << static_cast<int>(fs));
    const size_t forger_reads = rig.transcript().count_for(omgp::OP_READ_DESC, f);
    if (first == First::Honest) {
        // It waited, was asked for nothing, and shares what the honest module served.
        CHECK(forger_reads == 0u);
        CHECK(fs == DiscoveryState::Discovered);
        CHECK(fn.descriptor == hn.descriptor);
        CHECK(rejections(rig) == 0u);
    } else {
        // It really did serve its whole blob, so the rejection is of its own bytes; and it alone
        // is told, once.
        CHECK(forger_reads >= chunks_for(forged));
        CHECK(fs == DiscoveryState::DescriptorRejected);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorRejected, f) == 1u);
        CHECK(rejections(rig) == 1u);
        CHECK(rig.recorder().first(LifecycleKind::NodeDescriptorRejected, f).rejected_status ==
              AdmissionStatus::DanglingParamScope);
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, f) == 0u);
        CHECK(fn.descriptor == nullptr);
        CHECK(rig.engine().set_param(f, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
        // The honest module then read its whole descriptor itself.
        CHECK(rig.transcript().count_for(omgp::OP_READ_DESC, h) == chunks_for(honest));
    }
}

// =================================================================================================
// #1362 (maintainer ruling 2026-12-26, docs/OPEN-QUESTIONS.md "Maintainer rulings on eight open
// design choices", item 2; it carries #1361 and #1171): one module fills a descriptor cache entry
// at a time. A co-keyed module waits. It is asked for nothing and spends nothing while the read
// runs, shares the entry if the read is admitted, and otherwise makes its own.
// =================================================================================================

namespace {

bool terminal_state(DiscoveryState s) {
    return s == DiscoveryState::Discovered || s == DiscoveryState::DescriptorRejected ||
           s == DiscoveryState::DescriptorUnreadable;
}

bool reading(Rig& rig, uint8_t node) {
    return node != 0 && rig.engine().discovery_state(node) == DiscoveryState::ReadingDescriptor;
}

size_t reads(Rig& rig, uint8_t node) {
    return rig.transcript().count_for(omgp::OP_READ_DESC, node);
}

// Runs until the modules behind kBp and kBp2 are both in ReadingDescriptor on ONE entry, kBp's the
// one that claimed it. Every case below starts here, so none can pass on two nodes that never met.
void run_to_shared_entry(Rig& rig, uint8_t& filler, uint8_t& waiter) {
    rig.run_until(
        [&] { return reading(rig, rig.node_behind(kBp)) && reading(rig, rig.node_behind(kBp2)); },
        200u);
    filler = rig.node_behind(kBp);
    waiter = rig.node_behind(kBp2);
    REQUIRE(Bk::cache_entries_in_use(rig.engine()) == 1u);
    REQUIRE(Bk::entry_for(rig.engine(), filler) != nullptr);
    REQUIRE(Bk::entry_for(rig.engine(), filler) == Bk::entry_for(rig.engine(), waiter));
    REQUIRE_FALSE(Bk::entry_for(rig.engine(), filler)->complete);
    REQUIRE(reads(rig, filler) >= 1u); // it is reading
}

// `s` with every READ_DESC answered from `bytes` instead: what a module serves, apart from what it
// advertised. `bytes` must outlive the rig.
std::vector<L3Step> serving(std::vector<L3Step> s, const std::vector<uint8_t>& bytes) {
    for (L3Step& step : s) {
        if (step.kind == L3Step::Kind::DescChunk) {
            step = L3Step::of(DescChunkStep{bytes.data(), static_cast<uint16_t>(bytes.size())});
        }
    }
    return s;
}

// slot_script()'s answers, except that every READ_DESC is refused ERR_BUSY for ever: with no
// DescChunk step, the class falls back to the ErrorStep the enrolment PING consumed
// (mock_l3_node.hpp).
std::vector<L3Step> busy_slot_script(const Served& d, uint32_t occupied = 0x01u) {
    std::vector<L3Step> s = slot_script(occupied, d);
    REQUIRE(s[3].kind == L3Step::Kind::DescChunk);
    s[3] = L3Step::of(omgp_test::ErrorStep{omgp::ERR_BUSY});
    return s;
}

} // namespace

TEST_CASE("#1362: a waiter on a read that is ADMITTED shares the entry without ever being asked "
          "for a byte") {
    const Served d = served(poison_honest_blob());
    Rig rig;
    rig.install(kBp, stalling_slot_script(d));
    rig.install(kBp2, slot_script(0x01u, d));
    uint8_t filler = 0;
    uint8_t waiter = 0;
    run_to_shared_entry(rig, filler, waiter);
    rig.run_until(
        [&] { return rig.engine().discovery_state(waiter) == DiscoveryState::Discovered; }, 200u);
    // Both on the one entry, in the same step: attach_descriptor() is unchanged (SC-004).
    CHECK(rig.engine().discovery_state(filler) == DiscoveryState::Discovered);
    rig.run_superframes(50u);
    CHECK(reads(rig, waiter) == 0u);
    CHECK(Bk::node(rig.engine(), waiter).desc_requests == 0u);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, waiter) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, waiter) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, filler) == 1u);
    const omgp::core::DescriptorCacheEntry* shared = Bk::node(rig.engine(), waiter).descriptor;
    REQUIRE(shared != nullptr);
    CHECK(shared == Bk::node(rig.engine(), filler).descriptor);
    CHECK(shared->refcount == 2u);
    CHECK(same_bytes(shared, d.bytes));
}

TEST_CASE("#1362/#1171: while the filler is refused ERR_BUSY for ever its waiter issues no "
          "READ_DESC and spends no read budget, and it reads the descriptor itself once "
          "protocol-l3 §4's budget has ended the filler's read") {
    // The faulty twin of #1171: the same product, behind a bridge that is always busy (trunk §8).
    const Served d = served(poison_honest_blob());
    Rig rig;
    rig.install(kBp, busy_slot_script(d));
    rig.install(kBp2, slot_script(0x01u, d));
    uint8_t filler = 0;
    uint8_t waiter = 0;
    run_to_shared_entry(rig, filler, waiter);

    constexpr uint32_t kHold = 200u;
    rig.run_superframes(kHold);
    CHECK(reads(rig, waiter) == 0u);
    CHECK(Bk::node(rig.engine(), waiter).desc_requests == 0u);
    CHECK(reading(rig, waiter));
    CHECK(reading(rig, filler));

    // Pre-spent, as `#161 (protocol-l3 §4): READ_DESC refused ERR_BUSY for ever spends the same
    // budget ...` is and for its reason: trunk §7's back-off spaces the refusals up to
    // TRUNK_busy_backoff_ceiling_ms apart, so all 128 take about two minutes of rig time. The tail
    // is still spent through the back-off.
    constexpr uint32_t kBudget = omgp::LIMIT_desc_read_attempt_budget;
    constexpr uint32_t kTail = 4u;
    omgp::core::NodeRecord& fn = Bk::node(rig.engine(), filler);
    REQUIRE(fn.desc_requests > 0u);
    REQUIRE(fn.desc_requests < kBudget - kTail);
    fn.desc_requests = static_cast<uint16_t>(kBudget - kTail);
    const size_t filler_reads = reads(rig, filler);
    const uint32_t ceiling_superframes =
        static_cast<uint32_t>((static_cast<uint64_t>(omgp::TRUNK_busy_backoff_ceiling_ms) * 1000u) /
                              omgp::TRUNK_T_poll_us);
    rig.run_until(
        [&] {
            return rig.engine().discovery_state(filler) == DiscoveryState::DescriptorUnreadable;
        },
        (kTail + 1u) * (2u * ceiling_superframes + 1u));
    CHECK(reads(rig, filler) - filler_reads == kTail);
    CHECK(reads(rig, waiter) == 0u); // to the very end of the filler's budget

    // The wait ends with the filler's budget: this many superframes later the waiter has read its
    // two chunks and is Discovered.
    constexpr uint32_t kOwnRead = 4u;
    const uint32_t ended = Bk::superframe(rig.engine());
    rig.run_until([&] { return terminal_state(rig.engine().discovery_state(waiter)); }, 100u);
    CHECK(Bk::superframe(rig.engine()) - ended <= kOwnRead);

    rig.run_superframes(100u);
    CHECK(rig.engine().discovery_state(waiter) == DiscoveryState::Discovered);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, waiter) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, waiter) == 0u);
    CHECK(same_bytes(Bk::node(rig.engine(), waiter).descriptor, d.bytes));
    // Its own read, charged to it; the filler's budget, charged to the filler.
    CHECK(Bk::node(rig.engine(), waiter).desc_requests == chunks_for(d));
    CHECK(reads(rig, waiter) == chunks_for(d));
    CHECK(fn.desc_requests == kBudget);
    CHECK(rig.engine().discovery_state(filler) == DiscoveryState::DescriptorUnreadable);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, filler) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, filler) == 0u);
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);
}

TEST_CASE("#1362: a filler whose read is abandoned for its own fault goes back to IDENTIFY alone — "
          "the waiter makes its own full read and is Discovered on its own bytes") {
    // Every arm of on_desc_chunk() that sends the filler back to Identifying on its answer. The
    // content-CRC one is `#1343: ... whose CRC-16 DIFFERS ...`, forger first.
    const Served d = served(poison_honest_blob());
    // Nothing past chunk 0, so the second chunk is empty while bytes remain (protocol-l3 §3.1).
    const std::vector<uint8_t> short_bytes(d.bytes.begin(), d.bytes.begin() + kChunk);
    // More than the advertised desc_len has room for.
    std::vector<uint8_t> long_bytes = d.bytes;
    long_bytes.resize(2u * kChunk + 1u, 0xEEu);
    REQUIRE(long_bytes.size() > d.bytes.size());
    enum class Fault { Empty, OverLong, WrongOffset };
    const Fault fault = GENERATE(Fault::Empty, Fault::OverLong, Fault::WrongOffset);
    INFO("fault " << static_cast<int>(fault));

    Rig rig;
    const std::vector<L3Step> honest_steps = stalling_slot_script(d);
    rig.install(kBp, fault == Fault::Empty      ? serving(honest_steps, short_bytes)
                     : fault == Fault::OverLong ? serving(honest_steps, long_bytes)
                                                : honest_steps);
    if (fault == Fault::WrongOffset) {
        rig.node().set_desc_offset_fault(kBp, 1u, 0u); // chunk 0 honest, then "offset 0" for ever
    }
    rig.install(kBp2, slot_script(0x01u, d));
    uint8_t filler = 0;
    uint8_t waiter = 0;
    run_to_shared_entry(rig, filler, waiter);
    rig.run_until(
        [&] { return rig.engine().discovery_state(filler) == DiscoveryState::Identifying; }, 100u);
    // Up to the abandoned read the waiter was asked for nothing, and it is no worse off for it.
    CHECK(reads(rig, waiter) == 0u);
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);

    rig.run_until(
        [&] {
            return terminal_state(rig.engine().discovery_state(filler)) &&
                   terminal_state(rig.engine().discovery_state(waiter));
        },
        400u);
    rig.run_superframes(100u);
    CHECK(rig.engine().discovery_state(waiter) == DiscoveryState::Discovered);
    CHECK(same_bytes(Bk::node(rig.engine(), waiter).descriptor, d.bytes));
    CHECK(reads(rig, waiter) == chunks_for(d));
    CHECK(Bk::node(rig.engine(), waiter).desc_requests == chunks_for(d));
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, waiter) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, waiter) == 0u);
    // The faulty module identified again and then inherits the cached descriptor (#110 F3).
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, filler) >= 2u);
    CHECK(rig.engine().discovery_state(filler) == DiscoveryState::Discovered);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, filler) == 1u);
    CHECK(rig.recorder().count_for(LifecycleKind::NodeDescriptorUnreadable, filler) == 0u);
    CHECK(rejections(rig) == 0u);
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);
}

TEST_CASE("#1362: with two waiters on a rejected read, one of them makes the next read and the "
          "other waits again and shares it") {
    const Served honest = served(poison_honest_blob());
    const std::vector<uint8_t> refused = crc_colliding_refused_blob(honest.bytes, honest.crc);
    const Served forged = served_as(refused, honest.crc);
    constexpr uint8_t kBp3 = omgp::ADDR_backplane_min + 2u;
    Rig rig;
    rig.install(kBp, stalling_slot_script(forged, 14)); // long enough for both others to join
    rig.install(kBp2, slot_script(0x01u, honest));
    rig.install(kBp3, slot_script(0x01u, honest));
    bool all_shared = false;
    rig.run_until(
        [&] {
            const uint8_t f = rig.node_behind(kBp);
            const uint8_t a = rig.node_behind(kBp2);
            const uint8_t b = rig.node_behind(kBp3);
            all_shared = all_shared || (reading(rig, f) && reading(rig, a) && reading(rig, b));
            return f != 0 && a != 0 && b != 0 && terminal_state(rig.engine().discovery_state(f)) &&
                   terminal_state(rig.engine().discovery_state(a)) &&
                   terminal_state(rig.engine().discovery_state(b));
        },
        600u);
    REQUIRE(all_shared);
    const uint8_t f = rig.node_behind(kBp);
    const uint8_t a = rig.node_behind(kBp2);
    const uint8_t b = rig.node_behind(kBp3);
    rig.run_superframes(50u);
    CHECK(rejected(rig, f));
    CHECK(rejections(rig) == 1u);
    for (const uint8_t waiter : {a, b}) {
        CHECK(rig.engine().discovery_state(waiter) == DiscoveryState::Discovered);
        CHECK(same_bytes(Bk::node(rig.engine(), waiter).descriptor, honest.bytes));
        CHECK(rig.recorder().count_for(LifecycleKind::NodeDiscovered, waiter) == 1u);
    }
    CHECK(reads(rig, a) + reads(rig, b) == chunks_for(honest));
    CHECK((reads(rig, a) == 0u || reads(rig, b) == 0u));
    CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);
}

TEST_CASE(
    "#1362/FR-010: a filler whose slot empties mid-read frees its entry, and the waiter reads "
    "the descriptor itself from the start") {
    const Served d = served(poison_honest_blob());
    Rig rig;
    rig.install(kBp, stalling_slot_script(d));
    SECTION("with a waiter") {
        rig.install(kBp2, slot_script(0x01u, d));
        uint8_t filler = 0;
        uint8_t waiter = 0;
        run_to_shared_entry(rig, filler, waiter);
        REQUIRE(Bk::entry_for(rig.engine(), filler)->received > 0u); // the entry holds bytes
        // Busy as well as empty, so the read cannot finish before the slot map says so.
        rig.install(kBp, busy_slot_script(d, 0x00u));
        rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
        REQUIRE(reads(rig, waiter) == 0u);
        const uint32_t vacated = Bk::superframe(rig.engine());
        rig.run_until([&] { return terminal_state(rig.engine().discovery_state(waiter)); }, 100u);
        CHECK(Bk::superframe(rig.engine()) - vacated <= 4u);
        CHECK(rig.engine().discovery_state(waiter) == DiscoveryState::Discovered);
        CHECK(same_bytes(Bk::node(rig.engine(), waiter).descriptor, d.bytes));
        CHECK(reads(rig, waiter) == chunks_for(d)); // whole, not resumed at the departed one's byte
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 1u);
    }
    SECTION("with nobody waiting") {
        rig.run_until(
            [&] {
                const uint8_t n = rig.node_behind(kBp);
                return reading(rig, n) && Bk::entry_for(rig.engine(), n)->received > 0u;
            },
            200u);
        REQUIRE(Bk::cache_entries_in_use(rig.engine()) == 1u);
        rig.install(kBp, busy_slot_script(d, 0x00u));
        rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
    }
}

TEST_CASE("#1362: a waiter does not wait out the outage of its filler's backplane") {
    // #1352 holds demand for a module behind a backplane that is SUSPECT or OFFLINE, so a filler
    // there may be sent nothing, and protocol-l3 §4's budget would then not move. Its read counts
    // as abandoned while another module could make it.
    const Served d = served(poison_honest_blob());
    Rig rig;
    rig.install(kBp, stalling_slot_script(d));
    rig.install(kBp2, slot_script(0x01u, d));
    uint8_t filler = 0;
    uint8_t waiter = 0;
    run_to_shared_entry(rig, filler, waiter);
    REQUIRE(reads(rig, waiter) == 0u);

    rig.install(kBp, {L3Step::of(SilenceStep{})}); // the backplane goes silent
    const uint32_t silent = Bk::superframe(rig.engine());
    rig.run_until([&] { return terminal_state(rig.engine().discovery_state(waiter)); }, 400u);
    // trunk §7: SUSPECT after three failures, then the waiter's own read: 3 superframes measured.
    // Waiting for the filler to spend its budget into the silence instead takes 127.
    CHECK(Bk::superframe(rig.engine()) - silent <= 12u);
    CHECK(rig.engine().discovery_state(waiter) == DiscoveryState::Discovered);
    CHECK(same_bytes(Bk::node(rig.engine(), waiter).descriptor, d.bytes));
    CHECK(reads(rig, waiter) == chunks_for(d));

    // The filler shares what the waiter read once it can be reached again.
    rig.install(kBp, slot_script(0x01u, d));
    rig.run_until([&] { return terminal_state(rig.engine().discovery_state(filler)); }, 400u);
    CHECK(rig.engine().discovery_state(filler) == DiscoveryState::Discovered);
    CHECK(Bk::entry_for(rig.engine(), filler) == Bk::entry_for(rig.engine(), waiter));
}

TEST_CASE("#1362: a filler whose backplane flickers can end up waiting on a busy twin, and only as "
          "long as the twin's read budget lasts") {
    // The accepted cost of the case above (ruling 2026-12-28, docs/OPEN-QUESTIONS.md): the read
    // goes to whichever module identifies next, and the honest one cannot while it is out of reach.
    const Served d = served(poison_honest_blob());
    Rig rig;
    rig.install(kBp, stalling_slot_script(d));
    rig.install(kBp2, busy_slot_script(d, 0x01u)); // ERR_BUSY to every READ_DESC
    uint8_t honest = 0;
    uint8_t twin = 0;
    run_to_shared_entry(rig, honest, twin);

    const auto filled_by = [&](uint8_t waiting, uint8_t filler) {
        const auto* entry = Bk::entry_for(rig.engine(), waiting);
        return entry != nullptr && entry->filler_node == filler;
    };
    rig.install(kBp, {L3Step::of(SilenceStep{})});
    rig.run_until([&] { return filled_by(twin, twin); }, 60u);
    rig.install(kBp, slot_script(0x01u, d));
    rig.run_until([&] { return filled_by(honest, twin); }, 60u);
    CHECK(reading(rig, honest));

    // Two requests short of the twin's budget: spending all of it takes about 79,000 superframes.
    Bk::node(rig.engine(), twin).desc_requests = omgp::LIMIT_desc_read_attempt_budget - 2u;
    rig.run_until([&] { return terminal_state(rig.engine().discovery_state(honest)); }, 4000u);
    CHECK(rig.engine().discovery_state(twin) == DiscoveryState::DescriptorUnreadable);
    CHECK(rig.engine().discovery_state(honest) == DiscoveryState::Discovered);
    CHECK(same_bytes(Bk::node(rig.engine(), honest).descriptor, d.bytes));
}

TEST_CASE("#1362 rule 5: waiting on another module's read, its rejection and the waiter's own read "
          "allocate nothing after init") {
    const Served honest = served(poison_honest_blob());
    const std::vector<uint8_t> refused = crc_colliding_refused_blob(honest.bytes, honest.crc);
    const Served forged = served_as(refused, honest.crc);
    Rig rig;
    rig.install(kBp, stalling_slot_script(forged));
    rig.install(kBp2, slot_script(0x01u, honest));
    rig.set_drain_each_step(false);
    rig.detach_transcript();
    rig.recorder().events.reserve(256u);
    const int steps = static_cast<int>(200u * omgp::TRUNK_T_poll_us / byte_us());
    bool waited = false;
    HEAP_FREE_SCOPE({
        for (int i = 0; i < steps; ++i) {
            rig.step_bare();
            waited = waited || (reading(rig, kNode) && reading(rig, kNode + 1u));
        }
        rig.engine().drain_callbacks(64);
    });
    // The guard would pass vacuously if nothing had happened.
    CHECK(waited);
    CHECK(rejections(rig) == 1u);
    CHECK(rejected(rig, kNode));
    CHECK(rig.engine().discovery_state(kNode + 1u) == DiscoveryState::Discovered);
}

// =================================================================================================
// #1573: a module that speaks another major protocol version (protocol-l3 §4.2)
// =================================================================================================

namespace {

// slot_script(), with the version the IDENTIFY answer carries.
std::vector<L3Step> versioned_script(const Served& d, uint8_t major, uint8_t minor) {
    std::vector<L3Step> s = slot_script(0x01u, d);
    omgp::l3::IdentifyResp r{};
    r.major = major;
    r.minor = minor;
    r.module_type = omgp::MODULE_TYPE_CODES[0];
    r.desc_len = static_cast<uint16_t>(d.bytes.size());
    r.desc_crc = d.crc;
    s[2] = L3Step::of(IdentifyStep{r});
    return s;
}

constexpr uint8_t kNewer = omgp::PROTOCOL_MAJOR + 1u;
using omgp::core::kVersionRecheckUs;
// Intervals are run in simulated time, not in superframes: a superframe is not exactly T_poll long
// in this rig. kSlackUs is room for the ones around an instant.
constexpr uint64_t kSlackUs = 10u * omgp::TRUNK_T_poll_us;

bool mismatched(Rig& rig, uint8_t node = kNode) {
    return rig.engine().discovery_state(node) == DiscoveryState::VersionMismatch;
}

size_t mismatch_reports(Rig& rig, uint8_t node = kNode) {
    return rig.recorder().count_for(LifecycleKind::NodeVersionMismatch, node);
}

void run_to_first_identify(Rig& rig, uint8_t node = kNode) {
    rig.run_until([&] { return rig.transcript().count_for(omgp::OP_IDENTIFY, node) >= 1u; }, 100u);
    rig.run_superframes(10u);
}

} // namespace

TEST_CASE(
    "#1573: a module answering another major is not discovered, is sent nothing but IDENTIFY, "
    "and is reported once with its major") {
    // Every other value of the byte, not only a newer one: §4.2 says "mismatch".
    for (const unsigned major : {unsigned{kNewer}, 0u, 0x81u, 0xFFu}) {
        CAPTURE(major);
        const Served d = served(blob_of(honest_tail()));
        Rig rig;
        rig.install(kBp, versioned_script(d, static_cast<uint8_t>(major), 0));
        run_to_first_identify(rig);
        CHECK(mismatched(rig));

        CHECK(rig.engine().set_param(kNode, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
        CHECK(rig.engine().select_channel(kNode, 1) == CoreStatus::NotDiscovered);
        ParamRequestId id = 0;
        CHECK(rig.engine().get_param(kNode, 1, kModuleScope, id) == CoreStatus::NotDiscovered);

        // Past two re-checks for the first; the others only need the refusal itself.
        rig.run_for(major == kNewer ? 2u * kVersionRecheckUs + kSlackUs : kSlackUs);
        for (const TranscriptEntry& l : rig.transcript().lines) {
            if (l.node_id == kNode && l.opcode != omgp::OP_IDENTIFY) {
                FAIL("opcode " << unsigned{l.opcode} << " was sent to the module");
            }
        }
        CHECK(mismatched(rig));
        CHECK(mismatch_reports(rig) == 1u);
        CHECK(rig.recorder().first(LifecycleKind::NodeVersionMismatch, kNode).identified_major ==
              major);
        CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
    }
}

TEST_CASE("#1573: a minor other than the host's changes nothing") {
    for (const unsigned minor : {unsigned{omgp::PROTOCOL_MINOR} + 1u, 0xFFu}) {
        CAPTURE(minor);
        const Served d = served(blob_of(honest_tail()));
        Rig rig;
        rig.install(kBp, versioned_script(d, omgp::PROTOCOL_MAJOR, static_cast<uint8_t>(minor)));
        rig.run_until(
            [&] { return rig.engine().discovery_state(kNode) == DiscoveryState::Discovered; },
            400u);
        CHECK(mismatch_reports(rig) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    }
}

TEST_CASE("#1573: a mismatched module is asked IDENTIFY once per kVersionRecheckUs, answered or "
          "not") {
    const Served d = served(blob_of(honest_tail()));
    const bool silent = GENERATE(false, true);
    CAPTURE(silent);
    Rig rig;
    rig.install(kBp, versioned_script(d, kNewer, 0));
    run_to_first_identify(rig);
    REQUIRE(mismatched(rig));
    REQUIRE(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == 1u);
    if (silent) {
        // The backplane stays; only the module's IDENTIFY goes unanswered.
        std::vector<L3Step> s = versioned_script(d, kNewer, 0);
        s.erase(s.begin() + 2);
        rig.install(kBp, s);
    }
    const uint64_t due = Bk::node(rig.engine(), kNode).version_recheck_us;
    REQUIRE(due > rig.now_us());
    CHECK(due <= rig.now_us() + kVersionRecheckUs);
    rig.run_for(due - rig.now_us() - byte_us());
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == 1u);
    rig.run_for(kSlackUs);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == 2u);
    // The later ones are at most kSlackUs late between them.
    rig.run_for(2u * kVersionRecheckUs + kSlackUs);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, kNode) == 4u);
    CHECK(mismatched(rig));
    CHECK(mismatch_reports(rig) == 1u);
}

TEST_CASE("#1573: a matching module in the same slot is discovered normally, whether or not the "
          "slot was ever seen empty") {
    const Served newer = served(blob_of(honest_tail()));
    // Other bytes, so another desc_crc: the refused answer's must not count as this attach's first
    // (protocol-l3 §4, NodeDescriptorChanged).
    std::vector<Rec> tail = honest_tail();
    tail.push_back(channel(7));
    const Served good = served(blob_of(tail));
    REQUIRE(good.crc != newer.crc);
    const bool seen_empty = GENERATE(false, true);
    CAPTURE(seen_empty);
    Rig rig;
    rig.install(kBp, versioned_script(newer, kNewer, 0));
    run_to_first_identify(rig);
    REQUIRE(mismatched(rig));
    if (seen_empty) {
        rig.install(kBp, slot_script(0x00u, newer));
        rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    }
    rig.install(kBp, slot_script(0x01u, good));
    // Seen empty, the slot is a new attach and does not wait for the re-check.
    rig.run_for(seen_empty ? kVersionRecheckUs / 2u : kVersionRecheckUs + 10u * kSlackUs);
    CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::Discovered);
    CHECK(mismatch_reports(rig) == 1u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDescriptorChanged) == 0u);
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 1u);
    CHECK(same_bytes(Bk::node(rig.engine(), kNode).descriptor, good.bytes));
}

TEST_CASE("#1573: a module re-inserted with the same major is reported again, once") {
    const Served d = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, versioned_script(d, kNewer, 0));
    run_to_first_identify(rig);
    rig.install(kBp, slot_script(0x00u, d));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    rig.install(kBp, versioned_script(d, kNewer, 0));
    rig.run_for(2u * kVersionRecheckUs);
    CHECK(mismatched(rig));
    CHECK(mismatch_reports(rig) == 2u);
}

TEST_CASE("#1573: a report the full ring refused is made on a later answer") {
    const Served d = served(blob_of(honest_tail()));
    Rig rig;
    rig.set_drain_each_step(false);
    LifecycleEvent filler{};
    filler.kind = LifecycleKind::ModuleEvent;
    while (Bk::enqueue_lifecycle(rig.engine(), filler)) {
    }
    rig.install(kBp, versioned_script(d, kNewer, 0));
    run_to_first_identify(rig);
    CHECK(mismatched(rig));
    rig.set_drain_each_step(true);
    rig.run_superframes(10u);
    CHECK(mismatch_reports(rig) == 0u);
    // The re-check that delivers it, and one more.
    rig.run_for(2u * kVersionRecheckUs + kSlackUs);
    CHECK(mismatch_reports(rig) == 1u);
}

TEST_CASE("#1573: a mismatched module does not hold back an honest one, and the honest one's "
          "traffic does not hold back its re-check") {
    const Served d = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, versioned_script(d, kNewer, 0));
    rig.install(kBp2, slot_script(0x01u, d));
    rig.run_until(
        [&] {
            const uint8_t g = rig.node_behind(kBp2);
            return g != 0 && rig.engine().discovery_state(g) == DiscoveryState::Discovered;
        },
        600u);
    const uint8_t bad = rig.node_behind(kBp);
    const uint8_t good = rig.node_behind(kBp2);
    REQUIRE(mismatched(rig, bad));
    const size_t before = rig.transcript().count_for(omgp::OP_IDENTIFY, bad);
    // A parameter ring that is never empty, for two intervals.
    const uint64_t end = rig.now_us() + 2u * kVersionRecheckUs;
    while (rig.now_us() < end) {
        (void)rig.engine().set_param(good, 1, kModuleScope, 1);
        rig.step();
    }
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, bad) - before >= 1u);
    CHECK(rig.transcript().count_for(omgp::OP_IDENTIFY, bad) - before <= 2u);
    CHECK(rig.transcript().count_for(omgp::OP_SET_PARAM, good) > 500u);
    CHECK(rig.engine().discovery_state(good) == DiscoveryState::Discovered);
    CHECK(mismatch_reports(rig, bad) == 1u);
}

TEST_CASE("#1573: the re-check is demand work the FR-020 floor protects while it is due, and only "
          "then") {
    const Served d = served(blob_of(honest_tail()));
    Rig rig;
    rig.install(kBp, versioned_script(d, kNewer, 0));
    run_to_first_identify(rig);
    REQUIRE(mismatched(rig));
    CHECK_FALSE(Bk::non_event_demand_pending(rig.engine(), rig.now_us()));
    // Due AT its instant, not after it.
    const uint64_t due = Bk::node(rig.engine(), kNode).version_recheck_us;
    CHECK_FALSE(Bk::non_event_demand_pending(rig.engine(), due - 1u));
    CHECK(Bk::non_event_demand_pending(rig.engine(), due));
    CHECK(Bk::non_event_demand_pending(rig.engine(), rig.now_us() + omgp::core::kVersionRecheckUs));
}

// =================================================================================================
// #1575: a module whose descriptor names another major than its IDENTIFY answer (protocol-l3 §4.2)
// =================================================================================================

namespace {

// required_base() and honest_tail(), with this value in the PROTOCOL record.
std::vector<Rec> versioned_records(const std::vector<uint8_t>& protocol) {
    std::vector<Rec> all = required_base();
    REQUIRE(all.front().type == omgp::TLV_PROTOCOL);
    all.front().value = protocol;
    for (const Rec& r : honest_tail()) {
        all.push_back(r);
    }
    return all;
}

LifecycleEvent rejection_of(Rig& rig, const Served& d) {
    rig.install(kBp, slot_script(0x01u, d)); // IDENTIFY names the host's own version
    run_to_rejection(rig);
    return rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode);
}

} // namespace

TEST_CASE("#1575: a module whose descriptor names another major is rejected, reported once as "
          "OtherProtocolMajor, and sent nothing more") {
    // Every other value of the byte, not only a newer one, as for IDENTIFY's (#1573).
    for (const unsigned major : {unsigned{kNewer}, 0u, 0x81u, 0xFFu}) {
        CAPTURE(major);
        const Served d = served(serialise(versioned_records({static_cast<uint8_t>(major), 0})));
        // Premise: no other check refuses this blob.
        omgp::l3::DescriptorReport report{};
        REQUIRE(omgp::l3::validate_descriptor(d.bytes.data(), d.bytes.size(), report) ==
                omgp::l3::Status::Ok);
        REQUIRE(admit(d.bytes) == AdmissionStatus::Ok);

        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        rig.run_until([&] { return terminal_state(rig.engine().discovery_state(kNode)); }, 400u);
        CHECK(rejected(rig, kNode));
        CHECK(rig.engine().set_param(kNode, 1, kModuleScope, 1) == CoreStatus::NotDiscovered);
        CHECK(rig.engine().select_channel(kNode, 1) == CoreStatus::NotDiscovered);
        ParamRequestId id = 0;
        CHECK(rig.engine().get_param(kNode, 1, kModuleScope, id) == CoreStatus::NotDiscovered);

        const size_t sent = rig.transcript().count_node(kNode);
        // Past the interval at which a VersionMismatch module would be asked again.
        rig.run_for(major == kNewer ? kVersionRecheckUs + kSlackUs : kSlackUs);
        CHECK(rig.transcript().count_node(kNode) == sent);
        CHECK(rejected(rig, kNode));
        CHECK(rejections(rig) == 1u);
        CHECK(mismatch_reports(rig) == 0u);
        CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == 0u);
        CHECK(Bk::cache_entries_in_use(rig.engine()) == 0u);
        const LifecycleEvent ev =
            rig.recorder().first(LifecycleKind::NodeDescriptorRejected, kNode);
        CHECK(ev.rejected_status == AdmissionStatus::OtherProtocolMajor);
        CHECK(ev.rejected_l3_status == omgp::l3::Status::Ok); // no validator detail (#1331)
    }
}

TEST_CASE("#1575: another minor in the descriptor changes nothing") {
    for (const unsigned minor : {unsigned{omgp::PROTOCOL_MINOR} + 1u, 0xFFu}) {
        CAPTURE(minor);
        const Served d = served(
            serialise(versioned_records({omgp::PROTOCOL_MAJOR, static_cast<uint8_t>(minor)})));
        Rig rig;
        rig.install(kBp, slot_script(0x01u, d));
        rig.run_until([&] { return terminal_state(rig.engine().discovery_state(kNode)); }, 400u);
        CHECK(rig.engine().discovery_state(kNode) == DiscoveryState::Discovered);
        CHECK(rejections(rig) == 0u);
    }
}

TEST_CASE("#1575: the version is the reported cause even when the descriptor also breaks this "
          "version's rules") {
    // Another major may have changed those rules, so what they say about it is not the cause.
    std::vector<Rec> recs = versioned_records({kNewer, 0});
    SECTION("a required record is missing") {
        recs.erase(recs.begin() + 1);
    }
    SECTION("a reference dangles") {
        recs.push_back(param_enum(9, 0));
    }
    SECTION("the PROTOCOL record comes last") {
        std::rotate(recs.begin(), recs.begin() + 1, recs.end());
    }
    Rig rig;
    const LifecycleEvent ev = rejection_of(rig, served(serialise(recs)));
    CHECK(ev.rejected_status == AdmissionStatus::OtherProtocolMajor);
}

TEST_CASE("#1575: a PROTOCOL record that does not decode names no version: the validator's own "
          "verdict stands") {
    Rig rig;
    const LifecycleEvent ev =
        rejection_of(rig, served(serialise(versioned_records({kNewer})))); // one byte, not two
    CHECK(ev.rejected_status == AdmissionStatus::FailsValidation);
    CHECK(ev.rejected_record_type == omgp::TLV_PROTOCOL);
}

TEST_CASE("#1575: after a re-attach the slot is judged afresh: the same module is reported again, "
          "a matching one is discovered") {
    const Served bad = served(serialise(versioned_records({kNewer, 0})));
    const Served good = served(blob_of(honest_tail()));
    const bool same = GENERATE(true, false);
    CAPTURE(same);
    Rig rig;
    const LifecycleEvent ev = rejection_of(rig, bad);
    CHECK(ev.rejected_status == AdmissionStatus::OtherProtocolMajor);
    rig.install(kBp, slot_script(0x00u, bad));
    rig.run_until([&] { return rig.recorder().count(LifecycleKind::NodeRemoved) == 1u; }, 60u);
    rig.install(kBp, slot_script(0x01u, same ? bad : good));
    rig.run_until([&] { return terminal_state(rig.engine().discovery_state(kNode)); }, 400u);
    CHECK(rejected(rig, kNode) == same);
    CHECK(rejections(rig) == (same ? 2u : 1u));
    CHECK(rig.recorder().count(LifecycleKind::NodeDiscovered) == (same ? 0u : 1u));
}
