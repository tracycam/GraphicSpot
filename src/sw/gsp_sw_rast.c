#include "gsp/sw.h"
#include <string.h>

/* ============================================================================
 * Pure Integer / Fixed-Point Math (Zero libm, Zero Soft-Float, Zero __divdi3)
 * ============================================================================ */

static inline int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }
static inline int32_t imin32(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t imax32(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t iclamp32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint32_t isqrt32(uint32_t v)
{
    if (v == 0u) return 0u;
    uint32_t res = 0u;
#if defined(__GNUC__) || defined(__clang__)
    uint32_t bit = 1u << ((31u - (uint32_t)__builtin_clz(v)) & ~1u);
#else
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
#endif
    while (bit != 0u) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static uint32_t isqrt64(uint64_t v)
{
    if (v <= 0xFFFFFFFFu) return isqrt32((uint32_t)v);
    uint64_t res = 0u;
#if defined(__GNUC__) || defined(__clang__)
    uint64_t bit = (uint64_t)1u << ((63u - (uint32_t)__builtin_clzll(v)) & ~1u);
#else
    uint64_t bit = (uint64_t)1u << 62;
    while (bit > v) bit >>= 2;
#endif
    while (bit != 0u) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

static const int16_t k_sin_q14[19] = {
        0,  1428,  2845,  4240,  5604,  6924,  8192,  9397, 10531, 11585,
    12551, 13421, 14189, 14849, 15396, 15826, 16135, 16322, 16384
};

static int32_t sin_ddeg_q14(int32_t ddeg)
{
    ddeg %= 3600;
    if (ddeg < 0) ddeg += 3600;
    int32_t sign = 1;
    if (ddeg >= 1800) { ddeg -= 1800; sign = -1; }
    if (ddeg >  900)  { ddeg  = 1800 - ddeg; }
    int32_t idx = ddeg / 50;
    int32_t rem = ddeg - idx * 50;
    int32_t v   = k_sin_q14[idx];
    if (idx < 18) v += ((k_sin_q14[idx + 1] - v) * rem + 25) / 50;
    return sign * v;
}

static int32_t cos_ddeg_q14(int32_t ddeg) { return sin_ddeg_q14(ddeg + 900); }

static inline uint8_t sdf_cov(int32_t sd_q4)
{
    if (sd_q4 <= -8) return 255u;
    if (sd_q4 >=  8) return 0u;
    int32_t c = 128 - (sd_q4 << 4);
    return (uint8_t)iclamp32(c, 0, 255);
}

/* Squared-distance AA helper: eliminates per-pixel isqrt32 across rrect, arc, and capsule!
 * Inside the 1-px AA fringe (R-8 < d < R+8), d - R = (d^2 - R^2) / (d + R) ~= (d^2 - R^2) / (2R)
 * using one precomputed Q20 reciprocal (zero overflow for all R in [16..29999]). */
typedef struct {
    uint32_t r2;
    uint32_t in2;
    uint32_t out2;
    uint32_t inv_2r_q20;
    bool     fast;
} r2_aa_t;

static inline void r2_aa_init(r2_aa_t *a, int32_t r_q4)
{
    if (r_q4 >= 16 && r_q4 < 30000) {
        uint32_t r   = (uint32_t)r_q4;
        uint32_t rin = r - 8u;
        uint32_t rot = r + 8u;
        a->r2         = r * r;
        a->in2        = rin * rin;
        a->out2       = rot * rot;
        a->inv_2r_q20 = (1u << 20) / (r << 1);
        a->fast       = true;
    } else {
        a->r2 = a->in2 = a->out2 = a->inv_2r_q20 = 0u;
        a->fast = false;
    }
}

static inline int32_t r2_aa_sd(const r2_aa_t *a, uint32_t d2)
{
    if (d2 <= a->in2)  return -8;
    if (d2 >= a->out2) return  8;
    return ((int32_t)(d2 - a->r2) * (int32_t)a->inv_2r_q20) >> 20;
}

static inline uint8_t r2_aa_cov(const r2_aa_t *a, uint32_t d2)
{
    if (d2 <= a->in2)  return 255u;
    if (d2 >= a->out2) return 0u;
    return sdf_cov(((int32_t)(d2 - a->r2) * (int32_t)a->inv_2r_q20) >> 20);
}

/* 256-byte bit-reversal LUT for fast MONO1 glyph row unpack (MSB-left -> LSB-left). */
static const uint8_t k_bitrev8[256] = {
    0x00,0x80,0x40,0xC0,0x20,0xA0,0x60,0xE0,0x10,0x90,0x50,0xD0,0x30,0xB0,0x70,0xF0,
    0x08,0x88,0x48,0xC8,0x28,0xA8,0x68,0xE8,0x18,0x98,0x58,0xD8,0x38,0xB8,0x78,0xF8,
    0x04,0x84,0x44,0xC4,0x24,0xA4,0x64,0xE4,0x14,0x94,0x54,0xD4,0x34,0xB4,0x74,0xF4,
    0x0C,0x8C,0x4C,0xCC,0x2C,0xAC,0x6C,0xEC,0x1C,0x9C,0x5C,0xDC,0x3C,0xBC,0x7C,0xFC,
    0x02,0x82,0x42,0xC2,0x22,0xA2,0x62,0xE2,0x12,0x92,0x52,0xD2,0x32,0xB2,0x72,0xF2,
    0x0A,0x8A,0x4A,0xCA,0x2A,0xAA,0x6A,0xEA,0x1A,0x9A,0x5A,0xDA,0x3A,0xBA,0x7A,0xFA,
    0x06,0x86,0x46,0xC6,0x26,0xA6,0x66,0xE6,0x16,0x96,0x56,0xD6,0x36,0xB6,0x76,0xF6,
    0x0E,0x8E,0x4E,0xCE,0x2E,0xAE,0x6E,0xEE,0x1E,0x9E,0x5E,0xDE,0x3E,0xBE,0x7E,0xFE,
    0x01,0x81,0x41,0xC1,0x21,0xA1,0x61,0xE1,0x11,0x91,0x51,0xD1,0x31,0xB1,0x71,0xF1,
    0x09,0x89,0x49,0xC9,0x29,0xA9,0x69,0xE9,0x19,0x99,0x59,0xD9,0x39,0xB9,0x79,0xF9,
    0x05,0x85,0x45,0xC5,0x25,0xA5,0x65,0xE5,0x15,0x95,0x55,0xD5,0x35,0xB5,0x75,0xF5,
    0x0D,0x8D,0x4D,0xCD,0x2D,0xAD,0x6D,0xED,0x1D,0x9D,0x5D,0xDD,0x3D,0xBD,0x7D,0xFD,
    0x03,0x83,0x43,0xC3,0x23,0xA3,0x63,0xE3,0x13,0x93,0x53,0xD3,0x33,0xB3,0x73,0xF3,
    0x0B,0x8B,0x4B,0xCB,0x2B,0xAB,0x6B,0xEB,0x1B,0x9B,0x5B,0xDB,0x3B,0xBB,0x7B,0xFB,
    0x07,0x87,0x47,0xC7,0x27,0xA7,0x67,0xE7,0x17,0x97,0x57,0xD7,0x37,0xB7,0x77,0xF7,
    0x0F,0x8F,0x4F,0xCF,0x2F,0xAF,0x6F,0xEF,0x1F,0x9F,0x5F,0xDF,0x3F,0xBF,0x7F,0xFF
};

static inline gsp_color_t lerp_argb(gsp_color_t c0, gsp_color_t c1, int32_t t256)
{
    if (t256 <= 0)   return c0;
    if (t256 >= 256) return c1;
    uint32_t t = (uint32_t)t256;
    uint32_t inv = 256u - t;
    uint32_t a = (GSP_COL_A(c0) * inv + GSP_COL_A(c1) * t + 128u) >> 8;
    uint32_t r = (GSP_COL_R(c0) * inv + GSP_COL_R(c1) * t + 128u) >> 8;
    uint32_t g = (GSP_COL_G(c0) * inv + GSP_COL_G(c1) * t + 128u) >> 8;
    uint32_t b = (GSP_COL_B(c0) * inv + GSP_COL_B(c1) * t + 128u) >> 8;
    return GSP_ARGB(a, r, g, b);
}

/* Dispatch a per-pixel coverage span via optional blend_cov_span (fallback: blend_px). */
static inline void emit_cov_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                                 gsp_native_col_t col, const uint8_t *cov, gsp_blend_t mode)
{
    if (x0 >= x1) return;
    if (s->ops->blend_cov_span) {
        s->ops->blend_cov_span(s, x0, x1, y, col, cov, mode);
        return;
    }
    for (int32_t x = x0; x < x1; x++) {
        uint8_t c = cov[x - x0];
        if (c > 0u) s->ops->blend_px(s, x, y, col, c, mode);
    }
}

/* ============================================================================
 * Built-in Reference ARGB8888 Pixel Sink (Golden Reference Only)
 * ============================================================================ */

static gsp_native_col_t argb_pack(gsp_color_t c) { return c; }

static void argb_clear_rect(gsp_sink_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                            gsp_color_t c)
{
    uint32_t *fb = (uint32_t *)s->fb;
    for (int32_t y = y0; y < y1; y++) {
        uint32_t *row = fb + (uint32_t)y * s->stride;
        for (int32_t x = x0; x < x1; x++) row[x] = c;
    }
}

static inline uint32_t blend_argb_one(uint32_t dst, uint32_t src, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (GSP_COL_A(src) * (uint32_t)cov + 127u) / 255u;
    if (mode == GSP_BLEND_COPY) {
        if (cov == 255u) return src;
        sa = cov;
    }
    if (sa == 0u) return dst;

    uint32_t sr = GSP_COL_R(src), sg = GSP_COL_G(src), sb = GSP_COL_B(src);
    if (mode == GSP_BLEND_ADD) {
        uint32_t dr = GSP_COL_R(dst) + ((sr * sa + 127u) / 255u);
        uint32_t dg = GSP_COL_G(dst) + ((sg * sa + 127u) / 255u);
        uint32_t db = GSP_COL_B(dst) + ((sb * sa + 127u) / 255u);
        uint32_t da = GSP_COL_A(dst) + sa;
        if (dr > 255u) dr = 255u;
        if (dg > 255u) dg = 255u;
        if (db > 255u) db = 255u;
        if (da > 255u) da = 255u;
        return GSP_ARGB(da, dr, dg, db);
    }

    if (sa == 255u) return GSP_ARGB(255u, sr, sg, sb);

    uint32_t da = GSP_COL_A(dst);
    uint32_t dr = GSP_COL_R(dst), dg = GSP_COL_G(dst), db = GSP_COL_B(dst);
    uint32_t da_scaled = (da * (255u - sa) + 127u) / 255u;
    uint32_t out_a = sa + da_scaled;
    if (out_a == 0u) return 0u;
    uint32_t out_r = (sr * sa + dr * da_scaled + (out_a >> 1)) / out_a;
    uint32_t out_g = (sg * sa + dg * da_scaled + (out_a >> 1)) / out_a;
    uint32_t out_b = (sb * sa + db * da_scaled + (out_a >> 1)) / out_a;
    if (out_r > 255u) out_r = 255u;
    if (out_g > 255u) out_g = 255u;
    if (out_b > 255u) out_b = 255u;
    return GSP_ARGB(out_a, out_r, out_g, out_b);
}

static void argb_blend_px(gsp_sink_t *s, int32_t x, int32_t y,
                          gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint32_t *p = &((uint32_t *)s->fb)[(uint32_t)y * s->stride + (uint32_t)x];
    *p = blend_argb_one(*p, col, cov, mode);
}

static void argb_blend_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                            gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint32_t *row = &((uint32_t *)s->fb)[(uint32_t)y * s->stride];
    if ((mode == GSP_BLEND_COPY && cov == 255u) ||
        (mode == GSP_BLEND_OVER && cov == 255u && GSP_COL_A(col) == 255u)) {
        for (int32_t x = x0; x < x1; x++) row[x] = col;
        return;
    }
    for (int32_t x = x0; x < x1; x++) {
        row[x] = blend_argb_one(row[x], col, cov, mode);
    }
}

static void argb_blend_cov_span(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                                gsp_native_col_t col, const uint8_t *cov, gsp_blend_t mode)
{
    uint32_t *row = &((uint32_t *)s->fb)[(uint32_t)y * s->stride];
    bool opaque_src = (mode == GSP_BLEND_COPY) ||
                      (mode == GSP_BLEND_OVER && GSP_COL_A(col) == 255u);
    for (int32_t x = x0; x < x1; x++) {
        uint8_t c = cov[x - x0];
        if (c == 0u) continue;
        if (c == 255u && opaque_src) row[x] = col;
        else                         row[x] = blend_argb_one(row[x], col, c, mode);
    }
}

static const gsp_sink_ops_t k_argb_ops = {
    argb_pack, argb_clear_rect, argb_blend_span, argb_blend_px, argb_blend_cov_span
};

void gsp_sink_argb8888_init(gsp_sink_t *s, uint32_t *fb, uint16_t w, uint16_t h, uint32_t stride_px)
{
    s->ops    = &k_argb_ops;
    s->width  = w;
    s->height = h;
    s->stride = stride_px ? stride_px : w;
    s->fb     = fb;
    s->aux    = NULL;
}

/* ============================================================================
 * Hierarchical Scope State (Strict OP_CALL + OP_STATE Invariant)
 * ============================================================================ */

typedef struct {
    gsp_sink_t           *s;
    const gsp_font_prov_t *fp;
    int32_t               vp_x_q4;
    int32_t               vp_y_q4;
    int32_t               sx_q12;
    int32_t               sy_q12;
    int32_t               su_q12;
    bool                  identity;

    /* Active scope base (pushed by OP_CALL; OP_STATE is strictly relative to base!) */
    int32_t               base_tx_q4;
    int32_t               base_ty_q4;
    int32_t               base_clip_x0, base_clip_y0, base_clip_x1, base_clip_y1;

    /* Effective state inside current scope */
    int32_t               tx_q4;
    int32_t               ty_q4;
    int32_t               clip_x0, clip_y0, clip_x1, clip_y1;
    gsp_blend_t           blend;
} rast_state_t;

static inline int32_t map_x_q4(const rast_state_t *st, int32_t log_x_q4)
{
    if (st->identity) return log_x_q4 + st->tx_q4;
    return st->vp_x_q4 + (int32_t)((((int64_t)(log_x_q4 + st->tx_q4) * st->sx_q12) + 2048) >> 12);
}

static inline int32_t map_y_q4(const rast_state_t *st, int32_t log_y_q4)
{
    if (st->identity) return log_y_q4 + st->ty_q4;
    return st->vp_y_q4 + (int32_t)((((int64_t)(log_y_q4 + st->ty_q4) * st->sy_q12) + 2048) >> 12);
}

static inline int32_t map_dx_q4(const rast_state_t *st, int32_t log_dx_q4)
{
    if (st->identity) return log_dx_q4;
    return (int32_t)((((int64_t)log_dx_q4 * st->sx_q12) + 2048) >> 12);
}

static inline int32_t map_dy_q4(const rast_state_t *st, int32_t log_dy_q4)
{
    if (st->identity) return log_dy_q4;
    return (int32_t)((((int64_t)log_dy_q4 * st->sy_q12) + 2048) >> 12);
}

static inline int32_t map_u_q4(const rast_state_t *st, int32_t log_u_q4)
{
    if (st->identity) return log_u_q4;
    return (int32_t)((((int64_t)log_u_q4 * st->su_q12) + 2048) >> 12);
}

static void state_apply_clip(rast_state_t *st, const gsp_rect_t *r)
{
    if (!r) {
        st->clip_x0 = st->base_clip_x0;
        st->clip_y0 = st->base_clip_y0;
        st->clip_x1 = st->base_clip_x1;
        st->clip_y1 = st->base_clip_y1;
        return;
    }
    int32_t bx0_q4 = ((int32_t)r->x << 4) + st->base_tx_q4;
    int32_t by0_q4 = ((int32_t)r->y << 4) + st->base_ty_q4;
    int32_t bx1_q4 = ((int32_t)(r->x + r->w) << 4) + st->base_tx_q4;
    int32_t by1_q4 = ((int32_t)(r->y + r->h) << 4) + st->base_ty_q4;

    int32_t px0, py0, px1, py1;
    if (st->identity) {
        px0 = (bx0_q4 + 8) >> 4;
        py0 = (by0_q4 + 8) >> 4;
        px1 = (bx1_q4 + 8) >> 4;
        py1 = (by1_q4 + 8) >> 4;
    } else {
        px0 = (st->vp_x_q4 >> 4) + (int32_t)((((int64_t)bx0_q4 * st->sx_q12) + 32768) >> 16);
        py0 = (st->vp_y_q4 >> 4) + (int32_t)((((int64_t)by0_q4 * st->sy_q12) + 32768) >> 16);
        px1 = (st->vp_x_q4 >> 4) + (int32_t)((((int64_t)bx1_q4 * st->sx_q12) + 32768) >> 16);
        py1 = (st->vp_y_q4 >> 4) + (int32_t)((((int64_t)by1_q4 * st->sy_q12) + 32768) >> 16);
    }

    st->clip_x0 = imax32(st->base_clip_x0, px0);
    st->clip_y0 = imax32(st->base_clip_y0, py0);
    st->clip_x1 = imin32(st->base_clip_x1, px1);
    st->clip_y1 = imin32(st->base_clip_y1, py1);
}

/* ============================================================================
 * OP_RRECT (Straight-Edge Span Split + Corner Cov-Span Batching)
 * ============================================================================ */

static void rrect_corner_seg(const rast_state_t *st, int32_t sx0, int32_t sx1, int32_t y,
                             int32_t cx_q4, int32_t bx_q4, int32_t qy_q4,
                             int32_t r_q4, int32_t bw_q4,
                             const r2_aa_t *ro_aa, const r2_aa_t *ri_aa,
                             bool has_border, bool fill_vis,
                             gsp_native_col_t row_fill, gsp_native_col_t nbord)
{
    gsp_sink_t *s = st->s;
    uint8_t cf[64], cb[64];
    bool     qy_pos = (qy_q4 > 0);
    bool     qy_s32 = qy_pos && (qy_q4 < 30000);
    uint32_t uy2    = qy_s32 ? ((uint32_t)qy_q4 * (uint32_t)qy_q4) : 0u;

    for (int32_t x0 = sx0; x0 < sx1; x0 += 64) {
        int32_t x1 = imin32(sx1, x0 + 64);
        int32_t f_lo = -1, f_hi = 0;
        int32_t b_lo = -1, b_hi = 0;

        for (int32_t x = x0; x < x1; x++) {
            int32_t i = x - x0;
            int32_t qx_q4 = iabs32(((x << 4) + 8) - cx_q4) - bx_q4;
            uint8_t cov_out, cov_in = 0u;

            if (qx_q4 > 0 && qy_pos) {
                if (qy_s32 && qx_q4 < 30000 && ro_aa->fast) {
                    uint32_t d2 = (uint32_t)qx_q4 * (uint32_t)qx_q4 + uy2;
                    cov_out = r2_aa_cov(ro_aa, d2);
                    if (has_border && cov_out > 0u) {
                        cov_in = ri_aa->fast
                            ? r2_aa_cov(ri_aa, d2)
                            : sdf_cov((int32_t)isqrt32(d2) - (r_q4 - bw_q4));
                    }
                } else {
                    uint32_t ux = (uint32_t)qx_q4, uy = (uint32_t)qy_q4;
                    int32_t sd_out = (ux < 46340u && uy < 46340u)
                        ? ((int32_t)isqrt32(ux * ux + uy * uy) - r_q4)
                        : ((int32_t)isqrt64((uint64_t)ux * ux + (uint64_t)uy * uy) - r_q4);
                    cov_out = sdf_cov(sd_out);
                    if (has_border && cov_out > 0u) cov_in = sdf_cov(sd_out + bw_q4);
                }
            } else {
                int32_t sd_out = imax32(qx_q4, qy_q4) - r_q4;
                cov_out = sdf_cov(sd_out);
                if (has_border && cov_out > 0u) cov_in = sdf_cov(sd_out + bw_q4);
            }

            if (!has_border) {
                uint8_t fv = fill_vis ? cov_out : 0u;
                cf[i] = fv;
                if (fv > 0u) { if (f_lo < 0) f_lo = i; f_hi = i + 1; }
            } else {
                uint8_t fv = fill_vis ? cov_in : 0u;
                uint8_t bv = (cov_out > cov_in) ? (uint8_t)(cov_out - cov_in) : 0u;
                cf[i] = fv;
                cb[i] = bv;
                if (fv > 0u) { if (f_lo < 0) f_lo = i; f_hi = i + 1; }
                if (bv > 0u) { if (b_lo < 0) b_lo = i; b_hi = i + 1; }
            }
        }

        if (f_lo >= 0) {
            emit_cov_span(s, x0 + f_lo, x0 + f_hi, y, row_fill, cf + f_lo, st->blend);
        }
        if (b_lo >= 0) {
            emit_cov_span(s, x0 + b_lo, x0 + b_hi, y, nbord, cb + b_lo, st->blend);
        }
    }
}

static void draw_rrect(const rast_state_t *st, const gsp_cmd_rrect_t *c, gsp_color_t fill_col2)
{
    if (c->w <= 0 || c->h <= 0) return;

    int32_t x0_q4 = map_x_q4(st, c->x);
    int32_t y0_q4 = map_y_q4(st, c->y);
    int32_t w_q4  = map_dx_q4(st, c->w);
    int32_t h_q4  = map_dy_q4(st, c->h);
    if (w_q4 <= 0 || h_q4 <= 0) return;

    int32_t x1_q4 = x0_q4 + w_q4;
    int32_t y1_q4 = y0_q4 + h_q4;

    bool has_border = (c->hdr.flags & GSP_RRECT_BORDER) != 0u && c->border_w > 0;
    bool has_grad_v = (c->hdr.flags & GSP_RRECT_GRAD_V) != 0u;
    bool has_grad_h = (c->hdr.flags & GSP_RRECT_GRAD_H) != 0u;
    bool has_grad   = has_grad_v || has_grad_h;

    int32_t r_q4  = map_u_q4(st, c->radius);
    int32_t bw_q4 = has_border ? map_u_q4(st, c->border_w) : 0;
    int32_t hx_q4 = w_q4 >> 1;
    int32_t hy_q4 = h_q4 >> 1;
    int32_t cx_q4 = x0_q4 + hx_q4;
    int32_t cy_q4 = y0_q4 + hy_q4;

    if (r_q4 < 0) r_q4 = 0;
    int32_t max_r = imin32(hx_q4, hy_q4);
    if (r_q4 > max_r) r_q4 = max_r;

    int32_t px0 = imax32(st->clip_x0, (x0_q4 - 8) >> 4);
    int32_t py0 = imax32(st->clip_y0, (y0_q4 - 8) >> 4);
    int32_t px1 = imin32(st->clip_x1, (x1_q4 + 23) >> 4);
    int32_t py1 = imin32(st->clip_y1, (y1_q4 + 23) >> 4);
    if (px0 >= px1 || py0 >= py1) return;

    gsp_sink_t *s = st->s;
    gsp_native_col_t nfill = s->ops->pack_color(c->fill_col);
    gsp_native_col_t nbord = has_border ? s->ops->pack_color(c->border_col) : 0u;
    bool fill_vis = GSP_COL_A(c->fill_col) > 0u || (has_grad && GSP_COL_A(fill_col2) > 0u);

    /* Fast integer span path for solid axis-aligned rect */
    if (r_q4 == 0 && !has_border && !has_grad &&
        (x0_q4 & 15) == 0 && (y0_q4 & 15) == 0 && (x1_q4 & 15) == 0 && (y1_q4 & 15) == 0) {
        if (!fill_vis) return;
        int32_t sx0 = imax32(st->clip_x0, x0_q4 >> 4);
        int32_t sy0 = imax32(st->clip_y0, y0_q4 >> 4);
        int32_t sx1 = imin32(st->clip_x1, x1_q4 >> 4);
        int32_t sy1 = imin32(st->clip_y1, y1_q4 >> 4);
        for (int32_t y = sy0; y < sy1; y++) {
            s->ops->blend_span(s, sx0, sx1, y, nfill, 255u, st->blend);
        }
        return;
    }

    /* Precompute 32-bit gradient reciprocals ONCE outside pixel loops (0 div in loop!). */
    uint32_t inv_h_q16 = has_grad_v ? ((256u << 16) / (uint32_t)h_q4) : 0u;
    uint32_t inv_w_q16 = has_grad_h ? ((256u << 16) / (uint32_t)w_q4) : 0u;

    int32_t bx_q4 = hx_q4 - r_q4;
    int32_t by_q4 = hy_q4 - r_q4;

    if (!has_grad_h) {
        r2_aa_t ro_aa, ri_aa;
        r2_aa_init(&ro_aa, r_q4);
        r2_aa_init(&ri_aa, has_border ? (r_q4 - bw_q4) : 0);

        /* Split EVERY row into [left corner/border] + [straight middle span] + [right corner/border].
         * For integer-aligned straight vertical sides (qy_q4 <= 0 and strictly inside top/bottom
         * border), emit pure 1D spans directly without touching rrect_corner_seg! */
        bool    int_x  = ((x0_q4 & 15) == 0 && (x1_q4 & 15) == 0 && (!has_border || (bw_q4 & 15) == 0));
        int32_t sx0    = imax32(st->clip_x0, x0_q4 >> 4);
        int32_t sx1    = imin32(st->clip_x1, x1_q4 >> 4);
        int32_t bw_px  = bw_q4 >> 4;
        int32_t ix0    = iclamp32((x0_q4 >> 4) + bw_px, sx0, sx1);
        int32_t ix1    = iclamp32((x1_q4 >> 4) - bw_px, ix0, sx1);

        int32_t margin = imax32(r_q4, has_border ? (bw_q4 + 8) : 0) + 8;
        int32_t mid_x0 = imax32(px0, (x0_q4 + margin + 8) >> 4);
        int32_t mid_x1 = imin32(px1, (x1_q4 - margin - 8) >> 4);
        bool has_mid   = (mid_x0 < mid_x1);

        for (int32_t y = py0; y < py1; y++) {
            int32_t py_q4  = (y << 4) + 8;
            int32_t dy_q4  = iabs32(py_q4 - cy_q4);
            int32_t qy_q4  = dy_q4 - by_q4;
            int32_t sd_row = dy_q4 - hy_q4;

            gsp_native_col_t row_fill = nfill;
            if (has_grad_v) {
                int32_t t256 = (int32_t)(((int64_t)(py_q4 - y0_q4) * (int64_t)inv_h_q16) >> 16);
                row_fill = s->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));
            }

            if (int_x && qy_q4 <= 0 && (sd_row + bw_q4) <= -8) {
                if (!has_border) {
                    if (fill_vis && sx0 < sx1) {
                        s->ops->blend_span(s, sx0, sx1, y, row_fill, 255u, st->blend);
                    }
                } else {
                    if (sx0 < ix0) s->ops->blend_span(s, sx0, ix0, y, nbord, 255u, st->blend);
                    if (ix0 < ix1 && fill_vis) {
                        s->ops->blend_span(s, ix0, ix1, y, row_fill, 255u, st->blend);
                    }
                    if (ix1 < sx1) s->ops->blend_span(s, ix1, sx1, y, nbord, 255u, st->blend);
                }
                continue;
            }

            if (has_mid) {
                if (px0 < mid_x0) {
                    rrect_corner_seg(st, px0, mid_x0, y, cx_q4, bx_q4, qy_q4,
                                     r_q4, bw_q4, &ro_aa, &ri_aa,
                                     has_border, fill_vis, row_fill, nbord);
                }

                uint8_t cov_out = sdf_cov(sd_row);
                if (cov_out > 0u) {
                    if (!has_border) {
                        if (fill_vis) s->ops->blend_span(s, mid_x0, mid_x1, y, row_fill, cov_out, st->blend);
                    } else {
                        uint8_t cov_in = sdf_cov(sd_row + bw_q4);
                        if (cov_in > 0u && fill_vis) {
                            s->ops->blend_span(s, mid_x0, mid_x1, y, row_fill, cov_in, st->blend);
                        }
                        uint8_t cov_b = (cov_out > cov_in) ? (uint8_t)(cov_out - cov_in) : 0u;
                        if (cov_b > 0u) {
                            s->ops->blend_span(s, mid_x0, mid_x1, y, nbord, cov_b, st->blend);
                        }
                    }
                }

                if (mid_x1 < px1) {
                    rrect_corner_seg(st, mid_x1, px1, y, cx_q4, bx_q4, qy_q4,
                                     r_q4, bw_q4, &ro_aa, &ri_aa,
                                     has_border, fill_vis, row_fill, nbord);
                }
            } else {
                rrect_corner_seg(st, px0, px1, y, cx_q4, bx_q4, qy_q4,
                                 r_q4, bw_q4, &ro_aa, &ri_aa,
                                 has_border, fill_vis, row_fill, nbord);
            }
        }
        return;
    }

    /* Horizontal gradient path (per-pixel fill color) */
    for (int32_t y = py0; y < py1; y++) {
        int32_t py_q4 = (y << 4) + 8;
        int32_t dy_q4 = iabs32(py_q4 - cy_q4);
        int32_t qy_q4 = dy_q4 - by_q4;

        for (int32_t x = px0; x < px1; x++) {
            int32_t px_q4 = (x << 4) + 8;
            int32_t qx_q4 = iabs32(px_q4 - cx_q4) - bx_q4;

            int32_t sd_out;
            if (qx_q4 > 0 && qy_q4 > 0) {
                uint64_t d2 = (uint64_t)qx_q4 * (uint64_t)qx_q4 + (uint64_t)qy_q4 * (uint64_t)qy_q4;
                sd_out = (int32_t)isqrt64(d2) - r_q4;
            } else {
                sd_out = imax32(qx_q4, qy_q4) - r_q4;
            }

            uint8_t cov_out = sdf_cov(sd_out);
            if (cov_out == 0u) continue;

            int32_t t256 = (int32_t)(((int64_t)(px_q4 - x0_q4) * (int64_t)inv_w_q16) >> 16);
            gsp_native_col_t px_fill = s->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));

            if (!has_border) {
                if (fill_vis) s->ops->blend_px(s, x, y, px_fill, cov_out, st->blend);
            } else {
                uint8_t cov_in = sdf_cov(sd_out + bw_q4);
                if (cov_in > 0u && fill_vis) s->ops->blend_px(s, x, y, px_fill, cov_in, st->blend);
                uint8_t cov_b = (cov_out > cov_in) ? (uint8_t)(cov_out - cov_in) : 0u;
                if (cov_b > 0u) s->ops->blend_px(s, x, y, nbord, cov_b, st->blend);
            }
        }
    }
}

