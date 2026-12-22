#ifndef GSP_SCENE_H
#define GSP_SCENE_H

#include "ir.h"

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

typedef enum {
    GSP_RES_CACHE_DL   = 1,
    GSP_RES_TEX        = 2,
    GSP_RES_SURFACE_DL = 3
} gsp_res_kind_t;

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

typedef struct gsp_scene gsp_scene_t;

/* Pluggable driver contract: CPU reference, Remote Wire TX, GPU shader, or Tee fanout. */
typedef struct gsp_driver {
    void *user;
    gsp_err_t (*begin_frame)(struct gsp_driver *drv, const gsp_scene_t *sc,
                             uint32_t frame_id, const gsp_rect_t *dirty_rect);
    gsp_err_t (*render_surface)(struct gsp_driver *drv, const gsp_scene_t *sc,
                                const gsp_surface_t *surf, const gsp_rect_t *dirty_rect);
    gsp_err_t (*end_frame)(struct gsp_driver *drv, const gsp_scene_t *sc,
                           uint32_t frame_id);
    /* Optional resource notification hook (for remote serializers / GPU uploaders). */
    void (*on_resource)(struct gsp_driver *drv, const gsp_scene_t *sc,
                        gsp_res_kind_t kind, uint16_t id);
} gsp_driver_t;

struct gsp_scene {
    uint16_t          canvas_w;
    uint16_t          canvas_h;
    gsp_color_t       clear_col;
    uint32_t          frame_id;
    uint16_t          next_gen;       /* scene-wide monotonic gen (prevents destroy/recreate ABA) */
    bool              has_dirty_rect;
    gsp_rect_t        dirty_rect;
    gsp_driver_t     *driver;

    gsp_surface_t     surfaces[GSP_MAX_SURFACES];
    gsp_cache_entry_t caches[GSP_MAX_CACHE_DLS];
    gsp_tex_entry_t   textures[GSP_MAX_TEXTURES];
};

void gsp_scene_init(gsp_scene_t *sc, uint16_t vw, uint16_t vh, gsp_driver_t *driver);
void gsp_scene_set_driver(gsp_scene_t *sc, gsp_driver_t *driver);
void gsp_scene_set_clear_color(gsp_scene_t *sc, gsp_color_t clear_col);

/* Optional partial invalidation hint for local drivers (NULL/default = full canvas). */
void gsp_scene_invalidate_rect(gsp_scene_t *sc, gsp_rect_t rect);
void gsp_scene_invalidate_all(gsp_scene_t *sc);

/* Surface lifecycle */
gsp_err_t gsp_surface_create(gsp_scene_t *sc, uint16_t surface_id, int16_t z_order,
                             gsp_rect_t bounds);
gsp_err_t gsp_surface_destroy(gsp_scene_t *sc, uint16_t surface_id);
gsp_err_t gsp_surface_set_visible(gsp_scene_t *sc, uint16_t surface_id, bool visible);
gsp_err_t gsp_surface_set_z(gsp_scene_t *sc, uint16_t surface_id, int16_t z_order);
gsp_err_t gsp_surface_submit(gsp_scene_t *sc, uint16_t surface_id,
                             const void *dl_buf, uint32_t dl_len);

/* Versioned resources */
gsp_err_t gsp_cache_set(gsp_scene_t *sc, uint16_t dl_id, const void *dl_buf, uint32_t dl_len);
gsp_err_t gsp_tex_set(gsp_scene_t *sc, uint16_t tex_id, gsp_tex_fmt_t fmt,
                      uint16_t w, uint16_t h, const void *pixels);

/* Resource lookups */
const gsp_cache_entry_t *gsp_cache_find(const gsp_scene_t *sc, uint16_t dl_id);
const gsp_tex_entry_t   *gsp_tex_find(const gsp_scene_t *sc, uint16_t tex_id);
const gsp_surface_t     *gsp_surface_find(const gsp_scene_t *sc, uint16_t surface_id);

/* Composite visible surfaces in Z-order and present via active driver. */
gsp_err_t gsp_scene_present(gsp_scene_t *sc);

/* Tiny 1->2 fanout driver (e.g. local MCU OSD + remote 1080p stream simultaneously). */
typedef struct {
    gsp_driver_t  base;
    gsp_driver_t *a;
    gsp_driver_t *b;
} gsp_drv_tee_t;

void gsp_drv_tee_init(gsp_drv_tee_t *tee, gsp_driver_t *a, gsp_driver_t *b);

#ifdef __cplusplus
}
#endif

#endif /* GSP_SCENE_H */
