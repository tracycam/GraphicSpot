# GraphicSpot v0.1 — Architecture & Wire Protocol Specification

## 1. Design Goals

GraphicSpot (`gsp`) is a freestanding C99, zero-allocation, display-list graphics core and compositor built around four invariants:

1. **Pixel-Format Agnostic Applications**: Applications and widget libraries emit only logical coordinates (`Q12.4`) and standard `0xAARRGGBB` colors. They never know or depend on whether the output is `ARGB8888`, `RGB565`, planar subsampled `Y6+UV44+A2`, 1-bit OLED, or 1080p/4K OpenGL/Cairo.
2. **Zero Intermediate Full-Frame `ARGB8888` Tax**: Embedded software backends convert `0xAARRGGBB` to native pixel representation once per draw command and rasterize directly into the native framebuffer via `gsp_target_ops_t`.
3. **One Self-Contained Binary Bytecode (Local == Remote)**: Display lists contain zero pointers, are 4-byte aligned, little-endian, and O(1) bounds-validatable across hardware privilege boundaries (e.g. RISC-V PMP / ARM MPU) or untrusted wire links.
4. **Zero-Byte-Change Remote GPU Offload**: Switching from local embedded rendering to remote high-resolution rendering requires zero changes to application code—only swapping the compositor's active `gsp_backend_t` from a local rasterizer to `gsp_remote_tx`.

---

## 2. Coordinate & Color Model

- **Logical Canvas**: Each scene declares a logical size `(canvas_w, canvas_h)` (e.g., `512 × 288`).
- **Fixed-Point Coordinates (`gsp_fx_t`)**: Signed `int16_t` in **`Q12.4`** format (`1/16` logical pixel resolution, range `[-2048.0, +2047.9375]`).
  - `GSP_PX(x)` converts integer pixel `x` to `Q12.4` (`(int16_t)((x) << 4)`).
  - Backends scale logical `Q12.4` smoothly to arbitrary physical display resolutions (e.g., `512×288 → 1920×1080` at `3.75×`).
- **Color (`gsp_color_t`)**: `uint32_t` packed as `0xAARRGGBB` (straight / non-premultiplied alpha).
- **Angles**: Signed `int16_t` **decidegrees** (`0.1°` units). `0` = `+X` (3 o'clock), increasing clockwise in Y-down screen space. `|sweep| >= 3600` denotes a full 360° circle/ring.

---

## 3. Display List Bytecode (8 Orthogonal Opcodes)

Every command starts with a 4-byte header (`gsp_cmd_hdr_t`):

| Offset | Type | Field | Description |
|---:|---|---|---|
| 0 | `uint8_t` | `op` | Opcode `1..8` (`gsp_op_t`) |
| 1 | `uint8_t` | `flags` | Opcode-specific bit flags |
| 2 | `uint16_t` | `size` | Total byte length of command (multiple of 4, `>= 4`) |

Decoders MUST reject any command where `(size & 3) != 0`, `size < min_size(op)`, or `offset + size > dl_len`. Unknown opcodes with valid aligned `size` MUST be skipped cleanly for forward compatibility.

### Opcode Summary

| Op | Name | Base Size | Optional Ext / Var Payload | Purpose |
|---:|---|---:|---|---|
| `0x01` | `GSP_OP_STATE` | 16 B | — | Clip rect (`px`), translation offset `(tx, ty)` (`Q12.4`), blend mode (`OVER`/`COPY`/`ADD`), state reset |
| `0x02` | `GSP_OP_RRECT` | 24 B | +4 B (`fill_col2` if gradient) | Rect, rounded rect, pill, stroked card, H/V 2-color gradient |
| `0x03` | `GSP_OP_ARC` | 20 B | — | Filled circle, ring, pie sector, progress arc gauge (optional round caps) |
| `0x04` | `GSP_OP_POLY` | 12 B | +8 B (`halo_col, halo_w`) + `4*N` B pts | Line (`N=2`), polyline, sparkline, closed polygon, optional HUD halo outline |
| `0x05` | `GSP_OP_TRIS` | 12 B | `4*N` B (`pt`) or `8*N` B (`vtx`) | Arbitrary filled geometry (`LIST`/`STRIP`/`FAN`), flat or per-vertex Gouraud color |
| `0x06` | `GSP_OP_TEXT` | 16 B | +4 B (`outline_col`) + `align4(len)` UTF-8 | Deterministic-metric text with H/V alignment & optional dark halo outline |
| `0x07` | `GSP_OP_BLIT` | 20 B | +8 B (`src_x,y,w,h`) | Registered texture/icon/sprite-atlas draw with optional color tint |
| `0x08` | `GSP_OP_CALL` | 12 B | — | Invoke cached static sub-Display-List `dl_id` at `(dx, dy)` (max recursion depth = 2) |

---

## 4. Compositor & Resource Model (`gsp_wm`)

- **Surfaces**: Up to `GSP_MAX_SURFACES` (default 8) independent Z-ordered layers (`surface_id`, `z_order`, `visible`, bounds, current DL buffer, dirty flag).
- **Cached Sub-DLs (`dl_id`)**: Versioned (`uint16_t ver`) static geometry blocks referenced via `GSP_OP_CALL`. Eliminates re-transmitting unchanging UI chrome over remote links.
- **Textures (`tex_id`)**: Versioned (`uint16_t ver`) pixel buffers in `GSP_TEX_ARGB8888` or `GSP_TEX_A8` (alpha mask tinted by `tint_col`).
- **Fonts (`font_id`)**: Built-in deterministic-metric fonts (`0 = 5×7 OSD`, `1 = 8×12 UI`, `2 = 12×16 Bold`) plus optional custom bitmap fonts. Remote HiDPI backends map `font_id` to scalable vector fonts matching the same logical cell/line height.

---

## 5. Remote GPU Wire Protocol (`gsp_remote`)

All packets begin with a 16-byte little-endian `gsp_pkt_hdr_t`:

```
[0..3]   magic       = 0x01505347 ("GSP\x01")
[4]      msg_type    = SURFACE_CFG(1) | SURFACE_DL(2) | CACHE_DL(3) | TEX_DEF(4) | FRAME_SYNC(5) | RES_NACK(6)
[5]      flags       = bit 0: KEYFRAME
[6..7]   seq         = monotonic u16 sequence
[8..9]   payload_len = bytes following header
[10..11] crc16       = CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over header(crc16=0) + payload
[12..15] frame_id    = logical frame counter for atomic multi-surface commit
```

### MTU Chunking & Loss Recovery

- `SURFACE_DL`, `CACHE_DL`, and `TEX_DEF` carry `(total_len, offset)` so large payloads automatically fragment to any link MTU (e.g., 128 B UART/radio up to 64 KB UDP).
- **Bidirectional links**: When `gsp_remote_rx` encounters an unknown `dl_id` or `tex_id` (e.g., mid-stream reconnect or dropped packet), it emits a 4-byte `GSP_MSG_RES_NACK`.
- **Unidirectional links (e.g., radio downlink / VBI)**: `gsp_remote_tx` supports automatic round-robin resource carouseling (`carousel_period` frames) so any receiver joins and recovers all static chrome/textures automatically with zero backchannel.
