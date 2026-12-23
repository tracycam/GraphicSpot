#include "gsp/gsp.h"
#include "gsp/sw.h"
#include "gsp/wire.h"
#include "gsp/ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

static void test_core_ir_utf8_and_validation(void)
{
    uint16_t crc = gsp_crc16_update(0xFFFFu, "1234", 4);
    crc = gsp_crc16_update(crc, "56789", 5);
    CHECK(crc == 0x29B1u, "streaming CRC-16/CCITT-FALSE == 0x29B1");
    CHECK(gsp_crc16_ccitt("123456789", 9) == 0x29B1u, "one-shot CRC-16 == 0x29B1");

    const char utf8[] = "A\xC2\xB0\xE5\x9B\xBE\xF0\x9F\x9A\x80";
    uint32_t cp = 0u, off = 0u, n = (uint32_t)sizeof(utf8) - 1u;
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 'A',      "UTF-8 1B ASCII");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x00B0u,  "UTF-8 2B U+00B0");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x56FEu,  "UTF-8 3B CJK U+56FE");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x1F680u, "UTF-8 4B U+1F680");
    CHECK(off == n, "UTF-8 exact byte length");

    uint8_t tiny[16];
    gsp_enc_t e;
    gsp_enc_init(&e, tiny, sizeof(tiny));
    CHECK(gsp_enc_rect(&e, 0, 0, GSP_PX(10), GSP_PX(10), 0xFFFFFFFFu) == GSP_ERR_OVERFLOW,
          "rect overflow detection");
    CHECK(gsp_enc_overflow(&e), "overflow flag latched");

    uint8_t bad[32] = { 0 };
    CHECK(gsp_dl_validate(bad, 3u) == GSP_ERR_CORRUPT, "reject unaligned DL");
    CHECK(gsp_dl_validate(bad, 4u) == GSP_ERR_CORRUPT, "reject hdr.size == 0");
    gsp_cmd_hdr_t h = { GSP_OP_RRECT, 0u, 8u };
    memcpy(bad, &h, sizeof(h));
    CHECK(gsp_dl_validate(bad, 8u) == GSP_ERR_CORRUPT, "reject undersized OP_RRECT");
    gsp_cmd_hdr_t unk = { 0xFEu, 0u, 12u };
    memcpy(bad, &unk, sizeof(unk));
    CHECK(gsp_dl_validate(bad, 12u) == GSP_OK, "forward-compatible unknown op skip");
}

static const uint8_t k_a4_square[4 * 2] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
static uint8_t k_sdf8_disc[16 * 16];

static void init_sdf8_disc(void)
{
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            int dx = (x * 2 + 1) - 16, dy = (y * 2 + 1) - 16;
            int d2 = dx * dx + dy * dy, r = 0;
            while ((r + 1) * (r + 1) <= d2) r++;
            int val = 128 + (10 - r) * 8;
            if (val < 0) val = 0;
            if (val > 255) val = 255;
            k_sdf8_disc[y * 16 + x] = (uint8_t)val;
        }
    }
}

static bool test_custom_font_get(const gsp_font_prov_t *fp, uint16_t font_id, int32_t phys_em_q4,
                                 uint32_t cp, gsp_glyph_t *out, uint16_t *out_em_px)
{
    (void)fp;
    if (font_id == 4u && cp == 'A') {
        memset(out, 0, sizeof(*out));
        out->fmt = GSP_GLYPH_A4; out->w = 4u; out->h = 4u;
        out->advance_x = 5u; out->stride = 2u; out->data = k_a4_square;
        *out_em_px = 4u;
        return true;
    }
    if (font_id == 5u && cp == 0x56FEu) {
        memset(out, 0, sizeof(*out));
        out->fmt = GSP_GLYPH_SDF8; out->w = 16u; out->h = 16u;
        out->advance_x = 16u; out->sdf_spread = 16u; out->stride = 16u; out->data = k_sdf8_disc;
        *out_em_px = 16u;
        return true;
    }
    return gsp_font_ref_provider()->get_glyph(gsp_font_ref_provider(), font_id, phys_em_q4, cp, out, out_em_px);
}

