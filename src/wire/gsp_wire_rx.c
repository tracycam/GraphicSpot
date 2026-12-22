#include "gsp/wire.h"
#include <stddef.h>
#include <string.h>

static void reset_slot_meta(gsp_rx_slot_t *s)
{
    s->total_len = 0u;
    s->recv_len  = 0u;
    s->ver       = 0u;
    s->id        = 0u;
    s->w         = 0u;
    s->h         = 0u;
    s->fmt       = 0u;
    s->in_use    = false;
    s->complete  = false;
}

static void rx_reset_for_epoch(gsp_wire_rx_t *rx, uint32_t new_epoch)
{
    if (rx->epoch != 0u) rx->prev_epoch = rx->epoch;
    rx->epoch         = new_epoch;
    rx->committed_t   = 0u;
    rx->max_obj_ver   = 0u;
    rx->pending.valid = false;

    for (uint8_t i = 0; i < rx->dl_cap; i++)  reset_slot_meta(&rx->dl_slots[i]);
    for (uint8_t i = 0; i < rx->tex_cap; i++) reset_slot_meta(&rx->tex_slots[i]);
    reset_slot_meta(&rx->staging_dl);
    reset_slot_meta(&rx->staging_tex);

    gsp_driver_t *drv = rx->scene.driver;
    uint16_t cw = rx->scene.canvas_w;
    uint16_t ch = rx->scene.canvas_h;
    gsp_scene_init(&rx->scene, cw, ch, drv);
    gsp_scene_set_epoch(&rx->scene, new_epoch);
}

static void rx_send_nack(gsp_wire_rx_t *rx, gsp_obj_kind_t kind, uint16_t id,
                         uint32_t want_ver, uint32_t resume_off)
{
    if (!rx || !rx->nack_fn) return;
    uint8_t pkt[sizeof(gsp_pkt_hdr_t) + sizeof(gsp_msg_nack_t)];

    gsp_pkt_hdr_t hdr;
    hdr.magic       = GSP_WIRE_MAGIC;
    hdr.msg_type    = GSP_MSG_NACK;
    hdr.flags       = 0u;
    hdr.payload_len = (uint16_t)sizeof(gsp_msg_nack_t);
    hdr.epoch       = rx->epoch;
    hdr.crc16       = 0u;
    hdr.rsv         = 0u;

    gsp_msg_nack_t body;
    body.kind       = (uint8_t)kind;
    body.rsv        = 0u;
    body.id         = id;
    body.want_ver   = want_ver;
    body.resume_off = resume_off;

    memcpy(pkt, &hdr, sizeof(hdr));
    memcpy(pkt + sizeof(hdr), &body, sizeof(body));
    uint16_t crc = gsp_crc16_ccitt(pkt, sizeof(pkt));
    memcpy(pkt + offsetof(gsp_pkt_hdr_t, crc16), &crc, sizeof(crc));

    rx->nack_fn(rx->nack_user, pkt, sizeof(pkt));
    rx->nacks_sent++;
}

static bool pending_has_layer(const gsp_rx_pending_t *ps, uint16_t layer_id)
{
    for (uint16_t i = 0; i < ps->layer_count; i++) {
        if (ps->layers[i].layer_id == layer_id) return true;
    }
    return false;
}

static bool pending_has_ref(const gsp_rx_pending_t *ps, uint8_t kind, uint16_t id)
{
    for (uint16_t i = 0; i < ps->ref_count; i++) {
        if (ps->refs[i].kind == kind && ps->refs[i].id == id) return true;
    }
    return false;
}

static bool slot_is_pinned(const gsp_wire_rx_t *rx, uint8_t kind, uint16_t id)
{
    if (rx->pending.valid && pending_has_ref(&rx->pending, kind, id)) return true;
    if (kind == GSP_OBJ_DL)  return gsp_dl_find(&rx->scene, id) != NULL;
    if (kind == GSP_OBJ_TEX) return gsp_tex_find(&rx->scene, id) != NULL;
    return false;
}

