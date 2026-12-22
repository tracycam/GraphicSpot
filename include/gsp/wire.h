#ifndef GSP_WIRE_H
#define GSP_WIRE_H

#include "scene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * GraphicSpot v0.3 Standardized Serializable Wire ABI (3 Messages Only!)
 *
 *   1. GSP_MSG_OBJ    : transport immutable versioned objects (DL | TEX)
 *   2. GSP_MSG_COMMIT : atomic declarative scene snapshot S(epoch, t)
 *   3. GSP_MSG_NACK   : pull missing (kind, id, want_ver) with resume_off
 * ============================================================================ */

#define GSP_WIRE_MAGIC        0x01505347u /* "GSP\x01" little-endian */
#define GSP_PKT_FLAG_KEYFRAME (1u << 0)

typedef enum {
    GSP_MSG_OBJ    = 0x01,
    GSP_MSG_COMMIT = 0x02,
    GSP_MSG_NACK   = 0x03
} gsp_msg_type_t;

typedef struct {
    uint32_t magic;
    uint8_t  msg_type;
    uint8_t  flags;
    uint16_t payload_len;
    uint32_t epoch;       /* sender timeline / boot epoch (non-zero) */
    uint16_t crc16;       /* CRC-16/CCITT-FALSE over header(crc16=0) + payload */
    uint16_t rsv;
} gsp_pkt_hdr_t;

typedef struct {
    uint8_t  kind;        /* GSP_OBJ_DL | GSP_OBJ_TEX */
    uint8_t  fmt;         /* TEX: gsp_tex_fmt_t; DL: 0 */
    uint16_t id;
    uint32_t ver;         /* birth frame_id t (> 0) */
    uint16_t w;           /* TEX width; DL: 0 */
    uint16_t h;           /* TEX height; DL: 0 */
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_obj_t;

typedef struct {
    uint16_t layer_id;
    uint16_t dl_id;       /* 0 = empty layer */
    int16_t  z_order;
    uint16_t rsv;
    int16_t  x;
    int16_t  y;
    int16_t  w;
    int16_t  h;
} gsp_commit_layer_t;

typedef struct {
    uint32_t    frame_id;    /* strictly monotonic t (1, 2, 3, ...) within epoch */
    uint16_t    canvas_w;
    uint16_t    canvas_h;
    gsp_color_t clear_col;
    uint16_t    layer_count; /* followed by layer_count * gsp_commit_layer_t */
    uint16_t    ref_count;   /* followed by ref_count * gsp_obj_ref_t */
} gsp_msg_commit_t;

typedef struct {
    uint8_t  kind;        /* GSP_OBJ_DL | GSP_OBJ_TEX | GSP_OBJ_COMMIT */
    uint8_t  rsv;
    uint16_t id;
    uint32_t want_ver;
    uint32_t resume_off;  /* contiguous byte offset RX already holds in staging (or 0) */
} gsp_msg_nack_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gsp_pkt_hdr_t)      == 16, "gsp_pkt_hdr_t ABI size");
_Static_assert(sizeof(gsp_msg_obj_t)      == 20, "gsp_msg_obj_t ABI size");
_Static_assert(sizeof(gsp_commit_layer_t) == 16, "gsp_commit_layer_t ABI size");
_Static_assert(sizeof(gsp_msg_commit_t)   == 16, "gsp_msg_commit_t ABI size");
_Static_assert(sizeof(gsp_msg_nack_t)     == 12, "gsp_msg_nack_t ABI size");
#endif

/* Streaming CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). */
uint16_t gsp_crc16_update(uint16_t crc, const void *data, size_t len);
uint16_t gsp_crc16_ccitt(const void *data, size_t len);

