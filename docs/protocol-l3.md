# OMGP Protocol — Message Model & Descriptor Format

**Draft 0.1 — companion to OMGP Specification v0.7**
Status: working draft for simulator implementation. Everything here is provisional until exercised by the virtual bus and at least one HIL run.

---

## 1. Layering

| Layer | Scope | Defined by |
|---|---|---|
| L4 Application | Presets, routing, power policy, UI generation | Host-core |
| L3 Messages | Transport-independent operations (this document) | This document |
| L2 Link | Framing, addressing, CRC, media access | Trunk link-layer spec (separate doc); SMBus on module bus |
| L1 Physical | RS-485 trunk; I2C module bus | OMGP Spec §28 |

L3 is the portability boundary: host-core, the simulator, the SDK and the compliance suite all speak L3 and never see L2. `OMGPTransport` (Spec §42) carries L3 messages.

## 2. Addressing

- **Node ID**: 8-bit logical address assigned by the host. `0x00` = host, `0x01–0x0F` = backplane controllers, `0x10–0x7F` = modules, `0x80–0xFF` reserved (multicast/broadcast future).
- Module node IDs are assigned at discovery: the backplane reports occupied slots (from SLOT_PRESENT# and SLOT_ID_0–2); the host maps `(backplane, slot)` → node ID. Modules never self-assign.
- On the module bus, the backplane translates node ID ↔ I2C address (`0x20 + slot_id`, avoiding reserved I2C ranges). Modules require no address configuration.
- **Receiver rule** *(Amended 2026-09-06, #110 F5)*: a response is acceptable only if its `node_id` is the L2 `src` that answered, or a node ID the host assigned to a slot of that `src` (trunk §5). The host discards and counts anything else. Nothing else binds a response's `node_id` to the station that sent it.

## 3. Message model

Request/response, host-initiated. Modules never transmit unsolicited; asynchronous events are signalled via IRQ# (SMBALERT-style) and collected by the backplane's poll, which forwards them to the host as EVENT responses.

Common header (all messages):

```
u8  opcode
u8  node_id        (target for requests, source for responses)
u8  seq            (request sequence; echoed in response)
u8  flags          (bit0: response, bit1: error, bits 2–7 reserved)
u8  payload_len
u8[payload_len] payload
```

`payload_len` is bounded by `limits.max_l3_payload` (59 bytes) — not by trunk §4's 64-byte frame
budget directly. The two are related but distinct (F10, `docs/OPEN-QUESTIONS.md` #110/#154,
2026-09-06 ruling): `limits.max_l3_message` (64) is trunk §4's whole-frame payload — one entire
L3 message, header included; `limits.max_l3_payload` (59) is what remains for the payload once
the 5-byte header above is subtracted. L2 code bounds against `max_l3_message`; this document
and the L3 payload codecs bound against `max_l3_payload`.

A receiver ignores the reserved flag bits (2–7) and preserves them: it neither rejects a message for carrying one nor clears it when storing or forwarding the message *(Amended 2026-09-06, #110 residue; FR-012)*.

Integrity is an L2 concern (CRC-16 on trunk frames, SMBus PEC on the module bus); L3 assumes delivered messages are intact. Retries and timeouts are L2 policy with L3 idempotency: all operations below are safe to retry (SET operations are absolute, never relative).

### 3.1 Opcodes — v1 core set

| Opcode | Name | Direction | Purpose |
|---|---|---|---|
| 0x01 | PING | H→N | Liveness; response echoes seq |
| 0x02 | IDENTIFY | H→N | Returns protocol version, module type, descriptor length, descriptor CRC-16. Response: `u8 major, u8 minor, u8 module_type, u16 desc_len, u16 desc_crc` |
| 0x03 | READ_DESC | H→N | Chunked descriptor read: payload = offset (u16), max_len (u8). Response: `u16 offset, u8 len, u8[len] bytes` |
| 0x10 | SELECT_CHANNEL | H→M | payload = channel (u8); response when settled or accepted (see 3.2) |
| 0x11 | SET_BYPASS | H→M | payload = 0/1 |
| 0x12 | SET_PARAM | H→M | payload = param_id (u8), scope (u8: module=0xFF or channel), value (u16 LE, 0–4095) |
| 0x13 | GET_PARAM | H→M | payload = param_id, scope. Response: `u8 param_id, u8 scope, u16 value` |
| 0x14 | GET_STATUS | H→N | Returns status block (see 3.3) |
| 0x15 | GET_EVENT | H→N | Drains one queued event; repeat until empty. Response: `u8 event_type, u8 remaining_count, u8[] detail`; `event_type` 0x00 (NONE) when the queue is empty |
| 0x20 | BP_SLOT_MAP | H→B | Backplane only: occupied slots, presence changes since last poll. Response: `u8 slot_count, bytes occupied [ceil(slot_count/8)], bytes changed [ceil(slot_count/8)]` (R-01, `docs/OPEN-QUESTIONS.md` 2026-09-21). Empty request. |
| 0x21 | BP_POWER | H→B | Backplane only: rail enable/disable per slot, current/PG/fault readback. Payload format not yet defined — opaque in v1 codecs |
| 0x22 | BP_ROUTE | H→B | Backplane only: local routing control (format TBD with routing hardware) — opaque in v1 codecs |
| 0x7F | ERROR | N→H | flags.error set; payload = error code (u8) + optional detail, capped at `limits.error_detail_max` (4 bytes) — a short structured hint, not a general-purpose tail (F2, `docs/OPEN-QUESTIONS.md` #110/#154) |

Error codes (initial): `0x01` unknown opcode, `0x02` bad payload, `0x03` unknown param/channel, `0x04` busy/settling, `0x05` not permitted (e.g. rail not enabled), `0x06` internal fault.

**Response and error flags** *(Amended 2026-12-22, maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 11; #999, #992)*: an ERROR is a node-to-host response and carries flags bit0 (response) **and** bit1 (error); a message with bit1 set and bit0 clear is not a response and is not read as an answer. A response that carries the *request's own* opcode with bit1 set is **malformed**: the host treats it as a failed request with no error code and does not interpret its payload. A response with bit1 set whose opcode is neither `ERROR` nor the request's own is malformed in the same way *(Amended 2026-12-28, maintainer ruling, #1540)*. A response whose opcode is neither `ERROR` nor the request's own is not read as an answer *(Amended 2026-12-28, maintainer ruling, #1566)*.

Responses to SELECT_CHANNEL, SET_BYPASS and SET_PARAM carry an empty payload (acceptance); failures arrive as ERROR. The response layouts above were ruled 2026-08-28 (`docs/OPEN-QUESTIONS.md`) and remain provisional until exercised in the simulator; `protocol/omgp-protocol.yaml` `l3_payloads` is the machine-readable form.

**READ_DESC response rule** *(Amended 2026-09-06, #110 F8)*: a `READ_DESC` response MUST carry the requested `offset`, and MUST be non-empty (`len` ≥ 1) while descriptor bytes remain beyond that offset. A violation of either is a module fault, not a retry condition. The codec cannot check the echoed offset — it never sees the request — so this is a host rule; the host's read budget is in §4.

`BP_SLOT_MAP`'s `occupied`/`changed` bitmaps (R-01, `docs/OPEN-QUESTIONS.md` 2026-09-21):
bit `(i % 8)` of byte `i/8`, LSB first within the byte, corresponds to slot index *i*, `0 <= i < slot_count` (matching
the existing `link/`-side bit convention). `changed` bit *i* set means slot *i*'s occupancy
differs from the backplane's own last-reported state — the backplane's own memory of what it
last told *any* poller, not the host's, advanced the moment the backplane *sends* a response,
not when that response is acknowledged received. That makes `changed` a drain-on-send delta: a
lost response permanently loses that delta on any later, independently-sequenced poll, so
`BP_SLOT_MAP` is `idempotent: false` (R-01 idempotency ruling, `docs/OPEN-QUESTIONS.md`
2026-09-22 — same `GET_EVENT`-style qualifier: replay-safe via L2 seq replay buffer only).
`occupied` stays a trustworthy snapshot on every read; `changed` is a best-effort hint, and
callers must treat it as such rather than as a guaranteed diff. `slot_count` is capped at
`limits.bp_slot_map_max_slots` (232 — the largest count whose two bitmaps still fit
`limits.max_l3_payload`; distinct from `limits.max_slots_per_backplane`, §5's reference-design
capacity, which this wire cap deliberately exceeds); a backplane advertising more is a protocol
violation, refused `OutOfRange` rather than truncated. The host gives node IDs to at most
`limits.max_slots_per_backplane` (16) slots of one backplane; it reports the others and leaves them
unused *(Amended 2026-12-28, maintainer ruling, #1558)*. Bits at index `>= slot_count` within the
last byte of either bitmap (up to 7 per bitmap) are reserved: a backplane SHOULD leave them
clear, and a host MUST ignore their value on receive rather than reject it — matching golden
rule 7's forward-compatibility stance, not asserted as a shape violation (red team, PR #773
round 1, finding 4).

### 3.2 Channel switching semantics

SELECT_CHANNEL responds immediately with `accepted`; the module performs its declared mute/switch/settle sequence (Spec §7). Completion is reported as a CHANNEL_SETTLED event. The host uses the descriptor's declared switching time as its timeout. Rationale: keeps the poll loop non-blocking and makes slow relay-based modules and instant DSP modules uniform.

### 3.3 Status block

```
u8  state          (0=init, 1=ready, 2=settling, 3=fault, 4=disabled)
u8  active_channel
u8  bypass
u8  fault_code     (module-defined, 0 = none)
u16 uptime_s
u8  event_pending  (count of queued events)
```

Tube modules extend this with heater/B+ telemetry via read-only parameters, not a special status format.

**A backplane's `event_pending`** *(Amended 2026-12-22, maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 7; #1116 R1)*: in a backplane's own status block, `event_pending` is a summary count over the modules it bridges for. v1 carries no per-slot attribution, so the host resolves it by draining each discovered module behind a backplane that reports a nonzero count.

### 3.4 Events

Queued on the module, drained by GET_EVENT. v1 event types: NONE (0x00 — returned by GET_EVENT when the queue is empty), CHANNEL_SETTLED (0x01), FAULT_RAISED (0x02), FAULT_CLEARED (0x03), PARAM_CHANGED_LOCALLY (0x04, reserved — modules have no local controls in v1, but the type is allocated so a future hardware-control capability does not break the model), USER_DEFINED (0xF0–0xFF).

CHANNEL_SETTLED's `detail` is `u8 channel, u8 seq` (F9, `docs/OPEN-QUESTIONS.md` #110/#154,
2026-09-06 ruling) — the channel that finished settling and the SELECT_CHANNEL request's own
`seq`, so a host that issued several channel switches in quick succession can match a settled
event to the request that caused it. This layout is a host-side interpretation rule, not a
separate L3 codec: `protocol/omgp-protocol.yaml`'s `GET_EVENT` response keeps a generic
`u8[] detail` tail for every event type (§3.1), and the host reads these two bytes only after
seeing `event_type == CHANNEL_SETTLED`. **Host rule:** accept a CHANNEL_SETTLED event only for
the channel currently outstanding a switch on that node, and cross-check it against the node's
own most recent GET_STATUS `active_channel` before un-muting — a stale or duplicated event for a
channel the host is no longer waiting on MUST NOT be acted on.

**Drain policy** *(Amended 2026-09-06, #110 F6; closes §6 open question 4)*: the host issues at most **K = 1** `GET_EVENT` per node per superframe. §3.1's "repeat until empty" describes how a queue is emptied over successive superframes, not a host loop. Each node has an event-rate budget (events per second over a window; the value is fixed with the host scheduler); a node that exceeds it is no longer drained, is marked `FAULT`, and is reported to L4. `remaining_count` is advisory: a host MUST NOT use it to size a buffer or to bound a loop.

**Unallocated event types** *(Amended 2026-12-20, maintainer ruling)*: codes `0x05`–`0xEF` are unallocated in v1 and held for later versions. A host MAY ignore an event type outside the set above; the v1 codecs refuse it, so such an event does not reach the application. A conforming v1 module never sends one.

## 4. Descriptor format

The descriptor is a read-only TLV blob served by the module, read in chunks via READ_DESC. TLV: `u8 type, u8 len, u8[len] value`. Unknown types MUST be skipped by length — this is the forward-compatibility mechanism. Multi-byte integers little-endian. Strings UTF-8, not NUL-terminated (length-delimited).

Maximum descriptor size v1: 2048 bytes. Chunk size ≤ 28 bytes on the module bus (fits one SMBus block with headers); the trunk may use larger chunks.

**Host admission rules** *(Amended 2026-09-06, #110 F7(4) and F8)*:

- **Referential integrity.** Before admitting a descriptor the host runs a second pass over it and rejects one in which a `PARAM_ENUM` names a `param_id` no `PARAM` declares, or a `PARAM` is scoped to a channel no `CHANNEL.index` declares. This pass is deliberately outside the streaming validator, which is single-pass with O(1) memory and cannot see a cross-record reference.
- **Read budget.** The host has a fixed attempt budget per descriptor read. When it is exhausted the node enters a `descriptor-unreadable` state, is reported, and is not read again until it is physically re-attached: the host performs one full read per physical attach. A `desc_crc` that changes without a re-insertion is itself a fault signal, not a cue to re-read. The budget is `limits.desc_read_attempt_budget` (128 `READ_DESC` requests per read: a full 2048-byte descriptor needs 37 at the largest trunk chunk and 74 at the module-bus chunk size, so 128 leaves margin for retries) *(value ruled 2026-12-20, #1128)*.

### 4.1 Record types

| Type | Name | Value | Req |
|---|---|---|---|
| 0x01 | PROTOCOL | u8 major, u8 minor | ✔ |
| 0x02 | MODULE_TYPE | u8 (enum: Spec §4 classes; an unlisted value is admitted as a generic module, §4.2 *(Amended 2026-12-23, #1369)*) | ✔ |
| 0x03 | NAME | string ≤ 24 | ✔ |
| 0x04 | MANUFACTURER | string ≤ 24 | ✔ |
| 0x05 | MODEL_ID | u16 vendor-scoped, u16 hw rev, u16 fw rev | ✔ |
| 0x06 | SERIAL | string ≤ 16 | – |
| 0x10 | CHANNEL | u8 index, string name | ✔ (≥1) |
| 0x11 | SWITCHING | u8 flags (bit0 mute-required, bit1 seamless), u16 settle_ms (max `limits.switching_settle_ms_max` = 5000) | ✔ |
| 0x20 | PARAM | u8 param_id, u8 scope (0xFF=module, else channel), u8 kind (0=continuous, 1=toggle, 2=enum, 3=momentary, 4=trigger, 5=readonly; an unlisted kind is admitted and exposed raw, §4.2 *(Amended 2026-12-23, #1369)*), u16 default, string name | ✔ per param |
| 0x21 | PARAM_ENUM | u8 param_id, u8 index, string label | for enum params |
| 0x30 | AUDIO | u8 io_flags (mono/stereo in/out), u8 input_mode (0=buffered, 1=PICKUP_SENSITIVE), u16 in_max_mVrms, u16 out_max_mVrms (each max `limits.audio_max_mvrms` = 10000) | ✔ |
| 0x40 | POWER_LV | u16 mA per rail: +15 (max `limits.power_lv_p15_ma_max` = 150), −15 (150), +9 (500), +5 (1000) (3V3_STBY implicit) | ✔ |
| 0x41 | POWER_TUBE | u8 power_class (T1–T4), u8 tubes, u8 sections, u16 heater_nom_mA, u16 heater_max_mA (max `limits.tube_heater_max_ma_ceiling` = 2000), u16 bplus_nom_V (max `limits.tube_bplus_nom_v_max` = 300), u8 bplus_exp_mA, u8 bplus_max_mA (max `limits.tube_bplus_max_ma_ceiling` = 40) | tube modules |
| 0x7E | VENDOR | u16 vendor id, opaque | – |

`CHANNEL.index` and `PARAM.param_id` MUST be unique within one descriptor (F7,
`docs/OPEN-QUESTIONS.md` #110/#154, 2026-09-06 ruling) — a duplicate index or id is rejected
as `DuplicateKey`, one shared status for both keys rather than separate
`DuplicateIndex`/`DuplicateParamId` values (the ruling left this a PR-time choice). Unlike
`DuplicateRecord` (a non-repeated TLV *type* seen twice — CHANNEL and PARAM are both
`repeated: true`, so that check never fires for them), `DuplicateKey` tracks the *value* of
`index`/`param_id` with its own 256-bit bitmap, checked only once the record itself is
already known well-formed. Each is a u8, so at most `limits.max_channels` (256) /
`limits.max_params` (256) distinct records are representable per descriptor — the id width, not
the 2048-byte blob cap, is the binding constraint (a minimum 4-byte CHANNEL record fits 512 in
2048 bytes; a minimum 7-byte PARAM record fits 292).

The numeric bounds above (F7) come from spec §15 (Power Rails), §18/§19 (Tube Power Classes/
Supply Targets — including the v1 40 mA B+ allocation cap) and §9 (Audio Philosophy and Signal
Levels — the highest documented reference figure, ~10 Vrms). `switching_settle_ms_max` has no
spec-stated ceiling; 5 seconds is deliberate headroom over every settle time §7/§21 describe.
Enforced by hand-written range checks in `l3/l3_descriptor.cpp` and
`tools/refimpl/omgp_descriptor.py` (descriptor TLV records are not codegen'd field-by-field the
way `l3_payloads` is) — an out-of-range value on any of these fields is `OutOfRange`.

The descriptor CRC-16 in IDENTIFY lets the host cache descriptors: same MODEL_ID + CRC = skip the read. This makes reinsertion and power-up fast on the slow module bus. The CRC is CRC-16/CCITT-FALSE (the trunk's `crc16_ccitt_false`) computed over the entire descriptor blob exactly as served by READ_DESC (ruled 2026-08-28).

**The cache is a latency optimisation, never a trust boundary** *(Amended 2026-09-06, #110 F3)*: `desc_crc` detects corruption and staleness, not forgery — any module can present another module's `MODEL_ID` and `desc_crc` and inherit its cached descriptor. Nothing power- or safety-relevant is decided from a cache hit: rail approval is re-derived from a descriptor read at this insertion and enforced by the per-slot eFuse (Spec §16). Accepted risk, named: on an open platform any module can impersonate any other at the descriptor level. The hash is deliberately not strengthened, because a stronger hash without a key changes nothing about impersonation.

### 4.2 Versioning policy

- **Major** mismatch: host refuses normal operation, module stays discoverable (IDENTIFY always works) so the host can report "module requires newer host".
- **Minor** ahead of host: host proceeds; unknown TLVs and event types are skipped. Minor versions MUST be purely additive.
- **Unallocated enum codes** *(Amended 2026-12-22, maintainer ruling 2026-12-22, `docs/OPEN-QUESTIONS.md` "Maintainer rulings on the f3-core backlog", item 16; #1341)*: a `MODULE_TYPE` value (in the descriptor or in IDENTIFY's `module_type`) or a `PARAM.kind` value this host does not know is **not** a fault. The IDENTIFY response stays readable and the descriptor is admitted. A module of unknown type is handled as a generic module; a parameter of unknown kind is exposed to the application with its raw `kind` code and given no kind-specific behaviour. Every other admission check still applies.
- New required behaviour = new major. Expected to be rare; the TLV skip rule carries most evolution.

## 5. What the SDK hides

`module.begin()` owns: I2C peripheral setup, address from SLOT_ID pins, descriptor assembly from `addChannel`/`addParameter` calls, IDENTIFY/READ_DESC service, PEC, event queue, status block, and the mute/settle handshake around the `onChannelChange` callback. A module author touches only the Spec §31 API.

## 6. Open questions (to be settled in the simulator)

1. Does BP_ROUTE belong at L3 or should routing be a normal parameter set on a Routing module class? (Leaning: normal parameters — fewer special cases.)
2. Bulk parameter set for preset recall (one message, many params) — needed for recall speed on the module bus? Measure in simulation first.
3. Firmware update opcodes — explicitly out of scope for draft 0.1; chunked-write design sketch needed before the opcode space fills up. Reserve 0x60–0x6F now.
4. Should GET_EVENT drain multiple events per call? Decide from poll-loop latency in simulation. *(Ruled 2026-09-06, #110 F6: no — one event per call, and at most one call per node per superframe; §3.4.)*
5. PARAM name strings inflate descriptors on parameter-heavy DSP modules — is 2048 bytes enough? Check against a worst-case virtual module.
