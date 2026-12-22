# GraphicSpot Temporal, Snapshot & Consistency Model (v0.3)

## 1. Positioning

GraphicSpot defines a **device-independent, serializable, replayable graphics scene representation**.
- **IR (`gsp/ir.h`)** defines *what* to draw (8 orthogonal geometric/typography opcodes).
- **Scene (`gsp/scene.h`)** defines *what exists at logical instant `t`* (layers + versioned immutable objects).
- **Wire (`gsp/wire.h`)** distributes snapshots across independent timelines (MCU ↔ Ground Station, IPC, `.gsprec` flight replay).
- **CPU Rasterizer (`gsp/sw.h`)** is the specification's reference consumer; hardware GPUs are external consumers.

---

## 2. The Core Invariant

> **A receiver may skip arbitrarily many frames, but every frame it displays MUST equal a complete scene snapshot that genuinely existed on the sender, and logical time may only move forward.**

---

## 3. Three Irreducible Primitives

### 3.1 Single Monotonic Timeline: `(epoch, t)`
- `epoch` (`uint32_t`, non-zero): identifies one sender session/boot lifetime.
- `t` (`uint32_t`, `1, 2, 3, ...`): the **sole logical clock** within an epoch, incremented strictly by `+1` on each `gsp_scene_present()`. (`t = 0` is reserved for "uncommitted / empty".)
- At 50 Hz, `uint32_t t` runs continuously for > 2.7 years without wraparound.

### 3.2 Unified Immutable Object Identity: `(epoch, kind, id, ver)`
- All binary scene assets share ONE uniform object model:
  - `GSP_OBJ_DL (1)`: Display-List bytecode (used both as layer roots and `OP_CALL` sub-lists).
  - `GSP_OBJ_TEX (2)`: Pixel/alpha texture asset (referenced by `OP_BLIT`).
- `id` is only a mutable slot handle. Logically, **`(epoch, kind, id, ver)`** is an immutable value whose `ver` equals the exact birth timestamp `t` at which it was committed (`ver == t` for newly created/modified objects; `ver < t` for unchanged objects).
- **Consequences**:
  - Overwriting or destroying and recreating the same `id` always produces a strictly greater `ver' = t' > ver`, making ABA aliasing impossible.
  - Receiver object slots obey a **forward-only version invariant**: within an epoch, a slot holding `ver` never accepts any delayed packet with `pkt.ver <= slot.ver`.
  - Delta detection requires no separate version counters: an object changed on frame `t` iff `obj.ver == t`.

### 3.3 Self-Contained Scene Snapshot: `S(epoch, t)`
`gsp_scene_present()` is the single atomic observation point on the sender's timeline. Draft mutations made between `present(t-1)` and `present(t)` remain strictly local and are never leaked onto the wire early.

```
S(epoch, t) = {
    viewport : (canvas_w, canvas_h, clear_col),
    layers   : [ (layer_id, dl_id, z_order, bounds) ... ],   // visible topology
    objects  : [ (kind, id, ver) ... ]                       // exact transitive closure (ver <= t)
}
```

- `layers[]` declares which layers are visible, their Z-order, placement bounds, and bound `dl_id`.
- `objects[]` explicitly enumerates every `(kind, id, ver)` reachable from `layers[]` (layer root DLs + recursive `OP_CALL` sub-DLs + `OP_BLIT` textures).
- **Layer / resource destruction** is purely declarative: anything absent from `S(epoch, t)` is pruned on commit with zero delete/tombstone packets.

---

## 4. Wire Distribution Contract (3 Messages Only)

Transport and commit are completely decoupled into three irreducible messages (`magic = "GSP\x01"`, 16-byte header carrying `epoch` + CRC-16/CCITT):

1. **`OBJ (1)`** — `{ kind, fmt, id, ver, w, h, total_len, offset, bytes[] }`
   - Transports immutable objects (chunked to any MTU `>= 64 B`, retryable, out-of-order safe).
   - Receiver writes strictly into dedicated staging buffers and performs an O(1) pointer swap into the object pool only after contiguous completion, bytecode validation (for `DL`), and `ver > slot.ver`. Live committed buffers are never mutated in-place.
2. **`COMMIT (2)`** — `{ frame_id, canvas_w, canvas_h, clear_col, layers[], objects[] }`
   - Declares complete snapshot `S(epoch, t)`.
   - Receiver never parses Display-List opcodes to check commit readiness; it evaluates `objects[]` directly in O(K).
3. **`NACK (3)`** — `{ kind, id, want_ver, resume_off }`
   - Requests missing `(kind, id, want_ver)` starting at `resume_off` (zero-overhead chunk resume when staging holds a partial prefix of `(id, want_ver)`).
   - Special pseudo-kind `GSP_OBJ_COMMIT` requests the sender's latest `COMMIT` (self-heals lost final `COMMIT` on idle event-driven UIs).

---

## 5. Receiver Commit State Machine

Let receiver state be `(epoch, prev_epoch, committed_t, pending)`.

1. **Epoch Gate**:
   - On `COMMIT` with `pkt.epoch != rx.epoch`:
     - If `pkt.epoch == rx.prev_epoch`, discard (blocks delayed ghost packets from a just-departed epoch).
     - Otherwise transition `prev_epoch = epoch; epoch = pkt.epoch; committed_t = 0`, clear pending & object pool (preserving Arena buffer pointers).
   - On `OBJ` with `pkt.epoch != rx.epoch`: if `rx.epoch == 0` adopt `pkt.epoch`; else discard until a `COMMIT` authorizes an epoch switch.
2. **Forward Time Gate**:
   - Discard any `COMMIT` with `t <= committed_t` or `(pending.valid && t <= pending.t)`.
   - Otherwise replace `pending = S(epoch, t)` (newer snapshots supersede incomplete older ones—zero head-of-line blocking).
3. **Atomic Commit Condition**:
   `pending = S(epoch, t)` commits (`frame_ready = true`) **if and only if** for every `(k, id, v) ∈ S.objects`:
   - `pool[k, id].complete && pool[k, id].ver == v`.
   - If any object has `pool[k, id].ver > v`, a newer snapshot has already superseded that slot: **cancel `pending` cleanly** (skipping the obsolete snapshot rather than rendering a chimera).
   - If any object is missing or has `pool[k, id].ver < v`, retain the previously displayed frame untouched (`frame_ready = false`) and emit `NACK(k, id, v, resume_off)`.
4. **Idle Lost-COMMIT & Lost-NACK Recovery (`gsp_wire_rx_tick`)**:
   - The core library holds no wall-clock timer. When the transport loop observes an idle timeout and invokes `gsp_wire_rx_tick(rx)`:
     - If `pending.valid`, re-emit `NACK(k, id, v, resume_off)` for any still-missing objects (recovers lost NACKs or lost retransmissions).
     - If a completed object exists with `max_obj_ver > committed_t` (and `max_obj_ver > pending.t` when pending), emit `NACK(GSP_OBJ_COMMIT, 0, max_obj_ver, 0)` so idle event-driven scenes converge even if the final `COMMIT` dropped, with zero spurious NACKs during normal delivery.

---

## 6. Deterministic Replay

Recording Wire packets with timestamps (`[ts_ms, pkt_len, pkt]`) yields a compact `.gsprec` flight log. Replaying into `gsp_wire_rx` obeys the exact same invariant: seeking or dropping frames never produces torn or chimera scenes.
