#include "gsp/gsp.h"
#include "gsp/gsp_sw.h"
#include "gsp/gsp_remote.h"
#include "gsp/gsp_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

static void test_crc16_and_validation(void)
{
    /* Standard CRC-16/CCITT-FALSE check vector ("123456789" -> 0x29B1) */
    uint16_t crc = gsp_crc16_ccitt("123456789", 9);
    CHECK(crc == 0x29B1u, "CRC-16/CCITT-FALSE vector == 0x29B1");

    /* Encoder overflow detection */
    uint8_t tiny[16];
    gsp_enc_t e;
    gsp_enc_init(&e, tiny, sizeof(tiny));
    CHECK(gsp_enc_rect(&e, 0, 0, GSP_PX(10), GSP_PX(10), 0xFFFFFFFFu) == GSP_ERR_OVERFLOW,
          "rect into 16B buffer returns overflow");
    CHECK(gsp_enc_overflow(&e), "overflow flag latched");

    /* Validator rejects unaligned length, truncated header, zero size, bad payload */
    uint8_t bad[32] = { 0 };
    CHECK(gsp_dl_validate(bad, 3u) == GSP_ERR_CORRUPT, "reject non-4B-aligned DL len");
    CHECK(gsp_dl_validate(bad, 4u) == GSP_ERR_CORRUPT, "reject hdr.size == 0");

    gsp_cmd_hdr_t h = { GSP_OP_RRECT, 0u, 8u };
    memcpy(bad, &h, sizeof(h));
    CHECK(gsp_dl_validate(bad, 8u) == GSP_ERR_CORRUPT, "reject undersized OP_RRECT");

    /* Forward compatibility: unknown opcode with valid aligned size passes */
    gsp_cmd_hdr_t unk = { 0xFEu, 0u, 12u };
    memcpy(bad, &unk, sizeof(unk));
    CHECK(gsp_dl_validate(bad, 12u) == GSP_OK, "skip unknown opcode with aligned size");
}

static void test_sw_primitives_and_call(void)
{
    const uint16_t W = 64, H = 64;
    uint32_t fb[64 * 64];
    gsp_target_t t;
    gsp_sw_backend_t sw;
    gsp_target_argb8888_init(&t, fb, W, H, W);
    gsp_sw_backend_init(&sw, &t);

    gsp_wm_t wm;
    gsp_wm_init(&wm, W, H, &sw.base);
    gsp_wm_set_clear_color(&wm, 0xFF000000u);

    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    CHECK(gsp_wm_surface_create(&wm, 0u, 0, full) == GSP_OK, "create surface 0");

    /* Register 4x4 red texture */
    uint32_t tex_px[16];
    for (int i = 0; i < 16; i++) tex_px[i] = 0xFFFF0000u;
    CHECK(gsp_wm_tex_set(&wm, 7u, GSP_TEX_ARGB8888, 4u, 4u, tex_px) == GSP_OK, "register tex");

    /* Register cached sub-DL with green filled circle at (0, 0) */
    uint8_t cache_buf[128];
    gsp_enc_t ce;
    gsp_enc_init(&ce, cache_buf, sizeof(cache_buf));
    CHECK(gsp_enc_circle(&ce, GSP_PX(0), GSP_PX(0), GSP_PX(5), 0xFF00FF00u) == GSP_OK, "enc circle");
    CHECK(gsp_wm_cache_set(&wm, 3u, cache_buf, gsp_enc_len(&ce)) == GSP_OK, "register cache DL");

    /* Build main DL exercising all opcodes */
    uint8_t dl[1024];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));

    /* Rounded rect with border */
    gsp_enc_rrect(&e, GSP_PX(2), GSP_PX(2), GSP_PX(20), GSP_PX(20),
                  GSP_PX(4), 0xFF204080u, GSP_PX(2), 0xFFFFFFFFu);
    /* OP_CALL translated to (48, 16) */
    gsp_enc_call(&e, 3u, GSP_PX(48), GSP_PX(16));
    /* OP_BLIT 4x4 red tex at (4, 40) */
    gsp_enc_blit(&e, 7u, GSP_PX(4), GSP_PX(40), GSP_PX(8), GSP_PX(8), 0xFFFFFFFFu, NULL);
    /* OP_POLY halo line */
    gsp_enc_line_halo(&e, GSP_PX(20), GSP_PX(50), GSP_PX(56), GSP_PX(50),
                      GSP_PX(3), 0xFF00FFFFu, GSP_PX(1), 0xFF101010u, true);
    /* OP_TRIS Gouraud triangle */
    gsp_vtx_t tri[3] = {
        { GSP_PX(30), GSP_PX(26), 0xFFFF0000u },
        { GSP_PX(58), GSP_PX(26), 0xFF00FF00u },
        { GSP_PX(44), GSP_PX(42), 0xFF0000FFu }
    };
    gsp_enc_tris_vtx(&e, GSP_TRIS_LIST, tri, 3u);
    /* OP_TEXT */
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(2), GSP_PX(54), "OK",
                      0xFFFFFF00u, GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    CHECK(!gsp_enc_overflow(&e), "main DL encoded cleanly");
    CHECK(gsp_wm_surface_submit(&wm, 0u, dl, gsp_enc_len(&e)) == GSP_OK, "submit main DL");
    CHECK(gsp_wm_present(&wm) == GSP_OK, "present SW frame");

    /* Golden pixel spot checks */
    CHECK(fb[12 * W + 12] == 0xFF204080u, "rrect interior fill matches");
    CHECK(fb[12 * W + 2]  == 0xFFFFFFFFu, "rrect left border matches");
    CHECK(fb[16 * W + 48] == 0xFF00FF00u, "OP_CALL translated circle center matches");
    CHECK(fb[44 * W + 8]  == 0xFFFF0000u, "OP_BLIT scaled texture pixel matches");
    CHECK(fb[50 * W + 38] == 0xFF00FFFFu, "OP_POLY core stroke matches");
    uint32_t gpx = fb[32 * W + 44];
    CHECK(GSP_COL_R(gpx) > 40u && GSP_COL_G(gpx) > 40u && GSP_COL_B(gpx) > 40u,
          "OP_TRIS Gouraud interior interpolates RGB");

    /* Recursion depth guard test: self-calling cache DL must return GSP_ERR_DEPTH */
    uint8_t loop_dl[32];
    gsp_enc_init(&ce, loop_dl, sizeof(loop_dl));
    gsp_enc_call(&ce, 9u, 0, 0);
    gsp_wm_cache_set(&wm, 9u, loop_dl, gsp_enc_len(&ce));
    gsp_wm_surface_submit(&wm, 0u, loop_dl, gsp_enc_len(&ce));
    CHECK(gsp_wm_present(&wm) == GSP_ERR_DEPTH, "recursive OP_CALL blocked by max depth");
}

