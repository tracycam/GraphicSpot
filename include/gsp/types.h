#ifndef GSP_TYPES_H
#define GSP_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Signed Q12.4 isotropic logical coordinate (1/16 logical unit, [-2048.0, +2047.9375]). */
typedef int16_t  gsp_fx_t;
typedef uint32_t gsp_color_t;

#define GSP_FX_SHIFT       4
#define GSP_FX_ONE         (1 << GSP_FX_SHIFT)
#define GSP_FX_HALF        (1 << (GSP_FX_SHIFT - 1))

#define GSP_PX(v)          ((gsp_fx_t)((int32_t)(v) * GSP_FX_ONE))
#define GSP_FX_TO_INT(fx)  ((int32_t)(fx) >> GSP_FX_SHIFT)
#define GSP_FX_ROUND(fx)   (((int32_t)(fx) + GSP_FX_HALF) >> GSP_FX_SHIFT)

static inline gsp_fx_t gsp_fx_from_float(float v)
{
    float s = v * (float)GSP_FX_ONE;
    int32_t iv = (int32_t)(s >= 0.0f ? (s + 0.5f) : (s - 0.5f));
    if (iv >  32767) iv =  32767;
    if (iv < -32768) iv = -32768;
    return (gsp_fx_t)iv;
}

/* Device-independent sRGB straight-alpha 0xAARRGGBB color helpers. */
#define GSP_ARGB(a, r, g, b) \
    ((((uint32_t)(a) & 0xFFu) << 24) | (((uint32_t)(r) & 0xFFu) << 16) | \
     (((uint32_t)(g) & 0xFFu) << 8)  |  ((uint32_t)(b) & 0xFFu))
#define GSP_RGB(r, g, b)   GSP_ARGB(0xFFu, (r), (g), (b))
#define GSP_COL_A(c)       (((uint32_t)(c) >> 24) & 0xFFu)
#define GSP_COL_R(c)       (((uint32_t)(c) >> 16) & 0xFFu)
#define GSP_COL_G(c)       (((uint32_t)(c) >> 8)  & 0xFFu)
#define GSP_COL_B(c)       ( (uint32_t)(c)        & 0xFFu)

typedef enum {
    GSP_OK           =  0,
    GSP_ERR_INVAL    = -1,
    GSP_ERR_NOMEM    = -2,
    GSP_ERR_OVERFLOW = -3,
    GSP_ERR_CORRUPT  = -4,
    GSP_ERR_CRC      = -5,
    GSP_ERR_NOTFOUND = -6,
    GSP_ERR_DEPTH    = -7,
    GSP_ERR_IO       = -8
} gsp_err_t;

typedef enum {
    GSP_BLEND_OVER = 0,
    GSP_BLEND_COPY = 1,
    GSP_BLEND_ADD  = 2
} gsp_blend_t;

typedef enum {
    GSP_ALIGN_LEFT   = 0,
    GSP_ALIGN_CENTER = 1,
    GSP_ALIGN_RIGHT  = 2
} gsp_align_h_t;

typedef enum {
    GSP_VALIGN_TOP    = 0,
    GSP_VALIGN_MIDDLE = 1,
    GSP_VALIGN_BOTTOM = 2
} gsp_align_v_t;

/* Semantic font family slots (0..3 built-in conventions; 4..N custom registered fonts). */
typedef enum {
    GSP_FONT_UI       = 0,
    GSP_FONT_MONO     = 1,
    GSP_FONT_HUD_BOLD = 2,
    GSP_FONT_COMPACT  = 3
} gsp_font_id_t;

typedef enum {
    GSP_TEX_ARGB8888 = 1, /* 4 B/px: 0xAARRGGBB little-endian uint32_t */
    GSP_TEX_A8       = 2  /* 1 B/px: alpha mask tinted by OP_BLIT tint_col */
} gsp_tex_fmt_t;

typedef struct {
    gsp_fx_t x;
    gsp_fx_t y;
} gsp_pt_t;

typedef struct {
    gsp_fx_t    x;
    gsp_fx_t    y;
    gsp_color_t col;
} gsp_vtx_t;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} gsp_rect_t;

static inline uint32_t gsp_align4(uint32_t n) { return (n + 3u) & ~3u; }

/* Decode one UTF-8 codepoint from s[0..len-1]; returns bytes consumed (1..4, 0 on empty). */
uint32_t gsp_utf8_next(const char *s, uint32_t len, uint32_t *out_cp);

#ifdef __cplusplus
}
#endif

#endif /* GSP_TYPES_H */
