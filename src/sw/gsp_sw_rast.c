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

static uint32_t isqrt32(uint32_t v)
{
    uint32_t res = 0u;
    uint32_t bit = 1u << 30;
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
    return res;
}

static uint32_t isqrt64(uint64_t v)
{
    if (v <= 0xFFFFFFFFu) return isqrt32((uint32_t)v);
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

/* Returns [0, 3600) decidegrees; 0 = +X, CW positive in Y-down screen coords. Pure 32-bit div. */
static int32_t atan2_ddeg(int32_t dy, int32_t dx)
{
    if (dx == 0 && dy == 0) return 0;
    uint32_t ax = (uint32_t)iabs32(dx);
    uint32_t ay = (uint32_t)iabs32(dy);
    uint32_t a, b;
    bool swapped;
    if (ay <= ax) { a = ay; b = ax; swapped = false; }
    else          { a = ax; b = ay; swapped = true;  }

    while (b > 0x7FFFFu) { a >>= 1; b >>= 1; }
    uint32_t t    = (a << 12) / b; /* 0..4096, pure 32-bit division */
    uint32_t idx  = t >> 8;
    uint32_t frac = t & 255u;
    if (idx >= 16u) { idx = 16u; frac = 0u; }
    int32_t ang = (int32_t)k_atan_ddeg[idx];
    if (idx < 16u) {
        ang += (((int32_t)k_atan_ddeg[idx + 1u] - ang) * (int32_t)frac + 128) >> 8;
    }
    if (swapped) ang = 900 - ang;

    if (dx >= 0 && dy >= 0) return ang;
    if (dx <  0 && dy >= 0) return 1800 - ang;
    if (dx <  0 && dy <  0) return 1800 + ang;
    return (ang == 0) ? 0 : (3600 - ang);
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

static const gsp_sink_ops_t k_argb_ops = {
    argb_pack, argb_clear_rect, argb_blend_span, argb_blend_px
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
    return st->vp_x_q4 + (int32_t)((((int64_t)(log_x_q4 + st->tx_q4) * st->sx_q12) + 2048) >> 12);
}

static inline int32_t map_y_q4(const rast_state_t *st, int32_t log_y_q4)
{
    return st->vp_y_q4 + (int32_t)((((int64_t)(log_y_q4 + st->ty_q4) * st->sy_q12) + 2048) >> 12);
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

    int32_t px0 = (st->vp_x_q4 >> 4) + (int32_t)((((int64_t)bx0_q4 * st->sx_q12) + 32768) >> 16);
    int32_t py0 = (st->vp_y_q4 >> 4) + (int32_t)((((int64_t)by0_q4 * st->sy_q12) + 32768) >> 16);
    int32_t px1 = (st->vp_x_q4 >> 4) + (int32_t)((((int64_t)bx1_q4 * st->sx_q12) + 32768) >> 16);
    int32_t py1 = (st->vp_y_q4 >> 4) + (int32_t)((((int64_t)by1_q4 * st->sy_q12) + 32768) >> 16);

    st->clip_x0 = imax32(st->base_clip_x0, px0);
    st->clip_y0 = imax32(st->base_clip_y0, py0);
    st->clip_x1 = imin32(st->base_clip_x1, px1);
    st->clip_y1 = imin32(st->base_clip_y1, py1);
}

/* ============================================================================
 * OP_RRECT (Rect / Rounded Rect / Border / H-V Gradient, Pure 32-bit Math)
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
    int32_t mid_x0 = imax32(px0, ((x0_q4 + bw_q4 + 24) >> 4));
    int32_t mid_x1 = imin32(px1, ((x1_q4 - bw_q4 - 8) >> 4));

    for (int32_t y = py0; y < py1; y++) {
        int32_t py_q4 = (y << 4) + 8;
        int32_t dy_q4 = iabs32(py_q4 - cy_q4);
        int32_t qy_q4 = dy_q4 - by_q4;

        gsp_native_col_t row_fill = nfill;
        if (has_grad_v) {
            int32_t t256 = (int32_t)(((int64_t)(py_q4 - y0_q4) * (int64_t)inv_h_q16) >> 16);
            row_fill = s->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));
        }

        bool flat_row = (!has_grad_h && dy_q4 <= (hy_q4 - imax32(r_q4, bw_q4) - 8) && mid_x0 < mid_x1);

        for (int32_t x = px0; x < px1; x++) {
            if (flat_row && x == mid_x0) {
                if (fill_vis) s->ops->blend_span(s, mid_x0, mid_x1, y, row_fill, 255u, st->blend);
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
                int32_t t256 = (int32_t)(((int64_t)(px_q4 - x0_q4) * (int64_t)inv_w_q16) >> 16);
                px_fill = s->ops->pack_color(lerp_argb(c->fill_col, fill_col2, t256));
            }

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
 * OP_ARC (Circle / Ring / Sector / Gauge with Round Caps)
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
    if (!full && sweep < 0) { start += sweep; sweep = -sweep; }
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

    gsp_sink_t *s = st->s;
    gsp_native_col_t ncol = s->ops->pack_color(c->col);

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
                        sd = (int32_t)isqrt64(dc0 < dc1 ? dc0 : dc1) - r_cap_q4;
                    } else {
                        int32_t p0 = (int32_t)(((int64_t)dx * s0_q14 - (int64_t)dy * c0_q14) >> 14);
                        int32_t p1 = (int32_t)(((int64_t)dy * c1_q14 - (int64_t)dx * s1_q14) >> 14);
                        int32_t edge_sd = imin32(p0 < 0 ? 1024 : p0, p1 < 0 ? 1024 : p1);
                        sd = imax32(sd_rad, edge_sd);
                    }
                } else if (!round_cap) {
                    int32_t p0 = (int32_t)(((int64_t)dx * s0_q14 - (int64_t)dy * c0_q14) >> 14);
                    int32_t p1 = (int32_t)(((int64_t)dy * c1_q14 - (int64_t)dx * s1_q14) >> 14);
                    if (rel < 450 && p0 > -16) sd = imax32(sd, p0);
                    if ((sweep - rel) < 450 && p1 > -16) sd = imax32(sd, p1);
                }
            }

            uint8_t cov = sdf_cov(sd);
            if (cov > 0u) s->ops->blend_px(s, x, y, ncol, cov, st->blend);
        }
    }
}

/* ============================================================================
 * OP_POLY (Unit-Tangent Precomputed Capsule SDF: ZERO Div in Pixel Loop!)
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
    uint64_t ab2 = (uint64_t)(int64_t)abx * (uint64_t)(int64_t)abx +
                   (uint64_t)(int64_t)aby * (uint64_t)(int64_t)aby;
    int32_t ab_len = (ab2 > 0u) ? (int32_t)isqrt64(ab2) : 0;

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
    gsp_sink_t *s = st->s;

    for (int32_t y = py0; y < py1; y++) {
        int32_t apy = ((y << 4) + 8) - ay;
        for (int32_t x = px0; x < px1; x++) {
            int32_t apx = ((x << 4) + 8) - ax;
            int32_t sd;
            if (ab_len == 0) {
                uint64_t d2 = (uint64_t)(int64_t)apx * (uint64_t)(int64_t)apx +
                              (uint64_t)(int64_t)apy * (uint64_t)(int64_t)apy;
                if (d2 > r_lim2) continue;
                sd = (int32_t)isqrt64(d2) - half_w_q4;
            } else {
                int32_t along = (int32_t)(((int64_t)apx * ux_q14 + (int64_t)apy * uy_q14) >> 14);
                int32_t perp  = iabs32((int32_t)(((int64_t)apx * uy_q14 - (int64_t)apy * ux_q14) >> 14));
                if (perp > r_lim) continue;

                if (along >= 0 && along <= ab_len) {
                    /* 95% of segment pixels: ZERO division AND ZERO sqrt! */
                    sd = perp - half_w_q4;
                } else {
                    int32_t ex = (along < 0) ? -along : (along - ab_len);
                    if (ex > r_lim) continue;
                    if (round_cap) {
                        uint32_t d2 = (uint32_t)ex * (uint32_t)ex + (uint32_t)perp * (uint32_t)perp;
                        if (d2 > r_lim2) continue;
                        sd = (int32_t)isqrt32(d2) - half_w_q4;
                    } else {
                        sd = imax32(perp - half_w_q4, ex);
                    }
                }
            }

            uint8_t cov = sdf_cov(sd);
            if (cov > 0u) s->ops->blend_px(s, x, y, ncol, cov, st->blend);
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

    if (has_halo && halo->halo_w > 0 && GSP_COL_A(halo->halo_col) > 0u) {
        int32_t hw = half_w + map_u_q4(st, halo->halo_w);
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
 * OP_TRIS (Edge-Function Flat & Reciprocal-Interpolated Gouraud: 0 __divdi3!)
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

    gsp_sink_t *s = st->s;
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
 * OP_TEXT (UTF-8 + Unified MONO1 / A4 Antialiased / SDF8 Distance-Field Glyphs)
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
    /* design px -> physical Q4 multiplier in Q8 */
    int32_t d2p_q8 = (phys_em_q4 << 4) / (int32_t)em_px;
    if (d2p_q8 <= 0) return;
    int32_t inv_d2p_q8 = (1 << 16) / d2p_q8; /* physical px -> design px in Q8 */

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
    for (int32_t y = py0; y < py1; y++) {
        int32_t dy_q4 = ((y << 4) + 8) - gy0_q4;
        int32_t sy_q8 = ((dy_q4 * inv_d2p_q8) >> 4) - 128;
        int32_t iy = sy_q8 >> 8;
        int32_t fy = sy_q8 & 255;

        for (int32_t x = px0; x < px1; x++) {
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
            if (has_out) {
                uint8_t cov_o = sdf_cov(sd_q4 - out_q4);
                uint8_t cov_halo = (cov_o > cov_fg) ? (uint8_t)(cov_o - cov_fg) : 0u;
                if (cov_halo > 0u) s->ops->blend_px(s, x, y, nout, cov_halo, st->blend);
            }
            if (cov_fg > 0u) s->ops->blend_px(s, x, y, nfg, cov_fg, st->blend);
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

    if (has_out) {
        for (int32_t y = py0; y < py1; y++) {
            int32_t sy = ((y - gy0) * (int32_t)g->h) / dh;
            const uint8_t *row = g->data + (uint32_t)sy * g->stride;
            for (int32_t x = px0; x < px1; x++) {
                int32_t sx = ((x - gx0) * (int32_t)g->w) / dw;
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

    for (int32_t y = py0; y < py1; y++) {
        int32_t sy = ((y - gy0) * (int32_t)g->h) / dh;
        const uint8_t *row = g->data + (uint32_t)sy * g->stride;
        for (int32_t x = px0; x < px1; x++) {
            int32_t sx = ((x - gx0) * (int32_t)g->w) / dw;
            uint8_t nib = (sx & 1) ? (row[sx >> 1] & 0x0Fu) : (row[sx >> 1] >> 4);
            if (nib > 0u) s->ops->blend_px(s, x, y, nfg, (uint8_t)(nib * 17u), st->blend);
        }
    }
}

static int32_t measure_glyph_str_phys_q4(const gsp_font_prov_t *fp, uint16_t font_id,
                                         int32_t phys_em_q4, const char *utf8, uint32_t len,
                                         int32_t *out_w_q4, int32_t *out_h_q4)
{
    int32_t max_w = 0, cur_w = 0, lines = 1;
    int32_t line_h_q4 = (phys_em_q4 * 5) >> 2;
    int32_t vis_h_q4  = phys_em_q4;
    uint32_t pos = 0u;
    int32_t last_trail_q4 = 0;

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
            int32_t dot = imax32(1, (phys_em_q4 + ((int32_t)em << 3)) / ((int32_t)em << 4));
            int32_t adv = (int32_t)g.advance_x * dot << 4;
            int32_t gw  = ((int32_t)g.w + (g.bold ? 1 : 0)) * dot << 4;
            cur_w += adv;
            last_trail_q4 = (adv > gw) ? (adv - gw) : 0;
            vis_h_q4  = (int32_t)g.h * dot << 4;
            line_h_q4 = ((int32_t)g.h + 2) * dot << 4;
        } else {
            int32_t adv = ((int32_t)g.advance_x * phys_em_q4) / (int32_t)em;
            cur_w += adv;
            last_trail_q4 = 0;
        }
    }
    if (cur_w - last_trail_q4 > max_w) max_w = cur_w - last_trail_q4;
    if (out_w_q4) *out_w_q4 = max_w;
    if (out_h_q4) *out_h_q4 = (lines > 1) ? ((lines - 1) * line_h_q4 + vis_h_q4) : vis_h_q4;
    return line_h_q4;
}

static void draw_text(const rast_state_t *st, const gsp_cmd_text_t *c,
                      bool has_out, gsp_color_t out_col, const char *utf8)
{
    if (c->text_len == 0u || GSP_COL_A(c->col) == 0u) return;
    const gsp_font_prov_t *fp = st->fp ? st->fp : gsp_font_ref_provider();

    int32_t phys_em_q4 = map_u_q4(st, c->size_q4 > 0 ? c->size_q4 : GSP_PX(8));
    if (phys_em_q4 < 16) phys_em_q4 = 16;

    int32_t tw_q4 = 0, th_q4 = 0;
    int32_t line_h_q4 = measure_glyph_str_phys_q4(fp, c->font_id, phys_em_q4,
                                                  utf8, c->text_len, &tw_q4, &th_q4);

    uint8_t ah = (c->hdr.flags & GSP_TEXT_ALIGN_H_MASK) >> GSP_TEXT_ALIGN_H_SHIFT;
    uint8_t av = (c->hdr.flags & GSP_TEXT_ALIGN_V_MASK) >> GSP_TEXT_ALIGN_V_SHIFT;

    int32_t bx_q4 = map_x_q4(st, c->x);
    int32_t by_q4 = map_y_q4(st, c->y);
    if (ah == GSP_ALIGN_CENTER) bx_q4 -= (tw_q4 >> 1);
    else if (ah == GSP_ALIGN_RIGHT) bx_q4 -= tw_q4;
    if (av == GSP_VALIGN_MIDDLE) by_q4 -= (th_q4 >> 1);
    else if (av == GSP_VALIGN_BOTTOM) by_q4 -= th_q4;

    bool do_out = has_out && GSP_COL_A(out_col) > 0u;
    gsp_native_col_t nfg  = st->s->ops->pack_color(c->col);
    gsp_native_col_t nout = do_out ? st->s->ops->pack_color(out_col) : 0u;

    /* Pass 0 (optional): MONO1 halo outline behind whole string; Pass 1: all foreground glyphs. */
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
                int32_t dot = imax32(1, (phys_em_q4 + ((int32_t)em << 3)) / ((int32_t)em << 4));
                int32_t ox  = (pen_x_q4 + 8) >> 4;
                int32_t oy  = (pen_y_q4 + 8) >> 4;
                int32_t opx = imax32(1, (st->su_q12 + 2048) >> 12);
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
                pen_x_q4 += (int32_t)g.advance_x * dot << 4;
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
 * OP_BLIT (Registered Texture / Sprite Atlas, Pure 32-bit Math)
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

    for (int32_t y = py0; y < py1; y++) {
        int32_t ty = sy0 + ((y - dy0) * sh) / dh;
        for (int32_t x = px0; x < px1; x++) {
            int32_t tx = sx0 + ((x - dx0) * sw) / dw;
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
                /* Push strict child scope anchored at current (tx, ty) and current clip */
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
            /* Caller-specified physical viewport (stretch / safe margin / PiP) */
            sw->vp_x_px     = sw->viewport.x;
            sw->vp_y_px     = sw->viewport.y;
            sw->vp_w_px     = sw->viewport.w;
            sw->vp_h_px     = sw->viewport.h;
            sw->scale_x_q12 = (int32_t)(((uint32_t)sw->vp_w_px << 12) / snap->canvas_w);
            sw->scale_y_q12 = (int32_t)(((uint32_t)sw->vp_h_px << 12) / snap->canvas_h);
        } else {
            /* Default: isotropic centered FIT (circles remain circles on ANY aspect ratio!) */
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
    st.s       = sw->sink;
    st.fp      = sw->font_prov;
    st.vp_x_q4 = sw->vp_x_px << 4;
    st.vp_y_q4 = sw->vp_y_px << 4;
    st.sx_q12  = sw->scale_x_q12 ? sw->scale_x_q12 : 4096;
    st.sy_q12  = sw->scale_y_q12 ? sw->scale_y_q12 : 4096;
    st.su_q12  = (st.sx_q12 + st.sy_q12) >> 1;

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
