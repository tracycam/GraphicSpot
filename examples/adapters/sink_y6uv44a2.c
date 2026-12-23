#include "sink_y6uv44a2.h"

/*
 * BSP-side native planar 4:1:0 Y6+UV44+A2 OSD sink (zero intermediate ARGB8888 buffer!).
 * Demonstrates word-batched 16-px Y6 span writes for fast MCU solid fills.
 */

static inline uint8_t sm4_encode(int32_t u, int32_t v)
{
    uint32_t us = 0u, vs = 0u;
    if (u < 0) { us = 1u; u = -u; }
    if (v < 0) { vs = 1u; v = -v; }
    if (u > 7) u = 7;
    if (v > 7) v = 7;
    if (u == 0) us = 0u;
    if (v == 0) vs = 0u;
    return (uint8_t)((vs << 7) | ((uint32_t)v << 4) | (us << 3) | (uint32_t)u);
}

static inline int32_t sm4_decode(uint32_t nib)
{
    int32_t m = (int32_t)(nib & 7u);
    return (nib & 8u) ? -m : m;
}

static inline uint8_t y6_get(const ex_y6uv44a2_planes_t *pl, int32_t x, int32_t y)
{
    const uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
    uint32_t bit = (uint32_t)x * 6u;
    uint32_t widx = bit >> 5;
    uint32_t sh   = bit & 31u;
    if (sh <= 26u) return (uint8_t)((line[widx] >> sh) & 0x3Fu);
    return (uint8_t)(((line[widx] >> sh) | (line[widx + 1u] << (32u - sh))) & 0x3Fu);
}

static inline void y6_set(ex_y6uv44a2_planes_t *pl, int32_t x, int32_t y, uint8_t y6)
{
    uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
    uint32_t bit = (uint32_t)x * 6u;
    uint32_t widx = bit >> 5;
    uint32_t sh   = bit & 31u;
    uint32_t v    = (uint32_t)(y6 & 0x3Fu);
    if (sh <= 26u) {
        line[widx] = (line[widx] & ~(0x3Fu << sh)) | (v << sh);
    } else {
        uint32_t lo_bits = 32u - sh;
        uint32_t lo_mask = (1u << lo_bits) - 1u;
        uint32_t hi_mask = (1u << (6u - lo_bits)) - 1u;
        line[widx]      = (line[widx]      & ~(lo_mask << sh)) | ((v & lo_mask) << sh);
        line[widx + 1u] = (line[widx + 1u] & ~hi_mask)         | (v >> lo_bits);
    }
}

static inline uint8_t a2_get(const ex_y6uv44a2_planes_t *pl, int32_t cx, int32_t cy)
{
    const uint32_t *line = pl->a2_words + (uint32_t)cy * pl->a2_words_per_line;
    return (uint8_t)((line[(uint32_t)cx >> 4] >> (((uint32_t)cx & 15u) << 1)) & 3u);
}

static inline void a2_set(ex_y6uv44a2_planes_t *pl, int32_t cx, int32_t cy, uint8_t code)
{
    uint32_t *line = pl->a2_words + (uint32_t)cy * pl->a2_words_per_line;
    uint32_t widx = (uint32_t)cx >> 4;
    uint32_t sh   = ((uint32_t)cx & 15u) << 1;
    line[widx] = (line[widx] & ~(3u << sh)) | ((uint32_t)(code & 3u) << sh);
}

static inline uint8_t y6_to_luma8(uint8_t y6)
{
    if (y6 == 0u) return 0u;
    if (y6 <= 7u) return (uint8_t)(((uint32_t)(y6 - 1u) * 255u + 3u) / 6u);
    return (uint8_t)(((uint32_t)(y6 - 8u) * 255u + 27u) / 55u);
}

static gsp_native_col_t y6uv_pack(gsp_color_t argb)
{
    uint32_t a = GSP_COL_A(argb);
    int32_t  r = (int32_t)GSP_COL_R(argb);
    int32_t  g = (int32_t)GSP_COL_G(argb);
    int32_t  b = (int32_t)GSP_COL_B(argb);

    int32_t y8 = (77 * r + 150 * g + 29 * b + 128) >> 8;
    int32_t u8 = (-43 * r - 85 * g + 128 * b) >> 8;
    int32_t v8 = (128 * r - 107 * g - 21 * b) >> 8;

    int32_t u4 = (u8 >= 0) ? ((u8 * 7 + 56) / 112) : -((-u8 * 7 + 56) / 112);
    int32_t v4 = (v8 >= 0) ? ((v8 * 7 + 56) / 112) : -((-v8 * 7 + 56) / 112);
    if (u4 >  7) u4 =  7; else if (u4 < -7) u4 = -7;
    if (v4 >  7) v4 =  7; else if (v4 < -7) v4 = -7;

    uint32_t is_col = (u4 != 0 || v4 != 0) ? 1u : 0u;
    uint32_t y6 = is_col ? (8u + (uint32_t)((y8 * 55 + 127) / 255))
                         : (1u + (uint32_t)((y8 * 6  + 127) / 255));
    return (a << 24) | (y6 << 16) | ((uint32_t)sm4_encode(u4, v4) << 8) | is_col;
}

