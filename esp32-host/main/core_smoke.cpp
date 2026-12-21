// OMGP ESP32-S3 host firmware — host-core LINK-TIME smoke program (spec 003 T045, #716).
//
// Why a whole program rather than one #include. `omgp_core` is a static library, and a
// static-library member that no referenced symbol pulls in is silently omitted from the link.
// Before this file, `omgp_core` was only in main's REQUIRES (T003, #674): core/core_engine.cpp
// was COMPILED by the pinned Xtensa toolchain, but nothing in app_main() named a core/ symbol,
// so libomgp_core.a's one member never reached the image — the same state
// tools/refimpl/test_esp32_link_smoke.py's docstring measured for omgp_link's own T003 stub.
// Every link-only failure on Xtensa inside core/ (an unresolved symbol, an -fno-exceptions /
// -fno-rtti ABI mismatch — CoreEngine is core/'s first polymorphic class, its key function
// on_notice() defined in core_engine.cpp) was therefore invisible to CLAUDE.md rule 10.
//
// What it references (tasks.md T045): `CoreEngine`, and through it `link::Master` and
// `link::HealthTracker`. Those two are CoreEngine's OWN members (research.md R-02/R-03), so they
// are reached here the way the firmware will reach them — by constructing the engine and driving
// run_superframe(), which drives Master::begin/poll and HealthTracker's probe/tick/on_result —
// and not by constructing free-standing copies, which would link link/'s members without showing
// that core/ can call them. The engine is also handed to on_notice() through a
// `link::HealthListener&`, the seat HealthTracker calls it from (R-03), so the virtual dispatch
// the -fno-rtti vtable carries is the one exercised.
//
// It is not a test: nothing on the target runs it under CI. What it establishes is link-time
// only — that core_engine.cpp's code resolves and fits — by construction of the archive rules,
// demonstrated by the map/link output the PR cites.
//
// Embedded path (CLAUDE.md rule 5): no heap, no exceptions, no RTTI. The engine lives at
// namespace scope rather than on app_main's stack (its fixed tables are far larger than the
// 3584-byte main task stack) — .bss, still no dynamic allocation. Time is the injected Clock and
// nothing else (CLAUDE.md rule 3): no wall clock, no sleep, no esp_timer. No UART is opened and
// no device is touched: the wire below is an in-memory stub that never answers, so every request
// times out — the real RS-485 transport is the firmware feature's, not this one's.
//
// trunk §3 (one transaction at a time), §6 (superframe, node health), §7 (timeouts, retry).
// protocol-l3 §3 (the vocabulary CoreEngine encodes). docs/omgp-spec-v0.7.md §29/§30/§39.
// Contracts: specs/003-host-core-engine/contracts/core-cpp.md §Engine.
#include "core/core_engine.hpp"
#include "core/core_types.hpp"
#include "core/descriptor_admission.hpp"
#include "link/byte_wire.hpp"
#include "link/clock.hpp"
#include "link/health.hpp"
#include "link/link_types.hpp"
#include "link/master.hpp"
#include "omgp_protocol.h"

#include <cstddef>
#include <cstdint>

namespace {

// The one backplane address this smoke enrols (trunk §5).
constexpr uint8_t kBackplane = omgp::ADDR_backplane_min;
// Bound on the superframe loop below — what makes it terminate by construction rather than on
// the engine's behaviour. Enough calls for a probe to be issued and reach its T_resp timeout
// (trunk §7) at one call per TRUNK_T_poll_us.
constexpr uint8_t kSuperframes = 16; // literal-ok: a loop bound, not a protocol value

// The injected monotonic clock (CLAUDE.md rule 3) — a counter this file advances explicitly.
class SmokeClock final : public omgp::Clock {
  public:
    uint64_t now_us() override {
        return now_;
    }
    void advance(uint32_t us) {
        now_ += us;
    }

  private:
    uint64_t now_ = 0;
};

// An in-memory ByteWire (link/byte_wire.hpp) that transmits into nothing and never receives —
// the silent bus. Transmitted bytes are counted so the call cannot be elided.
class SmokeWire final : public omgp::link::ByteWire {
  public:
    uint64_t transmit(const uint8_t* bytes, size_t n, uint64_t now_us) override {
        (void)bytes;
        sent_ = static_cast<uint16_t>(sent_ + n);
        return now_us + static_cast<uint64_t>(n) * omgp::link::byte_time_us(rate_);
    }

    bool receive(uint8_t& byte, uint64_t& start_us) override {
        (void)byte;
        (void)start_us;
        return false;
    }

    uint32_t bit_rate() const override {
        return rate_;
    }

    void set_bit_rate(uint32_t bps) override {
        rate_ = bps;
    }

    uint16_t sent() const {
        return sent_;
    }

