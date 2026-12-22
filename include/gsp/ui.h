#ifndef GSP_UI_H
#define GSP_UI_H

/*
 * Tiny stateless immediate-mode widget helpers built strictly on GraphicSpot Core (<gsp/gsp.h>).
 * Zero heap, zero retained object tree, zero pixel/backend/font-bitmap awareness.
 */

#include "gsp.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline void gsp_ui_card(gsp_enc_t *e, int32_t x, int32_t y, int32_t w, int32_t h,
                               int32_t radius, gsp_color_t bg, int32_t border_w,
                               gsp_color_t border)
{
    gsp_enc_rrect(e, GSP_PX(x), GSP_PX(y), GSP_PX(w), GSP_PX(h),
                  GSP_PX(radius), bg, GSP_PX(border_w), border);
}

static inline void gsp_ui_bar(gsp_enc_t *e, int32_t x, int32_t y, int32_t w, int32_t h,
                              int32_t radius, int32_t val, int32_t min_v, int32_t max_v,
                              gsp_color_t track_col, gsp_color_t fill_col)
{
    gsp_enc_rrect(e, GSP_PX(x), GSP_PX(y), GSP_PX(w), GSP_PX(h),
                  GSP_PX(radius), track_col, 0, 0);
    if (max_v <= min_v) return;
    if (val < min_v) val = min_v;
    if (val > max_v) val = max_v;
    int32_t fw = (int32_t)(((int32_t)(val - min_v) * w) / (max_v - min_v));
    if (fw > 0) {
        if (fw < h) radius = fw / 2;
        gsp_enc_rrect(e, GSP_PX(x), GSP_PX(y), GSP_PX(fw), GSP_PX(h),
                      GSP_PX(radius), fill_col, 0, 0);
    }
}

static inline void gsp_ui_arc_gauge(gsp_enc_t *e, int32_t cx, int32_t cy,
                                    int32_t r_outer, int32_t thickness,
                                    int16_t start_ddeg, int16_t total_sweep_ddeg,
                                    int32_t val, int32_t min_v, int32_t max_v,
                                    gsp_color_t track_col, gsp_color_t ind_col)
{
    int32_t r_inner = r_outer - thickness;
    if (r_inner < 0) r_inner = 0;
    gsp_enc_arc(e, GSP_PX(cx), GSP_PX(cy), GSP_PX(r_outer), GSP_PX(r_inner),
                start_ddeg, total_sweep_ddeg, track_col, true);
    if (max_v <= min_v) return;
    if (val < min_v) val = min_v;
    if (val > max_v) val = max_v;
    int16_t sw = (int16_t)(((int32_t)(val - min_v) * total_sweep_ddeg) / (max_v - min_v));
    if (sw != 0) {
        gsp_enc_arc(e, GSP_PX(cx), GSP_PX(cy), GSP_PX(r_outer), GSP_PX(r_inner),
                    start_ddeg, sw, ind_col, true);
    }
}

static inline void gsp_ui_sparkline(gsp_enc_t *e, int32_t x, int32_t y, int32_t w, int32_t h,
                                    const int16_t *samples, uint16_t count,
                                    int32_t min_v, int32_t max_v,
                                    gsp_fx_t line_w, gsp_color_t col)
{
    if (count < 2u || max_v <= min_v) return;
    if (count > 64u) count = 64u;
    gsp_pt_t pts[64];
    int32_t span = max_v - min_v;
    for (uint16_t i = 0u; i < count; i++) {
        int32_t v = samples[i];
        if (v < min_v) v = min_v;
        if (v > max_v) v = max_v;
        int32_t px_q4 = GSP_PX(x) + ((int32_t)i * GSP_PX(w)) / (int32_t)(count - 1u);
        int32_t py_q4 = GSP_PX(y + h) - ((int32_t)(v - min_v) * GSP_PX(h)) / span;
        pts[i].x = (gsp_fx_t)px_q4;
        pts[i].y = (gsp_fx_t)py_q4;
    }
    gsp_enc_poly(e, pts, count, line_w, col, false, true);
}

#ifdef __cplusplus
}
#endif

#endif /* GSP_UI_H */
