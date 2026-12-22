#include "gsp/scene.h"
#include <string.h>

void gsp_scene_init(gsp_scene_t *sc, uint16_t vw, uint16_t vh, gsp_driver_t *driver)
{
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    sc->epoch     = 1u;
    sc->frame_id  = 0u;
    sc->canvas_w  = vw;
    sc->canvas_h  = vh;
    sc->clear_col = 0x00000000u;
    sc->driver    = driver;
}

void gsp_scene_set_epoch(gsp_scene_t *sc, uint32_t epoch)
{
    if (!sc) return;
    sc->epoch    = (epoch != 0u) ? epoch : 1u;
    sc->frame_id = 0u;
    for (uint32_t i = 0; i < GSP_MAX_DLS; i++) {
        if (sc->dls[i].used) {
            sc->dls[i].ver      = 0u;
            sc->dls[i].modified = true;
        }
    }
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used) {
            sc->textures[i].ver      = 0u;
            sc->textures[i].modified = true;
        }
    }
}

void gsp_scene_set_driver(gsp_scene_t *sc, gsp_driver_t *driver)
{
    if (sc) sc->driver = driver;
}

void gsp_scene_set_clear_color(gsp_scene_t *sc, gsp_color_t clear_col)
{
    if (sc) sc->clear_col = clear_col;
}

void gsp_scene_invalidate_rect(gsp_scene_t *sc, gsp_rect_t rect)
{
    if (!sc || rect.w <= 0 || rect.h <= 0) return;
    if (!sc->has_dirty_rect) {
        sc->dirty_rect     = rect;
        sc->has_dirty_rect = true;
        return;
    }
    int32_t x0  = sc->dirty_rect.x < rect.x ? sc->dirty_rect.x : rect.x;
    int32_t y0  = sc->dirty_rect.y < rect.y ? sc->dirty_rect.y : rect.y;
    int32_t ax1 = sc->dirty_rect.x + sc->dirty_rect.w;
    int32_t bx1 = rect.x + rect.w;
    int32_t ay1 = sc->dirty_rect.y + sc->dirty_rect.h;
    int32_t by1 = rect.y + rect.h;
    int32_t x1  = ax1 > bx1 ? ax1 : bx1;
    int32_t y1  = ay1 > by1 ? ay1 : by1;
    sc->dirty_rect.x = (int16_t)x0;
    sc->dirty_rect.y = (int16_t)y0;
    sc->dirty_rect.w = (int16_t)(x1 - x0);
    sc->dirty_rect.h = (int16_t)(y1 - y0);
}

void gsp_scene_invalidate_all(gsp_scene_t *sc)
{
    if (sc) sc->has_dirty_rect = false;
}

/* ============================================================================
 * Internal Mutable Slot Finders
 * ============================================================================ */

static gsp_layer_t *find_layer_mut(gsp_scene_t *sc, uint16_t layer_id)
{
    for (uint32_t i = 0; i < GSP_MAX_LAYERS; i++) {
        if (sc->layers[i].used && sc->layers[i].layer_id == layer_id) {
            return &sc->layers[i];
        }
    }
    return NULL;
}

static gsp_dl_obj_t *find_dl_mut(gsp_scene_t *sc, uint16_t dl_id)
{
    for (uint32_t i = 0; i < GSP_MAX_DLS; i++) {
        if (sc->dls[i].used && sc->dls[i].id == dl_id) {
            return &sc->dls[i];
        }
    }
    return NULL;
}

static gsp_tex_obj_t *find_tex_mut(gsp_scene_t *sc, uint16_t tex_id)
{
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used && sc->textures[i].id == tex_id) {
            return &sc->textures[i];
        }
    }
    return NULL;
}

/* ============================================================================
 * Layer Topology API (Pure Draft State, Zero Wire Side-Effects)
 * ============================================================================ */

