/*
 * GraphicSpot v0.2 Zero-Byte-Change Multi-Target + Dual-Output Tee Demo
 *
 * Runs the EXACT SAME compiled fpv_hud_app.o across 5 external platform adapters:
 *   1. BSP CH32H415 Y6+UV44+A2 (512x288, word-batched spans, 0 ARGB strip)
 *   2. MCU RGB565 (512x288)
 *   3. 1-bit Monochrome OLED mono1 (256x144, 2x2 Bayer dithering — same colorful app!)
 *   4. Reference CPU SW ARGB8888 HiDPI 2x (1024x576)
 *   5. Simultaneous gsp_drv_tee -> Local Y6+UV44+A2 + Wire (MTU=256B) -> 1920x1080 Cairo!
 */
#include "fpv_hud_app.h"
#include "gsp/sw.h"
#include "gsp/wire.h"

#include "../adapters/sink_rgb565.h"
#include "../adapters/sink_mono1.h"
#include "../adapters/sink_y6uv44a2.h"
#ifdef GSP_HAS_CAIRO
#include "../adapters/drv_cairo.h"
#endif

#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t eval_sky_backdrop(int x, int y, int w, int h)
{
    double nx = (double)x / (double)w;
    double ny = (double)y / (double)h;
    double ridge = 0.56 + 0.05 * sin(nx * 5.2 + 0.4) + 0.025 * sin(nx * 13.7) + (nx - 0.5) * 0.10;
    double r, g, b;
    if (ny < ridge) {
        double t = ny / ridge;
        r = 16.0 + t * t * 140.0;
        g = 34.0 + t * 92.0;
        b = 72.0 + t * 65.0 - t * t * 30.0;
    } else {
        double t = (ny - ridge) / (1.0 - ridge);
        double grid = (fmod(nx * 24.0, 1.0) < 0.06 || fmod(t * 14.0, 1.0) < 0.07) ? 10.0 : 0.0;
        r = 22.0 + (1.0 - t) * 28.0 + grid;
        g = 34.0 + (1.0 - t) * 32.0 + grid;
        b = 30.0 + (1.0 - t) * 24.0 + grid;
    }
    int ri = (int)r; if (ri < 0) ri = 0; if (ri > 255) ri = 255;
    int gi = (int)g; if (gi < 0) gi = 0; if (gi > 255) gi = 255;
    int bi = (int)b; if (bi < 0) bi = 0; if (bi > 255) bi = 255;
    return GSP_RGB(ri, gi, bi);
}

static int save_argb_png(const char *path, const uint32_t *argb, int w, int h)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop   info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png))) { png_destroy_write_struct(&png, &info); fclose(fp); return -1; }
    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    uint8_t *row = (uint8_t *)malloc((size_t)w * 3u);
    for (int y = 0; y < h; y++) {
        const uint32_t *src = argb + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            row[x * 3 + 0] = (uint8_t)GSP_COL_R(src[x]);
            row[x * 3 + 1] = (uint8_t)GSP_COL_G(src[x]);
            row[x * 3 + 2] = (uint8_t)GSP_COL_B(src[x]);
        }
        png_write_row(png, row);
    }
    free(row);
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    return 0;
}