static void test_sw_primitives_scope_dirty_fonts_and_viewport(void)
{
    const uint16_t W = 64, H = 64;
    uint32_t fb[64 * 64];
    gsp_sink_t sink;
    gsp_sw_drv_t sw;
    gsp_sink_argb8888_init(&sink, fb, W, H, W);
    gsp_sw_drv_init(&sw, &sink);

    init_sdf8_disc();
    static const gsp_font_prov_t custom_fp = { NULL, test_custom_font_get };
    gsp_sw_drv_set_font_prov(&sw, &custom_fp);

    gsp_scene_t sc;
    gsp_scene_init(&sc, W, H, &sw.base);
    gsp_scene_set_clear_color(&sc, 0xFF000000u);
    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_layer_create(&sc, 0u, 0, full);

    uint32_t tex_px[16];
    for (int i = 0; i < 16; i++) tex_px[i] = 0xFFFF0000u;
    gsp_tex_set(&sc, 7u, GSP_TEX_ARGB8888, 4u, 4u, tex_px);

    uint8_t sub_dl[128];
    gsp_enc_t ce;
    gsp_enc_init(&ce, sub_dl, sizeof(sub_dl));
    gsp_enc_state(&ce, NULL, GSP_PX(4), 0, GSP_BLEND_OVER, false);
    gsp_enc_circle(&ce, 0, 0, GSP_PX(4), 0xFF00FF00u);
    gsp_dl_set(&sc, 3u, sub_dl, gsp_enc_len(&ce));

    uint8_t dl[1024];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));
    gsp_enc_rrect(&e, GSP_PX(2), GSP_PX(2), GSP_PX(20), GSP_PX(20),
                  GSP_PX(4), 0xFF204080u, GSP_PX(2), 0xFFFFFFFFu);
    gsp_enc_call(&e, 3u, GSP_PX(40), GSP_PX(16));
    gsp_enc_blit(&e, 7u, GSP_PX(4), GSP_PX(40), GSP_PX(8), GSP_PX(8), 0xFFFFFFFFu, NULL);
    gsp_enc_line_halo(&e, GSP_PX(18), GSP_PX(54), GSP_PX(58), GSP_PX(54),
                      GSP_PX(3), 0xFF00FFFFu, GSP_PX(1), 0xFF101010u, true);
    gsp_vtx_t tri[3] = {
        { GSP_PX(28), GSP_PX(26), 0xFFFF0000u },
        { GSP_PX(58), GSP_PX(26), 0xFF00FF00u },
        { GSP_PX(43), GSP_PX(42), 0xFF0000FFu }
    };
    gsp_enc_tris_vtx(&e, GSP_TRIS_LIST, tri, 3u);
    gsp_enc_text_cstr(&e, 4u, GSP_PX(8), GSP_PX(2), GSP_PX(26), "A",
                      0xFFFFFF00u, GSP_ALIGN_LEFT, GSP_VALIGN_TOP);
    gsp_enc_text_cstr_outline(&e, 5u, GSP_PX(16), GSP_PX(26), GSP_PX(2), "\xE5\x9B\xBE",
                              0xFF00FFAAu, 0xFF200040u, GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    gsp_layer_submit(&sc, 0u, 1u, dl, gsp_enc_len(&e));
    CHECK(gsp_scene_present(&sc) == GSP_OK, "present SW frame");
    CHECK(fb[12 * W + 12] == 0xFF204080u, "rrect fill");
    CHECK(fb[12 * W + 2]  == 0xFFFFFFFFu, "rrect border");
    CHECK(fb[16 * W + 44] == 0xFF00FF00u, "OP_CALL + child OP_STATE composes (40+4=44)");
    CHECK(fb[44 * W + 8]  == 0xFFFF0000u, "OP_BLIT");
    CHECK(fb[54 * W + 38] == 0xFF00FFFFu, "OP_POLY unit-tangent capsule");
    uint32_t gpx = fb[32 * W + 43];
    CHECK(GSP_COL_R(gpx) > 40u && GSP_COL_G(gpx) > 40u && GSP_COL_B(gpx) > 40u, "OP_TRIS Gouraud");
    CHECK(fb[30 * W + 6]  == 0xFFFFFF00u, "A4 glyph");
    CHECK(fb[10 * W + 34] == 0xFF00FFAAu, "SDF8 CJK glyph");

    /* Partial dirty_rect check */
    fb[60 * W + 60] = 0xFF123456u;
    gsp_rect_t dr = { 0, 0, 10, 10 };
    gsp_scene_invalidate_rect(&sc, dr);
    gsp_scene_present(&sc);
    CHECK(fb[60 * W + 60] == 0xFF123456u, "dirty_rect leaves outside pixels untouched");

    /* Isotropic centered FIT test: 16:9 logical (64x36) onto 4:3 physical sink (64x48) */
    uint32_t fb43[64 * 48];
    gsp_sink_t s43;
    gsp_sw_drv_t sw43;
    gsp_sink_argb8888_init(&s43, fb43, 64u, 48u, 64u);
    gsp_sw_drv_init(&sw43, &s43);

    gsp_scene_t sc169;
    gsp_scene_init(&sc169, 64u, 36u, &sw43.base);
    gsp_scene_set_clear_color(&sc169, 0xFF000000u);
    gsp_rect_t b169 = { 0, 0, 64, 36 };
    gsp_layer_create(&sc169, 0u, 0, b169);

    gsp_enc_reset(&e);
    gsp_enc_circle(&e, GSP_PX(32), GSP_PX(18), GSP_PX(10), 0xFFFFFFFFu);
    gsp_layer_submit(&sc169, 0u, 1u, dl, gsp_enc_len(&e));
    gsp_scene_present(&sc169);
    CHECK(fb43[24 * 64 + 32] == 0xFFFFFFFFu, "4:3 isotropic FIT circle center at (32,24)");
    CHECK(fb43[24 * 64 + 41] == 0xFFFFFFFFu && fb43[24 * 64 + 43] == 0xFF000000u,
          "4:3 isotropic FIT horizontal radius == 10");
    CHECK(fb43[33 * 64 + 32] == 0xFFFFFFFFu && fb43[35 * 64 + 32] == 0xFF000000u,
          "4:3 isotropic FIT vertical radius == 10 (exact circle, not ellipse)");
    CHECK(fb43[2 * 64 + 32] == 0xFF000000u, "4:3 letterbox top bar cleared");

    /* Custom PiP viewport test: bottom-right quadrant {32, 24, 32, 18} */
    gsp_rect_t pip = { 32, 24, 32, 18 };
    gsp_sw_drv_set_viewport(&sw43, pip);
    gsp_scene_present(&sc169);
    CHECK(fb43[33 * 64 + 48] == 0xFFFFFFFFu && fb43[10 * 64 + 10] == 0xFF000000u,
          "custom PiP viewport renders inside {32,24,32,18}");
}

