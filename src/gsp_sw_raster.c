#include "gsp/gsp_sw.h"
#include "gsp/gsp_enc.h"

/* ============================================================================
 * Pure Integer / Fixed-Point Math Helpers (Zero libm, Zero Soft-Float)
 * ============================================================================ */

static void sw_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static inline int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }
static inline int32_t imin32(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t imax32(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t iclamp32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Exact floor(sqrt(v)) for 64-bit unsigned integer. */
static uint32_t isqrt64(uint64_t v)
{
    if (v == 0u) return 0u;
    uint64_t res = 0u;
    uint64_t bit = (uint64_t)1u << 62;
    while (bit > v) bit >>= 2;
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

/* Piecewise-linear atan(k/16) in decidegrees (0..450), max error < 0.05 deg. */
static const uint16_t k_atan_ddeg[17] = {
      0u,  36u,  71u, 106u, 140u, 174u, 206u, 236u,
    266u, 294u, 320u, 345u, 369u, 391u, 412u, 432u, 450u
};

/* Returns angle in [0, 3600) decidegrees; 0 = +X, CW positive in Y-down screen coords. */
static int32_t atan2_ddeg(int32_t dy, int32_t dx)
{
    if (dx == 0 && dy == 0) return 0;
    int32_t ax = iabs32(dx);
    int32_t ay = iabs32(dy);
    int32_t a, b;
    bool swapped;
    if (ay <= ax) { a = ay; b = ax; swapped = false; }
    else          { a = ax; b = ay; swapped = true;  }

    /* t in [0, 4096] -> index in [0..16], frac in [0..255] */
    int32_t t    = (int32_t)(((int64_t)a << 12) / b);
    int32_t idx  = t >> 8;
    int32_t frac = t & 255;
    if (idx >= 16) { idx = 16; frac = 0; }
    int32_t ang = (int32_t)k_atan_ddeg[idx];
    if (idx < 16) {
        ang += (((int32_t)k_atan_ddeg[idx + 1] - ang) * frac + 128) >> 8;
    }
    if (swapped) ang = 900 - ang;

    if (dx >= 0 && dy >= 0) return ang;          /* Q1: 0..90 deg */
    if (dx <  0 && dy >= 0) return 1800 - ang;   /* Q2: 90..180 deg */
    if (dx <  0 && dy <  0) return 1800 + ang;   /* Q3: 180..270 deg */
    return (ang == 0) ? 0 : (3600 - ang);        /* Q4: 270..360 deg */
}

/* Quarter-wave sin(0..90 deg) in Q14 (16384 = 1.0) at 5-degree knots (19 entries = 38 B). */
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
    int32_t idx  = ddeg / 50; /* 5 deg = 50 ddeg */
    int32_t rem  = ddeg - idx * 50;
    int32_t v    = k_sin_q14[idx];
    if (idx < 18) {
        v += ((k_sin_q14[idx + 1] - v) * rem + 25) / 50;
    }
    return sign * v;
}

static int32_t cos_ddeg_q14(int32_t ddeg)
{
    return sin_ddeg_q14(ddeg + 900);
}

/* Signed distance (in physical Q12.4) -> 8-bit anti-aliased coverage (0..255). */
static inline uint8_t sdf_cov(int32_t sd_q4)
{
    if (sd_q4 <= -8) return 255u;
    if (sd_q4 >=  8) return 0u;
    int32_t c = 128 - (sd_q4 << 4);
    if (c < 0) c = 0;
    if (c > 255) c = 255;
    return (uint8_t)c;
}

static inline gsp_color_t lerp_argb(gsp_color_t c0, gsp_color_t c1, int32_t t256)
{
    if (t256 <= 0)   return c0;
    if (t256 >= 256) return c1;
    int32_t inv = 256 - t256;
    uint32_t a = ((GSP_COL_A(c0) * (uint32_t)inv + GSP_COL_A(c1) * (uint32_t)t256 + 128u) >> 8);
    uint32_t r = ((GSP_COL_R(c0) * (uint32_t)inv + GSP_COL_R(c1) * (uint32_t)t256 + 128u) >> 8);
    uint32_t g = ((GSP_COL_G(c0) * (uint32_t)inv + GSP_COL_G(c1) * (uint32_t)t256 + 128u) >> 8);
    uint32_t b = ((GSP_COL_B(c0) * (uint32_t)inv + GSP_COL_B(c1) * (uint32_t)t256 + 128u) >> 8);
    return GSP_ARGB(a, r, g, b);
}

/* ============================================================================
 * Built-in Pixel Targets: ARGB8888 & RGB565
 * ============================================================================ */

static gsp_native_col_t argb_pack(gsp_color_t c) { return c; }

static void argb_clear(gsp_target_t *t, gsp_color_t c)
{
    uint32_t *fb = (uint32_t *)t->fb;
    for (uint32_t y = 0; y < t->height; y++) {
        uint32_t *row = fb + y * t->stride;
        for (uint32_t x = 0; x < t->width; x++) row[x] = c;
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
    uint32_t inv_sa = 255u - sa;
    uint32_t out_a = sa + (da * inv_sa + 127u) / 255u;
    if (out_a == 0u) return 0u;

    /* Exact Porter-Duff src-over in straight alpha */
    uint32_t da_scaled = (da * inv_sa + 127u) / 255u;
    uint32_t out_r = (sr * sa + dr * da_scaled + (out_a >> 1)) / out_a;
    uint32_t out_g = (sg * sa + dg * da_scaled + (out_a >> 1)) / out_a;
    uint32_t out_b = (sb * sa + db * da_scaled + (out_a >> 1)) / out_a;
    if (out_r > 255u) out_r = 255u;
    if (out_g > 255u) out_g = 255u;
    if (out_b > 255u) out_b = 255u;
    return GSP_ARGB(out_a, out_r, out_g, out_b);
}

static void argb_blend_px(gsp_target_t *t, int32_t x, int32_t y,
                          gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint32_t *p = &((uint32_t *)t->fb)[(uint32_t)y * t->stride + (uint32_t)x];
    *p = blend_argb_one(*p, col, cov, mode);
}

static void argb_blend_span(gsp_target_t *t, int32_t x0, int32_t x1, int32_t y,
                            gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint32_t *row = &((uint32_t *)t->fb)[(uint32_t)y * t->stride];
    if (mode == GSP_BLEND_COPY && cov == 255u) {
        for (int32_t x = x0; x < x1; x++) row[x] = col;
        return;
    }
    if (mode == GSP_BLEND_OVER && cov == 255u && GSP_COL_A(col) == 255u) {
        for (int32_t x = x0; x < x1; x++) row[x] = col;
        return;
    }
    for (int32_t x = x0; x < x1; x++) {
        row[x] = blend_argb_one(row[x], col, cov, mode);
    }
}

static const gsp_target_ops_t k_argb_ops = {
    argb_pack, argb_clear, argb_blend_span, argb_blend_px
};

void gsp_target_argb8888_init(gsp_target_t *t, uint32_t *fb, uint16_t w, uint16_t h, uint32_t stride_px)
{
    t->ops    = &k_argb_ops;
    t->width  = w;
    t->height = h;
    t->stride = stride_px ? stride_px : w;
    t->fb     = fb;
    t->aux    = NULL;
}

/* RGB565 native target: native_col packs (alpha8 << 16) | rgb565 once per command! */
static inline uint16_t rgb_to_565(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

static gsp_native_col_t rgb565_pack(gsp_color_t c)
{
    uint16_t p565 = rgb_to_565(GSP_COL_R(c), GSP_COL_G(c), GSP_COL_B(c));
    return ((uint32_t)GSP_COL_A(c) << 16) | (uint32_t)p565;
}

static void rgb565_clear(gsp_target_t *t, gsp_color_t c)
{
    uint16_t p = (uint16_t)(rgb565_pack(c) & 0xFFFFu);
    uint16_t *fb = (uint16_t *)t->fb;
    for (uint32_t y = 0; y < t->height; y++) {
        uint16_t *row = fb + y * t->stride;
        for (uint32_t x = 0; x < t->width; x++) row[x] = p;
    }
}

static inline uint16_t blend_565_one(uint16_t dst, gsp_native_col_t ncol, uint8_t cov, gsp_blend_t mode)
{
    uint32_t sa = (((ncol >> 16) & 0xFFu) * (uint32_t)cov + 127u) / 255u;
    uint16_t src = (uint16_t)(ncol & 0xFFFFu);
    if (mode == GSP_BLEND_COPY) {
        if (cov == 255u) return src;
        sa = cov;
    }
    if (sa == 0u) return dst;
    if (sa == 255u && mode != GSP_BLEND_ADD) return src;

    uint32_t sr = (src >> 11) & 31u, sg = (src >> 5) & 63u, sb = src & 31u;
    uint32_t dr = (dst >> 11) & 31u, dg = (dst >> 5) & 63u, db = dst & 31u;
    if (mode == GSP_BLEND_ADD) {
        uint32_t r = dr + ((sr * sa + 127u) / 255u);
        uint32_t g = dg + ((sg * sa + 127u) / 255u);
        uint32_t b = db + ((sb * sa + 127u) / 255u);
        if (r > 31u) r = 31u;
        if (g > 63u) g = 63u;
        if (b > 31u) b = 31u;
        return (uint16_t)((r << 11) | (g << 5) | b);
    }
    uint32_t inv = 255u - sa;
    uint32_t r = (sr * sa + dr * inv + 127u) / 255u;
    uint32_t g = (sg * sa + dg * inv + 127u) / 255u;
    uint32_t b = (sb * sa + db * inv + 127u) / 255u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void rgb565_blend_px(gsp_target_t *t, int32_t x, int32_t y,
                            gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint16_t *p = &((uint16_t *)t->fb)[(uint32_t)y * t->stride + (uint32_t)x];
    *p = blend_565_one(*p, col, cov, mode);
}

static void rgb565_blend_span(gsp_target_t *t, int32_t x0, int32_t x1, int32_t y,
                              gsp_native_col_t col, uint8_t cov, gsp_blend_t mode)
{
    uint16_t *row = &((uint16_t *)t->fb)[(uint32_t)y * t->stride];
    uint16_t src = (uint16_t)(col & 0xFFFFu);
    uint32_t sa = (col >> 16) & 0xFFu;
    if ((mode == GSP_BLEND_COPY && cov == 255u) ||
        (mode == GSP_BLEND_OVER && cov == 255u && sa == 255u)) {
        for (int32_t x = x0; x < x1; x++) row[x] = src;
        return;
    }
    for (int32_t x = x0; x < x1; x++) {
        row[x] = blend_565_one(row[x], col, cov, mode);
    }
}

static const gsp_target_ops_t k_rgb565_ops = {
    rgb565_pack, rgb565_clear, rgb565_blend_span, rgb565_blend_px
};

void gsp_target_rgb565_init(gsp_target_t *t, uint16_t *fb, uint16_t w, uint16_t h, uint32_t stride_px)
{
    t->ops    = &k_rgb565_ops;
    t->width  = w;
    t->height = h;
    t->stride = stride_px ? stride_px : w;
    t->fb     = fb;
    t->aux    = NULL;
}

/* ============================================================================
 * Rasterizer State & Coordinate Scaling
 * ============================================================================ */

typedef struct {
    gsp_target_t *t;
    int32_t       sx_q12;
    int32_t       sy_q12;
    int32_t       su_q12;
    int32_t       clip_x0, clip_y0, clip_x1, clip_y1; /* physical exclusive [x0, x1) */
    int32_t       surf_x0, surf_y0, surf_x1, surf_y1; /* physical surface clamp */
    int32_t       tx_q4;   /* logical Q12.4 translation */
    int32_t       ty_q4;
    gsp_blend_t   blend;
} rast_state_t;

static inline int32_t map_x_q4(const rast_state_t *st, int32_t log_x_q4)
{
    return (int32_t)((((int64_t)(log_x_q4 + st->tx_q4) * st->sx_q12) + 2048) >> 12);
}

static inline int32_t map_y_q4(const rast_state_t *st, int32_t log_y_q4)
{
    return (int32_t)((((int64_t)(log_y_q4 + st->ty_q4) * st->sy_q12) + 2048) >> 12);
}

static inline int32_t map_dx_q4(const rast_state_t *st, int32_t log_dx_q4)
{
    return (int32_t)((((int64_t)log_dx_q4 * st->sx_q12) + 2048) >> 12);
}

static inline int32_t map_dy_q4(const rast_state_t *st, int32_t log_dy_q4)
{
    return (int32_t)((((int64_t)log_dy_q4 * st->sy_q12) + 2048) >> 12);
}

static inline int32_t map_u_q4(const rast_state_t *st, int32_t log_u_q4)
{
    return (int32_t)((((int64_t)log_u_q4 * st->su_q12) + 2048) >> 12);
}

static void state_apply_clip(rast_state_t *st, const gsp_rect_t *r)
{
    if (!r) {
        st->clip_x0 = st->surf_x0;
        st->clip_y0 = st->surf_y0;
        st->clip_x1 = st->surf_x1;
        st->clip_y1 = st->surf_y1;
        return;
    }
    int32_t px0 = (int32_t)((((int64_t)r->x * st->sx_q12) + 2048) >> 12);
    int32_t py0 = (int32_t)((((int64_t)r->y * st->sy_q12) + 2048) >> 12);
    int32_t px1 = (int32_t)((((int64_t)(r->x + r->w) * st->sx_q12) + 2048) >> 12);
    int32_t py1 = (int32_t)((((int64_t)(r->y + r->h) * st->sy_q12) + 2048) >> 12);
    st->clip_x0 = imax32(st->surf_x0, px0);
    st->clip_y0 = imax32(st->surf_y0, py0);
    st->clip_x1 = imin32(st->surf_x1, px1);
    st->clip_y1 = imin32(st->surf_y1, py1);
}

/* ============================================================================
 * Primitive 1: OP_RRECT (Rect / Rounded Rect / Border / H-V Gradient)
 * ============================================================================ */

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

    gsp_target_t *t = st->t;
    gsp_native_col_t nfill = t->ops->pack_color(c->fill_col);
    gsp_native_col_t nbord = has_border ? t->ops->pack_color(c->border_col) : 0u;
    bool fill_vis = GSP_COL_A(c->fill_col) > 0u || (has_grad && GSP_COL_A(fill_col2) > 0u);

    /* Fast span path for axis-aligned integer solid rectangle (no radius, no border, no grad). */
    if (r_q4 == 0 && !has_border && !has_grad &&
        (x0_q4 & 15) == 0 && (y0_q4 & 15) == 0 && (x1_q4 & 15) == 0 && (y1_q4 & 15) == 0) {
        if (!fill_vis) return;
        int32_t sx0 = imax32(st->clip_x0, x0_q4 >> 4);
        int32_t sy0 = imax32(st->clip_y0, y0_q4 >> 4);
        int32_t sx1 = imin32(st->clip_x1, x1_q4 >> 4);
        int32_t sy1 = imin32(st->clip_y1, y1_q4 >> 4);
        for (int32_t y = sy0; y < sy1; y++) {
            t->ops->blend_span(t, sx0, sx1, y, nfill, 255u, st->blend);
        }
        return;
    }

    int32_t bx_q4 = hx_q4 - r_q4;
    int32_t by_q4 = hy_q4 - r_q4;
    /* Interior straight-span X range (pixels fully inside non-corner flat middle). */
    int32_t mid_x0 = imax32(px0, ((x0_q4 + bw_q4 + 24) >> 4));
    int32_t mid_x1 = imin32(px1, ((x1_q4 - bw_q4 - 8) >> 4));

    for (int32_t y = py0; y < py1; y++) {
        int32_t py_q4 = (y << 4) + 8;
        int32_t dy_q4 = iabs32(py_q4 - cy_q4);
        int32_t qy_q4 = dy_q4 - by_q4;

        gsp_native_col_t row_fill = nfill;
        if (has_grad_v) {
            int32_t t256 = (int32_t)(((int64_t)(py_q4 - y0_q4) * 256) / h_q4);
            row_fill = t->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));
        }

        /* Fast middle interior fill span when strictly inside vertical flat band and not grad_h. */
        bool flat_row = (!has_grad_h && dy_q4 <= (hy_q4 - imax32(r_q4, bw_q4) - 8) && mid_x0 < mid_x1);

        for (int32_t x = px0; x < px1; x++) {
            if (flat_row && x == mid_x0) {
                if (fill_vis) {
                    t->ops->blend_span(t, mid_x0, mid_x1, y, row_fill, 255u, st->blend);
                }
                x = mid_x1 - 1;
                continue;
            }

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

            gsp_native_col_t px_fill = row_fill;
            if (has_grad_h) {
                int32_t t256 = (int32_t)(((int64_t)(px_q4 - x0_q4) * 256) / w_q4);
                px_fill = t->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));
            }

            if (!has_border) {
                if (fill_vis) t->ops->blend_px(t, x, y, px_fill, cov_out, st->blend);
            } else {
                uint8_t cov_in = sdf_cov(sd_out + bw_q4);
                if (cov_in > 0u && fill_vis) {
                    t->ops->blend_px(t, x, y, px_fill, cov_in, st->blend);
                }
                uint8_t cov_b = (cov_out > cov_in) ? (uint8_t)(cov_out - cov_in) : 0u;
                if (cov_b > 0u) {
                    t->ops->blend_px(t, x, y, nbord, cov_b, st->blend);
                }
            }
        }
    }
}

