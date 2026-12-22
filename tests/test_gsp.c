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
    /* Streaming CRC-16/CCITT-FALSE check vector ("123456789" -> 0x29B1) */
    uint16_t crc = gsp_crc16_update(0xFFFFu, "1234", 4);
    crc = gsp_crc16_update(crc, "56789", 5);
    CHECK(crc == 0x29B1u, "streaming CRC-16/CCITT-FALSE == 0x29B1");
    CHECK(gsp_crc16_ccitt("123456789", 9) == 0x29B1u, "one-shot CRC-16 == 0x29B1");

    /* RFC-3629 UTF-8 decoding (ASCII, 2B degree sign, 3B CJK '图', 4B emoji) */
    const char utf8[] = "A\xC2\xB0\xE5\x9B\xBE\xF0\x9F\x9A\x80";
    uint32_t cp = 0u, off = 0u, n = (uint32_t)sizeof(utf8) - 1u;
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 'A',      "UTF-8 1-byte ASCII");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x00B0u,  "UTF-8 2-byte U+00B0");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x56FEu,  "UTF-8 3-byte CJK U+56FE");
    off += gsp_utf8_next(utf8 + off, n - off, &cp); CHECK(cp == 0x1F680u, "UTF-8 4-byte U+1F680");
    CHECK(off == n, "UTF-8 consumed exact byte count");

    /* Encoder overflow detection */
    uint8_t tiny[16];
    gsp_enc_t e;
    gsp_enc_init(&e, tiny, sizeof(tiny));
    CHECK(gsp_enc_rect(&e, 0, 0, GSP_PX(10), GSP_PX(10), 0xFFFFFFFFu) == GSP_ERR_OVERFLOW,
          "rect into 16B buffer returns overflow");
    CHECK(gsp_enc_overflow(&e), "overflow flag latched");

    /* Validator rejects bad alignment, zero size, undersized command; skips unknown op */
    uint8_t bad[32] = { 0 };
    CHECK(gsp_dl_validate(bad, 3u) == GSP_ERR_CORRUPT, "reject unaligned DL length");
    CHECK(gsp_dl_validate(bad, 4u) == GSP_ERR_CORRUPT, "reject hdr.size == 0");

    gsp_cmd_hdr_t h = { GSP_OP_RRECT, 0u, 8u };
    memcpy(bad, &h, sizeof(h));
    CHECK(gsp_dl_validate(bad, 8u) == GSP_ERR_CORRUPT, "reject undersized OP_RRECT");

    gsp_cmd_hdr_t unk = { 0xFEu, 0u, 12u };
    memcpy(bad, &unk, sizeof(unk));
    CHECK(gsp_dl_validate(bad, 12u) == GSP_OK, "forward-compatible skip of unknown opcode");
}

/* Custom A4 + SDF8 test font provider verifying all 3 glyph formats (MONO1, A4, SDF8). */
static const uint8_t k_a4_square[4 * 2] = {
    0xFFu, 0xFFu,
    0xFFu, 0xFFu,
    0xFFu, 0xFFu,
    0xFFu, 0xFFu
};
static uint8_t k_sdf8_disc[16 * 16];

static void init_sdf8_disc(void)
{
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            int dx = (x * 2 + 1) - 16; /* in half-pixels around center 8.0 */
            int dy = (y * 2 + 1) - 16;
            /* Approximate distance from circle r=5.0 px (10 half-px), spread=16/px */
            int d2 = dx * dx + dy * dy;
            int r = 0;
            while ((r + 1) * (r + 1) <= d2) r++;
            int val = 128 + (10 - r) * 8; /* 16 units per px = 8 per half-px */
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
    if (font_id == 5u && cp == 0x56FEu) { /* CJK U+56FE rendered via SDF8 */
        memset(out, 0, sizeof(*out));
        out->fmt = GSP_GLYPH_SDF8; out->w = 16u; out->h = 16u;
        out->advance_x = 16u; out->sdf_spread = 16u; out->stride = 16u; out->data = k_sdf8_disc;
        *out_em_px = 16u;
        return true;
    }
    return gsp_font_ref_provider()->get_glyph(gsp_font_ref_provider(), font_id, phys_em_q4, cp, out, out_em_px);
}

