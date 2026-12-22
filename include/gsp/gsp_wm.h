#ifndef GSP_WM_H
#define GSP_WM_H

#include "gsp_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef GSP_MAX_SURFACES
#define GSP_MAX_SURFACES   8u
#endif

#ifndef GSP_MAX_CACHE_DLS
#define GSP_MAX_CACHE_DLS  16u
#endif

#ifndef GSP_MAX_TEXTURES
#define GSP_MAX_TEXTURES   16u
#endif

#ifndef GSP_MAX_FONTS
#define GSP_MAX_FONTS      8u
#endif

/* Built-in deterministic bitmap font IDs. */
#define GSP_FONT_5X7       0u /* 6 px adv, 8 px line  - compact OSD ticks/tags */
#define GSP_FONT_8X12      1u /* 8 px adv, 12 px line - clean standard UI text */
#define GSP_FONT_12X16     2u /* 10 px adv, 16 px line - bold telemetry digits/headers */

typedef struct {
    uint8_t        glyph_w;   /* bitmap width in px (<= 8 for 1B/row fonts) */
    uint8_t        glyph_h;   /* bitmap height in px */
    uint8_t        advance_x; /* monospace cell advance in logical px */
    uint8_t        line_h;    /* logical line height */
    uint8_t        scale;     /* integer magnification on top of glyph_w x glyph_h */
    uint8_t        first_ch;  /* first ASCII codepoint (typically 32) */
    uint8_t        last_ch;   /* last ASCII codepoint (typically 126) */
    uint8_t        bold;      /* 1 = synthesize 1px horizontal embolden */
    const uint8_t *bitmap;    /* (last_ch - first_ch + 1) * glyph_h bytes, MSB = left */
} gsp_font_t;

const gsp_font_t *gsp_builtin_font(uint16_t font_id);
void gsp_font_measure(const gsp_font_t *f, const char *utf8, uint32_t len,
                      int32_t *out_w, int32_t *out_h);

typedef struct {
    bool        used;
    uint16_t    tex_id;
    uint16_t    ver;
    uint8_t     fmt;      /* gsp_tex_fmt_t */
    uint16_t    w;
    uint16_t    h;
    const void *pixels;
    uint32_t    byte_len;
} gsp_tex_entry_t;

typedef struct {
    bool           used;
    uint16_t       dl_id;
    uint16_t       ver;
    const uint8_t *data;
    uint32_t       len;
} gsp_cache_entry_t;

typedef struct {
    bool           used;
    bool           visible;
    bool           dirty;
    uint16_t       surface_id;
    int16_t        z_order;
    uint16_t       gen;
    gsp_rect_t     bounds;
    const uint8_t *dl_data;
    uint32_t       dl_len;
} gsp_surface_t;

typedef struct gsp_wm gsp_wm_t;

/* Pluggable backend interface: local SW rasterizer, remote TX, Cairo 1080p, or Tee! */
typedef struct gsp_backend {
    void *user;
    gsp_err_t (*begin_frame)(struct gsp_backend *be, const gsp_wm_t *wm,
                             uint32_t frame_id, gsp_color_t clear_col);
    gsp_err_t (*render_surface)(struct gsp_backend *be, const gsp_wm_t *wm,
                                const gsp_surface_t *surf);
    gsp_err_t (*end_frame)(struct gsp_backend *be, const gsp_wm_t *wm,
                           uint32_t frame_id);
    /* Optional resource hooks (used by Remote TX or GPU texture uploaders). */
    void (*on_cache_dl)(struct gsp_backend *be, const gsp_cache_entry_t *entry);
    void (*on_texture)(struct gsp_backend *be, const gsp_tex_entry_t *entry);
    void (*on_surface_cfg)(struct gsp_backend *be, const gsp_surface_t *surf);
} gsp_backend_t;

struct gsp_wm {
    uint16_t          canvas_w;
    uint16_t          canvas_h;
    gsp_color_t       clear_col;
    uint32_t          frame_id;
    gsp_backend_t    *backend;

    gsp_surface_t     surfaces[GSP_MAX_SURFACES];
    gsp_cache_entry_t caches[GSP_MAX_CACHE_DLS];
    gsp_tex_entry_t   textures[GSP_MAX_TEXTURES];
    const gsp_font_t *fonts[GSP_MAX_FONTS];
};

void gsp_wm_init(gsp_wm_t *wm, uint16_t canvas_w, uint16_t canvas_h, gsp_backend_t *backend);
void gsp_wm_set_backend(gsp_wm_t *wm, gsp_backend_t *backend);
void gsp_wm_set_clear_color(gsp_wm_t *wm, gsp_color_t clear_col);

/* Surface lifecycle */
gsp_err_t gsp_wm_surface_create(gsp_wm_t *wm, uint16_t surface_id, int16_t z_order,
                                gsp_rect_t bounds);
gsp_err_t gsp_wm_surface_destroy(gsp_wm_t *wm, uint16_t surface_id);
gsp_err_t gsp_wm_surface_set_visible(gsp_wm_t *wm, uint16_t surface_id, bool visible);
gsp_err_t gsp_wm_surface_set_z(gsp_wm_t *wm, uint16_t surface_id, int16_t z_order);
gsp_err_t gsp_wm_surface_submit(gsp_wm_t *wm, uint16_t surface_id,
                                const void *dl_buf, uint32_t dl_len);

/* Resource registration */
gsp_err_t gsp_wm_cache_set(gsp_wm_t *wm, uint16_t dl_id, const void *dl_buf, uint32_t dl_len);
gsp_err_t gsp_wm_tex_set(gsp_wm_t *wm, uint16_t tex_id, gsp_tex_fmt_t fmt,
                         uint16_t w, uint16_t h, const void *pixels);
gsp_err_t gsp_wm_font_set(gsp_wm_t *wm, uint16_t font_id, const gsp_font_t *font);

/* Resource lookup (used by backends) */
const gsp_cache_entry_t *gsp_wm_cache_find(const gsp_wm_t *wm, uint16_t dl_id);
const gsp_tex_entry_t   *gsp_wm_tex_find(const gsp_wm_t *wm, uint16_t tex_id);
const gsp_font_t        *gsp_wm_font_find(const gsp_wm_t *wm, uint16_t font_id);
const gsp_surface_t     *gsp_wm_surface_find(const gsp_wm_t *wm, uint16_t surface_id);

/* Composite all visible surfaces in Z-order and present via active backend. */
gsp_err_t gsp_wm_present(gsp_wm_t *wm);

#ifdef __cplusplus
}
#endif

#endif /* GSP_WM_H */
