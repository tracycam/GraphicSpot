# GraphicSpot v0.2 — Pure Core ABI, Wire Protocol & Reference CPU Spec

## 1. Architectural Boundary

GraphicSpot (`gsp`) separates **what to draw** from **how/where it is rendered** into strictly two library responsibilities plus external platform adapters:

1. **Standard Serializable Binary ABI (`gsp_core` + `gsp_wire`)**:
   - Pure freestanding C99/C11, zero heap, zero `libm`, zero pixel formats, zero font bitmaps, zero hardware assumptions.
   - Logical isotropic coordinates (`Q12.4`), device-independent sRGB intent color (`0xAARRGGBB`), semantic typography (`font_id` + logical `size_q4` + anchor alignment), and 8 orthogonal pointer-free 4-byte-aligned opcodes.
   - One canonical command walker (`gsp_dl_iter_t`) shared by validators, local engines, GPU shaders, and wire receivers.
   - Standardized packet framing (`GSP\x01`), streaming CRC-16/CCITT, arbitrary MTU chunking, user-supplied RX Arena, and `FRAME_SYNC` per-surface `gen` consistency NACKs.
2. **One Reference CPU Implementation (`gsp_sw`)**:
   - Pure fixed-point/integer analytical SDF + scanline triangle engine (`0 __divdi3`, `0 soft-float`).
   - Serves both as the **Golden Reference** for the specification and as a lightweight fallback renderer for GPU-less MCUs.
   - Emits coverage to a 4-function abstract `gsp_sink_t` and consumes glyphs via a unified `gsp_font_prov_t` supporting `MONO1` (1-bit), `A4` (4-bit AA), and `SDF8` (8-bit scalable distance field).
   - Ships only a standard `ARGB8888` reference sink and a 665 B reference ASCII fallback font.
3. **Outside GraphicSpot (Platform / BSP / Consumer Adapters)**:
   - Specific pixel formats (`RGB565`, `1-bit OLED`, `Y6+UV44+A2`), hardware GPUs (`Cairo`, `GLES3`, `Vulkan`, `DMA2D`), and transports (`UDP`, `UART`, `BLE`, `VBI`, `PMP syscall`) belong to the integrating platform—not inside GraphicSpot's core library.

---

## 2. Coordinate, Color & Typography Model

- **Logical Isotropic Space**: Scene declares `(vw, vh)` in logical units; coordinates are signed `int16_t` **`Q12.4`** (`1/16` logical unit, range `[-2048.0, +2047.9375]`). `1` unit in X equals `1` unit in Y regardless of display aspect ratio.
- **Intent Color**: `uint32_t` straight-alpha sRGB `0xAARRGGBB`. Quantization, dithering, chroma subsampling, or linear conversion happens exclusively in the platform sink or GPU shader.
- **Typography**: `OP_TEXT` carries UTF-8 bytes, semantic `font_id` (`0=UI`, `1=MONO`, `2=HUD_BOLD`, `3=COMPACT`, `4..N=custom`), logical height `size_q4`, and anchor alignment (`LEFT/CENTER/RIGHT × TOP/MIDDLE/BOTTOM`).

---

## 3. Display-List Bytecode (8 Opcodes, 4-Byte Aligned, Little-Endian)

Common 4-byte header: `{ uint8_t op; uint8_t flags; uint16_t size; }`.

| Op | Name | Base Size | Optional Ext / Var Payload | Notes |
|---:|---|---:|---|---|
| `0x01` | `GSP_OP_STATE` | 16 B | — | Relative to active `OP_CALL` frame `(base_tx, base_ty, base_clip)` |
| `0x02` | `GSP_OP_RRECT` | 24 B | +4 B (`fill_col2` if gradient) | Rect, rounded rect, border, H/V gradient |
| `0x03` | `GSP_OP_ARC` | 20 B | — | Circle, ring, sector, arc gauge (optional round cap), angles in `0.1°` CW from `+X` |
| `0x04` | `GSP_OP_POLY` | 12 B | +8 B (`halo`) + `4*N` B pts | Line (`N=2`), polyline, closed polygon, optional HUD halo |
| `0x05` | `GSP_OP_TRIS` | 12 B | `4*N` B (`pt`) or `8*N` B (`vtx`) | `LIST`/`STRIP`/`FAN`, flat or per-vertex Gouraud color |
| `0x06` | `GSP_OP_TEXT` | 20 B | +4 B (`outline_col`) + `align4(len)` UTF-8 | Logical `size_q4` + semantic `font_id` + anchor alignment |
| `0x07` | `GSP_OP_BLIT` | 20 B | +8 B (`src_rect`) | Registered asset (`ARGB8888` / `A8`) with optional tint & atlas crop |
| `0x08` | `GSP_OP_CALL` | 12 B | — | Pushes child scope `(cur_tx + dx, cur_ty + dy, cur_clip)`, max depth = 2 |

### Hierarchical Scope Invariant (`OP_CALL` + `OP_STATE`)

Every backend MUST implement the identical scope rule:
- Root surface scope: `base = (0, 0)`, `base_clip = surf.bounds`.
- `OP_CALL(dl_id, dx, dy)` pushes child scope: `child.base = (cur_tx + dx, cur_ty + dy)`, `child.base_clip = cur_clip`.
- `OP_STATE(clip, tx, ty, blend)` sets `cur_tx = scope.base_tx + tx`, `cur_ty = scope.base_ty + ty`, and `cur_clip = intersect(scope.base_clip, clip_shifted_by_scope_base)`.
- `OP_STATE(RESET)` restores `scope.base` and `scope.base_clip`—never escaping the parent scope.

---

## 4. Standardized Wire Protocol (`GSP\x01`, `0x01505347`, 5 Message Types)

16-byte header (`gsp_pkt_hdr_t`):
`magic(4) | msg_type(1) | flags(1) | seq(2) | payload_len(2) | crc16(2) | frame_id(4)`.

- `SURFACE_DL (1)`, `CACHE_DL (2)`, `TEX_DEF (3)`: chunked via `(total_len, offset)` for any MTU (`>= 64 B`). RX writes strictly into dedicated staging buffers and pointer-swaps O(1) only upon contiguous completion and validation—live committed scene buffers are never mutated in-place.
- `FRAME_SYNC (4)`: **authoritative declarative scene manifest**. Carries `(canvas_w, canvas_h, clear_col, surface_count)` followed by `surface_count × { surface_id, gen, z_order, rsv, x, y, w, h }` (16 B/surface). There is no separate `SURFACE_CFG` packet to lose or race:
  - Destroyed/hidden surfaces are absent from `FRAME_SYNC` and immediately pruned on the next commit (zero ghosts, zero slot leaks).
  - Scene-wide monotonic `gen` eliminates destroy/recreate ABA version aliasing.
  - RX presents (`out_frame_ready = true`) **strictly atomically** only when every visible surface matches `gen` and all referenced `OP_CALL` caches and `OP_BLIT` textures exist; otherwise RX emits `RES_NACK`, retains the previous complete frame untouched, and auto-commits as soon as delayed retransmissions complete.
- `RES_NACK (5)`: `{ uint8_t res_kind; uint8_t rsv; uint16_t res_id; }` for `CACHE_DL`, `TEX`, or `SURFACE_DL`.