gsp_err_t gsp_layer_create(gsp_scene_t *sc, uint16_t layer_id, int16_t z_order, gsp_rect_t bounds)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) {
        for (uint32_t i = 0; i < GSP_MAX_LAYERS; i++) {
            if (!sc->layers[i].used) {
                l = &sc->layers[i];
                l->dl_id = 0u;
                break;
            }
        }
    }
    if (!l) return GSP_ERR_NOMEM;

    l->used     = true;
    l->visible  = true;
    l->layer_id = layer_id;
    l->z_order  = z_order;
    l->bounds   = bounds;
    return GSP_OK;
}

gsp_err_t gsp_layer_destroy(gsp_scene_t *sc, uint16_t layer_id)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) return GSP_ERR_NOTFOUND;
    memset(l, 0, sizeof(*l));
    return GSP_OK;
}

gsp_err_t gsp_layer_set_visible(gsp_scene_t *sc, uint16_t layer_id, bool visible)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) return GSP_ERR_NOTFOUND;
    l->visible = visible;
    return GSP_OK;
}

gsp_err_t gsp_layer_set_z(gsp_scene_t *sc, uint16_t layer_id, int16_t z_order)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) return GSP_ERR_NOTFOUND;
    l->z_order = z_order;
    return GSP_OK;
}

gsp_err_t gsp_layer_set_bounds(gsp_scene_t *sc, uint16_t layer_id, gsp_rect_t bounds)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) return GSP_ERR_NOTFOUND;
    l->bounds = bounds;
    return GSP_OK;
}

gsp_err_t gsp_layer_bind_dl(gsp_scene_t *sc, uint16_t layer_id, uint16_t dl_id)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_layer_t *l = find_layer_mut(sc, layer_id);
    if (!l) return GSP_ERR_NOTFOUND;
    l->dl_id = dl_id;
    return GSP_OK;
}

/* ============================================================================
 * Unified Immutable Object API (Draft Mutations Stamped ONLY at present())
 * ============================================================================ */

gsp_err_t gsp_dl_set(gsp_scene_t *sc, uint16_t dl_id, const void *dl_buf, uint32_t dl_len)
{
    if (!sc || dl_id == 0u) return GSP_ERR_INVAL;
    gsp_err_t err = gsp_dl_validate(dl_buf, dl_len);
    if (err != GSP_OK) return err;

    gsp_dl_obj_t *slot = find_dl_mut(sc, dl_id);
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_DLS; i++) {
            if (!sc->dls[i].used) { slot = &sc->dls[i]; break; }
        }
    }
    if (!slot) return GSP_ERR_NOMEM;

    slot->used     = true;
    slot->modified = true;
    slot->id       = dl_id;
    slot->ver      = 0u; /* invalidate previous birth ver immediately to preserve immutability */
    slot->data     = (const uint8_t *)dl_buf;
    slot->len      = dl_len;
    return GSP_OK;
}

gsp_err_t gsp_dl_destroy(gsp_scene_t *sc, uint16_t dl_id)
{
    if (!sc || dl_id == 0u) return GSP_ERR_INVAL;
    gsp_dl_obj_t *slot = find_dl_mut(sc, dl_id);
    if (!slot) return GSP_ERR_NOTFOUND;
    memset(slot, 0, sizeof(*slot));
    return GSP_OK;
}

gsp_err_t gsp_tex_set(gsp_scene_t *sc, uint16_t tex_id, gsp_tex_fmt_t fmt,
                      uint16_t w, uint16_t h, const void *pixels)
{
    if (!sc || !pixels || w == 0u || h == 0u) return GSP_ERR_INVAL;
    uint32_t bpp = (fmt == GSP_TEX_ARGB8888) ? 4u : (fmt == GSP_TEX_A8) ? 1u : 0u;
    if (bpp == 0u) return GSP_ERR_INVAL;

    gsp_tex_obj_t *slot = find_tex_mut(sc, tex_id);
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (!sc->textures[i].used) { slot = &sc->textures[i]; break; }
        }
    }
    if (!slot) return GSP_ERR_NOMEM;

    slot->used     = true;
    slot->modified = true;
    slot->id       = tex_id;
    slot->ver      = 0u;
    slot->fmt      = (uint8_t)fmt;
    slot->w        = w;
    slot->h        = h;
    slot->pixels   = pixels;
    slot->byte_len = (uint32_t)w * (uint32_t)h * bpp;
    return GSP_OK;
}

