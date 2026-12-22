#include "fpv_hud_app.h"
#include "gsp/gsp_ui.h"

#define CX              256.0f
#define CY              142.0f
#define PI_F            3.14159265f
#define TWO_PI_F        6.28318530f
#define DEG2RAD_F       0.0174532925f

/* Tactical dark-glass HUD palette (device-independent 0xAARRGGBB). */
#define COL_GLASS       0xC007101Cu /* 75% smoked glass */
#define COL_TRACK       0xFF162235u
#define COL_BORDER_DIM  0xFF2B4162u
#define COL_CYAN        0xFF38BDF8u
#define COL_SKY         0xFF7DD3FCu
#define COL_EMERALD     0xFF34D399u
#define COL_AMBER       0xFFFBBF24u
#define COL_CORAL       0xFFF87171u
#define COL_ICE         0xFFE2E8F0u
#define COL_WHITE       0xFFF8FAFCu
#define COL_SLATE       0xFF94A3B8u
#define COL_RAIL_DIM    0xA064748Bu
#define COL_OUTLINE     0xFF040812u

/* 16x16 ARGB8888 quadcopter emblem (registered once as FPV_TEX_QUAD). */
#define _  0x00000000u
#define C  0xFF38BDF8u
#define E  0xFF34D399u
#define W  0xFFF8FAFCu
#define A  0xFFFBBF24u
static const uint32_t k_quad_icon_16x16[16 * 16] = {
    _, _, C, C, C, _, _, _, _, _, _, C, C, C, _, _,
    _, C, _, _, _, C, _, _, _, _, C, _, _, _, C, _,
    C, _, _, W, _, _, C, _, _, C, _, _, W, _, _, C,
    C, _, W, W, W, _, C, _, _, C, _, W, W, W, _, C,
    C, _, _, W, _, _, C, _, _, C, _, _, W, _, _, C,
    _, C, _, _, _, C, W, _, _, W, C, _, _, _, C, _,
    _, _, C, C, C, W, E, E, E, E, W, C, C, C, _, _,
    _, _, _, _, _, _, E, A, A, E, _, _, _, _, _, _,
    _, _, _, _, _, _, E, A, A, E, _, _, _, _, _, _,
    _, _, C, C, C, W, E, E, E, E, W, C, C, C, _, _,
    _, C, _, _, _, C, W, _, _, W, C, _, _, _, C, _,
    C, _, _, W, _, _, C, _, _, C, _, _, W, _, _, C,
    C, _, W, W, W, _, C, _, _, C, _, W, W, W, _, C,
    C, _, _, W, _, _, C, _, _, C, _, _, W, _, _, C,
    _, C, _, _, _, C, _, _, _, _, C, _, _, _, C, _,
    _, _, C, C, C, _, _, _, _, _, _, C, C, C, _, _,
};
#undef _
#undef C
#undef E
#undef W
#undef A

/* Self-contained fast sine (zero libm dependency, portable to bare-metal MCU). */
static float fast_sinf(float x)
{
    int32_t k = (int32_t)(x * (1.0f / TWO_PI_F));
    x -= (float)k * TWO_PI_F;
    if (x >  PI_F) x -= TWO_PI_F;
    if (x < -PI_F) x += TWO_PI_F;
    if (x >  (PI_F * 0.5f)) x =  PI_F - x;
    if (x < -(PI_F * 0.5f)) x = -PI_F - x;
    float x2 = x * x;
    return x * (1.0f + x2 * (-0.16666667f + x2 * (0.00833333f - 0.00019841f * x2)));
}

static float fast_cosf(float x) { return fast_sinf(x + PI_F * 0.5f); }

/* Tiny zero-libc integer formatters */
static char *put_str(char *dst, const char *s)
{
    while (*s) *dst++ = *s++;
    return dst;
}

static char *put_u32(char *dst, uint32_t v, uint32_t min_d)
{
    char tmp[12];
    uint32_t n = 0u;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v > 0u || n < min_d);
    while (n > 0u) *dst++ = tmp[--n];
    return dst;
}

static char *put_s32(char *dst, int32_t v, uint32_t min_d, bool force_plus)
{
    if (v < 0) { *dst++ = '-'; v = -v; }
    else if (force_plus) { *dst++ = '+'; }
    return put_u32(dst, (uint32_t)v, min_d);
}

