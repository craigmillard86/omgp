// trunk §6 "Status-poll capacity and staleness" (two-regime rule ruled 2026-12-20, #1127): the
// TEST suite's own oracle for P, the number of status polls a superframe carries at a given rate.
// Header-only test support, never linked into core/.
//
// WHY A SEPARATE ORACLE AND NOT A READ OF core/'s NUMBER. A case that asked the engine for P and
// then asserted "at most P polls" would pass on any P the engine chose. This restates trunk §6's
// OWN derivation — "one status poll answered at the maximum legal turnaround (request frame +
// T_turn 100 µs + response frame + T_gap) takes 480 µs, and one unanswered enrolment probe
// (request frame + T_resp + T_gap) takes 380 µs" — from the frame layout (trunk §4: FLAG, dst src
// ctrl len, payload, crc, FLAG) and the timing symbols (trunk §9), and every consumer ANCHORS it
// to the document's figures with literals the document states (480, 380, P = 3 at the reference
// rate; "a single status poll already exceeds T_poll" at the fallback rate). If core/'s
// derivation and this one drift apart, the rotation cases fail; if this one drifts from the
// document, its anchor case fails.
#pragma once

#include "catch_amalgamated.hpp"
#include "l3/l3_header.hpp"
#include "l3/l3_payload.hpp"
#include "l3/l3_types.hpp"
#include "link/link_types.hpp"
#include "omgp_protocol.h"

#include <cstddef>
#include <cstdint>

namespace omgp_test {

struct Trunk6Capacity {
    uint64_t poll_us;  // one GET_STATUS round trip at T_turn_max, unstuffed frames, plus T_gap
    uint64_t probe_us; // one unanswered PING: the request frame, T_resp, T_gap
    size_t p;          // trunk §6's P, never below one (see trunk6_capacity())
};

// trunk §4: one unstuffed frame carrying an L3 message with `l3_payload` payload bytes — the two
// FLAG bytes, the 4-byte L2 header, the 5-byte L3 header, the payload and the CRC. Unstuffed
// because trunk §6's figures are "measured against the reference frame encoder" on those very
// frames, whose bytes need no escaping.
inline size_t unstuffed_frame_bytes(size_t l3_payload) {
    return 2u + omgp::link::kHeaderLen + omgp::l3::HEADER_LEN + l3_payload + omgp::link::kCrcLen;
}

inline Trunk6Capacity trunk6_capacity(uint32_t bit_rate) {
    uint8_t resp_min = 0;
    uint8_t resp_max = 0;
    bool opaque = false;
    REQUIRE(omgp::l3::payload_bounds(omgp::OP_GET_STATUS, omgp::l3::Dir::Response, resp_min,
                                     resp_max, opaque) == omgp::l3::Status::Ok);
    uint8_t req_min = 0;
    uint8_t req_max = 0;
    REQUIRE(omgp::l3::payload_bounds(omgp::OP_PING, omgp::l3::Dir::Request, req_min, req_max,
                                     opaque) == omgp::l3::Status::Ok);
    const uint64_t byte_us = omgp::link::byte_time_us(bit_rate);
    Trunk6Capacity c{};
    c.poll_us = static_cast<uint64_t>(unstuffed_frame_bytes(0) + unstuffed_frame_bytes(resp_max)) *
                    byte_us +
                omgp::TRUNK_T_turn_max_us + omgp::TRUNK_T_gap_us;
    c.probe_us = static_cast<uint64_t>(unstuffed_frame_bytes(req_max)) * byte_us +
                 omgp::TRUNK_T_resp_us + omgp::TRUNK_T_gap_us;
    // "the largest count for which P status polls and the probe fit in T_poll at the rate in use"
    size_t p = 0;
    while (c.probe_us + static_cast<uint64_t>(p + 1u) * c.poll_us <= omgp::TRUNK_T_poll_us) {
        ++p;
    }
    // At the fallback rate the count is zero ("a single status poll already exceeds T_poll and
    // §7 governs"); a superframe still carries ONE, or no backplane would ever be polled at that
    // rate. The issue's acceptance criterion: "at most one status poll per superframe".
    c.p = p == 0u ? 1u : p;
    return c;
}

// ⌈n / p⌉: trunk §6's staleness window, in superframes.
inline size_t ceil_div(size_t n, size_t p) {
    return (n + p - 1u) / p;
}

} // namespace omgp_test
