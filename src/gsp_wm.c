#include "gsp/gsp_wm.h"
#include "gsp/gsp_enc.h"

static void wm_zero(void *p, size_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) b[i] = 0u;
}

void gsp_wm_init(gsp_wm_t *wm, uint16_t canvas_w, uint16_t canvas_h, gsp_backend_t *backend)
{
    if (!wm) return;
    wm_zero(wm, sizeof(*wm));
    wm->canvas_w  = canvas_w;
    wm->canvas_h  = canvas_h;
    wm->clear_col = 0x00000000u; /* transparent by default (OSD-friendly) */
    wm->backend   = backend;

    /* Install built-in deterministic fonts at IDs 0..2. */
    wm->fonts[GSP_FONT_5X7]   = gsp_builtin_font(GSP_FONT_5X7);
    wm->fonts[GSP_FONT_8X12]  = gsp_builtin_font(GSP_FONT_8X12);
    wm->fonts[GSP_FONT_12X16] = gsp_builtin_font(GSP_FONT_12X16);
}

void gsp_wm_set_backend(gsp_wm_t *wm, gsp_backend_t *backend)
{
    if (!wm) return;
    wm->backend = backend;
    if (!backend) return;

    /* Sync existing resources & surface configs to newly attached backend. */
    if (backend->on_texture) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (wm->textures[i].used) backend->on_texture(backend, &wm->textures[i]);
        }
    }
    if (backend->on_cache_dl) {
        for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
            if (wm->caches[i].used) backend->on_cache_dl(backend, &wm->caches[i]);
        }
    }
    if (backend->on_surface_cfg) {
        for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
            if (wm->surfaces[i].used) {
                wm->surfaces[i].dirty = true;
                backend->on_surface_cfg(backend, &wm->surfaces[i]);
            }
        }
    }
}

void gsp_wm_set_clear_color(gsp_wm_t *wm, gsp_color_t clear_col)
{
    if (wm) wm->clear_col = clear_col;
}

static gsp_surface_t *find_surf_mut(gsp_wm_t *wm, uint16_t surface_id)
{
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (wm->surfaces[i].used && wm->surfaces[i].surface_id == surface_id) {
            return &wm->surfaces[i];
        }
    }
    return NULL;
}

gsp_err_t gsp_wm_surface_create(gsp_wm_t *wm, uint16_t surface_id, int16_t z_order,
                                gsp_rect_t bounds)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(wm, surface_id);
    if (!s) {
        for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
            if (!wm->surfaces[i].used) {
                s = &wm->surfaces[i];
                break;
            }
        }
    }
    if (!s) return GSP_ERR_NOMEM;

    s->used       = true;
    s->visible    = true;
    s->dirty      = true;
    s->surface_id = surface_id;
    s->z_order    = z_order;
    s->bounds     = bounds;
    if (wm->backend && wm->backend->on_surface_cfg) {
        wm->backend->on_surface_cfg(wm->backend, s);
    }
    return GSP_OK;
}

gsp_err_t gsp_wm_surface_destroy(gsp_wm_t *wm, uint16_t surface_id)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(wm, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    s->visible = false;
    if (wm->backend && wm->backend->on_surface_cfg) {
        wm->backend->on_surface_cfg(wm->backend, s);
    }
    wm_zero(s, sizeof(*s));
    return GSP_OK;
}

gsp_err_t gsp_wm_surface_set_visible(gsp_wm_t *wm, uint16_t surface_id, bool visible)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(wm, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    if (s->visible != visible) {
        s->visible = visible;
        s->dirty   = true;
        if (wm->backend && wm->backend->on_surface_cfg) {
            wm->backend->on_surface_cfg(wm->backend, s);
        }
    }
    return GSP_OK;
}

gsp_err_t gsp_wm_surface_set_z(gsp_wm_t *wm, uint16_t surface_id, int16_t z_order)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(wm, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;
    if (s->z_order != z_order) {
        s->z_order = z_order;
        s->dirty   = true;
        if (wm->backend && wm->backend->on_surface_cfg) {
            wm->backend->on_surface_cfg(wm->backend, s);
        }
    }
    return GSP_OK;
}

gsp_err_t gsp_wm_surface_submit(gsp_wm_t *wm, uint16_t surface_id,
                                const void *dl_buf, uint32_t dl_len)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_surface_t *s = find_surf_mut(wm, surface_id);
    if (!s) return GSP_ERR_NOTFOUND;

    gsp_err_t err = gsp_dl_validate(dl_buf, dl_len);
    if (err != GSP_OK) return err;

    s->dl_data = (const uint8_t *)dl_buf;
    s->dl_len  = dl_len;
    s->gen++;
    s->dirty   = true;
    return GSP_OK;
}

