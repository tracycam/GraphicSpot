# GraphicSpot (`gsp`)

**A tiny, zero-allocation, display-list graphics core and compositor for bare-metal MCUs, native pixel-format OSDs, and zero-byte-change Remote GPU offload.**

```
              App / UI / KMOD (Zero pixel-format knowledge!)
              ┌────────────────────────────────────────────┐
              │  Logical Q12.4 coords + 0xAARRGGBB colors  │
              │  8 orthogonal opcodes -> gsp_enc_t         │
              └─────────────────────┬──────────────────────┘
                                    │ 4-byte aligned, pointer-free Display List
                                    ▼
                        ┌───────────────────────┐
                        │   gsp_wm Compositor   │
                        │ Surfaces / Z / Cache  │
                        └───────────┬───────────┘
                   Swap ONLY gsp_backend_t (0 app changes!)
          ┌─────────────────────────┼──────────────────────────┐
          ▼                         ▼                          ▼
  ┌───────────────┐        ┌────────────────┐        ┌───────────────────┐
  │ Native MCU SW │        │ Planar OSD SW  │        │ Remote GPU Wire   │
  │ ARGB8888 /    │        │ Y6+UV44+A2     │        │ CRC16 + MTU chunk │
  │ RGB565        │        │ (0 ARGB strip) │        │ + NACK / Carousel │
  └───────────────┘        └────────────────┘        └─────────┬─────────┘
                                                               │ UART / BLE / UDP / VBI
                                                               ▼
                                                     ┌───────────────────┐
                                                     │ Ground Station /  │
                                                     │ PC 1080p/4K GPU   │
                                                     │ (Cairo / OpenGL)  │
                                                     └───────────────────┘
```

## Highlights

- **Pure Freestanding C99/C11 Core**: Zero `malloc`, zero `libm`, zero soft-float in the rasterizer hot path, zero external dependencies.
- **8 Orthogonal Display-List Opcodes** (`docs/SPEC_v0.1.md`):
  `STATE`, `RRECT`, `ARC`, `POLY` (with optional HUD halo), `TRIS` (flat + Gouraud), `TEXT` (deterministic metrics + outline), `BLIT` (textures/atlases), `CALL` (cached static sub-lists, max depth 2).
- **Zero Intermediate `ARGB8888` Buffer Tax**: Software rasterizer translates `0xAARRGGBB` once per command via `gsp_target_ops_t` and writes directly into `RGB565`, `ARGB8888`, or subsampled `Y6+UV44+A2`.
- **Self-Healing Remote GPU Protocol**: CRC-16/CCITT framing, arbitrary MTU chunking (down to 64 B radio/UART frames), `RES_NACK` instant recovery on bidirectional links, and round-robin resource carouseling on unidirectional links.

## Measured Footprint & Wire Bandwidth (v0.1)

Measured with `-Os -Wall -Wextra -Werror` (0 `malloc`, 0 `libm`, 0 soft-float, 0 static `.data`/`.bss`):

| Component | RV32IMFC (`riscv-wch-elf-gcc`) | ARM Cortex-M4 (`arm-none-eabi-gcc`) |
|---|---:|---:|
| Display-List Encoder (`gsp_enc`) | 2,752 B | 2,278 B |
| Compositor + Built-in Fonts (`gsp_wm` + `gsp_font`) | 2,453 B | 2,137 B |
| Fixed-Point SDF/Scanline Rasterizer (`gsp_sw_raster`) | 10,552 B | 8,658 B |
| Planar `Y6+UV44+A2` Native Target (`gsp_target_y6uv44a2`) | 2,702 B | 1,602 B |
| Remote GPU TX + CRC16 (`gsp_remote_tx` + `gsp_crc16`) | 2,042 B | 1,664 B |
| Remote GPU RX (`gsp_remote_rx`) | 2,046 B | 1,672 B |
| **Total (entire library)** | **22,547 B** | **18,011 B** |

FPV Tactical HUD (`examples/fpv_hud`, 50 Hz horizon + compass + tapes + 7 glass cards + arc gauge + sparkline, MTU=256 B):
- Static chrome cache (`OP_CALL id=1`): **272 B** (uploaded once)
- 50 Hz vector-only wire frame (4 of 5 frames): **2,052 B**
- 10 Hz vector + telemetry cards frame (1 of 5 frames): **2,720 B**
- Sustained 50 Hz wire average: **2.2 KB/frame (~878 kbps)** — fits 1 Mbps UART / BLE / UDP / Wi-Fi telemetry while rendering 1920×1080 vector OSD remotely with zero app changes.

## Quickstart

```bash
make test    # Build core library and run unit tests
make demo    # Render identical fpv_hud_app.o across H415 Y6+UV44+A2, RGB565, 2x SW & Remote 1080p
make size    # Inspect compiled object code sizes
```

### Live UDP Remote GPU Stream

Terminal 1 (Ground Station 1080p receiver):
```bash
./build/demo_udp_viewer --port 7239 --width 1280 --height 720
```

Terminal 2 (Simulated embedded 50 Hz HUD transmitter):
```bash
./build/demo_udp_tx 127.0.0.1 7239
```

## Specification

See [docs/SPEC_v0.1.md](docs/SPEC_v0.1.md) for the binary wire ABI, fixed-point coordinate conventions, and remote framing protocol.

## License

MIT — see [LICENSE](LICENSE).