gsp_err_t gsp_tex_destroy(gsp_scene_t *sc, uint16_t tex_id)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_tex_obj_t *slot = find_tex_mut(sc, tex_id);
    if (!slot) return GSP_ERR_NOTFOUND;
    memset(slot, 0, sizeof(*slot));
    return GSP_OK;
}

/* ============================================================================
 * Lookups
 * ============================================================================ */

const gsp_dl_obj_t *gsp_dl_find(const gsp_scene_t *sc, uint16_t dl_id)
{
    if (!sc || dl_id == 0u) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_DLS; i++) {
        if (sc->dls[i].used && sc->dls[i].id == dl_id) return &sc->dls[i];
    }
    return NULL;
}

const gsp_tex_obj_t *gsp_tex_find(const gsp_scene_t *sc, uint16_t tex_id)
{
    if (!sc) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used && sc->textures[i].id == tex_id) return &sc->textures[i];
    }
    return NULL;
}

const gsp_layer_t *gsp_layer_find(const gsp_scene_t *sc, uint16_t layer_id)
{
    if (!sc) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_LAYERS; i++) {
        if (sc->layers[i].used && sc->layers[i].layer_id == layer_id) return &sc->layers[i];
    }
    return NULL;
}

/* ============================================================================
 * Snapshot Sealing & Exact Transitive Object Closure
 * ============================================================================ */

static bool snap_has_ref(const gsp_snapshot_t *snap, uint8_t kind, uint16_t id)
{
    for (uint16_t i = 0; i < snap->ref_count; i++) {
        if (snap->refs[i].kind == kind && snap->refs[i].id == id) return true;
    }
    return false;
}

static gsp_err_t snap_add_ref(gsp_snapshot_t *snap, uint8_t kind, uint16_t id, uint32_t ver)
{
    if (snap_has_ref(snap, kind, id)) return GSP_OK;
    if (snap->ref_count >= GSP_MAX_SNAPSHOT_REFS) return GSP_ERR_NOMEM;
    snap->refs[snap->ref_count].kind = kind;
    snap->refs[snap->ref_count].rsv  = 0u;
    snap->refs[snap->ref_count].id   = id;
    snap->refs[snap->ref_count].ver  = ver;
    snap->ref_count++;
    return GSP_OK;
}

static gsp_err_t collect_dl_closure(gsp_scene_t *sc, gsp_snapshot_t *snap,
                                    uint16_t dl_id, uint32_t depth)
{
    if (dl_id == 0u) return GSP_OK;
    if (depth > GSP_MAX_CALL_DEPTH) return GSP_ERR_DEPTH;

    gsp_dl_obj_t *dl = find_dl_mut(sc, dl_id);
    if (!dl) return GSP_OK;
    if (snap_has_ref(snap, GSP_OBJ_DL, dl_id)) return GSP_OK;

    if (dl->modified || dl->ver == 0u) {
        dl->ver      = snap->frame_id;
        dl->modified = false;
    }
    gsp_err_t err = snap_add_ref(snap, GSP_OBJ_DL, dl->id, dl->ver);
    if (err != GSP_OK) return err;

    if (!dl->data || dl->len == 0u) return GSP_OK;

    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl->data, dl->len);
    int32_t rc;
    while ((rc = gsp_dl_iter_next(&it, &cmd)) > 0) {
        if (cmd.hdr.op == GSP_OP_CALL) {
            err = collect_dl_closure(sc, snap, cmd.u.call.dl_id, depth + 1u);
            if (err != GSP_OK) return err;
        } else if (cmd.hdr.op == GSP_OP_BLIT) {
            gsp_tex_obj_t *tex = find_tex_mut(sc, cmd.u.blit.base.tex_id);
            if (tex) {
                if (tex->modified || tex->ver == 0u) {
                    tex->ver      = snap->frame_id;
                    tex->modified = false;
                }
                err = snap_add_ref(snap, GSP_OBJ_TEX, tex->id, tex->ver);
                if (err != GSP_OK) return err;
            }
        }
    }
    return (rc == 0) ? GSP_OK : (gsp_err_t)rc;
}

