#include "gsp/gsp_enc.h"

static void gsp_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static uint32_t gsp_cstrlen(const char *s)
{
    uint32_t n = 0;
    if (!s) return 0;
    while (s[n] != '\0') n++;
    return n;
}

static uint8_t *enc_alloc(gsp_enc_t *e, uint32_t size)
{
    if (!e || !e->buf || (size & 3u) != 0u || size > 0xFFFFu) {
        if (e) e->overflow = true;
        return NULL;
    }
    if (e->overflow || size > (e->cap - e->len)) {
        e->overflow = true;
        return NULL;
    }
    uint8_t *ptr = e->buf + e->len;
    e->len += size;
    e->cmd_count++;
    return ptr;
}

void gsp_enc_init(gsp_enc_t *e, void *buf, uint32_t cap)
{
    if (!e) return;
    e->buf       = (uint8_t *)buf;
    e->cap       = cap & ~3u;
    e->len       = 0u;
    e->cmd_count = 0u;
    e->overflow  = false;
}

void gsp_enc_reset(gsp_enc_t *e)
{
    if (!e) return;
    e->len       = 0u;
    e->cmd_count = 0u;
    e->overflow  = false;
}

gsp_err_t gsp_dl_validate(const void *dl_buf, uint32_t dl_len)
{
    if (dl_len == 0u) return GSP_OK;
    if (!dl_buf || (dl_len & 3u) != 0u) return GSP_ERR_CORRUPT;

    const uint8_t *p = (const uint8_t *)dl_buf;
    uint32_t off = 0u;

    while (off < dl_len) {
        if (dl_len - off < sizeof(gsp_cmd_hdr_t)) return GSP_ERR_CORRUPT;
        gsp_cmd_hdr_t hdr;
        gsp_memcpy(&hdr, p + off, sizeof(hdr));
        if (hdr.size < sizeof(gsp_cmd_hdr_t) || (hdr.size & 3u) != 0u) return GSP_ERR_CORRUPT;
        if ((uint32_t)hdr.size > (dl_len - off)) return GSP_ERR_CORRUPT;

        const uint8_t *cmd = p + off;
        switch (hdr.op) {
        case GSP_OP_NOP:
            break;
        case GSP_OP_STATE:
            if (hdr.size < sizeof(gsp_cmd_state_t)) return GSP_ERR_CORRUPT;
            break;
        case GSP_OP_RRECT: {
            uint32_t need = sizeof(gsp_cmd_rrect_t) +
                ((hdr.flags & (GSP_RRECT_GRAD_V | GSP_RRECT_GRAD_H)) ? 4u : 0u);
            if (hdr.size < need) return GSP_ERR_CORRUPT;
            break;
        }
        case GSP_OP_ARC:
            if (hdr.size < sizeof(gsp_cmd_arc_t)) return GSP_ERR_CORRUPT;
            break;
        case GSP_OP_POLY: {
            if (hdr.size < sizeof(gsp_cmd_poly_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_poly_t c;
            gsp_memcpy(&c, cmd, sizeof(c));
            uint32_t need = sizeof(gsp_cmd_poly_t) +
                            ((hdr.flags & GSP_POLY_HALO) ? sizeof(gsp_poly_halo_t) : 0u) +
                            (uint32_t)c.count * sizeof(gsp_pt_t);
            if (hdr.size < need) return GSP_ERR_CORRUPT;
            break;
        }
        case GSP_OP_TRIS: {
            if (hdr.size < sizeof(gsp_cmd_tris_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_tris_t c;
            gsp_memcpy(&c, cmd, sizeof(c));
            uint32_t elem = (hdr.flags & GSP_TRIS_VERTEX_COL) ? sizeof(gsp_vtx_t) : sizeof(gsp_pt_t);
            uint32_t need = sizeof(gsp_cmd_tris_t) + (uint32_t)c.count * elem;
            if (hdr.size < need) return GSP_ERR_CORRUPT;
            break;
        }
        case GSP_OP_TEXT: {
            if (hdr.size < sizeof(gsp_cmd_text_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_text_t c;
            gsp_memcpy(&c, cmd, sizeof(c));
            uint32_t need = sizeof(gsp_cmd_text_t) +
                            ((hdr.flags & GSP_TEXT_OUTLINE) ? 4u : 0u) +
                            gsp_align4(c.text_len);
            if (hdr.size < need) return GSP_ERR_CORRUPT;
            break;
        }
        case GSP_OP_BLIT: {
            uint32_t need = sizeof(gsp_cmd_blit_t) +
                            ((hdr.flags & GSP_BLIT_SRC_RECT) ? sizeof(gsp_src_rect_t) : 0u);
            if (hdr.size < need) return GSP_ERR_CORRUPT;
            break;
        }
        case GSP_OP_CALL:
            if (hdr.size < sizeof(gsp_cmd_call_t)) return GSP_ERR_CORRUPT;
            break;
        default:
            /* Forward compatibility: skip unknown opcode using validated aligned hdr.size. */
            break;
        }
        off += hdr.size;
    }
    return GSP_OK;
}

gsp_err_t gsp_enc_state(gsp_enc_t *e, const gsp_rect_t *clip,
                        gsp_fx_t tx, gsp_fx_t ty, gsp_blend_t blend, bool reset)
{
    uint8_t *dst = enc_alloc(e, sizeof(gsp_cmd_state_t));
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_state_t c;
    c.hdr.op    = GSP_OP_STATE;
    c.hdr.flags = (uint8_t)(((uint32_t)blend & GSP_STATE_BLEND_MASK) |
                            (clip ? GSP_STATE_CLIP_EN : 0u) |
                            (reset ? GSP_STATE_RESET : 0u));
    c.hdr.size  = (uint16_t)sizeof(c);
    c.clip_x    = clip ? clip->x : 0;
    c.clip_y    = clip ? clip->y : 0;
    c.clip_w    = clip ? clip->w : 0;
    c.clip_h    = clip ? clip->h : 0;
    c.tx        = tx;
    c.ty        = ty;
    gsp_memcpy(dst, &c, sizeof(c));
    return GSP_OK;
}

gsp_err_t gsp_enc_reset_state(gsp_enc_t *e)
{
    return gsp_enc_state(e, NULL, 0, 0, GSP_BLEND_OVER, true);
}

gsp_err_t gsp_enc_clip(gsp_enc_t *e, int16_t x, int16_t y, int16_t w, int16_t h)
{
    gsp_rect_t r = { x, y, w, h };
    return gsp_enc_state(e, &r, 0, 0, GSP_BLEND_OVER, false);
}

gsp_err_t gsp_enc_rect(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                       gsp_color_t fill_col)
{
    return gsp_enc_rrect(e, x, y, w, h, 0, fill_col, 0, 0u);
}

gsp_err_t gsp_enc_rrect(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                        gsp_fx_t radius, gsp_color_t fill_col,
                        gsp_fx_t border_w, gsp_color_t border_col)
{
    uint8_t *dst = enc_alloc(e, sizeof(gsp_cmd_rrect_t));
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_rrect_t c;
    c.hdr.op     = GSP_OP_RRECT;
    c.hdr.flags  = (border_w > 0 && GSP_COL_A(border_col) > 0u) ? GSP_RRECT_BORDER : 0u;
    c.hdr.size   = (uint16_t)sizeof(c);
    c.x          = x;
    c.y          = y;
    c.w          = w;
    c.h          = h;
    c.radius     = radius;
    c.border_w   = border_w;
    c.fill_col   = fill_col;
    c.border_col = border_col;
    gsp_memcpy(dst, &c, sizeof(c));
    return GSP_OK;
}

gsp_err_t gsp_enc_rrect_grad(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                             gsp_fx_t radius, gsp_color_t fill_col1, gsp_color_t fill_col2,
                             bool vertical, gsp_fx_t border_w, gsp_color_t border_col)
{
    uint32_t sz = sizeof(gsp_cmd_rrect_t) + sizeof(gsp_color_t);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_rrect_t c;
    c.hdr.op     = GSP_OP_RRECT;
    c.hdr.flags  = (uint8_t)(((border_w > 0 && GSP_COL_A(border_col) > 0u) ? GSP_RRECT_BORDER : 0u) |
                             (vertical ? GSP_RRECT_GRAD_V : GSP_RRECT_GRAD_H));
    c.hdr.size   = (uint16_t)sz;
    c.x          = x;
    c.y          = y;
    c.w          = w;
    c.h          = h;
    c.radius     = radius;
    c.border_w   = border_w;
    c.fill_col   = fill_col1;
    c.border_col = border_col;
    gsp_memcpy(dst, &c, sizeof(c));
    gsp_memcpy(dst + sizeof(c), &fill_col2, sizeof(fill_col2));
    return GSP_OK;
}

gsp_err_t gsp_enc_circle(gsp_enc_t *e, gsp_fx_t cx, gsp_fx_t cy, gsp_fx_t r, gsp_color_t col)
{
    return gsp_enc_arc(e, cx, cy, r, 0, 0, 3600, col, false);
}

gsp_err_t gsp_enc_arc(gsp_enc_t *e, gsp_fx_t cx, gsp_fx_t cy,
                      gsp_fx_t r_outer, gsp_fx_t r_inner,
                      int16_t start_ddeg, int16_t sweep_ddeg,
                      gsp_color_t col, bool round_cap)
{
    uint8_t *dst = enc_alloc(e, sizeof(gsp_cmd_arc_t));
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_arc_t c;
    c.hdr.op     = GSP_OP_ARC;
    c.hdr.flags  = round_cap ? GSP_ARC_ROUND_CAP : 0u;
    c.hdr.size   = (uint16_t)sizeof(c);
    c.cx         = cx;
    c.cy         = cy;
    c.r_outer    = r_outer;
    c.r_inner    = r_inner;
    c.start_ddeg = start_ddeg;
    c.sweep_ddeg = sweep_ddeg;
    c.col        = col;
    gsp_memcpy(dst, &c, sizeof(c));
    return GSP_OK;
}

gsp_err_t gsp_enc_poly(gsp_enc_t *e, const gsp_pt_t *pts, uint16_t count,
                       gsp_fx_t width, gsp_color_t col, bool closed, bool round_cap)
{
    if (!pts || count < 2u) return GSP_ERR_INVAL;
    uint32_t sz = sizeof(gsp_cmd_poly_t) + (uint32_t)count * sizeof(gsp_pt_t);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_poly_t c;
    c.hdr.op    = GSP_OP_POLY;
    c.hdr.flags = (uint8_t)((closed ? GSP_POLY_CLOSED : 0u) |
                            (round_cap ? GSP_POLY_ROUND_CAP : 0u));
    c.hdr.size  = (uint16_t)sz;
    c.count     = count;
    c.width     = width;
    c.col       = col;
    gsp_memcpy(dst, &c, sizeof(c));
    gsp_memcpy(dst + sizeof(c), pts, (uint32_t)count * sizeof(gsp_pt_t));
    return GSP_OK;
}

gsp_err_t gsp_enc_poly_halo(gsp_enc_t *e, const gsp_pt_t *pts, uint16_t count,
                            gsp_fx_t width, gsp_color_t col,
                            gsp_fx_t halo_w, gsp_color_t halo_col,
                            bool closed, bool round_cap)
{
    if (!pts || count < 2u) return GSP_ERR_INVAL;
    if (halo_w <= 0 || GSP_COL_A(halo_col) == 0u) {
        return gsp_enc_poly(e, pts, count, width, col, closed, round_cap);
    }
    uint32_t sz = sizeof(gsp_cmd_poly_t) + sizeof(gsp_poly_halo_t) +
                  (uint32_t)count * sizeof(gsp_pt_t);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_poly_t c;
    c.hdr.op    = GSP_OP_POLY;
    c.hdr.flags = (uint8_t)((closed ? GSP_POLY_CLOSED : 0u) |
                            (round_cap ? GSP_POLY_ROUND_CAP : 0u) |
                            GSP_POLY_HALO);
    c.hdr.size  = (uint16_t)sz;
    c.count     = count;
    c.width     = width;
    c.col       = col;

    gsp_poly_halo_t h;
    h.halo_col = halo_col;
    h.halo_w   = halo_w;
    h.rsv      = 0u;

    gsp_memcpy(dst, &c, sizeof(c));
    gsp_memcpy(dst + sizeof(c), &h, sizeof(h));
    gsp_memcpy(dst + sizeof(c) + sizeof(h), pts, (uint32_t)count * sizeof(gsp_pt_t));
    return GSP_OK;
}

gsp_err_t gsp_enc_line(gsp_enc_t *e, gsp_fx_t x0, gsp_fx_t y0, gsp_fx_t x1, gsp_fx_t y1,
                       gsp_fx_t width, gsp_color_t col, bool round_cap)
{
    gsp_pt_t pts[2] = { { x0, y0 }, { x1, y1 } };
    return gsp_enc_poly(e, pts, 2u, width, col, false, round_cap);
}

gsp_err_t gsp_enc_line_halo(gsp_enc_t *e, gsp_fx_t x0, gsp_fx_t y0, gsp_fx_t x1, gsp_fx_t y1,
                            gsp_fx_t width, gsp_color_t col,
                            gsp_fx_t halo_w, gsp_color_t halo_col, bool round_cap)
{
    gsp_pt_t pts[2] = { { x0, y0 }, { x1, y1 } };
    return gsp_enc_poly_halo(e, pts, 2u, width, col, halo_w, halo_col, false, round_cap);
}

gsp_err_t gsp_enc_tris_flat(gsp_enc_t *e, uint8_t mode, const gsp_pt_t *pts,
                            uint16_t count, gsp_color_t col)
{
    if (!pts || count < 3u) return GSP_ERR_INVAL;
    uint32_t sz = sizeof(gsp_cmd_tris_t) + (uint32_t)count * sizeof(gsp_pt_t);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_tris_t c;
    c.hdr.op    = GSP_OP_TRIS;
    c.hdr.flags = (uint8_t)(mode & GSP_TRIS_MODE_MASK);
    c.hdr.size  = (uint16_t)sz;
    c.count     = count;
    c.rsv       = 0u;
    c.flat_col  = col;
    gsp_memcpy(dst, &c, sizeof(c));
    gsp_memcpy(dst + sizeof(c), pts, (uint32_t)count * sizeof(gsp_pt_t));
    return GSP_OK;
}

gsp_err_t gsp_enc_tris_vtx(gsp_enc_t *e, uint8_t mode, const gsp_vtx_t *vtx,
                           uint16_t count)
{
    if (!vtx || count < 3u) return GSP_ERR_INVAL;
    uint32_t sz = sizeof(gsp_cmd_tris_t) + (uint32_t)count * sizeof(gsp_vtx_t);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_tris_t c;
    c.hdr.op    = GSP_OP_TRIS;
    c.hdr.flags = (uint8_t)((mode & GSP_TRIS_MODE_MASK) | GSP_TRIS_VERTEX_COL);
    c.hdr.size  = (uint16_t)sz;
    c.count     = count;
    c.rsv       = 0u;
    c.flat_col  = 0u;
    gsp_memcpy(dst, &c, sizeof(c));
    gsp_memcpy(dst + sizeof(c), vtx, (uint32_t)count * sizeof(gsp_vtx_t));
    return GSP_OK;
}

static gsp_err_t enc_text_impl(gsp_enc_t *e, uint16_t font_id, gsp_fx_t x, gsp_fx_t y,
                               const char *utf8, uint16_t len,
                               gsp_color_t col, bool has_outline, gsp_color_t outline_col,
                               gsp_align_h_t ah, gsp_align_v_t av)
{
    if (!utf8 && len > 0u) return GSP_ERR_INVAL;
    uint32_t padded = gsp_align4(len);
    uint32_t sz = sizeof(gsp_cmd_text_t) + (has_outline ? 4u : 0u) + padded;
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_text_t c;
    c.hdr.op    = GSP_OP_TEXT;
    c.hdr.flags = (uint8_t)((((uint32_t)ah << GSP_TEXT_ALIGN_H_SHIFT) & GSP_TEXT_ALIGN_H_MASK) |
                            (((uint32_t)av << GSP_TEXT_ALIGN_V_SHIFT) & GSP_TEXT_ALIGN_V_MASK) |
                            (has_outline ? GSP_TEXT_OUTLINE : 0u));
    c.hdr.size  = (uint16_t)sz;
    c.x         = x;
    c.y         = y;
    c.font_id   = font_id;
    c.text_len  = len;
    c.col       = col;

    uint32_t off = sizeof(c);
    gsp_memcpy(dst, &c, sizeof(c));
    if (has_outline) {
        gsp_memcpy(dst + off, &outline_col, 4u);
        off += 4u;
    }
    if (len > 0u) gsp_memcpy(dst + off, utf8, len);
    for (uint32_t i = len; i < padded; i++) dst[off + i] = 0u;
    return GSP_OK;
}

gsp_err_t gsp_enc_text(gsp_enc_t *e, uint16_t font_id, gsp_fx_t x, gsp_fx_t y,
                       const char *utf8, uint16_t len, gsp_color_t col,
                       gsp_align_h_t ah, gsp_align_v_t av)
{
    return enc_text_impl(e, font_id, x, y, utf8, len, col, false, 0u, ah, av);
}

gsp_err_t gsp_enc_text_outline(gsp_enc_t *e, uint16_t font_id, gsp_fx_t x, gsp_fx_t y,
                               const char *utf8, uint16_t len,
                               gsp_color_t col, gsp_color_t outline_col,
                               gsp_align_h_t ah, gsp_align_v_t av)
{
    return enc_text_impl(e, font_id, x, y, utf8, len, col,
                         GSP_COL_A(outline_col) > 0u, outline_col, ah, av);
}

gsp_err_t gsp_enc_text_cstr(gsp_enc_t *e, uint16_t font_id, gsp_fx_t x, gsp_fx_t y,
                            const char *cstr, gsp_color_t col,
                            gsp_align_h_t ah, gsp_align_v_t av)
{
    return gsp_enc_text(e, font_id, x, y, cstr, (uint16_t)gsp_cstrlen(cstr), col, ah, av);
}

gsp_err_t gsp_enc_text_cstr_outline(gsp_enc_t *e, uint16_t font_id, gsp_fx_t x, gsp_fx_t y,
                                    const char *cstr, gsp_color_t col, gsp_color_t outline_col,
                                    gsp_align_h_t ah, gsp_align_v_t av)
{
    return gsp_enc_text_outline(e, font_id, x, y, cstr, (uint16_t)gsp_cstrlen(cstr),
                                col, outline_col, ah, av);
}

gsp_err_t gsp_enc_blit(gsp_enc_t *e, uint16_t tex_id,
                       gsp_fx_t dst_x, gsp_fx_t dst_y, gsp_fx_t dst_w, gsp_fx_t dst_h,
                       gsp_color_t tint_col, const gsp_src_rect_t *src_rect)
{
    uint32_t sz = sizeof(gsp_cmd_blit_t) + (src_rect ? sizeof(gsp_src_rect_t) : 0u);
    uint8_t *dst = enc_alloc(e, sz);
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_blit_t c;
    c.hdr.op    = GSP_OP_BLIT;
    c.hdr.flags = (uint8_t)((src_rect ? GSP_BLIT_SRC_RECT : 0u) |
                            ((tint_col != 0xFFFFFFFFu) ? GSP_BLIT_TINT : 0u));
    c.hdr.size  = (uint16_t)sz;
    c.tex_id    = tex_id;
    c.rsv       = 0u;
    c.dst_x     = dst_x;
    c.dst_y     = dst_y;
    c.dst_w     = dst_w;
    c.dst_h     = dst_h;
    c.tint_col  = tint_col;
    gsp_memcpy(dst, &c, sizeof(c));
    if (src_rect) {
        gsp_memcpy(dst + sizeof(c), src_rect, sizeof(*src_rect));
    }
    return GSP_OK;
}

gsp_err_t gsp_enc_call(gsp_enc_t *e, uint16_t dl_id, gsp_fx_t dx, gsp_fx_t dy)
{
    uint8_t *dst = enc_alloc(e, sizeof(gsp_cmd_call_t));
    if (!dst) return GSP_ERR_OVERFLOW;

    gsp_cmd_call_t c;
    c.hdr.op    = GSP_OP_CALL;
    c.hdr.flags = 0u;
    c.hdr.size  = (uint16_t)sizeof(c);
    c.dl_id     = dl_id;
    c.rsv       = 0u;
    c.dx        = dx;
    c.dy        = dy;
    gsp_memcpy(dst, &c, sizeof(c));
    return GSP_OK;
}