/* ============================================================================
 * OP_ARC (Annulus Scanline Clip + Half-Plane CSG Sector + Cov-Span: 0 atan2!)
 * ============================================================================ */

static void arc_eval_seg(const rast_state_t *st, int32_t sx0, int32_t sx1, int32_t y,
                         int32_t cx_q4, int32_t dy, uint64_t dy2,
                         int32_t ro_q4, int32_t ri_q4, uint64_t ro_lim2, uint64_t ri_lim2,
                         const r2_aa_t *ro_aa, const r2_aa_t *ri_aa, const r2_aa_t *cap_aa,
                         bool small32, bool full, bool reflex, bool round_cap,
                         int32_t c0_q14, int32_t s0_q14, int32_t c1_q14, int32_t s1_q14,
                         int32_t cap0_x, int32_t cap0_y, int32_t cap1_x, int32_t cap1_y,
                         int32_t r_cap_q4, gsp_native_col_t ncol)
{
    gsp_sink_t *s = st->s;
    uint8_t cov_buf[64];
    int32_t py_q4 = (y << 4) + 8;
    int32_t cap_lim = r_cap_q4 + 12;
    int32_t ey0 = py_q4 - cap0_y;
    int32_t ey1 = py_q4 - cap1_y;
    bool near_cap0_y = round_cap && (iabs32(ey0) <= cap_lim);
    bool near_cap1_y = round_cap && (iabs32(ey1) <= cap_lim);

    int32_t step_p0 =  s0_q14 << 4;
    int32_t step_p1 = -(s1_q14 << 4);

    if (small32) {
        uint32_t dy2_32     = (uint32_t)dy2;
        uint32_t ro_lim2_32 = (uint32_t)ro_lim2;
        uint32_t ri_lim2_32 = (uint32_t)ri_lim2;
        bool     rad_fast   = ro_aa->fast && (ri_q4 == 0 || ri_aa->fast);

        for (int32_t x0 = sx0; x0 < sx1; x0 += 64) {
            int32_t x1 = imin32(sx1, x0 + 64);
            int32_t dx = ((x0 << 4) + 8) - cx_q4;
            int32_t p0_num = !full ? (dx * s0_q14 - dy * c0_q14) : 0;
            int32_t p1_num = !full ? (dy * c1_q14 - dx * s1_q14) : 0;
            int32_t lo = -1, hi = 0;

            for (int32_t x = x0; x < x1; x++, dx += 16) {
                int32_t i = x - x0;
                uint8_t cov = 0u;

                int32_t sd_sec = -1024;
                if (!full) {
                    int32_t p0 = p0_num >> 14;
                    int32_t p1 = p1_num >> 14;
                    p0_num += step_p0;
                    p1_num += step_p1;
                    sd_sec = reflex ? imin32(p0, p1) : imax32(p0, p1);
                    if (!round_cap && sd_sec >= 8) {
                        cov_buf[i] = 0u;
                        continue;
                    }
                }

                uint32_t d2 = (uint32_t)(dx * dx) + dy2_32;
                if (d2 > ro_lim2_32 || (ri_lim2_32 > 0u && d2 < ri_lim2_32)) {
                    cov_buf[i] = 0u;
                    continue;
                }

                if (!full && round_cap && sd_sec > 0) {
                    int32_t px_q4 = cx_q4 + dx;
                    uint32_t dc2 = 0xFFFFFFFFu;
                    if (near_cap0_y) {
                        int32_t ex0 = px_q4 - cap0_x;
                        if (iabs32(ex0) <= cap_lim) {
                            dc2 = (uint32_t)(ex0 * ex0 + ey0 * ey0);
                        }
                    }
                    if (near_cap1_y) {
                        int32_t ex1 = px_q4 - cap1_x;
                        if (iabs32(ex1) <= cap_lim) {
                            uint32_t dc1 = (uint32_t)(ex1 * ex1 + ey1 * ey1);
                            if (dc1 < dc2) dc2 = dc1;
                        }
                    }
                    if (dc2 != 0xFFFFFFFFu) {
                        cov = cap_aa->fast
                            ? r2_aa_cov(cap_aa, dc2)
                            : sdf_cov((int32_t)isqrt32(dc2) - r_cap_q4);
                    }
                } else if (rad_fast) {
                    /* Exact squared-distance annulus AA: 0 isqrt32 calls on interior AND edges! */
                    int32_t sd_o   = r2_aa_sd(ro_aa, d2);
                    int32_t sd_i   = (ri_q4 > 0) ? -r2_aa_sd(ri_aa, d2) : -8;
                    int32_t sd_rad = imax32(sd_o, sd_i);
                    int32_t sd     = (!full && !round_cap) ? imax32(sd_rad, sd_sec) : sd_rad;
                    cov = sdf_cov(sd);
                } else {
                    int32_t d = (int32_t)isqrt32(d2);
                    int32_t sd_rad = (ri_q4 > 0) ? imax32(d - ro_q4, ri_q4 - d) : (d - ro_q4);
                    int32_t sd = (!full && !round_cap) ? imax32(sd_rad, sd_sec) : sd_rad;
                    cov = sdf_cov(sd);
                }

                cov_buf[i] = cov;
                if (cov > 0u) { if (lo < 0) lo = i; hi = i + 1; }
            }

            if (lo >= 0) {
                emit_cov_span(s, x0 + lo, x0 + hi, y, ncol, cov_buf + lo, st->blend);
            }
        }
        return;
    }

    for (int32_t x0 = sx0; x0 < sx1; x0 += 64) {
        int32_t x1 = imin32(sx1, x0 + 64);
        int32_t dx = ((x0 << 4) + 8) - cx_q4;
        int64_t p0_num = !full ? ((int64_t)dx * s0_q14 - (int64_t)dy * c0_q14) : 0;
        int64_t p1_num = !full ? ((int64_t)dy * c1_q14 - (int64_t)dx * s1_q14) : 0;
        int32_t lo = -1, hi = 0;

        for (int32_t x = x0; x < x1; x++, dx += 16) {
            int32_t i = x - x0;
            uint8_t cov = 0u;

            int32_t sd_sec = -1024;
            if (!full) {
                int32_t p0 = (int32_t)(p0_num >> 14);
                int32_t p1 = (int32_t)(p1_num >> 14);
                p0_num += step_p0;
                p1_num += step_p1;
                sd_sec = reflex ? imin32(p0, p1) : imax32(p0, p1);
                if (!round_cap && sd_sec >= 8) {
                    cov_buf[i] = 0u;
                    continue;
                }
            }

            uint64_t d2 = (uint64_t)(int64_t)dx * (uint64_t)(int64_t)dx + dy2;
            if (d2 > ro_lim2 || (ri_lim2 > 0u && d2 < ri_lim2)) {
                cov_buf[i] = 0u;
                continue;
            }
            int32_t sd;
            if (!full && round_cap && sd_sec > 0) {
                int32_t px_q4 = cx_q4 + dx;
                int64_t ex0 = px_q4 - cap0_x, ex1 = px_q4 - cap1_x;
                uint64_t dc0 = (uint64_t)(ex0 * ex0 + (int64_t)ey0 * ey0);
                uint64_t dc1 = (uint64_t)(ex1 * ex1 + (int64_t)ey1 * ey1);
                sd = (int32_t)isqrt64(dc0 < dc1 ? dc0 : dc1) - r_cap_q4;
            } else {
                int32_t d = (int32_t)isqrt64(d2);
                int32_t sd_rad = (ri_q4 > 0) ? imax32(d - ro_q4, ri_q4 - d) : (d - ro_q4);
                sd = (!full && !round_cap) ? imax32(sd_rad, sd_sec) : sd_rad;
            }
            cov = sdf_cov(sd);
            cov_buf[i] = cov;
            if (cov > 0u) { if (lo < 0) lo = i; hi = i + 1; }
        }

        if (lo >= 0) {
            emit_cov_span(s, x0 + lo, x0 + hi, y, ncol, cov_buf + lo, st->blend);
        }
    }
}