static inline gsp_pt_t hud_xform(float lx, float ly, float sin_r, float cos_r)
{
    float rx = lx * cos_r - ly * sin_r;
    float ry = lx * sin_r + ly * cos_r;
    gsp_pt_t p;
    p.x = gsp_fx_from_float(CX + rx);
    p.y = gsp_fx_from_float(CY + ry);
    return p;
}

/* Build unchanging HUD card frames, side rails, icons & fixed unit tags ONCE into cache DL. */
static void build_static_chrome(fpv_hud_app_t *app)
{
    gsp_enc_t e;
    gsp_enc_init(&e, app->dl_chrome, sizeof(app->dl_chrome));

    /* 1. Top-left battery card shell */
    gsp_ui_card(&e, 14, 10, 114, 54, 8, COL_GLASS, 2, COL_EMERALD);
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(120), GSP_PX(18), "4S",
                      COL_SLATE, GSP_ALIGN_RIGHT, GSP_VALIGN_TOP);

    /* 2. Top-right RF card shell */
    gsp_ui_card(&e, 384, 10, 114, 54, 8, COL_GLASS, 2, COL_CYAN);

    /* 3. Left airspeed & Right altitude badge shells */
    gsp_ui_card(&e, 10, 121, 68, 42, 7, COL_GLASS, 2, COL_BORDER_DIM);
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(44), GSP_PX(157), "KM/H",
                      COL_CYAN, GSP_ALIGN_CENTER, GSP_VALIGN_BOTTOM);

    gsp_ui_card(&e, 434, 121, 68, 42, 7, COL_GLASS, 2, COL_BORDER_DIM);
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(468), GSP_PX(157), "ALT M",
                      COL_CYAN, GSP_ALIGN_CENTER, GSP_VALIGN_BOTTOM);

    /* 4. Bottom-left mission card + 16x16 quadcopter emblem */
    gsp_ui_card(&e, 14, 232, 184, 44, 8, COL_GLASS, 2, COL_BORDER_DIM);
    gsp_enc_blit(&e, FPV_TEX_QUAD, GSP_PX(23), GSP_PX(246), GSP_PX(16), GSP_PX(16),
                 0xFFFFFFFFu, NULL);

    /* 5. Bottom-center attitude pill shell */
    gsp_ui_card(&e, 204, 246, 104, 30, 7, COL_GLASS, 2, COL_CYAN);

    /* 6. Bottom-right sparkline card shell */
    gsp_ui_card(&e, 314, 232, 184, 44, 8, COL_GLASS, 2, COL_BORDER_DIM);
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(323), GSP_PX(254), "RF",
                      COL_CYAN, GSP_ALIGN_LEFT, GSP_VALIGN_MIDDLE);

    app->chrome_len = gsp_enc_len(&e);
    gsp_wm_cache_set(app->wm, FPV_CACHE_CHROME, app->dl_chrome, app->chrome_len);
}

