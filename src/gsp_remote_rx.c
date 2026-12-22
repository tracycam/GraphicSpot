#include "gsp/gsp_remote.h"
#include "gsp/gsp_enc.h"

static void rx_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static void rx_zero(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = 0u;
}

static void rx_send_nack(gsp_remote_rx_t *rx, uint8_t kind, uint16_t res_id)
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
    hdr.frame_id    = rx->wm.frame_id;

    gsp_msg_res_nack_t body;
    body.res_kind = kind;
    body.rsv      = 0u;
    body.res_id   = res_id;

    rx_memcpy(pkt, &hdr, sizeof(hdr));
    rx_memcpy(pkt + sizeof(hdr), &body, sizeof(body));
    uint16_t crc = gsp_crc16_ccitt(pkt, sizeof(pkt));
    rx_memcpy(pkt + 10u, &crc, sizeof(crc));

    rx->nack_fn(rx->nack_user, pkt, sizeof(pkt));
    rx->nacks_sent++;
}

/* Inspect validated DL for missing OP_CALL / OP_BLIT resources and emit RES_NACK if needed. */
static void rx_check_missing_refs(gsp_remote_rx_t *rx, const uint8_t *dl, uint32_t dl_len)
{
    if (!rx->nack_fn) return;
    uint32_t off = 0u;
    while (off + sizeof(gsp_cmd_hdr_t) <= dl_len) {
        gsp_cmd_hdr_t hdr;
        rx_memcpy(&hdr, dl + off, sizeof(hdr));
        if (hdr.size < sizeof(gsp_cmd_hdr_t) || off + hdr.size > dl_len) break;
        if (hdr.op == GSP_OP_CALL && hdr.size >= sizeof(gsp_cmd_call_t)) {
            gsp_cmd_call_t c;
            rx_memcpy(&c, dl + off, sizeof(c));
            if (!gsp_wm_cache_find(&rx->wm, c.dl_id)) {
                rx_send_nack(rx, GSP_RES_CACHE_DL, c.dl_id);
            }
        } else if (hdr.op == GSP_OP_BLIT && hdr.size >= sizeof(gsp_cmd_blit_t)) {
            gsp_cmd_blit_t c;
            rx_memcpy(&c, dl + off, sizeof(c));
            if (!gsp_wm_tex_find(&rx->wm, c.tex_id)) {
                rx_send_nack(rx, GSP_RES_TEX, c.tex_id);
            }
        }
        off += hdr.size;
    }
}

static gsp_rx_dl_slot_t *find_or_alloc_dl_slot(gsp_rx_dl_slot_t *slots, uint32_t cap, uint16_t id)
{
    for (uint32_t i = 0; i < cap; i++) {
        if (slots[i].in_use && slots[i].id == id) return &slots[i];
    }
    for (uint32_t i = 0; i < cap; i++) {
        if (!slots[i].in_use) {
            slots[i].in_use = true;
            slots[i].id     = id;
            return &slots[i];
        }
    }
    return NULL;
}

static gsp_rx_tex_slot_t *find_or_alloc_tex_slot(gsp_remote_rx_t *rx, uint16_t tex_id)
{
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (rx->tex_slots[i].in_use && rx->tex_slots[i].id == tex_id) return &rx->tex_slots[i];
    }
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (!rx->tex_slots[i].in_use) {
            rx->tex_slots[i].in_use = true;
            rx->tex_slots[i].id     = tex_id;
            return &rx->tex_slots[i];
        }
    }
    return NULL;
}

static void ensure_surface_exists(gsp_remote_rx_t *rx, uint16_t surface_id)
{
    if (!gsp_wm_surface_find(&rx->wm, surface_id)) {
        gsp_rect_t full = { 0, 0, (int16_t)rx->wm.canvas_w, (int16_t)rx->wm.canvas_h };
        if (gsp_wm_surface_create(&rx->wm, surface_id, (int16_t)surface_id, full) == GSP_OK) {
            rx_send_nack(rx, GSP_RES_SURFACE_CFG, surface_id);
        }
    }
}

void gsp_remote_rx_init(gsp_remote_rx_t *rx, gsp_backend_t *render_backend,
                        gsp_wire_write_fn nack_fn, void *nack_user)
{
    if (!rx) return;
    rx_zero(rx, sizeof(*rx));
    gsp_wm_init(&rx->wm, 512u, 288u, render_backend);
    rx->nack_fn   = nack_fn;
    rx->nack_user = nack_user;
}

