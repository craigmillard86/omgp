// Host-core descriptor admission — protocol-l3 §4 "Host admission rules" (#110 F7(4), #160).
// RED-phase stub: admits everything. Replaced by the implementation in the following commit.
#include "descriptor_admission.hpp"

namespace omgp {
namespace core {

AdmissionStatus admit_descriptor(const uint8_t* blob, size_t len) {
    (void)blob;
    (void)len;
    return AdmissionStatus::Ok;
}

} // namespace core
} // namespace omgp