/* Build 50 Hz dynamic flight-vector surface (artificial horizon, compass, tapes, reticle). */
static void build_vector_surface(fpv_hud_app_t *app)
{
    gsp_enc_t e;
    gsp_enc_init(&e, app->dl_vec, sizeof(app->dl_vec));

    float rrad  = app->roll_deg * DEG2RAD_F;
    float sin_r = fast_sinf(rrad);
    float cos_r = fast_cosf(rrad);
    float py0   = app->pitch_deg * 2.6f;

    /* 1. Top scrolling compass ribbon (x=136..376, y=10..36) */
    gsp_ui_card(&e, 136, 10, 240, 26, 5, COL_GLASS, 2, COL_BORDER_DIM);
    gsp_enc_rect(&e, GSP_PX(138), GSP_PX(34), GSP_PX(236), GSP_PX(2), COL_CYAN);

    gsp_enc_clip(&e, 140, 12, 232, 22);
    int32_t center_d = (int32_t)(app->yaw_deg * 10.0f);
    int32_t base_d   = ((center_d / 50) * 5) - 55;
    for (int32_t d = base_d; d <= base_d + 115; d += 5) {
        float diff = (float)d - app->yaw_deg;
        float fx   = CX + diff * 2.2f;
        if (fx < 142.0f || fx > 370.0f) continue;

        int32_t wd = d % 360;
        if (wd < 0) wd += 360;
        bool is_card  = (wd % 90) == 0;
        bool is_major = (wd % 15) == 0;
        float th = is_card ? 8.0f : (is_major ? 6.0f : 4.0f);
        gsp_color_t tc = is_card ? COL_AMBER : (is_major ? COL_ICE : COL_RAIL_DIM);

        gsp_enc_rect(&e, gsp_fx_from_float(fx - 1.0f), gsp_fx_from_float(34.0f - th),
                     GSP_PX(2), gsp_fx_from_float(th), tc);

        if (is_card) {
            char c[2] = { (wd == 0) ? 'N' : (wd == 90) ? 'E' : (wd == 180) ? 'S' : 'W', '\0' };
            gsp_enc_text_cstr_outline(&e, GSP_FONT_5X7, gsp_fx_from_float(fx), GSP_PX(15),
                                      c, COL_AMBER, COL_OUTLINE, GSP_ALIGN_CENTER, GSP_VALIGN_TOP);
        } else if ((wd % 30) == 0) {
            int32_t h10 = wd / 10;
            char lbl[3] = { (char)('0' + h10 / 10), (char)('0' + h10 % 10), '\0' };
            gsp_enc_text_cstr_outline(&e, GSP_FONT_5X7, gsp_fx_from_float(fx), GSP_PX(15),
                                      lbl, COL_ICE, COL_OUTLINE, GSP_ALIGN_CENTER, GSP_VALIGN_TOP);
        }
    }
    gsp_enc_reset_state(&e);

    /* Fixed amber compass heading triangle pointer */
    gsp_pt_t comp_tri[3] = {
        { GSP_PX(251), GSP_PX(37) },
        { GSP_PX(261), GSP_PX(37) },
        { GSP_PX(256), GSP_PX(43) }
    };
    gsp_enc_tris_flat(&e, GSP_TRIS_LIST, comp_tri, 3u, COL_AMBER);

    /* 2. Side scrolling airspeed & altitude tick tapes */
    gsp_enc_rect(&e, GSP_PX(104), GSP_PX(80), GSP_PX(2), GSP_PX(128), COL_RAIL_DIM);
    gsp_enc_rect(&e, GSP_PX(406), GSP_PX(80), GSP_PX(2), GSP_PX(128), COL_RAIL_DIM);

    int32_t sp_lo = (((int32_t)app->speed_kmh / 5) * 5) - 20;
    for (int32_t v = sp_lo; v <= sp_lo + 40; v += 5) {
        if (v < 0) continue;
        float fy = CY - ((float)v - app->speed_kmh) * 3.2f;
        if (fy < 82.0f || fy > 206.0f) continue;
        bool maj = (v % 10) == 0;
        int32_t tw = maj ? 10 : 5;
        gsp_enc_rect(&e, GSP_PX(104 - tw), gsp_fx_from_float(fy - 1.0f),
                     GSP_PX(tw), GSP_PX(2), maj ? COL_ICE : COL_RAIL_DIM);
    }

    int32_t al_lo = (((int32_t)app->alt_m / 10) * 10) - 30;
    for (int32_t v = al_lo; v <= al_lo + 60; v += 10) {
        float fy = CY - ((float)v - app->alt_m) * 2.2f;
        if (fy < 82.0f || fy > 206.0f) continue;
        bool maj = (v % 20) == 0;
        int32_t tw = maj ? 10 : 5;
        gsp_enc_rect(&e, GSP_PX(408), gsp_fx_from_float(fy - 1.0f),
                     GSP_PX(tw), GSP_PX(2), maj ? COL_ICE : COL_RAIL_DIM);
    }

    /* Fixed cyan pointer bars on side tapes */
    gsp_enc_rrect(&e, GSP_PX(88),  GSP_PX(140), GSP_PX(14), GSP_PX(4), GSP_PX(1),
                  COL_CYAN, GSP_PX(1), COL_OUTLINE);
    gsp_enc_rrect(&e, GSP_PX(410), GSP_PX(140), GSP_PX(14), GSP_PX(4), GSP_PX(1),
                  COL_CYAN, GSP_PX(1), COL_OUTLINE);

    /* 3. Clipped center flight attitude aperture (116..396 x 44..228) */
    gsp_enc_clip(&e, 116, 44, 280, 184);

    /* Top bank-angle reference arc (-45..+45 deg around top: 225..315 deg in screen coords) */
    gsp_enc_arc(&e, GSP_PX(256), GSP_PX(150), GSP_PX(93), GSP_PX(91),
                2250, 900, COL_RAIL_DIM, false);
    for (int32_t a = -45; a <= 45; a += 15) {
        float rad = (float)a * DEG2RAD_F;
        float sa = fast_sinf(rad), ca = fast_cosf(rad);
        float tlen = (a == 0 || a == -30 || a == 30) ? 7.0f : 4.0f;
        gsp_enc_line_halo(&e,
            gsp_fx_from_float(CX + 92.0f * sa), gsp_fx_from_float(150.0f - 92.0f * ca),
            gsp_fx_from_float(CX + (92.0f + tlen) * sa), gsp_fx_from_float(150.0f - (92.0f + tlen) * ca),
            GSP_PX(2), (a == 0) ? COL_AMBER : COL_ICE, GSP_PX(1), COL_OUTLINE, true);
    }

    /* Split rotating artificial horizon (with downward ground-reference corner hooks) */
    gsp_pt_t h_left[3] = {
        hud_xform(-112.0f, py0 + 7.0f, sin_r, cos_r),
        hud_xform(-112.0f, py0,        sin_r, cos_r),
        hud_xform( -32.0f, py0,        sin_r, cos_r)
    };
    gsp_pt_t h_right[3] = {
        hud_xform(  32.0f, py0,        sin_r, cos_r),
        hud_xform( 112.0f, py0,        sin_r, cos_r),
        hud_xform( 112.0f, py0 + 7.0f, sin_r, cos_r)
    };
    gsp_enc_poly_halo(&e, h_left,  3u, gsp_fx_from_float(2.6f), COL_CYAN,
                      GSP_PX(1), COL_OUTLINE, false, true);
    gsp_enc_poly_halo(&e, h_right, 3u, gsp_fx_from_float(2.6f), COL_CYAN,
                      GSP_PX(1), COL_OUTLINE, false, true);

    /* Graduated pitch ladder rungs (+20, +10, -10, -20 deg) */
    static const int8_t k_rungs[4] = { 20, 10, -10, -20 };
    for (int i = 0; i < 4; i++) {
        int32_t deg = k_rungs[i];
        float ly = py0 - (float)deg * 2.6f;
        if (ly < -74.0f || ly > 74.0f) continue;

        float w_in  = 24.0f;
        float w_out = (deg == 10 || deg == -10) ? 62.0f : 48.0f;
        float hook  = (deg > 0) ? 6.0f : -6.0f;
        gsp_color_t col = (deg > 0) ? COL_ICE : COL_AMBER;

        if (deg > 0) {
            gsp_pt_t bl[3] = {
                hud_xform(-w_out, ly + hook, sin_r, cos_r),
                hud_xform(-w_out, ly,        sin_r, cos_r),
                hud_xform(-w_in,  ly,        sin_r, cos_r)
            };
            gsp_pt_t br[3] = {
                hud_xform( w_in,  ly,        sin_r, cos_r),
                hud_xform( w_out, ly,        sin_r, cos_r),
                hud_xform( w_out, ly + hook, sin_r, cos_r)
            };
            gsp_enc_poly_halo(&e, bl, 3u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
            gsp_enc_poly_halo(&e, br, 3u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
        } else {
            /* Dashed dive cues */
            float w_mid = (w_in + w_out) * 0.5f;
            gsp_pt_t l1[3] = {
                hud_xform(-w_out, ly + hook, sin_r, cos_r),
                hud_xform(-w_out, ly,        sin_r, cos_r),
                hud_xform(-w_mid - 3.0f, ly, sin_r, cos_r)
            };
            gsp_pt_t l2[2] = {
                hud_xform(-w_mid + 3.0f, ly, sin_r, cos_r),
                hud_xform(-w_in,         ly, sin_r, cos_r)
            };
            gsp_pt_t r1[2] = {
                hud_xform( w_in,         ly, sin_r, cos_r),
                hud_xform( w_mid - 3.0f, ly, sin_r, cos_r)
            };
            gsp_pt_t r2[3] = {
                hud_xform( w_mid + 3.0f, ly, sin_r, cos_r),
                hud_xform( w_out, ly,        sin_r, cos_r),
                hud_xform( w_out, ly + hook, sin_r, cos_r)
            };
            gsp_enc_poly_halo(&e, l1, 3u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
            gsp_enc_poly_halo(&e, l2, 2u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
            gsp_enc_poly_halo(&e, r1, 2u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
            gsp_enc_poly_halo(&e, r2, 3u, GSP_PX(2), col, GSP_PX(1), COL_OUTLINE, false, true);
        }
    }

    /* Moving cyan bank pointer triangle on top arc */
    float cl_roll = app->roll_deg;
    if (cl_roll >  45.0f) cl_roll =  45.0f;
    if (cl_roll < -45.0f) cl_roll = -45.0f;
    float br = cl_roll * DEG2RAD_F;
    float bx = CX + 90.0f * fast_sinf(br);
    float by = 150.0f - 90.0f * fast_cosf(br);
    gsp_pt_t bank_out[3] = {
        { gsp_fx_from_float(bx),        gsp_fx_from_float(by - 1.5f) },
        { gsp_fx_from_float(bx - 6.5f), gsp_fx_from_float(by + 8.5f) },
        { gsp_fx_from_float(bx + 6.5f), gsp_fx_from_float(by + 8.5f) }
    };
    gsp_pt_t bank_in[3] = {
        { gsp_fx_from_float(bx),        gsp_fx_from_float(by + 0.5f) },
        { gsp_fx_from_float(bx - 4.5f), gsp_fx_from_float(by + 7.0f) },
        { gsp_fx_from_float(bx + 4.5f), gsp_fx_from_float(by + 7.0f) }
    };
    gsp_enc_tris_flat(&e, GSP_TRIS_LIST, bank_out, 3u, COL_OUTLINE);
    gsp_enc_tris_flat(&e, GSP_TRIS_LIST, bank_in,  3u, COL_CYAN);

    /* Fixed amber aircraft bore-sight wings (--- v ---) + emerald center pip */
    gsp_pt_t wings[6] = {
        { GSP_PX(230), GSP_PX(142) },
        { GSP_PX(246), GSP_PX(142) },
        { GSP_PX(251), GSP_PX(148) },
        { GSP_PX(256), GSP_PX(142) },
        { GSP_PX(261), GSP_PX(148) },
        { GSP_PX(266), GSP_PX(142) }
    };
    (void)wings;
    gsp_pt_t wing_l[3] = {
        { GSP_PX(230), GSP_PX(142) },
        { GSP_PX(246), GSP_PX(142) },
        { GSP_PX(252), GSP_PX(148) }
    };
    gsp_pt_t wing_r[3] = {
        { GSP_PX(260), GSP_PX(148) },
        { GSP_PX(266), GSP_PX(142) },
        { GSP_PX(282), GSP_PX(142) }
    };
    gsp_enc_poly_halo(&e, wing_l, 3u, gsp_fx_from_float(2.6f), COL_AMBER,
                      GSP_PX(1), COL_OUTLINE, false, true);
    gsp_enc_poly_halo(&e, wing_r, 3u, gsp_fx_from_float(2.6f), COL_AMBER,
                      GSP_PX(1), COL_OUTLINE, false, true);
    gsp_enc_circle(&e, GSP_PX(256), GSP_PX(142), gsp_fx_from_float(3.0f), COL_OUTLINE);
    gsp_enc_circle(&e, GSP_PX(256), GSP_PX(142), gsp_fx_from_float(1.8f), COL_EMERALD);

    gsp_enc_reset_state(&e);
    app->vec_len = gsp_enc_len(&e);
    gsp_wm_surface_submit(app->wm, FPV_SURF_VEC, app->dl_vec, app->vec_len);
}

/* Build 5-10 Hz telemetry card surface: 12B OP_CALL(chrome) + live numbers, bar, gauge, chart. */
static void build_cards_surface(fpv_hud_app_t *app)
{
    gsp_enc_t e;
    gsp_enc_init(&e, app->dl_cards, sizeof(app->dl_cards));

    /* Reuse all 7 glass cards, icons & fixed labels in ONE 12-byte opcode! */
    gsp_enc_call(&e, FPV_CACHE_CHROME, 0, 0);

    char buf[32];
    char *p;

    /* 1. Battery voltage, bar, current/mAh */
    gsp_color_t vcol = (app->batt_pct >= 45u) ? COL_EMERALD :
                       (app->batt_pct >= 20u) ? COL_AMBER : COL_CORAL;
    uint32_t vd = app->vbat_mv / 100u;
    p = put_u32(buf, vd / 10u, 1u); *p++ = '.'; p = put_u32(p, vd % 10u, 1u); *p++ = 'V'; *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_12X16, GSP_PX(22), GSP_PX(15), buf, vcol,
                      GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    gsp_ui_bar(&e, 22, 36, 94, 6, 3, app->batt_pct, 0, 100, COL_TRACK, vcol);

    p = put_u32(buf, app->curr_da / 10u, 1u); *p++ = '.'; p = put_u32(p, app->curr_da % 10u, 1u);
    p = put_str(p, "A "); p = put_u32(p, app->mah_used, 1u); *p++ = 'm'; *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(22), GSP_PX(58), buf, COL_WHITE,
                      GSP_ALIGN_LEFT, GSP_VALIGN_BOTTOM);

    /* 2. Top-right RF arc gauge + freq + RSSI */
    gsp_color_t lcol = (app->lq_pct >= 80u) ? COL_EMERALD :
                       (app->lq_pct >= 55u) ? COL_AMBER : COL_CORAL;
    gsp_ui_arc_gauge(&e, 408, 37, 17, 4, 1350, 2700, app->lq_pct, 0, 100, COL_TRACK, lcol);

    p = put_u32(buf, app->lq_pct, 2u); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(408), GSP_PX(37), buf, COL_WHITE,
                      GSP_ALIGN_CENTER, GSP_VALIGN_MIDDLE);

    p = put_u32(buf, app->freq_mhz, 4u); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_8X12, GSP_PX(490), GSP_PX(19), buf, COL_AMBER,
                      GSP_ALIGN_RIGHT, GSP_VALIGN_TOP);

    p = put_s32(buf, app->rssi_dbm, 2u, false); p = put_str(p, " dBm"); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(490), GSP_PX(55), buf, COL_SKY,
                      GSP_ALIGN_RIGHT, GSP_VALIGN_BOTTOM);

    /* 3. Airspeed & Altitude primary numeric badges */
    p = put_u32(buf, (uint32_t)(app->speed_kmh + 0.5f), 1u); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_12X16, GSP_PX(44), GSP_PX(126), buf, COL_WHITE,
                      GSP_ALIGN_CENTER, GSP_VALIGN_TOP);

    p = put_s32(buf, (int32_t)(app->alt_m + 0.5f), 1u, false); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_12X16, GSP_PX(468), GSP_PX(126), buf, COL_WHITE,
                      GSP_ALIGN_CENTER, GSP_VALIGN_TOP);

    /* 4. Bottom-left mission & timer */
    p = put_str(buf, "ACRO  SAT "); p = put_u32(p, app->sats, 1u); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(46), GSP_PX(240), buf, COL_EMERALD,
                      GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    uint32_t sec = 167u + (app->tick / 50u);
    p = put_str(buf, "H:"); p = put_u32(p, app->home_dist_m, 1u);
    p = put_str(p, "M  "); p = put_u32(p, (sec / 60u) % 100u, 2u);
    *p++ = ':'; p = put_u32(p, sec % 60u, 2u); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_8X12, GSP_PX(46), GSP_PX(255), buf, COL_WHITE,
                      GSP_ALIGN_LEFT, GSP_VALIGN_TOP);

    /* 5. Bottom-center attitude pill */
    p = put_str(buf, "R"); p = put_s32(p, (int32_t)app->roll_deg, 2u, true);
    p = put_str(p, " P");  p = put_s32(p, (int32_t)app->pitch_deg, 2u, true); *p = '\0';
    gsp_enc_text_cstr(&e, GSP_FONT_5X7, GSP_PX(256), GSP_PX(261), buf, COL_SKY,
                      GSP_ALIGN_CENTER, GSP_VALIGN_MIDDLE);

    /* 6. Bottom-right dual-series RF & Battery sparklines */
    gsp_ui_sparkline(&e, 344, 238, 146, 32, app->batt_hist, 24u, 40, 105,
                     gsp_fx_from_float(1.6f), COL_EMERALD);
    gsp_ui_sparkline(&e, 344, 238, 146, 32, app->rf_hist,   24u, 40, 105,
                     gsp_fx_from_float(2.0f), COL_CYAN);

    app->cards_len = gsp_enc_len(&e);
    gsp_wm_surface_submit(app->wm, FPV_SURF_CARDS, app->dl_cards, app->cards_len);
}

