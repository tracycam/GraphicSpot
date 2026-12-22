#ifndef FPV_HUD_APP_H
#define FPV_HUD_APP_H

/*
 * Pure GraphicSpot Tactical FPV HUD Application.
 * Depends ONLY on <gsp/gsp.h> (+ <gsp/ui.h>). Zero knowledge of pixels, fonts, GPU, or wire.
 */

#include "gsp/gsp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FPV_HUD_W        512u
#define FPV_HUD_H        288u
#define FPV_LAYER_VEC    0u  /* z=0: 50 Hz artificial horizon, compass & tapes */
#define FPV_LAYER_CARDS  1u  /* z=1: 10 Hz smoked-glass telemetry cards */
#define FPV_DL_CHROME    1u  /* static card shells, icons & fixed tags (OP_CALL) */
#define FPV_DL_VEC       2u  /* dynamic 50 Hz vector Display-List */
#define FPV_DL_CARDS     3u  /* dynamic 10 Hz cards Display-List */
#define FPV_TEX_QUAD     1u  /* 16x16 quadcopter emblem */

typedef struct {
    gsp_scene_t *sc;
    uint32_t     tick;
    float        roll_deg;
    float        pitch_deg;
    float        yaw_deg;
    float        speed_kmh;
    float        alt_m;
    uint16_t     vbat_mv;
    uint16_t     curr_da;
    uint16_t     mah_used;
    uint8_t      batt_pct;
    uint8_t      lq_pct;
    int8_t       rssi_dbm;
    uint16_t     home_dist_m;
    uint16_t     freq_mhz;
    uint8_t      sats;

    int16_t      rf_hist[24];
    int16_t      batt_hist[24];

    uint8_t      dl_chrome[2048];
    uint8_t      dl_vec[4096];
    uint8_t      dl_cards[2048];
    uint32_t     chrome_len;
    uint32_t     vec_len;
    uint32_t     cards_len;
} fpv_hud_app_t;

void fpv_hud_init(fpv_hud_app_t *app, gsp_scene_t *sc);
void fpv_hud_tick(fpv_hud_app_t *app, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* FPV_HUD_APP_H */