/* Pack 16 identical Y6 pixels into 3 u32 words (96 bits) for aligned fast fills. */
static inline void y6_fill_words16(uint32_t w[3], uint8_t y6)
{
    uint32_t p2 = (uint32_t)(y6 & 0x3Fu) | ((uint32_t)(y6 & 0x3Fu) << 6);
    w[0] = p2 | (p2 << 12) | (p2 << 24);
    w[1] = (p2 >> 8) | (p2 << 4) | (p2 << 16) | (p2 << 28);
    w[2] = (p2 >> 4) | (p2 << 8) | (p2 << 20);
}

static void y6uv_clear_rect(gsp_sink_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gsp_color_t argb)
{
    ex_y6uv44a2_planes_t *pl = (ex_y6uv44a2_planes_t *)s->fb;
    bool trans = (GSP_COL_A(argb) == 0u);
    gsp_native_col_t nc = trans ? 0u : y6uv_pack(argb);
    uint8_t y6 = trans ? 0u : (uint8_t)((nc >> 16) & 0x3Fu);
    uint8_t uv = trans ? 0u : (uint8_t)((nc >> 8) & 0xFFu);
    uint32_t a = (nc >> 24) & 0xFFu;
    uint8_t a2c = trans ? 0u : ((a >= 224u) ? 0u : (a >= 160u) ? 1u : (a >= 96u) ? 2u : 3u);

    uint32_t w16[3];
    y6_fill_words16(w16, y6);

    for (int32_t y = y0; y < y1; y++) {
        uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
        int32_t x = x0;
        while (x < x1 && (x & 15) != 0) { y6_set(pl, x, y, y6); x++; }
        while (x + 16 <= x1) {
            uint32_t wi = ((uint32_t)x >> 4) * 3u;
            line[wi] = w16[0]; line[wi + 1u] = w16[1]; line[wi + 2u] = w16[2];
            x += 16;
        }
        while (x < x1) { y6_set(pl, x, y, y6); x++; }
    }

    int32_t cx0 = x0 >> 2, cx1 = (x1 + 3) >> 2;
    int32_t cy0 = y0 >> 1, cy1 = (y1 + 1) >> 1;
    for (int32_t cy = cy0; cy < cy1; cy++) {
        uint8_t *uvrow = pl->uv44_bytes + (uint32_t)cy * pl->uv_stride;
        for (int32_t cx = cx0; cx < cx1; cx++) {
            uvrow[cx] = uv;
            a2_set(pl, cx, cy, a2c);
        }
    }
}