static void draw_arc(const rast_state_t *st, const gsp_cmd_arc_t *c)
{
    if (c->r_outer <= 0 || c->sweep_ddeg == 0 || GSP_COL_A(c->col) == 0u) return;

    int32_t cx_q4 = map_x_q4(st, c->cx);
    int32_t cy_q4 = map_y_q4(st, c->cy);
    int32_t ro_q4 = map_u_q4(st, c->r_outer);
    int32_t ri_q4 = map_u_q4(st, c->r_inner);
    if (ri_q4 < 0) ri_q4 = 0;
    if (ro_q4 <= ri_q4) return;

    /* Reject out-of-clip arcs BEFORE trig & color packing! */
    int32_t pad = ro_q4 + 24;
    int32_t px0 = imax32(st->clip_x0, (cx_q4 - pad) >> 4);
    int32_t py0 = imax32(st->clip_y0, (cy_q4 - pad) >> 4);
    int32_t px1 = imin32(st->clip_x1, (cx_q4 + pad) >> 4);
    int32_t py1 = imin32(st->clip_y1, (cy_q4 + pad) >> 4);
    if (px0 >= px1 || py0 >= py1) return;

    int32_t start = c->start_ddeg;
    int32_t sweep = c->sweep_ddeg;
    bool full = (iabs32(sweep) >= 3600);
    if (!full && sweep < 0) { start += sweep; sweep = -sweep; }
    start %= 3600;
    if (start < 0) start += 3600;
    bool reflex = (!full) && (sweep > 1800);

    bool round_cap = (!full) && ((c->hdr.flags & GSP_ARC_ROUND_CAP) != 0u) && (ri_q4 > 0);
    int32_t r_mid_q4 = (ro_q4 + ri_q4) >> 1;
    int32_t r_cap_q4 = (ro_q4 - ri_q4) >> 1;

    int32_t cap0_x = 0, cap0_y = 0, cap1_x = 0, cap1_y = 0;
    int32_t c0_q14 = 0, s0_q14 = 0, c1_q14 = 0, s1_q14 = 0;
    if (!full) {
        c0_q14 = cos_ddeg_q14(start);
        s0_q14 = sin_ddeg_q14(start);
        c1_q14 = cos_ddeg_q14(start + sweep);
        s1_q14 = sin_ddeg_q14(start + sweep);
        if (round_cap) {
            cap0_x = cx_q4 + (int32_t)(((int64_t)r_mid_q4 * c0_q14) >> 14);
            cap0_y = cy_q4 + (int32_t)(((int64_t)r_mid_q4 * s0_q14) >> 14);
            cap1_x = cx_q4 + (int32_t)(((int64_t)r_mid_q4 * c1_q14) >> 14);
            cap1_y = cy_q4 + (int32_t)(((int64_t)r_mid_q4 * s1_q14) >> 14);
        }
    }

    gsp_native_col_t ncol = st->s->ops->pack_color(c->col);

    int32_t ri_lim = (ri_q4 > 16) ? (ri_q4 - 16) : 0;
    int32_t ro_lim = ro_q4 + 16;
    uint64_t ro_lim2 = (uint64_t)ro_lim * (uint64_t)ro_lim;
    uint64_t ri_lim2 = (uint64_t)ri_lim * (uint64_t)ri_lim;
    bool small32 = (ro_q4 < 30000);
    r2_aa_t ro_aa, ri_aa, cap_aa;
    r2_aa_init(&ro_aa, ro_q4);
    r2_aa_init(&ri_aa, ri_q4);
    r2_aa_init(&cap_aa, round_cap ? r_cap_q4 : 0);

    for (int32_t y = py0; y < py1; y++) {
        int32_t py_q4 = (y << 4) + 8;
        int32_t dy = py_q4 - cy_q4;
        uint64_t dy2 = (uint64_t)(int64_t)dy * (uint64_t)(int64_t)dy;
        if (dy2 > ro_lim2) continue;

        /* Scanline annulus x-interval clipping: skips 85%+ empty inner/outer AABB pixels! */
        int32_t x_out = small32
            ? (int32_t)isqrt32((uint32_t)(ro_lim2 - dy2))
            : (int32_t)isqrt64(ro_lim2 - dy2);
        int32_t lx0 = imax32(px0, (cx_q4 - x_out - 16) >> 4);
        int32_t rx1 = imin32(px1, (cx_q4 + x_out + 23) >> 4);
        if (lx0 >= rx1) continue;

        if (ri_lim > 0 && dy2 < ri_lim2) {
            int32_t x_in = small32
                ? (int32_t)isqrt32((uint32_t)(ri_lim2 - dy2))
                : (int32_t)isqrt64(ri_lim2 - dy2);
            int32_t hole_l = (cx_q4 - x_in + 16) >> 4;
            int32_t hole_r = (cx_q4 + x_in - 8)  >> 4;
            if (hole_l < hole_r) {
                int32_t l_end = imin32(rx1, hole_l);
                int32_t r_beg = imax32(lx0, hole_r);
                if (lx0 < l_end) {
                    arc_eval_seg(st, lx0, l_end, y, cx_q4, dy, dy2, ro_q4, ri_q4,
                                 ro_lim2, ri_lim2, &ro_aa, &ri_aa, &cap_aa, small32, full, reflex,
                                 round_cap, c0_q14, s0_q14, c1_q14, s1_q14,
                                 cap0_x, cap0_y, cap1_x, cap1_y, r_cap_q4, ncol);
                }
                if (r_beg < rx1) {
                    arc_eval_seg(st, r_beg, rx1, y, cx_q4, dy, dy2, ro_q4, ri_q4,
                                 ro_lim2, ri_lim2, &ro_aa, &ri_aa, &cap_aa, small32, full, reflex,
                                 round_cap, c0_q14, s0_q14, c1_q14, s1_q14,
                                 cap0_x, cap0_y, cap1_x, cap1_y, r_cap_q4, ncol);
                }
                continue;
            }
        }

        arc_eval_seg(st, lx0, rx1, y, cx_q4, dy, dy2, ro_q4, ri_q4,
                     ro_lim2, ri_lim2, &ro_aa, &ri_aa, &cap_aa, small32, full, reflex, round_cap,
                     c0_q14, s0_q14, c1_q14, s1_q14, cap0_x, cap0_y, cap1_x, cap1_y,
                     r_cap_q4, ncol);
    }
}

