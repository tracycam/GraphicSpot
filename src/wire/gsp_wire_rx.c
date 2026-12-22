#include "gsp/wire.h"
#include <string.h>

static void rx_send_nack(gsp_wire_rx_t *rx, gsp_res_kind_t kind, uint16_t res_id)
{
    if (!rx || !rx->nack_fn) return;
    uint8_t pkt[sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_res_nack_t)];
    gsp_pkt_hdr_t hdr;
    hdr.magic       = GSP_WIRE_MAGIC;
    hdr.msg_type    = GSP_MSG_RES_NACK;
    hdr.flags       = 0u;
    hdr.seq         = rx->nack_seq++;
    hdr.payload_len = (uint16_t)sizeof(gsp_msg_res_nack_t);
    hdr.crc16       = 0u;
    hdr.frame_id    = rx->scene.frame_id;

    gsp_msg_res_nack_t body = { (uint8_t)kind, 0u, res_id };
    memcpy(pkt, &hdr, sizeof(hdr));
    memcpy(pkt + sizeof(hdr), &body, sizeof(body));
    uint16_t crc = gsp_crc16_ccitt(pkt, sizeof(pkt));
    memcpy(pkt + 10u, &crc, sizeof(crc));

    rx->nack_fn(rx->nack_user, pkt, sizeof(pkt));
    rx->nacks_sent++;
}

/* Reuse canonical gsp_dl_iter_t to scan missing OP_CALL / OP_BLIT resources. */
static void rx_check_missing_refs(gsp_wire_rx_t *rx, const uint8_t *dl, uint32_t dl_len)
{
    if (!rx->nack_fn) return;
    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl, dl_len);
    while (gsp_dl_iter_next(&it, &cmd) > 0) {
        if (cmd.hdr.op == GSP_OP_CALL) {
            if (!gsp_cache_find(&rx->scene, cmd.u.call.dl_id)) {
                rx_send_nack(rx, GSP_RES_CACHE_DL, cmd.u.call.dl_id);
            }
        } else if (cmd.hdr.op == GSP_OP_BLIT) {
            if (!gsp_tex_find(&rx->scene, cmd.u.blit.base.tex_id)) {
                rx_send_nack(rx, GSP_RES_TEX, cmd.u.blit.base.tex_id);
            }
        }
    }
}

static gsp_rx_slot_t *find_slot(gsp_rx_slot_t *slots, uint8_t cap, uint16_t id, bool alloc)
{
    for (uint8_t i = 0; i < cap; i++) {
        if (slots[i].in_use && slots[i].id == id) return &slots[i];
    }
    if (!alloc) return NULL;
    for (uint8_t i = 0; i < cap; i++) {
        if (!slots[i].in_use && slots[i].buf && slots[i].cap > 0u) {
            slots[i].in_use   = true;
            slots[i].id       = id;
            slots[i].complete = false;
            return &slots[i];
        }
    }
    return NULL;
}

gsp_err_t gsp_wire_rx_init(gsp_wire_rx_t *rx, gsp_driver_t *render_drv,
                           const gsp_rx_cfg_t *cfg,
                           gsp_wire_write_fn nack_fn, void *nack_user)
{
    if (!rx || !cfg || !cfg->arena || cfg->arena_size < 1024u) return GSP_ERR_INVAL;
    memset(rx, 0, sizeof(*rx));
    gsp_scene_init(&rx->scene, 512u, 288u, render_drv);
    rx->nack_fn   = nack_fn;
    rx->nack_user = nack_user;

    uint8_t ns = cfg->max_surfs  ? cfg->max_surfs  : 4u;
    uint8_t nc = cfg->max_caches ? cfg->max_caches : 4u;
    uint8_t nt = cfg->max_texs   ? cfg->max_texs   : 4u;
    if (ns > GSP_MAX_SURFACES)  ns = (uint8_t)GSP_MAX_SURFACES;
    if (nc > GSP_MAX_CACHE_DLS) nc = (uint8_t)GSP_MAX_CACHE_DLS;
    if (nt > GSP_MAX_TEXTURES)  nt = (uint8_t)GSP_MAX_TEXTURES;

    uint32_t dl_cap  = cfg->dl_slot_cap;
    uint32_t tex_cap = cfg->tex_slot_cap;
    if (dl_cap == 0u || tex_cap == 0u) {
        /* Carve arena proportionally: 1 share per DL slot, 2 shares per texture slot */
        uint32_t shares = (uint32_t)ns + (uint32_t)nc + 2u * (uint32_t)nt;
        uint32_t unit   = (cfg->arena_size / shares) & ~3u;
        if (dl_cap  == 0u) dl_cap  = unit;
        if (tex_cap == 0u) tex_cap = unit * 2u;
    }
    dl_cap  &= ~3u;
    tex_cap &= ~3u;

    uint32_t need = (uint32_t)(ns + nc) * dl_cap + (uint32_t)nt * tex_cap;
    if (dl_cap < 64u || need > cfg->arena_size) return GSP_ERR_NOMEM;

    uint8_t *cursor = cfg->arena;
    rx->surf_cap  = ns;
    rx->cache_cap = nc;
    rx->tex_cap   = nt;

    for (uint8_t i = 0; i < ns; i++) {
        rx->surf_slots[i].buf = cursor;
        rx->surf_slots[i].cap = dl_cap;
        cursor += dl_cap;
    }
    for (uint8_t i = 0; i < nc; i++) {
        rx->cache_slots[i].buf = cursor;
        rx->cache_slots[i].cap = dl_cap;
        cursor += dl_cap;
    }
    for (uint8_t i = 0; i < nt; i++) {
        rx->tex_slots[i].buf = cursor;
        rx->tex_slots[i].cap = tex_cap;
        cursor += tex_cap;
    }
    return GSP_OK;
}