/* ============================================================================
 * Real Asynchronous Packet-Queue Simulator (NO Synchronous Callbacks!)
 * Proves every v0.3 temporal, snapshot & distributed consistency invariant.
 * ============================================================================ */

#define Q_CAP 64
typedef struct {
    uint8_t  data[Q_CAP][512];
    uint32_t len[Q_CAP];
    uint32_t head;
    uint32_t tail;
} pkt_queue_t;

static void q_init(pkt_queue_t *q) { q->head = q->tail = 0u; }
static uint32_t q_count(const pkt_queue_t *q) { return q->tail - q->head; }

static int32_t q_push_cb(void *user, const uint8_t *pkt, uint32_t len)
{
    pkt_queue_t *q = (pkt_queue_t *)user;
    if (len > 512u || (q->tail - q->head) >= Q_CAP) return -1;
    uint32_t idx = q->tail % Q_CAP;
    memcpy(q->data[idx], pkt, len);
    q->len[idx] = len;
    q->tail++;
    return (int32_t)len;
}

static bool q_pop(pkt_queue_t *q, uint8_t *out, uint32_t *out_len)
{
    if (q->head == q->tail) return false;
    uint32_t idx = q->head % Q_CAP;
    memcpy(out, q->data[idx], q->len[idx]);
    *out_len = q->len[idx];
    q->head++;
    return true;
}

static uint32_t drain_rx_queue(pkt_queue_t *q, gsp_wire_rx_t *rx, bool *any_ready)
{
    uint8_t pkt[512];
    uint32_t len = 0u, delivered = 0u;
    if (any_ready) *any_ready = false;
    while (q_pop(q, pkt, &len)) {
        bool rdy = false;
        gsp_wire_rx_feed_pkt(rx, pkt, len, &rdy);
        if (rdy && any_ready) *any_ready = true;
        delivered++;
    }
    return delivered;
}

static void drain_nack_queue(pkt_queue_t *nq, gsp_wire_tx_t *tx, const gsp_scene_t *sc)
{
    uint8_t pkt[512];
    uint32_t len = 0u;
    while (q_pop(nq, pkt, &len)) {
        gsp_wire_tx_handle_nack(tx, sc, pkt, len);
    }
}

static void encode_4_rects(uint8_t *buf, uint32_t cap, uint32_t *out_len, gsp_color_t col)
{
    gsp_enc_t e;
    gsp_enc_init(&e, buf, cap);
    gsp_enc_rect(&e, GSP_PX(4),  GSP_PX(4),  GSP_PX(12), GSP_PX(12), col);
    gsp_enc_rect(&e, GSP_PX(20), GSP_PX(4),  GSP_PX(12), GSP_PX(12), col);
    gsp_enc_rect(&e, GSP_PX(36), GSP_PX(4),  GSP_PX(12), GSP_PX(12), col);
    gsp_enc_rect(&e, GSP_PX(52), GSP_PX(4),  GSP_PX(10), GSP_PX(12), col);
    *out_len = gsp_enc_len(&e); /* 4 * 24 = 96 bytes -> 2 chunks of 48 B at MTU=84 B */
}

