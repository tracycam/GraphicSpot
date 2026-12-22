# GraphicSpot (`gsp`)

**A pure, zero-allocation display-list graphics ABI, serializable wire protocol, and single reference CPU implementation—completely decoupled from hardware capabilities, resolutions, color spaces, and GPUs.**

```
              App / UI / KMOD  (#include <gsp/gsp.h> ONLY)
              ┌────────────────────────────────────────────┐
              │  Logical Q12.4 + sRGB 0xAARRGGBB           │
              │  Semantic UTF-8 text (font_id + size_q4)   │
              └─────────────────────┬──────────────────────┘
                                    ▼
┌─────────────────────────────────────────────────────────────────────────┐
│                    GraphicSpot Library (0 external deps)                │
│                                                                         │
│  [1] gsp_core   : 8-op IR + canonical gsp_dl_iter_t + encoder +         │
│                   Scene/Dirty/Tee + gsp_driver_t                        │
│  [2] gsp_wire   : CRC16 + MTU chunking + FRAME_SYNC surface gen sync +  │
│                   user-supplied RX Arena (TX & RX cleanly decoupled)    │
│  [3] gsp_sw     : ONE Reference CPU Implementation (0 __divdi3) ->      │
│                   4-fn gsp_sink_t + MONO1/A4/SDF8 gsp_font_prov_t       │
└───────────────────────────────────┬─────────────────────────────────────┘
                                    │  Strict boundary (outside library!)
        ┌───────────────────────────┼───────────────────────────┐
        ▼                           ▼                           ▼
  Platform Pixel Sinks       Platform GPU Consumers      Platform Transports
  (RGB565 / 1-bit OLED /     (Cairo / GLES3 / Vulkan /   (UDP / UART / BLE /
   Y6+UV44+A2 / E-Ink)        DMA2D / Canvas2D)           SPI / VBI / PMP)
```

## Design Principles

- **Core Knows Nothing About Hardware**: `gsp_core` contains zero pixel formats, zero framebuffers, zero font bitmaps, zero OS/socket code, and zero heap allocations.
- **Single Canonical Command Walker**: `gsp_dl_iter_t` validates and unpacks all 8 opcodes once; validators, CPU reference, wire RX, and external GPU backends all share the exact same decoder.
- **Resolution-Independent Typography**: `OP_TEXT` carries UTF-8 text, semantic `font_id` (`UI / MONO / HUD_BOLD / COMPACT` or custom), logical `size_q4`, and anchor alignment. `gsp_sw` accepts `MONO1` (1-bit), `A4` (4-bit AA), and `SDF8` (scalable signed distance field with free halo outline) glyphs via `gsp_font_prov_t`.
- **One Reference CPU Implementation**: `gsp_sw` serves both as the specification's golden reference and as a ready-to-use fallback for GPU-less MCUs—pure fixed-point/integer math with zero `__divdi3` / soft-float on 32-bit targets.
- **No Platform Zoo in `src/`**: Hardware-specific pixel sinks (`RGB565`, `mono1` OLED, `Y6+UV44+A2`) and PC vector/window backends (`Cairo`, `X11`) live strictly in `examples/adapters/` as thin (~70–350 line) consumer examples.

## Measured Footprint (v0.2, `-Os -Wall -Wextra -Werror`)

Zero `malloc`, zero `libm`, zero soft-float, zero `__divdi3`/`__udivdi3`, zero static `.data`/`.bss`:

| Module | Files | RV32IMFC (`riscv-wch-elf-gcc`) | ARM Cortex-M4 (`arm-none-eabi-gcc`) |
|---|---|---:|---:|
| **Core ABI** (`libgsp_core`) | `gsp_ir` + `gsp_enc` + `gsp_scene` | **5,576 B** (`gsp_enc` alone: `2,396 B`) | **4,760 B** |
| **Wire TX** (`libgsp_wire_tx`) | `gsp_crc16` + `gsp_wire_tx` (max stack `160 B`) | **2,018 B** | **1,654 B** |
| **Wire RX** (`libgsp_wire_rx`) | `gsp_crc16` + `gsp_wire_rx` (`sizeof = 2,816 B`) | **2,684 B** | **2,308 B** |
| **Reference CPU** (`libgsp_sw`) | `gsp_sw_rast` (MONO1/A4/SDF8 + FIT viewport) + `gsp_font_ref` | **11,869 B** | **10,493 B** |
| **Total (entire library)** | **8 `.c` files** | **22,017 B** | **19,115 B** |

## Quickstart

```bash
make test    # Build pure library modules and run unit test suite
make demo    # Run unmodified fpv_hud_app.o across RGB565, 1-bit OLED, 2x SW & Tee(H415 + Remote 1080p)
make size    # Inspect compiled object footprint
```

### Live UDP Remote GPU Stream

Terminal 1 (Ground Station receiver):
```bash
./build/demo_udp_viewer --port 7239 --width 1280 --height 720
```

Terminal 2 (Minimal TX-only sender — links only `gsp_core + gsp_wire_tx`, 0 rasterizer):
```bash
./build/demo_udp_tx 127.0.0.1 7239
```

## Specification

See [docs/SPEC_v0.2.md](docs/SPEC_v0.2.md).

## License

MIT — see [LICENSE](LICENSE).