void fpv_hud_init(fpv_hud_app_t *app, gsp_wm_t *wm)
{
    app->wm          = wm;
    app->tick        = 0u;
    app->roll_deg    = 0.0f;
    app->pitch_deg   = 0.0f;
    app->yaw_deg     = 248.0f;
    app->speed_kmh   = 84.0f;
    app->alt_m       = 126.0f;
    app->vbat_mv     = 15800u;
    app->curr_da     = 184u;
    app->mah_used    = 412u;
    app->batt_pct    = 82u;
    app->lq_pct      = 97u;
    app->rssi_dbm    = -54;
    app->home_dist_m = 420u;
    app->freq_mhz    = 5806u;
    app->sats        = 14u;

    for (int i = 0; i < 24; i++) {
        app->rf_hist[i]   = (int16_t)(93 + ((i * 3) % 7));
        app->batt_hist[i] = (int16_t)(82 - (i / 8));
    }

    gsp_rect_t full = { 0, 0, (int16_t)FPV_HUD_W, (int16_t)FPV_HUD_H };
    gsp_wm_surface_create(wm, FPV_SURF_VEC,   0, full);
    gsp_wm_surface_create(wm, FPV_SURF_CARDS, 1, full);

    gsp_wm_tex_set(wm, FPV_TEX_QUAD, GSP_TEX_ARGB8888, 16u, 16u, k_quad_icon_16x16);
    build_static_chrome(app);
    build_cards_surface(app);
    build_vector_surface(app);
}

