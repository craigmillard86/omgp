# core/ — OMGP host-core control engine (`omgp_core`)

The host-core of `specs/003-host-core-engine/spec.md`: `CoreEngine`, which runs the trunk §6
superframe scheduler, discovers backplanes and modules (`BP_SLOT_MAP`, `IDENTIFY`, chunked
`READ_DESC` with a descriptor cache), carries the application's channel, parameter and event
traffic, and reports backplane and module lifecycle changes back through callbacks. It speaks
protocol-l3 §3 messages and never sees an L2 frame byte — framing, retries and the trunk §7
timeout rules stay inside `link::Master` and `link::HealthTracker`, which the engine owns and
does not reach past. The same code runs under the unit tests, under F4's virtual rig and on
the ESP32-S3.

API: `specs/003-host-core-engine/contracts/core-cpp.md` (types, `CoreEngine` and
`CoreCallbacks`, node-ID assignment), with `data-model.md` for the tables and
`contracts/bp-slot-map.md` for the one wire format this feature defined. Those files are the
contract; this README points at them and deliberately does not restate their member listings —
a second copy drifts, which is the problem the single-source rule for
`protocol/omgp-protocol.yaml` exists to avoid.

## Portable-subset constraints (plan.md "Technical Context", CLAUDE.md rule 5)

| Constraint | Enforced by |
|---|---|
| No exceptions | `-fno-exceptions` on the `omgp_core` target (`core/CMakeLists.txt`) and on the ESP-IDF component (`esp32-host/components/omgp_core`) — use is a compile error. `tools/check_embedded.py` also rejects `throw`/`try`/`catch` by construct |
| No RTTI | **Not compiler-enforced on the native build.** `-fno-rtti` on `omgp_core` cannot coexist with UBSan's `vptr` check in the test binaries once `CoreEngine` (a `link::HealthListener`) is polymorphic, so the flag is absent there (`core/CMakeLists.txt` note; `docs/OPEN-QUESTIONS.md` 2026-09-27, ruling pending). What does enforce it: `check_embedded.py` rejects `dynamic_cast`/`typeid` under `core/` (a source-level control over the repo's contents), and the ESP-IDF component compiles `core/` with `-fno-exceptions -fno-rtti` under the pinned toolchain, which `tools/refimpl/test_esp32_core_component.py` checks is wired up |
| No dynamic allocation after init | `check_embedded.py` (quality stage) forbids `new`/`delete`/`malloc`/`free` and the allocating STL types; the `tests/unit/test_core_*.cpp` cases that wrap engine calls in `HEAP_FREE_SCOPE` (`tests/support/heap_guard.hpp`) fail on any `malloc` inside it — not every core test file uses it (`test_core_discovery.cpp` and `test_core_response_filter.cpp` do not, at this head) |
| Fixed-size tables | by construction: the node, backplane and descriptor-cache tables and every demand and pending-delivery ring are inline arrays (`Ring<T, N>` in `core_types.hpp`) sized from generated limits; the `static_assert`s at the top of `core_types.hpp` fail the build if a YAML edit breaks the indexing or sentinel assumptions those sizes rest on |
| No OS, no wall clock | `check_embedded.py` forbids `<chrono>`, `<thread>`, `sleep` and `system_clock`; time enters only as `run_superframe(now_us)` and through the injected `link::Clock` (CLAUDE.md rule 3) |
| No restated protocol or timing literals | `check_embedded.py` flags any integer literal ≥ 0x10 that the protocol YAML also defines; values come from `build/gen/omgp_protocol.h`, and host-policy constants derived from them are named in `core_types.hpp` (CLAUDE.md rule 4) |
| Dependency surface: `link::Master`/`HealthTracker`/`Clock`, `l3/` and the generated header — never `link/responder.hpp`, `link/frame.hpp`, `link/byte_wire.hpp`, `sim/`, `cli/` or a platform header (R-02) | **Not mechanically enforced as a list.** It holds by the current contents of the `#include` lines in `core_engine.{hpp,cpp}` and `core_types.hpp`, checked by review. `test_esp32_core_component.py` derives the component's `REQUIRES` from those lines and fails on a missing or extra `omgp_link`/`omgp_l3`, which pins the sibling set but would not catch a forbidden header inside `link/` or an include from `sim/`/`cli/` |
| Spec traceability | `check_embedded.py` requires a spec citation (`trunk §…`, `protocol-l3 §…`, `Spec §…`) in every file under its `--cite-dirs`, whose default now includes `core` (T004) |
| Compiles for the target | `./pipeline.sh esp32` builds `esp32-host/components/omgp_core` with the pinned ESP-IDF image (Xtensa LX7), and `esp32-host/main/core_smoke.cpp` references `CoreEngine` so its code is linked into the image, not just compiled; `./pipeline.sh` builds and tests natively with ASan/UBSan. Both are gates, not advisories |

