#include "gsp/gsp_sw.h"

/*
 * Native planar 4:1:0 Y6 + UV44 + A2 OSD pixel target (matches CH32H415 analog CVBS OSD).
 *
 * Rasterizes directly into Y6 (6-bit packed luma), UV44 (4x2 sign-magnitude chroma),
 * and A2 (4x2 2-bit alpha tier) with ZERO intermediate ARGB8888 framebuffer!
 *
 * Layout:
 *   Y6:   0 = transparent cutout; 1..7 = neutral gray (K=0, 0 chroma); 8..63 = colored luma (K=1).
 *   UV44: [V_sign:1 | V_mag:3 | U_sign:1 | U_mag:3], U/V in [-7..+7], 1 B per 4x2 cell.
 *   A2:   2 bits per 4x2 cell (0=100%, 1=75%, 2=50%, 3=25%).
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

static inline uint8_t y6_get(const gsp_y6uv44a2_planes_t *pl, int32_t x, int32_t y)
{
    const uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
    uint32_t bit = (uint32_t)x * 6u;
    uint32_t widx = bit >> 5;
    uint32_t sh   = bit & 31u;
    if (sh <= 26u) {
        return (uint8_t)((line[widx] >> sh) & 0x3Fu);
    }
    uint32_t lo = line[widx] >> sh;
    uint32_t hi = line[widx + 1u] << (32u - sh);
    return (uint8_t)((lo | hi) & 0x3Fu);
}

static inline void y6_set(gsp_y6uv44a2_planes_t *pl, int32_t x, int32_t y, uint8_t y6)
{
    uint32_t *line = pl->y6_words + (uint32_t)y * pl->y_words_per_line;
    uint32_t bit = (uint32_t)x * 6u;
    uint32_t widx = bit >> 5;
    uint32_t sh   = bit & 31u;
    uint32_t v = (uint32_t)(y6 & 0x3Fu);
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

static inline uint8_t a2_get(const gsp_y6uv44a2_planes_t *pl, int32_t cx, int32_t cy)
{
    const uint32_t *line = pl->a2_words + (uint32_t)cy * pl->a2_words_per_line;
    uint32_t widx = (uint32_t)cx >> 4;
    uint32_t sh   = ((uint32_t)cx & 15u) << 1;
    return (uint8_t)((line[widx] >> sh) & 3u);
}

static inline void a2_set(gsp_y6uv44a2_planes_t *pl, int32_t cx, int32_t cy, uint8_t code)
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

/* Native packed format: [alpha8:8 | y6:8 | uv44:8 | is_color:8] (computed ONCE per command!) */
static gsp_native_col_t y6uv_pack(gsp_color_t argb)
{
    uint32_t a = GSP_COL_A(argb);
    int32_t  r = (int32_t)GSP_COL_R(argb);
    int32_t  g = (int32_t)GSP_COL_G(argb);
    int32_t  b = (int32_t)GSP_COL_B(argb);

    /* BT.601 integer Y, U, V */
    int32_t y8 = (77 * r + 150 * g + 29 * b + 128) >> 8;
    int32_t u8 = ((-43 * r - 85 * g + 128 * b) >> 8);
    int32_t v8 = ((128 * r - 107 * g - 21 * b) >> 8);

    int32_t u4 = (u8 >= 0) ? ((u8 * 7 + 56) / 112) : -((-u8 * 7 + 56) / 112);
    int32_t v4 = (v8 >= 0) ? ((v8 * 7 + 56) / 112) : -((-v8 * 7 + 56) / 112);
    if (u4 >  7) u4 =  7;
    if (u4 < -7) u4 = -7;
    if (v4 >  7) v4 =  7;
    if (v4 < -7) v4 = -7;

    uint32_t is_col = (u4 != 0 || v4 != 0) ? 1u : 0u;
    uint32_t y6;
    if (!is_col) {
        y6 = 1u + (uint32_t)((y8 * 6 + 127) / 255); /* 1..7 neutral gray */
    } else {
        y6 = 8u + (uint32_t)((y8 * 55 + 127) / 255); /* 8..63 colored */
    }
    uint8_t uv = sm4_encode(u4, v4);
    return (a << 24) | (y6 << 16) | ((uint32_t)uv << 8) | is_col;
}

static void y6uv_clear(gsp_target_t *t, gsp_color_t argb)
{
    gsp_y6uv44a2_planes_t *pl = (gsp_y6uv44a2_planes_t *)t->fb;
    uint32_t y_tot = (uint32_t)t->height * pl->y_words_per_line;
    uint32_t uv_h  = (uint32_t)t->height >> 1;
    uint32_t uv_tot = uv_h * pl->uv_stride;
    uint32_t a2_tot = uv_h * pl->a2_words_per_line;

    if (GSP_COL_A(argb) == 0u) {
        for (uint32_t i = 0; i < y_tot; i++) pl->y6_words[i] = 0u;
        for (uint32_t i = 0; i < uv_tot; i++) pl->uv44_bytes[i] = 0u;
        for (uint32_t i = 0; i < a2_tot; i++) pl->a2_words[i] = 0u;
        return;
    }

    gsp_native_col_t nc = y6uv_pack(argb);
    uint8_t y6 = (uint8_t)((nc >> 16) & 0x3Fu);
    uint8_t uv = (uint8_t)((nc >> 8) & 0xFFu);
    uint32_t a = (nc >> 24) & 0xFFu;
    uint8_t a2c = (a >= 224u) ? 0u : (a >= 160u) ? 1u : (a >= 96u) ? 2u : 3u;
    uint32_t a2w = (uint32_t)a2c * 0x55555555u;

    for (uint32_t i = 0; i < uv_tot; i++) pl->uv44_bytes[i] = uv;
    for (uint32_t i = 0; i < a2_tot; i++) pl->a2_words[i] = a2w;
    for (int32_t y = 0; y < t->height; y++) {
        for (int32_t x = 0; x < t->width; x++) y6_set(pl, x, y, y6);
    }
}