/* ============================================================================
 * OP_POLY (Scanline X-Clipped Capsule SDF + Incremental Step + Cov-Span)
 * ============================================================================ */

static void draw_capsule_seg(const rast_state_t *st,
                             int32_t ax, int32_t ay, int32_t bx, int32_t by,
                             int32_t half_w_q4, gsp_native_col_t ncol, bool round_cap)
{
    int32_t pad = half_w_q4 + 24;
    int32_t px0 = imax32(st->clip_x0, (imin32(ax, bx) - pad) >> 4);
    int32_t py0 = imax32(st->clip_y0, (imin32(ay, by) - pad) >> 4);
    int32_t px1 = imin32(st->clip_x1, (imax32(ax, bx) + pad) >> 4);
    int32_t py1 = imin32(st->clip_y1, (imax32(ay, by) + pad) >> 4);
    if (px0 >= px1 || py0 >= py1) return;

    int32_t abx = bx - ax;
    int32_t aby = by - ay;
    int32_t ab_len;
    if (iabs32(abx) < 46340 && iabs32(aby) < 46340) {
        uint32_t ab2 = (uint32_t)(abx * abx + aby * aby);
        ab_len = (ab2 > 0u) ? (int32_t)isqrt32(ab2) : 0;
    } else {
        uint64_t ab2 = (uint64_t)(int64_t)abx * (uint64_t)(int64_t)abx +
                       (uint64_t)(int64_t)aby * (uint64_t)(int64_t)aby;
        ab_len = (ab2 > 0u) ? (int32_t)isqrt64(ab2) : 0;
    }

    /* Precompute unit tangent (ux, uy) in Q14 using ONLY 32-bit division ONCE per segment! */
    int32_t ux_q14 = 0, uy_q14 = 0;
    if (ab_len > 0) {
        int32_t sx = abx, sy = aby, sl = ab_len;
        while (iabs32(sx) > 65535 || iabs32(sy) > 65535) { sx >>= 1; sy >>= 1; sl >>= 1; }
        if (sl <= 0) sl = 1;
        ux_q14 = (sx << 14) / sl;
        uy_q14 = (sy << 14) / sl;
    }

    int32_t r_lim = half_w_q4 + 12;
    uint32_t r_lim2 = (uint32_t)r_lim * (uint32_t)r_lim;
    r2_aa_t cap_aa;
    r2_aa_init(&cap_aa, round_cap ? half_w_q4 : 0);

    /* Exact scanline x-interval clipping for non-horizontal segments (|abx| <= 16*|aby|).
     * Eliminates ~75-94% of empty AABB pixels while 100% containing both round caps. */
    bool    use_xclip = false;
    int32_t slope_q12 = 0;
    int32_t x_pad_q4  = 0;
    int32_t abs_uy    = iabs32(uy_q14);
    if (ab_len > 0 && abs_uy >= 1024 && iabs32(aby) > 0 && iabs32(abx) <= iabs32(aby) * 16) {
        int32_t sx = abx, sy = aby;
        while (iabs32(sx) > 524287) { sx >>= 1; sy >>= 1; }
        if (sy != 0) {
            slope_q12 = (sx << 12) / sy;
            x_pad_q4  = (int32_t)((((uint32_t)(r_lim + 4) << 14) + (uint32_t)abs_uy - 1u) /
                                  (uint32_t)abs_uy) + 24;
            use_xclip = true;
        }
    }

    int32_t step_along = ux_q14 << 4;
    int32_t step_perp  = uy_q14 << 4;
    gsp_sink_t *s = st->s;
    uint8_t cov_buf[64];

    for (int32_t y = py0; y < py1; y++) {
        int32_t apy = ((y << 4) + 8) - ay;
        int32_t rx0 = px0, rx1 = px1;
        if (use_xclip) {
            int32_t px_mid = ax + (int32_t)(((int64_t)apy * slope_q12) >> 12);
            rx0 = imax32(px0, (px_mid - x_pad_q4) >> 4);
            rx1 = imin32(px1, (px_mid + x_pad_q4 + 15) >> 4);
            if (rx0 >= rx1) continue;
        }

        for (int32_t x0 = rx0; x0 < rx1; x0 += 64) {
            int32_t x1 = imin32(rx1, x0 + 64);
            int32_t apx0 = ((x0 << 4) + 8) - ax;
            int32_t lo = -1, hi = 0;

            /* Pure 32-bit incremental stepping whenever coordinates fit safely (< 32000 Q4 = 2000 px). */
            if (ab_len > 0 && iabs32(apy) < 32000 &&
                iabs32(apx0) < 30000 && iabs32(apx0 + ((x1 - x0) << 4)) < 30000) {
                int32_t along_num = apx0 * ux_q14 + apy * uy_q14;
                int32_t perp_num  = apx0 * uy_q14 - apy * ux_q14;
                for (int32_t x = x0; x < x1; x++) {
                    int32_t i = x - x0;
                    uint8_t cov = 0u;
                    int32_t along = along_num >> 14;
                    int32_t perp  = iabs32(perp_num >> 14);
                    along_num += step_along;
                    perp_num  += step_perp;

                    if (perp <= r_lim) {
                        if (along >= 0 && along <= ab_len) {
                            cov = sdf_cov(perp - half_w_q4);
                        } else {
                            int32_t ex = (along < 0) ? -along : (along - ab_len);
                            if (ex <= r_lim) {
                                if (round_cap) {
                                    uint32_t d2 = (uint32_t)ex * (uint32_t)ex +
                                                  (uint32_t)perp * (uint32_t)perp;
                                    if (cap_aa.fast) {
                                        cov = r2_aa_cov(&cap_aa, d2);
                                    } else if (d2 <= r_lim2) {
                                        cov = sdf_cov((int32_t)isqrt32(d2) - half_w_q4);
                                    }
                                } else {
                                    cov = sdf_cov(imax32(perp - half_w_q4, ex));
                                }
                            }
                        }
                    }
                    cov_buf[i] = cov;
                    if (cov > 0u) { if (lo < 0) lo = i; hi = i + 1; }
                }
            } else {
                int64_t along_num = (ab_len > 0) ? ((int64_t)apx0 * ux_q14 + (int64_t)apy * uy_q14) : 0;
                int64_t perp_num  = (ab_len > 0) ? ((int64_t)apx0 * uy_q14 - (int64_t)apy * ux_q14) : 0;
                for (int32_t x = x0; x < x1; x++) {
                    int32_t i = x - x0;
                    uint8_t cov = 0u;
                    if (ab_len == 0) {
                        int32_t apx = ((x << 4) + 8) - ax;
                        uint64_t d2 = (uint64_t)(int64_t)apx * (uint64_t)(int64_t)apx +
                                      (uint64_t)(int64_t)apy * (uint64_t)(int64_t)apy;
                        if (d2 <= r_lim2) {
                            cov = sdf_cov((int32_t)isqrt32((uint32_t)d2) - half_w_q4);
                        }
                    } else {
                        int32_t along = (int32_t)(along_num >> 14);
                        int32_t perp  = iabs32((int32_t)(perp_num >> 14));
                        along_num += step_along;
                        perp_num  += step_perp;

                        if (perp <= r_lim) {
                            if (along >= 0 && along <= ab_len) {
                                cov = sdf_cov(perp - half_w_q4);
                            } else {
                                int32_t ex = (along < 0) ? -along : (along - ab_len);
                                if (ex <= r_lim) {
                                    if (round_cap) {
                                        uint32_t d2 = (uint32_t)ex * (uint32_t)ex +
                                                      (uint32_t)perp * (uint32_t)perp;
                                        if (d2 <= r_lim2) {
                                            cov = sdf_cov((int32_t)isqrt32(d2) - half_w_q4);
                                        }
                                    } else {
                                        cov = sdf_cov(imax32(perp - half_w_q4, ex));
                                    }
                                }
                            }
                        }
                    }
                    cov_buf[i] = cov;
                    if (cov > 0u) { if (lo < 0) lo = i; hi = i + 1; }
                }
            }

            if (lo >= 0) {
                emit_cov_span(s, x0 + lo, x0 + hi, y, ncol, cov_buf + lo, st->blend);
            }
        }
    }
}