#ifdef GSP_HAS_CAIRO
static void cairo_sky_backdrop(cairo_t *cr, int w, int h, void *user)
{
    (void)user;
    cairo_pattern_t *sky = cairo_pattern_create_linear(0, 0, 0, h * 0.62);
    cairo_pattern_add_color_stop_rgb(sky, 0.0, 16.0/255.0, 34.0/255.0, 72.0/255.0);
    cairo_pattern_add_color_stop_rgb(sky, 0.7, 72.0/255.0, 96.0/255.0, 128.0/255.0);
    cairo_pattern_add_color_stop_rgb(sky, 1.0, 156.0/255.0, 126.0/255.0, 108.0/255.0);
    cairo_set_source(cr, sky); cairo_paint(cr); cairo_pattern_destroy(sky);

    cairo_new_path(cr);
    cairo_move_to(cr, 0, h);
    for (int x = 0; x <= w; x += 8) {
        double nx = (double)x / (double)w;
        double ridge = 0.56 + 0.05 * sin(nx * 5.2 + 0.4) + 0.025 * sin(nx * 13.7) + (nx - 0.5) * 0.10;
        cairo_line_to(cr, x, ridge * h);
    }
    cairo_line_to(cr, w, h); cairo_close_path(cr);
    cairo_pattern_t *gnd = cairo_pattern_create_linear(0, h * 0.5, 0, h);
    cairo_pattern_add_color_stop_rgb(gnd, 0.0, 48.0/255.0, 64.0/255.0, 52.0/255.0);
    cairo_pattern_add_color_stop_rgb(gnd, 1.0, 20.0/255.0, 30.0/255.0, 28.0/255.0);
    cairo_set_source(cr, gnd); cairo_fill(cr); cairo_pattern_destroy(gnd);
}
#endif

typedef struct { gsp_wire_rx_t *rx; } loopback_t;

