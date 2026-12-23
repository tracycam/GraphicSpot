# GraphicSpot (`gsp`)

**A pure, zero-allocation, device-independent, serializable, replayable graphics scene ABI, wire protocol, and single reference CPU implementation.**

```
              App / UI / KMOD  (#include <gsp/gsp.h> ONLY)
              ┌────────────────────────────────────────────┐
              │  Logical Q12.4 + sRGB 0xAARRGGBB           │
              │  Semantic UTF-8 text (font_id + size_q4)   │
              │  Layers + Unified Objects (DL | TEX)       │
              └─────────────────────┬──────────────────────┘
                                    ▼
┌─────────────────────────────────────────────────────────────────────────┐
│                    GraphicSpot Library (0 external deps)                │
│                                                                         │
│  [1] gsp_core   : 8-op IR + canonical gsp_dl_iter_t + encoder +         │
│                   Temporal Snapshot Scene S(epoch, t) + exact object    │
│                   closure + 3-method gsp_driver_t + gsp_drv_tee_t       │
│  [2] gsp_wire   : 3-message Wire ABI (OBJ / COMMIT / NACK + resume_off) │
│                   CRC16 + MTU chunking + caller TX buf & RX Arena       │
│                   Monotonic (epoch, t), anti-chimera, zero IR coupling  │
│  [3] gsp_sw     : ONE Reference CPU Implementation (0 __divdi3) ->      │
│                   4-fn gsp_sink_t + MONO1/A4/SDF8 gsp_font_prov_t       │
└───────────────────────────────────┬─────────────────────────────────────┘
                                    │  Strict boundary (outside library!)
        ┌───────────────────────────┼───────────────────────────┐
        ▼                           ▼                           ▼
  Platform Pixel Sinks       Platform GPU Consumers      Platform Transports
  (RGB565 / 1-bit OLED /     (Cairo / GLES3 / Vulkan /   (UDP / UART / BLE /
   Y6+UV44+A2 / E-Ink)        DMA2D / Canvas2D)           SPI / VBI / .gsprec)
```

## Core Temporal & Consistency Invariant (v0.3)

> **A receiver may skip arbitrarily many frames, but every frame it displays MUST equal a complete scene snapshot that genuinely existed on the sender, and logical time may only move forward.**

Distilled from first principles into **3 irreducible primitives + 3 wire messages** (see [docs/MODEL.md](docs/MODEL.md)):

1. **Single Monotonic Timeline `(epoch, t)`**: `uint32_t epoch` (session/boot lifetime) + `uint32_t t = 1, 2, 3, ...` (sole logical clock, > 2.7 years at 50 Hz).
2. **Unified Immutable Object Identity `(epoch, kind, id, ver)`**: `GSP_OBJ_DL` (layer roots & `OP_CALL` sub-lists) and `GSP_OBJ_TEX` (`OP_BLIT` textures) share one model where `ver` equals birth timestamp `t` (zero ABA, forward-only version gate).
3. **Self-Contained Snapshot `S(epoch, t)`**: `gsp_scene_present()` seals visible `layers[]` plus the exact transitive closure `refs[]` of `(kind, id, ver)`. Draft mutations never leak onto the wire early; destruction is purely declarative (zero delete packets).
4. **3 Wire Messages Only**: `GSP_MSG_OBJ` (chunked immutable object transport into dedicated staging + O(1) pointer swap), `GSP_MSG_COMMIT` (atomic snapshot commit evaluated in O(K) with zero Display-List opcode coupling), and `GSP_MSG_NACK` (chunk-resume `resume_off` + `GSP_OBJ_COMMIT` idle recovery via `gsp_wire_rx_tick`).

## Design Principles

- **Core Knows Nothing About Hardware**: `gsp_core` contains zero pixel formats, zero framebuffers, zero font bitmaps, zero OS/socket/timer code, and zero heap allocations.
- **Single Canonical Command Walker**: `gsp_dl_iter_t` validates and unpacks all 8 opcodes once; validators, snapshot closure, CPU reference, and external GPU backends share the exact same decoder.
- **Resolution-Independent Typography**: `OP_TEXT` carries UTF-8 text, semantic `font_id` (`UI / MONO / HUD_BOLD / COMPACT` or custom), logical `size_q4`, and anchor alignment. `gsp_sw` accepts `MONO1`, `A4`, and `SDF8` glyphs via `gsp_font_prov_t`.
- **One Reference CPU Implementation**: `gsp_sw` serves both as the specification's golden reference and as a ready-to-use fallback for GPU-less MCUs—pure fixed-point/integer math with zero `__divdi3` / soft-float on 32-bit targets.
- **No Platform Zoo in `src/`**: Hardware pixel sinks (`RGB565`, `mono1` OLED, `Y6+UV44+A2`) and PC vector/window backends (`Cairo`, `X11`) live strictly in `examples/adapters/`.

## Measured Footprint (v0.3, `-Os -Wall -Wextra -Werror`)

Zero `malloc`, zero `libm`, zero soft-float, zero `__divdi3`/`__udivdi3`, zero static `.data`/`.bss`:

| Module | Files | RV32IMFC (`riscv-wch-elf-gcc`) | ARM Cortex-M4 (`arm-none-eabi-gcc`) |
|---|---|---:|---:|
| **Core ABI** (`libgsp_core`) | `gsp_ir` + `gsp_enc` + `gsp_scene` | **6,118 B** (`gsp_enc` alone: `2,396 B`) | **5,144 B** |
| **Wire TX** (`libgsp_wire_tx`) | `gsp_crc16` + `gsp_wire_tx` (max stack `144 B`) | **2,042 B** | **1,880 B** |
| **Wire RX** (`libgsp_wire_rx`) | `gsp_crc16` + `gsp_wire_rx` (max stack `144 B`) | **3,260 B** | **2,730 B** |
| **Reference CPU** (`libgsp_sw`) | `gsp_sw_rast` (MONO1/A4/SDF8 + FIT viewport) + `gsp_font_ref` | **11,931 B** | **10,515 B** |
| **Total (entire library)** | **8 `.c` files** | **23,221 B** | **20,169 B** |

## Quickstart

```bash
make test    # Build pure library modules and run 69-check temporal & rendering test suite
make demo    # Run unmodified fpv_hud_app.o across RGB565, 1-bit OLED, 2x SW & Tee(H415 + Remote 1080p)
make size    # Inspect compiled object footprint
```

### Live UDP Remote GPU Stream (with Seamless Reboot Epoch Switch)

Terminal 1 (Ground Station receiver):
```bash
./build/demo_udp_viewer --port 7239 --width 1280 --height 720
```

Terminal 2 (Minimal TX-only sender — links only `gsp_core + gsp_wire_tx`, 0 rasterizer):
```bash
./build/demo_udp_tx 127.0.0.1 7239
```

## Documentation

- **Temporal, Snapshot & Consistency Model**: [docs/MODEL.md](docs/MODEL.md)
- **IR, Scene & Wire ABI Specification**: [docs/SPEC_v0.3.md](docs/SPEC_v0.3.md)

## License

MIT + NO CLAUDE License (`MITNC-1.0`, SPDX: `LicenseRef-MITNC-1.0`) — see [LICENSE](LICENSE).
