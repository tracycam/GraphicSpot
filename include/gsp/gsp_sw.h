#ifndef GSP_SW_H
#define GSP_SW_H

#include "gsp_wm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Pixel-Format-Agnostic Target Sink (Zero Intermediate ARGB8888 Requirement)
 * ============================================================================ */

typedef uint32_t gsp_native_col_t;
typedef struct gsp_target gsp_target_t;

typedef struct {
    /* Called ONCE per draw command to translate 0xAARRGGBB -> native packed pixel. */
    gsp_native_col_t (*pack_color)(gsp_color_t argb);
    /* Clear entire target to argb (0x00000000 = fully transparent OSD cutout). */
    void (*clear)(gsp_target_t *t, gsp_color_t argb);
    /* Blend horizontal span [x0, x1) at row y with coverage cov (0..255). */
    void (*blend_span)(gsp_target_t *t, int32_t x0, int32_t x1, int32_t y,
                       gsp_native_col_t col, uint8_t cov, gsp_blend_t blend);
    /* Blend single pixel (x, y) with coverage cov (0..255). */
    void (*blend_px)(gsp_target_t *t, int32_t x, int32_t y,
                     gsp_native_col_t col, uint8_t cov, gsp_blend_t blend);
} gsp_target_ops_t;

struct gsp_target {
    const gsp_target_ops_t *ops;
    uint16_t                width;
    uint16_t                height;
    uint32_t                stride; /* target-defined (pixels or bytes) */
    void                   *fb;
    void                   *aux;    /* optional planar/alpha aux buffer (e.g., UV/A2) */
};

/* Built-in generic targets */
void gsp_target_argb8888_init(gsp_target_t *t, uint32_t *fb, uint16_t w, uint16_t h, uint32_t stride_px);
void gsp_target_rgb565_init(gsp_target_t *t, uint16_t *fb, uint16_t w, uint16_t h, uint32_t stride_px);

/* Built-in planar subsampled Y6+UV44+A2 OSD target (CH32H415 4:1:0 native layout, zero ARGB8888 strip). */
typedef struct {
    uint32_t *y6_words;    /* (w * 6 / 32) u32 per line, h lines */
    uint8_t  *uv44_bytes;  /* (w / 4) bytes per line, (h / 2) lines */
    uint32_t *a2_words;    /* (w / 4 * 2 / 32) u32 per line, (h / 2) lines */
    uint16_t  y_words_per_line;
    uint16_t  uv_stride;
    uint16_t  a2_words_per_line;
} gsp_y6uv44a2_planes_t;

void gsp_target_y6uv44a2_init(gsp_target_t *t, gsp_y6uv44a2_planes_t *planes,
                              uint16_t w, uint16_t h);

/* Reference decoder: converts Y6+UV44+A2 planes over optional backdrop to ARGB8888 for host preview/tests. */
void gsp_y6uv44a2_decode_argb8888(const gsp_y6uv44a2_planes_t *planes,
                                  uint16_t w, uint16_t h,
                                  const uint32_t *backdrop_argb,
                                  uint32_t *out_argb);

/* ============================================================================
 * Pure Fixed-Point / Integer Software Rasterizer Backend
 * ============================================================================ */

typedef struct {
    gsp_backend_t  base;
    gsp_target_t  *target;
    int32_t        scale_x_q12; /* physical / logical in Q12 (4096 = 1.0x) */
    int32_t        scale_y_q12;
} gsp_sw_backend_t;

void gsp_sw_backend_init(gsp_sw_backend_t *sw, gsp_target_t *target);

/* Direct single Display-List execution (also callable standalone without WM). */
gsp_err_t gsp_sw_exec_dl(gsp_sw_backend_t *sw, const gsp_wm_t *wm,
                         const uint8_t *dl, uint32_t dl_len,
                         gsp_rect_t surf_bounds);

#ifdef __cplusplus
}
#endif

#endif /* GSP_SW_H */
