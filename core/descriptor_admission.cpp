// Host-core descriptor admission — protocol-l3 §4 "Host admission rules", referential integrity
// (#110 F7(4), ruling 2026-09-06; #160). See descriptor_admission.hpp for the contract.
#include "descriptor_admission.hpp"

#include "l3/l3_descriptor.hpp"
#include "omgp_protocol.h"

#include <climits>

namespace omgp {
namespace core {

namespace {

// protocol-l3 §4.1 PARAM.scope: 0xFF = module-scoped, any other value names a CHANNEL.index.
// protocol/omgp-protocol.yaml defines no symbol for this field value, so it is named here.
constexpr uint8_t kScopeModule = 0xFF; // literal-ok: §4.1 PARAM.scope sentinel; no YAML symbol

// Bits in one u8-keyed bitmap: one per possible key value. CHANNEL.index and PARAM.param_id are
// both u8 (§4.1), so this is every key a record can carry.
constexpr size_t kU8Keys = static_cast<size_t>(UINT8_MAX) + 1u;

// The working set, sized from the generated caps (CLAUDE.md rules 1 and 4). Each is a u8 key, so
// the caps cannot be smaller than the key space without a codec that refuses the larger ids; the
// asserts below make that an error at compile time rather than a silent bitmap overrun. With the
// assert holding, indexing by a uint8_t key stays inside the array for EVERY input — proved by
// construction (the index's type and the array's size), not by any check on the blob.
static_assert(LIMIT_max_channels >= kU8Keys,
              "protocol-l3 §4.1: CHANNEL.index is a u8; the bitmap must cover all of it");
static_assert(LIMIT_max_params >= kU8Keys,
              "protocol-l3 §4.1: PARAM.param_id is a u8; the bitmap must cover all of it");

class KeySet {
  public:
    void set(uint8_t key) {
        bits_[key / kWordBits] |= static_cast<uint32_t>(1u << (key % kWordBits));
    }
    bool has(uint8_t key) const {
        return (bits_[key / kWordBits] >> (key % kWordBits)) & 1u;
    }

  private:
    static constexpr size_t kWordBits = sizeof(uint32_t) * CHAR_BIT; // bits in one bits_ word
    // Sized from the u8 key space, which the static_asserts above tie to the generated caps.
    uint32_t bits_[kU8Keys / kWordBits] = {};
};

// Is `kind` a PARAM.kind code THIS build knows? protocol-l3 §4.2 "Unallocated enum codes" (#1341)
// withholds every kind-specific decision from a code that is not, so the #1259 check below has to
// know the difference. The table is the generated one (CLAUDE.md rule 1), so a newly allocated
// kind moves out of this set by codegen alone.
inline bool known_kind(uint8_t kind) {
    for (uint8_t code : PARAM_KIND_CODES) {
        if (code == kind) {
            return true;
        }
    }
    return false;
}

} // namespace

AdmissionStatus admit_descriptor(const uint8_t* blob, size_t len) {
    // protocol-l3 §4: a SECOND pass, so a reference may precede what it names. Walk one collects
    // every declaration; walk two checks every reference against the complete sets.
    KeySet channels;        // declared CHANNEL.index values
    KeySet params;          // declared PARAM.param_id values
    KeySet enum_params;     // the subset of `params` whose PARAM.kind is ENUM (#1259)
    KeySet raw_kind_params; // the subset whose kind is a code this build does not know (§4.2)
    l3::RecordView view{};

    // Walk one: declarations. A record that overruns the blob ends the walk (RecordCursor returns
    // Truncated and sets at_end()); unknown types are skipped by length (§4.2, CLAUDE.md rule 7).
    l3::RecordCursor declare(blob, len);
    while (!declare.at_end() && declare.next(view) == l3::Status::Ok) {
        if (view.type == TLV_CHANNEL) {
            l3::ChannelRec ch{};
            if (l3::decode_channel(view, ch) == l3::Status::Ok) {
                channels.set(ch.index);
            }
        } else if (view.type == TLV_PARAM) {
            l3::ParamRec p{};
            if (l3::decode_param(view, p) == l3::Status::Ok) {
                params.set(p.param_id);
                if (p.kind == KIND_ENUM) {
                    enum_params.set(p.param_id);
                } else if (!known_kind(p.kind)) {
                    raw_kind_params.set(p.param_id);
                }
            }
        }
    }

    // Walk two: references, in blob order, so the verdict names the first offender.
    l3::RecordCursor check(blob, len);
    while (!check.at_end() && check.next(view) == l3::Status::Ok) {
        if (view.type == TLV_PARAM) {
            l3::ParamRec p{};
            if (l3::decode_param(view, p) == l3::Status::Ok && p.scope != kScopeModule &&
                !channels.has(p.scope)) {
                return AdmissionStatus::DanglingParamScope;
            }
        } else if (view.type == TLV_PARAM_ENUM) {
            l3::ParamEnumRec e{};
            if (l3::decode_param_enum(view, e) != l3::Status::Ok) {
                continue;
            }
            if (!params.has(e.param_id)) {
                return AdmissionStatus::DanglingParamEnum;
            }
            // protocol-l3 §4.1 record 0x21 is "for enum params"; #1259 (maintainer ruling
            // 2026-12-21) rejects a label on a declared PARAM of any other KNOWN kind. param_id is
            // unique in a validate_descriptor-accepted blob, so the declared kind is unambiguous
            // there. §4.2 "Unallocated enum codes" (#1341) exempts a kind this build does not
            // know: deciding `not ENUM` from an unallocated code is the kind-specific behaviour
            // §4.2 withholds, and would refuse a whole descriptor from a newer build. The label
            // then carries no meaning here, as an unknown TLV type does (CLAUDE.md rule 7).
            // Which reading of #1259 ∩ §4.2 stands is PENDING: docs/OPEN-QUESTIONS.md 2026-12-27.
            if (!enum_params.has(e.param_id) && !raw_kind_params.has(e.param_id)) {
                return AdmissionStatus::ParamEnumNotEnum;
            }
        }
    }
    return AdmissionStatus::Ok;
}

} // namespace core
} // namespace omgp
