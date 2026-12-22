#include "gsp/scene.h"
#include <string.h>

void gsp_scene_init(gsp_scene_t *sc, uint16_t vw, uint16_t vh, gsp_driver_t *driver)
{
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    sc->canvas_w  = vw;
    sc->canvas_h  = vh;
    sc->clear_col = 0x00000000u;
    sc->driver    = driver;
}

void gsp_scene_set_driver(gsp_scene_t *sc, gsp_driver_t *driver)
{
    if (!sc) return;
    sc->driver = driver;
    if (!driver || !driver->on_resource) return;

    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used) {
            driver->on_resource(driver, sc, GSP_RES_TEX, sc->textures[i].tex_id);
        }
    }
    for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
        if (sc->caches[i].used) {
            driver->on_resource(driver, sc, GSP_RES_CACHE_DL, sc->caches[i].dl_id);
        }
    }
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (sc->surfaces[i].used) {
            sc->surfaces[i].dirty = true;
            driver->on_resource(driver, sc, GSP_RES_SURFACE_CFG, sc->surfaces[i].surface_id);
        }
    }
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
    int32_t x0 = sc->dirty_rect.x < rect.x ? sc->dirty_rect.x : rect.x;
    int32_t y0 = sc->dirty_rect.y < rect.y ? sc->dirty_rect.y : rect.y;
    int32_t ax1 = sc->dirty_rect.x + sc->dirty_rect.w;
    int32_t bx1 = rect.x + rect.w;
    int32_t ay1 = sc->dirty_rect.y + sc->dirty_rect.h;
    int32_t by1 = rect.y + rect.h;
    int32_t x1 = ax1 > bx1 ? ax1 : bx1;
    int32_t y1 = ay1 > by1 ? ay1 : by1;
    sc->dirty_rect.x = (int16_t)x0;
    sc->dirty_rect.y = (int16_t)y0;
    sc->dirty_rect.w = (int16_t)(x1 - x0);
    sc->dirty_rect.h = (int16_t)(y1 - y0);
}

void gsp_scene_invalidate_all(gsp_scene_t *sc)
{
    if (sc) sc->has_dirty_rect = false;
}

static gsp_surface_t *find_surf_mut(gsp_scene_t *sc, uint16_t surface_id)
{
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (sc->surfaces[i].used && sc->surfaces[i].surface_id == surface_id) {
            return &sc->surfaces[i];
        }
    }
    return NULL;
}

gsp_err_t gsp_surface_create(gsp_scene_t *sc, uint16_t surface_id, int16_t z_order,
                             gsp_rect_t bounds)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(sc, surface_id);
    if (!s) {
        for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
            if (!sc->surfaces[i].used) { s = &sc->surfaces[i]; break; }
        }
    }
    if (!s) return GSP_ERR_NOMEM;

    s->used       = true;
    s->visible    = true;
    s->dirty      = true;
    s->surface_id = surface_id;
    s->z_order    = z_order;
    s->bounds     = bounds;
    if (sc->driver && sc->driver->on_resource) {
        sc->driver->on_resource(sc->driver, sc, GSP_RES_SURFACE_CFG, surface_id);
    }
    return GSP_OK;
}

gsp_err_t gsp_surface_destroy(gsp_scene_t *sc, uint16_t surface_id)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(sc, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    s->visible = false;
    if (sc->driver && sc->driver->on_resource) {
        sc->driver->on_resource(sc->driver, sc, GSP_RES_SURFACE_CFG, surface_id);
    }
    memset(s, 0, sizeof(*s));
    return GSP_OK;
}

gsp_err_t gsp_surface_set_visible(gsp_scene_t *sc, uint16_t surface_id, bool visible)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(sc, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    if (s->visible != visible) {
        s->visible = visible;
        s->dirty   = true;
        if (sc->driver && sc->driver->on_resource) {
            sc->driver->on_resource(sc->driver, sc, GSP_RES_SURFACE_CFG, surface_id);
        }
    }
    return GSP_OK;
}