static void draw_poly(const rast_state_t *st, const gsp_cmd_poly_t *c,
                      bool has_halo, const gsp_poly_halo_t *halo, const gsp_pt_t *pts)
{
    if (c->count < 2u || c->width <= 0) return;
    bool closed    = (c->hdr.flags & GSP_POLY_CLOSED) != 0u;
    bool round_cap = (c->hdr.flags & GSP_POLY_ROUND_CAP) != 0u;
    uint32_t segs  = closed ? c->count : (uint32_t)(c->count - 1u);

    int32_t half_w = map_u_q4(st, c->width) >> 1;
    if (half_w < 4) half_w = 4;
    bool do_halo = has_halo && halo->halo_w > 0 && GSP_COL_A(halo->halo_col) > 0u;
    int32_t hw   = do_halo ? (half_w + map_u_q4(st, halo->halo_w)) : half_w;

    /* Whole-polyline bounding-box reject BEFORE pack_color and segment loops! */
    int32_t min_x = map_x_q4(st, pts[0].x), max_x = min_x;
    int32_t min_y = map_y_q4(st, pts[0].y), max_y = min_y;
    for (uint32_t i = 1u; i < c->count; i++) {
        int32_t mx = map_x_q4(st, pts[i].x);
        int32_t my = map_y_q4(st, pts[i].y);
        if (mx < min_x) min_x = mx;
        if (mx > max_x) max_x = mx;
        if (my < min_y) min_y = my;
        if (my > max_y) max_y = my;
    }
    int32_t bpad = hw + 24;
    if (((max_x + bpad) >> 4) <= st->clip_x0 || ((min_x - bpad) >> 4) >= st->clip_x1 ||
        ((max_y + bpad) >> 4) <= st->clip_y0 || ((min_y - bpad) >> 4) >= st->clip_y1) {
        return;
    }

    if (do_halo) {
        gsp_native_col_t nhalo = st->s->ops->pack_color(halo->halo_col);
        for (uint32_t i = 0; i < segs; i++) {
            const gsp_pt_t *p0 = &pts[i];
            const gsp_pt_t *p1 = &pts[(i + 1u) % c->count];
            draw_capsule_seg(st, map_x_q4(st, p0->x), map_y_q4(st, p0->y),
                             map_x_q4(st, p1->x), map_y_q4(st, p1->y), hw, nhalo, true);
        }
    }

    if (GSP_COL_A(c->col) > 0u) {
        gsp_native_col_t ncol = st->s->ops->pack_color(c->col);
        for (uint32_t i = 0; i < segs; i++) {
            const gsp_pt_t *p0 = &pts[i];
            const gsp_pt_t *p1 = &pts[(i + 1u) % c->count];
            draw_capsule_seg(st, map_x_q4(st, p0->x), map_y_q4(st, p0->y),
                             map_x_q4(st, p1->x), map_y_q4(st, p1->y),
                             half_w, ncol, round_cap || (segs > 1u));
        }
    }
}

/* ============================================================================
 * OP_TRIS (Incremental Edge-Function Flat & Reciprocal-Interpolated Gouraud)
 * ============================================================================ */

static inline int64_t edge_fn(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t px, int32_t py)
{
    return (int64_t)(bx - ax) * (int64_t)(py - ay) - (int64_t)(by - ay) * (int64_t)(px - ax);
}

static void draw_one_tri(const rast_state_t *st,
                         int32_t x0, int32_t y0, gsp_color_t c0,
                         int32_t x1, int32_t y1, gsp_color_t c1,
                         int32_t x2, int32_t y2, gsp_color_t c2,
                         bool per_vtx, gsp_native_col_t nflat)
{
    int64_t area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;
    if (area < 0) {
        int32_t tx = x1; x1 = x2; x2 = tx;
        int32_t ty = y1; y1 = y2; y2 = ty;
        gsp_color_t tc = c1; c1 = c2; c2 = tc;
        area = -area;
    }

    int32_t min_x = imax32(st->clip_x0, imin32(x0, imin32(x1, x2)) >> 4);
    int32_t min_y = imax32(st->clip_y0, imin32(y0, imin32(y1, y2)) >> 4);
    int32_t max_x = imin32(st->clip_x1, (imax32(x0, imax32(x1, x2)) + 15) >> 4);
    int32_t max_y = imin32(st->clip_y1, (imax32(y0, imax32(y1, y2)) + 15) >> 4);
    if (min_x >= max_x || min_y >= max_y) return;

    /* Precompute 32-bit reciprocal of area ONCE per Gouraud triangle (0 div in loop!). */
    uint32_t a_shift = 0u;
    uint32_t inv_area_q24 = 0u;
    if (per_vtx) {
        uint64_t a = (uint64_t)area;
        while (a > 0x00FFFFFFu) { a >>= 1; a_shift++; }
        if (a == 0u) a = 1u;
        inv_area_q24 = (1u << 24) / (uint32_t)a;
    }

    int64_t bias0 = ((y1 < y2) || (y1 == y2 && x1 > x2)) ? 0 : -1;
    int64_t bias1 = ((y2 < y0) || (y2 == y0 && x2 > x0)) ? 0 : -1;
    int64_t bias2 = ((y0 < y1) || (y0 == y1 && x0 > x1)) ? 0 : -1;

    /* Incremental horizontal edge steps (eliminates 6 int64 multiplies per pixel!). */
    int64_t dw0_dx = (int64_t)(y1 - y2) << 4;
    int64_t dw1_dx = (int64_t)(y2 - y0) << 4;
    int64_t dw2_dx = (int64_t)(y0 - y1) << 4;
    int32_t px_start = (min_x << 4) + 8;

    gsp_sink_t *s = st->s;
    for (int32_t y = min_y; y < max_y; y++) {
        int32_t py = (y << 4) + 8;
        int64_t w0 = edge_fn(x1, y1, x2, y2, px_start, py) + bias0;
        int64_t w1 = edge_fn(x2, y2, x0, y0, px_start, py) + bias1;
        int64_t w2 = edge_fn(x0, y0, x1, y1, px_start, py) + bias2;

        int32_t span_start = -1;
        for (int32_t x = min_x; x < max_x; x++) {
            if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                if (!per_vtx) {
                    if (span_start < 0) span_start = x;
                } else {
                    uint32_t u0 = (uint32_t)(((uint64_t)(w0 >> a_shift) * inv_area_q24) >> 16);
                    uint32_t u1 = (uint32_t)(((uint64_t)(w1 >> a_shift) * inv_area_q24) >> 16);
                    uint32_t u2 = (u0 + u1 < 256u) ? (256u - u0 - u1) : 0u;
                    uint32_t a  = (u0 * GSP_COL_A(c0) + u1 * GSP_COL_A(c1) + u2 * GSP_COL_A(c2) + 128u) >> 8;
                    uint32_t r  = (u0 * GSP_COL_R(c0) + u1 * GSP_COL_R(c1) + u2 * GSP_COL_R(c2) + 128u) >> 8;
                    uint32_t g  = (u0 * GSP_COL_G(c0) + u1 * GSP_COL_G(c1) + u2 * GSP_COL_G(c2) + 128u) >> 8;
                    uint32_t b  = (u0 * GSP_COL_B(c0) + u1 * GSP_COL_B(c1) + u2 * GSP_COL_B(c2) + 128u) >> 8;
                    if (a > 255u) a = 255u;
                    if (r > 255u) r = 255u;
                    if (g > 255u) g = 255u;
                    if (b > 255u) b = 255u;
                    s->ops->blend_px(s, x, y, s->ops->pack_color(GSP_ARGB(a, r, g, b)), 255u, st->blend);
                }
            } else if (span_start >= 0) {
                s->ops->blend_span(s, span_start, x, y, nflat, 255u, st->blend);
                span_start = -1;
            }
            w0 += dw0_dx;
            w1 += dw1_dx;
            w2 += dw2_dx;
        }
        if (span_start >= 0) {
            s->ops->blend_span(s, span_start, max_x, y, nflat, 255u, st->blend);
        }
    }
}

static void draw_tris(const rast_state_t *st, const gsp_cmd_tris_t *c, const void *vdata)
{
    if (c->count < 3u) return;
    bool per_vtx = (c->hdr.flags & GSP_TRIS_VERTEX_COL) != 0u;
    uint8_t mode = c->hdr.flags & GSP_TRIS_MODE_MASK;
    gsp_native_col_t nflat = per_vtx ? 0u : st->s->ops->pack_color(c->flat_col);
    if (!per_vtx && GSP_COL_A(c->flat_col) == 0u) return;

    const gsp_pt_t  *pts = (const gsp_pt_t *)vdata;
    const gsp_vtx_t *vtx = (const gsp_vtx_t *)vdata;
    uint32_t step    = (mode == GSP_TRIS_LIST) ? 3u : 1u;
    uint32_t start_i = (mode == GSP_TRIS_LIST) ? 0u : 2u;

    for (uint32_t i = start_i; i < c->count; i += step) {
        uint32_t i0, i1, i2;
        if (mode == GSP_TRIS_LIST) {
            if (i + 2u >= c->count) break;
            i0 = i; i1 = i + 1u; i2 = i + 2u;
        } else if (mode == GSP_TRIS_STRIP) {
            i0 = i - 2u; i1 = i - 1u; i2 = i;
        } else {
            i0 = 0u; i1 = i - 1u; i2 = i;
        }

        if (per_vtx) {
            draw_one_tri(st,
                         map_x_q4(st, vtx[i0].x), map_y_q4(st, vtx[i0].y), vtx[i0].col,
                         map_x_q4(st, vtx[i1].x), map_y_q4(st, vtx[i1].y), vtx[i1].col,
                         map_x_q4(st, vtx[i2].x), map_y_q4(st, vtx[i2].y), vtx[i2].col,
                         true, 0u);
        } else {
            draw_one_tri(st,
                         map_x_q4(st, pts[i0].x), map_y_q4(st, pts[i0].y), c->flat_col,
                         map_x_q4(st, pts[i1].x), map_y_q4(st, pts[i1].y), c->flat_col,
                         map_x_q4(st, pts[i2].x), map_y_q4(st, pts[i2].y), c->flat_col,
                         false, nflat);
        }
    }
}

/* ============================================================================
 * OP_TEXT (UTF-8 + Run-Merged MONO1 / Reciprocal A4 / Cov-Span SDF8)
 * ============================================================================ */

static void draw_phys_rect(const rast_state_t *st, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           gsp_native_col_t ncol)
{
    x0 = imax32(st->clip_x0, x0);
    y0 = imax32(st->clip_y0, y0);
    x1 = imin32(st->clip_x1, x1);
    y1 = imin32(st->clip_y1, y1);
    if (x0 >= x1 || y0 >= y1) return;
    for (int32_t y = y0; y < y1; y++) {
        st->s->ops->blend_span(st->s, x0, x1, y, ncol, 255u, st->blend);
    }
}

static void emit_mask_runs(const rast_state_t *st, uint32_t mask, int32_t ox, int32_t col_off,
                           int32_t py, int32_t dot, gsp_native_col_t ncol)
{
    while (mask != 0u) {
#if defined(__GNUC__) || defined(__clang__)
        int32_t c0 = __builtin_ctz(mask);
#else
        int32_t c0 = 0;
        while ((mask & (1u << c0)) == 0u) c0++;
#endif
        int32_t c1 = c0;
        while (c1 < 31 && (mask & (1u << c1)) != 0u) c1++;
        uint32_t run = ((1u << (c1 - c0)) - 1u) << c0;
        mask &= ~run;
        draw_phys_rect(st, ox + (col_off + c0) * dot, py,
                       ox + (col_off + c1) * dot, py + dot, ncol);
    }
}

static inline uint8_t sdf_sample_clamped(const gsp_glyph_t *g, int32_t x, int32_t y)
{
    if (x < 0 || y < 0 || x >= (int32_t)g->w || y >= (int32_t)g->h) return 0u;
    return g->data[(uint32_t)y * g->stride + (uint32_t)x];
}

