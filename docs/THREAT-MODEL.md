# OMGP Threat Model — Trust Boundary and Accepted Risks

**Draft 0.1 — companion to OMGP Specification v0.7, Protocol Draft 0.1 (L3) and the Trunk Link Layer (Draft 0.1)**
Status: working draft. Ruled 2026-09-06 (#110, backplane class). It records where trust sits and which risks are accepted; it imposes no runtime behaviour and defines no mechanism.

---

## 1. Scope and how to read this document

This document states the trust boundary of an OMGP rig, what each class of device can do to the rest of the system, and which of those capabilities are accepted risks. Later host-core, bridge and SDK decisions cite it instead of an implicit assumption.

Two words are used strictly throughout (CLAUDE.md rule 11):

- A **guarantee** holds because of how the system is built. Each one below says what makes it true.
- A **control** reduces a risk but can fail or be absent. Each one below cites the document and section that defines it.

Where a sentence says a device "cannot" do something, the reason follows in the same sentence or the next, labelled as *by construction*, *by a named rule*, or *assumed*. Several controls cited here are document text that no code implements yet; §6 lists them.

## 2. The trust boundary is the backplane

Integrity in OMGP is hop-by-hop, never end-to-end: "Integrity is an L2 concern (CRC-16 on trunk frames, SMBus PEC on the module bus); L3 assumes delivered messages are intact" (Protocol Draft §3). A CRC protects one hop against corruption. It says nothing about what the device at the end of that hop then does with the message.

A backplane controller terminates both hops for every module it hosts. It bridges each module's traffic between the trunk and the module bus (trunk §8), and it also owns that module's rails (Spec §16) and its bus segment (Spec §28: one I2C segment per backplane; "each backplane controller bridges between the two layers and supervises its local module bus"). So a backplane is a full man-in-the-middle for its own modules, and **no L3 mechanism can constrain it** — *by construction*: any check the host could apply at L3 is computed over bytes the backplane itself forwards, and the same device controls the power and routing the check would be trying to protect. This is why the boundary is drawn around the backplane and not around the module: it is not merely that no such mechanism exists today, but that none could be added at L3 without a second, independent path to the module, which the architecture does not have.

**The backplane is trusted.** A rig's correct behaviour assumes its backplane controllers are honest and working. This is an assumption, not a property the protocol establishes.

## 3. Modules are untrusted

Everything a module authors is input to validate, never evidence:

- its **descriptor** — every TLV, including declared power (`POWER_LV`, `POWER_TUBE`), `settle_ms`, channel and parameter tables;
- its **status block** — `state`, `active_channel`, `fault_code`, `event_pending`;
- its **events**, and the `remaining_count` that accompanies each;
- its **`desc_crc`** and `desc_len` in `IDENTIFY`.

What limits a module is where it sits, not what it claims:

- A module has **no trunk address** — *by construction*: "Module node IDs never appear as L2 trunk addresses" (trunk §5), and modules attach only to a backplane's module bus (Spec §28: "Modules never attach to the host trunk").
- A module is **electrically confined to its own bus segment** — *by construction of the reference architecture* (Spec §28: segments are "short and local to one backplane … confining electrical faults"). A module can disturb the other modules on its segment; it cannot drive the trunk.
- A module's traffic reaches the host **only through its backplane's bridging**, so its share of trunk time is bounded by what that backplane forwards — a *control*, exercised by the backplane (trunk §8), and therefore only as good as the backplane.

## 4. What a hostile backplane can do that a module cannot

The seven capabilities below are #110's, in its order. For each: what the backplane can do, why a module cannot, and the control of record or an explicit statement that the risk is accepted.

### 4.1 Impersonate any node ID, including the host

A backplane writes the L3 `node_id` of every response it sends and can write any value. A module cannot do this toward the host: it has no trunk address (§3), so whatever it claims travels inside its backplane's frame.

**Control:** the F5 receiver rule — a response is acceptable only if its L3 `node_id` is the answering L2 `src` itself, or a node ID the host assigned to a slot of that `src`; anything else is discarded and counted (Protocol Draft §2; trunk §5). **This limits cross-backplane impersonation only.** A backplane can still answer as any module in its own slots, and nothing can prevent that (§2). Within its own slots: **accepted risk, named.**

### 4.2 Fabricate modules that do not exist, and exhaust the node-ID space

A backplane reports its own slot occupancy (`BP_SLOT_MAP`, Protocol Draft §3.1) and can report modules that are not there, consuming module node IDs from the 112 available (`0x10`–`0x7F`, Protocol Draft §2). A module cannot: "Modules never self-assign" (Protocol Draft §2) — the host maps `(backplane, slot)` to a node ID from what the backplane reports.

**Control:** slots per backplane are capped and node IDs are allocated from a per-backplane quota (ruling 2026-09-06, #110 F12; `limits.max_slots_per_backplane` and the `BP_SLOT_MAP` wire cap, Protocol Draft §3.1). The cap bounds how much of the ID space one backplane can claim; it does not stop a backplane fabricating modules within its quota. Within the quota: **accepted risk, named.**

### 4.3 Babble on the shared trunk

A backplane's transceiver is on the trunk. A driver stuck on corrupts every other node's responses and drives the rig to BUS_FAULT (trunk §7). A module cannot: it is confined to its own segment (§3).

**Control:** babble containment is a required node behaviour — a driver-enable watchdog or transceiver fault detection, independent of the protocol engine, with a conformance test (trunk §3). It is a hardware control on the offending node itself, so a node whose containment is absent or defeated is not contained by anything else on the trunk. **Accepted risk, named** (register, §5: F4).

### 4.4 Consume the trunk time budget with padded legal replies

A backplane answers every poll and can make each answer as long as the frame format allows. A module's traffic is bounded by its backplane's bridging (§3); a backplane's own answers are bounded by nothing but the frame.

**Controls:** `ERROR.detail` is capped at `limits.error_detail_max` (Protocol Draft §3.1), which removes the largest amplification; status-poll capacity is derived from frame times, and a scheduler budgets from measured frame times and demotes a node that consistently overruns its share (trunk §6; ruling 2026-09-06, #110 F2(c)). These bound the damage to other nodes' demand traffic. They do not make a slow backplane fast, and a backplane's own status poll is never skipped. The residue: **accepted risk, named.**

### 4.5 Lie about `event_pending`, in either direction

The backplane "maintains the per-slot event queues' summary (`event_pending`) in its own status block" (trunk §8). It can inflate the count, burning demand slots on empty drains, or report zero and suppress a real event. A module's own `event_pending` reaches the host only as its backplane relays it.

**The suppression direction is safety-relevant:** a backplane reporting zero keeps a module's `FAULT_RAISED` from ever reaching L4, which is how a tube module's fault stays invisible (trunk §8).

**Control for inflation:** the drain policy — at most one `GET_EVENT` per node per superframe and a per-node event-rate budget (Protocol Draft §3.4). **Control for suppression: none.** No L3 mechanism can reveal an event the bridging device withholds (§2). The hardware protection of Spec §22 limits what a hidden tube fault can physically do; it does not make the fault visible. **Accepted risk, named.**

### 4.6 Silently alter `SET_PARAM` values and `SELECT_CHANNEL` targets in transit

The backplane re-frames every bridged request onto the module bus. It can change a parameter value or a channel number, and each hop's integrity check will still pass, because each is computed by the backplane itself. A module cannot alter another module's requests: it never carries them.

**Control: none.** Nothing is authenticated or checksummed end-to-end (§2). The `CHANNEL_SETTLED` channel-and-`seq` match (Protocol Draft §3.4) detects a stale or mismatched settle from a module; it does not detect a backplane that alters the request and relays a consistent answer. **Accepted risk, named.**

### 4.7 Lie about power readback

Spec §21's start-up sequence verifies heater current and B+ current, and Spec §22's shutdown sequence ends in "VERIFY SAFE VOLTAGE". Each consumes values the backplane reports. A hostile or faulty backplane can report a safe voltage while B+ is live. A module does not report rail readback at all: the rails are the backplane's.

**Control:** Spec §22 hardware protection — "Firmware is supervisory only: overcurrent, overvoltage, thermal, interlock and stored-energy protection must have appropriate hardware mechanisms." **No software mitigation exists** for a backplane that reports safe voltage while B+ is live, and none can — *by construction*: the host has no second source for the measurement. **Accepted risk with a hardware control** (register, §5: backplane item 7).

## 5. Accepted-risks register

| Ref | Risk | Why it is accepted | Control of record |
|---|---|---|---|
| #110 F3 | Any module can present another module's `MODEL_ID` and `desc_crc` and inherit its cached descriptor: descriptor-level impersonation on an open platform. | OMGP is an open platform with no module identity. A stronger hash without a key changes nothing, because the module authors the input. Ruled: "state the trust boundary, don't strengthen the hash." | The cache is never a trust boundary: nothing power- or safety-relevant is decided from a cache hit, and rail approval is re-derived from a descriptor read at this insertion (Protocol Draft §4.1; Spec §16). Enforced by the per-slot eFuse (Spec §16). |
| #110 F4 | A node that babbles on the trunk corrupts every other node's traffic. | No protocol rule can silence a driver that is electrically asserted. | Babble containment on the node itself — driver-enable watchdog or transceiver fault detection, with a conformance test (trunk §3). Hardware; none at the protocol level. |
| #110 F7(5) | A module under-declares its power and draws more than its descriptor says. | A descriptor is the module's own claim; validation can bound the claim, not the draw. | The per-slot eFuse (Spec §16). |
| #110 backplane item 7 | A backplane reports safe voltage, or a verified current, that is not true. | The host has no second source for the measurement (§4.7). | Spec §22 hardware protection: overcurrent, overvoltage, thermal, interlock and stored-energy mechanisms. No software control. |
| §4.1 | A backplane answers as any module in its own slots. | The backplane is inside the trust boundary (§2). | None. |
| §4.2 | A backplane fabricates modules within its node-ID quota. | As above. | None beyond the quota (Protocol Draft §3.1). |
| §4.4 | A backplane's own legal answers consume trunk time. | A backplane must be polled to be supervised at all. | Bounded, not removed: trunk §6; Protocol Draft §3.1. |
| §4.5 | A backplane suppresses a module's events. | No L3 mechanism can reveal a withheld event (§2). | None at L3. Spec §22 limits the physical consequence for tube faults. |
| §4.6 | A backplane alters bridged requests in transit. | Integrity is hop-by-hop (Protocol Draft §3). | None. |

## 6. Controls cited here that are not yet implemented

A control this document cites is a statement in an authoritative document. Whether code enforces it is a separate fact, and at the time of writing several are not enforced as cited. These are the known ones, as of 2026-12-28 (a fact about the repository's current contents, not a property, and not a claim that the list is complete):

- every backplane-side rule (slot recovery, per-slot IRQ#, babble containment, the eFuse): no backplane firmware or hardware exists yet;
- the cap of `limits.max_slots_per_backplane` (16) slots and the per-backplane node-ID quota (§4.2): host-core clamps a claimed slot count to the `BP_SLOT_MAP` wire cap (232) only, and allocates node IDs from one pool that all backplanes share;
- the per-node event-rate budget (§4.5): retired by the 2026-11-24 ruling in `docs/OPEN-QUESTIONS.md`. What host-core has instead is a fault after a run of 256 answers that each report more events (`kEventRunFaultThreshold`). §4.5 and Protocol Draft §3.4 still name the budget.

Four host-side controls that this section used to list are now code in host-core (as of 2026-12-28): the F5 receiver rule (§4.1, #158: `response_node_id_acceptable()`), the round-robin status-poll regime of trunk §6 (§4.4, #1127: `status_poll_capacity()`), the `ERR_BUSY` budget of trunk §7 (#157: `TRUNK_busy_budget`), and the descriptor referential-integrity pass and read budget of Protocol Draft §4 (#160, #161: `descriptor_admission.cpp`, `desc_budget_spent()`).

## 7. What this document is not

- **It states no confidentiality requirement.** None exists in OMGP: every message on the trunk and the module bus is readable by every device on that bus.
- **Timing side channels are out of scope.**
- **It does not cover firmware update.** Opcodes `0x60`–`0x6F` are reserved and undesigned (Protocol Draft §6, item 3). They are the largest future attack surface, and this document must be revisited before they are designed.
- **It defines no mechanism and requires no code.** It adds no authentication, MAC, signature, key or secure-boot requirement.
