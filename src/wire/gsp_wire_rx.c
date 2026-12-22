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
            slots[i].ver      = 0u;
            return &slots[i];
        }
    }
    return NULL;
}

/* Recursively verify all OP_CALL caches & OP_BLIT textures referenced by a DL are complete. */
static bool check_dl_refs_ready(gsp_wire_rx_t *rx, const uint8_t *dl, uint32_t dl_len,
                                uint32_t depth, bool emit_nacks)
{
    if (dl_len == 0u || depth > GSP_MAX_CALL_DEPTH) return true;
    bool all_ok = true;
    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl, dl_len);
    while (gsp_dl_iter_next(&it, &cmd) > 0) {
        if (cmd.hdr.op == GSP_OP_CALL) {
            gsp_rx_slot_t *cs = find_slot(rx->cache_slots, rx->cache_cap, cmd.u.call.dl_id, false);
            if (!cs || !cs->complete) {
                if (emit_nacks) rx_send_nack(rx, GSP_RES_CACHE_DL, cmd.u.call.dl_id);
                all_ok = false;
            } else if (!check_dl_refs_ready(rx, cs->buf, cs->total_len, depth + 1u, emit_nacks)) {
                all_ok = false;
            }
        } else if (cmd.hdr.op == GSP_OP_BLIT) {
            gsp_rx_slot_t *ts = find_slot(rx->tex_slots, rx->tex_cap, cmd.u.blit.base.tex_id, false);
            if (!ts || !ts->complete) {
                if (emit_nacks) rx_send_nack(rx, GSP_RES_TEX, cmd.u.blit.base.tex_id);
                all_ok = false;
            }
        }
    }
    return all_ok;
}

/* Assemble incoming chunk STRICTLY into dedicated staging buffer (never touches live scene!). */
static bool stage_append_chunk(gsp_rx_slot_t *st, uint16_t id, uint16_t ver,
                               uint32_t total_len, uint32_t offset,
                               const uint8_t *data, uint32_t chunk_len)
{
    if (!st->buf || total_len > st->cap || offset + chunk_len > total_len) return false;
    if (offset == 0u) {
        st->in_use    = true;
        st->id        = id;
        st->ver       = ver;
        st->total_len = total_len;
        st->recv_len  = 0u;
        st->complete  = false;
    } else if (!st->in_use || st->id != id || st->ver != ver ||
               st->total_len != total_len || offset != st->recv_len) {
        return false;
    }
    if (chunk_len > 0u) {
        memcpy(st->buf + offset, data, chunk_len);
        st->recv_len += chunk_len;
    }
    return (st->recv_len == st->total_len);
}

/* O(1) pointer swap from validated staging slot into committed resource slot (zero memcpy!). */
static void swap_staged_into_slot(gsp_rx_slot_t *dst, gsp_rx_slot_t *st)
{
    uint8_t *old_buf = dst->buf;
    uint32_t old_cap = dst->cap;
    dst->buf       = st->buf;
    dst->cap       = st->cap;
    dst->total_len = st->total_len;
    dst->recv_len  = st->recv_len;
    dst->ver       = st->ver;
    dst->w         = st->w;
    dst->h         = st->h;
    dst->fmt       = st->fmt;
    dst->complete  = true;

    st->buf        = old_buf;
    st->cap        = old_cap;
    st->in_use     = false;
    st->complete   = false;
    st->recv_len   = 0u;
    st->total_len  = 0u;
}

static bool sync_contains_surface(const gsp_rx_pending_sync_t *ps, uint16_t surface_id)
{
    for (uint16_t i = 0; i < ps->surface_count; i++) {
        if (ps->surfs[i].surface_id == surface_id) return true;
    }
    return false;
}