gsp_err_t gsp_remote_rx_feed_pkt(gsp_remote_rx_t *rx, const uint8_t *pkt, uint32_t len,
                                 bool *out_frame_ready)
{
    if (out_frame_ready) *out_frame_ready = false;
    if (!rx || !pkt || len < sizeof(gsp_pkt_hdr_t)) return GSP_ERR_INVAL;

    gsp_pkt_hdr_t hdr;
    rx_memcpy(&hdr, pkt, sizeof(hdr));
    if (hdr.magic != GSP_WIRE_MAGIC) {
        rx->pkts_bad_magic++;
        return GSP_ERR_CORRUPT;
    }
    if ((uint32_t)sizeof(gsp_pkt_hdr_t) + hdr.payload_len > len) {
        rx->pkts_bad_crc++;
        return GSP_ERR_CORRUPT;
    }

    /* Verify CRC-16/CCITT with crc16 field zeroed */
    uint16_t crc = 0xFFFFu;
    uint8_t hzero[sizeof(gsp_pkt_hdr_t)];
    rx_memcpy(hzero, pkt, sizeof(hzero));
    hzero[10] = 0u;
    hzero[11] = 0u;

    /* Incremental CRC over header + payload (avoid extra buffer copy) */
    uint8_t full_hdr_and_calc = 0u;
    (void)full_hdr_and_calc;
    {
        static const uint16_t k_nib[16] = {
            0x0000u, 0x1021u, 0x2042u, 0x3063u, 0x4084u, 0x50A5u, 0x60C6u, 0x70E7u,
            0x8108u, 0x9129u, 0xA14Au, 0xB16Bu, 0xC18Cu, 0xD1ADu, 0xE1CEu, 0xF1EFu
        };
        for (uint32_t i = 0; i < sizeof(hzero); i++) {
            uint8_t b = hzero[i];
            crc = (uint16_t)((crc << 4) ^ k_nib[((crc >> 12) ^ (b >> 4)) & 0x0Fu]);
            crc = (uint16_t)((crc << 4) ^ k_nib[((crc >> 12) ^ (b & 0x0Fu)) & 0x0Fu]);
        }
        const uint8_t *pl = pkt + sizeof(gsp_pkt_hdr_t);
        for (uint32_t i = 0; i < hdr.payload_len; i++) {
            uint8_t b = pl[i];
            crc = (uint16_t)((crc << 4) ^ k_nib[((crc >> 12) ^ (b >> 4)) & 0x0Fu]);
            crc = (uint16_t)((crc << 4) ^ k_nib[((crc >> 12) ^ (b & 0x0Fu)) & 0x0Fu]);
        }
    }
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
        rx_memcpy(&cfg, payload, sizeof(cfg));
        if (cfg.logical_w > 0u && cfg.logical_h > 0u) {
            rx->wm.canvas_w = cfg.logical_w;
            rx->wm.canvas_h = cfg.logical_h;
        }
        gsp_rect_t b = { cfg.x, cfg.y, cfg.w, cfg.h };
        gsp_err_t err = gsp_wm_surface_create(&rx->wm, cfg.surface_id, cfg.z_order, b);
        if (err == GSP_OK) {
            gsp_wm_surface_set_visible(&rx->wm, cfg.surface_id, cfg.visible != 0u);
        }
        return err;
    }

    case GSP_MSG_SURFACE_DL: {
        if (plen < sizeof(gsp_msg_surface_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_surface_dl_t m;
        rx_memcpy(&m, payload, sizeof(m));
        uint32_t chunk_len = plen - (uint32_t)sizeof(m);
        if (m.total_len > GSP_RX_DL_BUF_SIZE || m.offset + chunk_len > m.total_len) {
            return GSP_ERR_OVERFLOW;
        }
        ensure_surface_exists(rx, m.surface_id);
        gsp_rx_dl_slot_t *slot = find_or_alloc_dl_slot(rx->surf_slots, GSP_MAX_SURFACES, m.surface_id);
        if (!slot) return GSP_ERR_NOMEM;

        if (m.offset == 0u) {
            slot->ver       = m.gen;
            slot->total_len = m.total_len;
            slot->recv_len  = 0u;
            slot->complete  = false;
        } else if (slot->ver != m.gen || slot->total_len != m.total_len || m.offset != slot->recv_len) {
            /* Dropped earlier chunk or mismatched generation: discard partial assembly. */
            return GSP_OK;
        }
        if (chunk_len > 0u) {
            rx_memcpy(slot->buf + m.offset, payload + sizeof(m), chunk_len);
            slot->recv_len += chunk_len;
        }
        if (slot->recv_len == slot->total_len) {
            gsp_err_t err = gsp_wm_surface_submit(&rx->wm, m.surface_id, slot->buf, slot->total_len);
            if (err != GSP_OK) return err;
            slot->complete = true;
            rx_check_missing_refs(rx, slot->buf, slot->total_len);
        }
        return GSP_OK;
    }

    case GSP_MSG_CACHE_DL: {
        if (plen < sizeof(gsp_msg_cache_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_cache_dl_t m;
        rx_memcpy(&m, payload, sizeof(m));
        uint32_t chunk_len = plen - (uint32_t)sizeof(m);
        if (m.total_len > GSP_RX_DL_BUF_SIZE || m.offset + chunk_len > m.total_len) {
            return GSP_ERR_OVERFLOW;
        }
        gsp_rx_dl_slot_t *slot = find_or_alloc_dl_slot(rx->cache_slots, GSP_MAX_CACHE_DLS, m.dl_id);
        if (!slot) return GSP_ERR_NOMEM;

        if (m.offset == 0u) {
            slot->ver       = m.ver;
            slot->total_len = m.total_len;
            slot->recv_len  = 0u;
            slot->complete  = false;
        } else if (slot->ver != m.ver || slot->total_len != m.total_len || m.offset != slot->recv_len) {
            return GSP_OK;
        }
        if (chunk_len > 0u) {
            rx_memcpy(slot->buf + m.offset, payload + sizeof(m), chunk_len);
            slot->recv_len += chunk_len;
        }
        if (slot->recv_len == slot->total_len) {
            gsp_err_t err = gsp_wm_cache_set(&rx->wm, m.dl_id, slot->buf, slot->total_len);
            if (err != GSP_OK) return err;
            slot->complete = true;
            rx_check_missing_refs(rx, slot->buf, slot->total_len);
        }
        return GSP_OK;
    }

    case GSP_MSG_TEX_DEF: {
        if (plen < sizeof(gsp_msg_tex_def_t)) return GSP_ERR_CORRUPT;
        gsp_msg_tex_def_t m;
        rx_memcpy(&m, payload, sizeof(m));
        uint32_t chunk_len = plen - (uint32_t)sizeof(m);
        if (m.total_len > GSP_RX_TEX_BUF_SIZE || m.offset + chunk_len > m.total_len) {
            return GSP_ERR_OVERFLOW;
        }
        gsp_rx_tex_slot_t *slot = find_or_alloc_tex_slot(rx, m.tex_id);
        if (!slot) return GSP_ERR_NOMEM;

        if (m.offset == 0u) {
            slot->ver       = m.ver;
            slot->total_len = m.total_len;
            slot->recv_len  = 0u;
            slot->w         = m.w;
            slot->h         = m.h;
            slot->fmt       = m.fmt;
            slot->complete  = false;
        } else if (slot->ver != m.ver || slot->total_len != m.total_len || m.offset != slot->recv_len) {
            return GSP_OK;
        }
        if (chunk_len > 0u) {
            rx_memcpy(slot->buf + m.offset, payload + sizeof(m), chunk_len);
            slot->recv_len += chunk_len;
        }
        if (slot->recv_len == slot->total_len) {
            gsp_err_t err = gsp_wm_tex_set(&rx->wm, m.tex_id, (gsp_tex_fmt_t)m.fmt,
                                           m.w, m.h, slot->buf);
            if (err != GSP_OK) return err;
            slot->complete = true;
        }
        return GSP_OK;
    }

    case GSP_MSG_FRAME_SYNC: {
        if (plen < sizeof(gsp_msg_frame_sync_t)) return GSP_ERR_CORRUPT;
        gsp_msg_frame_sync_t sync;
        rx_memcpy(&sync, payload, sizeof(sync));
        if (sync.canvas_w > 0u && sync.canvas_h > 0u) {
            rx->wm.canvas_w = sync.canvas_w;
            rx->wm.canvas_h = sync.canvas_h;
        }
        rx->wm.clear_col = sync.clear_col;
        gsp_err_t err = gsp_wm_present(&rx->wm);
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
