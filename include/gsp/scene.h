#ifndef GSP_SCENE_H
#define GSP_SCENE_H

#include "ir.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef GSP_MAX_LAYERS
#define GSP_MAX_LAYERS        8u
#endif

#ifndef GSP_MAX_DLS
#define GSP_MAX_DLS           24u
#endif

#ifndef GSP_MAX_TEXTURES
#define GSP_MAX_TEXTURES      16u
#endif

#ifndef GSP_MAX_SNAPSHOT_REFS
#define GSP_MAX_SNAPSHOT_REFS 32u
#endif

/* Unified immutable object kinds. Identity within an epoch is (kind, id, ver). */
typedef enum {
    GSP_OBJ_DL     = 1,   /* Display-List bytecode (layer root OR OP_CALL sub-DL) */
    GSP_OBJ_TEX    = 2,   /* Pixel / alpha texture asset (OP_BLIT) */
    GSP_OBJ_COMMIT = 255  /* NACK-only pseudo-kind: request latest COMMIT snapshot */
} gsp_obj_kind_t;

typedef struct {
    uint8_t  kind; /* GSP_OBJ_DL | GSP_OBJ_TEX */
    uint8_t  rsv;
    uint16_t id;
    uint32_t ver;  /* birth frame_id t (> 0) */
} gsp_obj_ref_t;

typedef struct {
    bool           used;
    bool           modified; /* stamped ver = frame_id at next present() */
    uint16_t       id;
    uint32_t       ver;      /* birth t (> 0 once committed) */
    const uint8_t *data;
    uint32_t       len;
} gsp_dl_obj_t;

typedef struct {
    bool        used;
    bool        modified;
    uint16_t    id;
    uint32_t    ver;
    uint8_t     fmt;      /* gsp_tex_fmt_t */
    uint16_t    w;
    uint16_t    h;
    const void *pixels;
    uint32_t    byte_len;
} gsp_tex_obj_t;

/* Pure topological layer entry: references a Display-List object by dl_id (0 = empty). */
typedef struct {
    bool       used;
    bool       visible;
    uint16_t   layer_id;
    uint16_t   dl_id;
    int16_t    z_order;
    gsp_rect_t bounds;
} gsp_layer_t;

/* Sealed immutable scene snapshot S(epoch, frame_id) handed to drivers at present(). */
typedef struct {
    uint32_t         epoch;
    uint32_t         frame_id;    /* sole logical clock t (1, 2, 3, ...) */
    uint16_t         canvas_w;
    uint16_t         canvas_h;
    gsp_color_t      clear_col;
    const gsp_rect_t *dirty_rect; /* NULL = full canvas */
    uint16_t         layer_count;
    uint16_t         ref_count;
    gsp_layer_t      layers[GSP_MAX_LAYERS];       /* Z-ordered visible layers */
    gsp_obj_ref_t    refs[GSP_MAX_SNAPSHOT_REFS];  /* exact transitive object closure */
} gsp_snapshot_t;

typedef struct gsp_scene gsp_scene_t;

/* Minimal 3-method driver contract (zero mid-frame eager resource hooks!). */
typedef struct gsp_driver {
    void *user;
    gsp_err_t (*begin_frame)(struct gsp_driver *drv, const gsp_scene_t *sc,
                             const gsp_snapshot_t *snap);
    gsp_err_t (*render_layer)(struct gsp_driver *drv, const gsp_scene_t *sc,
                              const gsp_snapshot_t *snap, const gsp_layer_t *layer);
    gsp_err_t (*end_frame)(struct gsp_driver *drv, const gsp_scene_t *sc,
                           const gsp_snapshot_t *snap);
} gsp_driver_t;

struct gsp_scene {
    uint32_t      epoch;
    uint32_t      frame_id;
    uint16_t      canvas_w;
    uint16_t      canvas_h;
    gsp_color_t   clear_col;
    bool          has_dirty_rect;
    gsp_rect_t    dirty_rect;
    gsp_driver_t *driver;

    gsp_layer_t   layers[GSP_MAX_LAYERS];
    gsp_dl_obj_t  dls[GSP_MAX_DLS];
    gsp_tex_obj_t textures[GSP_MAX_TEXTURES];
};

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gsp_obj_ref_t) == 8, "gsp_obj_ref_t ABI size");
#endif

void gsp_scene_init(gsp_scene_t *sc, uint16_t vw, uint16_t vh, gsp_driver_t *driver);
void gsp_scene_set_epoch(gsp_scene_t *sc, uint32_t epoch);
void gsp_scene_set_driver(gsp_scene_t *sc, gsp_driver_t *driver);
void gsp_scene_set_clear_color(gsp_scene_t *sc, gsp_color_t clear_col);
void gsp_scene_invalidate_rect(gsp_scene_t *sc, gsp_rect_t rect);
void gsp_scene_invalidate_all(gsp_scene_t *sc);

/* Layer topology API */
gsp_err_t gsp_layer_create(gsp_scene_t *sc, uint16_t layer_id, int16_t z_order, gsp_rect_t bounds);
gsp_err_t gsp_layer_destroy(gsp_scene_t *sc, uint16_t layer_id);
gsp_err_t gsp_layer_set_visible(gsp_scene_t *sc, uint16_t layer_id, bool visible);
gsp_err_t gsp_layer_set_z(gsp_scene_t *sc, uint16_t layer_id, int16_t z_order);
gsp_err_t gsp_layer_set_bounds(gsp_scene_t *sc, uint16_t layer_id, gsp_rect_t bounds);
gsp_err_t gsp_layer_bind_dl(gsp_scene_t *sc, uint16_t layer_id, uint16_t dl_id);

/* Unified immutable object API (DL & Texture) */
gsp_err_t gsp_dl_set(gsp_scene_t *sc, uint16_t dl_id, const void *dl_buf, uint32_t dl_len);
gsp_err_t gsp_dl_destroy(gsp_scene_t *sc, uint16_t dl_id);
gsp_err_t gsp_tex_set(gsp_scene_t *sc, uint16_t tex_id, gsp_tex_fmt_t fmt,
                      uint16_t w, uint16_t h, const void *pixels);
gsp_err_t gsp_tex_destroy(gsp_scene_t *sc, uint16_t tex_id);

/* Convenience helper: update DL object and bind it to layer in one call. */
static inline gsp_err_t gsp_layer_submit(gsp_scene_t *sc, uint16_t layer_id, uint16_t dl_id,
                                         const void *dl_buf, uint32_t dl_len)
{
    gsp_err_t err = gsp_dl_set(sc, dl_id, dl_buf, dl_len);
    if (err != GSP_OK) return err;
    return gsp_layer_bind_dl(sc, layer_id, dl_id);
}

/* Lookups */
const gsp_dl_obj_t  *gsp_dl_find(const gsp_scene_t *sc, uint16_t dl_id);
const gsp_tex_obj_t *gsp_tex_find(const gsp_scene_t *sc, uint16_t tex_id);
const gsp_layer_t   *gsp_layer_find(const gsp_scene_t *sc, uint16_t layer_id);

/* Seal snapshot S(epoch, ++frame_id), compute exact object closure & present via driver. */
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