static gsp_rx_slot_t *find_slot(gsp_wire_rx_t *rx, gsp_rx_slot_t *slots, uint8_t cap,
                                uint8_t kind, uint16_t id, bool alloc)
{
    for (uint8_t i = 0; i < cap; i++) {
        if (slots[i].in_use && slots[i].id == id) return &slots[i];
    }
    if (!alloc) return NULL;

    for (uint8_t i = 0; i < cap; i++) {
        if (!slots[i].in_use && slots[i].buf && slots[i].cap > 0u) {
            reset_slot_meta(&slots[i]);
            slots[i].in_use = true;
            slots[i].id     = id;
            return &slots[i];
        }
    }

    /* Pool full: evict oldest unpinned cached object (not in pending or live scene). */
    gsp_rx_slot_t *victim = NULL;
    for (uint8_t i = 0; i < cap; i++) {
        if (!slots[i].buf || slots[i].cap == 0u) continue;
        if (slot_is_pinned(rx, kind, slots[i].id)) continue;
        if (!victim || slots[i].ver < victim->ver) victim = &slots[i];
    }
    if (victim) {
        reset_slot_meta(victim);
        victim->in_use = true;
        victim->id     = id;
    }
    return victim;
}

/* Assemble incoming chunk STRICTLY into dedicated staging buffer (never touches live scene). */
static bool stage_append_chunk(gsp_rx_slot_t *st, uint16_t id, uint32_t ver,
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

/* O(1) pointer swap from validated staging slot into committed pool slot (zero memcpy). */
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
    reset_slot_meta(st);
}