static void draw_glyph_sdf8(const rast_state_t *st, const gsp_glyph_t *g,
                            int32_t pen_x_q4, int32_t pen_y_q4,
                            int32_t phys_em_q4, uint16_t em_px,
                            gsp_native_col_t nfg, bool has_out, gsp_native_col_t nout)
{
    if (em_px == 0u || g->w == 0u || g->h == 0u) return;
    int32_t d2p_q8 = (phys_em_q4 << 4) / (int32_t)em_px;
    if (d2p_q8 <= 0) return;
    int32_t inv_d2p_q8 = (1 << 16) / d2p_q8;

    int32_t spread = g->sdf_spread ? (int32_t)g->sdf_spread : 16;
    int32_t sd_mul_q8 = (phys_em_q4 << 8) / (spread * (int32_t)em_px);
    int32_t out_q4 = has_out ? imax32(16, phys_em_q4 / 10) : 0;

    int32_t gx0_q4 = pen_x_q4 + (((int32_t)g->bearing_x * d2p_q8) >> 4);
    int32_t gy0_q4 = pen_y_q4 + (((int32_t)g->bearing_y * d2p_q8) >> 4);
    int32_t gw_q4  = ((int32_t)g->w * d2p_q8) >> 4;
    int32_t gh_q4  = ((int32_t)g->h * d2p_q8) >> 4;

    int32_t pad = out_q4 + 16;
    int32_t px0 = imax32(st->clip_x0, (gx0_q4 - pad) >> 4);
    int32_t py0 = imax32(st->clip_y0, (gy0_q4 - pad) >> 4);
    int32_t px1 = imin32(st->clip_x1, (gx0_q4 + gw_q4 + pad + 15) >> 4);
    int32_t py1 = imin32(st->clip_y1, (gy0_q4 + gh_q4 + pad + 15) >> 4);

    gsp_sink_t *s = st->s;
    uint8_t cf[64], co[64];

    for (int32_t y = py0; y < py1; y++) {
        int32_t dy_q4 = ((y << 4) + 8) - gy0_q4;
        int32_t sy_q8 = ((dy_q4 * inv_d2p_q8) >> 4) - 128;
        int32_t iy = sy_q8 >> 8;
        int32_t fy = sy_q8 & 255;

        for (int32_t x0 = px0; x0 < px1; x0 += 64) {
            int32_t x1 = imin32(px1, x0 + 64);
            int32_t f_lo = -1, f_hi = 0, o_lo = -1, o_hi = 0;

            for (int32_t x = x0; x < x1; x++) {
                int32_t i = x - x0;
                int32_t dx_q4 = ((x << 4) + 8) - gx0_q4;
                int32_t sx_q8 = ((dx_q4 * inv_d2p_q8) >> 4) - 128;
                int32_t ix = sx_q8 >> 8;
                int32_t fx = sx_q8 & 255;

                int32_t d00 = sdf_sample_clamped(g, ix,     iy);
                int32_t d10 = sdf_sample_clamped(g, ix + 1, iy);
                int32_t d01 = sdf_sample_clamped(g, ix,     iy + 1);
                int32_t d11 = sdf_sample_clamped(g, ix + 1, iy + 1);
                int32_t top = d00 + (((d10 - d00) * fx) >> 8);
                int32_t bot = d01 + (((d11 - d01) * fx) >> 8);
                int32_t d   = top + (((bot - top) * fy) >> 8);

                int32_t sd_q4 = ((128 - d) * sd_mul_q8) >> 8;
                uint8_t cov_fg = sdf_cov(sd_q4);
                cf[i] = cov_fg;
                if (cov_fg > 0u) { if (f_lo < 0) f_lo = i; f_hi = i + 1; }
                if (has_out) {
                    uint8_t cov_o = sdf_cov(sd_q4 - out_q4);
                    uint8_t cov_h = (cov_o > cov_fg) ? (uint8_t)(cov_o - cov_fg) : 0u;
                    co[i] = cov_h;
                    if (cov_h > 0u) { if (o_lo < 0) o_lo = i; o_hi = i + 1; }
                }
            }
            if (o_lo >= 0) emit_cov_span(s, x0 + o_lo, x0 + o_hi, y, nout, co + o_lo, st->blend);
            if (f_lo >= 0) emit_cov_span(s, x0 + f_lo, x0 + f_hi, y, nfg,  cf + f_lo, st->blend);
        }
    }
}

static void draw_glyph_a4(const rast_state_t *st, const gsp_glyph_t *g,
                          int32_t pen_x_q4, int32_t pen_y_q4,
                          int32_t phys_em_q4, uint16_t em_px,
                          gsp_native_col_t nfg, bool has_out, gsp_native_col_t nout)
{
    if (em_px == 0u || g->w == 0u || g->h == 0u) return;
    int32_t d2p_q8 = (phys_em_q4 << 4) / (int32_t)em_px;
    if (d2p_q8 <= 0) return;

    int32_t gx0 = (pen_x_q4 + (((int32_t)g->bearing_x * d2p_q8) >> 4) + 8) >> 4;
    int32_t gy0 = (pen_y_q4 + (((int32_t)g->bearing_y * d2p_q8) >> 4) + 8) >> 4;
    int32_t dw  = imax32(1, (((int32_t)g->w * d2p_q8) + 128) >> 8);
    int32_t dh  = imax32(1, (((int32_t)g->h * d2p_q8) + 128) >> 8);

    gsp_sink_t *s = st->s;
    int32_t px0 = imax32(st->clip_x0, gx0);
    int32_t py0 = imax32(st->clip_y0, gy0);
    int32_t px1 = imin32(st->clip_x1, gx0 + dw);
    int32_t py1 = imin32(st->clip_y1, gy0 + dh);
    if (px0 >= px1 || py0 >= py1) return;

    /* Precompute Q16 source steps ONCE per glyph (0 div in inner pixel loops!). */
    uint32_t step_x_q16 = ((uint32_t)g->w << 16) / (uint32_t)dw;
    uint32_t step_y_q16 = ((uint32_t)g->h << 16) / (uint32_t)dh;

    if (has_out) {
        for (int32_t y = py0; y < py1; y++) {
            int32_t sy = (int32_t)(((uint32_t)(y - gy0) * step_y_q16) >> 16);
            if (sy >= (int32_t)g->h) sy = (int32_t)g->h - 1;
            const uint8_t *row = g->data + (uint32_t)sy * g->stride;
            uint32_t sx_q16 = (uint32_t)(px0 - gx0) * step_x_q16;
            for (int32_t x = px0; x < px1; x++, sx_q16 += step_x_q16) {
                int32_t sx = (int32_t)(sx_q16 >> 16);
                if (sx >= (int32_t)g->w) sx = (int32_t)g->w - 1;
                uint8_t nib = (sx & 1) ? (row[sx >> 1] & 0x0Fu) : (row[sx >> 1] >> 4);
                if (nib >= 6u) {
                    uint8_t cov = (uint8_t)(nib * 17u);
                    if (x - 1 >= st->clip_x0) s->ops->blend_px(s, x - 1, y, nout, cov, st->blend);
                    if (x + 1 <  st->clip_x1) s->ops->blend_px(s, x + 1, y, nout, cov, st->blend);
                    if (y - 1 >= st->clip_y0) s->ops->blend_px(s, x, y - 1, nout, cov, st->blend);
                    if (y + 1 <  st->clip_y1) s->ops->blend_px(s, x, y + 1, nout, cov, st->blend);
                }
            }
        }
    }

    uint8_t cov_buf[64];
    for (int32_t y = py0; y < py1; y++) {
        int32_t sy = (int32_t)(((uint32_t)(y - gy0) * step_y_q16) >> 16);
        if (sy >= (int32_t)g->h) sy = (int32_t)g->h - 1;
        const uint8_t *row = g->data + (uint32_t)sy * g->stride;

        for (int32_t x0 = px0; x0 < px1; x0 += 64) {
            int32_t x1 = imin32(px1, x0 + 64);
            uint32_t sx_q16 = (uint32_t)(x0 - gx0) * step_x_q16;
            int32_t lo = -1, hi = 0;
            for (int32_t x = x0; x < x1; x++, sx_q16 += step_x_q16) {
                int32_t sx = (int32_t)(sx_q16 >> 16);
                if (sx >= (int32_t)g->w) sx = (int32_t)g->w - 1;
                uint8_t nib = (sx & 1) ? (row[sx >> 1] & 0x0Fu) : (row[sx >> 1] >> 4);
                uint8_t cov = (uint8_t)(nib * 17u);
                cov_buf[x - x0] = cov;
                if (cov > 0u) { if (lo < 0) lo = x - x0; hi = x - x0 + 1; }
            }
            if (lo >= 0) emit_cov_span(s, x0 + lo, x0 + hi, y, nfg, cov_buf + lo, st->blend);
        }
    }
}

static int32_t measure_glyph_str_phys_q4(const gsp_font_prov_t *fp, uint16_t font_id,
                                         int32_t phys_em_q4, const char *utf8, uint32_t len,
                                         int32_t *out_w_q4, int32_t *out_h_q4,
                                         int32_t *out_ymin_q4, int32_t *out_ymax_q4)
{
    int32_t max_w = 0, cur_w = 0, lines = 1;
    int32_t line_h_q4 = (phys_em_q4 * 5) >> 2;
    int32_t vis_h_q4  = phys_em_q4;
    int32_t ymin_off  = 0;
    int32_t ymax_off  = phys_em_q4;
    uint32_t pos = 0u;
    int32_t last_trail_q4 = 0;
    uint16_t last_em = 0u;
    int32_t  last_dot = 1;

    while (pos < len) {
        uint32_t cp = 0u;
        uint32_t step = gsp_utf8_next(utf8 + pos, len - pos, &cp);
        if (step == 0u) break;
        pos += step;
        if (cp == '\n') {
            if (cur_w - last_trail_q4 > max_w) max_w = cur_w - last_trail_q4;
            cur_w = 0;
            last_trail_q4 = 0;
            lines++;
            continue;
        }
        gsp_glyph_t g;
        uint16_t em = 7u;
        if (!fp->get_glyph(fp, font_id, phys_em_q4, cp, &g, &em) || em == 0u) continue;

        if (g.fmt == GSP_GLYPH_MONO1) {
            if (em != last_em) {
                last_dot = imax32(1, (phys_em_q4 + ((int32_t)em << 3)) / ((int32_t)em << 4));
                last_em  = em;
            }
            int32_t dot = last_dot;
            int32_t adv = (int32_t)g.advance_x * dot << 4;
            int32_t gw  = ((int32_t)g.w + (g.bold ? 1 : 0)) * dot << 4;
            int32_t by0 = (int32_t)g.bearing_y * dot << 4;
            int32_t by1 = ((int32_t)g.bearing_y + (int32_t)g.h) * dot << 4;
            if (by0 < ymin_off) ymin_off = by0;
            if (by1 > ymax_off) ymax_off = by1;
            cur_w += adv;
            last_trail_q4 = (adv > gw) ? (adv - gw) : 0;
            vis_h_q4  = (int32_t)g.h * dot << 4;
            line_h_q4 = ((int32_t)g.h + 2) * dot << 4;
        } else {
            int32_t adv = ((int32_t)g.advance_x * phys_em_q4) / (int32_t)em;
            int32_t by0 = ((int32_t)g.bearing_y * phys_em_q4) / (int32_t)em;
            int32_t by1 = (((int32_t)g.bearing_y + (int32_t)g.h) * phys_em_q4) / (int32_t)em;
            if (by0 < ymin_off) ymin_off = by0;
            if (by1 > ymax_off) ymax_off = by1;
            cur_w += adv;
            last_trail_q4 = 0;
        }
    }
    if (cur_w - last_trail_q4 > max_w) max_w = cur_w - last_trail_q4;
    int32_t total_h = (lines > 1) ? ((lines - 1) * line_h_q4 + vis_h_q4) : vis_h_q4;
    if (out_w_q4)    *out_w_q4    = max_w;
    if (out_h_q4)    *out_h_q4    = total_h;
    if (out_ymin_q4) *out_ymin_q4 = ymin_off;
    if (out_ymax_q4) *out_ymax_q4 = (lines > 1) ? ((lines - 1) * line_h_q4 + ymax_off) : ymax_off;
    return line_h_q4;
}