void fpv_hud_tick(fpv_hud_app_t *app, uint32_t now_ms)
{
    app->tick++;
    float t = (float)now_ms * 0.001f;

    /* Smooth FPV flight dynamics */
    app->roll_deg  = 22.0f * fast_sinf(t * 0.85f + 0.7f) + 6.0f * fast_sinf(t * 2.15f);
    app->pitch_deg = 11.5f * fast_sinf(t * 0.55f + 0.6f) + 2.5f * fast_cosf(t * 1.45f);
    app->yaw_deg  += app->roll_deg * 0.018f;
    if (app->yaw_deg < 0.0f)    app->yaw_deg += 360.0f;
    if (app->yaw_deg >= 360.0f) app->yaw_deg -= 360.0f;

    app->speed_kmh = 84.0f + 18.0f * fast_sinf(t * 0.42f) - app->pitch_deg * 0.6f;
    app->alt_m     = 126.0f + 22.0f * fast_sinf(t * 0.31f + 1.1f);

    /* Surface 0 (vector horizon/compass/tapes) updates every frame @ 50 Hz. */
    build_vector_surface(app);

    /* Surface 1 (perimeter telemetry cards) updates every 5 frames (10 Hz). */
    if ((app->tick % 5u) == 0u) {
        float load = 18.4f + 6.5f * fast_sinf(t * 0.7f);
        if (load < 4.0f) load = 4.0f;
        uint32_t sec = now_ms / 1000u;
        uint32_t sag = (uint32_t)((load - 12.0f) * 28.0f);
        uint32_t vmv = 16150u - (sec * 4u) - sag;
        if (vmv < 13800u) vmv = 13800u;
        app->vbat_mv     = (uint16_t)vmv;
        app->curr_da     = (uint16_t)(load * 10.0f);
        app->mah_used    = (uint16_t)(380u + sec * 5u);
        app->batt_pct    = (uint8_t)((vmv > 13800u) ? ((vmv - 13800u) * 100u / 2800u) : 0u);
        if (app->batt_pct > 100u) app->batt_pct = 100u;

        int32_t lq = 94 + (int32_t)(6.0f * fast_cosf(t * 0.9f));
        if (lq > 100) lq = 100;
        if (lq < 60)  lq = 60;
        app->lq_pct      = (uint8_t)lq;
        app->rssi_dbm    = (int8_t)(-54 + (int32_t)(7.0f * fast_sinf(t * 0.65f)));
        app->home_dist_m = (uint16_t)(420 + (int32_t)(85.0f * fast_sinf(t * 0.25f)));

        for (int i = 0; i < 23; i++) {
            app->rf_hist[i]   = app->rf_hist[i + 1];
            app->batt_hist[i] = app->batt_hist[i + 1];
        }
        app->rf_hist[23]   = (int16_t)app->lq_pct;
        app->batt_hist[23] = (int16_t)app->batt_pct;

        build_cards_surface(app);
    }
}
