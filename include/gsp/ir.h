#ifndef GSP_IR_H
#define GSP_IR_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * GraphicSpot v0.2 Binary Display-List Bytecode (Little-Endian, 4-Byte Aligned)
 * ============================================================================ */

#define GSP_ABI_VERSION      2u
#define GSP_MAX_CALL_DEPTH   2u

typedef enum {
    GSP_OP_NOP   = 0x00,
    GSP_OP_STATE = 0x01,
    GSP_OP_RRECT = 0x02,
    GSP_OP_ARC   = 0x03,
    GSP_OP_POLY  = 0x04,
    GSP_OP_TRIS  = 0x05,
    GSP_OP_TEXT  = 0x06,
    GSP_OP_BLIT  = 0x07,
    GSP_OP_CALL  = 0x08
} gsp_op_t;

typedef struct {
    uint8_t  op;
    uint8_t  flags;
    uint16_t size; /* total command bytes, always a multiple of 4 */
} gsp_cmd_hdr_t;

/* OP_STATE (0x01): relative to active OP_CALL scope (base_tx, base_ty, base_clip). */
#define GSP_STATE_BLEND_MASK  0x03u
#define GSP_STATE_CLIP_EN     (1u << 2)
#define GSP_STATE_RESET       (1u << 3)

typedef struct {
    gsp_cmd_hdr_t hdr;
    int16_t       clip_x;
    int16_t       clip_y;
    int16_t       clip_w;
    int16_t       clip_h;
    gsp_fx_t      tx;
    gsp_fx_t      ty;
} gsp_cmd_state_t;

/* OP_RRECT (0x02) */
#define GSP_RRECT_BORDER      (1u << 0)
#define GSP_RRECT_GRAD_V      (1u << 1)
#define GSP_RRECT_GRAD_H      (1u << 2)

typedef struct {
    gsp_cmd_hdr_t hdr;
    gsp_fx_t      x;
    gsp_fx_t      y;
    gsp_fx_t      w;
    gsp_fx_t      h;
    gsp_fx_t      radius;
    gsp_fx_t      border_w;
    gsp_color_t   fill_col;
    gsp_color_t   border_col;
    /* Optional trailing uint32_t fill_col2 if GRAD_V or GRAD_H is set. */
} gsp_cmd_rrect_t;

/* OP_ARC (0x03) */
#define GSP_ARC_ROUND_CAP     (1u << 0)

typedef struct {
    gsp_cmd_hdr_t hdr;
    gsp_fx_t      cx;
    gsp_fx_t      cy;
    gsp_fx_t      r_outer;
    gsp_fx_t      r_inner;
    int16_t       start_ddeg; /* 0.1 deg; 0 = +X (3 o'clock), CW positive */
    int16_t       sweep_ddeg; /* 0.1 deg; |sweep| >= 3600 = full circle/ring */
    gsp_color_t   col;
} gsp_cmd_arc_t;

/* OP_POLY (0x04) */
#define GSP_POLY_CLOSED       (1u << 0)
#define GSP_POLY_ROUND_CAP    (1u << 1)
#define GSP_POLY_HALO         (1u << 2)

typedef struct {
    gsp_cmd_hdr_t hdr;
    uint16_t      count;
    gsp_fx_t      width;
    gsp_color_t   col;
    /* Optional gsp_poly_halo_t if GSP_POLY_HALO, then count * gsp_pt_t. */
} gsp_cmd_poly_t;

typedef struct {
    gsp_color_t halo_col;
    gsp_fx_t    halo_w;
    uint16_t    rsv;
} gsp_poly_halo_t;

/* OP_TRIS (0x05) */
#define GSP_TRIS_MODE_MASK    0x03u
#define GSP_TRIS_LIST         0x00u
#define GSP_TRIS_STRIP        0x01u
#define GSP_TRIS_FAN          0x02u
#define GSP_TRIS_VERTEX_COL   (1u << 2)

typedef struct {
    gsp_cmd_hdr_t hdr;
    uint16_t      count;
    uint16_t      rsv;
    gsp_color_t   flat_col;
    /* Followed by count * gsp_pt_t (flat) or count * gsp_vtx_t (vertex_col). */
} gsp_cmd_tris_t;

/* OP_TEXT (0x06): resolution-independent logical size_q4 + semantic font_id + UTF-8. */
#define GSP_TEXT_ALIGN_H_SHIFT 0u
#define GSP_TEXT_ALIGN_H_MASK  0x03u
#define GSP_TEXT_ALIGN_V_SHIFT 2u
#define GSP_TEXT_ALIGN_V_MASK  0x0Cu
#define GSP_TEXT_OUTLINE       (1u << 4)