static bool rx_append_chunk(gsp_rx_slot_t *slot, uint16_t ver, uint32_t total_len,
                            uint32_t offset, const uint8_t *data, uint32_t chunk_len)
{
    if (total_len > slot->cap || offset + chunk_len > total_len) return false;
    if (offset == 0u) {
        slot->ver       = ver;
        slot->total_len = total_len;
        slot->recv_len  = 0u;
        slot->complete  = false;
    } else if (slot->ver != ver || slot->total_len != total_len || offset != slot->recv_len) {
        return false;
    }
    if (chunk_len > 0u) {
        memcpy(slot->buf + offset, data, chunk_len);
        slot->recv_len += chunk_len;
    }
    return (slot->recv_len == slot->total_len);
}

gsp_err_t gsp_wire_rx_feed_pkt(gsp_wire_rx_t *rx, const uint8_t *pkt, uint32_t len,
                               bool *out_frame_ready)
{
    if (out_frame_ready) *out_frame_ready = false;
    if (!rx || !pkt || len < sizeof(gsp_pkt_hdr_t)) return GSP_ERR_INVAL;

    gsp_pkt_hdr_t hdr;
    memcpy(&hdr, pkt, sizeof(hdr));
    if (hdr.magic != GSP_WIRE_MAGIC) {
        rx->pkts_bad_magic++;
        return GSP_ERR_CORRUPT;
    }
    if ((uint32_t)sizeof(gsp_pkt_hdr_t) + hdr.payload_len > len) {
        rx->pkts_bad_crc++;
        return GSP_ERR_CORRUPT;
    }

    uint8_t hzero[sizeof(gsp_pkt_hdr_t)];
    memcpy(hzero, pkt, sizeof(hzero));
    hzero[10] = 0u;
    hzero[11] = 0u;
    uint16_t crc = gsp_crc16_update(0xFFFFu, hzero, sizeof(hzero));
    crc = gsp_crc16_update(crc, pkt + sizeof(gsp_pkt_hdr_t), hdr.payload_len);
    if (crc != hdr.crc16) {
        rx->pkts_bad_crc++;
        return GSP_ERR_CRC;
    }

    rx->pkts_ok++;
    const uint8_t *payload = pkt + sizeof(gsp_pkt_hdr_t);
    uint32_t plen = hdr.payload_len;

    switch (hdr.msg_type) {
    case GSP_MSG_SURFACE_CFG: {
        if (plen < sizeof(gsp_msg_surface_cfg_t)) return GSP_ERR_CORRUPT;
        gsp_msg_surface_cfg_t cfg;
        memcpy(&cfg, payload, sizeof(cfg));
        if (cfg.logical_w > 0u && cfg.logical_h > 0u) {
            rx->scene.canvas_w = cfg.logical_w;
            rx->scene.canvas_h = cfg.logical_h;
        }
        gsp_rect_t b = { cfg.x, cfg.y, cfg.w, cfg.h };
        gsp_err_t err = gsp_surface_create(&rx->scene, cfg.surface_id, cfg.z_order, b);
        if (err == GSP_OK) {
            gsp_surface_set_visible(&rx->scene, cfg.surface_id, cfg.visible != 0u);
        }
        return err;
    }

    case GSP_MSG_SURFACE_DL: {
        if (plen < sizeof(gsp_msg_surface_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_surface_dl_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);

        if (!gsp_surface_find(&rx->scene, m.surface_id)) {
            gsp_rect_t full = { 0, 0, (int16_t)rx->scene.canvas_w, (int16_t)rx->scene.canvas_h };
            gsp_surface_create(&rx->scene, m.surface_id, (int16_t)m.surface_id, full);
            rx_send_nack(rx, GSP_RES_SURFACE_CFG, m.surface_id);
        }

        gsp_rx_slot_t *slot = find_slot(rx->surf_slots, rx->surf_cap, m.surface_id, true);
        if (!slot) return GSP_ERR_NOMEM;
        if (m.total_len > slot->cap) return GSP_ERR_OVERFLOW;

        if (rx_append_chunk(slot, m.gen, m.total_len, m.offset, payload + sizeof(m), clen)) {
            gsp_err_t err = gsp_surface_submit(&rx->scene, m.surface_id, slot->buf, slot->total_len);
            if (err != GSP_OK) return err;
            slot->complete = true;
            rx_check_missing_refs(rx, slot->buf, slot->total_len);
        }
        return GSP_OK;
    }

    case GSP_MSG_CACHE_DL: {
        if (plen < sizeof(gsp_msg_cache_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_cache_dl_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);

        gsp_rx_slot_t *slot = find_slot(rx->cache_slots, rx->cache_cap, m.dl_id, true);
        if (!slot) return GSP_ERR_NOMEM;
        if (m.total_len > slot->cap) return GSP_ERR_OVERFLOW;

        if (rx_append_chunk(slot, m.ver, m.total_len, m.offset, payload + sizeof(m), clen)) {
            gsp_err_t err = gsp_cache_set(&rx->scene, m.dl_id, slot->buf, slot->total_len);
            if (err != GSP_OK) return err;
            slot->complete = true;
            rx_check_missing_refs(rx, slot->buf, slot->total_len);
        }
        return GSP_OK;
    }

    case GSP_MSG_TEX_DEF: {
        if (plen < sizeof(gsp_msg_tex_def_t)) return GSP_ERR_CORRUPT;
        gsp_msg_tex_def_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);

        gsp_rx_slot_t *slot = find_slot(rx->tex_slots, rx->tex_cap, m.tex_id, true);
        if (!slot) return GSP_ERR_NOMEM;
        if (m.total_len > slot->cap) return GSP_ERR_OVERFLOW;

        if (m.offset == 0u) {
            slot->w   = m.w;
            slot->h   = m.h;
            slot->fmt = m.fmt;
        }
        if (rx_append_chunk(slot, m.ver, m.total_len, m.offset, payload + sizeof(m), clen)) {
            gsp_err_t err = gsp_tex_set(&rx->scene, m.tex_id, (gsp_tex_fmt_t)slot->fmt,
                                        slot->w, slot->h, slot->buf);
            if (err != GSP_OK) return err;
            slot->complete = true;
        }
        return GSP_OK;
    }

    case GSP_MSG_FRAME_SYNC: {
        if (plen < sizeof(gsp_msg_frame_sync_t)) return GSP_ERR_CORRUPT;
        gsp_msg_frame_sync_t sync;
        memcpy(&sync, payload, sizeof(sync));
        if (sync.canvas_w > 0u && sync.canvas_h > 0u) {
            rx->scene.canvas_w = sync.canvas_w;
            rx->scene.canvas_h = sync.canvas_h;
        }
        rx->scene.clear_col = sync.clear_col;

        /* Verify every visible surface's generation matches -> detect dropped SURFACE_DL! */
        uint32_t need = sizeof(sync) + (uint32_t)sync.surface_count * sizeof(gsp_surf_gen_t);
        if (rx->nack_fn && plen >= need) {
            for (uint16_t i = 0; i < sync.surface_count; i++) {
                gsp_surf_gen_t sg;
                memcpy(&sg, payload + sizeof(sync) + (uint32_t)i * sizeof(sg), sizeof(sg));
                gsp_rx_slot_t *slot = find_slot(rx->surf_slots, rx->surf_cap, sg.surface_id, false);
                if (!slot || !slot->complete || slot->ver != sg.gen) {
                    rx_send_nack(rx, GSP_RES_SURFACE_DL, sg.surface_id);
                }
            }
        }

        gsp_err_t err = gsp_scene_present(&rx->scene);
        if (err == GSP_OK) {
            rx->frames_presented++;
            if (out_frame_ready) *out_frame_ready = true;
        }
        return err;
    }

    default:
        return GSP_OK;
    }
}