/* Transport callback: returns bytes written (< 0 on error). */
typedef int32_t (*gsp_wire_write_fn)(void *user, const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Wire TX Serializer Driver (Zero-Stack Caller Packet Buffer, Commit-Only TX)
 * ============================================================================ */

typedef struct {
    gsp_driver_t      base;
    gsp_wire_write_fn write_fn;
    void             *write_user;
    uint8_t          *pkt_buf;
    uint16_t          mtu;              /* equals pkt_cap (>= 64) */
    uint16_t          carousel_period;  /* unidirectional self-heal period in frames (0=off) */
    uint16_t          carousel_cursor;
    bool              keyframe_pending;
    bool              has_last_snap;
    gsp_snapshot_t    last_snap;        /* sealed copy of latest snapshot for NACK(COMMIT)/heartbeat */

    uint32_t          last_frame_bytes;
    uint32_t          last_frame_pkts;
    uint64_t          total_bytes;
    uint64_t          total_pkts;
} gsp_wire_tx_t;

gsp_err_t gsp_wire_tx_init(gsp_wire_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                           uint8_t *pkt_buf, uint16_t pkt_cap);
void      gsp_wire_tx_request_keyframe(gsp_wire_tx_t *tx);
/* Optional heartbeat for idle event-driven UIs: re-emits latest sealed COMMIT packet. */
gsp_err_t gsp_wire_tx_send_heartbeat(gsp_wire_tx_t *tx);
gsp_err_t gsp_wire_tx_handle_nack(gsp_wire_tx_t *tx, const gsp_scene_t *sc,
                                  const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Wire RX Deserializer (Monotonic (epoch, t), Staging Swap, Zero IR Coupling)
 * ============================================================================ */

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t total_len;
    uint32_t recv_len;
    uint32_t ver;
    uint16_t id;
    uint16_t w, h;
    uint8_t  fmt;
    bool     in_use;
    bool     complete;
} gsp_rx_slot_t;

typedef struct {
    uint8_t  *arena;       /* caller-owned buffer for DL/TEX pool + 2 staging buffers */
    uint32_t  arena_size;
    uint16_t  dl_slot_cap; /* bytes per DL object slot & staging (0 = auto) */
    uint16_t  tex_slot_cap;/* bytes per TEX object slot & staging (0 = auto) */
    uint8_t   max_dls;     /* <= GSP_MAX_DLS (0 = auto) */
    uint8_t   max_texs;    /* <= GSP_MAX_TEXTURES (0 = auto) */
} gsp_rx_cfg_t;

typedef struct {
    bool               valid;
    uint32_t           epoch;
    uint32_t           frame_id;
    uint16_t           canvas_w;
    uint16_t           canvas_h;
    gsp_color_t        clear_col;
    uint16_t           layer_count;
    uint16_t           ref_count;
    gsp_commit_layer_t layers[GSP_MAX_LAYERS];
    gsp_obj_ref_t      refs[GSP_MAX_SNAPSHOT_REFS];
} gsp_rx_pending_t;

typedef struct {
    gsp_scene_t       scene;
    gsp_wire_write_fn nack_fn;
    void             *nack_user;

    uint32_t          epoch;
    uint32_t          prev_epoch;   /* blocks delayed ghost packets from departed epoch */
    uint32_t          committed_t;  /* strictly monotonic committed frame_id within epoch */
    uint32_t          max_obj_ver;  /* highest completed OBJ ver in current epoch */

    uint8_t           dl_cap;
    uint8_t           tex_cap;
    gsp_rx_slot_t     dl_slots[GSP_MAX_DLS];
    gsp_rx_slot_t     tex_slots[GSP_MAX_TEXTURES];
    gsp_rx_slot_t     staging_dl;   /* +1 staging buffer for O(1) pointer swap */
    gsp_rx_slot_t     staging_tex;  /* +1 staging buffer for O(1) pointer swap */

    gsp_rx_pending_t  pending;

    uint32_t          frames_presented;
    uint32_t          frames_skipped;
    uint32_t          pkts_ok;
    uint32_t          pkts_stale;
    uint32_t          pkts_bad_crc;
    uint32_t          pkts_bad_magic;
    uint32_t          nacks_sent;
} gsp_wire_rx_t;

gsp_err_t gsp_wire_rx_init(gsp_wire_rx_t *rx, gsp_driver_t *render_drv,
                           const gsp_rx_cfg_t *cfg,
                           gsp_wire_write_fn nack_fn, void *nack_user);

/* Feed one complete framed packet. Sets *out_frame_ready = true ONLY when a complete,
 * internally consistent, strictly newer snapshot S(epoch, t) commits and presents. */
gsp_err_t gsp_wire_rx_feed_pkt(gsp_wire_rx_t *rx, const uint8_t *pkt, uint32_t len,
                               bool *out_frame_ready);

/* Periodic idle/timeout hook (zero OS timer dependency in core): re-NACKs missing
 * objects for an incomplete pending snapshot, or pulls latest COMMIT if an idle
 * OBJ(ver > committed_t) completed without its trailing COMMIT packet. */
void      gsp_wire_rx_tick(gsp_wire_rx_t *rx);

#ifdef __cplusplus
}
#endif

#endif /* GSP_WIRE_H */