static void draw_text(const rast_state_t *st, const gsp_cmd_text_t *c,
                      bool has_out, gsp_color_t out_col, const char *utf8)
{
    if (c->text_len == 0u || GSP_COL_A(c->col) == 0u) return;
    const gsp_font_prov_t *fp = st->fp ? st->fp : gsp_font_ref_provider();

    int32_t phys_em_q4 = map_u_q4(st, c->size_q4 > 0 ? c->size_q4 : GSP_PX(8));
    if (phys_em_q4 < 16) phys_em_q4 = 16;

    int32_t anchor_y_q4 = map_y_q4(st, c->y);

    /* Fast coarse Y reject for single-line strings BEFORE measuring or color packing! */
    if (memchr(utf8, '\n', c->text_len) == NULL) {
        int32_t cpad = (phys_em_q4 << 1) + 64;
        if (((anchor_y_q4 + cpad + 15) >> 4) <= st->clip_y0 ||
            ((anchor_y_q4 - cpad) >> 4) >= st->clip_y1) {
            return;
        }
    }

    int32_t tw_q4 = 0, th_q4 = 0, ymin_off = 0, ymax_off = phys_em_q4;
    int32_t line_h_q4 = measure_glyph_str_phys_q4(fp, c->font_id, phys_em_q4,
                                                  utf8, c->text_len, &tw_q4, &th_q4,
                                                  &ymin_off, &ymax_off);

    uint8_t ah = (c->hdr.flags & GSP_TEXT_ALIGN_H_MASK) >> GSP_TEXT_ALIGN_H_SHIFT;
    uint8_t av = (c->hdr.flags & GSP_TEXT_ALIGN_V_MASK) >> GSP_TEXT_ALIGN_V_SHIFT;

    int32_t bx_q4 = map_x_q4(st, c->x);
    int32_t by_q4 = anchor_y_q4;
    if (ah == GSP_ALIGN_CENTER) bx_q4 -= (tw_q4 >> 1);
    else if (ah == GSP_ALIGN_RIGHT) bx_q4 -= tw_q4;
    if (av == GSP_VALIGN_MIDDLE) by_q4 -= (th_q4 >> 1);
    else if (av == GSP_VALIGN_BOTTOM) by_q4 -= th_q4;

    bool do_out = has_out && GSP_COL_A(out_col) > 0u;
    int32_t opx = imax32(1, (st->su_q12 + 2048) >> 12);
    int32_t pad_q4 = do_out ? (imax32(opx << 4, phys_em_q4 >> 1) + 32) : 32;

    /* Exact string bounding-box reject BEFORE pack_color & glyph loops! */
    if (((by_q4 + ymax_off + pad_q4) >> 4) <= st->clip_y0 ||
        ((by_q4 + ymin_off - pad_q4) >> 4) >= st->clip_y1 ||
        ((bx_q4 + tw_q4 + phys_em_q4 + pad_q4) >> 4) <= st->clip_x0 ||
        ((bx_q4 - phys_em_q4 - pad_q4) >> 4) >= st->clip_x1) {
        return;
    }

    bool fg_opaque = (GSP_COL_A(c->col) == 255u);
    gsp_native_col_t nfg  = st->s->ops->pack_color(c->col);
    gsp_native_col_t nout = do_out ? st->s->ops->pack_color(out_col) : 0u;

    /* Pass 0 (optional): MONO1 halo outline behind whole string; Pass 1: all foreground glyphs. */
    uint16_t last_em  = 0u;
    int32_t  last_dot = 1;
    for (int32_t pass = do_out ? 0 : 1; pass < 2; pass++) {
        int32_t pen_x_q4 = bx_q4;
        int32_t pen_y_q4 = by_q4;
        uint32_t pos = 0u;

        while (pos < c->text_len) {
            uint32_t cp = 0u;
            uint32_t step = gsp_utf8_next(utf8 + pos, c->text_len - pos, &cp);
            if (step == 0u) break;
            pos += step;
            if (cp == '\n') {
                pen_x_q4  = bx_q4;
                pen_y_q4 += line_h_q4;
                continue;
            }

            gsp_glyph_t g;
            uint16_t em = 7u;
            if (!fp->get_glyph(fp, c->font_id, phys_em_q4, cp, &g, &em) || em == 0u) continue;

            if (g.fmt == GSP_GLYPH_MONO1) {
                if (em != last_em) {
                    last_dot = imax32(1, (phys_em_q4 + ((int32_t)em << 3)) / ((int32_t)em << 4));
                    last_em  = em;
                }
                int32_t dot = last_dot;
                int32_t ox  = (pen_x_q4 + 8) >> 4;
                int32_t oy  = (pen_y_q4 + 8) >> 4;
                pen_x_q4 += (int32_t)g.advance_x * dot << 4;

                /* Per-glyph clip reject BEFORE unpacking bitmap rows! */
                int32_t gpad = do_out ? imax32(opx, dot) : 0;
                int32_t gx0  = ox + (int32_t)g.bearing_x * dot - gpad;
                int32_t gy0  = oy + (int32_t)g.bearing_y * dot - gpad;
                int32_t gx1  = ox + ((int32_t)g.bearing_x + (int32_t)g.w + (g.bold ? 1 : 0)) * dot + gpad;
                int32_t gy1  = oy + ((int32_t)g.bearing_y + (int32_t)g.h) * dot + gpad;
                if (gx1 <= st->clip_x0 || gx0 >= st->clip_x1 ||
                    gy1 <= st->clip_y0 || gy0 >= st->clip_y1) {
                    continue;
                }

                if (g.w <= 16u && g.h <= 32u) {
                    /* Fast bitwise run-merged MONO1 path (eliminates 4-8x outline overdraw!). */
                    uint32_t fg[34];
                    fg[0] = 0u;
                    fg[g.h + 1u] = 0u;
                    if (g.w <= 8u) {
                        uint32_t wmask = (1u << g.w) - 1u;
                        for (uint32_t r = 0u; r < g.h; r++) {
                            uint32_t m = ((uint32_t)k_bitrev8[g.data[r * g.stride]] & wmask) << 1;
                            if (g.bold) m |= (m << 1);
                            fg[r + 1u] = m;
                        }
                    } else {
                        uint32_t hi_mask = (1u << (g.w - 8u)) - 1u;
                        for (uint32_t r = 0u; r < g.h; r++) {
                            const uint8_t *row = g.data + r * g.stride;
                            uint32_t m = ((uint32_t)k_bitrev8[row[0]] |
                                         (((uint32_t)k_bitrev8[row[1]] & hi_mask) << 8)) << 1;
                            if (g.bold) m |= (m << 1);
                            fg[r + 1u] = m;
                        }
                    }

                    if (pass == 1) {
                        for (uint32_t r = 0u; r < g.h; r++) {
                            uint32_t m = fg[r + 1u] >> 1;
                            if (!m) continue;
                            int32_t py = oy + ((int32_t)g.bearing_y + (int32_t)r) * dot;
                            if (py + dot <= st->clip_y0 || py >= st->clip_y1) continue;
                            emit_mask_runs(st, m, ox, g.bearing_x, py, dot, nfg);
                        }
                    } else if (opx == dot) {
                        for (uint32_t rr = 0u; rr <= (uint32_t)g.h + 1u; rr++) {
                            uint32_t cur = fg[rr];
                            uint32_t up  = (rr > 0u) ? fg[rr - 1u] : 0u;
                            uint32_t dn  = (rr <= g.h) ? fg[rr + 1u] : 0u;
                            uint32_t halo = (cur << 1) | (cur >> 1) | up | dn;
                            if (fg_opaque) halo &= ~cur;
                            if (!halo) continue;
                            int32_t py = oy + ((int32_t)g.bearing_y + (int32_t)rr - 1) * dot;
                            if (py + dot <= st->clip_y0 || py >= st->clip_y1) continue;
                            emit_mask_runs(st, halo, ox, (int32_t)g.bearing_x - 1, py, dot, nout);
                        }
                    } else {
                        for (uint32_t r = 0u; r < g.h; r++) {
                            uint32_t m = fg[r + 1u] >> 1;
                            int32_t py = oy + ((int32_t)g.bearing_y + (int32_t)r) * dot;
                            if (py + dot + opx <= st->clip_y0 || py - opx >= st->clip_y1) continue;
                            while (m != 0u) {
#if defined(__GNUC__) || defined(__clang__)
                                int32_t c0 = __builtin_ctz(m);
#else
                                int32_t c0 = 0;
                                while ((m & (1u << c0)) == 0u) c0++;
#endif
                                int32_t c1 = c0;
                                while (c1 < 31 && (m & (1u << c1)) != 0u) c1++;
                                m &= ~(((1u << (c1 - c0)) - 1u) << c0);
                                int32_t x0 = ox + ((int32_t)g.bearing_x + c0) * dot;
                                int32_t x1 = ox + ((int32_t)g.bearing_x + c1) * dot;
                                draw_phys_rect(st, x0 - opx, py, x1 + opx, py + dot, nout);
                                draw_phys_rect(st, x0, py - opx, x1, py + dot + opx, nout);
                            }
                        }
                    }
                } else {
                    gsp_native_col_t ncol = (pass == 0) ? nout : nfg;
                    for (uint32_t r = 0; r < g.h; r++) {
                        const uint8_t *row = g.data + r * g.stride;
                        int32_t py = oy + ((int32_t)g.bearing_y + (int32_t)r) * dot;
                        for (uint32_t col = 0; col < g.w; col++) {
                            if (!(row[col >> 3] & (0x80u >> (col & 7u)))) continue;
                            int32_t px = ox + ((int32_t)g.bearing_x + (int32_t)col) * dot;
                            int32_t gw = g.bold ? (dot << 1) : dot;
                            if (pass == 0) {
                                draw_phys_rect(st, px - opx, py, px + gw + opx, py + dot, ncol);
                                draw_phys_rect(st, px, py - opx, px + gw, py + dot + opx, ncol);
                            } else {
                                draw_phys_rect(st, px, py, px + gw, py + dot, ncol);
                            }
                        }
                    }
                }
            } else {
                if (pass == 1) {
                    if (g.fmt == GSP_GLYPH_SDF8) {
                        draw_glyph_sdf8(st, &g, pen_x_q4, pen_y_q4, phys_em_q4, em, nfg, do_out, nout);
                    } else if (g.fmt == GSP_GLYPH_A4) {
                        draw_glyph_a4(st, &g, pen_x_q4, pen_y_q4, phys_em_q4, em, nfg, do_out, nout);
                    }
                }
                pen_x_q4 += ((int32_t)g.advance_x * phys_em_q4) / (int32_t)em;
            }
        }
    }
}

/* ============================================================================
 * OP_BLIT (1:1 Fast Path + Zero-Div Scaled Blit)
 * ============================================================================ */

static void draw_blit(const rast_state_t *st, const gsp_scene_t *sc,
                      const gsp_cmd_blit_t *c, bool has_src, const gsp_src_rect_t *srect)
{
    const gsp_tex_obj_t *tex = gsp_tex_find(sc, c->tex_id);
    if (!tex || !tex->pixels || c->dst_w <= 0 || c->dst_h <= 0) return;

    int32_t sx0 = has_src ? srect->sx : 0;
    int32_t sy0 = has_src ? srect->sy : 0;
    int32_t sw  = has_src ? srect->sw : tex->w;
    int32_t sh  = has_src ? srect->sh : tex->h;
    if (sx0 + sw > tex->w) sw = tex->w - sx0;
    if (sy0 + sh > tex->h) sh = tex->h - sy0;
    if (sw <= 0 || sh <= 0) return;

    int32_t dx0 = (map_x_q4(st, c->dst_x) + 8) >> 4;
    int32_t dy0 = (map_y_q4(st, c->dst_y) + 8) >> 4;
    int32_t dx1 = (map_x_q4(st, c->dst_x + c->dst_w) + 8) >> 4;
    int32_t dy1 = (map_y_q4(st, c->dst_y + c->dst_h) + 8) >> 4;
    int32_t dw = dx1 - dx0;
    int32_t dh = dy1 - dy0;
    if (dw <= 0 || dh <= 0) return;

    int32_t px0 = imax32(st->clip_x0, dx0);
    int32_t py0 = imax32(st->clip_y0, dy0);
    int32_t px1 = imin32(st->clip_x1, dx1);
    int32_t py1 = imin32(st->clip_y1, dy1);
    if (px0 >= px1 || py0 >= py1) return;

    bool tint = (c->hdr.flags & GSP_BLIT_TINT) != 0u;
    uint32_t ta = GSP_COL_A(c->tint_col), tr = GSP_COL_R(c->tint_col),
             tg = GSP_COL_G(c->tint_col), tb = GSP_COL_B(c->tint_col);
    gsp_sink_t *s = st->s;
    gsp_native_col_t ntint = s->ops->pack_color(c->tint_col);

    if (dw == sw && dh == sh) {
        /* Exact 1:1 unscaled blit (zero divisions, direct A8 cov-span!). */
        int32_t xoff = sx0 + (px0 - dx0);
        if (tex->fmt == GSP_TEX_A8) {
            const uint8_t *base = (const uint8_t *)tex->pixels;
            for (int32_t y = py0; y < py1; y++) {
                const uint8_t *row = base + (uint32_t)(sy0 + (y - dy0)) * tex->w + (uint32_t)xoff;
                emit_cov_span(s, px0, px1, y, ntint, row, st->blend);
            }
        } else {
            const uint32_t *base = (const uint32_t *)tex->pixels;
            for (int32_t y = py0; y < py1; y++) {
                const uint32_t *row = base + (uint32_t)(sy0 + (y - dy0)) * tex->w + (uint32_t)xoff;
                for (int32_t x = px0; x < px1; x++) {
                    uint32_t p = row[x - px0];
                    if (GSP_COL_A(p) == 0u) continue;
                    if (tint) {
                        uint32_t a = (GSP_COL_A(p) * ta + 127u) / 255u;
                        uint32_t r = (GSP_COL_R(p) * tr + 127u) / 255u;
                        uint32_t g = (GSP_COL_G(p) * tg + 127u) / 255u;
                        uint32_t b = (GSP_COL_B(p) * tb + 127u) / 255u;
                        p = GSP_ARGB(a, r, g, b);
                    }
                    s->ops->blend_px(s, x, y, s->ops->pack_color(p), 255u, st->blend);
                }
            }
        }
        return;
    }

    /* Scaled blit with precomputed Q16 steps (0 divisions in pixel loop!). */
    uint32_t step_x_q16 = ((uint32_t)sw << 16) / (uint32_t)dw;
    uint32_t step_y_q16 = ((uint32_t)sh << 16) / (uint32_t)dh;
    for (int32_t y = py0; y < py1; y++) {
        int32_t ty = sy0 + (int32_t)(((uint32_t)(y - dy0) * step_y_q16) >> 16);
        if (ty >= sy0 + sh) ty = sy0 + sh - 1;
        uint32_t tx_q16 = (uint32_t)(px0 - dx0) * step_x_q16;
        for (int32_t x = px0; x < px1; x++, tx_q16 += step_x_q16) {
            int32_t tx = sx0 + (int32_t)(tx_q16 >> 16);
            if (tx >= sx0 + sw) tx = sx0 + sw - 1;
            if (tex->fmt == GSP_TEX_A8) {
                uint8_t a = ((const uint8_t *)tex->pixels)[(uint32_t)ty * tex->w + (uint32_t)tx];
                if (a > 0u) s->ops->blend_px(s, x, y, ntint, a, st->blend);
            } else {
                uint32_t p = ((const uint32_t *)tex->pixels)[(uint32_t)ty * tex->w + (uint32_t)tx];
                if (GSP_COL_A(p) == 0u) continue;
                if (tint) {
                    uint32_t a = (GSP_COL_A(p) * ta + 127u) / 255u;
                    uint32_t r = (GSP_COL_R(p) * tr + 127u) / 255u;
                    uint32_t g = (GSP_COL_G(p) * tg + 127u) / 255u;
                    uint32_t b = (GSP_COL_B(p) * tb + 127u) / 255u;
                    p = GSP_ARGB(a, r, g, b);
                }
                s->ops->blend_px(s, x, y, s->ops->pack_color(p), 255u, st->blend);
            }
        }
    }
}

