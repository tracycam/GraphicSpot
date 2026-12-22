# GraphicSpot v0.3 — Core IR, Unified Scene & Wire ABI Specification

See [docs/MODEL.md](MODEL.md) for the formal temporal, snapshot, and distributed consistency theory.

## 1. Module Boundaries (Pure C99/C11, 0 External Dependencies)

| Library | Responsibility | Knows Nothing About |
|---|---|---|
| `libgsp_core` | Q12.4 isotropic coords, sRGB `0xAARRGGBB`, 8-op IR + canonical `gsp_dl_iter_t`, encoder, unified `gsp_scene_t` (layers + DL/TEX objects + snapshot closure), `gsp_driver_t`, `gsp_drv_tee_t` | Pixel formats, framebuffers, font bitmaps, sockets, OS, heap |
| `libgsp_wire_tx` / `libgsp_wire_rx` | 3-message (`OBJ`/`COMMIT`/`NACK`) serializable Wire ABI, streaming CRC-16/CCITT, MTU chunking + resume offset, caller-owned TX buffer & RX Arena, strict atomic monotonic commit | Display-List opcodes, rasterization, pixel formats, sockets |
| `libgsp_sw` | ONE Reference CPU Implementation (`0 __divdi3`, `0 soft-float`), physical `viewport` rect (default isotropic centered `FIT`), 4-fn `gsp_sink_t`, unified `MONO1`/`A4`/`SDF8` UTF-8 `gsp_font_prov_t`, reference `ARGB8888` sink | Hardware-specific sinks, GPUs, network transports |

## 2. Display-List Bytecode (8 Opcodes, 4-Byte Aligned, Little-Endian)

Common 4-byte header: `{ uint8_t op; uint8_t flags; uint16_t size; }`.

| Op | Name | Base Size | Optional Ext / Var Payload | Notes |
|---:|---|---:|---|---|
| `0x01` | `GSP_OP_STATE` | 16 B | — | Relative to active `OP_CALL` scope `(base_tx, base_ty, base_clip)` |
| `0x02` | `GSP_OP_RRECT` | 24 B | +4 B (`fill_col2` if gradient) | Rect, rounded rect, border, H/V gradient |
| `0x03` | `GSP_OP_ARC` | 20 B | — | Circle, ring, sector, arc gauge (optional round cap), `0.1°` CW from `+X` |
| `0x04` | `GSP_OP_POLY` | 12 B | +8 B (`halo`) + `4*N` B pts | Line (`N=2`), polyline, closed polygon, optional HUD halo |
| `0x05` | `GSP_OP_TRIS` | 12 B | `4*N` B (`pt`) or `8*N` B (`vtx`) | `LIST`/`STRIP`/`FAN`, flat or per-vertex Gouraud color |
| `0x06` | `GSP_OP_TEXT` | 20 B | +4 B (`outline_col`) + `align4(len)` UTF-8 | Logical `size_q4` + semantic `font_id` + anchor alignment |
| `0x07` | `GSP_OP_BLIT` | 20 B | +8 B (`src_rect`) | Registered `GSP_OBJ_TEX` asset with optional tint & atlas crop |
| `0x08` | `GSP_OP_CALL` | 12 B | — | Pushes child scope `(cur_tx + dx, cur_ty + dy, cur_clip)`, max depth = 2 |

## 3. Wire Packet Layout (`GSP\x01`, `0x01505347`)

- **Header (`gsp_pkt_hdr_t`, 16 B)**: `magic(4) | msg_type(1) | flags(1) | payload_len(2) | epoch(4) | crc16(2) | rsv(2)`
- **`GSP_MSG_OBJ (1)`**: `gsp_msg_obj_t (20 B)` (`kind, fmt, id, ver, w, h, total_len, offset`) + chunk bytes
- **`GSP_MSG_COMMIT (2)`**: `gsp_msg_commit_t (16 B)` (`frame_id, canvas_w, canvas_h, clear_col, layer_count, ref_count`) + `layer_count × gsp_commit_layer_t (16 B)` + `ref_count × gsp_obj_ref_t (8 B)`
- **`GSP_MSG_NACK (3)`**: `gsp_msg_nack_t (12 B)` (`kind, rsv, id, want_ver, resume_off`)