/* Atomic transaction commit: evaluates pending.refs[] in O(K) with ZERO DL opcode coupling! */
static gsp_err_t try_commit_pending(gsp_wire_rx_t *rx, bool emit_nacks, bool *out_frame_ready)
{
    if (!rx->pending.valid) return GSP_OK;
    const gsp_rx_pending_t *ps = &rx->pending;

    /* Phase 1: Verify exact (kind, id, ver) match for every object in snapshot closure. */
    bool ready = true;
    for (uint16_t i = 0; i < ps->ref_count; i++) {
        const gsp_obj_ref_t *ref = &ps->refs[i];
        gsp_rx_slot_t *slots   = (ref->kind == GSP_OBJ_DL) ? rx->dl_slots : rx->tex_slots;
        uint8_t        cap     = (ref->kind == GSP_OBJ_DL) ? rx->dl_cap   : rx->tex_cap;
        gsp_rx_slot_t *staging = (ref->kind == GSP_OBJ_DL) ? &rx->staging_dl : &rx->staging_tex;

        gsp_rx_slot_t *slot = find_slot(rx, slots, cap, ref->kind, ref->id, false);
        if (slot && slot->complete && slot->ver > ref->ver) {
            /* Newer object version superseded this slot -> skip obsolete snapshot (no chimera!). */
            rx->pending.valid = false;
            rx->frames_skipped++;
            return GSP_OK;
        }
        if (!slot || !slot->complete || slot->ver < ref->ver) {
            ready = false;
            if (emit_nacks) {
                uint32_t resume_off = 0u;
                if (staging->in_use && staging->id == ref->id && staging->ver == ref->ver) {
                    resume_off = staging->recv_len;
                }
                rx_send_nack(rx, (gsp_obj_kind_t)ref->kind, ref->id, ref->ver, resume_off);
            }
        }
    }
    if (!ready) return GSP_OK;

    /* Phase 2: All objects match exact version -> atomically synchronize rx->scene & present! */
    if (ps->canvas_w > 0u && ps->canvas_h > 0u) {
        rx->scene.canvas_w = ps->canvas_w;
        rx->scene.canvas_h = ps->canvas_h;
    }
    rx->scene.clear_col = ps->clear_col;

    /* Declaratively prune layers/DLs/textures absent from this snapshot. */
    for (uint32_t i = 0; i < GSP_MAX_LAYERS; i++) {
        if (rx->scene.layers[i].used && !pending_has_layer(ps, rx->scene.layers[i].layer_id)) {
            gsp_layer_destroy(&rx->scene, rx->scene.layers[i].layer_id);
        }
    }
    for (uint32_t i = 0; i < GSP_MAX_DLS; i++) {
        if (rx->scene.dls[i].used && !pending_has_ref(ps, GSP_OBJ_DL, rx->scene.dls[i].id)) {
            gsp_dl_destroy(&rx->scene, rx->scene.dls[i].id);
        }
    }
    for (uint32_t i = 0; i < GSP_MAX_TEXTURES; i++) {
        if (rx->scene.textures[i].used && !pending_has_ref(ps, GSP_OBJ_TEX, rx->scene.textures[i].id)) {
            gsp_tex_destroy(&rx->scene, rx->scene.textures[i].id);
        }
    }

    /* Bind exact snapshot objects into rx->scene (skip unchanged pointers for O(1) cost). */
    for (uint16_t i = 0; i < ps->ref_count; i++) {
        const gsp_obj_ref_t *ref = &ps->refs[i];
        if (ref->kind == GSP_OBJ_DL) {
            gsp_rx_slot_t *sl = find_slot(rx, rx->dl_slots, rx->dl_cap, GSP_OBJ_DL, ref->id, false);
            const gsp_dl_obj_t *cur = gsp_dl_find(&rx->scene, sl->id);
            if (!cur || cur->data != sl->buf || cur->len != sl->total_len) {
                gsp_err_t err = gsp_dl_set(&rx->scene, sl->id, sl->buf, sl->total_len);
                if (err != GSP_OK) return err;
            }
        } else if (ref->kind == GSP_OBJ_TEX) {
            gsp_rx_slot_t *sl = find_slot(rx, rx->tex_slots, rx->tex_cap, GSP_OBJ_TEX, ref->id, false);
            const gsp_tex_obj_t *cur = gsp_tex_find(&rx->scene, sl->id);
            if (!cur || cur->pixels != sl->buf || cur->w != sl->w || cur->h != sl->h || cur->fmt != sl->fmt) {
                gsp_err_t err = gsp_tex_set(&rx->scene, sl->id, (gsp_tex_fmt_t)sl->fmt,
                                            sl->w, sl->h, sl->buf);
                if (err != GSP_OK) return err;
            }
        }
    }

    /* Declaratively apply visible layer topology. */
    for (uint16_t i = 0; i < ps->layer_count; i++) {
        const gsp_commit_layer_t *cl = &ps->layers[i];
        gsp_rect_t b = { cl->x, cl->y, cl->w, cl->h };
        gsp_err_t err = gsp_layer_create(&rx->scene, cl->layer_id, cl->z_order, b);
        if (err != GSP_OK) return err;
        gsp_layer_set_visible(&rx->scene, cl->layer_id, true);
        gsp_layer_bind_dl(&rx->scene, cl->layer_id, cl->dl_id);
    }

    rx->scene.epoch    = ps->epoch;
    rx->scene.frame_id = ps->frame_id - 1u; /* present() stamps exact ps->frame_id */
    rx->pending.valid  = false;

    gsp_err_t err = gsp_scene_present(&rx->scene);
    if (err == GSP_OK) {
        rx->committed_t = ps->frame_id;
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

    uint8_t nd = cfg->max_dls  ? cfg->max_dls  : 8u;
    uint8_t nt = cfg->max_texs ? cfg->max_texs : 4u;
    if (nd > GSP_MAX_DLS)      nd = (uint8_t)GSP_MAX_DLS;
    if (nt > GSP_MAX_TEXTURES) nt = (uint8_t)GSP_MAX_TEXTURES;

    /* Only +1 DL staging slot and +1 TEX staging slot for O(1) pointer swap! */
    uint32_t dl_slots_tot  = (uint32_t)nd + 1u;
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
    rx->dl_cap  = nd;
    rx->tex_cap = nt;

    for (uint8_t i = 0; i < nd; i++) {
        rx->dl_slots[i].buf = cursor;
        rx->dl_slots[i].cap = dl_cap;
        cursor += dl_cap;
    }
    for (uint8_t i = 0; i < nt; i++) {
        rx->tex_slots[i].buf = cursor;
        rx->tex_slots[i].cap = tex_cap;
        cursor += tex_cap;
    }
    rx->staging_dl.buf  = cursor; rx->staging_dl.cap  = dl_cap;  cursor += dl_cap;
    rx->staging_tex.buf = cursor; rx->staging_tex.cap = tex_cap;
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
    if ((uint32_t)sizeof(gsp_pkt_hdr_t) + hdr.payload_len > len || hdr.epoch == 0u) {
        rx->pkts_bad_crc++;
        return GSP_ERR_CORRUPT;
    }

    uint8_t hzero[sizeof(gsp_pkt_hdr_t)];
    memcpy(hzero, pkt, sizeof(hzero));
    hzero[offsetof(gsp_pkt_hdr_t, crc16)]      = 0u;
    hzero[offsetof(gsp_pkt_hdr_t, crc16) + 1u] = 0u;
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
    case GSP_MSG_OBJ: {
        if (plen < sizeof(gsp_msg_obj_t)) return GSP_ERR_CORRUPT;
        if (rx->epoch == 0u) {
            rx->epoch = hdr.epoch;
            gsp_scene_set_epoch(&rx->scene, hdr.epoch);
        } else if (hdr.epoch != rx->epoch) {
            rx->pkts_stale++;
            return GSP_OK;
        }

        gsp_msg_obj_t m;
        memcpy(&m, payload, sizeof(m));
        uint32_t clen = plen - (uint32_t)sizeof(m);
        if (m.ver == 0u) return GSP_ERR_CORRUPT;

        gsp_rx_slot_t *slots   = NULL;
        uint8_t        cap     = 0u;
        gsp_rx_slot_t *staging = NULL;
        if (m.kind == GSP_OBJ_DL) {
            if (m.id == 0u) return GSP_ERR_CORRUPT;
            slots   = rx->dl_slots;
            cap     = rx->dl_cap;
            staging = &rx->staging_dl;
        } else if (m.kind == GSP_OBJ_TEX) {
            uint32_t bpp = (m.fmt == GSP_TEX_ARGB8888) ? 4u : (m.fmt == GSP_TEX_A8) ? 1u : 0u;
            if (bpp == 0u || m.w == 0u || m.h == 0u ||
                (uint32_t)m.w * (uint32_t)m.h * bpp != m.total_len) {
                return GSP_ERR_CORRUPT;
            }
            slots   = rx->tex_slots;
            cap     = rx->tex_cap;
            staging = &rx->staging_tex;
        } else {
            return GSP_ERR_CORRUPT;
        }

        if (m.total_len > staging->cap) return GSP_ERR_OVERFLOW;

        /* Strictly forward-only version gate: never regress a pool or staging slot. */
        gsp_rx_slot_t *existing = find_slot(rx, slots, cap, m.kind, m.id, false);
        if (existing && existing->complete && m.ver <= existing->ver) {
            rx->pkts_stale++;
            return GSP_OK;
        }
        if (staging->in_use && staging->id == m.id && m.ver < staging->ver) {
            rx->pkts_stale++;
            return GSP_OK;
        }

        if (m.kind == GSP_OBJ_TEX && m.offset == 0u) {
            staging->w   = m.w;
            staging->h   = m.h;
            staging->fmt = m.fmt;
        }

        if (stage_append_chunk(staging, m.id, m.ver, m.total_len, m.offset,
                               payload + sizeof(m), clen)) {
            if (m.kind == GSP_OBJ_DL) {
                gsp_err_t verr = gsp_dl_validate(staging->buf, m.total_len);
                if (verr != GSP_OK) {
                    reset_slot_meta(staging);
                    return verr;
                }
            }
            gsp_rx_slot_t *slot = find_slot(rx, slots, cap, m.kind, m.id, true);
            if (!slot) return GSP_ERR_NOMEM;
            swap_staged_into_slot(slot, staging);
            if (slot->ver > rx->max_obj_ver) rx->max_obj_ver = slot->ver;

            return try_commit_pending(rx, false, out_frame_ready);
        }
        return GSP_OK;
    }

    case GSP_MSG_COMMIT: {
        if (plen < sizeof(gsp_msg_commit_t)) return GSP_ERR_CORRUPT;
        if (rx->epoch == 0u) {
            rx->epoch = hdr.epoch;
            gsp_scene_set_epoch(&rx->scene, hdr.epoch);
        } else if (hdr.epoch != rx->epoch) {
            if (hdr.epoch == rx->prev_epoch) {
                rx->pkts_stale++;
                return GSP_OK;
            }
            rx_reset_for_epoch(rx, hdr.epoch);
        }

        gsp_msg_commit_t cm;
        memcpy(&cm, payload, sizeof(cm));
        if (cm.frame_id == 0u || cm.layer_count > GSP_MAX_LAYERS ||
            cm.ref_count > GSP_MAX_SNAPSHOT_REFS) {
            return GSP_ERR_CORRUPT;
        }
        uint32_t layers_bytes = (uint32_t)cm.layer_count * (uint32_t)sizeof(gsp_commit_layer_t);
        uint32_t refs_bytes   = (uint32_t)cm.ref_count   * (uint32_t)sizeof(gsp_obj_ref_t);
        if (plen < (uint32_t)sizeof(cm) + layers_bytes + refs_bytes) {
            return GSP_ERR_CORRUPT;
        }

        /* Strictly forward-only logical time gate. */
        if (cm.frame_id <= rx->committed_t ||
            (rx->pending.valid && cm.frame_id <= rx->pending.frame_id)) {
            rx->pkts_stale++;
            return GSP_OK;
        }

        /* Validate ref table before replacing pending snapshot. */
        const uint8_t *refs_ptr = payload + sizeof(cm) + layers_bytes;
        for (uint16_t i = 0; i < cm.ref_count; i++) {
            gsp_obj_ref_t r;
            memcpy(&r, refs_ptr + (uint32_t)i * sizeof(r), sizeof(r));
            if ((r.kind != GSP_OBJ_DL && r.kind != GSP_OBJ_TEX) ||
                r.ver == 0u || r.ver > cm.frame_id) {
                return GSP_ERR_CORRUPT;
            }
        }

        if (rx->pending.valid) rx->frames_skipped++;

        rx->pending.valid       = true;
        rx->pending.epoch       = hdr.epoch;
        rx->pending.frame_id    = cm.frame_id;
        rx->pending.canvas_w    = cm.canvas_w;
        rx->pending.canvas_h    = cm.canvas_h;
        rx->pending.clear_col   = cm.clear_col;
        rx->pending.layer_count = cm.layer_count;
        rx->pending.ref_count   = cm.ref_count;
        if (layers_bytes > 0u) {
            memcpy(rx->pending.layers, payload + sizeof(cm), layers_bytes);
        }
        if (refs_bytes > 0u) {
            memcpy(rx->pending.refs, refs_ptr, refs_bytes);
        }

        return try_commit_pending(rx, true, out_frame_ready);
    }

    default:
        return GSP_OK;
    }
}

void gsp_wire_rx_tick(gsp_wire_rx_t *rx)
{
    if (!rx || !rx->nack_fn) return;
    if (rx->pending.valid) {
        bool ready = false;
        (void)try_commit_pending(rx, true, &ready);
        if (rx->pending.valid && rx->max_obj_ver > rx->pending.frame_id) {
            rx_send_nack(rx, GSP_OBJ_COMMIT, 0u, rx->max_obj_ver, 0u);
        }
    } else if (rx->max_obj_ver > rx->committed_t) {
        rx_send_nack(rx, GSP_OBJ_COMMIT, 0u, rx->max_obj_ver, 0u);
    }
}