/* ============================================================================
 * Primitive 2: OP_ARC (Circle / Ring / Sector / Gauge with Round Caps)
 * ============================================================================ */

static void draw_arc(const rast_state_t *st, const gsp_cmd_arc_t *c)
{
    if (c->r_outer <= 0 || c->sweep_ddeg == 0 || GSP_COL_A(c->col) == 0u) return;

    int32_t cx_q4 = map_x_q4(st, c->cx);
    int32_t cy_q4 = map_y_q4(st, c->cy);
    int32_t ro_q4 = map_u_q4(st, c->r_outer);
    int32_t ri_q4 = map_u_q4(st, c->r_inner);
    if (ri_q4 < 0) ri_q4 = 0;
    if (ro_q4 <= ri_q4) return;

    int32_t start = c->start_ddeg;
    int32_t sweep = c->sweep_ddeg;
    bool full = (iabs32(sweep) >= 3600);
    if (!full && sweep < 0) {
        start += sweep;
        sweep  = -sweep;
    }
    start %= 3600;
    if (start < 0) start += 3600;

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

    int32_t pad = ro_q4 + 24;
    int32_t px0 = imax32(st->clip_x0, (cx_q4 - pad) >> 4);
    int32_t py0 = imax32(st->clip_y0, (cy_q4 - pad) >> 4);
    int32_t px1 = imin32(st->clip_x1, (cx_q4 + pad) >> 4);
    int32_t py1 = imin32(st->clip_y1, (cy_q4 + pad) >> 4);
    if (px0 >= px1 || py0 >= py1) return;

    gsp_target_t *t = st->t;
    gsp_native_col_t ncol = t->ops->pack_color(c->col);

    int32_t ri_lim = (ri_q4 > 16) ? (ri_q4 - 16) : 0;
    int32_t ro_lim = ro_q4 + 16;
    uint64_t ro_lim2 = (uint64_t)ro_lim * (uint64_t)ro_lim;
    uint64_t ri_lim2 = (uint64_t)ri_lim * (uint64_t)ri_lim;

    for (int32_t y = py0; y < py1; y++) {
        int32_t py_q4 = (y << 4) + 8;
        int32_t dy = py_q4 - cy_q4;
        uint64_t dy2 = (uint64_t)(int64_t)dy * (uint64_t)(int64_t)dy;

        for (int32_t x = px0; x < px1; x++) {
            int32_t px_q4 = (x << 4) + 8;
            int32_t dx = px_q4 - cx_q4;
            uint64_t d2 = (uint64_t)(int64_t)dx * (uint64_t)(int64_t)dx + dy2;
            if (d2 > ro_lim2) continue;
            if (ri_lim > 0 && d2 < ri_lim2) continue;

            int32_t d = (int32_t)isqrt64(d2);
            int32_t sd_rad = (ri_q4 > 0) ? imax32(d - ro_q4, ri_q4 - d) : (d - ro_q4);

            int32_t sd = sd_rad;
            if (!full) {
                int32_t ang = atan2_ddeg(dy, dx);
                int32_t rel = ang - start;
                if (rel < 0) rel += 3600;

                if (rel > sweep) {
                    if (round_cap) {
                        int64_t ex0 = px_q4 - cap0_x, ey0 = py_q4 - cap0_y;
                        int64_t ex1 = px_q4 - cap1_x, ey1 = py_q4 - cap1_y;
                        uint64_t dc0 = (uint64_t)(ex0 * ex0 + ey0 * ey0);
                        uint64_t dc1 = (uint64_t)(ex1 * ex1 + ey1 * ey1);
                        int32_t dc = (int32_t)isqrt64(dc0 < dc1 ? dc0 : dc1);
                        sd = dc - r_cap_q4;
                    } else {
                        /* Butt-cap AA: perpendicular distance to closer endpoint ray */
                        int32_t p0 = (int32_t)(((int64_t)dx * s0_q14 - (int64_t)dy * c0_q14) >> 14);
                        int32_t p1 = (int32_t)(((int64_t)dy * c1_q14 - (int64_t)dx * s1_q14) >> 14);
                        int32_t edge_sd = imin32(p0 < 0 ? 1024 : p0, p1 < 0 ? 1024 : p1);
                        sd = imax32(sd_rad, edge_sd);
                    }
                } else if (!round_cap) {
                    /* Inside wedge with butt caps: keep smooth AA near ray boundary */
                    int32_t p0 = (int32_t)(((int64_t)dx * s0_q14 - (int64_t)dy * c0_q14) >> 14);
                    int32_t p1 = (int32_t)(((int64_t)dy * c1_q14 - (int64_t)dx * s1_q14) >> 14);
                    if (rel < 450 && p0 > -16) sd = imax32(sd, p0);
                    if ((sweep - rel) < 450 && p1 > -16) sd = imax32(sd, p1);
                }
            }

            uint8_t cov = sdf_cov(sd);
            if (cov > 0u) t->ops->blend_px(t, x, y, ncol, cov, st->blend);
        }
    }
}

