#include "gsp/wire.h"
#include <string.h>

#define GSP_TX_MAX_PKT  1472u /* Standard Ethernet UDP safe payload */

static gsp_err_t send_pkt(gsp_wire_tx_t *tx, uint8_t msg_type, uint8_t flags,
                          uint32_t frame_id,
                          const void *sub_hdr, uint32_t sub_len,
                          const void *data, uint32_t data_len)
{
    if (!tx || !tx->write_fn) return GSP_ERR_INVAL;
    uint32_t payload_len = sub_len + data_len;
    uint32_t total_len   = sizeof(gsp_pkt_hdr_t) + payload_len;
    if (total_len > tx->mtu || total_len > GSP_TX_MAX_PKT) return GSP_ERR_OVERFLOW;

    uint8_t pkt[GSP_TX_MAX_PKT];
    gsp_pkt_hdr_t hdr;
    hdr.magic       = GSP_WIRE_MAGIC;
    hdr.msg_type    = msg_type;
    hdr.flags       = flags;
    hdr.seq         = tx->seq++;
    hdr.payload_len = (uint16_t)payload_len;
    hdr.crc16       = 0u;
    hdr.frame_id    = frame_id;

    memcpy(pkt, &hdr, sizeof(hdr));
    if (sub_len > 0u)  memcpy(pkt + sizeof(hdr), sub_hdr, sub_len);
    if (data_len > 0u) memcpy(pkt + sizeof(hdr) + sub_len, data, data_len);

    uint16_t crc = gsp_crc16_ccitt(pkt, total_len);
    memcpy(pkt + 10u, &crc, sizeof(crc));

    int32_t w = tx->write_fn(tx->write_user, pkt, total_len);
    if (w < 0 || (uint32_t)w != total_len) return GSP_ERR_IO;

    tx->last_frame_bytes += total_len;
    tx->last_frame_pkts++;
    tx->total_bytes += total_len;
    tx->total_pkts++;
    return GSP_OK;
}

static gsp_err_t send_surface_cfg(gsp_wire_tx_t *tx, const gsp_scene_t *sc,
                                  const gsp_surface_t *s, uint32_t frame_id, uint8_t flags)
{
    gsp_msg_surface_cfg_t cfg;
    cfg.surface_id = s->surface_id;
    cfg.z_order    = s->z_order;
    cfg.visible    = s->visible ? 1u : 0u;
    cfg.rsv[0] = cfg.rsv[1] = cfg.rsv[2] = 0u;
    cfg.x          = s->bounds.x;
    cfg.y          = s->bounds.y;
    cfg.w          = s->bounds.w;
    cfg.h          = s->bounds.h;
    cfg.logical_w  = sc ? sc->canvas_w : 0u;
    cfg.logical_h  = sc ? sc->canvas_h : 0u;
    return send_pkt(tx, GSP_MSG_SURFACE_CFG, flags, frame_id, &cfg, sizeof(cfg), NULL, 0u);
}

