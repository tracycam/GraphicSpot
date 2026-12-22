#include "gsp/wire.h"
#include <stddef.h>
#include <string.h>

static gsp_err_t send_pkt(gsp_wire_tx_t *tx, uint8_t msg_type, uint8_t flags,
                          uint32_t epoch,
                          const void *sub_hdr, uint32_t sub_len,
                          const void *data, uint32_t data_len)
{
    if (!tx || !tx->write_fn || !tx->pkt_buf) return GSP_ERR_INVAL;
    uint32_t payload_len = sub_len + data_len;
    uint32_t total_len   = (uint32_t)sizeof(gsp_pkt_hdr_t) + payload_len;
    if (total_len > tx->mtu) return GSP_ERR_OVERFLOW;

    gsp_pkt_hdr_t hdr;
    hdr.magic       = GSP_WIRE_MAGIC;
    hdr.msg_type    = msg_type;
    hdr.flags       = flags;
    hdr.payload_len = (uint16_t)payload_len;
    hdr.epoch       = epoch;
    hdr.crc16       = 0u;
    hdr.rsv         = 0u;

    uint8_t *pkt = tx->pkt_buf; /* caller-owned packet buffer: 0 B on stack */
    memcpy(pkt, &hdr, sizeof(hdr));
    if (sub_len > 0u)  memcpy(pkt + sizeof(hdr), sub_hdr, sub_len);
    if (data_len > 0u) memcpy(pkt + sizeof(hdr) + sub_len, data, data_len);

    uint16_t crc = gsp_crc16_ccitt(pkt, total_len);
    memcpy(pkt + offsetof(gsp_pkt_hdr_t, crc16), &crc, sizeof(crc));

    int32_t w = tx->write_fn(tx->write_user, pkt, total_len);
    if (w < 0 || (uint32_t)w != total_len) return GSP_ERR_IO;

    tx->last_frame_bytes += total_len;
    tx->last_frame_pkts++;
    tx->total_bytes += total_len;
    tx->total_pkts++;
    return GSP_OK;
}

static gsp_err_t send_obj_raw(gsp_wire_tx_t *tx, uint32_t epoch,
                              uint8_t kind, uint8_t fmt, uint16_t id, uint32_t ver,
                              uint16_t w, uint16_t h,
                              const uint8_t *data, uint32_t total_len,
                              uint32_t start_off, uint8_t flags)
{
    uint32_t hdr_tot   = (uint32_t)sizeof(gsp_pkt_hdr_t) + (uint32_t)sizeof(gsp_msg_obj_t);
    if (tx->mtu <= hdr_tot) return GSP_ERR_INVAL;
    uint32_t max_chunk = (tx->mtu - hdr_tot) & ~3u;
    if (max_chunk < 4u) return GSP_ERR_INVAL;

    uint32_t off = (start_off < total_len && (start_off & 3u) == 0u) ? start_off : 0u;
    do {
        uint32_t rem = total_len - off;
        uint32_t n   = (rem > max_chunk) ? max_chunk : rem;
        gsp_msg_obj_t m;
        m.kind      = kind;
        m.fmt       = fmt;
        m.id        = id;
        m.ver       = ver;
        m.w         = w;
        m.h         = h;
        m.total_len = total_len;
        m.offset    = off;
        gsp_err_t err = send_pkt(tx, GSP_MSG_OBJ, flags, epoch, &m, sizeof(m),
                                 (data && n > 0u) ? (data + off) : NULL, n);
        if (err != GSP_OK) return err;
        off += n;
    } while (off < total_len);
    return GSP_OK;
}

static gsp_err_t send_obj_by_ref(gsp_wire_tx_t *tx, const gsp_scene_t *sc, uint32_t epoch,
                                 uint8_t kind, uint16_t id, uint32_t start_off, uint8_t flags)
{
    if (kind == GSP_OBJ_DL) {
        const gsp_dl_obj_t *dl = gsp_dl_find(sc, id);
        if (!dl || dl->ver == 0u || dl->modified) return GSP_ERR_NOTFOUND;
        return send_obj_raw(tx, epoch, GSP_OBJ_DL, 0u, dl->id, dl->ver, 0u, 0u,
                            dl->data, dl->len, start_off, flags);
    }
    if (kind == GSP_OBJ_TEX) {
        const gsp_tex_obj_t *tex = gsp_tex_find(sc, id);
        if (!tex || tex->ver == 0u || tex->modified) return GSP_ERR_NOTFOUND;
        return send_obj_raw(tx, epoch, GSP_OBJ_TEX, tex->fmt, tex->id, tex->ver,
                            tex->w, tex->h, (const uint8_t *)tex->pixels,
                            tex->byte_len, start_off, flags);
    }
    return GSP_ERR_INVAL;
}