gsp_err_t gsp_scene_present(gsp_scene_t *sc)
{
    if (!sc || !sc->driver) return GSP_ERR_INVAL;
    if (sc->epoch == 0u) sc->epoch = 1u;

    sc->frame_id++;
    if (sc->frame_id == 0u) sc->frame_id = 1u;

    gsp_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    snap.epoch      = sc->epoch;
    snap.frame_id   = sc->frame_id;
    snap.canvas_w   = sc->canvas_w;
    snap.canvas_h   = sc->canvas_h;
    snap.clear_col  = sc->clear_col;
    snap.dirty_rect = sc->has_dirty_rect ? &sc->dirty_rect : NULL;

    /* Collect visible layers */
    for (uint32_t i = 0; i < GSP_MAX_LAYERS; i++) {
        if (sc->layers[i].used && sc->layers[i].visible) {
            snap.layers[snap.layer_count++] = sc->layers[i];
        }
    }

    /* Stable insertion sort by (z_order, layer_id) */
    for (uint16_t i = 1; i < snap.layer_count; i++) {
        gsp_layer_t key = snap.layers[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const gsp_layer_t *a = &snap.layers[j];
            if (a->z_order > key.z_order ||
                (a->z_order == key.z_order && a->layer_id > key.layer_id)) {
                snap.layers[j + 1] = snap.layers[j];
                j--;
            } else {
                break;
            }
        }
        snap.layers[j + 1] = key;
    }

    /* Stamp newly published objects with birth t and compute exact transitive closure. */
    for (uint16_t i = 0; i < snap.layer_count; i++) {
        gsp_err_t err = collect_dl_closure(sc, &snap, snap.layers[i].dl_id, 0u);
        if (err != GSP_OK) return err;
    }

    gsp_err_t err = GSP_OK;
    if (sc->driver->begin_frame) {
        err = sc->driver->begin_frame(sc->driver, sc, &snap);
        if (err != GSP_OK) return err;
    }
    if (sc->driver->render_layer) {
        for (uint16_t i = 0; i < snap.layer_count; i++) {
            err = sc->driver->render_layer(sc->driver, sc, &snap, &snap.layers[i]);
            if (err != GSP_OK) return err;
        }
    }
    if (sc->driver->end_frame) {
        err = sc->driver->end_frame(sc->driver, sc, &snap);
        if (err != GSP_OK) return err;
    }

    sc->has_dirty_rect = false;
    return GSP_OK;
}

/* ============================================================================
 * Tiny 1->2 Fanout Driver (gsp_drv_tee_t)
 * ============================================================================ */

static gsp_err_t tee_begin(gsp_driver_t *d, const gsp_scene_t *sc, const gsp_snapshot_t *snap)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->begin_frame) ? t->a->begin_frame(t->a, sc, snap) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->begin_frame) ? t->b->begin_frame(t->b, sc, snap) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

static gsp_err_t tee_render(gsp_driver_t *d, const gsp_scene_t *sc,
                            const gsp_snapshot_t *snap, const gsp_layer_t *layer)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->render_layer) ? t->a->render_layer(t->a, sc, snap, layer) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->render_layer) ? t->b->render_layer(t->b, sc, snap, layer) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

static gsp_err_t tee_end(gsp_driver_t *d, const gsp_scene_t *sc, const gsp_snapshot_t *snap)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->end_frame) ? t->a->end_frame(t->a, sc, snap) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->end_frame) ? t->b->end_frame(t->b, sc, snap) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

void gsp_drv_tee_init(gsp_drv_tee_t *tee, gsp_driver_t *a, gsp_driver_t *b)
{
    if (!tee) return;
    tee->a                 = a;
    tee->b                 = b;
    tee->base.user         = tee;
    tee->base.begin_frame  = tee_begin;
    tee->base.render_layer = tee_render;
    tee->base.end_frame    = tee_end;
}