/* ============================================================================
 * Primitive 3: OP_POLY (Capsule SDF Stroke + Optional HUD Halo Pass)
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

    int64_t abx = bx - ax;
    int64_t aby = by - ay;
    int64_t ab2 = abx * abx + aby * aby;
    int32_t ab_len = (ab2 > 0) ? (int32_t)isqrt64((uint64_t)ab2) : 0;
    int32_t r_lim = half_w_q4 + 12;
    uint64_t r_lim2 = (uint64_t)r_lim * (uint64_t)r_lim;

    gsp_target_t *t = st->t;

    for (int32_t y = py0; y < py1; y++) {
        int32_t py = (y << 4) + 8;
        int64_t apy = py - ay;
        for (int32_t x = px0; x < px1; x++) {
            int32_t px = (x << 4) + 8;
            int64_t apx = px - ax;

            int32_t sd;
            if (ab2 == 0) {
                uint64_t d2 = (uint64_t)(apx * apx + apy * apy);
                if (d2 > r_lim2) continue;
                sd = (int32_t)isqrt64(d2) - half_w_q4;
            } else {
                int64_t dot = apx * abx + aby * apy;
                if (round_cap) {
                    int64_t tq = (dot <= 0) ? 0 : (dot >= ab2) ? 4096 : ((dot << 12) / ab2);
                    int64_t dx = apx - ((abx * tq) >> 12);
                    int64_t dy = apy - ((aby * tq) >> 12);
                    uint64_t d2 = (uint64_t)(dx * dx + dy * dy);
                    if (d2 > r_lim2) continue;
                    sd = (int32_t)isqrt64(d2) - half_w_q4;
                } else {
                    /* Exact oriented box SDF for butt-capped segment */
                    int32_t along = (int32_t)(dot / ab_len);
                    int32_t perp  = (int32_t)(iabs32((int32_t)((apx * aby - apy * abx) / ab_len)));
                    int32_t end_d = imax32(-along, along - ab_len);
                    if (end_d > 12 || perp > r_lim) continue;
                    sd = imax32(perp - half_w_q4, end_d);
                }
            }

            uint8_t cov = sdf_cov(sd);
            if (cov > 0u) t->ops->blend_px(t, x, y, ncol, cov, st->blend);
        }
    }
}