gsp_err_t gsp_surface_set_z(gsp_scene_t *sc, uint16_t surface_id, int16_t z_order)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(sc, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    if (s->z_order != z_order) {
        s->z_order = z_order;
        s->dirty   = true;
        if (sc->driver && sc->driver->on_resource) {
            sc->driver->on_resource(sc->driver, sc, GSP_RES_SURFACE_CFG, surface_id);
        }
    }
    return GSP_OK;
}

gsp_err_t gsp_surface_submit(gsp_scene_t *sc, uint16_t surface_id,
                             const void *dl_buf, uint32_t dl_len)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(sc, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;

    gsp_err_t err = gsp_dl_validate(dl_buf, dl_len);
    if (err != GSP_OK) return err;

    s->dl_data = (const uint8_t *)dl_buf;
    s->dl_len  = dl_len;
    s->gen++;
    s->dirty   = true;
    return GSP_OK;
}

gsp_err_t gsp_cache_set(gsp_scene_t *sc, uint16_t dl_id, const void *dl_buf, uint32_t dl_len)
{
    if (!sc) return GSP_ERR_INVAL;
    gsp_err_t err = gsp_dl_validate(dl_buf, dl_len);
    if (err != GSP_OK) return err;

    gsp_cache_entry_t *slot = NULL;
    for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
        if (sc->caches[i].used && sc->caches[i].dl_id == dl_id) { slot = &sc->caches[i]; break; }
    }
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
            if (!sc->caches[i].used) { slot = &sc->caches[i]; break; }
        }
    }
    if (!slot) return GSP_ERR_NOMEM;

    slot->used  = true;
    slot->dl_id = dl_id;
    slot->ver++;
    slot->data  = (const uint8_t *)dl_buf;
    slot->len   = dl_len;
    if (sc->driver && sc->driver->on_resource) {
        sc->driver->on_resource(sc->driver, sc, GSP_RES_CACHE_DL, dl_id);
    }
    return GSP_OK;
}

gsp_err_t gsp_tex_set(gsp_scene_t *sc, uint16_t tex_id, gsp_tex_fmt_t fmt,
                      uint16_t w, uint16_t h, const void *pixels)
{
    if (!sc || !pixels || w == 0u || h == 0u) return GSP_ERR_INVAL;
    uint32_t bpp = (fmt == GSP_TEX_ARGB8888) ? 4u : (fmt == GSP_TEX_A8) ? 1u : 0u;
    if (bpp == 0u) return GSP_ERR_INVAL;

    gsp_tex_entry_t *slot = NULL;
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used && sc->textures[i].tex_id == tex_id) {
            slot = &sc->textures[i];
            break;
        }
    }
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (!sc->textures[i].used) { slot = &sc->textures[i]; break; }
        }
    }
    if (!slot) return GSP_ERR_NOMEM;

    slot->used     = true;
    slot->tex_id   = tex_id;
    slot->ver++;
    slot->fmt      = (uint8_t)fmt;
    slot->w        = w;
    slot->h        = h;
    slot->pixels   = pixels;
    slot->byte_len = (uint32_t)w * (uint32_t)h * bpp;
    if (sc->driver && sc->driver->on_resource) {
        sc->driver->on_resource(sc->driver, sc, GSP_RES_TEX, tex_id);
    }
    return GSP_OK;
}

const gsp_cache_entry_t *gsp_cache_find(const gsp_scene_t *sc, uint16_t dl_id)
{
    if (!sc) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
        if (sc->caches[i].used && sc->caches[i].dl_id == dl_id) return &sc->caches[i];
    }
    return NULL;
}

const gsp_tex_entry_t *gsp_tex_find(const gsp_scene_t *sc, uint16_t tex_id)
{
    if (!sc) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (sc->textures[i].used && sc->textures[i].tex_id == tex_id) return &sc->textures[i];
    }
    return NULL;
}

const gsp_surface_t *gsp_surface_find(const gsp_scene_t *sc, uint16_t surface_id)
{
    if (!sc) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (sc->surfaces[i].used && sc->surfaces[i].surface_id == surface_id) {
            return &sc->surfaces[i];
        }
    }
    return NULL;
}