gsp_err_t gsp_wm_cache_set(gsp_wm_t *wm, uint16_t dl_id, const void *dl_buf, uint32_t dl_len)
{
    if (!wm) return GSP_ERR_INVAL;
    gsp_err_t err = gsp_dl_validate(dl_buf, dl_len);
    if (err != GSP_OK) return err;

    gsp_cache_entry_t *slot = NULL;
    for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
        if (wm->caches[i].used && wm->caches[i].dl_id == dl_id) {
            slot = &wm->caches[i];
            break;
        }
    }
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
            if (!wm->caches[i].used) {
                slot = &wm->caches[i];
                break;
            }
        }
    }
    if (!slot) return GSP_ERR_NOMEM;

    slot->used  = true;
    slot->dl_id = dl_id;
    slot->ver++;
    slot->data  = (const uint8_t *)dl_buf;
    slot->len   = dl_len;
    if (wm->backend && wm->backend->on_cache_dl) {
        wm->backend->on_cache_dl(wm->backend, slot);
    }
    return GSP_OK;
}

gsp_err_t gsp_wm_tex_set(gsp_wm_t *wm, uint16_t tex_id, gsp_tex_fmt_t fmt,
                         uint16_t w, uint16_t h, const void *pixels)
{
    if (!wm || !pixels || w == 0u || h == 0u) return GSP_ERR_INVAL;
    uint32_t bpp = (fmt == GSP_TEX_ARGB8888) ? 4u : (fmt == GSP_TEX_A8) ? 1u : 0u;
    if (bpp == 0u) return GSP_ERR_INVAL;

    gsp_tex_entry_t *slot = NULL;
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (wm->textures[i].used && wm->textures[i].tex_id == tex_id) {
            slot = &wm->textures[i];
            break;
        }
    }
    if (!slot) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (!wm->textures[i].used) {
                slot = &wm->textures[i];
                break;
            }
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
    if (wm->backend && wm->backend->on_texture) {
        wm->backend->on_texture(wm->backend, slot);
    }
    return GSP_OK;
}

gsp_err_t gsp_wm_font_set(gsp_wm_t *wm, uint16_t font_id, const gsp_font_t *font)
{
    if (!wm || font_id >= GSP_MAX_FONTS) return GSP_ERR_INVAL;
    wm->fonts[font_id] = font;
    return GSP_OK;
}

const gsp_cache_entry_t *gsp_wm_cache_find(const gsp_wm_t *wm, uint16_t dl_id)
{
    if (!wm) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
        if (wm->caches[i].used && wm->caches[i].dl_id == dl_id) return &wm->caches[i];
    }
    return NULL;
}

const gsp_tex_entry_t *gsp_wm_tex_find(const gsp_wm_t *wm, uint16_t tex_id)
{
    if (!wm) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (wm->textures[i].used && wm->textures[i].tex_id == tex_id) return &wm->textures[i];
    }
    return NULL;
}

const gsp_font_t *gsp_wm_font_find(const gsp_wm_t *wm, uint16_t font_id)
{
    if (wm && font_id < GSP_MAX_FONTS && wm->fonts[font_id]) {
        return wm->fonts[font_id];
    }
    return gsp_builtin_font(font_id);
}

const gsp_surface_t *gsp_wm_surface_find(const gsp_wm_t *wm, uint16_t surface_id)
{
    if (!wm) return NULL;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (wm->surfaces[i].used && wm->surfaces[i].surface_id == surface_id) {
            return &wm->surfaces[i];
        }
    }
    return NULL;
}

gsp_err_t gsp_wm_present(gsp_wm_t *wm)
{
    if (!wm || !wm->backend) return GSP_ERR_INVAL;

    uint8_t order[GSP_MAX_SURFACES];
    uint32_t count = 0u;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (wm->surfaces[i].used && wm->surfaces[i].visible) {
            order[count++] = (uint8_t)i;
        }
    }

    /* Stable insertion sort by (z_order, surface_id) — N <= 8 so < 30 cycles. */
    for (uint32_t i = 1; i < count; i++) {
        uint8_t key = order[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const gsp_surface_t *a = &wm->surfaces[order[j]];
            const gsp_surface_t *b = &wm->surfaces[key];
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

    wm->frame_id++;
    gsp_err_t err = GSP_OK;
    if (wm->backend->begin_frame) {
        err = wm->backend->begin_frame(wm->backend, wm, wm->frame_id, wm->clear_col);
        if (err != GSP_OK) return err;
    }

    if (wm->backend->render_surface) {
        for (uint32_t i = 0; i < count; i++) {
            gsp_surface_t *s = &wm->surfaces[order[i]];
            err = wm->backend->render_surface(wm->backend, wm, s);
            if (err != GSP_OK) return err;
        }
    }

    if (wm->backend->end_frame) {
        err = wm->backend->end_frame(wm->backend, wm, wm->frame_id);
        if (err != GSP_OK) return err;
    }

    for (uint32_t i = 0; i < count; i++) {
        wm->surfaces[order[i]].dirty = false;
    }
    return GSP_OK;
}
