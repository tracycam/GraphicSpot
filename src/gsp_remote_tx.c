#include "gsp/gsp_remote.h"

#define GSP_TX_MAX_PKT  1472u /* Standard Ethernet UDP safe payload */

static void tx_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static gsp_err_t send_pkt(gsp_remote_tx_t *tx, uint8_t msg_type, uint8_t flags,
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

    tx_memcpy(pkt, &hdr, sizeof(hdr));
    if (sub_len > 0u)  tx_memcpy(pkt + sizeof(hdr), sub_hdr, sub_len);
    if (data_len > 0u) tx_memcpy(pkt + sizeof(hdr) + sub_len, data, data_len);

    uint16_t crc = gsp_crc16_ccitt(pkt, total_len);
    tx_memcpy(pkt + 10u, &crc, sizeof(crc));

    int32_t w = tx->write_fn(tx->write_user, pkt, total_len);
    if (w < 0 || (uint32_t)w != total_len) return GSP_ERR_IO;

    tx->last_frame_bytes += total_len;
    tx->last_frame_pkts++;
    tx->total_bytes += total_len;
    tx->total_pkts++;
    return GSP_OK;
}

static gsp_err_t send_surface_cfg(gsp_remote_tx_t *tx, const gsp_wm_t *wm,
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
    cfg.logical_w  = wm ? wm->canvas_w : 0u;
    cfg.logical_h  = wm ? wm->canvas_h : 0u;
    return send_pkt(tx, GSP_MSG_SURFACE_CFG, flags, frame_id, &cfg, sizeof(cfg), NULL, 0u);
}

