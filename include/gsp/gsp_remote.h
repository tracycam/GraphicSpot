#ifndef GSP_REMOTE_H
#define GSP_REMOTE_H

#include "gsp_wm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Transport callback: returns bytes sent (< 0 on error). */
typedef int32_t (*gsp_wire_write_fn)(void *user, const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Remote GPU TX Backend (Embedded / App Side -> Wire Stream)
 * ============================================================================ */

typedef struct {
    gsp_backend_t     base;
    gsp_wire_write_fn write_fn;
    void             *write_user;
    uint16_t          mtu;              /* max wire packet size incl. 16B header (default 1400) */
    uint16_t          seq;
    uint16_t          carousel_period;  /* frames between unidirectional resource refresh (0=off) */
    uint16_t          carousel_cursor;
    bool              keyframe_pending;
    bool              only_dirty_surfaces;

    /* Per-frame & lifetime wire telemetry */
    uint32_t          last_frame_bytes;
    uint32_t          last_frame_pkts;
    uint64_t          total_bytes;
    uint64_t          total_pkts;
} gsp_remote_tx_t;

void gsp_remote_tx_init(gsp_remote_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                        uint16_t mtu);

/* Force full resync of all surface configs, caches, and textures on next frame. */
void gsp_remote_tx_request_keyframe(gsp_remote_tx_t *tx);

/* Handle optional backchannel RES_NACK packet from receiver. */
gsp_err_t gsp_remote_tx_handle_nack(gsp_remote_tx_t *tx, const gsp_wm_t *wm,
                                    const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Remote GPU RX Receiver (Ground Station / PC / Secondary GPU Side)
 * ============================================================================ */

#ifndef GSP_RX_DL_BUF_SIZE
#define GSP_RX_DL_BUF_SIZE   8192u
#endif

#ifndef GSP_RX_TEX_BUF_SIZE
#define GSP_RX_TEX_BUF_SIZE  16384u
#endif

typedef struct {
    uint8_t  buf[GSP_RX_DL_BUF_SIZE];
    uint32_t total_len;
    uint32_t recv_len;
    uint16_t id;
    uint16_t ver;
    bool     in_use;
    bool     complete;
} gsp_rx_dl_slot_t;

typedef struct {
    uint8_t  buf[GSP_RX_TEX_BUF_SIZE];
    uint32_t total_len;
    uint32_t recv_len;
    uint16_t id;
    uint16_t ver;
    uint16_t w, h;
    uint8_t  fmt;
    bool     in_use;
    bool     complete;
} gsp_rx_tex_slot_t;

typedef struct {
    gsp_wm_t          wm;               /* reconstructed remote scene */
    gsp_wire_write_fn nack_fn;          /* optional backchannel for RES_NACK */
    void             *nack_user;
    uint16_t          nack_seq;

    gsp_rx_dl_slot_t  surf_slots[GSP_MAX_SURFACES];
    gsp_rx_dl_slot_t  cache_slots[GSP_MAX_CACHE_DLS];
    gsp_rx_tex_slot_t tex_slots[GSP_MAX_TEXTURES];

    uint32_t          frames_presented;
    uint32_t          pkts_ok;
    uint32_t          pkts_bad_crc;
    uint32_t          pkts_bad_magic;
    uint32_t          nacks_sent;
} gsp_remote_rx_t;

void gsp_remote_rx_init(gsp_remote_rx_t *rx, gsp_backend_t *render_backend,
                        gsp_wire_write_fn nack_fn, void *nack_user);

/* Feed one complete framed packet (e.g., UDP datagram or framed UART packet).
 * Returns GSP_OK on valid packet; sets *out_frame_ready = true when FRAME_SYNC rendered. */
gsp_err_t gsp_remote_rx_feed_pkt(gsp_remote_rx_t *rx, const uint8_t *pkt, uint32_t len,
                                 bool *out_frame_ready);

#ifdef __cplusplus
}
#endif

#endif /* GSP_REMOTE_H */
