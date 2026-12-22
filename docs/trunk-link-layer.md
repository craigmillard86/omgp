# OMGP Trunk Link Layer — RS-485

**Draft 0.1 — companion to OMGP Specification v0.7 and Protocol Draft 0.1 (L3)**
Status: working draft for simulator implementation. Timing values are provisional until measured on Backplane Rev A.

---

## 1. Scope

This document defines L2 for the host trunk only: framing, addressing, media access, integrity, timing and error recovery between the host and backplane controllers (plus optional native control surfaces). The module bus (I2C/SMBus) has its own L2, defined by SMBus conventions plus the mappings in Protocol Draft 0.1 §2/§4.

Design goals, in priority order: deterministic latency, simple implementation on a bare-metal UART ISR, robustness to a misbehaving node, and implementability from this document alone.

## 2. Physical layer (restated from Spec §28)

- RS-485 (TIA/EIA-485), half-duplex, single twisted pair + common ground (trunk nodes share chassis ground; the trunk is not isolated in v1).
- Reference bit rate: **1 Mbit/s**, UART 8N1. All nodes must also support 115.2 kbit/s as a fallback/bring-up rate (strap or configuration; the host probes at 1 Mbit/s first).
- 120 Ω termination at both physical ends of the trunk. Failsafe bias (pull A/B apart, ~560 Ω to rails at one point, host end) so the bus idles as a valid mark.
- Transceivers must be ≥ 1 Mbit/s rated, with driver enable under firmware control. Slew-limited transceivers are recommended below 500 kbit/s only.

## 3. Media access: strict master poll

The host is the only initiator. A node transmits only in the response window immediately following a frame addressed to it. There is no multi-master arbitration, no CSMA, no token.

