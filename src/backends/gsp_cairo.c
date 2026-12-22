#include "gsp/gsp_cairo.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline double fx_d(gsp_fx_t v) { return (double)v / 16.0; }

static void set_col(cairo_t *cr, gsp_color_t c)
{
    cairo_set_source_rgba(cr,
                          (double)GSP_COL_R(c) / 255.0,
                          (double)GSP_COL_G(c) / 255.0,
                          (double)GSP_COL_B(c) / 255.0,
                          (double)GSP_COL_A(c) / 255.0);
}

static void set_blend(cairo_t *cr, gsp_blend_t b)
{
    switch (b) {
    case GSP_BLEND_COPY: cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); break;
    case GSP_BLEND_ADD:  cairo_set_operator(cr, CAIRO_OPERATOR_ADD);    break;
    default:             cairo_set_operator(cr, CAIRO_OPERATOR_OVER);   break;
    }
}

static void rrect_path(cairo_t *cr, double x, double y, double w, double h, double r)
{
    if (r <= 0.01) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    double mr = (w < h ? w : h) * 0.5;
    if (r > mr) r = mr;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -0.5 * M_PI, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r,  0.0,        0.5 * M_PI);
    cairo_arc(cr, x + r,     y + h - r, r,  0.5 * M_PI, M_PI);
    cairo_arc(cr, x + r,     y + r,     r,  M_PI,       1.5 * M_PI);
    cairo_close_path(cr);
}

