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
    gsp_surface_create(&sc, 0u, 0, full);

    uint32_t tex_px[16];
    for (int i = 0; i < 16; i++) tex_px[i] = 0xFFFF0000u;
    gsp_tex_set(&sc, 7u, GSP_TEX_ARGB8888, 4u, 4u, tex_px);

    uint8_t cache_buf[128];
    gsp_enc_t ce;
    gsp_enc_init(&ce, cache_buf, sizeof(cache_buf));
    gsp_enc_state(&ce, NULL, GSP_PX(4), 0, GSP_BLEND_OVER, false);
    gsp_enc_circle(&ce, 0, 0, GSP_PX(4), 0xFF00FF00u);
    gsp_cache_set(&sc, 3u, cache_buf, gsp_enc_len(&ce));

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

    gsp_surface_submit(&sc, 0u, dl, gsp_enc_len(&e));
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
    gsp_surface_create(&sc169, 0u, 0, b169);

    gsp_enc_reset(&e);
    gsp_enc_circle(&e, GSP_PX(32), GSP_PX(18), GSP_PX(10), 0xFFFFFFFFu);
    gsp_surface_submit(&sc169, 0u, dl, gsp_enc_len(&e));
    gsp_scene_present(&sc169);
    /* Centered vertically with 6px letterbox top & bottom -> center=(32, 24), r=10 both axes! */
    CHECK(fb43[24 * 64 + 32] == 0xFFFFFFFFu, "4:3 isotropic FIT circle center at (32,24)");
    CHECK(fb43[24 * 64 + 41] == 0xFFFFFFFFu && fb43[24 * 64 + 43] == 0xFF000000u,
          "4:3 isotropic FIT horizontal radius == 10");
    CHECK(fb43[33 * 64 + 32] == 0xFFFFFFFFu && fb43[35 * 64 + 32] == 0xFF000000u,
          "4:3 isotropic FIT vertical radius == 10 (exact circle, not ellipse!)");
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
 * Tests exact real-world async drop, delay, chunk tear & destroy-loss cases.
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
    *out_len = gsp_enc_len(&e); /* 4 * 24 = 96 bytes -> 2 chunks at MTU=80 B! */
}