gsp_err_t gsp_scene_present(gsp_scene_t *sc)
{
    if (!sc || !sc->driver) return GSP_ERR_INVAL;

    uint8_t order[GSP_MAX_SURFACES];
    uint32_t count = 0u;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (sc->surfaces[i].used && sc->surfaces[i].visible) {
            order[count++] = (uint8_t)i;
        }
    }

    /* Stable insertion sort by (z_order, surface_id) */
    for (uint32_t i = 1; i < count; i++) {
        uint8_t key = order[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const gsp_surface_t *a = &sc->surfaces[order[j]];
            const gsp_surface_t *b = &sc->surfaces[key];
            if (a->z_order > b->z_order ||
                (a->z_order == b->z_order && a->surface_id > b->surface_id)) {
                order[j + 1] = order[j];
                j--;
            } else {
                break;
            }
        }
        order[j + 1] = key;
    }

    sc->frame_id++;
    const gsp_rect_t *dirty = sc->has_dirty_rect ? &sc->dirty_rect : NULL;

    gsp_err_t err = GSP_OK;
    if (sc->driver->begin_frame) {
        err = sc->driver->begin_frame(sc->driver, sc, sc->frame_id, dirty);
        if (err != GSP_OK) return err;
    }

    if (sc->driver->render_surface) {
        for (uint32_t i = 0; i < count; i++) {
            err = sc->driver->render_surface(sc->driver, sc, &sc->surfaces[order[i]], dirty);
            if (err != GSP_OK) return err;
        }
    }

    if (sc->driver->end_frame) {
        err = sc->driver->end_frame(sc->driver, sc, sc->frame_id);
        if (err != GSP_OK) return err;
    }

    for (uint32_t i = 0; i < count; i++) {
        sc->surfaces[order[i]].dirty = false;
    }
    sc->has_dirty_rect = false;
    return GSP_OK;
}

/* ============================================================================
 * Tiny 1->2 Fanout Driver (gsp_drv_tee_t)
 * ============================================================================ */

static gsp_err_t tee_begin(gsp_driver_t *d, const gsp_scene_t *sc,
                           uint32_t fid, const gsp_rect_t *dirty)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->begin_frame) ? t->a->begin_frame(t->a, sc, fid, dirty) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->begin_frame) ? t->b->begin_frame(t->b, sc, fid, dirty) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

static gsp_err_t tee_render(gsp_driver_t *d, const gsp_scene_t *sc,
                            const gsp_surface_t *s, const gsp_rect_t *dirty)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->render_surface) ? t->a->render_surface(t->a, sc, s, dirty) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->render_surface) ? t->b->render_surface(t->b, sc, s, dirty) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

static gsp_err_t tee_end(gsp_driver_t *d, const gsp_scene_t *sc, uint32_t fid)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    gsp_err_t e1 = (t->a && t->a->end_frame) ? t->a->end_frame(t->a, sc, fid) : GSP_OK;
    gsp_err_t e2 = (t->b && t->b->end_frame) ? t->b->end_frame(t->b, sc, fid) : GSP_OK;
    return (e1 != GSP_OK) ? e1 : e2;
}

static void tee_res(gsp_driver_t *d, const gsp_scene_t *sc, gsp_res_kind_t k, uint16_t id)
{
    gsp_drv_tee_t *t = (gsp_drv_tee_t *)d->user;
    if (t->a && t->a->on_resource) t->a->on_resource(t->a, sc, k, id);
    if (t->b && t->b->on_resource) t->b->on_resource(t->b, sc, k, id);
}

void gsp_drv_tee_init(gsp_drv_tee_t *tee, gsp_driver_t *a, gsp_driver_t *b)
{
    if (!tee) return;
    tee->a                   = a;
    tee->b                   = b;
    tee->base.user           = tee;
    tee->base.begin_frame    = tee_begin;
    tee->base.render_surface = tee_render;
    tee->base.end_frame      = tee_end;
    tee->base.on_resource    = tee_res;
}
