#ifndef GSP_ENC_H
#define GSP_ENC_H

#include "ir.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Zero-allocation, freestanding Display-List encoder (usable standalone in U-mode/KMOD). */
typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t len;
    uint32_t cmd_count;
    bool     overflow;
} gsp_enc_t;

void gsp_enc_init(gsp_enc_t *e, void *buf, uint32_t cap);
void gsp_enc_reset(gsp_enc_t *e);

static inline uint32_t gsp_enc_len(const gsp_enc_t *e)      { return e->len; }
static inline bool     gsp_enc_overflow(const gsp_enc_t *e) { return e->overflow; }

/* OP_STATE */
gsp_err_t gsp_enc_state(gsp_enc_t *e, const gsp_rect_t *clip,
                        gsp_fx_t tx, gsp_fx_t ty, gsp_blend_t blend, bool reset);
gsp_err_t gsp_enc_reset_state(gsp_enc_t *e);
gsp_err_t gsp_enc_clip(gsp_enc_t *e, int16_t x, int16_t y, int16_t w, int16_t h);

/* OP_RRECT */
gsp_err_t gsp_enc_rect(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                       gsp_color_t fill_col);
gsp_err_t gsp_enc_rrect(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                        gsp_fx_t radius, gsp_color_t fill_col,
                        gsp_fx_t border_w, gsp_color_t border_col);
gsp_err_t gsp_enc_rrect_grad(gsp_enc_t *e, gsp_fx_t x, gsp_fx_t y, gsp_fx_t w, gsp_fx_t h,
                             gsp_fx_t radius, gsp_color_t fill_col1, gsp_color_t fill_col2,
                             bool vertical, gsp_fx_t border_w, gsp_color_t border_col);

/* OP_ARC */
gsp_err_t gsp_enc_circle(gsp_enc_t *e, gsp_fx_t cx, gsp_fx_t cy, gsp_fx_t r, gsp_color_t col);
gsp_err_t gsp_enc_arc(gsp_enc_t *e, gsp_fx_t cx, gsp_fx_t cy,
                      gsp_fx_t r_outer, gsp_fx_t r_inner,
                      int16_t start_ddeg, int16_t sweep_ddeg,
                      gsp_color_t col, bool round_cap);

/* OP_POLY */
gsp_err_t gsp_enc_line(gsp_enc_t *e, gsp_fx_t x0, gsp_fx_t y0, gsp_fx_t x1, gsp_fx_t y1,
                       gsp_fx_t width, gsp_color_t col, bool round_cap);
gsp_err_t gsp_enc_line_halo(gsp_enc_t *e, gsp_fx_t x0, gsp_fx_t y0, gsp_fx_t x1, gsp_fx_t y1,
                            gsp_fx_t width, gsp_color_t col,
                            gsp_fx_t halo_w, gsp_color_t halo_col, bool round_cap);
gsp_err_t gsp_enc_poly(gsp_enc_t *e, const gsp_pt_t *pts, uint16_t count,
                       gsp_fx_t width, gsp_color_t col, bool closed, bool round_cap);
gsp_err_t gsp_enc_poly_halo(gsp_enc_t *e, const gsp_pt_t *pts, uint16_t count,
                            gsp_fx_t width, gsp_color_t col,
                            gsp_fx_t halo_w, gsp_color_t halo_col,
                            bool closed, bool round_cap);

/* OP_TRIS */
gsp_err_t gsp_enc_tris_flat(gsp_enc_t *e, uint8_t mode, const gsp_pt_t *pts,
                            uint16_t count, gsp_color_t col);
gsp_err_t gsp_enc_tris_vtx(gsp_enc_t *e, uint8_t mode, const gsp_vtx_t *vtx,
                           uint16_t count);

/* OP_TEXT (logical size_q4 + semantic font_id + UTF-8) */
gsp_err_t gsp_enc_text(gsp_enc_t *e, uint16_t font_id, gsp_fx_t size_q4,
                       gsp_fx_t x, gsp_fx_t y, const char *utf8, uint16_t len,
                       gsp_color_t col, gsp_align_h_t ah, gsp_align_v_t av);
gsp_err_t gsp_enc_text_outline(gsp_enc_t *e, uint16_t font_id, gsp_fx_t size_q4,
                               gsp_fx_t x, gsp_fx_t y, const char *utf8, uint16_t len,
                               gsp_color_t col, gsp_color_t outline_col,
                               gsp_align_h_t ah, gsp_align_v_t av);
gsp_err_t gsp_enc_text_cstr(gsp_enc_t *e, uint16_t font_id, gsp_fx_t size_q4,
                            gsp_fx_t x, gsp_fx_t y, const char *cstr,
                            gsp_color_t col, gsp_align_h_t ah, gsp_align_v_t av);
gsp_err_t gsp_enc_text_cstr_outline(gsp_enc_t *e, uint16_t font_id, gsp_fx_t size_q4,
                                    gsp_fx_t x, gsp_fx_t y, const char *cstr,
                                    gsp_color_t col, gsp_color_t outline_col,
                                    gsp_align_h_t ah, gsp_align_v_t av);

/* OP_BLIT */
gsp_err_t gsp_enc_blit(gsp_enc_t *e, uint16_t tex_id,
                       gsp_fx_t dst_x, gsp_fx_t dst_y, gsp_fx_t dst_w, gsp_fx_t dst_h,
                       gsp_color_t tint_col, const gsp_src_rect_t *src_rect);

/* OP_CALL */
gsp_err_t gsp_enc_call(gsp_enc_t *e, uint16_t dl_id, gsp_fx_t dx, gsp_fx_t dy);

#ifdef __cplusplus
}
#endif

#endif /* GSP_ENC_H */