static void test_async_atomicity_destroy_and_aba(void)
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

    /* Zero-stack TX buffer (MTU = 80 B forces 96 B DL into exactly 2 chunks: 48 B + 48 B!) */
    uint8_t tx_pkt_buf[80];
    gsp_wire_tx_t tx;
    CHECK(gsp_wire_tx_init(&tx, q_push_cb, &tx_q, tx_pkt_buf, sizeof(tx_pkt_buf)) == GSP_OK,
          "init zero-stack wire TX (MTU=80B)");

    uint8_t arena[24576];
    gsp_rx_cfg_t rcfg = { arena, sizeof(arena), 1024u, 1024u, 4u, 2u, 2u };
    gsp_wire_rx_t rx;
    CHECK(gsp_wire_rx_init(&rx, &sw_rx.base, &rcfg, q_push_cb, &nack_q) == GSP_OK,
          "init wire RX with staging buffers");

    gsp_scene_t tx_sc;
    gsp_scene_init(&tx_sc, W, H, &tx.base);
    gsp_scene_set_clear_color(&tx_sc, 0xFF000000u);
    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_surface_create(&tx_sc, 0u, 0, full);

    /* --- Scenario 1: Async Chunk-1 Drop + Delayed Retransmit (NO Tearing!) --- */
    uint8_t dl0[256];
    uint32_t dl0_len = 0u;
    encode_4_rects(dl0, sizeof(dl0), &dl0_len, 0xFFFF0000u); /* 4 RED rects */
    gsp_surface_submit(&tx_sc, 0u, dl0, dl0_len);
    gsp_scene_present(&tx_sc);

    bool ready = false;
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.frames_presented == 1u, "Frame 1 (4 RED rects) presented");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[10 * W + 56] == 0xFFFF0000u,
          "All 4 rects RED on Frame 1");

    /* Frame 2: 4 GREEN rects -> TX produces [Chunk0, Chunk1, FRAME_SYNC] */
    encode_4_rects(dl0, sizeof(dl0), &dl0_len, 0xFF00FF00u);
    gsp_surface_submit(&tx_sc, 0u, dl0, dl0_len);
    gsp_scene_present(&tx_sc);
    CHECK(q_count(&tx_q) == 3u, "Frame 2 produced 2 DL chunks + 1 FRAME_SYNC");

    uint8_t pkt[512];
    uint32_t plen = 0u;
    bool r0 = false, r_sync = false;
    /* Deliver Chunk 0 (first 2 GREEN rects) */
    q_pop(&tx_q, pkt, &plen);
    gsp_wire_rx_feed_pkt(&rx, pkt, plen, &r0);
    /* DROP Chunk 1 (last 2 GREEN rects)! */
    q_pop(&tx_q, pkt, &plen);
    /* Deliver FRAME_SYNC for Frame 2 */
    q_pop(&tx_q, pkt, &plen);
    gsp_wire_rx_feed_pkt(&rx, pkt, plen, &r_sync);

    CHECK(!r0 && !r_sync && rx.frames_presented == 1u,
          "Incomplete Frame 2 MUST NOT report frame_ready or present torn frame!");
    CHECK(fb_rx[10 * W + 10] == 0xFFFF0000u && fb_rx[10 * W + 26] == 0xFFFF0000u &&
          fb_rx[10 * W + 42] == 0xFFFF0000u && fb_rx[10 * W + 56] == 0xFFFF0000u,
          "ZERO TEARING: all 4 rects stay cleanly RED (never 2 GREEN + 2 RED!)");
    CHECK(q_count(&nack_q) == 1u, "RX queued async RES_NACK(SURFACE_DL)");

    /* Now process delayed async NACK -> TX retransmits both chunks -> Frame 2 commits atomically! */
    drain_nack_queue(&nack_q, &tx, &tx_sc);
    CHECK(q_count(&tx_q) == 2u, "TX retransmitted both chunks of Surface 0");
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && rx.frames_presented == 2u, "Delayed retransmit atomically committed Frame 2!");
    CHECK(fb_rx[10 * W + 10] == 0xFF00FF00u && fb_rx[10 * W + 26] == 0xFF00FF00u &&
          fb_rx[10 * W + 42] == 0xFF00FF00u && fb_rx[10 * W + 56] == 0xFF00FF00u,
          "All 4 rects atomically flipped to GREEN");

    /* --- Scenario 2: Multi-Surface Atomicity + Destroy Immediately Converges (0 Ghosts!) --- */
    gsp_surface_create(&tx_sc, 1u, 1, full);
    uint8_t dl1[64];
    gsp_enc_t e1;
    gsp_enc_init(&e1, dl1, sizeof(dl1));
    gsp_enc_rect(&e1, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFF0088FFu); /* BLUE bottom */
    gsp_surface_submit(&tx_sc, 1u, dl1, gsp_enc_len(&e1));
    gsp_scene_present(&tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && fb_rx[48 * W + 20] == 0xFF0088FFu, "Surface 1 (BLUE) visible on RX");

    /* Destroy Surface 1 on TX -> NO destroy packet can ever be lost because FRAME_SYNC is declarative! */
    gsp_surface_destroy(&tx_sc, 1u);
    gsp_scene_present(&tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && fb_rx[48 * W + 20] == 0xFF000000u,
          "Destroyed Surface 1 vanished on the VERY NEXT frame (0 ghosts, 0 frame lag!)");

    /* --- Scenario 3: Destroy & Recreate Same ID (ABA gen safety) --- */
    gsp_surface_create(&tx_sc, 1u, 1, full);
    gsp_enc_reset(&e1);
    gsp_enc_rect(&e1, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFFFFFF00u); /* YELLOW */
    gsp_surface_submit(&tx_sc, 1u, dl1, gsp_enc_len(&e1));
    gsp_scene_present(&tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && fb_rx[48 * W + 20] == 0xFFFFFF00u,
          "Recreated Surface 1 (same ID) rendered new YELLOW without ABA gen collision");

    /* --- Scenario 4: Multi-Surface Tear Prevention (S0 arrives, S1 dropped & delayed) --- */
    encode_4_rects(dl0, sizeof(dl0), &dl0_len, 0xFFFF00FFu); /* S0 -> MAGENTA */
    gsp_surface_submit(&tx_sc, 0u, dl0, dl0_len);
    gsp_enc_reset(&e1);
    gsp_enc_rect(&e1, GSP_PX(10), GSP_PX(40), GSP_PX(20), GSP_PX(16), 0xFF00FFFFu); /* S1 -> CYAN */
    gsp_surface_submit(&tx_sc, 1u, dl1, gsp_enc_len(&e1));
    gsp_scene_present(&tx_sc);
    /* Queue has: [S0 chunk0, S0 chunk1, S1 chunk0, FRAME_SYNC] */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* S0 chunk0 */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* S0 chunk1 (complete!) */
    q_pop(&tx_q, pkt, &plen); /* DROP S1 chunk0! */
    q_pop(&tx_q, pkt, &plen); gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready); /* FRAME_SYNC */
    CHECK(!ready, "Multi-surface FRAME_SYNC held back when S1 missing");
    CHECK(fb_rx[10 * W + 10] == 0xFF00FF00u && fb_rx[48 * W + 20] == 0xFFFFFF00u,
          "ZERO multi-surface tearing: S0 stays GREEN & S1 stays YELLOW until both ready");

    drain_nack_queue(&nack_q, &tx, &tx_sc);
    drain_rx_queue(&tx_q, &rx, &ready);
    CHECK(ready && fb_rx[10 * W + 10] == 0xFFFF00FFu && fb_rx[48 * W + 20] == 0xFF00FFFFu,
          "Both surfaces atomically flipped to MAGENTA + CYAN together!");

    /* --- Scenario 5: CRC corruption rejection --- */
    gsp_scene_present(&tx_sc);
    q_pop(&tx_q, pkt, &plen);
    pkt[plen - 1u] ^= 0xFFu;
    CHECK(gsp_wire_rx_feed_pkt(&rx, pkt, plen, &ready) == GSP_ERR_CRC && !ready,
          "CRC16 rejected bit-flipped FRAME_SYNC");
}

int main(void)
{
    test_core_ir_utf8_and_validation();
    test_sw_primitives_scope_dirty_fonts_and_viewport();
    test_async_atomicity_destroy_and_aba();

    printf("GraphicSpot v0.2 test suite: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