static gsp_err_t send_commit_snap(gsp_wire_tx_t *tx, const gsp_snapshot_t *snap, uint8_t flags)
{
    if (!tx || !tx->write_fn || !tx->pkt_buf || !snap) return GSP_ERR_INVAL;
    uint32_t layers_bytes = (uint32_t)snap->layer_count * (uint32_t)sizeof(gsp_commit_layer_t);
    uint32_t refs_bytes   = (uint32_t)snap->ref_count   * (uint32_t)sizeof(gsp_obj_ref_t);
    uint32_t payload_len  = (uint32_t)sizeof(gsp_msg_commit_t) + layers_bytes + refs_bytes;
    uint32_t total_len    = (uint32_t)sizeof(gsp_pkt_hdr_t) + payload_len;
    if (total_len > tx->mtu) return GSP_ERR_OVERFLOW;

    uint8_t *pkt = tx->pkt_buf;
    gsp_pkt_hdr_t hdr;
    hdr.magic       = GSP_WIRE_MAGIC;
    hdr.msg_type    = GSP_MSG_COMMIT;
    hdr.flags       = flags;
    hdr.payload_len = (uint16_t)payload_len;
    hdr.epoch       = snap->epoch;
    hdr.crc16       = 0u;
    hdr.rsv         = 0u;

    gsp_msg_commit_t body;
    body.frame_id    = snap->frame_id;
    body.canvas_w    = snap->canvas_w;
    body.canvas_h    = snap->canvas_h;
    body.clear_col   = snap->clear_col;
    body.layer_count = snap->layer_count;
    body.ref_count   = snap->ref_count;

    uint8_t *p = pkt;
    memcpy(p, &hdr, sizeof(hdr));   p += sizeof(hdr);
    memcpy(p, &body, sizeof(body)); p += sizeof(body);

    for (uint16_t i = 0; i < snap->layer_count; i++) {
        gsp_commit_layer_t cl;
        cl.layer_id = snap->layers[i].layer_id;
        cl.dl_id    = snap->layers[i].dl_id;
        cl.z_order  = snap->layers[i].z_order;
        cl.rsv      = 0u;
        cl.x        = snap->layers[i].bounds.x;
        cl.y        = snap->layers[i].bounds.y;
        cl.w        = snap->layers[i].bounds.w;
        cl.h        = snap->layers[i].bounds.h;
        memcpy(p, &cl, sizeof(cl));
        p += sizeof(cl);
    }
    if (refs_bytes > 0u) {
        memcpy(p, snap->refs, refs_bytes);
    }

    uint16_t crc = gsp_crc16_ccitt(pkt, total_len);
    memcpy(pkt + offsetof(gsp_pkt_hdr_t, crc16), &crc, sizeof(crc));

    int32_t w = tx->write_fn(tx->write_user, pkt, total_len);
    if (w < 0 || (uint32_t)w != total_len) return GSP_ERR_IO;

    tx->last_frame_bytes += total_len;
    tx->last_frame_pkts++;
    tx->total_bytes += total_len;
    tx->total_pkts++;
    return GSP_OK;
}

static gsp_err_t tx_begin_frame(gsp_driver_t *drv, const gsp_scene_t *sc,
                                const gsp_snapshot_t *snap)
{
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    tx->last_frame_bytes = 0u;
    tx->last_frame_pkts  = 0u;

    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;
    for (uint16_t i = 0; i < snap->ref_count; i++) {
        const gsp_obj_ref_t *r = &snap->refs[i];
        if (tx->keyframe_pending || r->ver == snap->frame_id) {
            gsp_err_t err = send_obj_by_ref(tx, sc, snap->epoch, r->kind, r->id, 0u, flags);
            if (err != GSP_OK) return err;
        }
    }

    /* Unidirectional self-healing carousel: periodically re-send 1 unchanged active object. */
    if (!tx->keyframe_pending && tx->carousel_period > 0u &&
        (snap->frame_id % tx->carousel_period) == 0u && snap->ref_count > 0u) {
        for (uint16_t tries = 0; tries < snap->ref_count; tries++) {
            uint16_t idx = (uint16_t)((tx->carousel_cursor++) % snap->ref_count);
            const gsp_obj_ref_t *r = &snap->refs[idx];
            if (r->ver < snap->frame_id) {
                gsp_err_t err = send_obj_by_ref(tx, sc, snap->epoch, r->kind, r->id, 0u, 0u);
                if (err != GSP_OK) return err;
                break;
            }
        }
    }
    return GSP_OK;
}

static gsp_err_t tx_end_frame(gsp_driver_t *drv, const gsp_scene_t *sc,
                              const gsp_snapshot_t *snap)
{
    (void)sc;
    gsp_wire_tx_t *tx = (gsp_wire_tx_t *)drv->user;
    uint8_t flags = tx->keyframe_pending ? GSP_PKT_FLAG_KEYFRAME : 0u;

    tx->last_snap            = *snap;
    tx->last_snap.dirty_rect = NULL;
    tx->has_last_snap        = true;
    tx->keyframe_pending     = false;

    return send_commit_snap(tx, &tx->last_snap, flags);
}