static void test_sw_primitives_scope_dirty_and_fonts(void)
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
    CHECK(gsp_surface_create(&sc, 0u, 0, full) == GSP_OK, "create surface 0");

    /* 4x4 red texture */
    uint32_t tex_px[16];
    for (int i = 0; i < 16; i++) tex_px[i] = 0xFFFF0000u;
    CHECK(gsp_tex_set(&sc, 7u, GSP_TEX_ARGB8888, 4u, 4u, tex_px) == GSP_OK, "register tex");

    /* Sub-DL #3 contains OP_STATE(tx=4, ty=0) + green circle: verifies OP_STATE composes with OP_CALL! */
    uint8_t cache_buf[128];
    gsp_enc_t ce;
    gsp_enc_init(&ce, cache_buf, sizeof(cache_buf));
    gsp_enc_state(&ce, NULL, GSP_PX(4), 0, GSP_BLEND_OVER, false);
    gsp_enc_circle(&ce, 0, 0, GSP_PX(4), 0xFF00FF00u);
    CHECK(gsp_cache_set(&sc, 3u, cache_buf, gsp_enc_len(&ce)) == GSP_OK, "register scoped cache DL");

    uint8_t dl[1024];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));

    gsp_enc_rrect(&e, GSP_PX(2), GSP_PX(2), GSP_PX(20), GSP_PX(20),
                  GSP_PX(4), 0xFF204080u, GSP_PX(2), 0xFFFFFFFFu);
    /* OP_CALL at (40, 16) + child OP_STATE(+4, 0) -> circle center MUST land at (44, 16)! */
    gsp_enc_call(&e, 3u, GSP_PX(40), GSP_PX(16));
    gsp_enc_blit(&e, 7u, GSP_PX(4), GSP_PX(40), GSP_PX(8), GSP_PX(8), 0xFFFFFFFFu, NULL);
    gsp_enc_line_halo(&e, GSP_PX(18), GSP_PX(54), GSP_PX(58), GSP_PX(54),
                      GSP_PX(3), 0xFF00FFFFu, GSP_PX(1), 0xFF101010u, true);
    /* Gouraud triangle */
    gsp_vtx_t tri[3] = {
        { GSP_PX(28), GSP_PX(26), 0xFFFF0000u },
        { GSP_PX(58), GSP_PX(26), 0xFF00FF00u },
        { GSP_PX(43), GSP_PX(42), 0xFF0000FFu }
    };
    gsp_enc_tris_vtx(&e, GSP_TRIS_LIST, tri, 3u);
    /* A4 antialiased glyph at (2, 26) & SDF8 CJK glyph w/ outline at (2, 48) */
    gsp_enc_text_cstr(&e, 4u, GSP_PX(8), GSP_PX(2), GSP_PX(26), "A",
                      0xFFFFFF00u, GSP_ALIGN_LEFT, GSP_VALIGN_TOP);
    gsp_enc_text_cstr_outline(&e, 5u, GSP_PX(16), GSP_PX(26), GSP_PX(2), "\xE5\x9B\xBE",
                              0xFF00FFAAu, 0xFF200040u, GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    CHECK(!gsp_enc_overflow(&e), "main DL encoded cleanly");
    CHECK(gsp_surface_submit(&sc, 0u, dl, gsp_enc_len(&e)) == GSP_OK, "submit main DL");
    CHECK(gsp_scene_present(&sc) == GSP_OK, "present SW frame");

    CHECK(fb[12 * W + 12] == 0xFF204080u, "rrect interior fill matches");
    CHECK(fb[12 * W + 2]  == 0xFFFFFFFFu, "rrect left border matches");
    CHECK(fb[16 * W + 44] == 0xFF00FF00u, "OP_CALL + child OP_STATE composes translation (40+4=44)");
    CHECK(fb[16 * W + 4]  == 0xFF204080u, "child OP_STATE did NOT clobber caller frame");
    CHECK(fb[44 * W + 8]  == 0xFFFF0000u, "OP_BLIT scaled texture matches");
    CHECK(fb[54 * W + 38] == 0xFF00FFFFu, "OP_POLY unit-tangent capsule core matches");
    uint32_t gpx = fb[32 * W + 43];
    CHECK(GSP_COL_R(gpx) > 40u && GSP_COL_G(gpx) > 40u && GSP_COL_B(gpx) > 40u,
          "OP_TRIS reciprocal Gouraud interpolates RGB");
    CHECK(fb[30 * W + 6] == 0xFFFFFF00u,  "A4 glyph rendered cleanly");
    CHECK(fb[10 * W + 34] == 0xFF00FFAAu, "SDF8 CJK glyph interior rendered cleanly");

    /* Partial dirty_rect test: invalidate only top-left 10x10; pixels outside must stay untouched */
    fb[60 * W + 60] = 0xFF123456u;
    gsp_rect_t dr = { 0, 0, 10, 10 };
    gsp_scene_invalidate_rect(&sc, dr);
    CHECK(gsp_scene_present(&sc) == GSP_OK, "present dirty_rect frame");
    CHECK(fb[60 * W + 60] == 0xFF123456u, "pixels outside dirty_rect untouched");

    /* Recursion depth guard */
    uint8_t loop_dl[32];
    gsp_enc_init(&ce, loop_dl, sizeof(loop_dl));
    gsp_enc_call(&ce, 9u, 0, 0);
    gsp_cache_set(&sc, 9u, loop_dl, gsp_enc_len(&ce));
    gsp_surface_submit(&sc, 0u, loop_dl, gsp_enc_len(&ce));
    CHECK(gsp_scene_present(&sc) == GSP_ERR_DEPTH, "recursive OP_CALL blocked by depth limit");
}