static int32_t loopback_write(void *user, const uint8_t *pkt, uint32_t len)
{
    loopback_t *l = (loopback_t *)user;
    bool rdy = false;
    gsp_err_t err = gsp_wire_rx_feed_pkt(l->rx, pkt, len, &rdy);
    if (err != GSP_OK) { fprintf(stderr, "RX err=%d\n", err); return -1; }
    return (int32_t)len;
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc > 1) ? argv[1] : ".";
    char path[256];

    gsp_scene_t sc;
    fpv_hud_app_t app;
    gsp_scene_init(&sc, FPV_HUD_W, FPV_HUD_H, NULL);
    fpv_hud_init(&app, &sc);
    for (uint32_t f = 1; f <= 35u; f++) fpv_hud_tick(&app, f * 20u);

    printf("=== GraphicSpot v0.3 Pure-Core Multi-Target & Tee Demo ===\n");
    printf("App Display-List sizes (logical 512x288, semantic fonts):\n");
    printf("  Static Chrome DL (OP_CALL id=1)    : %4u B\n", app.chrome_len);
    printf("  Layer 0 DL (50 Hz Vectors/Horizon) : %4u B\n", app.vec_len);
    printf("  Layer 1 DL (10 Hz Cards/Gauges)    : %4u B\n\n", app.cards_len);

    static uint32_t backdrop_512[FPV_HUD_W * FPV_HUD_H];
    static uint32_t preview_512[FPV_HUD_W * FPV_HUD_H];
    for (int y = 0; y < (int)FPV_HUD_H; y++)
        for (int x = 0; x < (int)FPV_HUD_W; x++)
            backdrop_512[y * FPV_HUD_W + x] = eval_sky_backdrop(x, y, FPV_HUD_W, FPV_HUD_H);

    /* [1] External BSP Sink: CH32H415 Y6+UV44+A2 (512x288) */
    static uint32_t y6_buf[FPV_HUD_H * 96u];
    static uint8_t  uv_buf[(FPV_HUD_H / 2u) * 128u];
    static uint32_t a2_buf[(FPV_HUD_H / 2u) * 8u];
    ex_y6uv44a2_planes_t planes = { y6_buf, uv_buf, a2_buf, 96u, 128u, 8u };
    gsp_sink_t s_h415;
    gsp_sw_drv_t sw_h415;
    example_sink_y6uv44a2_init(&s_h415, &planes, FPV_HUD_W, FPV_HUD_H);
    gsp_sw_drv_init(&sw_h415, &s_h415);

    /* [2] External MCU Sink: RGB565 (512x288) */
    static uint16_t fb_565[FPV_HUD_W * FPV_HUD_H];
    gsp_sink_t s_565;
    gsp_sw_drv_t sw_565;
    example_sink_rgb565_init(&s_565, fb_565, FPV_HUD_W, FPV_HUD_H);
    gsp_sw_drv_init(&sw_565, &s_565);

    gsp_scene_set_clear_color(&sc, 0xFF0B1424u);
    gsp_scene_set_driver(&sc, &sw_565.base);
    gsp_scene_present(&sc);
    for (uint32_t i = 0; i < FPV_HUD_W * FPV_HUD_H; i++) {
        uint16_t p = fb_565[i];
        preview_512[i] = GSP_RGB(((p >> 11) & 31u) * 255u / 31u,
                                 ((p >> 5)  & 63u) * 255u / 63u,
                                 ( p        & 31u) * 255u / 31u);
    }
    snprintf(path, sizeof(path), "%s/out_rgb565_512x288.png", out_dir);
    save_argb_png(path, preview_512, FPV_HUD_W, FPV_HUD_H);
    printf("[1] External MCU RGB565 (512x288)                          -> %s\n", path);

    /* [3] External 1-bit OLED Sink: mono1 (256x144 w/ 2x2 Bayer dithering!) */
    const int ow = 256, oh = 144;
    static uint8_t fb_mono1[(256 / 8) * 144];
    gsp_sink_t s_mono;
    gsp_sw_drv_t sw_mono;
    example_sink_mono1_init(&s_mono, fb_mono1, (uint16_t)ow, (uint16_t)oh);
    gsp_sw_drv_init(&sw_mono, &s_mono);

    gsp_scene_set_clear_color(&sc, 0xFF000000u);
    gsp_scene_set_driver(&sc, &sw_mono.base);
    gsp_scene_present(&sc);
    static uint32_t mono_preview[256 * 144];
    for (int y = 0; y < oh; y++) {
        for (int x = 0; x < ow; x++) {
            bool on = (fb_mono1[y * (ow / 8) + (x >> 3)] & (0x80u >> (x & 7))) != 0u;
            mono_preview[y * ow + x] = on ? 0xFF38F2FFu : 0xFF060B12u; /* classic cyan OLED glow */
        }
    }
    snprintf(path, sizeof(path), "%s/out_oled_mono1_256x144.png", out_dir);
    save_argb_png(path, mono_preview, ow, oh);
    printf("[2] External 1-bit OLED mono1 (256x144, Bayer dither)      -> %s\n", path);

    /* [4] Reference CPU SW ARGB8888 HiDPI 2x (1024x576) */
    const int sw2_w = 1024, sw2_h = 576;
    uint32_t *fb_sw2 = (uint32_t *)malloc((size_t)sw2_w * (size_t)sw2_h * 4u);
    gsp_sink_t s_argb;
    gsp_sw_drv_t sw_argb;
    gsp_sink_argb8888_init(&s_argb, fb_sw2, (uint16_t)sw2_w, (uint16_t)sw2_h, (uint32_t)sw2_w);
    gsp_sw_drv_init(&sw_argb, &s_argb);

    gsp_scene_set_clear_color(&sc, 0x00000000u);
    gsp_scene_set_driver(&sc, &sw_argb.base);
    gsp_scene_present(&sc);
    for (int y = 0; y < sw2_h; y++) {
        for (int x = 0; x < sw2_w; x++) {
            uint32_t bg = eval_sky_backdrop(x, y, sw2_w, sw2_h);
            uint32_t fg = fb_sw2[y * sw2_w + x];
            uint32_t a  = GSP_COL_A(fg), inv = 255u - a;
            fb_sw2[y * sw2_w + x] = GSP_RGB(
                (GSP_COL_R(fg) * a + GSP_COL_R(bg) * inv + 127u) / 255u,
                (GSP_COL_G(fg) * a + GSP_COL_G(bg) * inv + 127u) / 255u,
                (GSP_COL_B(fg) * a + GSP_COL_B(bg) * inv + 127u) / 255u);
        }
    }
    snprintf(path, sizeof(path), "%s/out_sw_ref_2x_1024x576.png", out_dir);
    save_argb_png(path, fb_sw2, sw2_w, sw2_h);
    free(fb_sw2);
    printf("[3] Built-in Reference CPU SW 2x (1024x576, 0 deps)        -> %s\n", path);

    /* [5] Simultaneous gsp_drv_tee: Local CH32H415 Y6+UV44+A2 + Remote 1920x1080 Cairo! */