static void test_y6uv44a2_native_target(void)
{
    const uint16_t W = 64, H = 32;
    uint32_t y6[32 * 12];
    uint8_t  uv[16 * 16];
    uint32_t a2[16 * 1];
    gsp_y6uv44a2_planes_t pl = { y6, uv, a2, 12u, 16u, 1u };

    gsp_target_t t;
    gsp_sw_backend_t sw;
    gsp_target_y6uv44a2_init(&t, &pl, W, H);
    gsp_sw_backend_init(&sw, &t);

    gsp_wm_t wm;
    gsp_wm_init(&wm, W, H, &sw.base);
    gsp_wm_set_clear_color(&wm, 0x00000000u);
    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_wm_surface_create(&wm, 0u, 0, full);

    uint8_t dl[256];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));
    /* Opaque white rect, 75% smoked glass rect, and vivid cyan rect */
    gsp_enc_rect(&e, GSP_PX(4),  GSP_PX(4),  GSP_PX(12), GSP_PX(12), 0xFFFFFFFFu);
    gsp_enc_rect(&e, GSP_PX(24), GSP_PX(4),  GSP_PX(12), GSP_PX(12), 0xC0081018u);
    gsp_enc_rect(&e, GSP_PX(44), GSP_PX(4),  GSP_PX(12), GSP_PX(12), 0xFF38BDF8u);

    gsp_wm_surface_submit(&wm, 0u, dl, gsp_enc_len(&e));
    CHECK(gsp_wm_present(&wm) == GSP_OK, "present Y6+UV44+A2 native frame");

    uint32_t bg[64 * 32], out[64 * 32];
    for (int i = 0; i < 64 * 32; i++) bg[i] = 0xFF808080u;
    gsp_y6uv44a2_decode_argb8888(&pl, W, H, bg, out);

    /* Transparent area preserves backdrop 100% untouched */
    CHECK(out[28 * W + 2] == 0xFF808080u, "Y6=0 transparent cutout preserves backdrop");
    /* Neutral white is bright gray with zero chroma bleed (R == G == B >= 245) */
    uint32_t wp = out[10 * W + 10];
    CHECK(GSP_COL_R(wp) == GSP_COL_G(wp) && GSP_COL_G(wp) == GSP_COL_B(wp) && GSP_COL_R(wp) >= 245u,
          "Y6 neutral white has K=0 zero chroma bleed");
    /* 75% dark glass over 0x808080 gray blends down to ~35..50 */
    uint32_t gp = out[10 * W + 30];
    CHECK(GSP_COL_R(gp) > 20u && GSP_COL_R(gp) < 70u, "A2=75% glass blends cleanly over backdrop");
    /* Vivid cyan has strong B > G > R */
    uint32_t cp = out[10 * W + 50];
    CHECK(GSP_COL_B(cp) > 180u && GSP_COL_G(cp) > 140u && GSP_COL_R(cp) < 120u,
          "Y6+UV44 cyan chroma roundtrips cleanly");
}

