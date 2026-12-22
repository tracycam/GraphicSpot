#ifndef FPV_HUD_APP_H
#define FPV_HUD_APP_H

/*
 * Pure GraphicSpot Tactical FPV HUD Application.
 * Zero dependency on pixel format, framebuffer layout, OS, or local vs. remote GPU.
 */

#include "gsp/gsp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FPV_HUD_W       512u
#define FPV_HUD_H       288u
#define FPV_SURF_VEC    0u  /* z=0: 50 Hz artificial horizon, compass & tapes */
#define FPV_SURF_CARDS  1u  /* z=1: 5-10 Hz smoked-glass telemetry cards */
#define FPV_CACHE_CHROME 1u /* static card frames, icons & fixed labels */
#define FPV_TEX_QUAD    1u  /* 16x16 quadcopter emblem */

typedef struct {
    gsp_wm_t *wm;
    uint32_t  tick;
    float     roll_deg;
    float     pitch_deg;
    float     yaw_deg;
    float     speed_kmh;
    float     alt_m;
    uint16_t  vbat_mv;
    uint16_t  curr_da;
    uint16_t  mah_used;
    uint8_t   batt_pct;
    uint8_t   lq_pct;
    int8_t    rssi_dbm;
    uint16_t  home_dist_m;
    uint16_t  freq_mhz;
    uint8_t   sats;

    int16_t   rf_hist[24];
    int16_t   batt_hist[24];

    /* Display-list backing buffers owned by app (zero malloc!) */
    uint8_t   dl_chrome[2048];
    uint8_t   dl_vec[4096];
    uint8_t   dl_cards[2048];
    uint32_t  chrome_len;
    uint32_t  vec_len;
    uint32_t  cards_len;
} fpv_hud_app_t;

void fpv_hud_init(fpv_hud_app_t *app, gsp_wm_t *wm);

/* Advance simulated flight kinematics and submit updated Display Lists to WM. */
void fpv_hud_tick(fpv_hud_app_t *app, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* FPV_HUD_APP_H */
