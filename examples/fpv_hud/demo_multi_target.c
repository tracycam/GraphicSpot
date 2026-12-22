/*
 * GraphicSpot Proof-of-Concept: ZERO-BYTE-CHANGE Multi-Target + Remote GPU Demo
 *
 * Runs the EXACT SAME compiled fpv_hud_app.o across 4 distinct backends:
 *   1. Native CH32H415 Y6+UV44+A2 (512x288, ZERO intermediate ARGB8888 buffer!)
 *   2. Native MCU RGB565 (512x288)
 *   3. Pure-C Software HiDPI ARGB8888 (1024x576 @ 2x)
 *   4. Remote GPU over Wire (MTU=256B radio chunks -> CRC16 -> Cairo 1920x1080 Vector GPU!)
 */
#include "fpv_hud_app.h"
#include "gsp/gsp_sw.h"
#include "gsp/gsp_remote.h"
#ifdef GSP_HAS_CAIRO
#include "gsp/gsp_cairo.h"
#endif

#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Simulated aerial FPV mountain dusk backdrop (for visual comparison across backends). */
static uint32_t eval_sky_backdrop(int x, int y, int w, int h)
{
    double nx = (double)x / (double)w;
    double ny = (double)y / (double)h;
    /* Tilted mountain ridge line */
    double ridge = 0.56 + 0.05 * sin(nx * 5.2 + 0.4) + 0.025 * sin(nx * 13.7) + (nx - 0.5) * 0.10;
    double r, g, b;
    if (ny < ridge) {
        double t = ny / ridge; /* 0 = zenith deep navy, 1 = warm sunset horizon */
        r = 16.0  + t * t * 140.0;
        g = 34.0  + t * 92.0;
        b = 72.0  + t * 65.0 - t * t * 30.0;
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
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        fclose(fp);
        return -1;
    }
    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    uint8_t *row = (uint8_t *)malloc((size_t)w * 3u);
    for (int y = 0; y < h; y++) {
        const uint32_t *src = argb + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint32_t p = src[x];
            row[x * 3 + 0] = (uint8_t)GSP_COL_R(p);
            row[x * 3 + 1] = (uint8_t)GSP_COL_G(p);
            row[x * 3 + 2] = (uint8_t)GSP_COL_B(p);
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
    cairo_set_source(cr, sky);
    cairo_paint(cr);
    cairo_pattern_destroy(sky);

    /* Distant mountain terrain silhouette */
    cairo_new_path(cr);
    cairo_move_to(cr, 0, h);
    for (int x = 0; x <= w; x += 8) {
        double nx = (double)x / (double)w;
        double ridge = 0.56 + 0.05 * sin(nx * 5.2 + 0.4) + 0.025 * sin(nx * 13.7) + (nx - 0.5) * 0.10;
        cairo_line_to(cr, x, ridge * h);
    }
    cairo_line_to(cr, w, h);
    cairo_close_path(cr);
    cairo_pattern_t *gnd = cairo_pattern_create_linear(0, h * 0.5, 0, h);
    cairo_pattern_add_color_stop_rgb(gnd, 0.0, 48.0/255.0, 64.0/255.0, 52.0/255.0);
    cairo_pattern_add_color_stop_rgb(gnd, 1.0, 20.0/255.0, 30.0/255.0, 28.0/255.0);
    cairo_set_source(cr, gnd);
    cairo_fill(cr);
    cairo_pattern_destroy(gnd);
}
#endif

typedef struct {
    gsp_remote_rx_t *rx;
    bool             frame_ready;
} loopback_wire_t;

static int32_t loopback_write(void *user, const uint8_t *pkt, uint32_t len)
{
    loopback_wire_t *w = (loopback_wire_t *)user;
    bool ready = false;
    gsp_err_t err = gsp_remote_rx_feed_pkt(w->rx, pkt, len, &ready);
    if (err != GSP_OK) {
        fprintf(stderr, "RX packet error: %d (len=%u)\n", err, len);
        return -1;
    }
    if (ready) w->frame_ready = true;
    return (int32_t)len;
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc > 1) ? argv[1] : ".";
    char path[256];

    /* ------------------------------------------------------------------------
     * Setup ONE single GraphicSpot WM + ONE unmodified fpv_hud_app instance.
     * We will swap ONLY the backend — never touching app code!
     * ------------------------------------------------------------------------ */
    gsp_wm_t wm;
    fpv_hud_app_t app;
    gsp_wm_init(&wm, FPV_HUD_W, FPV_HUD_H, NULL);
    fpv_hud_init(&app, &wm);

    /* Advance 35 frames (t = 700 ms -> dramatic banked climbing turn!) */
    for (uint32_t f = 1; f <= 35u; f++) {
        fpv_hud_tick(&app, f * 20u);
    }

    printf("=== GraphicSpot v0.1 Zero-Byte-Change Multi-Target Demo ===\n");
    printf("App Display-List sizes (logical 512x288):\n");
    printf("  Static Chrome Cache (OP_CALL id=1) : %4u B (uploaded ONCE)\n", app.chrome_len);
    printf("  Surface 0 (50 Hz Vectors/Horizon)  : %4u B\n", app.vec_len);
    printf("  Surface 1 (10 Hz Cards/Gauges)     : %4u B\n", app.cards_len);
    printf("  Quadcopter Texture (16x16 ARGB)    : %4u B (uploaded ONCE)\n\n", 16u * 16u * 4u);

    /* ------------------------------------------------------------------------
     * Target 1: Native CH32H415 Y6+UV44+A2 (512x288, ZERO ARGB8888 strip!)
     * ------------------------------------------------------------------------ */
    static uint32_t y6_buf[FPV_HUD_H * 96u];
    static uint8_t  uv_buf[(FPV_HUD_H / 2u) * 128u];
    static uint32_t a2_buf[(FPV_HUD_H / 2u) * 8u];
    gsp_y6uv44a2_planes_t planes = { y6_buf, uv_buf, a2_buf, 96u, 128u, 8u };

    gsp_target_t t_h415;
    gsp_sw_backend_t sw_h415;
    gsp_target_y6uv44a2_init(&t_h415, &planes, FPV_HUD_W, FPV_HUD_H);
    gsp_sw_backend_init(&sw_h415, &t_h415);

    gsp_wm_set_clear_color(&wm, 0x00000000u); /* transparent OSD cutout over analog CVBS! */
    gsp_wm_set_backend(&wm, &sw_h415.base);
    gsp_wm_present(&wm);

    static uint32_t backdrop_512[FPV_HUD_W * FPV_HUD_H];
    static uint32_t preview_512[FPV_HUD_W * FPV_HUD_H];
    for (int y = 0; y < (int)FPV_HUD_H; y++) {
        for (int x = 0; x < (int)FPV_HUD_W; x++) {
            backdrop_512[y * FPV_HUD_W + x] = eval_sky_backdrop(x, y, FPV_HUD_W, FPV_HUD_H);
        }
    }
    gsp_y6uv44a2_decode_argb8888(&planes, FPV_HUD_W, FPV_HUD_H, backdrop_512, preview_512);
    snprintf(path, sizeof(path), "%s/out_h415_y6uv44a2_512x288.png", out_dir);
    save_argb_png(path, preview_512, FPV_HUD_W, FPV_HUD_H);
    printf("[1] Native CH32H415 Y6+UV44+A2 (130.5 KB native, 0 B ARGB strip) -> %s\n", path);

    /* ------------------------------------------------------------------------
     * Target 2: Generic MCU RGB565 (512x288)
     * ------------------------------------------------------------------------ */
    static uint16_t fb_565[FPV_HUD_W * FPV_HUD_H];
    gsp_target_t t_565;
    gsp_sw_backend_t sw_565;
    gsp_target_rgb565_init(&t_565, fb_565, FPV_HUD_W, FPV_HUD_H, FPV_HUD_W);
    gsp_sw_backend_init(&sw_565, &t_565);

    gsp_wm_set_clear_color(&wm, 0xFF0B1424u);
    gsp_wm_set_backend(&wm, &sw_565.base);
    gsp_wm_present(&wm);

    for (uint32_t i = 0; i < FPV_HUD_W * FPV_HUD_H; i++) {
        uint16_t p = fb_565[i];
        uint32_t r = ((p >> 11) & 31u) * 255u / 31u;
        uint32_t g = ((p >> 5)  & 63u) * 255u / 63u;
        uint32_t b = ( p        & 31u) * 255u / 31u;
        preview_512[i] = GSP_RGB(r, g, b);
    }
    snprintf(path, sizeof(path), "%s/out_rgb565_512x288.png", out_dir);
    save_argb_png(path, preview_512, FPV_HUD_W, FPV_HUD_H);
    printf("[2] Generic MCU RGB565 (512x288)                                  -> %s\n", path);

    /* ------------------------------------------------------------------------
     * Target 3: Pure-C Software HiDPI ARGB8888 (1024x576 @ 2x)
     * ------------------------------------------------------------------------ */
    const int sw2_w = 1024, sw2_h = 576;
    uint32_t *fb_sw2 = (uint32_t *)malloc((size_t)sw2_w * (size_t)sw2_h * 4u);
    gsp_target_t t_argb;
    gsp_sw_backend_t sw_argb;
    gsp_target_argb8888_init(&t_argb, fb_sw2, (uint16_t)sw2_w, (uint16_t)sw2_h, (uint32_t)sw2_w);
    gsp_sw_backend_init(&sw_argb, &t_argb);

    gsp_wm_set_clear_color(&wm, 0x00000000u);
    gsp_wm_set_backend(&wm, &sw_argb.base);
    gsp_wm_present(&wm);

    for (int y = 0; y < sw2_h; y++) {
        for (int x = 0; x < sw2_w; x++) {
            uint32_t bg = eval_sky_backdrop(x, y, sw2_w, sw2_h);
            uint32_t fg = fb_sw2[y * sw2_w + x];
            uint32_t a  = GSP_COL_A(fg);
            uint32_t inv = 255u - a;
            uint32_t r = (GSP_COL_R(fg) * a + GSP_COL_R(bg) * inv + 127u) / 255u;
            uint32_t g = (GSP_COL_G(fg) * a + GSP_COL_G(bg) * inv + 127u) / 255u;
            uint32_t b = (GSP_COL_B(fg) * a + GSP_COL_B(bg) * inv + 127u) / 255u;
            fb_sw2[y * sw2_w + x] = GSP_RGB(r, g, b);
        }
    }
    snprintf(path, sizeof(path), "%s/out_sw_2x_1024x576.png", out_dir);
    save_argb_png(path, fb_sw2, sw2_w, sw2_h);
    free(fb_sw2);
    printf("[3] Pure-C SW Rasterizer HiDPI 2x (1024x576, 0 deps)              -> %s\n", path);

    /* ------------------------------------------------------------------------
     * Target 4: Remote GPU over Wire (MTU=256B radio chunks -> 1920x1080 Cairo!)
     * ------------------------------------------------------------------------ */
#ifdef GSP_HAS_CAIRO
    const int hd_w = 1920, hd_h = 1080;
    cairo_surface_t *csurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hd_w, hd_h);
    gsp_cairo_backend_t cb;
    gsp_cairo_backend_init(&cb, csurf, hd_w, hd_h);
    cb.draw_backdrop = cairo_sky_backdrop;

    gsp_remote_rx_t rx;
    gsp_remote_rx_init(&rx, &cb.base, NULL, NULL);

    loopback_wire_t wire = { &rx, false };
    gsp_remote_tx_t tx;
    /* Use MTU=256 B to prove sub-MTU chunking works cleanly on tiny radio/UART links! */
    gsp_remote_tx_init(&tx, loopback_write, &wire, 256u);

    gsp_wm_set_backend(&wm, &tx.base);
    gsp_remote_tx_request_keyframe(&tx);

    /* Frame A: Initial Keyframe (sends texture + cached static chrome + both surfaces) */
    gsp_wm_present(&wm);
    uint32_t keyframe_bytes = tx.last_frame_bytes;
    uint32_t keyframe_pkts  = tx.last_frame_pkts;

    /* Frame B: Typical 50 Hz dynamic tick (only Surface 0 horizon moves; Surface 1 untouched!) */
    fpv_hud_tick(&app, 36u * 20u);
    gsp_wm_present(&wm);
    uint32_t vec_only_bytes = tx.last_frame_bytes;
    uint32_t vec_only_pkts  = tx.last_frame_pkts;

    /* Frame C..F: Next 4 frames including 10 Hz card refresh */
    uint32_t five_frame_bytes = vec_only_bytes;
    uint32_t card_tick_bytes = 0u;
    for (uint32_t f = 37u; f <= 40u; f++) {
        fpv_hud_tick(&app, f * 20u);
        gsp_wm_present(&wm);
        five_frame_bytes += tx.last_frame_bytes;
        if ((f % 5u) == 0u) card_tick_bytes = tx.last_frame_bytes;
    }

    snprintf(path, sizeof(path), "%s/out_remote_gpu_1920x1080.png", out_dir);
    cairo_surface_write_to_png(csurf, path);
    gsp_cairo_backend_fini(&cb);
    cairo_surface_destroy(csurf);

    double avg_bytes = (double)five_frame_bytes / 5.0;
    double kbps_50hz = (avg_bytes * 50.0 * 8.0) / 1000.0;
    printf("[4] Remote GPU over Wire (MTU=256B -> 1920x1080 Cairo Vector)     -> %s\n\n", path);
    printf("Remote Wire Bandwidth (50 Hz FPV HUD, 16B pkt hdr + CRC16, MTU=256B):\n");
    printf("  Keyframe (connect/resync)          : %4u B (%2u pkts)\n", keyframe_bytes, keyframe_pkts);
    printf("  50 Hz vector-only frame (4 of 5)   : %4u B (%2u pkts)\n", vec_only_bytes, vec_only_pkts);
    printf("  10 Hz vector + cards frame (1 of 5): %4u B\n", card_tick_bytes);
    printf("  Sustained 50 Hz average            : %.1f B/frame = %.1f kbps (fits 1 Mbps UART/BLE/UDP!)\n",
           avg_bytes, kbps_50hz);
    printf("  RX Stats: frames=%u pkts_ok=%u bad_crc=%u\n",
           rx.frames_presented, rx.pkts_ok, rx.pkts_bad_crc);
#else
    printf("[4] Cairo not enabled in this build.\n");
#endif
    return 0;
}
