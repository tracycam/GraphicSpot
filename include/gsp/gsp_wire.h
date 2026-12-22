#ifndef GSP_WIRE_H
#define GSP_WIRE_H

#include "gsp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * GraphicSpot v0.1 Binary Display-List Bytecode (Little-Endian, 4-Byte Aligned)
 * ============================================================================ */

#define GSP_ABI_VERSION      1u
#define GSP_WIRE_MAGIC       0x01505347u /* "GSP\x01" little-endian */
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

/* OP_STATE (0x01) flags */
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

/* OP_RRECT (0x02) flags */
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

/* OP_ARC (0x03) flags */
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

/* OP_POLY (0x04) flags */
#define GSP_POLY_CLOSED       (1u << 0)
#define GSP_POLY_ROUND_CAP    (1u << 1)
#define GSP_POLY_HALO         (1u << 2)

typedef struct {
    gsp_cmd_hdr_t hdr;
    uint16_t      count;
    gsp_fx_t      width;
    gsp_color_t   col;
    /* Optional gsp_poly_halo_t if GSP_POLY_HALO is set, then count * gsp_pt_t. */
} gsp_cmd_poly_t;

typedef struct {
    gsp_color_t halo_col;
    gsp_fx_t    halo_w;
    uint16_t    rsv;
} gsp_poly_halo_t;

/* OP_TRIS (0x05) flags */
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

/* OP_TEXT (0x06) flags */
#define GSP_TEXT_ALIGN_H_SHIFT 0u
#define GSP_TEXT_ALIGN_H_MASK  0x03u
#define GSP_TEXT_ALIGN_V_SHIFT 2u
#define GSP_TEXT_ALIGN_V_MASK  0x0Cu
#define GSP_TEXT_OUTLINE       (1u << 4)

typedef struct {
    gsp_cmd_hdr_t hdr;
    gsp_fx_t      x;
    gsp_fx_t      y;
    uint16_t      font_id;
    uint16_t      text_len;
    gsp_color_t   col;
    /* Optional uint32_t outline_col if GSP_TEXT_OUTLINE, then align4(text_len) UTF-8 bytes. */
} gsp_cmd_text_t;

/* OP_BLIT (0x07) flags */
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
    /* Optional gsp_src_rect_t if GSP_BLIT_SRC_RECT is set. */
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

/* ============================================================================
 * Remote GPU Wire Packet Framing
 * ============================================================================ */

typedef enum {
    GSP_MSG_SURFACE_CFG = 0x01,
    GSP_MSG_SURFACE_DL  = 0x02,
    GSP_MSG_CACHE_DL    = 0x03,
    GSP_MSG_TEX_DEF     = 0x04,
    GSP_MSG_FRAME_SYNC  = 0x05,
    GSP_MSG_RES_NACK    = 0x06
} gsp_msg_type_t;

#define GSP_PKT_FLAG_KEYFRAME (1u << 0)

typedef struct {
    uint32_t magic;
    uint8_t  msg_type;
    uint8_t  flags;
    uint16_t seq;
    uint16_t payload_len;
    uint16_t crc16;
    uint32_t frame_id;
} gsp_pkt_hdr_t;

typedef struct {
    uint16_t surface_id;
    int16_t  z_order;
    uint8_t  visible;
    uint8_t  rsv[3];
    int16_t  x;
    int16_t  y;
    int16_t  w;
    int16_t  h;
    uint16_t logical_w;
    uint16_t logical_h;
} gsp_msg_surface_cfg_t;

typedef struct {
    uint16_t surface_id;
    uint16_t gen;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_surface_dl_t;

typedef struct {
    uint16_t dl_id;
    uint16_t ver;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_cache_dl_t;

typedef struct {
    uint16_t tex_id;
    uint16_t ver;
    uint8_t  fmt;
    uint8_t  rsv;
    uint16_t w;
    uint16_t h;
    uint16_t pad;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_tex_def_t;

typedef struct {
    uint16_t    canvas_w;
    uint16_t    canvas_h;
    gsp_color_t clear_col;
    uint16_t    surface_count;
    uint16_t    rsv;
} gsp_msg_frame_sync_t;

typedef enum {
    GSP_RES_CACHE_DL    = 1,
    GSP_RES_TEX         = 2,
    GSP_RES_SURFACE_CFG = 3
} gsp_res_kind_t;

typedef struct {
    uint8_t  res_kind;
    uint8_t  rsv;
    uint16_t res_id;
} gsp_msg_res_nack_t;

/* Compile-time ABI layout verification */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gsp_cmd_hdr_t)         == 4,  "gsp_cmd_hdr_t ABI size");
_Static_assert(sizeof(gsp_cmd_state_t)       == 16, "gsp_cmd_state_t ABI size");
_Static_assert(sizeof(gsp_cmd_rrect_t)       == 24, "gsp_cmd_rrect_t ABI size");
_Static_assert(sizeof(gsp_cmd_arc_t)         == 20, "gsp_cmd_arc_t ABI size");
_Static_assert(sizeof(gsp_cmd_poly_t)        == 12, "gsp_cmd_poly_t ABI size");
_Static_assert(sizeof(gsp_poly_halo_t)       == 8,  "gsp_poly_halo_t ABI size");
_Static_assert(sizeof(gsp_cmd_tris_t)        == 12, "gsp_cmd_tris_t ABI size");
_Static_assert(sizeof(gsp_cmd_text_t)        == 16, "gsp_cmd_text_t ABI size");
_Static_assert(sizeof(gsp_cmd_blit_t)        == 20, "gsp_cmd_blit_t ABI size");
_Static_assert(sizeof(gsp_src_rect_t)        == 8,  "gsp_src_rect_t ABI size");
_Static_assert(sizeof(gsp_cmd_call_t)        == 12, "gsp_cmd_call_t ABI size");
_Static_assert(sizeof(gsp_pkt_hdr_t)         == 16, "gsp_pkt_hdr_t ABI size");
_Static_assert(sizeof(gsp_msg_surface_cfg_t) == 20, "gsp_msg_surface_cfg_t ABI size");
_Static_assert(sizeof(gsp_msg_surface_dl_t)  == 12, "gsp_msg_surface_dl_t ABI size");
_Static_assert(sizeof(gsp_msg_cache_dl_t)    == 12, "gsp_msg_cache_dl_t ABI size");
_Static_assert(sizeof(gsp_msg_tex_def_t)     == 20, "gsp_msg_tex_def_t ABI size");
_Static_assert(sizeof(gsp_msg_frame_sync_t)  == 12, "gsp_msg_frame_sync_t ABI size");
_Static_assert(sizeof(gsp_msg_res_nack_t)    == 4,  "gsp_msg_res_nack_t ABI size");
#endif

static inline uint32_t gsp_align4(uint32_t n)
{
    return (n + 3u) & ~3u;
}

uint16_t gsp_crc16_ccitt(const void *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* GSP_WIRE_H */