static gsp_err_t send_cache_dl(gsp_wire_tx_t *tx, const gsp_cache_entry_t *c,
                               uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = (tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_cache_dl_t)) & ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    uint32_t off = 0u;
    do {
        uint32_t rem = c->len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_cache_dl_t m = { c->dl_id, c->ver, c->len, off };
        gsp_err_t err = send_pkt(tx, GSP_MSG_CACHE_DL, flags, frame_id, &m, sizeof(m),
                                 (c->data && n > 0u) ? (c->data + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < c->len);
    return GSP_OK;
}

static gsp_err_t send_texture(gsp_wire_tx_t *tx, const gsp_tex_entry_t *tex,
                              uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = (tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_tex_def_t)) & ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    const uint8_t *px = (const uint8_t *)tex->pixels;
    uint32_t off = 0u;
    do {
        uint32_t rem = tex->byte_len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_tex_def_t m = { tex->tex_id, tex->ver, tex->fmt, 0u, tex->w, tex->h, 0u, tex->byte_len, off };
        gsp_err_t err = send_pkt(tx, GSP_MSG_TEX_DEF, flags, frame_id, &m, sizeof(m),
                                 (px && n > 0u) ? (px + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < tex->byte_len);
    return GSP_OK;
}

static gsp_err_t send_surface_dl(gsp_wire_tx_t *tx, const gsp_surface_t *s,
                                 uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = (tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_surface_dl_t)) & ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    uint32_t off = 0u;
    do {
        uint32_t rem = s->dl_len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_surface_dl_t m = { s->surface_id, s->gen, s->dl_len, off };
        gsp_err_t err = send_pkt(tx, GSP_MSG_SURFACE_DL, flags, frame_id, &m, sizeof(m),
                                 (s->dl_data && n > 0u) ? (s->dl_data + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < s->dl_len);
    return GSP_OK;
}

static void send_carousel_step(gsp_wire_tx_t *tx, const gsp_scene_t *sc, uint32_t frame_id)
{
    uint32_t total = GSP_MAX_SURFACES + GSP_MAX_CACHE_DLS + GSP_MAX_TEXTURES;
    for (uint32_t tries = 0; tries < total; tries++) {
        uint32_t idx = (tx->carousel_cursor++) % total;
        if (idx < GSP_MAX_SURFACES) {
            if (sc->surfaces[idx].used) {
                send_surface_cfg(tx, sc, &sc->surfaces[idx], frame_id, 0u);
                return;
            }
        } else if (idx < GSP_MAX_SURFACES + GSP_MAX_CACHE_DLS) {
            uint32_t ci = idx - GSP_MAX_SURFACES;
            if (sc->caches[ci].used) {
                send_cache_dl(tx, &sc->caches[ci], frame_id, 0u);
                return;
            }
        } else {
            uint32_t ti = idx - GSP_MAX_SURFACES - GSP_MAX_CACHE_DLS;
            if (sc->textures[ti].used) {
                send_texture(tx, &sc->textures[ti], frame_id, 0u);
                return;
            }
        }
    }
}

static gsp_err_t tx_begin_frame(gsp_driver_t *drv, const gsp_scene_t *sc,
                                uint32_t frame_id, const gsp_rect_t *dirty_rect)
{
    (void)dirty_rect;
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    tx->last_frame_bytes = 0u;
    tx->last_frame_pkts  = 0u;

    if (tx->keyframe_pending) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (sc->textures[i].used) {
                gsp_err_t err = send_texture(tx, &sc->textures[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
        for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
            if (sc->caches[i].used) {
                gsp_err_t err = send_cache_dl(tx, &sc->caches[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
        for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
            if (sc->surfaces[i].used) {
                gsp_err_t err = send_surface_cfg(tx, sc, &sc->surfaces[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
    } else if (tx->carousel_period > 0u && (frame_id % tx->carousel_period) == 0u) {
        send_carousel_step(tx, sc, frame_id);
    }
    return GSP_OK;
}

static gsp_err_t tx_render_surface(gsp_driver_t *drv, const gsp_scene_t *sc,
                                   const gsp_surface_t *surf, const gsp_rect_t *dirty_rect)
{
    (void)dirty_rect;
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    if (tx->only_dirty_surfaces && !surf->dirty && !tx->keyframe_pending) {
        return GSP_OK;
    }
    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;
    return send_surface_dl(tx, surf, sc->frame_id, flags);
}

static gsp_err_t tx_end_frame(gsp_driver_t *drv, const gsp_scene_t *sc, uint32_t frame_id)
{
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    gsp_surf_gen_t gens[GSP_MAX_SURFACES];
    uint16_t vis = 0u;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (sc->surfaces[i].used && sc->surfaces[i].visible) {
            gens[vis].surface_id = sc->surfaces[i].surface_id;
            gens[vis].gen        = sc->surfaces[i].gen;
            vis++;
        }
    }

    gsp_msg_frame_sync_t sync = { sc->canvas_w, sc->canvas_h, sc->clear_col, vis, 0u };
    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;
    tx->keyframe_pending = false;
    return send_pkt(tx, GSP_MSG_FRAME_SYNC, flags, frame_id,
                    &sync, sizeof(sync), gens, (uint32_t)vis * sizeof(gsp_surf_gen_t));
}

static void tx_on_resource(gsp_driver_t *drv, const gsp_scene_t *sc,
                           gsp_res_kind_t kind, uint16_t id)
{
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    if (tx->keyframe_pending) return;

    if (kind == GSP_RES_CACHE_DL) {
        const gsp_cache_entry_t *c = gsp_cache_find(sc, id);
        if (c) send_cache_dl(tx, c, sc->frame_id, 0u);
    } else if (kind == GSP_RES_TEX) {
        const gsp_tex_entry_t *t = gsp_tex_find(sc, id);
        if (t) send_texture(tx, t, sc->frame_id, 0u);
    } else if (kind == GSP_RES_SURFACE_CFG) {
        const gsp_surface_t *s = gsp_surface_find(sc, id);
        if (s) send_surface_cfg(tx, sc, s, sc->frame_id, 0u);
    }
}

void gsp_wire_tx_init(gsp_wire_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                      uint16_t mtu)
{
    if (!tx) return;
    if (mtu == 0u || mtu > GSP_TX_MAX_PKT) mtu = 1400u;
    if (mtu < 64u) mtu = 64u;

    memset(tx, 0, sizeof(*tx));
    tx->write_fn            = write_fn;
    tx->write_user          = write_user;
    tx->mtu                 = mtu;
    tx->carousel_period     = 25u;
    tx->keyframe_pending    = true;
    tx->only_dirty_surfaces = true;

    tx->base.user           = tx;
    tx->base.begin_frame    = tx_begin_frame;
    tx->base.render_surface = tx_render_surface;
    tx->base.end_frame      = tx_end_frame;
    tx->base.on_resource    = tx_on_resource;
}

void gsp_wire_tx_request_keyframe(gsp_wire_tx_t *tx)
{
    if (tx) tx->keyframe_pending = true;
}

gsp_err_t gsp_wire_tx_handle_nack(gsp_wire_tx_t *tx, const gsp_scene_t *sc,
                                  const uint8_t *pkt, uint32_t len)
{
    if (!tx || !sc || !pkt || len < sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_res_nack_t)) {
        return GSP_ERR_INVAL;
    }
    gsp_pkt_hdr_t hdr;
    memcpy(&hdr, pkt, sizeof(hdr));
    if (hdr.magic != GSP_WIRE_MAGIC || hdr.msg_type != GSP_MSG_RES_NACK ||
        hdr.payload_len != sizeof(gsp_msg_res_nack_t)) {
        return GSP_ERR_CORRUPT;
    }

    uint8_t hzero[sizeof(gsp_pkt_hdr_t)];
    memcpy(hzero, pkt, sizeof(hzero));
    hzero[10] = 0u;
    hzero[11] = 0u;
    uint16_t crc = gsp_crc16_update(0xFFFFu, hzero, sizeof(hzero));
    crc = gsp_crc16_update(crc, pkt + sizeof(hdr), hdr.payload_len);
    if (crc != hdr.crc16) return GSP_ERR_CRC;

    gsp_msg_res_nack_t nack;
    memcpy(&nack, pkt + sizeof(hdr), sizeof(nack));

    switch (nack.res_kind) {
    case GSP_RES_CACHE_DL: {
        const gsp_cache_entry_t *c = gsp_cache_find(sc, nack.res_id);
        return c ? send_cache_dl(tx, c, sc->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    case GSP_RES_TEX: {
        const gsp_tex_entry_t *t = gsp_tex_find(sc, nack.res_id);
        return t ? send_texture(tx, t, sc->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    case GSP_RES_SURFACE_CFG: {
        const gsp_surface_t *s = gsp_surface_find(sc, nack.res_id);
        return s ? send_surface_cfg(tx, sc, s, sc->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    case GSP_RES_SURFACE_DL: {
        const gsp_surface_t *s = gsp_surface_find(sc, nack.res_id);
        return s ? send_surface_dl(tx, s, sc->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    default:
        return GSP_ERR_INVAL;
    }
}
