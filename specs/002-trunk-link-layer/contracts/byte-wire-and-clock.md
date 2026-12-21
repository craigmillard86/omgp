# Contract: `Clock` and `ByteWire` interfaces, and the timing model

Both are pure virtual interfaces in `link/` (research R-01); both are embedded-path safe
(no RTTI needed, no allocation). `core/` (F3) includes `link/clock.hpp`; F4's virtual wire
implements `ByteWire`.

## `omgp::Clock` (`link/clock.hpp`)

```cpp
struct Clock {
    virtual uint64_t now_us() = 0;      // monotonic microseconds; never goes backwards
protected: ~Clock() = default;
};
```
Rules: the only source of "now" in `link/` and `core/` (CLAUDE.md rule 3). Engines never
call it inside a loop waiting for a value to change — every wait is `if (now >= deadline)`
in a `poll(now)`; callers pass `now` explicitly so a single reading serves one scheduler
step. `tests/support/fake_clock.hpp`: `FakeClock { uint64_t t; now_us(); advance(us);
set(us); }`.

## `omgp::link::ByteWire` (`link/byte_wire.hpp`)

```cpp
struct ByteWire {
    // Transmit n bytes back-to-back starting at `now_us`; returns the instant of the final
    // stop bit (now_us + n * byte_time_us(bit_rate())). The implementation owns the driver
    // enable; the engine never transmits while it believes the bus is busy.
    virtual uint64_t transmit(const uint8_t* bytes, size_t n, uint64_t now_us) = 0;
    // Next received byte and the instant of its START bit; false when none is pending.
    virtual bool receive(uint8_t& byte, uint64_t& start_us) = 0;
    virtual uint32_t bit_rate() const = 0;
    virtual void set_bit_rate(uint32_t bps) = 0;
protected: ~ByteWire() = default;
};
```

## Timing model (research R-04; asserted by `[timing:bit_rate]` / `[timing:bit_rate_fallback]` tests)

- One byte occupies `byte_time_us(bps) = 10 000 000 / bps` µs (8N1: start + 8 data +
  stop). 10 µs at 1 Mbit/s; 86 µs at 115.2 kbit/s (integer model; the true 86.8 µs is
  within the T_turn/T_resp margins and the value is a single function, not a literal).
- A frame's **final stop bit** = start instant of its last byte + `byte_time_us`.
- `transmit()` returns that instant for the frame just sent; the engine measures
  `T_turn`, `T_resp` and `T_gap` from it.
- Received bytes carry their **start-bit** instant; the response window test is
  `first_byte.start_us < tx_end_us + TRUNK_T_resp_us` (exclusive).
- Worst-case wire frame — encode and receive paths alike — is 140 bytes (SC-008,
  ruled 2026-08-31: a received frame whose `ctrl` is itself 0x7D/0x7E — possible only
  with reserved bits set (accepted on receive) — has 69 escapable bytes, naive wire
  length 141 — but within that all-escapable class CRC parity makes
  both CRC bytes escaping unreachable (the pinned 140-byte vector, whose `ctrl` 0xB3
  does not escape, shows both CRC bytes CAN escape outside it) —
  see SC-008): 1400 µs at the reference rate, 12 040 µs at the fallback. The
  sizing bound `kMaxWire = 142` (→ 1420 µs / 12 212 µs) is what buffers and time
  budgets use; no wire frame reaches it.
- A `set_bit_rate()` takes effect for the next `transmit()`; the mock and the simulator
  decide what a node "hears" at a given rate (contract `mock-wire.md`).

## What the engines guarantee to the wire