- **Turnaround**: a polled node must assert its driver and begin its response within **T_turn = 20 µs to 100 µs** of the final stop bit of the request. The host releases its driver within 10 µs of its final stop bit.
- **Response timeout**: if the host sees no start bit within **T_resp = 200 µs**, the request has failed (see §7).
- **Inter-frame gap**: ≥ **T_gap = 50 µs** of bus idle separates any two transactions, and the gap binds every station, not the host alone. The host leaves it before each new request. A node leaves it before any transmission that follows other bus activity rather than answering, within its own turnaround, the frame just received — in particular its own back-to-back transmissions, and the late response FR-014 requires when a poll reaches the engine after the window has closed. Within a transaction, **T_turn** above governs the request→response turnaround. This clause bounds *when* such a transmission may key down; it does **not** license one: the bullet below and FR-017 forbid a node transmitting outside its response window, FR-014 requires the late transmit, and that conflict is unresolved and on file in `docs/OPEN-QUESTIONS.md`. Where the host's gap and a node's expire at the same instant, **the node yields**: the host is the sole initiator and this bus has no arbitration. *(Amended 2026-09-11 by maintainer ruling; previously "the host leaves ≥ T_gap … between transactions". The yield rule and the no-licence sentence were added after review; the yield rule was the conservative reading until the maintainer ruled it 2026-09-14 — `docs/OPEN-QUESTIONS.md` 2026-09-14 "T_gap tie-break: ruled, the node yields". Implementation obligation: neither engine yields today. On the uncapped path both compute the same earliest instant, `last activity + T_gap`, from the same byte end (the `[timing:T_gap]` cases in `test_link_master` and `test_link_responder` pin it), so the tie is reachable; where the bounded-courtesy cap binds — the node's wait is `min(last activity + T_gap, defer_origin + max_frame + T_gap)` since #372 — the node can key down with less than `T_gap` of idle; that residual is recorded at `docs/OPEN-QUESTIONS.md` 2026-09-14 (after #372) and in #528. The node-side margin for the uncapped path is filed as #527; the capped path is outside #527 and stays with #528. Until both land this sentence is document text the engines do not implement — a recorded divergence, not a property (CLAUDE.md rule 11; round-3 red team on #523). See also the 2026-09-07 "does trunk §4's T_gap bind every station" entry, the 2026-09-11 rulings entry, and #374.)*
- A node must never transmit outside its response window. A node that detects itself transmitting erroneously (readback mismatch on its own driver, where hardware allows) must release the bus and raise a local fault.
- **Babble containment** *(Amended 2026-09-06, #110 F4)*: a node MUST bound its own driver-enable time by a mechanism independent of its protocol engine — a driver-enable watchdog, or transceiver fault detection — that releases the bus when the driver has stayed asserted longer than one maximum-length frame (§4). This is a required node behaviour with a conformance test that demonstrates the release, not a recommendation: one babbling driver otherwise corrupts every other node's responses and takes the trunk to BUS_FAULT (§7).

## 4. Framing

Byte-stuffed delimited frames (HDLC-style), so receivers can resynchronise mid-stream after any error:

```
0x7E  FLAG (start)
u8    dst        L2 address
u8    src        L2 address
u8    ctrl       bit0: response, bit1: retry, bits 2-3: reserved 0, bits 4-7: L2 sequence
u8    len        payload length 0-64
u8[len] payload  one L3 message (opaque to L2)
u16   crc16      CCITT-FALSE, over dst..payload, little-endian
0x7E  FLAG (end)
```

- **Byte stuffing**: within dst..crc16, `0x7E → 0x7D 0x5E` and `0x7D → 0x7D 0x5D`. Applied after CRC computation; CRC is computed over unstuffed bytes.
- **Max payload 64 bytes**: fits every v1 L3 message; keeps worst-case frame time ≤ ~1.4 ms at 1 Mbit/s including stuffing overhead, bounding poll-cycle jitter.
- A frame with bad CRC, bad length, or ≥ 8 consecutive stuffing violations is discarded silently; resynchronisation is on the next FLAG.

## 5. L2 addressing

L2 addresses are the L3 node IDs of trunk-resident nodes only: `0x00` host, `0x01–0x0F` backplanes, `0x08–0x0F` may alternatively be native control surfaces (allocation within the range is a host configuration matter). Module node IDs never appear as L2 trunk addresses — frames for modules are addressed to their backplane, which bridges by L3 node ID.

Backplane L2 address is set by geographic strap pins or rotary switch on the backplane, not auto-assigned — the trunk must work before any protocol runs.

`dst = 0xFF` is reserved for future broadcast and MUST NOT be used in v1; a v1 receiver discards such a frame silently. A node likewise silently ignores any frame whose `dst` is not its own L2 address — made explicit 2026-09-03: this is the §5 half of the silent-discard rule that §8's accepted-poll scoping cites alongside §4.

**Receiver rule for responses** *(Amended 2026-09-06, #110 F5)*: the host accepts a response only if the L3 `node_id` it carries (Protocol Draft §2) is the answering frame's L2 `src` itself, or a module node ID the host assigned to a slot of that `src`. Any other response is discarded and counted. L2 does not make this check — L2 never interprets a payload — it is applied where the L3 header is read, against the L2 `src` the link layer reports for the answer. The rule stops one trunk station answering as a node on another; it does not constrain a backplane within its own slots, which no L3 mechanism can (the backplane is inside the trust boundary).

## 6. Poll schedule

The host runs a fixed-period superframe. Reference period **T_poll = 2 ms**, giving every backplane a service opportunity 500 times per second.

Each superframe, in order:
1. One **status poll** per enrolled backplane (GET_STATUS or BP_SLOT_MAP alternating), which also collects `event_pending` counts.
2. **Demand slots**: pending L3 traffic (parameter sets, descriptor chunks, event drains), scheduled by the host up to the superframe budget. Preset recall bursts may consume several consecutive superframes' demand slots.
3. One **enrolment probe** per superframe to the next unenrolled address in rotation (PING), so a newly attached backplane is discovered within 15 superframes (~30 ms).

Budget rule: a superframe never exceeds T_poll; unsent demand traffic carries to the next superframe.

**Status-poll capacity and staleness** *(Amended 2026-09-06, #110 F2(b); the two-regime rule below ruled 2026-12-20)*: the earlier sentence here — that an event on a module is host-visible within (backplane module-poll period) + (≤ 2 × T_poll), "independent of load" — is withdrawn as written. How many status polls a superframe can carry is derived from frame times at the rate in use, not asserted. Measured in #110 F2 against the reference frame encoder at the reference rate: one status poll answered at the maximum legal turnaround (request frame + T_turn 100 µs + response frame + T_gap) takes 480 µs, and one unanswered enrolment probe (request frame + T_resp + T_gap) takes 380 µs. The mandatory part of a superframe is therefore N × 480 µs + 380 µs for N enrolled backplanes: 1820 µs at N = 3, and 2300 µs at N = 4, which exceeds T_poll.

- **Up to P enrolled backplanes**, where P is the largest count for which P status polls and the probe fit in T_poll at the rate in use (**P = 3 at the reference rate**), step 1 above holds as written: every enrolled backplane is polled every superframe.
- **Above P**, status polls are issued round-robin, P per superframe, and every enrolled backplane is polled at least once every ⌈N / P⌉ superframes. The **staleness bound** on a backplane's status and `event_pending` count is ⌈N / P⌉ × T_poll — 10 ms for the 15-address maximum at the reference rate.

Worst-case control latency is then calculable from N: an event on a module is host-visible within (backplane module-poll period) + (⌈N / P⌉ + 1) × T_poll, plus the wait for a demand slot (an event drain is demand traffic, bounded per node by Protocol Draft §3.4). These figures assume maximum turnaround and answers within the `ERROR.detail` cap (Protocol Draft §3.1); a scheduler budgets from measured frame times, not from them (#110 F2(c)). At the fallback rate a single status poll already exceeds T_poll and §7 governs. *Implementation status (CLAUDE.md rule 11):* host-core implements the first regime only — it polls every enrolled backplane every superframe at any N — so the round-robin regime is document text the engine does not yet implement, a recorded divergence tracked in #1127.

## 7. Errors, retries, node health

- **Retry**: on response timeout or CRC-failed response, the host retransmits with the same L2 sequence and `ctrl.retry` set, up to **2 retries**. L3 idempotency (Protocol Draft §3) makes this safe. A node receiving a retry of a sequence it already answered re-sends its previous response (single-frame replay buffer per node).
- **Node suspect**: 3 consecutive failed transactions → node marked SUSPECT; polled once per 10 superframes. A **failed transaction** *(Amended 2026-09-06, #110 F1(b))* is a timeout, a CRC failure, or exhaustion of the `ERR_BUSY` budget: **8 consecutive `ERR_BUSY` answers to the same request** count as one failed transaction, after which the host backs off exponentially for that node and reports to L4. A single `ERR_BUSY` answer remains a valid response (§8) and is not a failure. The busy count is kept where L3 answers are read: host-core counts and passes a busy/not-busy hint to the link layer's health tracker, and L2 itself never inspects a payload (ruling 2026-12-20). The budget is `link_trunk.busy_budget` (8). The back-off starts at `link_trunk.busy_backoff_base_ms` (20 ms — the SUSPECT poll cadence), doubles on each further `ERR_BUSY` answer, and holds at `link_trunk.busy_backoff_ceiling_ms` (1 s — the SUSPECT-to-OFFLINE window) *(values ruled 2026-12-20, #1128)*.
- **Undecodable answers** *(Amended 2026-12-22, maintainer ruling, #1240)*: an answer from which no L3 message can be read is neither a valid response nor, by itself, a failed transaction. However, `link_trunk.suspect_after_failures` (3) such answers from the same node in a row, with no readable answer between them, count as **one** failed transaction, so a node that answers nothing but undecodable frames reaches SUSPECT and then OFFLINE like a silent one.
- **Node dead**: 1 s in SUSPECT without a valid response (per §8, an `ERR_BUSY` answer is a valid response) → node marked OFFLINE, reported to L4 (which decides audio-safety consequences, e.g. muting that backplane's paths). OFFLINE nodes stay in the enrolment rotation. **Persistent busy reaches OFFLINE** *(Amended 2026-12-20, maintainer ruling, #1132)*: once a request's `ERR_BUSY` budget (above) is exhausted, further `ERR_BUSY` answers to it are not valid responses for this rule, so a node that answers nothing but busy goes OFFLINE after 1 s in SUSPECT. A single busy answer, and every busy answer inside the budget, stays valid. Such a node recovers as any OFFLINE node does, on its first valid response.
- **Host-side fault** *(Amended 2026-12-20, maintainer ruling, #1136)*: where this document, Protocol Draft 0.1 or the Specification says the host "marks the node `FAULT`", that is a per-node condition kept by host-core and reported to L4 as a lifecycle event naming its cause (an exhausted budget, an unreadable descriptor, an event flood, a backplane-reported slot fault). It is **not** a fifth L2 health state: the link layer's states remain UNENROLLED, ENROLLED, SUSPECT and OFFLINE, because most causes are known only by reading a payload, which L2 never does. It is also distinct from a module's own self-reported status-block state 3 (`fault`, Protocol Draft §3.3), which the module asserts and the host merely reads.
- **Bus health**: if all nodes fail simultaneously, the host declares BUS_FAULT, re-probes at the fallback bit rate, and surfaces a system alert. This distinguishes a dead node from a broken trunk. *(Amended 2026-09-13, F4 ruling 2026-09-06 and ruling 2026-09-13.)* The bit rate is a property of the trunk, not of the node that answered, and the host prefers the reference rate: while BUS_FAULT is declared the probes alternate rates (§7 of the spec, FR-025) except during the reference pass described next, a valid answer at the **reference** rate clears the fault at the reference rate at once, and a valid answer at the **fallback** rate clears the fault only after one reference-rate probe of every enrolled address (every address that has ever answered, SUSPECT or OFFLINE alike) has drawn no answer — so a single node strapped at the fallback rate does not pin a reference-rate rig *while any reference-rate node answers within that pass*. This is a control, not a guarantee (CLAUDE.md rule 11): the pass is |enrolled| probes, each issued at the reference rate one per superframe, at most 15 × T_poll = 30 ms whichever rate was in use before the fault (a superframe stretches only for the rate of the transaction it issues, and a pass superframe issues nothing slow) — and the fault was declared because every enrolled node was silent — a trunk-wide outage that outlasts the pass (a re-plugged cable, a brownout, a simultaneous reset) draws nothing, and the trunk then stays at the fallback rate until a human acts. That is the accepted cost of no automatic return, not a property the rule provides. Any transaction issued at the fallback rate — a fault-time probe, or every transaction once the fallback rate is in use — takes ≈ 8.7× its reference-rate time, and the superframe that issues it stretches accordingly (F4: "T_poll and the §6 budget derive from the rate in use"); a single minimal status-poll transaction is ≈ 2.4 ms at 115.2 kbit/s, more than §6's whole 2 ms superframe. No status polls are sent while a fault is declared, and the scheduler issues no demand traffic either (an obligation on F3 recorded in the link contract): probes are the only traffic. The node that answered at the fallback rate is not enrolled until the fault clears, so it is never polled at a rate it cannot hear. The fallback rate is a **bring-up** rate: nodes select their rate by strap or configuration (§2) and cannot hear a probe at the other rate, so there is **no automatic return** from the fallback rate to the reference rate. Restoring the reference rate is an L4/human action (re-strap, restart discovery), and so is bring-up **at** the fallback rate: a rig strapped entirely at the fallback rate with no node ever enrolled never declares BUS_FAULT (there is nothing enrolled to fall SUSPECT), so the alternating probes never start and the host, probing at the reference rate, does not find it by itself — the layer above selects the fallback rate through `Master::set_bit_rate` and, in the same step, `HealthTracker::set_bit_rate`, so the tracker's rate in use follows the wire (ruling 2026-09-14, `docs/OPEN-QUESTIONS.md`; F3 obligation 3 in the link contract; while no fault is declared the enrolment rotation does not alternate rates for never-answered addresses — while BUS_FAULT is declared the alternating probes reach every address, enrolled or not, as above). The 2026-09-06 F4 clauses "re-probes the reference rate on a fixed cadence" and "returns when a quorum answers" are withdrawn by the 2026-09-13 ruling; the mechanisms that would make a return possible (a host-commanded rate switch, or dual-rate listening in nodes) are recorded in `docs/OPEN-QUESTIONS.md` as future options, not requirements.

## 8. Bridging rules (backplane duty)

- Frames whose L3 node ID belongs to one of the backplane's slots are translated to module-bus transactions. For every poll it accepts (a frame the receiver discards silently — §4, §5 — gets no response, as for any node), the backplane MUST begin its response within T_turn (§3), so the host sees it well inside T_resp: with the module's reply if it is ready, otherwise `ERR_BUSY` (the host retries later) or the applicable protocol error answered on the module's behalf — e.g. `ERR_UNKNOWN_TARGET` for a slot with no live module; the answer set is not closed to two elements. The module-bus transaction proceeds independently under its 5 ms module-bus timeout — answering `ERR_BUSY` never abandons or restarts it, and that timeout is invisible to trunk timing; where a module reply that arrives after its poll was answered `ERR_BUSY` is retained, and how it is correlated with a later poll, is an open question (§10.6). An `ERR_BUSY` answer is a valid response at L2 — the poll itself did not fail; *persistent* busy is bounded by §7's `ERR_BUSY` budget *(amended 2026-09-06, #110 F1(b); previously an open question, §10.5)*. The backplane never holds a trunk response open waiting on the module bus; it MUST NOT stall the trunk waiting on I2C.
- The backplane maintains the per-slot event queues' summary (`event_pending`) in its own status block so the host learns of module events from the routine status poll without extra trunk traffic.
- Module-bus supervision (clock-timeout recovery, slot power-cycle) is autonomous backplane behaviour, reported via backplane events, never coordinated over the trunk in real time.
- **Slot recovery is mandatory** *(Amended 2026-09-06, #110 F1(a))*: after 3 consecutive module-bus timeouts on one slot the backplane MUST isolate or power-cycle that slot and raise a backplane event; the host marks the node `FAULT`. Slots are serviced round-robin: a hung slot is not selected again before every other slot has had a turn, so one wedged slot cannot starve its siblings.
- **Unforwardable module message** *(Amended 2026-09-06, #110 F10)*: a module message the backplane cannot carry in one trunk frame (`limits.max_l3_message`, §4) is answered to the host as an `ERROR` carrying `ERR_INTERNAL`, and the backplane raises a module fault. The message is never truncated or split.
- **IRQ# is sampled per slot** *(Amended 2026-09-06, #110 F11)*: the backplane attributes an alert to the slot that raised it. After N consecutive alert cycles in which one slot's alert yields no event (N is fixed with the backplane design; 3 is suggested), the backplane masks that slot's IRQ# and raises a backplane event, and the host marks the node `FAULT`.

## 9. Conformance timing table (provisional)

| Symbol | Value | Meaning |
|---|---|---|
| Bit rate | 1 Mbit/s (115.2 kbit/s fallback) | UART 8N1 |
| T_turn | 20–100 µs | request end → response start |
| T_resp | 200 µs | host timeout awaiting start bit |
| T_gap | ≥ 50 µs | idle between transactions; binds every station (ruling 2026-09-11) |
| T_poll | 2 ms | superframe period |
| Retries | 2 | per transaction |
| Max payload | 64 B | one L3 message |

## 10. Open questions

1. Should native control surfaces get a guaranteed low-latency slot in every superframe (encoder feel), or is demand scheduling sufficient? Measure knob-to-parameter latency in simulation with a virtual surface.
2. Is a 64-byte payload enough for efficient descriptor transfer over the trunk, or should trunk-side READ_DESC chunks go to 128 B (frame time vs. fewer round trips)? Simulator can measure full-rig discovery time both ways.
3. Isolation: v1 assumes a common-ground single chassis. Multi-chassis rigs may want an isolated trunk segment — decide whether to provision for it mechanically (connector choice) even if unimplemented.
4. 1 Mbit/s over the intended trunk length with stubs needs signal-integrity confirmation on Rev A before the rate is frozen; the fallback rate exists so bring-up never blocks on this.
5. How is persistent `ERR_BUSY` bounded? A single busy answer is a valid response (§8), so §7's failure accounting never catches a wedged bridge that answers busy forever. Options and the layering constraint on each are recorded in `docs/OPEN-QUESTIONS.md` (2026-09-03 persistent-`ERR_BUSY` entry); must be ruled before the health tracker is implemented. *(Ruled 2026-09-06, #110 F1(b): §7's 8-answer `ERR_BUSY` budget. Layering ruled 2026-12-20: host-core counts, the link layer stays payload-blind. The budget alone bounded a wedged node only as far as SUSPECT; ruled 2026-12-20 (#1132) that busy answers past an exhausted budget are not valid responses for §7's 1 s rule, so the bound now reaches OFFLINE.)*
6. Where does a bridged module reply go when it arrives after its poll was answered `ERR_BUSY`? §8 mandates the transaction proceed but states no retention or correlation rule — on the plain reading, `GET_EVENT`'s replay-safety justification in the protocol YAML ("replay-safe via L2 seq replay buffer") does not survive the bridge: the §7 replay buffer holds `ERR_BUSY`, and each drain's reply has nowhere defined to go. Options (retain-and-correlate with an explicit rule; forbid starting a module-bus transaction whose reply cannot be delivered; answer event reads from a backplane-side prefetch cache, which `event_pending` already gestures at) are recorded in `docs/OPEN-QUESTIONS.md` (2026-09-03 bridged-reply entry); must be ruled before any bridge implementation (f4).