static void test_temporal_and_distributed_consistency(void)
{
    const uint16_t W = 64, H = 64;
    uint32_t fb_rx[64 * 64];
    memset(fb_rx, 0, sizeof(fb_rx));
    gsp_sink_t sink_rx;
    gsp_sw_drv_t sw_rx;
    gsp_sink_argb8888_init(&sink_rx, fb_rx, W, H, W);
    gsp_sw_drv_init(&sw_rx, &sink_rx);

    pkt_queue_t tx_q, nack_q;
    q_init(&tx_q);
    q_init(&nack_q);

    /* MTU = 84 B -> hdr(16) + msg_obj(20) = 36 B -> max_chunk = 48 B -> 96 B DL splits into 2 chunks! */
    uint8_t tx_pkt_buf[84];
    gsp_wire_tx_t tx;
    CHECK(gsp_wire_tx_init(&tx, q_push_cb, &tx_q, tx_pkt_buf, sizeof(tx_pkt_buf)) == GSP_OK,
          "init v0.3 zero-stack wire TX (MTU=84B)");

    uint8_t arena[24576];
    gsp_rx_cfg_t rcfg = { arena, sizeof(arena), 1024u, 1024u, 6u, 2u };
    gsp_wire_rx_t rx;
    CHECK(gsp_wire_rx_init(&rx, &sw_rx.base, &rcfg, q_push_cb, &nack_q) == GSP_OK,
          "init v0.3 wire RX (unified DL/TEX pool + 2 staging slots)");

    gsp_scene_t tx_sc;
    gsp_scene_init(&tx_sc, W, H, &tx.base);
    gsp_scene_set_clear_color(&tx_sc, 0xFF000000u);
    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_layer_create(&tx_sc, 0u, 0, full);

    /* --- Scenario 1: Frame 1 Baseline + Draft Isolation + Chunk-1 Resume-Offset NACK --- */
    uint8_t dl1[256];
    uint32_t dl1_len = 0u;
    encode_4_rects(dl1, sizeof(dl1), &dl1_len, 0xFFFF0000u); /* 4 RED rects */
    gsp_layer_submit(&tx_sc, 0u, 1u, dl1, dl1_len);
    CHECK(q_count(&tx_q) == 0u, "Draft mutations emit ZERO wire packets before present()");
    gsp_scene_present(&tx_sc);

    /* Save Frame 1 packets for later backward-time replay attack (Scenario 4)! */
    uint8_t saved_f1_obj0[512], saved_f1_obj1[512], saved_f1_commit[512];
    uint32_t sf1_o0_len = 0u, sf1_o1_len = 0u, sf1_c_len = 0u;
    CHECK(q_count(&tx_q) == 3u, "Frame 1 emitted 2 OBJ chunks + 1 COMMIT");
    q_pop(&tx_q, saved_f1_obj0, &sf1_o0_len);
    q_pop(&tx_q, saved_f1_obj1, &sf1_o1_len);
    q_pop(&tx_q, saved_f1_commit, &sf1_c_len);

    bool ready = false;
    gsp_wire_rx_feed_pkt(&rx, saved_f1_obj0, sf1_o0_len, &ready);
    gsp_wire_rx_feed_pkt(&rx, saved_f1_obj1, sf1_o1_len, &ready);
    gsp_wire_rx_feed_pkt(&rx, saved_f1_commit, sf1_c_len, &ready);
    CHECK(ready && rx.committed_t == 1u && rx.frames_presented == 1u, "Frame 1 (4 RED rects) committed");
    CHECK(q_count(&nack_q) == 0u && rx.nacks_sent == 0u, "ZERO spurious NACKs on lossless delivery");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[10 * W + 56] == 0xFFFF0000u,
          "All 4 rects RED on Frame 1");

    /* Frame 2: 4 GREEN rects -> drop Chunk 1, deliver Chunk 0 + COMMIT(2) */
    encode_4_rects(dl1, sizeof(dl1), &dl1_len, 0xFF00FF00u);
    gsp_layer_submit(&tx_sc, 0u, 1u, dl1, dl1_len);
    gsp_scene_present(&tx_sc);
    CHECK(q_count(&tx_q) == 3u, "Frame 2 produced 2 OBJ chunks + 1 COMMIT");

    uint8_t pkt[512];
    uint32_t plen = 0u;
    bool r0 = false, r_commit = false;
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &r0);       /* Chunk 0 (48 B) */
    q_pop(&tx_q, pkt, &plen);                                                  /* DROP Chunk 1! */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &r_commit); /* COMMIT(2) */

    CHECK(!r0 && !r_commit && rx.committed_t == 1u,
          "Incomplete Frame 2 MUST NOT present or advance committed_t");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[10 * W + 26] == 0xFFFF0000u &&
          fb_rx[10 * W + 42] == 0xFFFF0000u && fb_rx[10 * W + 56] == 0xFFFF0000u,
          "ZERO TEARING: all 4 rects stay cleanly RED");
    CHECK(q_count(&nack_q) == 1u, "RX queued NACK(DL, id=1, want_ver=2, resume_off=48)");

    /* Inspect exact NACK resume_off == 48 before feeding TX! */
    uint8_t nack_pkt[512];
    uint32_t nack_len = 0u;
    q_pop(&nack_q, nack_pkt, &nack_len);
    gsp_msg_nack_t nbody;
    memcpy(&nbody, nack_pkt + sizeof(gsp_pkt_hdr_t), sizeof(nbody));
    CHECK(nbody.kind == GSP_OBJ_DL && nbody.id == 1u &&
          nbody.want_ver == 2u && nbody.resume_off == 48u,
          "NACK carries exact want_ver=2 and resume_off=48 for zero-waste chunk resume");

    gsp_wire_tx_handle_nack(&tx, &tx_sc, nack_pkt, nack_len);
    CHECK(q_count(&tx_q) == 1u, "TX resumed from offset 48 (retransmitted ONLY Chunk 1, not Chunk 0!)");
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 2u && rx.frames_presented == 2u,
          "Chunk-1 resume atomically committed Frame 2");
    CHECK(fb_rx[10 * W + 10] == 0xFF00FF00u && fb_rx[10 * W + 56] == 0xFF00FF00u,
          "All 4 rects atomically flipped to GREEN");

    /* --- Scenario 2: Declarative Layer Destroy + Same-ID Recreate (0 Ghosts, 0 ABA) --- */
    gsp_layer_create(&tx_sc, 1u, 1, full);
    uint8_t dl2[64];
    gsp_enc_t e2;
    gsp_enc_init(&e2, dl2, sizeof(dl2));
    gsp_enc_rect(&e2, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFF0088FFu); /* BLUE */
    gsp_layer_submit(&tx_sc, 1u, 2u, dl2, gsp_enc_len(&e2));
    gsp_scene_present(&tx_sc); /* t = 3 */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 3u && fb_rx[48 * W + 20] == 0xFF0088FFu,
          "Layer 1 (BLUE) committed at t=3");

    gsp_layer_destroy(&tx_sc, 1u);
    gsp_dl_destroy(&tx_sc, 2u);
    gsp_scene_present(&tx_sc); /* t = 4 */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 4u && fb_rx[48 * W + 20] == 0xFF000000u,
          "Destroyed Layer 1 vanished immediately at t=4 (0 delete packets, 0 ghosts)");

    gsp_layer_create(&tx_sc, 1u, 1, full);
    gsp_enc_reset(&e2);
    gsp_enc_rect(&e2, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFFFFFF00u); /* YELLOW */
    gsp_layer_submit(&tx_sc, 1u, 2u, dl2, gsp_enc_len(&e2));
    gsp_scene_present(&tx_sc); /* t = 5 */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 5u && fb_rx[48 * W + 20] == 0xFFFFFF00u,
          "Recreated Layer 1 + DL 2 (ver=5 > 3) rendered YELLOW with zero ABA collision");

    /* --- Scenario 3: Multi-Layer Atomicity (L0 updated, L1 dropped & delayed) --- */
    encode_4_rects(dl1, sizeof(dl1), &dl1_len, 0xFFFF00FFu); /* L0 -> MAGENTA */
    gsp_layer_submit(&tx_sc, 0u, 1u, dl1, dl1_len);
    gsp_enc_reset(&e2);
    gsp_enc_rect(&e2, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFF00FFFFu); /* L1 -> CYAN */
    gsp_layer_submit(&tx_sc, 1u, 2u, dl2, gsp_enc_len(&e2));
    gsp_scene_present(&tx_sc); /* t = 6 */
    /* Queue: [DL1 ch0, DL1 ch1, DL2 ch0, COMMIT(6)] */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready);
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready);
    q_pop(&tx_q, pkt, &plen); /* DROP DL2! */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* COMMIT(6) */
    CHECK(!ready && rx.committed_t == 5u, "Multi-layer COMMIT(6) held back while DL2 missing");
    CHECK(fb_rx[10 * W + 10] == 0xFF00FF00u && fb_rx[48 * W + 20] == 0xFFFFFF00u,
          "ZERO multi-layer tearing: L0 stays GREEN & L1 stays YELLOW");
    drain_nack_queue(&nack_q, &tx, &tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 6u &&
          fb_rx[10 * W + 10] == 0xFFFF00FFu && fb_rx[48 * W + 20] == 0xFF00FFFFu,
          "Both layers atomically flipped to MAGENTA + CYAN at t=6");

    /* --- Scenario 4: Backward Logical Time Rejection --- */
    uint32_t stale_before = rx.pkts_stale;
    gsp_wire_rx_feed_pkt(&rx, saved_f1_obj0, sf1_o0_len, &ready);
    CHECK(!ready, "Old OBJ(ver=1) ignored");
    gsp_wire_rx_feed_pkt(&rx, saved_f1_commit, sf1_c_len, &ready);
    CHECK(!ready && rx.committed_t == 6u && rx.pkts_stale == stale_before + 2u,
          "Delayed old COMMIT(t=1) strictly rejected (time never moves backward!)");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF00FFu, "Framebuffer untouched by stale COMMIT(t=1)");

    /* --- Scenario 5: Anti-Chimera Static Sub-DL (OP_CALL) Update --- */
    /* Destroy Layer 1; Layer 0 now uses DL 10 calling sub-DL 20! */
    gsp_layer_destroy(&tx_sc, 1u);
    gsp_dl_destroy(&tx_sc, 2u);
    uint8_t dl10[64], dl20[64];
    gsp_enc_t e10, e20;

    /* Frame 7: DL 10 = RED top-left + OP_CALL(DL 20); DL 20 = CYAN bottom */
    gsp_enc_init(&e20, dl20, sizeof(dl20));
    gsp_enc_rect(&e20, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFF00FFFFu);
    gsp_dl_set(&tx_sc, 20u, dl20, gsp_enc_len(&e20));

    gsp_enc_init(&e10, dl10, sizeof(dl10));
    gsp_enc_rect(&e10, GSP_PX(4), GSP_PX(4), GSP_PX(16), GSP_PX(16), 0xFFFF0000u);
    gsp_enc_call(&e10, 20u, 0, 0);
    gsp_layer_submit(&tx_sc, 0u, 10u, dl10, gsp_enc_len(&e10));
    gsp_scene_present(&tx_sc); /* t = 7 */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 7u &&
          fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[48 * W + 20] == 0xFF00FFFFu,
          "Frame 7 (DL 10 RED + sub-DL 20 CYAN) committed");

    /* Frame 8: DL 10 -> GREEN, sub-DL 20 unchanged (ver=7). DROP DL 10, deliver ONLY COMMIT(8)! */
    gsp_enc_reset(&e10);
    gsp_enc_rect(&e10, GSP_PX(4), GSP_PX(4), GSP_PX(16), GSP_PX(16), 0xFF00FF00u);
    gsp_enc_call(&e10, 20u, 0, 0);
    gsp_layer_submit(&tx_sc, 0u, 10u, dl10, gsp_enc_len(&e10));
    gsp_scene_present(&tx_sc); /* t = 8 */
    CHECK(q_count(&tx_q) == 2u, "Frame 8 emitted only OBJ(DL 10, ver=8) + COMMIT(8)");
    q_pop(&tx_q, pkt, &plen); /* DROP OBJ(DL 10, ver=8) */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* COMMIT(8) -> pending */
    CHECK(!ready && rx.pending.valid && rx.pending.frame_id == 8u, "Frame 8 held pending");
    q_init(&nack_q); /* drop NACK to simulate Frame 9 overtaking Frame 8 */

    /* Frame 9: sub-DL 20 -> YELLOW (ver=9) AND DL 10 -> BLUE (ver=9)!
     * Deliver OBJ(DL 20, ver=9) FIRST -> MUST cancel Frame 8 (preventing Frame 8 + DL20 v9 chimera)! */
    gsp_enc_reset(&e20);
    gsp_enc_rect(&e20, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFFFFFF00u);
    gsp_dl_set(&tx_sc, 20u, dl20, gsp_enc_len(&e20));
    gsp_enc_reset(&e10);
    gsp_enc_rect(&e10, GSP_PX(4), GSP_PX(4), GSP_PX(16), GSP_PX(16), 0xFF0000FFu);
    gsp_enc_call(&e10, 20u, 0, 0);
    gsp_layer_submit(&tx_sc, 0u, 10u, dl10, gsp_enc_len(&e10));
    gsp_scene_present(&tx_sc); /* t = 9 */
    /* Queue: [OBJ(DL 10, 9), OBJ(DL 20, 9), COMMIT(9)] */
    uint8_t f9_dl10[512], f9_dl20[512], f9_commit[512];
    uint32_t f9_10l = 0u, f9_20l = 0u, f9_cl = 0u;
    q_pop(&tx_q, f9_dl10,   &f9_10l);
    q_pop(&tx_q, f9_dl20,   &f9_20l);
    q_pop(&tx_q, f9_commit, &f9_cl);

    uint32_t skipped_before = rx.frames_skipped;
    gsp_wire_rx_feed_pkt(&rx, f9_dl20, f9_20l, &ready); /* arrives out-of-order BEFORE COMMIT(9)! */
    CHECK(!ready && !rx.pending.valid && rx.frames_skipped == skipped_before + 1u,
          "ANTI-CHIMERA: newer sub-DL 20 (ver=9) cancelled obsolete pending Frame 8 cleanly!");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[48 * W + 20] == 0xFF00FFFFu,
          "Screen still cleanly shows Frame 7 (RED + CYAN), never Frame 8 + YELLOW chimera");

    gsp_wire_rx_feed_pkt(&rx, f9_dl10, f9_10l, &ready);
    gsp_wire_rx_feed_pkt(&rx, f9_commit, f9_cl, &ready);
    CHECK(ready && rx.committed_t == 9u &&
          fb_rx[10 * W + 10] == 0xFF0000FFu && fb_rx[48 * W + 20] == 0xFFFFFF00u,
          "Frame 9 (BLUE + YELLOW) committed atomically after skipping Frame 8");

    /* --- Scenario 6: Idle Lost-COMMIT Self-Healing (gsp_wire_rx_tick -> NACK(COMMIT)) --- */
    gsp_enc_reset(&e10);
    gsp_enc_rect(&e10, GSP_PX(4), GSP_PX(4), GSP_PX(16), GSP_PX(16), 0xFFFFFFFFu); /* WHITE */
    gsp_enc_call(&e10, 20u, 0, 0);
    gsp_layer_submit(&tx_sc, 0u, 10u, dl10, gsp_enc_len(&e10));
    gsp_scene_present(&tx_sc); /* t = 10, TX now goes IDLE! */

    uint8_t saved_epoch1_commit[512];
    uint32_t saved_e1_clen = 0u;
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* OBJ(DL 10, 10) arrives */
    q_pop(&tx_q, saved_epoch1_commit, &saved_e1_clen);                      /* DROP COMMIT(10)! */
    CHECK(!ready && rx.committed_t == 9u && q_count(&nack_q) == 0u,
          "Dropped final COMMIT(10): screen stays Frame 9, 0 premature NACKs");

    gsp_wire_rx_tick(&rx); /* Idle timeout fires on transport loop */
    CHECK(q_count(&nack_q) == 1u, "gsp_wire_rx_tick queued NACK(GSP_OBJ_COMMIT)");
    drain_nack_queue(&nack_q, &tx, &tx_sc); /* TX responds with COMMIT(10) from last_snap! */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.committed_t == 10u && fb_rx[10 * W + 10] == 0xFFFFFFFFu,
          "Idle lost COMMIT(10) self-healed cleanly via NACK(GSP_OBJ_COMMIT)!");
    gsp_wire_rx_tick(&rx);
    CHECK(q_count(&nack_q) == 0u, "Caught-up RX emits 0 NACKs on idle tick");

    /* --- Scenario 7: Sender Reboot Epoch Switch + Old-Epoch Ghost Guard --- */
    gsp_scene_set_epoch(&tx_sc, 2u);
    gsp_wire_tx_request_keyframe(&tx);
    gsp_enc_reset(&e10);
    gsp_enc_rect(&e10, GSP_PX(4), GSP_PX(4), GSP_PX(16), GSP_PX(16), 0xFFFF8800u); /* ORANGE */
    gsp_enc_call(&e10, 20u, 0, 0);
    gsp_layer_submit(&tx_sc, 0u, 10u, dl10, gsp_enc_len(&e10));
    gsp_scene_present(&tx_sc); /* (epoch=2, t=1) */

    /* First pass: OBJs arriving before COMMIT(epoch=2) are ignored until COMMIT switches epoch,
     * which then NACKs the epoch=2 objects cleanly! */
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(rx.epoch == 2u && rx.prev_epoch == 1u && q_count(&nack_q) == 2u,
          "COMMIT(epoch=2, t=1) cleanly switched epoch & requested epoch-2 objects");
    drain_nack_queue(&nack_q, &tx, &tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.epoch == 2u && rx.committed_t == 1u && fb_rx[10 * W + 10] == 0xFFFF8800u,
          "Sender reboot (epoch=2, t=1) committed ORANGE cleanly");

    /* Inject stray delayed COMMIT from departed epoch=1 (t=10 > 1!) -> MUST BE BLOCKED! */
    stale_before = rx.pkts_stale;
    gsp_wire_rx_feed_pkt(&rx, saved_epoch1_commit, saved_e1_clen, &ready);
    CHECK(!ready && rx.epoch == 2u && rx.committed_t == 1u && rx.pkts_stale == stale_before + 1u,
          "OLD-EPOCH GHOST GUARD: delayed COMMIT(epoch=1, t=10) blocked by prev_epoch!");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF8800u, "Screen stayed ORANGE on epoch=2");

    /* --- Scenario 8: CRC-16 Bit-Flip Rejection & Heartbeat --- */
    CHECK(gsp_wire_tx_send_heartbeat(&tx) == GSP_OK && q_count(&tx_q) == 1u,
          "gsp_wire_tx_send_heartbeat re-emits sealed COMMIT");
    q_pop(&tx_q, pkt, &plen);
    pkt[plen - 1u] ^= 0xFFu;
    CHECK(gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready) == GSP_ERR_CRC && !ready,
          "CRC-16 rejected bit-flipped COMMIT");

    /* --- Scenario 9: Bounded-Pool Dynamic Object Eviction (12 IDs on max_dls=6) --- */
    bool evict_ok = true;
    for (uint16_t dyn_id = 30u; dyn_id < 42u; dyn_id++) {
        uint8_t dtmp[32];
        gsp_enc_t et;
        gsp_enc_init(&et, dtmp, sizeof(dtmp));
        gsp_enc_rect(&et, GSP_PX(4), GSP_PX(4), GSP_PX(8), GSP_PX(8), 0xFF00AA00u + dyn_id);
        gsp_layer_submit(&tx_sc, 0u, dyn_id, dtmp, gsp_enc_len(&et));
        gsp_scene_present(&tx_sc);
        drain_rx_queue(&tx_q, &rx, &ready);
        if (!ready || fb_rx[6 * W + 6] != (0xFF00AA00u + dyn_id)) evict_ok = false;
        gsp_dl_destroy(&tx_sc, dyn_id);
    }
    CHECK(evict_ok, "RX pool cleanly evicted unpinned DL slots across 12 dynamic IDs (max_dls=6)");
}

