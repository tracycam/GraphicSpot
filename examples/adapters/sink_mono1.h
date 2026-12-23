#ifndef EXAMPLE_SINK_MONO1_H
#define EXAMPLE_SINK_MONO1_H

/* Example consumer-side 1-bit OLED pixel sink with 2x2 Bayer ordered dithering (~75 lines).
 * Proves a color GraphicSpot app runs unmodified on a 1-bit monochrome OLED! */
#include "gsp/sw.h"

static gsp_native_col_t ex_mono1_pack(gsp_color_t c)
{
    uint32_t a = GSP_COL_A(c);
    uint32_t y = (77u * GSP_COL_R(c) + 150u * GSP_COL_G(c) + 29u * GSP_COL_B(c) + 128u) >> 8;
    return (a << 8) | y;
}

static inline void ex_mono1_put(gsp_sink_t *s, int32_t x, int32_t y, bool on)
{
    uint8_t *fb = (uint8_t *)s->fb;
    uint32_t idx = (uint32_t)y * s->stride + ((uint32_t)x >> 3);
    uint8_t bit  = (uint8_t)(0x80u >> (x & 7));
    if (on) fb[idx] |= bit;
    else    fb[idx] &= (uint8_t)~bit;
}

static void ex_mono1_clear_rect(gsp_sink_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gsp_color_t c)
{
    bool on = ((ex_mono1_pack(c) & 0xFFu) >= 128u) && (GSP_COL_A(c) >= 128u);
    for (int32_t y = y0; y < y1; y++) {
        for (int32_t x = x0; x < x1; x++) ex_mono1_put(s, x, y, on);
    }
}

static void ex_mono1_blend_px(gsp_sink_t *s, int32_t x, int32_t y,
                              gsp_native_col_t col, uint8_t cov, gsp_blend_t m)
{
    (void)m;
    static const uint8_t k_bayer2x2[4] = { 64u, 192u, 160u, 96u };
    uint32_t sa = (((col >> 8) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    if (sa < 96u) return;
    uint32_t luma = col & 0xFFu;
    uint32_t thr  = k_bayer2x2[((y & 1) << 1) | (x & 1)];
    ex_mono1_put(s, x, y, luma >= thr);
}

static void ex_mono1_blend_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                                gsp_native_col_t col, uint8_t cov, gsp_blend_t m)
{
    for (int32_t x = x0; x < x1; x++) ex_mono1_blend_px(s, x, y, col, cov, m);
}

static inline void example_sink_mono1_init(gsp_sink_t *s, uint8_t *fb_1bpp, uint16_t w, uint16_t h)
{
    static const gsp_sink_ops_t k_ops = {
        ex_mono1_pack, ex_mono1_clear_rect, ex_mono1_blend_span, ex_mono1_blend_px, NULL
    };
    s->ops    = &k_ops;
    s->width  = w;
    s->height = h;
    s->stride = (uint32_t)((w + 7u) >> 3);
    s->fb     = fb_1bpp;
    s->aux    = NULL;
}

#endif /* EXAMPLE_SINK_MONO1_H */
