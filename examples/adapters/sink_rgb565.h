#ifndef EXAMPLE_SINK_RGB565_H
#define EXAMPLE_SINK_RGB565_H

/* Example consumer-side RGB565 MCU pixel sink (~70 lines, lives OUTSIDE GraphicSpot library). */
#include "gsp/sw.h"

static inline uint16_t ex_rgb_to_565(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

static gsp_native_col_t ex_565_pack(gsp_color_t c)
{
    return ((uint32_t)GSP_COL_A(c) << 16) | ex_rgb_to_565(GSP_COL_R(c), GSP_COL_G(c), GSP_COL_B(c));
}

static void ex_565_clear_rect(gsp_sink_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gsp_color_t c)
{
    uint16_t p = (uint16_t)(ex_565_pack(c) & 0xFFFFu);
    uint16_t *fb = (uint16_t *)s->fb;
    for (int32_t y = y0; y < y1; y++) {
        uint16_t *row = fb + (uint32_t)y * s->stride;
        for (int32_t x = x0; x < x1; x++) row[x] = p;
    }
}

static inline uint16_t ex_565_blend_one(uint16_t dst, gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (((ncol >> 16) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    uint16_t src = (uint16_t)(ncol & 0xFFFFu);
    if (mode == GSP_BLEND_COPY) { if (cov == 255u) return src; sa = cov; }
    if (sa == 0u) return dst;
    if (sa == 255u && mode != GSP_BLEND_ADD) return src;

    uint32_t sr = (src >> 11) & 31u, sg = (src >> 5) & 63u, sb = src & 31u;
    uint32_t dr = (dst >> 11) & 31u, dg = (dst >> 5) & 63u, db = dst & 31u;
    if (mode == GSP_BLEND_ADD) {
        uint32_t r = dr + (sr * sa + 127u) / 255u;
        uint32_t g = dg + (sg * sa + 127u) / 255u;
        uint32_t b = db + (sb * sa + 127u) / 255u;
        return (uint16_t)(((r > 31u ? 31u : r) << 11) | ((g > 63u ? 63u : g) << 5) | (b > 31u ? 31u : b));
    }
    uint32_t inv = 255u - sa;
    uint32_t r = (sr * sa + dr * inv + 127u) / 255u;
    uint32_t g = (sg * sa + dg * inv + 127u) / 255u;
    uint32_t b = (sb * sa + db * inv + 127u) / 255u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void ex_565_blend_px(gsp_sink_t *s, int32_t x, int32_t y, gsp_native_col_t c, uint8_t cov, gsp_blend_t m)
{
    uint16_t *p = &((uint16_t *)s->fb)[(uint32_t)y * s->stride + (uint32_t)x];
    *p = ex_565_blend_one(*p, c, cov, m);
}

static void ex_565_blend_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                              gsp_native_col_t c, uint8_t cov, gsp_blend_t m)
{
    uint16_t *row = &((uint16_t *)s->fb)[(uint32_t)y * s->stride];
    if ((m == GSP_BLEND_COPY && cov == 255u) ||
        (m == GSP_BLEND_OVER && cov == 255u && ((c >> 16) & 0xFFu) == 255u)) {
        uint16_t p = (uint16_t)(c & 0xFFFFu);
        for (int32_t x = x0; x < x1; x++) row[x] = p;
        return;
    }
    for (int32_t x = x0; x < x1; x++) row[x] = ex_565_blend_one(row[x], c, cov, m);
}

static inline void example_sink_rgb565_init(gsp_sink_t *s, uint16_t *fb, uint16_t w, uint16_t h)
{
    static const gsp_sink_ops_t k_ops = { ex_565_pack, ex_565_clear_rect, ex_565_blend_span, ex_565_blend_px, NULL };
    s->ops = &k_ops; s->width = w; s->height = h; s->stride = w; s->fb = fb; s->aux = NULL;
}

#endif /* EXAMPLE_SINK_RGB565_H */