static gsp_err_t send_cache_dl(gsp_remote_tx_t *tx, const gsp_cache_entry_t *c,
                               uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_cache_dl_t);
    max_chunk &= ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    uint32_t off = 0u;
    do {
        uint32_t rem = c->len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_cache_dl_t m;
        m.dl_id     = c->dl_id;
        m.ver       = c->ver;
        m.total_len = c->len;
        m.offset    = off;
        gsp_err_t err = send_pkt(tx, GSP_MSG_CACHE_DL, flags, frame_id, &m, sizeof(m),
                                 c->data ? (c->data + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < c->len);
    return GSP_OK;
}

static gsp_err_t send_texture(gsp_remote_tx_t *tx, const gsp_tex_entry_t *tex,
                              uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_tex_def_t);
    max_chunk &= ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    const uint8_t *px = (const uint8_t *)tex->pixels;
    uint32_t off = 0u;
    do {
        uint32_t rem = tex->byte_len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_tex_def_t m;
        m.tex_id    = tex->tex_id;
        m.ver       = tex->ver;
        m.fmt       = tex->fmt;
        m.rsv       = 0u;
        m.w         = tex->w;
        m.h         = tex->h;
        m.pad       = 0u;
        m.total_len = tex->byte_len;
        m.offset    = off;
        gsp_err_t err = send_pkt(tx, GSP_MSG_TEX_DEF, flags, frame_id, &m, sizeof(m),
                                 px ? (px + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < tex->byte_len);
    return GSP_OK;
}

static gsp_err_t send_surface_dl(gsp_remote_tx_t *tx, const gsp_surface_t *s,
                                 uint32_t frame_id, uint8_t flags)
{
    uint32_t max_chunk = tx->mtu - (uint32_t)sizeof(gsp_pkt_hdr_t) - (uint32_t)sizeof(gsp_msg_surface_dl_t);
    max_chunk &= ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    uint32_t off = 0u;
    do {
        uint32_t rem = s->dl_len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_surface_dl_t m;
        m.surface_id = s->surface_id;
        m.gen        = s->gen;
        m.total_len  = s->dl_len;
        m.offset     = off;
        gsp_err_t err = send_pkt(tx, GSP_MSG_SURFACE_DL, flags, frame_id, &m, sizeof(m),
                                 (s->dl_data && n > 0u) ? (s->dl_data + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < s->dl_len);
    return GSP_OK;
}

/* Round-robin 1 static resource per carousel period for unidirectional link self-healing. */
static void send_carousel_step(gsp_remote_tx_t *tx, const gsp_wm_t *wm, uint32_t frame_id)
{
    uint32_t total = GSP_MAX_SURFACES + GSP_MAX_CACHE_DLS + GSP_MAX_TEXTURES;
    for (uint32_t tries = 0; tries < total; tries++) {
        uint32_t idx = (tx->carousel_cursor++) % total;
        if (idx < GSP_MAX_SURFACES) {
            if (wm->surfaces[idx].used) {
                send_surface_cfg(tx, wm, &wm->surfaces[idx], frame_id, 0u);
                return;
            }
        } else if (idx < GSP_MAX_SURFACES + GSP_MAX_CACHE_DLS) {
            uint32_t ci = idx - GSP_MAX_SURFACES;
            if (wm->caches[ci].used) {
                send_cache_dl(tx, &wm->caches[ci], frame_id, 0u);
                return;
            }
        } else {
            uint32_t ti = idx - GSP_MAX_SURFACES - GSP_MAX_CACHE_DLS;
            if (wm->textures[ti].used) {
                send_texture(tx, &wm->textures[ti], frame_id, 0u);
                return;
            }
        }
    }
}

static gsp_err_t tx_begin_frame(gsp_backend_t *be, const gsp_wm_t *wm,
                                uint32_t frame_id, gsp_color_t clear_col)
{
    (void)clear_col;
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    tx->last_frame_bytes = 0u;
    tx->last_frame_pkts  = 0u;

    if (tx->keyframe_pending) {
        for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
            if (wm->textures[i].used) {
                gsp_err_t err = send_texture(tx, &wm->textures[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
        for (uint32_t i = 0; i < GSP_MAX_CACHE_DLS; i++) {
            if (wm->caches[i].used) {
                gsp_err_t err = send_cache_dl(tx, &wm->caches[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
        for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
            if (wm->surfaces[i].used) {
                gsp_err_t err = send_surface_cfg(tx, wm, &wm->surfaces[i], frame_id, GSP_PKT_FLAG_KEYFRAME);
                if (err != GSP_OK) return err;
            }
        }
    } else if (tx->carousel_period > 0u && (frame_id % tx->carousel_period) == 0u) {
        send_carousel_step(tx, wm, frame_id);
    }
    return GSP_OK;
}

static gsp_err_t tx_render_surface(gsp_backend_t *be, const gsp_wm_t *wm,
                                   const gsp_surface_t *surf)
{
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    if (tx->only_dirty_surfaces && !surf->dirty && !tx->keyframe_pending) {
        return GSP_OK;
    }
    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;
    return send_surface_dl(tx, surf, wm->frame_id, flags);
}

static gsp_err_t tx_end_frame(gsp_backend_t *be, const gsp_wm_t *wm, uint32_t frame_id)
{
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    uint16_t vis = 0u;
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (wm->surfaces[i].used && wm->surfaces[i].visible) vis++;
    }
    gsp_msg_frame_sync_t sync;
    sync.canvas_w      = wm->canvas_w;
    sync.canvas_h      = wm->canvas_h;
    sync.clear_col     = wm->clear_col;
    sync.surface_count = vis;
    sync.rsv           = 0u;
    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;
    tx->keyframe_pending = false;
    return send_pkt(tx, GSP_MSG_FRAME_SYNC, flags, frame_id, &sync, sizeof(sync), NULL, 0u);
}

static void tx_on_cache_dl(gsp_backend_t *be, const gsp_cache_entry_t *entry)
{
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    if (!tx->keyframe_pending) {
        send_cache_dl(tx, entry, 0u, 0u);
    }
}

static void tx_on_texture(gsp_backend_t *be, const gsp_tex_entry_t *entry)
{
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    if (!tx->keyframe_pending) {
        send_texture(tx, entry, 0u, 0u);
    }
}

static void tx_on_surface_cfg(gsp_backend_t *be, const gsp_surface_t *surf)
{
    gsp_remote_tx_t *tx = (gsp_remote_tx_t *)be->user;
    if (!tx->keyframe_pending) {
        send_surface_cfg(tx, NULL, surf, 0u, 0u);
    }
}

void gsp_remote_tx_init(gsp_remote_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                        uint16_t mtu)
{
    if (!tx) return;
    if (mtu == 0u || mtu > GSP_TX_MAX_PKT) mtu = 1400u;
    if (mtu < 64u) mtu = 64u;

    tx->write_fn            = write_fn;
    tx->write_user          = write_user;
    tx->mtu                 = mtu;
    tx->seq                 = 0u;
    tx->carousel_period     = 25u; /* unidirectional self-heal every 25 frames (~0.5s @ 50Hz) */
    tx->carousel_cursor     = 0u;
    tx->keyframe_pending    = true;
    tx->only_dirty_surfaces = true;
    tx->last_frame_bytes    = 0u;
    tx->last_frame_pkts     = 0u;
    tx->total_bytes         = 0u;
    tx->total_pkts          = 0u;

    tx->base.user           = tx;
    tx->base.begin_frame    = tx_begin_frame;
    tx->base.render_surface = tx_render_surface;
    tx->base.end_frame      = tx_end_frame;
    tx->base.on_cache_dl    = tx_on_cache_dl;
    tx->base.on_texture     = tx_on_texture;
    tx->base.on_surface_cfg = tx_on_surface_cfg;
}

void gsp_remote_tx_request_keyframe(gsp_remote_tx_t *tx)
{
    if (tx) tx->keyframe_pending = true;
}

gsp_err_t gsp_remote_tx_handle_nack(gsp_remote_tx_t *tx, const gsp_wm_t *wm,
                                    const uint8_t *pkt, uint32_t len)
{
    if (!tx || !wm || !pkt || len < sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_res_nack_t)) {
        return GSP_ERR_INVAL;
    }
    gsp_pkt_hdr_t hdr;
    tx_memcpy(&hdr, pkt, sizeof(hdr));
    if (hdr.magic != GSP_WIRE_MAGIC || hdr.msg_type != GSP_MSG_RES_NACK ||
        hdr.payload_len != sizeof(gsp_msg_res_nack_t)) {
        return GSP_ERR_CORRUPT;
    }

    uint8_t tmp[sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_res_nack_t)];
    tx_memcpy(tmp, pkt, sizeof(tmp));
    tmp[10] = 0u;
    tmp[11] = 0u;
    if (gsp_crc16_ccitt(tmp, sizeof(tmp)) != hdr.crc16) return GSP_ERR_CRC;

    gsp_msg_res_nack_t nack;
    tx_memcpy(&nack, pkt + sizeof(hdr), sizeof(nack));

    if (nack.res_kind == GSP_RES_CACHE_DL) {
        const gsp_cache_entry_t *c = gsp_wm_cache_find(wm, nack.res_id);
        return c ? send_cache_dl(tx, c, wm->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    if (nack.res_kind == GSP_RES_TEX) {
        const gsp_tex_entry_t *t = gsp_wm_tex_find(wm, nack.res_id);
        return t ? send_texture(tx, t, wm->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    if (nack.res_kind == GSP_RES_SURFACE_CFG) {
        const gsp_surface_t *s = gsp_wm_surface_find(wm, nack.res_id);
        return s ? send_surface_cfg(tx, wm, s, wm->frame_id, 0u) : GSP_ERR_NOTFOUND;
    }
    return GSP_ERR_INVAL;
}