/* Atomic transaction commit: rebuilds live rx->scene & presents ONLY when 100% consistent! */
static gsp_err_t try_commit_pending_sync(gsp_wire_rx_t *rx, bool emit_nacks, bool *out_frame_ready)
{
    if (!rx->pending_sync.valid) return GSP_OK;
    const gsp_rx_pending_sync_t *ps = &rx->pending_sync;

    /* Phase 1: Verify every declared surface gen & referenced cache/texture is completely ready. */
    bool ready = true;
    for (uint16_t i = 0; i < ps->surface_count; i++) {
        const gsp_sync_surf_t *sg = &ps->surfs[i];
        if (sg->gen == 0u) continue;
        gsp_rx_slot_t *slot = find_slot(rx->surf_slots, rx->surf_cap, sg->surface_id, false);
        if (!slot || !slot->complete || slot->ver != sg->gen) {
            if (emit_nacks) rx_send_nack(rx, GSP_RES_SURFACE_DL, sg->surface_id);
            ready = false;
        } else if (!check_dl_refs_ready(rx, slot->buf, slot->total_len, 0u, emit_nacks)) {
            ready = false;
        }
    }
    if (!ready) return GSP_OK;

    /* Phase 2: All bytes validated & ready -> atomically synchronize rx->scene & present! */
    if (ps->canvas_w > 0u && ps->canvas_h > 0u) {
        rx->scene.canvas_w = ps->canvas_w;
        rx->scene.canvas_h = ps->canvas_h;
    }
    rx->scene.clear_col = ps->clear_col;

    /* Sync committed textures & cached sub-DLs into rx->scene */
    for (uint8_t i = 0; i < rx->tex_cap; i++) {
        gsp_rx_slot_t *ts = &rx->tex_slots[i];
        if (ts->in_use && ts->complete) {
            gsp_tex_set(&rx->scene, ts->id, (gsp_tex_fmt_t)ts->fmt, ts->w, ts->h, ts->buf);
        }
    }
    for (uint8_t i = 0; i < rx->cache_cap; i++) {
        gsp_rx_slot_t *cs = &rx->cache_slots[i];
        if (cs->in_use && cs->complete) {
            gsp_cache_set(&rx->scene, cs->id, cs->buf, cs->total_len);
        }
    }

    /* Declaratively prune any local surface absent from FRAME_SYNC (kills destroyed ghosts!). */
    for (uint32_t i = 0; i < GSP_MAX_SURFACES; i++) {
        if (rx->scene.surfaces[i].used &&
            !sync_contains_surface(ps, rx->scene.surfaces[i].surface_id)) {
            uint16_t dead_id = rx->scene.surfaces[i].surface_id;
            gsp_surface_destroy(&rx->scene, dead_id);
            gsp_rx_slot_t *sl = find_slot(rx->surf_slots, rx->surf_cap, dead_id, false);
            if (sl) {
                sl->in_use   = false;
                sl->complete = false;
                sl->ver      = 0u;
            }
        }
    }

    /* Declaratively apply exact geometry, z_order, visibility & committed DL pointers */
    for (uint16_t i = 0; i < ps->surface_count; i++) {
        const gsp_sync_surf_t *sg = &ps->surfs[i];
        gsp_rect_t b = { sg->x, sg->y, sg->w, sg->h };
        gsp_err_t err = gsp_surface_create(&rx->scene, sg->surface_id, sg->z_order, b);
        if (err != GSP_OK) return err;
        gsp_surface_set_visible(&rx->scene, sg->surface_id, true);
        if (sg->gen == 0u) {
            gsp_surface_submit(&rx->scene, sg->surface_id, NULL, 0u);
        } else {
            gsp_rx_slot_t *sl = find_slot(rx->surf_slots, rx->surf_cap, sg->surface_id, false);
            gsp_surface_submit(&rx->scene, sg->surface_id, sl->buf, sl->total_len);
        }
    }

    rx->pending_sync.valid = false;
    gsp_err_t err = gsp_scene_present(&rx->scene);
    if (err == GSP_OK) {
        rx->frames_presented++;
        if (out_frame_ready) *out_frame_ready = true;
    }
    return err;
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

    /* Need +2 DL staging slots (surf + cache) and +1 tex staging slot for O(1) pointer swap. */
    uint32_t dl_slots_tot  = (uint32_t)ns + (uint32_t)nc + 2u;
    uint32_t tex_slots_tot = (uint32_t)nt + 1u;

    uint32_t dl_cap  = cfg->dl_slot_cap;
    uint32_t tex_cap = cfg->tex_slot_cap;
    if (dl_cap == 0u || tex_cap == 0u) {
        uint32_t shares = dl_slots_tot + 2u * tex_slots_tot;
        uint32_t unit   = (cfg->arena_size / shares) & ~3u;
        if (dl_cap  == 0u) dl_cap  = unit;
        if (tex_cap == 0u) tex_cap = unit * 2u;
    }
    dl_cap  &= ~3u;
    tex_cap &= ~3u;

    uint32_t need = dl_slots_tot * dl_cap + tex_slots_tot * tex_cap;
    if (dl_cap < 64u || need > cfg->arena_size) return GSP_ERR_NOMEM;

    uint8_t *cursor = cfg->arena;
    rx->surf_cap  = ns;
    rx->cache_cap = nc;
    rx->tex_cap   = nt;

    for (uint8_t i = 0; i < ns; i++) { rx->surf_slots[i].buf = cursor;  rx->surf_slots[i].cap = dl_cap;  cursor += dl_cap; }
    for (uint8_t i = 0; i < nc; i++) { rx->cache_slots[i].buf = cursor; rx->cache_slots[i].cap = dl_cap; cursor += dl_cap; }
    for (uint8_t i = 0; i < nt; i++) { rx->tex_slots[i].buf = cursor;   rx->tex_slots[i].cap = tex_cap;  cursor += tex_cap; }

    rx->staging_surf.buf  = cursor; rx->staging_surf.cap  = dl_cap;  cursor += dl_cap;
    rx->staging_cache.buf = cursor; rx->staging_cache.cap = dl_cap;  cursor += dl_cap;
    rx->staging_tex.buf   = cursor; rx->staging_tex.cap   = tex_cap;
    return GSP_OK;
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
    case GSP_MSG_SURFACE_DL: {
        if (plen < sizeof(gsp_msg_surface_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_surface_dl_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);
        if (m.total_len > rx->staging_surf.cap) return GSP_ERR_OVERFLOW;

        if (stage_append_chunk(&rx->staging_surf, m.surface_id, m.gen, m.total_len, m.offset,
                               payload + sizeof(m), clen)) {
            gsp_err_t verr = gsp_dl_validate(rx->staging_surf.buf, m.total_len);
            if (verr != GSP_OK) { rx->staging_surf.in_use = false; return verr; }

            gsp_rx_slot_t *slot = find_slot(rx->surf_slots, rx->surf_cap, m.surface_id, true);
            if (!slot) return GSP_ERR_NOMEM;
            swap_staged_into_slot(slot, &rx->staging_surf);
            check_dl_refs_ready(rx, slot->buf, slot->total_len, 0u, true);
            return try_commit_pending_sync(rx, false, out_frame_ready);
        }
        return GSP_OK;
    }

    case GSP_MSG_CACHE_DL: {
        if (plen < sizeof(gsp_msg_cache_dl_t)) return GSP_ERR_CORRUPT;
        gsp_msg_cache_dl_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);
        if (m.total_len > rx->staging_cache.cap) return GSP_ERR_OVERFLOW;

        if (stage_append_chunk(&rx->staging_cache, m.dl_id, m.ver, m.total_len, m.offset,
                               payload + sizeof(m), clen)) {
            gsp_err_t verr = gsp_dl_validate(rx->staging_cache.buf, m.total_len);
            if (verr != GSP_OK) { rx->staging_cache.in_use = false; return verr; }

            gsp_rx_slot_t *slot = find_slot(rx->cache_slots, rx->cache_cap, m.dl_id, true);
            if (!slot) return GSP_ERR_NOMEM;
            swap_staged_into_slot(slot, &rx->staging_cache);
            check_dl_refs_ready(rx, slot->buf, slot->total_len, 1u, true);
            return try_commit_pending_sync(rx, false, out_frame_ready);
        }
        return GSP_OK;
    }

    case GSP_MSG_TEX_DEF: {
        if (plen < sizeof(gsp_msg_tex_def_t)) return GSP_ERR_CORRUPT;
        gsp_msg_tex_def_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);
        if (m.total_len > rx->staging_tex.cap) return GSP_ERR_OVERFLOW;

        if (m.offset == 0u) {
            rx->staging_tex.w   = m.w;
            rx->staging_tex.h   = m.h;
            rx->staging_tex.fmt = m.fmt;
        }
        if (stage_append_chunk(&rx->staging_tex, m.tex_id, m.ver, m.total_len, m.offset,
                               payload + sizeof(m), clen)) {
            gsp_rx_slot_t *slot = find_slot(rx->tex_slots, rx->tex_cap, m.tex_id, true);
            if (!slot) return GSP_ERR_NOMEM;
            swap_staged_into_slot(slot, &rx->staging_tex);
            return try_commit_pending_sync(rx, false, out_frame_ready);
        }
        return GSP_OK;
    }

    case GSP_MSG_FRAME_SYNC: {
        if (plen < sizeof(gsp_msg_frame_sync_t)) return GSP_ERR_CORRUPT;
        gsp_msg_frame_sync_t sync;
        memcpy(&sync, payload, sizeof(sync));
        if (sync.surface_count > GSP_MAX_SURFACES) return GSP_ERR_CORRUPT;
        uint32_t need = sizeof(sync) + (uint32_t)sync.surface_count * sizeof(gsp_sync_surf_t);
        if (plen < need) return GSP_ERR_CORRUPT;

        rx->pending_sync.valid         = true;
        rx->pending_sync.frame_id      = hdr.frame_id;
        rx->pending_sync.canvas_w      = sync.canvas_w;
        rx->pending_sync.canvas_h      = sync.canvas_h;
        rx->pending_sync.clear_col     = sync.clear_col;
        rx->pending_sync.surface_count = sync.surface_count;
        if (sync.surface_count > 0u) {
            memcpy(rx->pending_sync.surfs, payload + sizeof(sync),
                   (uint32_t)sync.surface_count * sizeof(gsp_sync_surf_t));
        }

        return try_commit_pending_sync(rx, true, out_frame_ready);
    }

    default:
        return GSP_OK;
    }
}