- Never call `transmit()` before the previous transmission's returned instant, nor within
  `TRUNK_T_gap_us` after the last received byte's final stop bit (Master) — *except* once
  the bounded courtesy has expired: deferral for activity that is not the host's own ends
  at `defer_origin + max_frame + TRUNK_T_gap_us`, and past that instant the Master
  transmits on schedule even while bytes are still arriving (trunk §3: the host is the
  only initiator; a station still occupying the wire is a §3 violator — `contracts/
  link-cpp.md` "That push-out is bounded", `data-model.md` §4 "Gap"). *(Amended in PR
  #137 — pending a ruling, see `docs/OPEN-QUESTIONS.md` 2026-09-05 "bounded courtesy"
  and 2026-09-06 "third statement of the T_gap rule"; the first wording was
  unconditional and an engine→wire guarantee the engine no longer holds.)*
- The Responder calls `transmit()` only inside `[request_end + T_turn_min, request_end +
  T_turn_max]` and only once per accepted request (or replay).
- A Responder whose transmission follows other bus activity rather than answering inside its
  window (FR-014's late response) calls `transmit()` only **strictly after** the last received
  byte's final stop bit + `TRUNK_T_gap_us`, by one Clock step (`link::kGapYieldStepUs`) — at the
  instant the Master's own gap expires from the same byte end, the node yields (trunk §3) — except
  where the courtesy cap above binds first, which clamps the wait and can put the key-down back at
  or before that instant (the capped path is #528's, not this rule's). *(Amended 2026-12-21, #527:
  maintainer ruling 2026-09-14 "T_gap tie-break: ruled, the node yields"; previously the Responder
  keyed down at exactly that instant, as the Master does.)*
  - **What the yield costs, stated here rather than left to be rediscovered:** the Master accepts a
    response whose opening FLAG **starts** strictly before `request_end + TRUNK_T_resp_us`, so a
    late response that would have keyed down on the last instant inside that window now keys down
    **on** the deadline instead — the host times the attempt out and trunk §7 retries it with the
    same `seq` (idempotent, golden rule 2). What is given up is the *first poll instant at* `last
    activity + T_gap`, not a fixed microsecond: the engine transmits at a `poll()` instant, so
    wherever the node's poll grid contains that instant the key-down slips by **one poll
    interval**, and the losing traffic-end instant is `deadline − T_gap − poll interval` (one
    microsecond only on a one-microsecond grid). On a grid that misses `last activity + T_gap`
    nothing is given up, because the first poll at or past that instant is already past it: adding
    one Clock step cannot reach a later poll, so both forms of the expression pick the same
    instant — **not** because the pre-tie-break engine missed the host's deadline there, which it
    routinely did not. (Off-grid does not *by itself* mean the deadline is met: the shared poll can
    sit past it when the grid is coarse relative to the slack. The bound is "nothing is given up",
    not "the deadline is met" — whatever that shared poll does, it did it before #527 too.)
    Demonstrated by `tests/unit/test_link_responder.cpp` "the yield gives up the last late-response
    start instant the host's T_resp window accepts …" (one-microsecond grid), "on a coarser poll
    grid the yield costs one POLL INTERVAL …" (1, 2, 5 and 10 µs grids) and "on a grid that misses
    last activity + T_gap the yield costs nothing …" (3, 4, 6 and 8 µs grids, each with more slack
    than its poll step, where the key-down is the pre-tie-break instant *and* strictly inside
    `deadline_`), and
    recorded in `docs/OPEN-QUESTIONS.md` 2026-12-21 — the cost entry (red team on #527 @`0445d25`,
    finding 1) and the appended correction to its reachable-set sentence (red team @`7790448`,
    finding 1), whose statement of the off-grid reason this bullet now matches (red team
    @`50b1270`, finding 1).
- `receive()` is the only receive path: each engine drains it until it returns false,
  consuming every byte due in that same drain — for the Responder and for Master's own
  `poll(now)`, at the start of every call; for Master's `begin()`, which shares the same
  drain rather than requiring a `poll(now)` to have just run (#138), before it decides
  whether/when to transmit. An implementation must return only bytes whose start instant is
  ≤ the draining call's own reference instant — `now` for `poll(now)`, the clock's current
  instant for `begin()` — (a virtual wire that knows the future keeps later bytes queued).