static void test_sw_fast_paths_and_cov_span(void)
{
    enum { W = 128, H = 96 };
    static uint32_t fb_cov[W * H], fb_px[W * H];
    static uint8_t  a8_icon[8 * 8];
    for (int i = 0; i < 64; i++) a8_icon[i] = (uint8_t)((i * 4) & 0xFF);

    uint8_t dl[1024];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));
    gsp_enc_rrect(&e, GSP_PX(4), GSP_PX(4), GSP_PX(56), GSP_PX(30), GSP_PX(6),
                  0xC0102030u, GSP_PX(2), 0xFF38BDF8u);
    /* Convex 90-deg flat arc centered at (64, 48), r=32: top arc [225..315 deg] */
    gsp_enc_arc(&e, GSP_PX(64), GSP_PX(48), GSP_PX(34), GSP_PX(30), 2250, 900, 0xFFFBBF24u, false);
    /* Reflex 270-deg round-cap arc */
    gsp_enc_arc(&e, GSP_PX(104), GSP_PX(24), GSP_PX(16), GSP_PX(12), 1350, 2700, 0xFF34D399u, true);
    /* Diagonal capsule + halo (below the arc antipode check pixels at y=71) */
    gsp_enc_line_halo(&e, GSP_PX(10), GSP_PX(92), GSP_PX(118), GSP_PX(84),
                      GSP_PX(3), 0xFF38BDF8u, GSP_PX(1), 0xFF040812u, true);
    /* Outlined MONO1 text + A8 blit */
    gsp_enc_text_cstr_outline(&e, GSP_FONT_MONO, GSP_PX(7), GSP_PX(64), GSP_PX(78),
                              "HUD 50HZ", 0xFFFFFFFFu, 0xFF000000u, GSP_ALIGN_CENTER, GSP_VALIGN_TOP);
    gsp_enc_blit(&e, 1u, GSP_PX(8), GSP_PX(44), GSP_PX(8), GSP_PX(8), 0xFF38BDF8u, NULL);

    /* Render with blend_cov_span enabled */
    gsp_sink_t s_cov;
    gsp_sink_argb8888_init(&s_cov, fb_cov, W, H, W);
    gsp_sw_drv_t sw1;
    gsp_sw_drv_init(&sw1, &s_cov);
    gsp_scene_t sc1;
    gsp_scene_init(&sc1, W, H, &sw1.base);
    gsp_scene_set_clear_color(&sc1, 0xFF08111Fu);
    gsp_rect_t full = { 0, 0, W, H };
    gsp_layer_create(&sc1, 0u, 0, full);
    gsp_tex_set(&sc1, 1u, GSP_TEX_A8, 8u, 8u, a8_icon);
    gsp_layer_submit(&sc1, 0u, 1u, dl, gsp_enc_len(&e));
    gsp_scene_present(&sc1);

    /* Render with blend_cov_span = NULL fallback */
    gsp_sink_t s_px;
    gsp_sink_argb8888_init(&s_px, fb_px, W, H, W);
    gsp_sink_ops_t ops_no_cov = *s_px.ops;
    ops_no_cov.blend_cov_span = NULL;
    s_px.ops = &ops_no_cov;
    gsp_sw_drv_t sw2;
    gsp_sw_drv_init(&sw2, &s_px);
    gsp_scene_t sc2;
    gsp_scene_init(&sc2, W, H, &sw2.base);
    gsp_scene_set_clear_color(&sc2, 0xFF08111Fu);
    gsp_layer_create(&sc2, 0u, 0, full);
    gsp_tex_set(&sc2, 1u, GSP_TEX_A8, 8u, 8u, a8_icon);
    gsp_layer_submit(&sc2, 0u, 1u, dl, gsp_enc_len(&e));
    gsp_scene_present(&sc2);

    CHECK(memcmp(fb_cov, fb_px, sizeof(fb_cov)) == 0,
          "blend_cov_span matches blend_px fallback bit-for-bit across all primitives");

    /* Verify zero antipode ghost pixels opposite the [225..315 deg] flat arc (at 45/135 deg) */
    CHECK(fb_cov[71 * W + 41] == 0xFF08111Fu && fb_cov[71 * W + 87] == 0xFF08111Fu,
          "CSG half-plane flat arc produces zero antipode ghost pixels");
}

int main(void)
{
    test_core_ir_utf8_and_validation();
    test_sw_primitives_scope_dirty_fonts_and_viewport();
    test_sw_fast_paths_and_cov_span();
    test_temporal_and_distributed_consistency();

    printf("GraphicSpot v0.3 test suite: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