static gsp_err_t cairo_exec_dl(gsp_cairo_backend_t *cb, const gsp_wm_t *wm,
                               const uint8_t *dl, uint32_t dl_len, uint32_t depth)
{
    if (dl_len == 0u) return GSP_OK;
    if (!dl || (dl_len & 3u) != 0u) return GSP_ERR_CORRUPT;
    if (depth > GSP_MAX_CALL_DEPTH) return GSP_ERR_DEPTH;

    cairo_t *cr = cb->cr;
    double tx = 0.0, ty = 0.0;
    bool has_clip = false;

    uint32_t off = 0u;
    while (off < dl_len) {
        if (dl_len - off < sizeof(gsp_cmd_hdr_t)) return GSP_ERR_CORRUPT;
        gsp_cmd_hdr_t hdr;
        memcpy(&hdr, dl + off, sizeof(hdr));
        if (hdr.size < sizeof(gsp_cmd_hdr_t) || (hdr.size & 3u) != 0u ||
            (uint32_t)hdr.size > (dl_len - off)) {
            return GSP_ERR_CORRUPT;
        }
        const uint8_t *cmd = dl + off;

        switch (hdr.op) {
        case GSP_OP_STATE: {
            if (hdr.size < sizeof(gsp_cmd_state_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_state_t c;
            memcpy(&c, cmd, sizeof(c));
            if (has_clip) {
                cairo_restore(cr);
                has_clip = false;
            }
            set_blend(cr, (gsp_blend_t)(hdr.flags & GSP_STATE_BLEND_MASK));
            tx = fx_d(c.tx);
            ty = fx_d(c.ty);
            if (hdr.flags & GSP_STATE_CLIP_EN) {
                cairo_save(cr);
                cairo_rectangle(cr, (double)c.clip_x, (double)c.clip_y,
                                (double)c.clip_w, (double)c.clip_h);
                cairo_clip(cr);
                has_clip = true;
            }
            break;
        }

        case GSP_OP_RRECT: {
            if (hdr.size < sizeof(gsp_cmd_rrect_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_rrect_t c;
            memcpy(&c, cmd, sizeof(c));
            double x = fx_d(c.x) + tx, y = fx_d(c.y) + ty;
            double w = fx_d(c.w),      h = fx_d(c.h);
            double r = fx_d(c.radius);
            double bw = (hdr.flags & GSP_RRECT_BORDER) ? fx_d(c.border_w) : 0.0;

            bool gv = (hdr.flags & GSP_RRECT_GRAD_V) != 0u;
            bool gh = (hdr.flags & GSP_RRECT_GRAD_H) != 0u;
            gsp_color_t col2 = c.fill_col;
            if ((gv || gh) && hdr.size >= sizeof(c) + 4u) {
                memcpy(&col2, cmd + sizeof(c), 4u);
            }

            if (GSP_COL_A(c.fill_col) > 0u || ((gv || gh) && GSP_COL_A(col2) > 0u)) {
                double inset = bw * 0.5;
                double ir = r - inset;
                if (ir < 0.0) ir = 0.0;
                rrect_path(cr, x + inset, y + inset, w - bw, h - bw, ir);
                if (gv || gh) {
                    cairo_pattern_t *pat = gv
                        ? cairo_pattern_create_linear(x, y, x, y + h)
                        : cairo_pattern_create_linear(x, y, x + w, y);
                    cairo_pattern_add_color_stop_rgba(pat, 0.0,
                        GSP_COL_R(c.fill_col) / 255.0, GSP_COL_G(c.fill_col) / 255.0,
                        GSP_COL_B(c.fill_col) / 255.0, GSP_COL_A(c.fill_col) / 255.0);
                    cairo_pattern_add_color_stop_rgba(pat, 1.0,
                        GSP_COL_R(col2) / 255.0, GSP_COL_G(col2) / 255.0,
                        GSP_COL_B(col2) / 255.0, GSP_COL_A(col2) / 255.0);
                    cairo_set_source(cr, pat);
                    cairo_fill(cr);
                    cairo_pattern_destroy(pat);
                } else {
                    set_col(cr, c.fill_col);
                    cairo_fill(cr);
                }
            }
            if (bw > 0.0 && GSP_COL_A(c.border_col) > 0u) {
                double inset = bw * 0.5;
                double br = r - inset;
                if (br < 0.0) br = 0.0;
                rrect_path(cr, x + inset, y + inset, w - bw, h - bw, br);
                set_col(cr, c.border_col);
                cairo_set_line_width(cr, bw);
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_ARC: {
            if (hdr.size < sizeof(gsp_cmd_arc_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_arc_t c;
            memcpy(&c, cmd, sizeof(c));
            if (c.r_outer <= 0 || c.sweep_ddeg == 0) break;
            double cx = fx_d(c.cx) + tx, cy = fx_d(c.cy) + ty;
            double ro = fx_d(c.r_outer), ri = fx_d(c.r_inner);
            double a0 = (double)c.start_ddeg * (M_PI / 1800.0);
            double a1 = (double)(c.start_ddeg + c.sweep_ddeg) * (M_PI / 1800.0);
            bool full = abs((int)c.sweep_ddeg) >= 3600;

            set_col(cr, c.col);
            if (ri <= 0.01) {
                cairo_new_sub_path(cr);
                if (!full) cairo_move_to(cr, cx, cy);
                if (full) cairo_arc(cr, cx, cy, ro, 0.0, 2.0 * M_PI);
                else if (c.sweep_ddeg > 0) cairo_arc(cr, cx, cy, ro, a0, a1);
                else cairo_arc_negative(cr, cx, cy, ro, a0, a1);
                cairo_close_path(cr);
                cairo_fill(cr);
            } else {
                double rmid = 0.5 * (ro + ri);
                cairo_new_sub_path(cr);
                if (full) cairo_arc(cr, cx, cy, rmid, 0.0, 2.0 * M_PI);
                else if (c.sweep_ddeg > 0) cairo_arc(cr, cx, cy, rmid, a0, a1);
                else cairo_arc_negative(cr, cx, cy, rmid, a0, a1);
                cairo_set_line_width(cr, ro - ri);
                cairo_set_line_cap(cr, (hdr.flags & GSP_ARC_ROUND_CAP)
                                       ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_POLY: {
            if (hdr.size < sizeof(gsp_cmd_poly_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_poly_t c;
            memcpy(&c, cmd, sizeof(c));
            uint32_t poff = sizeof(c);
            gsp_poly_halo_t halo;
            bool has_halo = (hdr.flags & GSP_POLY_HALO) != 0u;
            if (has_halo) {
                if (hdr.size < poff + sizeof(halo)) return GSP_ERR_CORRUPT;
                memcpy(&halo, cmd + poff, sizeof(halo));
                poff += sizeof(halo);
            }
            if (c.count < 2u || hdr.size < poff + (uint32_t)c.count * sizeof(gsp_pt_t)) break;
            const gsp_pt_t *pts = (const gsp_pt_t *)(cmd + poff);

            bool closed = (hdr.flags & GSP_POLY_CLOSED) != 0u;
            bool rcap   = (hdr.flags & GSP_POLY_ROUND_CAP) != 0u;
            double lw   = fx_d(c.width);

            for (int pass = has_halo ? 0 : 1; pass < 2; pass++) {
                cairo_new_path(cr);
                cairo_move_to(cr, fx_d(pts[0].x) + tx, fx_d(pts[0].y) + ty);
                for (uint16_t i = 1; i < c.count; i++) {
                    cairo_line_to(cr, fx_d(pts[i].x) + tx, fx_d(pts[i].y) + ty);
                }
                if (closed) cairo_close_path(cr);

                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                if (pass == 0) {
                    set_col(cr, halo.halo_col);
                    cairo_set_line_width(cr, lw + 2.0 * fx_d(halo.halo_w));
                    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                } else {
                    set_col(cr, c.col);
                    cairo_set_line_width(cr, lw);
                    cairo_set_line_cap(cr, rcap ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
                }
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_TRIS: {
            if (hdr.size < sizeof(gsp_cmd_tris_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_tris_t c;
            memcpy(&c, cmd, sizeof(c));
            bool pv = (hdr.flags & GSP_TRIS_VERTEX_COL) != 0u;
            uint8_t mode = hdr.flags & GSP_TRIS_MODE_MASK;
            uint32_t elem = pv ? sizeof(gsp_vtx_t) : sizeof(gsp_pt_t);
            if (c.count < 3u || hdr.size < sizeof(c) + (uint32_t)c.count * elem) break;

            const gsp_pt_t  *pts = (const gsp_pt_t *)(cmd + sizeof(c));
            const gsp_vtx_t *vtx = (const gsp_vtx_t *)(cmd + sizeof(c));
            uint32_t step = (mode == GSP_TRIS_LIST) ? 3u : 1u;
            uint32_t si   = (mode == GSP_TRIS_LIST) ? 0u : 2u;

            for (uint32_t i = si; i < c.count; i += step) {
                uint32_t i0, i1, i2;
                if (mode == GSP_TRIS_LIST) {
                    if (i + 2u >= c.count) break;
                    i0 = i; i1 = i + 1u; i2 = i + 2u;
                } else if (mode == GSP_TRIS_STRIP) {
                    i0 = i - 2u; i1 = i - 1u; i2 = i;
                } else {
                    i0 = 0u; i1 = i - 1u; i2 = i;
                }

                if (pv) {
                    cairo_pattern_t *mesh = cairo_pattern_create_mesh();
                    cairo_mesh_pattern_begin_patch(mesh);
                    cairo_mesh_pattern_move_to(mesh, fx_d(vtx[i0].x) + tx, fx_d(vtx[i0].y) + ty);
                    cairo_mesh_pattern_line_to(mesh, fx_d(vtx[i1].x) + tx, fx_d(vtx[i1].y) + ty);
                    cairo_mesh_pattern_line_to(mesh, fx_d(vtx[i2].x) + tx, fx_d(vtx[i2].y) + ty);
                    gsp_color_t cols[3] = { vtx[i0].col, vtx[i1].col, vtx[i2].col };
                    for (int k = 0; k < 3; k++) {
                        cairo_mesh_pattern_set_corner_color_rgba(mesh, (unsigned)k,
                            GSP_COL_R(cols[k]) / 255.0, GSP_COL_G(cols[k]) / 255.0,
                            GSP_COL_B(cols[k]) / 255.0, GSP_COL_A(cols[k]) / 255.0);
                    }
                    cairo_mesh_pattern_end_patch(mesh);
                    cairo_set_source(cr, mesh);
                    cairo_new_path(cr);
                    cairo_move_to(cr, fx_d(vtx[i0].x) + tx, fx_d(vtx[i0].y) + ty);
                    cairo_line_to(cr, fx_d(vtx[i1].x) + tx, fx_d(vtx[i1].y) + ty);
                    cairo_line_to(cr, fx_d(vtx[i2].x) + tx, fx_d(vtx[i2].y) + ty);
                    cairo_close_path(cr);
                    cairo_fill(cr);
                    cairo_pattern_destroy(mesh);
                } else {
                    set_col(cr, c.flat_col);
                    cairo_new_path(cr);
                    cairo_move_to(cr, fx_d(pts[i0].x) + tx, fx_d(pts[i0].y) + ty);
                    cairo_line_to(cr, fx_d(pts[i1].x) + tx, fx_d(pts[i1].y) + ty);
                    cairo_line_to(cr, fx_d(pts[i2].x) + tx, fx_d(pts[i2].y) + ty);
                    cairo_close_path(cr);
                    cairo_fill(cr);
                }
            }
            break;
        }

        case GSP_OP_TEXT: {
            if (hdr.size < sizeof(gsp_cmd_text_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_text_t c;
            memcpy(&c, cmd, sizeof(c));
            uint32_t toff = sizeof(c);
            bool has_out = (hdr.flags & GSP_TEXT_OUTLINE) != 0u;
            gsp_color_t out_col = 0u;
            if (has_out) {
                if (hdr.size < toff + 4u) return GSP_ERR_CORRUPT;
                memcpy(&out_col, cmd + toff, 4u);
                toff += 4u;
            }
            if (c.text_len == 0u || hdr.size < toff + gsp_align4(c.text_len)) break;

            char tmp[256];
            uint32_t n = c.text_len < (sizeof(tmp) - 1u) ? c.text_len : (sizeof(tmp) - 1u);
            memcpy(tmp, cmd + toff, n);
            tmp[n] = '\0';

            const gsp_font_t *f = gsp_wm_font_find(wm, c.font_id);
            double glyph_h = f ? (double)(f->glyph_h * f->scale) : 7.0;
            /* Scale vector font size so visual cap-height matches logical glyph_h cleanly. */
            double pt_sz = glyph_h * 1.28;
            cairo_font_weight_t wt = (f && (f->bold || f->scale >= 2u))
                                     ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL;
            cairo_select_font_face(cr, cb->font_family, CAIRO_FONT_SLANT_NORMAL, wt);
            cairo_set_font_size(cr, pt_sz);

            cairo_text_extents_t ext;
            cairo_text_extents(cr, tmp, &ext);

            uint8_t ah = (hdr.flags & GSP_TEXT_ALIGN_H_MASK) >> GSP_TEXT_ALIGN_H_SHIFT;
            uint8_t av = (hdr.flags & GSP_TEXT_ALIGN_V_MASK) >> GSP_TEXT_ALIGN_V_SHIFT;

            double x = fx_d(c.x) + tx;
            double y = fx_d(c.y) + ty;
            if (ah == GSP_ALIGN_CENTER) x -= (ext.width * 0.5 + ext.x_bearing);
            else if (ah == GSP_ALIGN_RIGHT) x -= (ext.width + ext.x_bearing);
            else x -= ext.x_bearing;

            if (av == GSP_VALIGN_MIDDLE) y += (ext.height * 0.5);
            else if (av == GSP_VALIGN_TOP) y += ext.height;

            cairo_new_path(cr);
            cairo_move_to(cr, x, y);
            cairo_text_path(cr, tmp);
            if (has_out && GSP_COL_A(out_col) > 0u) {
                set_col(cr, out_col);
                cairo_set_line_width(cr, 1.8);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                cairo_stroke_preserve(cr);
            }
            set_col(cr, c.col);
            cairo_fill(cr);
            break;
        }

        case GSP_OP_BLIT: {
            if (hdr.size < sizeof(gsp_cmd_blit_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_blit_t c;
            memcpy(&c, cmd, sizeof(c));
            const gsp_tex_entry_t *tex = gsp_wm_tex_find(wm, c.tex_id);
            if (!tex || !tex->pixels || c.dst_w <= 0 || c.dst_h <= 0) break;

            int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, tex->w);
            uint8_t *premul = (uint8_t *)malloc((size_t)stride * tex->h);
            if (!premul) break;

            bool tint = (hdr.flags & GSP_BLIT_TINT) != 0u;
            uint32_t ta = GSP_COL_A(c.tint_col), tr = GSP_COL_R(c.tint_col),
                     tg = GSP_COL_G(c.tint_col), tb = GSP_COL_B(c.tint_col);

            for (uint16_t py = 0; py < tex->h; py++) {
                uint32_t *drow = (uint32_t *)(premul + (size_t)py * (size_t)stride);
                for (uint16_t px = 0; px < tex->w; px++) {
                    uint32_t a, r, g, b;
                    if (tex->fmt == GSP_TEX_A8) {
                        uint8_t ma = ((const uint8_t *)tex->pixels)[(uint32_t)py * tex->w + px];
                        a = (ma * ta + 127u) / 255u;
                        r = tr; g = tg; b = tb;
                    } else {
                        uint32_t p = ((const uint32_t *)tex->pixels)[(uint32_t)py * tex->w + px];
                        a = GSP_COL_A(p); r = GSP_COL_R(p); g = GSP_COL_G(p); b = GSP_COL_B(p);
                        if (tint) {
                            a = (a * ta + 127u) / 255u;
                            r = (r * tr + 127u) / 255u;
                            g = (g * tg + 127u) / 255u;
                            b = (b * tb + 127u) / 255u;
                        }
                    }
                    /* Cairo CAIRO_FORMAT_ARGB32 expects premultiplied ARGB */
                    r = (r * a + 127u) / 255u;
                    g = (g * a + 127u) / 255u;
                    b = (b * a + 127u) / 255u;
                    drow[px] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }

            cairo_surface_t *img = cairo_image_surface_create_for_data(
                premul, CAIRO_FORMAT_ARGB32, tex->w, tex->h, stride);
            cairo_save(cr);
            double dx = fx_d(c.dst_x) + tx, dy = fx_d(c.dst_y) + ty;
            double dw = fx_d(c.dst_w),      dh = fx_d(c.dst_h);
            cairo_translate(cr, dx, dy);
            cairo_scale(cr, dw / (double)tex->w, dh / (double)tex->h);
            cairo_set_source_surface(cr, img, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
            cairo_paint(cr);
            cairo_restore(cr);
            cairo_surface_destroy(img);
            free(premul);
            break;
        }

        case GSP_OP_CALL: {
            if (hdr.size < sizeof(gsp_cmd_call_t)) return GSP_ERR_CORRUPT;
            gsp_cmd_call_t c;
            memcpy(&c, cmd, sizeof(c));
            const gsp_cache_entry_t *ent = gsp_wm_cache_find(wm, c.dl_id);
            if (ent && ent->data && ent->len > 0u) {
                cairo_save(cr);
                cairo_translate(cr, tx + fx_d(c.dx), ty + fx_d(c.dy));
                gsp_err_t err = cairo_exec_dl(cb, wm, ent->data, ent->len, depth + 1u);
                cairo_restore(cr);
                if (err != GSP_OK) {
                    if (has_clip) cairo_restore(cr);
                    return err;
                }
            }
            break;
        }

        default:
            break;
        }
        off += hdr.size;
    }

    if (has_clip) cairo_restore(cr);
    return GSP_OK;
}

static gsp_err_t cb_begin_frame(gsp_backend_t *be, const gsp_wm_t *wm,
                                uint32_t frame_id, gsp_color_t clear_col)
{
    (void)frame_id;
    gsp_cairo_backend_t *cb = (gsp_cairo_backend_t *)be->user;
    cairo_t *cr = cb->cr;

    cairo_save(cr);
    cairo_identity_matrix(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    set_col(cr, clear_col);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    if (cb->draw_backdrop) {
        cb->draw_backdrop(cr, cb->phys_w, cb->phys_h, cb->backdrop_user);
    }
    cairo_restore(cr);

    cairo_identity_matrix(cr);
    if (wm->canvas_w > 0u && wm->canvas_h > 0u) {
        cairo_scale(cr, (double)cb->phys_w / (double)wm->canvas_w,
                        (double)cb->phys_h / (double)wm->canvas_h);
    }
    return GSP_OK;
}

static gsp_err_t cb_render_surface(gsp_backend_t *be, const gsp_wm_t *wm,
                                   const gsp_surface_t *surf)
{
    gsp_cairo_backend_t *cb = (gsp_cairo_backend_t *)be->user;
    if (!surf->dl_data || surf->dl_len == 0u) return GSP_OK;
    cairo_save(cb->cr);
    cairo_rectangle(cb->cr, (double)surf->bounds.x, (double)surf->bounds.y,
                    (double)surf->bounds.w, (double)surf->bounds.h);
    cairo_clip(cb->cr);
    cairo_set_operator(cb->cr, CAIRO_OPERATOR_OVER);
    gsp_err_t err = cairo_exec_dl(cb, wm, surf->dl_data, surf->dl_len, 0u);
    cairo_restore(cb->cr);
    return err;
}

static gsp_err_t cb_end_frame(gsp_backend_t *be, const gsp_wm_t *wm, uint32_t frame_id)
{
    (void)wm; (void)frame_id;
    gsp_cairo_backend_t *cb = (gsp_cairo_backend_t *)be->user;
    cairo_surface_flush(cb->surface);
    return GSP_OK;
}

gsp_err_t gsp_cairo_backend_init(gsp_cairo_backend_t *cb, cairo_surface_t *surface,
                                 int phys_w, int phys_h)
{
    if (!cb || !surface) return GSP_ERR_INVAL;
    memset(cb, 0, sizeof(*cb));
    cb->surface             = surface;
    cb->cr                  = cairo_create(surface);
    cb->phys_w              = phys_w;
    cb->phys_h              = phys_h;
    cb->font_family         = "DejaVu Sans Mono";
    cb->base.user           = cb;
    cb->base.begin_frame    = cb_begin_frame;
    cb->base.render_surface = cb_render_surface;
    cb->base.end_frame      = cb_end_frame;
    return GSP_OK;
}

void gsp_cairo_backend_fini(gsp_cairo_backend_t *cb)
{
    if (!cb) return;
    if (cb->cr) {
        cairo_destroy(cb->cr);
        cb->cr = NULL;
    }
}