typedef struct {
    gsp_remote_tx_t *tx;
    gsp_wm_t        *tx_wm;
    gsp_remote_rx_t *rx;
    bool             drop_cache_once;
    bool             corrupt_next;
    uint32_t         dropped;
} lossy_pipe_t;

static int32_t lossy_tx_write(void *user, const uint8_t *pkt, uint32_t len)
{
    lossy_pipe_t *p = (lossy_pipe_t *)user;
    gsp_pkt_hdr_t hdr;
    memcpy(&hdr, pkt, sizeof(hdr));

    if (p->drop_cache_once && hdr.msg_type == GSP_MSG_CACHE_DL) {
        p->drop_cache_once = false;
        p->dropped++;
        return (int32_t)len; /* silently drop CACHE_DL packet! */
    }
    if (p->corrupt_next) {
        p->corrupt_next = false;
        uint8_t bad[2048];
        memcpy(bad, pkt, len);
        bad[len - 1u] ^= 0xFFu;
        bool rdy = false;
        gsp_err_t err = gsp_remote_rx_feed_pkt(p->rx, bad, len, &rdy);
        CHECK(err == GSP_ERR_CRC, "corrupted wire packet rejected by CRC16");
        return (int32_t)len;
    }

    bool rdy = false;
    gsp_remote_rx_feed_pkt(p->rx, pkt, len, &rdy);
    return (int32_t)len;
}

static int32_t lossy_nack_write(void *user, const uint8_t *pkt, uint32_t len)
{
    lossy_pipe_t *p = (lossy_pipe_t *)user;
    gsp_remote_tx_handle_nack(p->tx, p->tx_wm, pkt, len);
    return (int32_t)len;
}

static void test_remote_wire_chunking_and_nack_recovery(void)
{
    const uint16_t W = 64, H = 64;
    uint32_t fb_rx[64 * 64];
    gsp_target_t t_rx;
    gsp_sw_backend_t sw_rx;
    gsp_target_argb8888_init(&t_rx, fb_rx, W, H, W);
    gsp_sw_backend_init(&sw_rx, &t_rx);

    gsp_remote_tx_t tx;
    gsp_remote_rx_t rx;
    gsp_wm_t tx_wm;
    lossy_pipe_t pipe = { &tx, &tx_wm, &rx, true, false, 0u };

    /* Tiny MTU = 96 bytes forces multi-chunk fragmentation! */
    gsp_remote_tx_init(&tx, lossy_tx_write, &pipe, 96u);
    gsp_remote_rx_init(&rx, &sw_rx.base, lossy_nack_write, &pipe);
    gsp_wm_init(&tx_wm, W, H, &tx.base);
    gsp_wm_set_clear_color(&tx_wm, 0xFF000000u);

    gsp_rect_t full = { 0, 0, (int16_t)W, (int16_t)H };
    gsp_wm_surface_create(&tx_wm, 0u, 0, full);

    /* Static cache DL with bright magenta box (exceeds 96B MTU via multiple rects -> chunked!) */
    uint8_t cache_dl[256];
    gsp_enc_t ce;
    gsp_enc_init(&ce, cache_dl, sizeof(cache_dl));
    for (int i = 0; i < 6; i++) {
        gsp_enc_rect(&ce, GSP_PX(8), GSP_PX(8), GSP_PX(16), GSP_PX(16), 0xFFFF00FFu);
    }
    gsp_wm_cache_set(&tx_wm, 1u, cache_dl, gsp_enc_len(&ce));

    /* Surface DL invokes cached DL #1 */
    uint8_t dl[64];
    gsp_enc_t e;
    gsp_enc_init(&e, dl, sizeof(dl));
    gsp_enc_call(&e, 1u, 0, 0);
    gsp_wm_surface_submit(&tx_wm, 0u, dl, gsp_enc_len(&e));

    /* Frame 1: CACHE_DL packet is dropped -> RX detects missing OP_CALL(1) -> sends RES_NACK ->
     * TX immediately retransmits CACHE_DL -> FRAME_SYNC renders the magenta box cleanly! */
    gsp_wm_present(&tx_wm);

    CHECK(pipe.dropped == 1u, "simulated CACHE_DL packet drop occurred");
    CHECK(rx.nacks_sent >= 1u, "RX automatically sent RES_NACK for missing cache DL");
    CHECK(rx.frames_presented == 1u, "RX presented frame 1 atomically");
    CHECK(fb_rx[16 * W + 16] == 0xFFFF00FFu, "NACK recovery restored chunked cache DL on frame 1");

    /* Verify CRC corruption rejection */
    pipe.corrupt_next = true;
    gsp_wm_surface_submit(&tx_wm, 0u, dl, gsp_enc_len(&e));
    gsp_wm_present(&tx_wm);
    CHECK(rx.pkts_bad_crc == 1u, "CRC16 caught bit-flipped packet");
}

int main(void)
{
    test_crc16_and_validation();
    test_sw_primitives_and_call();
    test_y6uv44a2_native_target();
    test_remote_wire_chunking_and_nack_recovery();

    printf("GraphicSpot test suite: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