static void y6uv_blend_px(gsp_target_t *t, int32_t x, int32_t y,
                          gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (((ncol >> 24) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    if (mode == GSP_BLEND_COPY && cov == 255u && ((ncol >> 24) & 0xFFu) == 0u) {
        y6_set((gsp_y6uv44a2_planes_t *)t->fb, x, y, 0u);
        return;
    }
    if (sa < 32u) return; /* below 12.5%: preserve crisp transparent cutout */

    gsp_y6uv44a2_planes_t *pl = (gsp_y6uv44a2_planes_t *)t->fb;
    uint8_t src_y6 = (uint8_t)((ncol >> 16) & 0x3Fu);
    uint8_t src_uv = (uint8_t)((ncol >> 8) & 0xFFu);
    bool    is_col = (ncol & 1u) != 0u;

    int32_t cx = x >> 2;
    int32_t cy = y >> 1;
    uint8_t dst_y6 = y6_get(pl, x, y);

    /* Hardware A2 tier: 0=100%, 1=75%, 2=50%, 3=25% */
    uint8_t src_a2 = (sa >= 224u) ? 0u : (sa >= 160u) ? 1u : (sa >= 96u) ? 2u : 3u;

    if (dst_y6 == 0u || mode == GSP_BLEND_COPY || sa >= 224u) {
        y6_set(pl, x, y, src_y6);
        if (is_col) {
            pl->uv44_bytes[(uint32_t)cy * pl->uv_stride + (uint32_t)cx] = src_uv;
        }
        /* Keep stronger opacity in the 4x2 cell (smaller A2 code = more opaque). */
        if (dst_y6 == 0u || mode == GSP_BLEND_COPY) {
            a2_set(pl, cx, cy, src_a2);
        } else {
            uint8_t cur_a2 = a2_get(pl, cx, cy);
            if (src_a2 < cur_a2) a2_set(pl, cx, cy, src_a2);
        }
    } else {
        /* Blend luma over existing opaque/translucent OSD pixel */
        uint32_t sy8 = y6_to_luma8(src_y6);
        uint32_t dy8 = y6_to_luma8(dst_y6);
        uint32_t out_y8;
        if (mode == GSP_BLEND_ADD) {
            out_y8 = dy8 + ((sy8 * sa + 127u) / 255u);
            if (out_y8 > 255u) out_y8 = 255u;
        } else {
            out_y8 = (sy8 * sa + dy8 * (255u - sa) + 127u) / 255u;
        }
        bool out_col = is_col || (dst_y6 >= 8u);
        uint8_t out_y6 = out_col
            ? (uint8_t)(8u + (out_y8 * 55u + 127u) / 255u)
            : (uint8_t)(1u + (out_y8 * 6u + 127u) / 255u);
        y6_set(pl, x, y, out_y6);
        if (is_col && sa >= 96u) {
            pl->uv44_bytes[(uint32_t)cy * pl->uv_stride + (uint32_t)cx] = src_uv;
        }
        uint8_t cur_a2 = a2_get(pl, cx, cy);
        if (src_a2 < cur_a2) a2_set(pl, cx, cy, src_a2);
    }
}

static void y6uv_blend_span(gsp_target_t *t, int32_t x0, int32_t x1, int32_t y,
                            gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    for (int32_t x = x0; x < x1; x++) {
        y6uv_blend_px(t, x, y, ncol, cov, mode);
    }
}

static const gsp_target_ops_t k_y6uv_ops = {
    y6uv_pack, y6uv_clear, y6uv_blend_span, y6uv_blend_px
};

void gsp_target_y6uv44a2_init(gsp_target_t *t, gsp_y6uv44a2_planes_t *planes,
                              uint16_t w, uint16_t h)
{
    t->ops    = &k_y6uv_ops;
    t->width  = w;
    t->height = h;
    t->stride = w;
    t->fb     = planes;
    t->aux    = NULL;
}

/* Reference host preview decoder: reconstructs exact Y6+UV44+A2 composite over backdrop. */
void gsp_y6uv44a2_decode_argb8888(const gsp_y6uv44a2_planes_t *pl,
                                  uint16_t w, uint16_t h,
                                  const uint32_t *backdrop_argb,
                                  uint32_t *out_argb)
{
    static const uint8_t k_a2_alpha[4] = { 255u, 192u, 128u, 64u };
    for (int32_t y = 0; y < h; y++) {
        int32_t cy = y >> 1;
        for (int32_t x = 0; x < w; x++) {
            uint32_t bg = backdrop_argb ? backdrop_argb[(uint32_t)y * w + (uint32_t)x] : 0xFF101824u;
            uint8_t y6 = y6_get(pl, x, y);
            if (y6 == 0u) {
                out_argb[(uint32_t)y * w + (uint32_t)x] = bg;
                continue;
            }
            int32_t cx = x >> 2;
            uint8_t a = k_a2_alpha[a2_get(pl, cx, cy)];
            int32_t y8 = (int32_t)y6_to_luma8(y6);
            int32_t u8 = 0, v8 = 0;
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
                uint32_t br = ((uint32_t)r * a + GSP_COL_R(bg) * inv + 127u) / 255u;
                uint32_t bgc = ((uint32_t)g * a + GSP_COL_G(bg) * inv + 127u) / 255u;
                uint32_t bb = ((uint32_t)b * a + GSP_COL_B(bg) * inv + 127u) / 255u;
                out_argb[(uint32_t)y * w + (uint32_t)x] = GSP_ARGB(255u, br, bgc, bb);
            }
        }
    }
}