static void y6uv_blend_px(gsp_sink_t *s, int32_t x, int32_t y,
                          gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (((ncol >> 24) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    ex_y6uv44a2_planes_t *pl = (ex_y6uv44a2_planes_t *)s->fb;
    if (mode == GSP_BLEND_COPY && cov == 255u && ((ncol >> 24) & 0xFFu) == 0u) {
        y6_set(pl, x, y, 0u);
        return;
    }
    if (sa < 32u) return;

    uint8_t src_y6 = (uint8_t)((ncol >> 16) & 0x3Fu);
    uint8_t src_uv = (uint8_t)((ncol >> 8) & 0xFFu);
    bool    is_col = (ncol & 1u) != 0u;
    int32_t cx = x >> 2, cy = y >> 1;
    uint8_t dst_y6 = y6_get(pl, x, y);
    uint8_t src_a2 = (sa >= 224u) ? 0u : (sa >= 160u) ? 1u : (sa >= 96u) ? 2u : 3u;

    if (dst_y6 == 0u || mode == GSP_BLEND_COPY || sa >= 224u) {
        y6_set(pl, x, y, src_y6);
        if (is_col) pl->uv44_bytes[(uint32_t)cy * pl->uv_stride + (uint32_t)cx] = src_uv;
        if (dst_y6 == 0u || mode == GSP_BLEND_COPY) {
            a2_set(pl, cx, cy, src_a2);
        } else {
            uint8_t cur_a2 = a2_get(pl, cx, cy);
            if (src_a2 < cur_a2) a2_set(pl, cx, cy, src_a2);
        }
    } else {
        uint32_t sy8 = y6_to_luma8(src_y6), dy8 = y6_to_luma8(dst_y6);
        uint32_t out_y8 = (mode == GSP_BLEND_ADD)
            ? (dy8 + (sy8 * sa + 127u) / 255u)
            : ((sy8 * sa + dy8 * (255u - sa) + 127u) / 255u);
        if (out_y8 > 255u) out_y8 = 255u;
        bool out_col = is_col || (dst_y6 >= 8u);
        uint8_t out_y6 = out_col
            ? (uint8_t)(8u + (out_y8 * 55u + 127u) / 255u)
            : (uint8_t)(1u + (out_y8 * 6u  + 127u) / 255u);
        y6_set(pl, x, y, out_y6);
        if (is_col && sa >= 96u) {
            pl->uv44_bytes[(uint32_t)cy * pl->uv_stride + (uint32_t)cx] = src_uv;
        }
        uint8_t cur_a2 = a2_get(pl, cx, cy);
        if (src_a2 < cur_a2) a2_set(pl, cx, cy, src_a2);
    }
}

/* Word-batched 16-px fast span path for opaque / COPY fills (big speedup on MCU!). */
static void y6uv_blend_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                            gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (((ncol >> 24) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    if (sa >= 224u || (mode == GSP_BLEND_COPY && cov == 255u)) {
        ex_y6uv44a2_planes_t *pl = (ex_y6uv44a2_planes_t *)s->fb;
        uint8_t src_y6 = (uint8_t)((ncol >> 16) & 0x3Fu);
        uint8_t src_uv = (uint8_t)((ncol >> 8) & 0xFFu);
        bool    is_col = (ncol & 1u) != 0u;
        uint8_t src_a2 = (sa >= 224u) ? 0u : (sa >= 160u) ? 1u : (sa >= 96u) ? 2u : 3u;
        uint32_t w16[3];
        y6_fill_words16(w16, src_y6);

        uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
        int32_t x = x0;
        while (x < x1 && (x & 15) != 0) { y6_set(pl, x, y, src_y6); x++; }
        while (x + 16 <= x1) {
            uint32_t wi = ((uint32_t)x >> 4) * 3u;
            line[wi] = w16[0]; line[wi + 1u] = w16[1]; line[wi + 2u] = w16[2];
            x += 16;
        }
        while (x < x1) { y6_set(pl, x, y, src_y6); x++; }

        int32_t cy = y >> 1, cx0 = x0 >> 2, cx1 = (x1 + 3) >> 2;
        uint8_t *uvrow = pl->uv44_bytes + (uint32_t)cy * pl->uv_stride;
        for (int32_t cx = cx0; cx < cx1; cx++) {
            if (is_col) uvrow[cx] = src_uv;
            if (mode == GSP_BLEND_COPY || src_a2 < a2_get(pl, cx, cy)) a2_set(pl, cx, cy, src_a2);
        }
        return;
    }

    for (int32_t x = x0; x < x1; x++) y6uv_blend_px(s, x, y, ncol, cov, mode);
}

static const gsp_sink_ops_t k_y6uv_ops = {
    y6uv_pack, y6uv_clear_rect, y6uv_blend_span, y6uv_blend_px, NULL
};

void example_sink_y6uv44a2_init(gsp_sink_t *s, ex_y6uv44a2_planes_t *planes, uint16_t w, uint16_t h)
{
    s->ops = &k_y6uv_ops; s->width = w; s->height = h; s->stride = w; s->fb = planes; s->aux = NULL;
}

void example_y6uv44a2_decode_argb8888(const ex_y6uv44a2_planes_t *pl, uint16_t w, uint16_t h,
                                      const uint32_t *backdrop_argb, uint32_t *out_argb)
{
    static const uint8_t k_a2_alpha[4] = { 255u, 192u, 128u, 64u };
    for (int32_t y = 0; y < h; y++) {
        int32_t cy = y >> 1;
        for (int32_t x = 0; x < w; x++) {
            uint32_t bg = backdrop_argb ? backdrop_argb[(uint32_t)y * w + (uint32_t)x] : 0xFF101824u;
            uint8_t y6 = y6_get(pl, x, y);
            if (y6 == 0u) { out_argb[(uint32_t)y * w + (uint32_t)x] = bg; continue; }

            int32_t cx = x >> 2;
            uint8_t a = k_a2_alpha[a2_get(pl, cx, cy)];
            int32_t y8 = (int32_t)y6_to_luma8(y6), u8 = 0, v8 = 0;
            if (y6 >= 8u) {
                uint8_t uv = pl->uv44_bytes[(uint32_t)cy * pl->uv_stride + (uint32_t)cx];
                u8 = (sm4_decode(uv & 0x0Fu) * 112) / 7;
                v8 = (sm4_decode((uv >> 4) & 0x0Fu) * 112) / 7;
            }
            int32_t r = y8 + ((359 * v8) >> 8);
            int32_t g = y8 - ((88 * u8 + 183 * v8) >> 8);
            int32_t b = y8 + ((454 * u8) >> 8);
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;

            if (a == 255u) {
                out_argb[(uint32_t)y * w + (uint32_t)x] = GSP_ARGB(255u, r, g, b);
            } else {
                uint32_t inv = 255u - a;
                uint32_t br  = ((uint32_t)r * a + GSP_COL_R(bg) * inv + 127u) / 255u;
                uint32_t bgc = ((uint32_t)g * a + GSP_COL_G(bg) * inv + 127u) / 255u;
                uint32_t bb  = ((uint32_t)b * a + GSP_COL_B(bg) * inv + 127u) / 255u;
                out_argb[(uint32_t)y * w + (uint32_t)x] = GSP_ARGB(255u, br, bgc, bb);
            }
        }
    }
}