/* ============================================================================
 * Display-List Executor (Reuses Canonical gsp_dl_iter_t + Strict Scope Stack)
 * ============================================================================ */

static gsp_err_t exec_dl_depth(rast_state_t *st, const gsp_scene_t *sc,
                               const uint8_t *dl, uint32_t dl_len, uint32_t depth)
{
    if (dl_len == 0u) return GSP_OK;
    if (depth > GSP_MAX_CALL_DEPTH) return GSP_ERR_DEPTH;

    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl, dl_len);

    int32_t rc;
    while ((rc = gsp_dl_iter_next(&it, &cmd)) > 0) {
        switch (cmd.hdr.op) {
        case GSP_OP_STATE: {
            const gsp_cmd_state_t *c = &cmd.u.state;
            if (cmd.hdr.flags & GSP_STATE_RESET) {
                state_apply_clip(st, NULL);
                st->tx_q4 = st->base_tx_q4;
                st->ty_q4 = st->base_ty_q4;
                st->blend = GSP_BLEND_OVER;
            }
            st->blend = (gsp_blend_t)(cmd.hdr.flags & GSP_STATE_BLEND_MASK);
            st->tx_q4 = st->base_tx_q4 + c->tx;
            st->ty_q4 = st->base_ty_q4 + c->ty;
            if (cmd.hdr.flags & GSP_STATE_CLIP_EN) {
                gsp_rect_t r = { c->clip_x, c->clip_y, c->clip_w, c->clip_h };
                state_apply_clip(st, &r);
            } else if (!(cmd.hdr.flags & GSP_STATE_RESET)) {
                state_apply_clip(st, NULL);
            }
            break;
        }
        case GSP_OP_RRECT:
            draw_rrect(st, &cmd.u.rrect.base, cmd.u.rrect.fill_col2);
            break;
        case GSP_OP_ARC:
            draw_arc(st, &cmd.u.arc);
            break;
        case GSP_OP_POLY:
            draw_poly(st, &cmd.u.poly.base, cmd.u.poly.has_halo, &cmd.u.poly.halo, cmd.u.poly.pts);
            break;
        case GSP_OP_TRIS:
            draw_tris(st, &cmd.u.tris.base, cmd.u.tris.vdata);
            break;
        case GSP_OP_TEXT:
            draw_text(st, &cmd.u.text.base, cmd.u.text.has_outline, cmd.u.text.outline_col, cmd.u.text.utf8);
            break;
        case GSP_OP_BLIT:
            draw_blit(st, sc, &cmd.u.blit.base, cmd.u.blit.has_src, &cmd.u.blit.src);
            break;
        case GSP_OP_CALL: {
            const gsp_dl_obj_t *ent = gsp_dl_find(sc, cmd.u.call.dl_id);
            if (ent && ent->data && ent->len > 0u) {
                rast_state_t saved = *st;
                st->base_tx_q4   = st->tx_q4 + cmd.u.call.dx;
                st->base_ty_q4   = st->ty_q4 + cmd.u.call.dy;
                st->tx_q4        = st->base_tx_q4;
                st->ty_q4        = st->base_ty_q4;
                st->base_clip_x0 = st->clip_x0;
                st->base_clip_y0 = st->clip_y0;
                st->base_clip_x1 = st->clip_x1;
                st->base_clip_y1 = st->clip_y1;
                gsp_err_t err = exec_dl_depth(st, sc, ent->data, ent->len, depth + 1u);
                *st = saved;
                if (err != GSP_OK) return err;
            }
            break;
        }
        default:
            break;
        }
    }
    return (rc == 0) ? GSP_OK : (gsp_err_t)rc;
}

/* ============================================================================
 * gsp_driver_t Glue (Supports Partial dirty_rect Clear & Clip)
 * ============================================================================ */

static void compute_phys_rect(int32_t vp_x, int32_t vp_y, int32_t sx_q12, int32_t sy_q12,
                              uint16_t max_w, uint16_t max_h, const gsp_rect_t *r,
                              int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1)
{
    if (!r) {
        *x0 = 0; *y0 = 0; *x1 = max_w; *y1 = max_h;
        return;
    }
    *x0 = imax32(0,     vp_x + (int32_t)((((int64_t)r->x * sx_q12) + 2048) >> 12));
    *y0 = imax32(0,     vp_y + (int32_t)((((int64_t)r->y * sy_q12) + 2048) >> 12));
    *x1 = imin32(max_w, vp_x + (int32_t)((((int64_t)(r->x + r->w) * sx_q12) + 2048) >> 12));
    *y1 = imin32(max_h, vp_y + (int32_t)((((int64_t)(r->y + r->h) * sy_q12) + 2048) >> 12));
}

static gsp_err_t sw_begin_frame(gsp_driver_t *drv, const gsp_scene_t *sc,
                                const gsp_snapshot_t *snap)
{
    (void)sc;
    gsp_sw_drv_t *sw = (gsp_sw_drv_t *)drv->user;
    if (!sw || !sw->sink || !sw->sink->ops) return GSP_ERR_INVAL;

    if (snap && snap->canvas_w > 0u && snap->canvas_h > 0u) {
        if (sw->viewport.w > 0 && sw->viewport.h > 0) {
            sw->vp_x_px     = sw->viewport.x;
            sw->vp_y_px     = sw->viewport.y;
            sw->vp_w_px     = sw->viewport.w;
            sw->vp_h_px     = sw->viewport.h;
            sw->scale_x_q12 = (int32_t)(((uint32_t)sw->vp_w_px << 12) / snap->canvas_w);
            sw->scale_y_q12 = (int32_t)(((uint32_t)sw->vp_h_px << 12) / snap->canvas_h);
        } else {
            uint32_t sx = ((uint32_t)sw->sink->width  << 12) / snap->canvas_w;
            uint32_t sy = ((uint32_t)sw->sink->height << 12) / snap->canvas_h;
            uint32_t su = (sx < sy) ? sx : sy;
            sw->scale_x_q12 = (int32_t)su;
            sw->scale_y_q12 = (int32_t)su;
            sw->vp_w_px     = (int32_t)(((int64_t)snap->canvas_w * (int64_t)su + 2048) >> 12);
            sw->vp_h_px     = (int32_t)(((int64_t)snap->canvas_h * (int64_t)su + 2048) >> 12);
            sw->vp_x_px     = ((int32_t)sw->sink->width  - sw->vp_w_px) >> 1;
            sw->vp_y_px     = ((int32_t)sw->sink->height - sw->vp_h_px) >> 1;
        }
    } else {
        sw->vp_x_px = 0; sw->vp_y_px = 0;
        sw->vp_w_px = sw->sink->width; sw->vp_h_px = sw->sink->height;
        sw->scale_x_q12 = 4096; sw->scale_y_q12 = 4096;
    }

    int32_t x0, y0, x1, y1;
    compute_phys_rect(sw->vp_x_px, sw->vp_y_px, sw->scale_x_q12, sw->scale_y_q12,
                      sw->sink->width, sw->sink->height,
                      snap ? snap->dirty_rect : NULL, &x0, &y0, &x1, &y1);
    if (x0 < x1 && y0 < y1) {
        sw->sink->ops->clear_rect(sw->sink, x0, y0, x1, y1, snap ? snap->clear_col : 0u);
    }
    return GSP_OK;
}

gsp_err_t gsp_sw_exec_dl(gsp_sw_drv_t *sw, const gsp_scene_t *sc,
                         const uint8_t *dl, uint32_t dl_len,
                         gsp_rect_t surf_bounds, const gsp_rect_t *dirty_rect)
{
    if (!sw || !sw->sink || !sw->sink->ops) return GSP_ERR_INVAL;

    rast_state_t st;
    st.s        = sw->sink;
    st.fp       = sw->font_prov;
    st.vp_x_q4  = sw->vp_x_px << 4;
    st.vp_y_q4  = sw->vp_y_px << 4;
    st.sx_q12   = sw->scale_x_q12 ? sw->scale_x_q12 : 4096;
    st.sy_q12   = sw->scale_y_q12 ? sw->scale_y_q12 : 4096;
    st.su_q12   = (st.sx_q12 + st.sy_q12) >> 1;
    st.identity = (st.vp_x_q4 == 0 && st.vp_y_q4 == 0 && st.sx_q12 == 4096 && st.sy_q12 == 4096);

    int32_t sx0, sy0, sx1, sy1;
    compute_phys_rect(sw->vp_x_px, sw->vp_y_px, st.sx_q12, st.sy_q12,
                      sw->sink->width, sw->sink->height, &surf_bounds, &sx0, &sy0, &sx1, &sy1);
    if (dirty_rect) {
        int32_t dx0, dy0, dx1, dy1;
        compute_phys_rect(sw->vp_x_px, sw->vp_y_px, st.sx_q12, st.sy_q12,
                          sw->sink->width, sw->sink->height, dirty_rect, &dx0, &dy0, &dx1, &dy1);
        sx0 = imax32(sx0, dx0); sy0 = imax32(sy0, dy0);
        sx1 = imin32(sx1, dx1); sy1 = imin32(sy1, dy1);
    }
    if (sx0 >= sx1 || sy0 >= sy1) return GSP_OK;

    st.base_tx_q4   = 0;
    st.base_ty_q4   = 0;
    st.tx_q4        = 0;
    st.ty_q4        = 0;
    st.base_clip_x0 = st.clip_x0 = sx0;
    st.base_clip_y0 = st.clip_y0 = sy0;
    st.base_clip_x1 = st.clip_x1 = sx1;
    st.base_clip_y1 = st.clip_y1 = sy1;
    st.blend        = GSP_BLEND_OVER;

    return exec_dl_depth(&st, sc, dl, dl_len, 0u);
}

static gsp_err_t sw_render_layer(gsp_driver_t *drv, const gsp_scene_t *sc,
                                 const gsp_snapshot_t *snap, const gsp_layer_t *layer)
{
    gsp_sw_drv_t *sw = (gsp_sw_drv_t *)drv->user;
    if (!layer || layer->dl_id == 0u) return GSP_OK;
    const gsp_dl_obj_t *dl = gsp_dl_find(sc, layer->dl_id);
    if (!dl || !dl->data || dl->len == 0u) return GSP_OK;
    return gsp_sw_exec_dl(sw, sc, dl->data, dl->len, layer->bounds,
                          snap ? snap->dirty_rect : NULL);
}

void gsp_sw_drv_init(gsp_sw_drv_t *sw, gsp_sink_t *sink)
{
    if (!sw) return;
    memset(sw, 0, sizeof(*sw));
    sw->sink              = sink;
    sw->scale_x_q12       = 4096;
    sw->scale_y_q12       = 4096;
    sw->base.user         = sw;
    sw->base.begin_frame  = sw_begin_frame;
    sw->base.render_layer = sw_render_layer;
}

void gsp_sw_drv_set_font_prov(gsp_sw_drv_t *sw, const gsp_font_prov_t *prov)
{
    if (sw) sw->font_prov = prov;
}

void gsp_sw_drv_set_viewport(gsp_sw_drv_t *sw, gsp_rect_t vp)
{
    if (sw) sw->viewport = vp;
}
