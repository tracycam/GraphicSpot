#include "drv_cairo.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline double fx_d(gsp_fx_t v) { return (double)v / 16.0; }

static void set_col(cairo_t *cr, gsp_color_t c)
{
    cairo_set_source_rgba(cr, GSP_COL_R(c) / 255.0, GSP_COL_G(c) / 255.0,
                          GSP_COL_B(c) / 255.0, GSP_COL_A(c) / 255.0);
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
    if (r <= 0.01) { cairo_rectangle(cr, x, y, w, h); return; }
    double mr = (w < h ? w : h) * 0.5;
    if (r > mr) r = mr;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -0.5 * M_PI, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r,  0.0,        0.5 * M_PI);
    cairo_arc(cr, x + r,     y + h - r, r,  0.5 * M_PI, M_PI);
    cairo_arc(cr, x + r,     y + r,     r,  M_PI,       1.5 * M_PI);
    cairo_close_path(cr);
}

/* Consumes GraphicSpot's canonical gsp_dl_iter_t with strict hierarchical OP_CALL scope. */
static gsp_err_t cairo_exec_dl(ex_cairo_drv_t *cb, const gsp_scene_t *sc,
                               const uint8_t *dl, uint32_t dl_len, uint32_t depth)
{
    if (dl_len == 0u) return GSP_OK;
    if (depth > GSP_MAX_CALL_DEPTH) return GSP_ERR_DEPTH;

    cairo_t *cr = cb->cr;
    double tx = 0.0, ty = 0.0;
    bool has_clip = false;

    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl, dl_len);

    int32_t rc;
    while ((rc = gsp_dl_iter_next(&it, &cmd)) > 0) {
        switch (cmd.hdr.op) {
        case GSP_OP_STATE: {
            const gsp_cmd_state_t *c = &cmd.u.state;
            if (has_clip) { cairo_restore(cr); has_clip = false; }
            set_blend(cr, (gsp_blend_t)(cmd.hdr.flags & GSP_STATE_BLEND_MASK));
            tx = fx_d(c->tx);
            ty = fx_d(c->ty);
            if (cmd.hdr.flags & GSP_STATE_CLIP_EN) {
                cairo_save(cr);
                cairo_rectangle(cr, (double)c->clip_x, (double)c->clip_y,
                                (double)c->clip_w, (double)c->clip_h);
                cairo_clip(cr);
                has_clip = true;
            }
            break;
        }

        case GSP_OP_RRECT: {
            const gsp_cmd_rrect_t *c = &cmd.u.rrect.base;
            gsp_color_t col2 = cmd.u.rrect.fill_col2;
            double x = fx_d(c->x) + tx, y = fx_d(c->y) + ty;
            double w = fx_d(c->w),      h = fx_d(c->h);
            double r = fx_d(c->radius);
            double bw = (cmd.hdr.flags & GSP_RRECT_BORDER) ? fx_d(c->border_w) : 0.0;
            bool gv = (cmd.hdr.flags & GSP_RRECT_GRAD_V) != 0u;
            bool gh = (cmd.hdr.flags & GSP_RRECT_GRAD_H) != 0u;

            if (GSP_COL_A(c->fill_col) > 0u || ((gv || gh) && GSP_COL_A(col2) > 0u)) {
                double inset = bw * 0.5;
                double ir = r - inset; if (ir < 0.0) ir = 0.0;
                rrect_path(cr, x + inset, y + inset, w - bw, h - bw, ir);
                if (gv || gh) {
                    cairo_pattern_t *pat = gv ? cairo_pattern_create_linear(x, y, x, y + h)
                                              : cairo_pattern_create_linear(x, y, x + w, y);
                    cairo_pattern_add_color_stop_rgba(pat, 0.0,
                        GSP_COL_R(c->fill_col)/255.0, GSP_COL_G(c->fill_col)/255.0,
                        GSP_COL_B(c->fill_col)/255.0, GSP_COL_A(c->fill_col)/255.0);
                    cairo_pattern_add_color_stop_rgba(pat, 1.0,
                        GSP_COL_R(col2)/255.0, GSP_COL_G(col2)/255.0,
                        GSP_COL_B(col2)/255.0, GSP_COL_A(col2)/255.0);
                    cairo_set_source(cr, pat);
                    cairo_fill(cr);
                    cairo_pattern_destroy(pat);
                } else {
                    set_col(cr, c->fill_col);
                    cairo_fill(cr);
                }
            }
            if (bw > 0.0 && GSP_COL_A(c->border_col) > 0u) {
                double inset = bw * 0.5;
                double br = r - inset; if (br < 0.0) br = 0.0;
                rrect_path(cr, x + inset, y + inset, w - bw, h - bw, br);
                set_col(cr, c->border_col);
                cairo_set_line_width(cr, bw);
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_ARC: {
            const gsp_cmd_arc_t *c = &cmd.u.arc;
            if (c->r_outer <= 0 || c->sweep_ddeg == 0) break;
            double cx = fx_d(c->cx) + tx, cy = fx_d(c->cy) + ty;
            double ro = fx_d(c->r_outer), ri = fx_d(c->r_inner);
            double a0 = (double)c->start_ddeg * (M_PI / 1800.0);
            double a1 = (double)(c->start_ddeg + c->sweep_ddeg) * (M_PI / 1800.0);
            bool full = abs((int)c->sweep_ddeg) >= 3600;

            set_col(cr, c->col);
            if (ri <= 0.01) {
                cairo_new_sub_path(cr);
                if (!full) cairo_move_to(cr, cx, cy);
                if (full) cairo_arc(cr, cx, cy, ro, 0.0, 2.0 * M_PI);
                else if (c->sweep_ddeg > 0) cairo_arc(cr, cx, cy, ro, a0, a1);
                else cairo_arc_negative(cr, cx, cy, ro, a0, a1);
                cairo_close_path(cr);
                cairo_fill(cr);
            } else {
                double rmid = 0.5 * (ro + ri);
                cairo_new_sub_path(cr);
                if (full) cairo_arc(cr, cx, cy, rmid, 0.0, 2.0 * M_PI);
                else if (c->sweep_ddeg > 0) cairo_arc(cr, cx, cy, rmid, a0, a1);
                else cairo_arc_negative(cr, cx, cy, rmid, a0, a1);
                cairo_set_line_width(cr, ro - ri);
                cairo_set_line_cap(cr, (cmd.hdr.flags & GSP_ARC_ROUND_CAP)
                                       ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_POLY: {
            const gsp_cmd_poly_t *c = &cmd.u.poly.base;
            if (c->count < 2u) break;
            const gsp_pt_t *pts = cmd.u.poly.pts;
            bool closed = (cmd.hdr.flags & GSP_POLY_CLOSED) != 0u;
            bool rcap   = (cmd.hdr.flags & GSP_POLY_ROUND_CAP) != 0u;
            double lw   = fx_d(c->width);

            for (int pass = cmd.u.poly.has_halo ? 0 : 1; pass < 2; pass++) {
                cairo_new_path(cr);
                cairo_move_to(cr, fx_d(pts[0].x) + tx, fx_d(pts[0].y) + ty);
                for (uint16_t i = 1; i < c->count; i++) {
                    cairo_line_to(cr, fx_d(pts[i].x) + tx, fx_d(pts[i].y) + ty);
                }
                if (closed) cairo_close_path(cr);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                if (pass == 0) {
                    set_col(cr, cmd.u.poly.halo.halo_col);
                    cairo_set_line_width(cr, lw + 2.0 * fx_d(cmd.u.poly.halo.halo_w));
                    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                } else {
                    set_col(cr, c->col);
                    cairo_set_line_width(cr, lw);
                    cairo_set_line_cap(cr, rcap ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
                }
                cairo_stroke(cr);
            }
            break;
        }

        case GSP_OP_TRIS: {
            const gsp_cmd_tris_t *c = &cmd.u.tris.base;
            if (c->count < 3u) break;
            bool pv = (cmd.hdr.flags & GSP_TRIS_VERTEX_COL) != 0u;
            uint8_t mode = cmd.hdr.flags & GSP_TRIS_MODE_MASK;
            const gsp_pt_t  *pts = (const gsp_pt_t *)cmd.u.tris.vdata;
            const gsp_vtx_t *vtx = (const gsp_vtx_t *)cmd.u.tris.vdata;
            uint32_t step = (mode == GSP_TRIS_LIST) ? 3u : 1u;
            uint32_t si   = (mode == GSP_TRIS_LIST) ? 0u : 2u;

            for (uint32_t i = si; i < c->count; i += step) {
                uint32_t i0, i1, i2;
                if (mode == GSP_TRIS_LIST) { if (i + 2u >= c->count) break; i0 = i; i1 = i + 1u; i2 = i + 2u; }
                else if (mode == GSP_TRIS_STRIP) { i0 = i - 2u; i1 = i - 1u; i2 = i; }
                else { i0 = 0u; i1 = i - 1u; i2 = i; }

                if (pv) {
                    cairo_pattern_t *mesh = cairo_pattern_create_mesh();
                    cairo_mesh_pattern_begin_patch(mesh);
                    cairo_mesh_pattern_move_to(mesh, fx_d(vtx[i0].x) + tx, fx_d(vtx[i0].y) + ty);
                    cairo_mesh_pattern_line_to(mesh, fx_d(vtx[i1].x) + tx, fx_d(vtx[i1].y) + ty);
                    cairo_mesh_pattern_line_to(mesh, fx_d(vtx[i2].x) + tx, fx_d(vtx[i2].y) + ty);
                    gsp_color_t cols[3] = { vtx[i0].col, vtx[i1].col, vtx[i2].col };
                    for (int k = 0; k < 3; k++) {
                        cairo_mesh_pattern_set_corner_color_rgba(mesh, (unsigned)k,
                            GSP_COL_R(cols[k])/255.0, GSP_COL_G(cols[k])/255.0,
                            GSP_COL_B(cols[k])/255.0, GSP_COL_A(cols[k])/255.0);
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
                    set_col(cr, c->flat_col);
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
            const gsp_cmd_text_t *c = &cmd.u.text.base;
            if (c->text_len == 0u) break;
            char tmp[256];
            uint32_t n = c->text_len < (sizeof(tmp) - 1u) ? c->text_len : (sizeof(tmp) - 1u);
            memcpy(tmp, cmd.u.text.utf8, n);
            tmp[n] = '\0';

            /* Map semantic font_id + logical size_q4 cleanly to vector typography. */
            const char *fam = (c->font_id == GSP_FONT_UI) ? "DejaVu Sans" : cb->font_family;
            cairo_font_weight_t wt = (c->font_id == GSP_FONT_HUD_BOLD)
                                     ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL;
            cairo_select_font_face(cr, fam, CAIRO_FONT_SLANT_NORMAL, wt);
            cairo_set_font_size(cr, fx_d(c->size_q4) * 1.24);

            cairo_text_extents_t ext;
            cairo_text_extents(cr, tmp, &ext);
            uint8_t ah = (cmd.hdr.flags & GSP_TEXT_ALIGN_H_MASK) >> GSP_TEXT_ALIGN_H_SHIFT;
            uint8_t av = (cmd.hdr.flags & GSP_TEXT_ALIGN_V_MASK) >> GSP_TEXT_ALIGN_V_SHIFT;

            double x = fx_d(c->x) + tx, y = fx_d(c->y) + ty;
            if (ah == GSP_ALIGN_CENTER) x -= (ext.width * 0.5 + ext.x_bearing);
            else if (ah == GSP_ALIGN_RIGHT) x -= (ext.width + ext.x_bearing);
            else x -= ext.x_bearing;
            if (av == GSP_VALIGN_MIDDLE) y += (ext.height * 0.5);
            else if (av == GSP_VALIGN_TOP) y += ext.height;

            cairo_new_path(cr);
            cairo_move_to(cr, x, y);
            cairo_text_path(cr, tmp);
            if (cmd.u.text.has_outline && GSP_COL_A(cmd.u.text.outline_col) > 0u) {
                set_col(cr, cmd.u.text.outline_col);
                cairo_set_line_width(cr, 1.8);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                cairo_stroke_preserve(cr);
            }
            set_col(cr, c->col);
            cairo_fill(cr);
            break;
        }

        case GSP_OP_BLIT: {
            const gsp_cmd_blit_t *c = &cmd.u.blit.base;
            const gsp_tex_obj_t *tex = gsp_tex_find(sc, c->tex_id);
            if (!tex || !tex->pixels || c->dst_w <= 0 || c->dst_h <= 0) break;

            int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, tex->w);
            uint8_t *premul = (uint8_t *)malloc((size_t)stride * tex->h);
            if (!premul) break;
            bool tint = (cmd.hdr.flags & GSP_BLIT_TINT) != 0u;
            uint32_t ta = GSP_COL_A(c->tint_col), tr = GSP_COL_R(c->tint_col),
                     tg = GSP_COL_G(c->tint_col), tb = GSP_COL_B(c->tint_col);

            for (uint16_t py = 0; py < tex->h; py++) {
                uint32_t *drow = (uint32_t *)(premul + (size_t)py * (size_t)stride);
                for (uint16_t px = 0; px < tex->w; px++) {
                    uint32_t a, r, g, b;
                    if (tex->fmt == GSP_TEX_A8) {
                        uint8_t ma = ((const uint8_t *)tex->pixels)[(uint32_t)py * tex->w + px];
                        a = (ma * ta + 127u) / 255u; r = tr; g = tg; b = tb;
                    } else {
                        uint32_t p = ((const uint32_t *)tex->pixels)[(uint32_t)py * tex->w + px];
                        a = GSP_COL_A(p); r = GSP_COL_R(p); g = GSP_COL_G(p); b = GSP_COL_B(p);
                        if (tint) {
                            a = (a * ta + 127u) / 255u; r = (r * tr + 127u) / 255u;
                            g = (g * tg + 127u) / 255u; b = (b * tb + 127u) / 255u;
                        }
                    }
                    r = (r * a + 127u) / 255u; g = (g * a + 127u) / 255u; b = (b * a + 127u) / 255u;
                    drow[px] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }

            cairo_surface_t *img = cairo_image_surface_create_for_data(
                premul, CAIRO_FORMAT_ARGB32, tex->w, tex->h, stride);
            cairo_save(cr);
            cairo_translate(cr, fx_d(c->dst_x) + tx, fx_d(c->dst_y) + ty);
            cairo_scale(cr, fx_d(c->dst_w) / (double)tex->w, fx_d(c->dst_h) / (double)tex->h);
            cairo_set_source_surface(cr, img, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
            cairo_paint(cr);
            cairo_restore(cr);
            cairo_surface_destroy(img);
            free(premul);
            break;
        }

        case GSP_OP_CALL: {
            const gsp_dl_obj_t *ent = gsp_dl_find(sc, cmd.u.call.dl_id);
            if (ent && ent->data && ent->len > 0u) {
                cairo_save(cr);
                cairo_translate(cr, tx + fx_d(cmd.u.call.dx), ty + fx_d(cmd.u.call.dy));
                gsp_err_t err = cairo_exec_dl(cb, sc, ent->data, ent->len, depth + 1u);
                cairo_restore(cr);
                if (err != GSP_OK) { if (has_clip) cairo_restore(cr); return err; }
            }
            break;
        }

        default:
            break;
        }
    }

    if (has_clip) cairo_restore(cr);
    return (rc == 0) ? GSP_OK : (gsp_err_t)rc;
}

static gsp_err_t cb_begin(gsp_driver_t *d, const gsp_scene_t *sc, const gsp_snapshot_t *snap)
{
    (void)sc;
    ex_cairo_drv_t *cb = (ex_cairo_drv_t *)d->user;
    cairo_t *cr = cb->cr;
    cairo_save(cr);
    cairo_identity_matrix(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    set_col(cr, snap->clear_col);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    if (cb->draw_backdrop) cb->draw_backdrop(cr, cb->phys_w, cb->phys_h, cb->backdrop_user);
    cairo_restore(cr);

    cairo_identity_matrix(cr);
    if (snap->canvas_w > 0u && snap->canvas_h > 0u) {
        cairo_scale(cr, (double)cb->phys_w / (double)snap->canvas_w,
                        (double)cb->phys_h / (double)snap->canvas_h);
    }
    return GSP_OK;
}

static gsp_err_t cb_render(gsp_driver_t *d, const gsp_scene_t *sc,
                           const gsp_snapshot_t *snap, const gsp_layer_t *layer)
{
    (void)snap;
    ex_cairo_drv_t *cb = (ex_cairo_drv_t *)d->user;
    if (!layer || layer->dl_id == 0u) return GSP_OK;
    const gsp_dl_obj_t *dl = gsp_dl_find(sc, layer->dl_id);
    if (!dl || !dl->data || dl->len == 0u) return GSP_OK;
    cairo_save(cb->cr);
    cairo_rectangle(cb->cr, layer->bounds.x, layer->bounds.y, layer->bounds.w, layer->bounds.h);
    cairo_clip(cb->cr);
    cairo_set_operator(cb->cr, CAIRO_OPERATOR_OVER);
    gsp_err_t err = cairo_exec_dl(cb, sc, dl->data, dl->len, 0u);
    cairo_restore(cb->cr);
    return err;
}

static gsp_err_t cb_end(gsp_driver_t *d, const gsp_scene_t *sc, const gsp_snapshot_t *snap)
{
    (void)sc; (void)snap;
    ex_cairo_drv_t *cb = (ex_cairo_drv_t *)d->user;
    cairo_surface_flush(cb->surface);
    return GSP_OK;
}

gsp_err_t example_cairo_drv_init(ex_cairo_drv_t *cb, cairo_surface_t *surface, int phys_w, int phys_h)
{
    if (!cb || !surface) return GSP_ERR_INVAL;
    memset(cb, 0, sizeof(*cb));
    cb->surface           = surface;
    cb->cr                = cairo_create(surface);
    cb->phys_w            = phys_w;
    cb->phys_h            = phys_h;
    cb->font_family       = "DejaVu Sans Mono";
    cb->base.user         = cb;
    cb->base.begin_frame  = cb_begin;
    cb->base.render_layer = cb_render;
    cb->base.end_frame    = cb_end;
    return GSP_OK;
}

void example_cairo_drv_fini(ex_cairo_drv_t *cb)
{
    if (cb && cb->cr) { cairo_destroy(cb->cr); cb->cr = NULL; }
}