static void draw_poly(const rast_state_t *st, const gsp_cmd_poly_t *c,
                      const gsp_poly_halo_t *halo, const gsp_pt_t *pts)
{
    if (c->count < 2u || c->width <= 0) return;
    bool closed    = (c->hdr.flags & GSP_POLY_CLOSED) != 0u;
    bool round_cap = (c->hdr.flags & GSP_POLY_ROUND_CAP) != 0u;
    uint32_t segs  = closed ? c->count : (uint32_t)(c->count - 1u);

    int32_t half_w = map_u_q4(st, c->width) >> 1;
    if (half_w < 4) half_w = 4;

    /* Pass 1: optional dark halo underneath entire polyline */
    if (halo && halo->halo_w > 0 && GSP_COL_A(halo->halo_col) > 0u) {
        int32_t hw = half_w + map_u_q4(st, halo->halo_w);
        gsp_native_col_t nhalo = st->t->ops->pack_color(halo->halo_col);
        for (uint32_t i = 0; i < segs; i++) {
            const gsp_pt_t *p0 = &pts[i];
            const gsp_pt_t *p1 = &pts[(i + 1u) % c->count];
            draw_capsule_seg(st, map_x_q4(st, p0->x), map_y_q4(st, p0->y),
                             map_x_q4(st, p1->x), map_y_q4(st, p1->y),
                             hw, nhalo, true);
        }
    }

    /* Pass 2: core stroke */
    if (GSP_COL_A(c->col) > 0u) {
        gsp_native_col_t ncol = st->t->ops->pack_color(c->col);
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
 * Primitive 4: OP_TRIS (Edge-Function Flat & Gouraud Triangle Rasterizer)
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
        /* Flip winding so inside is always >= 0 */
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

    /* Top-left bias prevents double-blending shared triangle edges. */
    int64_t bias0 = ((y1 < y2) || (y1 == y2 && x1 > x2)) ? 0 : -1;
    int64_t bias1 = ((y2 < y0) || (y2 == y0 && x2 > x0)) ? 0 : -1;
    int64_t bias2 = ((y0 < y1) || (y0 == y1 && x0 > x1)) ? 0 : -1;

    gsp_target_t *t = st->t;
    for (int32_t y = min_y; y < max_y; y++) {
        int32_t py = (y << 4) + 8;
        int32_t span_start = -1;
        for (int32_t x = min_x; x < max_x; x++) {
            int32_t px = (x << 4) + 8;
            int64_t w0 = edge_fn(x1, y1, x2, y2, px, py) + bias0;
            int64_t w1 = edge_fn(x2, y2, x0, y0, px, py) + bias1;
            int64_t w2 = edge_fn(x0, y0, x1, y1, px, py) + bias2;
            if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                if (!per_vtx) {
                    if (span_start < 0) span_start = x;
                } else {
                    int64_t a = (w0 * GSP_COL_A(c0) + w1 * GSP_COL_A(c1) + w2 * GSP_COL_A(c2)) / area;
                    int64_t r = (w0 * GSP_COL_R(c0) + w1 * GSP_COL_R(c1) + w2 * GSP_COL_R(c2)) / area;
                    int64_t g = (w0 * GSP_COL_G(c0) + w1 * GSP_COL_G(c1) + w2 * GSP_COL_G(c2)) / area;
                    int64_t b = (w0 * GSP_COL_B(c0) + w1 * GSP_COL_B(c1) + w2 * GSP_COL_B(c2)) / area;
                    gsp_native_col_t nc = t->ops->pack_color(
                        GSP_ARGB(iclamp32((int32_t)a, 0, 255), iclamp32((int32_t)r, 0, 255),
                                 iclamp32((int32_t)g, 0, 255), iclamp32((int32_t)b, 0, 255)));
                    t->ops->blend_px(t, x, y, nc, 255u, st->blend);
                }
            } else if (span_start >= 0) {
                t->ops->blend_span(t, span_start, x, y, nflat, 255u, st->blend);
                span_start = -1;
            }
        }
        if (span_start >= 0) {
            t->ops->blend_span(t, span_start, max_x, y, nflat, 255u, st->blend);
        }
    }
}