## Superframe model

The caller invokes `run_superframe(now_us)` at least once per `TRUNK_T_poll_us` of simulated
time; the engine owns no clock and never waits. Each superframe's plan goes out in trunk §6's
order — the superframe's status polls (every enrolled backplane while N ≤ P, P of them
round-robin above P, each backplane alternating `GET_STATUS` and `BP_SLOT_MAP`; #1127), then
demand items, then exactly one enrolment probe — at most one `Master::begin()` per call,
so a plan spans calls. Demand items come from fixed rings: pending channel switches first
(this engine's own choice, argued at `drain_channel_switches()`), then R-07's three rings in
FR-020 order — event drains, descriptor chunks, parameter operations — with FR-025's
one-event-per-node turn and the ratified FR-020 floor that keeps an endless event backlog from
starving the others. The demand budget is in simulated microseconds (R-11): each target's cost
estimate is its own last measured transaction time, seeded with its worst-case wire time at the
rate in use until it has one (R-11's FR-027 correction); status polls and the probe sit outside
the budget, and the first demand item of a superframe is always admitted. Those last two are
recorded divergences from FR-005's literal wording (`docs/OPEN-QUESTIONS.md` 2026-09-28), stated
in full at `run_superframe()`'s declaration; unsent items carry over, never truncate.

Callbacks are never invoked from `run_superframe()`: outcomes are queued on the fixed
pending-delivery rings (data-model.md §8a, R-04) and delivered only by `drain_callbacks()`, so
an application that is slow to handle a callback cannot stall the scheduler (FR-021). What
makes that true, labelled per CLAUDE.md rule 11: both invocations of a `CoreCallbacks` function
pointer in `core_engine.cpp` sit inside `drain_callbacks()`, and no call site exists anywhere
in the superframe path. That is a control over the current contents of the file — `callbacks_`
is an ordinary member, reachable from non-`const` `run_superframe()`, so nothing in the
language forbids a future call site there — held by review and by
`tests/unit/test_core_callback_queue.cpp`, whose "`run_superframe()` invokes no callback"
case demonstrates it for a receive-only superframe and says in its own header comment that it
is not a standing guard for later bodies, which re-assert it in their own tests.

## Architecture notes (stated decisions, not oversights)

**No separate `OMGPTransport` wrapper (research.md R-02).** CLAUDE.md's architecture
invariant says `core/` depends only on `OMGPTransport` and `Clock`. For the trunk, that role
is played by `link::Master` over a `link::ByteWire` (`link/README.md` says the same), so
`core/` includes `link/master.hpp`, `link/health.hpp`, `link/clock.hpp` and
`link/link_types.hpp` directly, and `transport/` stays empty for this feature. The
ports-and-adapters intent is kept — no frame bytes, no platform header, a swappable wire — and
the swap point is `ByteWire`, one layer below `Master`. This is a deliberate divergence from
CLAUDE.md's literal wording, decided in R-02, not an oversight.

**Backplane health is forwarded; module liveness is derived (research.md R-03).**
`link::HealthTracker` tracks only the 16 trunk addresses, and a module address never appears at
L2 (trunk §5), so the two signals have different sources. `CoreEngine` *is* the
`link::HealthListener`: backplane SUSPECT/OFFLINE/RECOVERED and bus-fault notices are forwarded
as lifecycle events. Module SUSPECT/OFFLINE is counted per module in `core/`'s own node table
from module-addressed outcomes, using the same `TRUNK_suspect_after_failures` and
`TRUNK_offline_after_suspect_ms` symbols. A backplane going down degrades the modules behind
it at once, and its RECOVERED restores only the modules R-03's "Cascade restore" amendment
names.

## What this needs from `link/` and `l3/` (interface note)

The list of `link::Master`, `link::HealthTracker` and `l3/` codec members this engine calls —
and the three obligations it takes on towards `HealthTracker` (probe-only traffic during a bus
fault, one `next_probe()`/`mark_polled()` per request actually issued, and any rate change
going to both rate holders in the same step) — is `contracts/core-cpp.md`'s "What this feature
needs from `link/` and `l3/`", mirroring `link/README.md`'s "What F3 and F4 need" one layer
down. For member semantics that is the contract, with F2's `contracts/link-cpp.md` for the
`link::` side; `core-cpp.md` names the `l3/` codecs only by header and gives no signature, so
the `l3::` encoders and decoders `core_engine.cpp` calls are specified in F1's
`specs/001-protocol-foundation/contracts/l3-codec-cpp.md`. Those three, plus
`contracts/bp-slot-map.md` for the one wire format this feature defined, are the whole
interface surface a reader coding against `core/` needs.

One place where the contract is ahead of the code, so a reader coding against it is not
surprised. Obligation (3) reads "any rate change goes to both `master_.set_bit_rate()` **and**
`health_.set_bit_rate()` in the same step". `core/` calls `health_.set_bit_rate()` nowhere: the
directory's only rate move is `master_.set_bit_rate(probe.bit_rate)` in `issue_next()`'s
`Phase::Probe` block, putting a fault-time probe's own alternating rate on the wire, and the
comment above it argues the tracker call would be wrong there — the tracker's rate is a rate
*selection* made by the layer above (`link/health.hpp`), and moving it for a probe's
alternation would clear-classify that alternation as a selection. So obligation (3) is kept
only under the narrower reading "any rate **selection**", which the contract does not state,
and `core/` exposes no rate selector in v1, so nothing here exercises the wider reading at all.
Which of the contract and the comment is amended is a human ruling, not settled in this README.

## Files

- `core_types.hpp` — the value types every other `core/` component builds on: `CoreStatus`,
  discovery and lifecycle enums, the node/backplane/descriptor-cache records, demand items,
  `Ring<T, N>`, and the generated-limit `static_assert`s and named host-policy constants
- `core_engine.{hpp,cpp}` — `CoreEngine` and `CoreCallbacks`: the superframe scheduler,
  discovery and slot-map reconciliation, channel/parameter/event handling, derived module
  liveness and the pending-delivery rings
- `CMakeLists.txt` — the `omgp_core` static library, its link to `omgp_link` and `omgp_l3`,
  and the note on why it carries `-fno-exceptions` but not `-fno-rtti`

Tests: `tests/unit/test_core_*.cpp` — eleven files at this head, nine of which drive an engine
against the message-level test double `tests/support/mock_l3_node.{hpp,cpp}` (contract:
`contracts/mock-l3-node.md`, R-08) and F2's `FakeClock`. The two that do not use the double are
`test_core_callback_queue.cpp`, which drives the engine over a scriptless `MockWire` because
the pending-delivery rings need no responses, and `test_core_types.cpp`, which exercises
`Ring<T, N>` at container level with no engine at all.
