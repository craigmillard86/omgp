// Test-support: complete a fixture descriptor with protocol-l3 §4.1's required records (#1257).
//
// The engine admits only a descriptor l3::validate_descriptor accepts (#1257, maintainer ruling
// 2026-12-21), and §4.1 marks PROTOCOL, MODULE_TYPE, NAME, MANUFACTURER, MODEL_ID, CHANNEL,
// SWITCHING, PARAM, AUDIO and POWER_LV required. A fixture that cares about only some of those
// writes its own and calls add_missing_required() for the rest, so every descriptor a test serves
// is one a real module could serve. Header-only: tests/support's CMake and bootstrap source lists
// are unchanged.
#pragma once

#include "catch_amalgamated.hpp"
#include "l3/l3_descriptor.hpp"
#include "omgp_protocol.h"

#include <cstdint>
#include <cstring>

namespace omgp_test {

inline omgp::l3::Str fixture_str(const char* s) {
    return omgp::l3::Str{reinterpret_cast<const uint8_t*>(s), static_cast<uint8_t>(std::strlen(s))};
}

// Appends, through `writer`, each §4.1-required record type not already present in
// buf[0..writer.size()) — `buf` is the buffer `writer` was constructed over — with a minimal value
// the codecs accept. Records the fixture already wrote are left exactly as written. Ends by
// REQUIRE-ing that the blob now passes the streaming validator — or, when `leave_out` names a
// required record type, that it does not: such a fixture is deliberately one the engine must
// reject (#1257), and the helper leaves exactly that record out.
inline void add_missing_required(omgp::l3::DescriptorWriter& writer, const uint8_t* buf,
                                 uint8_t leave_out = 0) {
    using omgp::l3::Status;
    bool seen[256] = {}; // literal-ok: one flag per u8 record type
    omgp::l3::RecordCursor cursor(buf, writer.size());
    omgp::l3::RecordView view{};
    while (!cursor.at_end() && cursor.next(view) == Status::Ok) {
        seen[view.type] = true;
    }
    if (leave_out != 0) {
        seen[leave_out] = true; // treated as present, so it is never written
    }
    if (!seen[omgp::TLV_PROTOCOL]) {
        REQUIRE(writer.add_protocol(omgp::l3::ProtocolRec{1, 0}) == Status::Ok);
    }
    if (!seen[omgp::TLV_MODULE_TYPE]) {
        REQUIRE(writer.add_module_type(omgp::l3::ModuleTypeRec{omgp::MODULE_TYPE_CODES[0]}) ==
                Status::Ok);
    }
    if (!seen[omgp::TLV_NAME]) {
        REQUIRE(writer.add_name(fixture_str("fixture")) == Status::Ok);
    }
    if (!seen[omgp::TLV_MANUFACTURER]) {
        REQUIRE(writer.add_manufacturer(fixture_str("OMGP")) == Status::Ok);
    }
    if (!seen[omgp::TLV_MODEL_ID]) {
        REQUIRE(writer.add_model_id(omgp::l3::ModelIdRec{0x0001, 1, 1}) == Status::Ok);
    }
    if (!seen[omgp::TLV_CHANNEL]) {
        REQUIRE(writer.add_channel(omgp::l3::ChannelRec{0, fixture_str("ch")}) == Status::Ok);
    }
    if (!seen[omgp::TLV_SWITCHING]) {
        REQUIRE(writer.add_switching(omgp::l3::SwitchingRec{0, 0}) == Status::Ok);
    }
    if (!seen[omgp::TLV_PARAM]) {
        // Module-scoped (§4.1 PARAM.scope 0xFF) so it resolves whatever CHANNELs exist (#160).
        REQUIRE(writer.add_param(omgp::l3::ParamRec{0, 0xFF, omgp::KIND_CONTINUOUS, 0,
                                                    fixture_str("p")}) == Status::Ok);
    }
    if (!seen[omgp::TLV_AUDIO]) {
        REQUIRE(writer.add_audio(omgp::l3::AudioRec{0x01, 0, 1000, 1000}) == Status::Ok);
    }
    if (!seen[omgp::TLV_POWER_LV]) {
        REQUIRE(writer.add_power_lv(omgp::l3::PowerLvRec{10, 10, 10, 10}) == Status::Ok);
    }
    omgp::l3::DescriptorReport report{};
    if (leave_out == 0) {
        REQUIRE(writer.finish(report) == Status::Ok);
    } else {
        REQUIRE(writer.finish(report) == Status::MissingRequired);
    }
}

} // namespace omgp_test
