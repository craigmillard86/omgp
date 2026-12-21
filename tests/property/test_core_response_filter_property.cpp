// Property test for the trunk §5 / protocol-l3 §2 receiver rule (#158): EXHAUSTIVE over every
// (src, node_id) pair, against generated slot tables, rather than a libFuzzer entry point. Why: the
// rule's input is two bytes plus a table, so all 65 536 pairs can be enumerated outright, which
// beats sampling them by mutation; what varies beyond that is the table, which is better GENERATED
// (seeded, deterministic, CLAUDE.md rule 3) than mutated from bytes. The same run also feeds
// screen_response() arbitrary payload bytes under ASan/UBSan, which is the "never crash or
// over-read" half of the acceptance row.
#include "core/core_engine.hpp"

#include "catch_amalgamated.hpp"
#include "fake_clock.hpp"
#include "l3/l3_header.hpp"
#include "link/link_types.hpp"
#include "mock_l3_node.hpp"
#include "omgp_protocol.h"

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

namespace omgp::core {
struct CoreEngineTestSeam {
    static NodeRecord& node(CoreEngine& engine, uint8_t node_id) {
        return engine.nodes_[CoreEngine::node_index(node_id)];
    }
    static bool acceptable(const CoreEngine& engine, uint8_t src, uint8_t node_id) {
        return engine.response_node_id_acceptable(src, node_id);
    }
    static bool screen(CoreEngine& engine, const omgp::link::FrameFields& f) {
        return engine.screen_response(f);
    }
};
} // namespace omgp::core

using Bk = omgp::core::CoreEngineTestSeam;
using omgp::core::CoreCallbacks;
using omgp::core::CoreEngine;

namespace {

// The rule as #158 and trunk §5 state it, written independently of core/: accepted iff node_id is
// the answering src itself, or a module id the host assigned to a slot of that src.
bool oracle(const std::vector<int>& owner, uint8_t src, uint8_t node_id) {
    if (node_id == src) {
        return true;
    }
    if (node_id < omgp::ADDR_module_min || node_id > omgp::ADDR_module_max) {
        return false;
    }
    return owner[node_id] == static_cast<int>(src);
}

} // namespace

TEST_CASE("#158 property: response_node_id_acceptable() agrees with the rule on every (src, "
          "node_id) pair, over generated slot tables") {
    omgp_test::FakeClock clock;
    omgp_test::MockL3Node wire(clock);
    CoreCallbacks cb{};
    CoreEngine engine(wire, clock, omgp::ADDR_host, cb);

    for (uint32_t seed = 1; seed <= 48; ++seed) {
        std::mt19937 rng(seed);
        // owner[id] = the backplane a module id is assigned to, or -1 for none.
        std::vector<int> owner(256, -1);
        for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
            omgp::core::NodeRecord& rec = Bk::node(engine, static_cast<uint8_t>(id));
            const bool used = (rng() % 3u) == 0u;
            rec.in_use = used;
            // 0 is NodeRecord's "no backplane" sentinel; drawn on purpose, so a record claiming
            // the host's address is covered too.
            rec.backplane_addr = static_cast<uint8_t>(rng() % (omgp::ADDR_backplane_max + 1u));
            if (used) {
                owner[id] = rec.backplane_addr;
            }
        }
        for (unsigned src = 0; src <= 0xFFu; ++src) {
            for (unsigned id = 0; id <= 0xFFu; ++id) {
                const bool want =
                    oracle(owner, static_cast<uint8_t>(src), static_cast<uint8_t>(id));
                const bool got =
                    Bk::acceptable(engine, static_cast<uint8_t>(src), static_cast<uint8_t>(id));
                if (want != got) {
                    FAIL("seed " << seed << " src " << src << " node_id " << id << ": rule says "
                                 << want << ", engine says " << got);
                }
            }
        }
    }
    SUCCEED("every (src, node_id) pair agreed over 48 tables");
}

TEST_CASE("#158 property: screen_response() never crashes or over-reads on arbitrary bytes, and "
          "its VERDICT on them is the rule's") {
    omgp_test::FakeClock clock;
    omgp_test::MockL3Node wire(clock);
    CoreCallbacks cb{};
    CoreEngine engine(wire, clock, omgp::ADDR_host, cb);
    // No slot is assigned on a freshly constructed engine, so the oracle's table is all -1 and
    // "accepted" reduces to node_id == src. Asserted rather than assumed, because the oracle
    // below is only independent of the engine if this holds.
    for (unsigned id = omgp::ADDR_module_min; id <= omgp::ADDR_module_max; ++id) {
        REQUIRE_FALSE(Bk::node(engine, static_cast<uint8_t>(id)).in_use);
    }
    const std::vector<int> unassigned(256, -1);
    std::mt19937 rng(158);
    for (uint32_t i = 0; i < 20000; ++i) {
        // An exactly-sized heap buffer per case, so ASan reports a read one byte past it.
        const size_t len = rng() % (omgp::LIMIT_max_l3_message + 1u);
        std::vector<uint8_t> bytes(len);
        for (uint8_t& b : bytes) {
            b = static_cast<uint8_t>(rng());
        }
        omgp::link::FrameFields f{};
        f.dst = omgp::ADDR_host;
        f.src = static_cast<uint8_t>(rng());
        f.response = true;
        f.len = static_cast<uint8_t>(len);
        f.payload = bytes.empty() ? nullptr : bytes.data();
        // The rule restated over RAW bytes: a buffer too short to hold a header carries no
        // node_id to judge and is let through; ANYTHING ELSE is judged on its node_id byte,
        // whatever every other header byte says. Written this way on purpose, so that no header
        // byte that is not the node_id — an out-of-range payload_len, the flags byte's direction
        // bit (which the answering station picks freely inside an opaque payload, trunk §4), a
        // reserved flag bit, an unknown opcode — can exempt a forged id. Each of those bytes is
        // arbitrary across the cases below, so the oracle asserts no exemption anywhere.
        bool want = true;
        if (len >= omgp::l3::HEADER_LEN) {
            want = oracle(unassigned, f.src, bytes[1]);
        }
        const bool got = Bk::screen(engine, f);
        if (want != got) {
            FAIL("case " << i << " len " << len << " src " << static_cast<unsigned>(f.src)
                         << ": rule says " << want << ", engine says " << got);
        }
    }
    SUCCEED("20000 arbitrary responses screened, every verdict the rule's");
}
