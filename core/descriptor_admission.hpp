// Host-core descriptor admission: the referential-integrity pass (protocol-l3 §4 "Host admission
// rules", amended 2026-09-06 under #110 F7(4); issue #160).
//
// protocol-l3 §4: "Before admitting a descriptor the host runs a second pass over it and rejects
// one in which a PARAM_ENUM names a param_id no PARAM declares, or a PARAM is scoped to a channel
// no CHANNEL.index declares. This pass is deliberately outside the streaming validator, which is
// single-pass with O(1) memory and cannot see a cross-record reference."
//
// So this is NOT part of l3::validate_descriptor and does not extend it: it consumes l3/'s
// RecordCursor and typed decoders and adds the cross-record check on top. The streaming
// validator and its Python twin (tools/refimpl/) are untouched by it.
#pragma once

#include <cstddef>
#include <cstdint>

namespace omgp {
namespace core {

// The pass's verdict. Its own enum type, NOT an extension of l3::Status: the two are distinct
// types, so no value of one can be confused with a value of the other (by construction — the
// language, not a convention). Values are appended only, so none ever moves.
enum class AdmissionStatus : uint8_t {
    Ok,
    // protocol-l3 §4.1 record 0x21: a PARAM_ENUM whose param_id no PARAM (0x20) record declares.
    DanglingParamEnum,
    // protocol-l3 §4.1 record 0x20: a PARAM whose scope is neither 0xFF (module-scoped) nor the
    // index of a declared CHANNEL (0x10) record.
    DanglingParamScope,
    // protocol-l3 §4.1 record 0x21, "for enum params": a PARAM_ENUM whose param_id names a declared
    // PARAM whose kind is a code this build KNOWS and that code is not ENUM (#1259, maintainer
    // ruling 2026-12-21: reject). A kind this build does not know is exempt — §4.2 "Unallocated
    // enum codes" (#1341) gives it no kind-specific behaviour, so the label is ignored instead
    // (docs/OPEN-QUESTIONS.md 2026-12-27: which reading stands is PENDING).
    ParamEnumNotEnum,
    // The blob fails l3::validate_descriptor (#1257, maintainer ruling 2026-12-21: the engine
    // validates before admitting). Set by the ENGINE, never by admit_descriptor(), whose scope
    // stays referential integrity only.
    FailsValidation,
    // The blob's PROTOCOL record (protocol-l3 §4.1 record 0x01) names another major version than
    // this host's (#1575, maintainer ruling 2026-12-29: reject). The module's IDENTIFY answer
    // named this host's, or no descriptor would have been read (#1573), so it contradicts itself.
    // Set by the ENGINE, never by admit_descriptor(), as FailsValidation is.
    OtherProtocolMajor,
};

// Runs the referential-integrity pass over `blob[0..len)`. Returns the verdict for the FIRST
// offending record in blob order (a PARAM_ENUM or a PARAM), or Ok when every reference resolves.
// A PARAM_ENUM must name a declared PARAM whose kind is ENUM (#1259): DanglingParamEnum when no
// PARAM declares it, ParamEnumNotEnum when one does with another kind this build knows. A declared
// kind this build does NOT know is admitted with the label ignored (§4.2, #1341). Never
// FailsValidation:
// that verdict is the engine's, from l3::validate_descriptor (#1257).
//
// Order-independent: a reference may precede the record it names (the pass collects every
// declaration before it checks any reference). Unknown TLV types are skipped by length
// (protocol-l3 §4.2, CLAUDE.md rule 7) and change nothing.
//
// Scope: referential integrity ONLY. Shape, ranges, uniqueness and required records are the
// streaming validator's (l3::validate_descriptor; #110 F7(1)-(3), #154) and are not re-checked
// here. A known record that does not decode (which a blob validate_descriptor accepts never
// holds) neither declares nor references anything; a record overrunning the blob ends the walk.
// TOTAL over arbitrary bytes: never reads outside blob[0..len), allocates nothing, and runs in
// time linear in `len`. `blob` may be null only when `len` is 0.
AdmissionStatus admit_descriptor(const uint8_t* blob, size_t len);

} // namespace core
} // namespace omgp