typedef struct {
    gsp_wire_tx_t *tx;
    gsp_scene_t   *tx_sc;
    gsp_wire_rx_t *rx;
    bool           drop_cache_once;
    bool           drop_surf_dl_once;
    bool           corrupt_next;
    uint32_t       dropped_cache;
    uint32_t       dropped_surf;
} lossy_pipe_t;

static int32_t lossy_tx_write(void *user, const uint8_t *pkt, uint32_t len)
{
    lossy_pipe_t *p = (lossy_pipe_t *)user;
    gsp_pkt_hdr_t hdr;
    memcpy(&hdr, pkt, sizeof(hdr));

    if (p->drop_cache_once && hdr.msg_type == GSP_MSG_CACHE_DL) {
        p->drop_cache_once = false;
        p->dropped_cache++;
        return (int32_t)len;
    }
    if (p->drop_surf_dl_once && hdr.msg_type == GSP_MSG_SURFACE_DL) {
        p->drop_surf_dl_once = false;
        p->dropped_surf++;
        return (int32_t)len;
    }
    if (p->corrupt_next) {
        p->corrupt_next = false;
        uint8_t bad[2048];
        memcpy(bad, pkt, len);
        bad[len - 1u] ^= 0xFFu;
        bool rdy = false;
        CHECK(gsp_wire_rx_feed_pkt(p->rx, bad, len, &rdy) == GSP_ERR_CRC,
              "corrupted wire packet rejected by CRC16");
        return (int32_t)len;
    }
    bool rdy = false;
    gsp_wire_rx_feed_pkt(p->rx, pkt, len, &rdy);
    return (int32_t)len;
}

static int32_t lossy_nack_write(void *user, const uint8_t *pkt, uint32_t len)
{
    lossy_pipe_t *p = (lossy_pipe_t *)user;
    gsp_wire_tx_handle_nack(p->tx, p->tx_sc, pkt, len);
    return (int32_t)len;
}