#ifdef GSP_HAS_CAIRO
    const int hd_w = 1920, hd_h = 1080;
    cairo_surface_t *csurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hd_w, hd_h);
    ex_cairo_drv_t cb;
    example_cairo_drv_init(&cb, csurf, hd_w, hd_h);
    cb.draw_backdrop = cairo_sky_backdrop;

    /* Caller-supplied 96 KB RX Arena (unified DL/TEX pool + 2 staging buffers for O(1) swap!) */
    static uint8_t rx_arena[98304];
    gsp_rx_cfg_t rcfg = { rx_arena, sizeof(rx_arena), 4096u, 4096u, 8u, 4u };
    gsp_wire_rx_t rx;
    gsp_wire_rx_init(&rx, &cb.base, &rcfg, NULL, NULL);

    static uint8_t tx_pkt_buf[256];
    loopback_t lb = { &rx };
    gsp_wire_tx_t tx;
    gsp_wire_tx_init(&tx, loopback_write, &lb, tx_pkt_buf, sizeof(tx_pkt_buf));

    gsp_drv_tee_t tee;
    gsp_drv_tee_init(&tee, &sw_h415.base, &tx.base);
    gsp_scene_set_clear_color(&sc, 0x00000000u);
    gsp_scene_set_driver(&sc, &tee.base);
    gsp_wire_tx_request_keyframe(&tx);

    /* Single gsp_scene_present() simultaneously drives LOCAL H415 + REMOTE 1080p! */
    gsp_scene_present(&sc);
    uint32_t kf_bytes = tx.last_frame_bytes, kf_pkts = tx.last_frame_pkts;

    uint32_t vec_bytes = 0u, card_bytes = 0u, sum5 = 0u;
    for (uint32_t f = 36u; f <= 40u; f++) {
        fpv_hud_tick(&app, f * 20u);
        gsp_scene_present(&sc);
        sum5 += tx.last_frame_bytes;
        if (f == 36u) vec_bytes = tx.last_frame_bytes;
        if ((f % 5u) == 0u) card_bytes = tx.last_frame_bytes;
    }

    example_y6uv44a2_decode_argb8888(&planes, FPV_HUD_W, FPV_HUD_H, backdrop_512, preview_512);
    snprintf(path, sizeof(path), "%s/out_tee_local_h415_512x288.png", out_dir);
    save_argb_png(path, preview_512, FPV_HUD_W, FPV_HUD_H);
    printf("[4] gsp_drv_tee Local H415 Y6+UV44+A2 (simultaneous!)      -> %s\n", path);

    snprintf(path, sizeof(path), "%s/out_tee_remote_1920x1080.png", out_dir);
    cairo_surface_write_to_png(csurf, path);
    example_cairo_drv_fini(&cb);
    cairo_surface_destroy(csurf);
    printf("[5] gsp_drv_tee Remote 1080p Cairo (MTU=256B, Arena=96KB)  -> %s\n\n", path);

    double avg_b = (double)sum5 / 5.0;
    printf("Remote Wire Bandwidth (MTU=256B, 3-msg v0.3 OBJ/COMMIT/NACK):\n");
    printf("  Keyframe (connect/resync)          : %4u B (%2u pkts)\n", kf_bytes, kf_pkts);
    printf("  50 Hz vector-only frame (4 of 5)   : %4u B\n", vec_bytes);
    printf("  10 Hz vector + cards frame (1 of 5): %4u B\n", card_bytes);
    printf("  Sustained 50 Hz average            : %.1f B/frame = %.1f kbps\n", avg_b, avg_b * 50.0 * 8.0 / 1000.0);
    printf("  RX Stats: frames=%u skipped=%u pkts_ok=%u stale=%u bad_crc=%u (sizeof gsp_wire_rx_t = %zu B!)\n",
           rx.frames_presented, rx.frames_skipped, rx.pkts_ok, rx.pkts_stale, rx.pkts_bad_crc, sizeof(rx));
#endif
    return 0;
}
