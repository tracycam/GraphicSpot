#ifndef GSP_SW_H
#define GSP_SW_H

#include "scene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Pixel-Format-Agnostic Sink Contract (4 Required + 1 Optional Cov-Span)
 * ============================================================================ */

typedef uint32_t gsp_native_col_t;
typedef struct gsp_sink gsp_sink_t;

typedef struct {
    /* Translate sRGB 0xAARRGGBB -> native packed pixel ONCE per draw command. */
    gsp_native_col_t (*pack_color)(gsp_color_t argb);
    /* Clear physical rectangle [x0, x1) x [y0, y1) (supports dirty-rect partial clear). */
    void (*clear_rect)(gsp_sink_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                       gsp_color_t argb);
    /* Blend horizontal span [x0, x1) at physical row y with coverage cov (0..255). */
    void (*blend_span)(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                       gsp_native_col_t col, uint8_t cov, gsp_blend_t blend);
    /* Blend single physical pixel (x, y) with coverage cov (0..255). */
    void (*blend_px)(gsp_sink_t *s, int32_t x, int32_t y,
                     gsp_native_col_t col, uint8_t cov, gsp_blend_t blend);
    /* Optional (may be NULL): blend horizontal span [x0, x1) at row y with per-pixel
     * coverage array cov[0 .. x1-x0-1]. Eliminates per-pixel indirect calls on AA edges. */
    void (*blend_cov_span)(gsp_sink_t *s, int32_t x0, int32_t x1, int32_t y,
                           gsp_native_col_t col, const uint8_t *cov, gsp_blend_t blend);
} gsp_sink_ops_t;

struct gsp_sink {
    const gsp_sink_ops_t *ops;
    uint16_t              width;
    uint16_t              height;
    uint32_t              stride;
    void                 *fb;
    void                 *aux;
};

/* Reference ARGB8888 sink (ships with Reference CPU Implementation for golden testing). */
void gsp_sink_argb8888_init(gsp_sink_t *s, uint32_t *fb, uint16_t w, uint16_t h, uint32_t stride_px);

/* ============================================================================
 * Unified Font Provider Contract (MONO1 / A4 Antialiased / SDF8 Distance Field)
 * ============================================================================ */

typedef enum {
    GSP_GLYPH_MONO1 = 1, /* 1-bit bitmap, MSB-left, row-aligned */
    GSP_GLYPH_A4    = 2, /* 4-bit AA grayscale, 2 px/byte (high nibble = even x) */
    GSP_GLYPH_SDF8  = 3  /* 8-bit signed distance field (128 = edge, >128 inside, 16 units/px) */
} gsp_glyph_fmt_t;

typedef struct {
    uint8_t        fmt;       /* gsp_glyph_fmt_t */
    uint8_t        w;         /* bitmap width in px */
    uint8_t        h;         /* bitmap height in px */
    int8_t         bearing_x; /* horizontal offset from pen (in design px) */
    int8_t         bearing_y; /* vertical offset from top of em box (in design px) */
    uint8_t        advance_x; /* advance to next glyph (in design px) */
    uint8_t        bold;      /* optional 1-design-px horizontal embolden (MONO1) */
    uint8_t        sdf_spread;/* SDF8 only: distance units per design px (default 16) */
    uint16_t       stride;    /* bytes per row in data */
    const uint8_t *data;
} gsp_glyph_t;

typedef struct gsp_font_prov {
    void *user;
    /* Look up glyph for Unicode codepoint at target physical em height (phys_em_q4).
     * Sets *out_em_px to the design em height corresponding to glyph metrics. */
    bool (*get_glyph)(const struct gsp_font_prov *fp, uint16_t font_id, int32_t phys_em_q4,
                      uint32_t codepoint, gsp_glyph_t *out_glyph, uint16_t *out_em_px);
} gsp_font_prov_t;

/* Built-in 665 B compact ASCII reference provider (used automatically if font_prov == NULL). */
const gsp_font_prov_t *gsp_font_ref_provider(void);

/* ============================================================================
 * Reference CPU Software Rasterizer Driver (Pure Fixed-Point/Integer, 0 __divdi3)
 * ============================================================================ */

typedef struct {
    gsp_driver_t          base;
    gsp_sink_t           *sink;
    const gsp_font_prov_t *font_prov; /* NULL -> built-in reference pixel font */
    gsp_rect_t            viewport;   /* physical dest rect; w<=0|h<=0 -> auto isotropic FIT */
    int32_t               vp_x_px;
    int32_t               vp_y_px;
    int32_t               vp_w_px;
    int32_t               vp_h_px;
    int32_t               scale_x_q12;
    int32_t               scale_y_q12;
} gsp_sw_drv_t;

void gsp_sw_drv_init(gsp_sw_drv_t *sw, gsp_sink_t *sink);
void gsp_sw_drv_set_font_prov(gsp_sw_drv_t *sw, const gsp_font_prov_t *prov);
/* Override physical destination viewport rect (e.g., stretch, safe margin, PiP).
 * Pass {0,0,0,0} to restore default isotropic centered FIT. */
void gsp_sw_drv_set_viewport(gsp_sw_drv_t *sw, gsp_rect_t vp);

/* Standalone single Display-List execution (optional dirty_rect in logical space). */
gsp_err_t gsp_sw_exec_dl(gsp_sw_drv_t *sw, const gsp_scene_t *sc,
                         const uint8_t *dl, uint32_t dl_len,
                         gsp_rect_t surf_bounds, const gsp_rect_t *dirty_rect);

#ifdef __cplusplus
}
#endif

#endif /* GSP_SW_H */