static void test_wire_arena_chunking_gen_sync_and_tee(void)
{
    const uint16_t W = 64, H = 64;
    uint32_t fb_local[64 * 64], fb_remote[64 * 64];
    gsp_sink_t s_loc, s_rem;
    gsp_sw_drv_t sw_loc, sw_rem;
    gsp_sink_argb8888_init(&s_loc, fb_local,  W, H, W);
    gsp_sink_argb8888_init(&s_rem, fb_remote, W, H, W);
    gsp_sw_drv_init(&sw_loc, &s_loc);
    gsp_sw_drv_init(&sw_rem, &s_rem);

    /* Tiny 16 KB caller-supplied RX Arena (proves MCU-sized receiver RAM!) */
    uint8_t tiny_arena[16384];
    gsp_rx_cfg_t rcfg = { tiny_arena, sizeof(tiny_arena), 1024u, 1024u, 2u, 2u, 2u };

    gsp_wire_tx_t tx;
    gsp_wire_rx_t rx;
    gsp_scene_t tx_sc;
    lossy_pipe_t pipe = { &tx, &tx_sc, &rx, true, false, false, 0u, 0u };

    gsp_wire_tx_init(&tx, lossy_tx_write, &pipe, 96u); /* tiny 96B MTU forces chunking */
    CHECK(gsp_wire_rx_init(&rx, &sw_rem.base, &rcfg, lossy_nack_write, &pipe) == GSP_OK,
          "init wire RX with 16 KB Arena");
    CHECK(sizeof(rx) < 4096u, "sizeof(gsp_wire_rx_t) < 4 KB (no 448 KB static bloat)");

    /* Drive local SW + remote TX simultaneously through gsp_drv_tee! */
    gsp_drv_tee_t tee;
    gsp_drv_tee_init(&tee, &sw_loc.base, &tx.base);
    gsp_scene_init(&tx_sc, W, H, &tee.base);
    gsp_scene_set_clear_color(&tx_sc, 0xFF000000u);

    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_surface_create(&tx_sc, 0u, 0, full);

    uint8_t cache_dl[256];
    gsp_enc_t ce;
    gsp_enc_init(&ce, cache_dl, sizeof(cache_dl));
    for (int i = 0; i < 6; i++) gsp_enc_rect(&ce, GSP_PX(8), GSP_PX(8), GSP_PX(16), GSP_PX(16), 0xFFFF00FFu);
    gsp_cache_set(&tx_sc, 1u, cache_dl, gsp_enc_len(&ce));

    uint8_t dl[64];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));
    gsp_enc_call(&e, 1u, 0, 0);
    gsp_surface_submit(&tx_sc, 0u, dl, gsp_enc_len(&e));

    /* Frame 1: CACHE_DL chunk 0 dropped -> NACK recovers it; tee renders BOTH local & remote! */
    gsp_scene_present(&tx_sc);
    CHECK(pipe.dropped_cache == 1u && rx.nacks_sent >= 1u, "NACK recovered dropped CACHE_DL");
    CHECK(fb_local[16 * W + 16] == 0xFFFF00FFu && fb_remote[16 * W + 16] == 0xFFFF00FFu,
          "gsp_drv_tee produced identical local & remote pixels");

    /* Frame 2: Update surface 0 to green, DROP its SURFACE_DL packet!
     * FRAME_SYNC carries (surface 0, gen=2) -> RX detects stale gen -> NACK(SURFACE_DL) ->
     * TX immediately retransmits -> Frame 3 (not dirty!) displays green cleanly! */
    gsp_enc_reset(&e);
    gsp_enc_rect(&e, GSP_PX(8), GSP_PX(8), GSP_PX(16), GSP_PX(16), 0xFF00CC44u);
    gsp_surface_submit(&tx_sc, 0u, dl, gsp_enc_len(&e));
    pipe.drop_surf_dl_once = true;
    gsp_scene_present(&tx_sc);
    CHECK(pipe.dropped_surf == 1u, "simulated SURFACE_DL packet drop occurred");
    CHECK(fb_remote[16 * W + 16] == 0xFF00CC44u,
          "FRAME_SYNC surface gen mismatch triggered NACK & recovered dropped SURFACE_DL!");

    /* Frame 3: CRC flip check */
    pipe.corrupt_next = true;
    gsp_scene_present(&tx_sc);
    CHECK(rx.pkts_bad_crc == 1u, "CRC16 rejected flipped packet");
}

int main(void)
{
    test_core_ir_utf8_and_validation();
    test_sw_primitives_scope_dirty_and_fonts();
    test_wire_arena_chunking_gen_sync_and_tee();

    printf("GraphicSpot v0.2 test suite: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