static void draw_tris(const rast_state_t *st, const gsp_cmd_tris_t *c, const uint8_t *vdata)
{
    if (c->count < 3u) return;
    bool per_vtx = (c->hdr.flags & GSP_TRIS_VERTEX_COL) != 0u;
    uint8_t mode = c->hdr.flags & GSP_TRIS_MODE_MASK;
    gsp_native_col_t nflat = per_vtx ? 0u : st->t->ops->pack_color(c->flat_col);
    if (!per_vtx && GSP_COL_A(c->flat_col) == 0u) return;

    const gsp_pt_t  *pts = (const gsp_pt_t *)vdata;
    const gsp_vtx_t *vtx = (const gsp_vtx_t *)vdata;

    uint32_t step = (mode == GSP_TRIS_LIST) ? 3u : 1u;
    uint32_t start_i = (mode == GSP_TRIS_LIST) ? 0u : 2u;
    for (uint32_t i = start_i; i < c->count; i += step) {
        uint32_t i0, i1, i2;
        if (mode == GSP_TRIS_LIST) {
            if (i + 2u >= c->count) break;
            i0 = i; i1 = i + 1u; i2 = i + 2u;
        } else if (mode == GSP_TRIS_STRIP) {
            i0 = i - 2u; i1 = i - 1u; i2 = i;
        } else { /* FAN */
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
 * Primitive 5: OP_TEXT (Deterministic Bitmap Font + Optional 1px Halo Outline)
 * ============================================================================ */

static void draw_glyph_block(const rast_state_t *st, int32_t log_x_q4, int32_t log_y_q4,
                             int32_t log_w_q4, int32_t log_h_q4, gsp_native_col_t ncol)
{
    int32_t px0 = imax32(st->clip_x0, (map_x_q4(st, log_x_q4) + 8) >> 4);
    int32_t py0 = imax32(st->clip_y0, (map_y_q4(st, log_y_q4) + 8) >> 4);
    int32_t px1 = imin32(st->clip_x1, (map_x_q4(st, log_x_q4 + log_w_q4) + 8) >> 4);
    int32_t py1 = imin32(st->clip_y1, (map_y_q4(st, log_y_q4 + log_h_q4) + 8) >> 4);
    if (px0 >= px1 || py0 >= py1) return;
    for (int32_t y = py0; y < py1; y++) {
        st->t->ops->blend_span(st->t, px0, px1, y, ncol, 255u, st->blend);
    }
}

static void draw_text(const rast_state_t *st, const gsp_wm_t *wm,
                      const gsp_cmd_text_t *c, bool has_outline,
                      gsp_color_t outline_col, const char *utf8)
{
    if (c->text_len == 0u || GSP_COL_A(c->col) == 0u) return;
    const gsp_font_t *f = gsp_wm_font_find(wm, c->font_id);
    if (!f || !f->bitmap) return;

    int32_t tw = 0, th = 0;
    gsp_font_measure(f, utf8, c->text_len, &tw, &th);

    uint8_t ah = (c->hdr.flags & GSP_TEXT_ALIGN_H_MASK) >> GSP_TEXT_ALIGN_H_SHIFT;
    uint8_t av = (c->hdr.flags & GSP_TEXT_ALIGN_V_MASK) >> GSP_TEXT_ALIGN_V_SHIFT;

    int32_t bx_q4 = c->x;
    int32_t by_q4 = c->y;
    if (ah == GSP_ALIGN_CENTER) bx_q4 -= (tw << 3);
    else if (ah == GSP_ALIGN_RIGHT) bx_q4 -= (tw << 4);
    if (av == GSP_VALIGN_MIDDLE) by_q4 -= (th << 3);
    else if (av == GSP_VALIGN_BOTTOM) by_q4 -= (th << 4);

    int32_t sc_q4 = (int32_t)f->scale << 4;
    int32_t adv_q4 = (int32_t)f->advance_x << 4;
    int32_t lh_q4  = (int32_t)f->line_h << 4;

    gsp_native_col_t nfg  = st->t->ops->pack_color(c->col);
    gsp_native_col_t nout = has_outline ? st->t->ops->pack_color(outline_col) : 0u;

    /* Pass 0 (optional): crisp 4-neighbor + shadow outline; Pass 1: foreground glyph. */
    int32_t first_pass = (has_outline && GSP_COL_A(outline_col) > 0u) ? 0 : 1;
    for (int32_t pass = first_pass; pass < 2; pass++) {
        int32_t cx_q4 = bx_q4;
        int32_t cy_q4 = by_q4;
        gsp_native_col_t ncol = (pass == 0) ? nout : nfg;

        for (uint32_t i = 0; i < c->text_len; i++) {
            uint8_t ch = (uint8_t)utf8[i];
            if (ch == '\n') {
                cx_q4 = bx_q4;
                cy_q4 += lh_q4;
                continue;
            }
            if (ch < f->first_ch || ch > f->last_ch) ch = (uint8_t)'?';
            const uint8_t *rows = f->bitmap + (uint32_t)(ch - f->first_ch) * f->glyph_h;

            for (uint32_t r = 0; r < f->glyph_h; r++) {
                uint8_t bits = rows[r];
                if (bits == 0u) continue;
                int32_t gy = cy_q4 + (int32_t)r * sc_q4;
                for (uint32_t col = 0; col < f->glyph_w; col++) {
                    if (!(bits & (0x80u >> col))) continue;
                    int32_t gx = cx_q4 + (int32_t)col * sc_q4;
                    int32_t gw = f->bold ? (sc_q4 << 1) : sc_q4;
                    if (pass == 0) {
                        int32_t oq = 16; /* 1 logical px halo */
                        draw_glyph_block(st, gx - oq, gy,      gw + 2 * oq, sc_q4,      ncol);
                        draw_glyph_block(st, gx,      gy - oq, gw,          sc_q4 + 2 * oq, ncol);
                    } else {
                        draw_glyph_block(st, gx, gy, gw, sc_q4, ncol);
                    }
                }
            }
            cx_q4 += adv_q4;
        }
    }
}

/* ============================================================================
 * Primitive 6: OP_BLIT (Registered Texture / Sprite Atlas)
 * ============================================================================ */

static void draw_blit(const rast_state_t *st, const gsp_wm_t *wm,
                      const gsp_cmd_blit_t *c, const gsp_src_rect_t *srect)
{
    const gsp_tex_entry_t *tex = gsp_wm_tex_find(wm, c->tex_id);
    if (!tex || !tex->pixels || c->dst_w <= 0 || c->dst_h <= 0) return;

    int32_t sx0 = srect ? srect->sx : 0;
    int32_t sy0 = srect ? srect->sy : 0;
    int32_t sw  = srect ? srect->sw : tex->w;
    int32_t sh  = srect ? srect->sh : tex->h;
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
    gsp_target_t *t = st->t;
    gsp_native_col_t ntint = t->ops->pack_color(c->tint_col);

    for (int32_t y = py0; y < py1; y++) {
        int32_t ty = sy0 + (int32_t)(((int64_t)(y - dy0) * sh) / dh);
        for (int32_t x = px0; x < px1; x++) {
            int32_t tx = sx0 + (int32_t)(((int64_t)(x - dx0) * sw) / dw);
            if (tex->fmt == GSP_TEX_A8) {
                uint8_t a = ((const uint8_t *)tex->pixels)[(uint32_t)ty * tex->w + (uint32_t)tx];
                if (a > 0u) t->ops->blend_px(t, x, y, ntint, a, st->blend);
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
                t->ops->blend_px(t, x, y, t->ops->pack_color(p), 255u, st->blend);
            }
        }
    }
}

/* ============================================================================
 * Display-List Executor (Bounded Recursion for OP_CALL)
 * ============================================================================ */

static gsp_err_t exec_dl_depth(rast_state_t *st, const gsp_wm_t *wm,
                               const uint8_t *dl, uint32_t dl_len, uint32_t depth)
{
    if (dl_len == 0u) return GSP_OK;
    if (!dl || (dl_len & 3u) != 0u) return GSP_ERR_CORRUPT;
    if (depth > GSP_MAX_CALL_DEPTH) return GSP_ERR_DEPTH;

    uint32_t off = 0u;
    while (off < dl_len) {
        if (dl_len - off < sizeof(gsp_cmd_hdr_t)) return GSP_ERR_CORRUPT;
        gsp_cmd_hdr_t hdr;
        sw_memcpy(&hdr, dl + off, sizeof(hdr));
        if (hdr.size < sizeof(gsp_cmd_hdr_t) || (hdr.size & 3u) != 0u ||
            (uint32_t)hdr.size > (dl_len - off)) {
            return GSP_ERR_CORRUPT;
        }
        const uint8_t *cmd = dl + off;

        switch (hdr.op) {
        case GSP_OP_NOP:
            break;

        case GSP_OP_STATE: {
            if (hdr.size < sizeof(gsp_cmd_state_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_state_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            if (hdr.flags & GSP_STATE_RESET) {
                state_apply_clip(st, NULL);
                st->tx_q4 = 0;
                st->ty_q4 = 0;
                st->blend = GSP_BLEND_OVER;
            }
            st->blend = (gsp_blend_t)(hdr.flags & GSP_STATE_BLEND_MASK);
            st->tx_q4 = c.tx;
            st->ty_q4 = c.ty;
            if (hdr.flags & GSP_STATE_CLIP_EN) {
                gsp_rect_t r = { c.clip_x, c.clip_y, c.clip_w, c.clip_h };
                state_apply_clip(st, &r);
            } else if (!(hdr.flags & GSP_STATE_RESET)) {
                state_apply_clip(st, NULL);
            }
            break;
        }

        case GSP_OP_RRECT: {
            if (hdr.size < sizeof(gsp_cmd_rrect_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_rrect_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            gsp_color_t col2 = c.fill_col;
            if (hdr.flags & (GSP_RRECT_GRAD_V | GSP_RRECT_GRAD_H)) {
                if (hdr.size < sizeof(c) + 4u) return GSP_ERR_CORRUPT;
                sw_memcpy(&col2, cmd + sizeof(c), 4u);
            }
            draw_rrect(st, &c, col2);
            break;
        }

        case GSP_OP_ARC: {
            if (hdr.size < sizeof(gsp_cmd_arc_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_arc_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            draw_arc(st, &c);
            break;
        }

        case GSP_OP_POLY: {
            if (hdr.size < sizeof(gsp_cmd_poly_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_poly_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            uint32_t poff = sizeof(c);
            gsp_poly_halo_t halo;
            const gsp_poly_halo_t *hptr = NULL;
            if (hdr.flags & GSP_POLY_HALO) {
                if (hdr.size < poff + sizeof(halo)) return GSP_ERR_CORRUPT;
                sw_memcpy(&halo, cmd + poff, sizeof(halo));
                hptr = &halo;
                poff += sizeof(halo);
            }
            if (hdr.size < poff + (uint32_t)c.count * sizeof(gsp_pt_t)) return GSP_ERR_CORRUPT;
            draw_poly(st, &c, hptr, (const gsp_pt_t *)(cmd + poff));
            break;
        }

        case GSP_OP_TRIS: {
            if (hdr.size < sizeof(gsp_cmd_tris_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_tris_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            uint32_t elem = (hdr.flags & GSP_TRIS_VERTEX_COL) ? sizeof(gsp_vtx_t) : sizeof(gsp_pt_t);
            if (hdr.size < sizeof(c) + (uint32_t)c.count * elem) return GSP_ERR_CORRUPT;
            draw_tris(st, &c, cmd + sizeof(c));
            break;
        }

        case GSP_OP_TEXT: {
            if (hdr.size < sizeof(gsp_cmd_text_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_text_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            uint32_t toff = sizeof(c);
            bool has_out = (hdr.flags & GSP_TEXT_OUTLINE) != 0u;
            gsp_color_t out_col = 0u;
            if (has_out) {
                if (hdr.size < toff + 4u) return GSP_ERR_CORRUPT;
                sw_memcpy(&out_col, cmd + toff, 4u);
                toff += 4u;
            }
            if (hdr.size < toff + gsp_align4(c.text_len)) return GSP_ERR_CORRUPT;
            draw_text(st, wm, &c, has_out, out_col, (const char *)(cmd + toff));
            break;
        }

        case GSP_OP_BLIT: {
            if (hdr.size < sizeof(gsp_cmd_blit_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_blit_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            gsp_src_rect_t sr;
            const gsp_src_rect_t *srp = NULL;
            if (hdr.flags & GSP_BLIT_SRC_RECT) {
                if (hdr.size < sizeof(c) + sizeof(sr)) return GSP_ERR_CORRUPT;
                sw_memcpy(&sr, cmd + sizeof(c), sizeof(sr));
                srp = &sr;
            }
            draw_blit(st, wm, &c, srp);
            break;
        }

        case GSP_OP_CALL: {
            if (hdr.size < sizeof(gsp_cmd_call_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_call_t c;
            sw_memcpy(&c, cmd, sizeof(c));
            const gsp_cache_entry_t *ent = gsp_wm_cache_find(wm, c.dl_id);
            if (ent && ent->data && ent->len > 0u) {
                rast_state_t saved = *st;
                st->tx_q4 += c.dx;
                st->ty_q4 += c.dy;
                gsp_err_t err = exec_dl_depth(st, wm, ent->data, ent->len, depth + 1u);
                *st = saved;
                if (err != GSP_OK) return err;
            }
            break;
        }

        default:
            break;
        }

        off += hdr.size;
    }
    return GSP_OK;
}

/* ============================================================================
 * gsp_backend_t Glue
 * ============================================================================ */

static gsp_err_t sw_begin_frame(gsp_backend_t *be, const gsp_wm_t *wm,
                                uint32_t frame_id, gsp_color_t clear_col)
{
    (void)frame_id;
    gsp_sw_backend_t *sw = (gsp_sw_backend_t *)be->user;
    if (!sw || !sw->target || !sw->target->ops) return GSP_ERR_INVAL;

    if (wm && wm->canvas_w > 0u && wm->canvas_h > 0u) {
        sw->scale_x_q12 = (int32_t)(((int64_t)sw->target->width  << 12) / wm->canvas_w);
        sw->scale_y_q12 = (int32_t)(((int64_t)sw->target->height << 12) / wm->canvas_h);
    } else {
        sw->scale_x_q12 = 4096;
        sw->scale_y_q12 = 4096;
    }

    sw->target->ops->clear(sw->target, clear_col);
    return GSP_OK;
}

gsp_err_t gsp_sw_exec_dl(gsp_sw_backend_t *sw, const gsp_wm_t *wm,
                         const uint8_t *dl, uint32_t dl_len,
                         gsp_rect_t surf_bounds)
{
    if (!sw || !sw->target || !sw->target->ops) return GSP_ERR_INVAL;

    rast_state_t st;
    st.t      = sw->target;
    st.sx_q12 = sw->scale_x_q12 ? sw->scale_x_q12 : 4096;
    st.sy_q12 = sw->scale_y_q12 ? sw->scale_y_q12 : 4096;
    st.su_q12 = (st.sx_q12 + st.sy_q12) >> 1;

    int32_t sx0 = (int32_t)((((int64_t)surf_bounds.x * st.sx_q12) + 2048) >> 12);
    int32_t sy0 = (int32_t)((((int64_t)surf_bounds.y * st.sy_q12) + 2048) >> 12);
    int32_t sx1 = (int32_t)((((int64_t)(surf_bounds.x + surf_bounds.w) * st.sx_q12) + 2048) >> 12);
    int32_t sy1 = (int32_t)((((int64_t)(surf_bounds.y + surf_bounds.h) * st.sy_q12) + 2048) >> 12);
    st.surf_x0 = imax32(0, sx0);
    st.surf_y0 = imax32(0, sy0);
    st.surf_x1 = imin32(sw->target->width,  sx1);
    st.surf_y1 = imin32(sw->target->height, sy1);
    st.clip_x0 = st.surf_x0;
    st.clip_y0 = st.surf_y0;
    st.clip_x1 = st.surf_x1;
    st.clip_y1 = st.surf_y1;
    st.tx_q4   = 0;
    st.ty_q4   = 0;
    st.blend   = GSP_BLEND_OVER;

    return exec_dl_depth(&st, wm, dl, dl_len, 0u);
}

static gsp_err_t sw_render_surface(gsp_backend_t *be, const gsp_wm_t *wm,
                                   const gsp_surface_t *surf)
{
    gsp_sw_backend_t *sw = (gsp_sw_backend_t *)be->user;
    if (!surf->dl_data || surf->dl_len == 0u) return GSP_OK;
    return gsp_sw_exec_dl(sw, wm, surf->dl_data, surf->dl_len, surf->bounds);
}

void gsp_sw_backend_init(gsp_sw_backend_t *sw, gsp_target_t *target)
{
    if (!sw) return;
    sw->target              = target;
    sw->scale_x_q12         = 4096;
    sw->scale_y_q12         = 4096;
    sw->base.user           = sw;
    sw->base.begin_frame    = sw_begin_frame;
    sw->base.render_surface = sw_render_surface;
    sw->base.end_frame      = NULL;
    sw->base.on_cache_dl    = NULL;
    sw->base.on_texture     = NULL;
    sw->base.on_surface_cfg = NULL;
}