gsp_err_t gsp_wire_tx_init(gsp_wire_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                           uint8_t *pkt_buf, uint16_t pkt_cap)
{
    if (!tx || !write_fn || !pkt_buf || pkt_cap < 64u) return GSP_ERR_INVAL;

    memset(tx, 0, sizeof(*tx));
    tx->write_fn         = write_fn;
    tx->write_user       = write_user;
    tx->pkt_buf          = pkt_buf;
    tx->mtu              = pkt_cap;
    tx->carousel_period  = 25u;
    tx->keyframe_pending = true;

    tx->base.user        = tx;
    tx->base.begin_frame = tx_begin_frame;
    tx->base.end_frame   = tx_end_frame;
    return GSP_OK;
}

void gsp_wire_tx_request_keyframe(gsp_wire_tx_t *tx)
{
    if (tx) tx->keyframe_pending = true;
}

gsp_err_t gsp_wire_tx_send_heartbeat(gsp_wire_tx_t *tx)
{
    if (!tx) return GSP_ERR_INVAL;
    if (!tx->has_last_snap) return GSP_ERR_NOTFOUND;
    return send_commit_snap(tx, &tx->last_snap, 0u);
}

gsp_err_t gsp_wire_tx_handle_nack(gsp_wire_tx_t *tx, const gsp_scene_t *sc,
                                  const uint8_t *pkt, uint32_t len)
{
    if (!tx || !sc || !pkt || len < sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_nack_t)) {
        return GSP_ERR_INVAL;
    }

    gsp_pkt_hdr_t hdr;
    memcpy(&hdr, pkt, sizeof(hdr));
    if (hdr.magic != GSP_WIRE_MAGIC || hdr.msg_type != GSP_MSG_NACK ||
        hdr.payload_len != sizeof(gsp_msg_nack_t)) {
        return GSP_ERR_CORRUPT;
    }

    uint8_t hzero[sizeof(gsp_pkt_hdr_t)];
    memcpy(hzero, pkt, sizeof(hzero));
    hzero[offsetof(gsp_pkt_hdr_t, crc16)]      = 0u;
    hzero[offsetof(gsp_pkt_hdr_t, crc16) + 1u] = 0u;
    uint16_t crc = gsp_crc16_update(0xFFFFu, hzero, sizeof(hzero));
    crc = gsp_crc16_update(crc, pkt + sizeof(hdr), hdr.payload_len);
    if (crc != hdr.crc16) return GSP_ERR_CRC;

    uint32_t cur_epoch = tx->has_last_snap ? tx->last_snap.epoch : sc->epoch;
    if (hdr.epoch != cur_epoch) {
        return tx->has_last_snap ? send_commit_snap(tx, &tx->last_snap, GSP_PKT_FLAG_KEYFRAME) : GSP_OK;
    }

    gsp_msg_nack_t nack;
    memcpy(&nack, pkt + sizeof(hdr), sizeof(nack));

    if (nack.kind == GSP_OBJ_COMMIT) {
        return gsp_wire_tx_send_heartbeat(tx);
    }

    if (nack.kind == GSP_OBJ_DL) {
        const gsp_dl_obj_t *dl = gsp_dl_find(sc, nack.id);
        if (!dl || dl->ver == 0u || dl->modified) {
            return tx->has_last_snap ? send_commit_snap(tx, &tx->last_snap, 0u) : GSP_ERR_NOTFOUND;
        }
        if (dl->ver == nack.want_ver) {
            return send_obj_raw(tx, cur_epoch, GSP_OBJ_DL, 0u, dl->id, dl->ver, 0u, 0u,
                                dl->data, dl->len, nack.resume_off, 0u);
        }
        if (dl->ver > nack.want_ver) {
            gsp_err_t err = send_obj_raw(tx, cur_epoch, GSP_OBJ_DL, 0u, dl->id, dl->ver, 0u, 0u,
                                         dl->data, dl->len, 0u, 0u);
            if (err == GSP_OK && tx->has_last_snap) {
                err = send_commit_snap(tx, &tx->last_snap, 0u);
            }
            return err;
        }
        return GSP_ERR_NOTFOUND;
    }

    if (nack.kind == GSP_OBJ_TEX) {
        const gsp_tex_obj_t *tex = gsp_tex_find(sc, nack.id);
        if (!tex || tex->ver == 0u || tex->modified) {
            return tx->has_last_snap ? send_commit_snap(tx, &tx->last_snap, 0u) : GSP_ERR_NOTFOUND;
        }
        if (tex->ver == nack.want_ver) {
            return send_obj_raw(tx, cur_epoch, GSP_OBJ_TEX, tex->fmt, tex->id, tex->ver,
                                tex->w, tex->h, (const uint8_t *)tex->pixels,
                                tex->byte_len, nack.resume_off, 0u);
        }
        if (tex->ver > nack.want_ver) {
            gsp_err_t err = send_obj_raw(tx, cur_epoch, GSP_OBJ_TEX, tex->fmt, tex->id, tex->ver,
                                         tex->w, tex->h, (const uint8_t *)tex->pixels,
                                         tex->byte_len, 0u, 0u);
            if (err == GSP_OK && tx->has_last_snap) {
                err = send_commit_snap(tx, &tx->last_snap, 0u);
            }
            return err;
        }
        return GSP_ERR_NOTFOUND;
    }

    return GSP_ERR_INVAL;
}