  private:
    uint32_t rate_ = omgp::TRUNK_bit_rate;
    uint16_t sent_ = 0;
};

// CoreCallbacks targets (R-04): plain functions plus one opaque context. They only tally.
uint16_t g_tally = 0;

void on_lifecycle(void* ctx, omgp::core::LifecycleEvent ev) {
    (void)ctx;
    g_tally = static_cast<uint16_t>(g_tally + static_cast<uint8_t>(ev.kind) + ev.node_id);
}

void on_param_result(void* ctx, omgp::core::ParamRequestId id, omgp::core::ParamResult result) {
    (void)ctx;
    g_tally = static_cast<uint16_t>(g_tally + id + result.value);
}

omgp::core::CoreCallbacks make_callbacks() {
    omgp::core::CoreCallbacks cb;
    cb.on_lifecycle = &on_lifecycle;
    cb.on_param_result = &on_param_result;
    return cb;
}

// Static storage, constructed in declaration order within this one translation unit, so the
// wire and clock exist before the engine that holds references to them.
SmokeClock g_clock;
SmokeWire g_wire;
omgp::core::CoreEngine g_engine(g_wire, g_clock, omgp::ADDR_host, make_callbacks());

} // namespace

// Links core_engine.cpp and descriptor_admission.cpp — every translation unit of the omgp_core
// component (tools/refimpl/test_esp32_core_smoke.py pins the list) — into the firmware
// image and drives its public entry points, so the Xtensa link must resolve them (CLAUDE.md rule
// 10). Called once from app_main() (main.c): WITHOUT that call this object file is itself dropped
// from libmain.a and none of the below is linked at all. Returns an accumulator over the
// engine's observable outputs so no call can be elided.
extern "C" uint16_t omgp_core_smoke(void) {
    // R-03: link::HealthTracker's listener seat. This is the only use of link::HealthListener&
    // here, so it is what forces the virtual dispatch the -fno-rtti vtable carries — which is the
    // whole of what this call contributes to the link, and is true by construction.
    //
    // What it does NOT do, stated exactly (CLAUDE.md rule 11), because an earlier draft of this
    // comment claimed it: it does not make the backplane a status-poll target for the loop below.
    // It sets this engine's own BackplaneRecord::enrolled — read back by backplane_enrolled() at
    // the end — which is only ONE of the two conditions FR-002's poll phase tests
    // (core_engine.cpp, issue_next() Phase::Poll). The other is health_.poll_due(), and the
    // tracker's own record for this address leaves UNENROLLED only on a VALID response
    // (link/health.cpp, on_result()'s UNENROLLED case; trunk §6: "UNENROLLED never counts
    // failures"). SmokeWire never answers, so poll_due() stays false and no status poll is ever
    // issued, for any loop bound. Proved by reading those two functions; measured independently
    // on PR #1229 (identical trunk bytes with and without this call), which is why the claim is
    // corrected here rather than discharged by raising kSuperframes.
    omgp::link::HealthListener& listener = g_engine;
    listener.on_notice(omgp::link::Notice::ENROLLED, kBackplane);

    // trunk §6: one call per TRUNK_T_poll_us of injected time. Over a wire that never answers,
    // this drives link::Master's begin/poll timeout path and link::HealthTracker's probe/tick.
    for (uint8_t i = 0; i < kSuperframes; ++i) {
        g_engine.run_superframe(g_clock.now_us());
        g_clock.advance(omgp::TRUNK_T_poll_us);
    }

    // The application-facing API (spec FR-011/FR-023): no module has reached Discovered, so each
    // is refused — the refusal path is still core_engine.cpp code the link must resolve.
    const uint8_t module = omgp::ADDR_module_min;
    omgp::core::ParamRequestId id = 0;
    uint16_t acc = static_cast<uint16_t>(g_engine.set_param(module, 0, 0, 0));
    acc = static_cast<uint16_t>(acc + static_cast<uint8_t>(g_engine.get_param(module, 0, 0, id)));
    acc = static_cast<uint16_t>(acc + static_cast<uint8_t>(g_engine.select_channel(module, 0)));

    // protocol-l3 §4 "Referential integrity" (#160): descriptor_admission.cpp's one entry point,
    // named here so that translation unit has its own reference from the image (the engine only
    // reaches it after a complete READ_DESC, which this silent wire never delivers). An empty
    // blob is admitted (no references to dangle) — the call's result is folded in below.
    static const uint8_t kEmptyDescriptor[1] = {0};
    acc = static_cast<uint16_t>(
        acc + static_cast<uint8_t>(omgp::core::admit_descriptor(kEmptyDescriptor, 0)));

    // §8a: the only place callbacks run (spec FR-021).
    g_engine.drain_callbacks();

    acc = static_cast<uint16_t>(acc + static_cast<uint8_t>(g_engine.discovery_state(module)) +
                                g_engine.node_in_use(module) +
                                g_engine.backplane_enrolled(kBackplane) +
                                g_engine.dropped_deliveries() +
                                g_engine.discarded_responses(kBackplane) +
                                g_engine.discarded_responses_unattributed());
    return static_cast<uint16_t>(acc + g_tally + g_wire.sent());
}