typedef struct {
    gsp_cmd_hdr_t hdr;
    gsp_fx_t      x;
    gsp_fx_t      y;
    gsp_fx_t      size_q4;   /* logical cap/line height in Q12.4 */
    uint16_t      font_id;   /* 0..3 semantic (gsp_font_id_t), 4..N custom */
    uint16_t      text_len;  /* UTF-8 byte count */
    uint16_t      rsv;
    gsp_color_t   col;
    /* Optional uint32_t outline_col if GSP_TEXT_OUTLINE, then align4(text_len) UTF-8 bytes. */
} gsp_cmd_text_t;

/* OP_BLIT (0x07) */
#define GSP_BLIT_SRC_RECT     (1u << 0)
#define GSP_BLIT_TINT         (1u << 1)

typedef struct {
    gsp_cmd_hdr_t hdr;
    uint16_t      tex_id;
    uint16_t      rsv;
    gsp_fx_t      dst_x;
    gsp_fx_t      dst_y;
    gsp_fx_t      dst_w;
    gsp_fx_t      dst_h;
    gsp_color_t   tint_col;
    /* Optional gsp_src_rect_t if GSP_BLIT_SRC_RECT. */
} gsp_cmd_blit_t;

typedef struct {
    uint16_t sx;
    uint16_t sy;
    uint16_t sw;
    uint16_t sh;
} gsp_src_rect_t;

/* OP_CALL (0x08) */
typedef struct {
    gsp_cmd_hdr_t hdr;
    uint16_t      dl_id;
    uint16_t      rsv;
    gsp_fx_t      dx;
    gsp_fx_t      dy;
} gsp_cmd_call_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gsp_cmd_hdr_t)   == 4,  "gsp_cmd_hdr_t ABI size");
_Static_assert(sizeof(gsp_cmd_state_t) == 16, "gsp_cmd_state_t ABI size");
_Static_assert(sizeof(gsp_cmd_rrect_t) == 24, "gsp_cmd_rrect_t ABI size");
_Static_assert(sizeof(gsp_cmd_arc_t)   == 20, "gsp_cmd_arc_t ABI size");
_Static_assert(sizeof(gsp_cmd_poly_t)  == 12, "gsp_cmd_poly_t ABI size");
_Static_assert(sizeof(gsp_poly_halo_t) == 8,  "gsp_poly_halo_t ABI size");
_Static_assert(sizeof(gsp_cmd_tris_t)  == 12, "gsp_cmd_tris_t ABI size");
_Static_assert(sizeof(gsp_cmd_text_t)  == 20, "gsp_cmd_text_t ABI size");
_Static_assert(sizeof(gsp_cmd_blit_t)  == 20, "gsp_cmd_blit_t ABI size");
_Static_assert(sizeof(gsp_src_rect_t)  == 8,  "gsp_src_rect_t ABI size");
_Static_assert(sizeof(gsp_cmd_call_t)  == 12, "gsp_cmd_call_t ABI size");
#endif

/* ============================================================================
 * Canonical Display-List Command Iterator (Single Source of Truth for Decoding)
 * ============================================================================ */

typedef struct {
    gsp_cmd_hdr_t hdr;
    union {
        gsp_cmd_state_t state;
        struct {
            gsp_cmd_rrect_t base;
            gsp_color_t     fill_col2;
        } rrect;
        gsp_cmd_arc_t arc;
        struct {
            gsp_cmd_poly_t  base;
            bool            has_halo;
            gsp_poly_halo_t halo;
            const gsp_pt_t *pts;
        } poly;
        struct {
            gsp_cmd_tris_t base;
            const void    *vdata; /* const gsp_pt_t* or const gsp_vtx_t* */
        } tris;
        struct {
            gsp_cmd_text_t base;
            bool           has_outline;
            gsp_color_t    outline_col;
            const char    *utf8;
        } text;
        struct {
            gsp_cmd_blit_t base;
            bool           has_src;
            gsp_src_rect_t src;
        } blit;
        gsp_cmd_call_t call;
    } u;
} gsp_cmd_view_t;

typedef struct {
    const uint8_t *dl;
    uint32_t       len;
    uint32_t       off;
} gsp_dl_iter_t;

void      gsp_dl_iter_init(gsp_dl_iter_t *it, const void *dl, uint32_t len);
/* Returns: 1 = decoded next command into *out, 0 = EOF, < 0 = GSP_ERR_CORRUPT. */
int32_t   gsp_dl_iter_next(gsp_dl_iter_t *it, gsp_cmd_view_t *out);
gsp_err_t gsp_dl_validate(const void *dl, uint32_t len);

/* Default deterministic logical text bounds estimate (zero font-bitmap dependency). */
void gsp_text_measure_default(const char *utf8, uint32_t len, gsp_fx_t size_q4,
                              gsp_fx_t *out_w_q4, gsp_fx_t *out_h_q4);

#ifdef __cplusplus
}
#endif

#endif /* GSP_IR_H */
