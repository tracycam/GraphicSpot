#ifndef GSP_WIRE_H
#define GSP_WIRE_H

#include "scene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * GraphicSpot v0.2 Standardized Serializable Wire ABI (5 Message Types)
 *
 * Declarative Commit Model:
 *   - There is NO separate SURFACE_CFG packet to lose or race against SURFACE_DL.
 *   - GSP_MSG_FRAME_SYNC carries the authoritative declarative descriptor of every
 *     visible surface (id, gen, z_order, bounds) for that frame.
 *   - RX assembles chunks strictly into staging buffers and commits atomically
 *     only when all surfaces and referenced resources for pending FRAME_SYNC match.
 * ============================================================================ */

#define GSP_WIRE_MAGIC        0x01505347u /* "GSP\x01" little-endian */
#define GSP_PKT_FLAG_KEYFRAME (1u << 0)

typedef enum {
    GSP_MSG_SURFACE_DL = 0x01,
    GSP_MSG_CACHE_DL   = 0x02,
    GSP_MSG_TEX_DEF    = 0x03,
    GSP_MSG_FRAME_SYNC = 0x04,
    GSP_MSG_RES_NACK   = 0x05
} gsp_msg_type_t;

typedef struct {
    uint32_t magic;
    uint8_t  msg_type;
    uint8_t  flags;
    uint16_t seq;
    uint16_t payload_len;
    uint16_t crc16;
    uint32_t frame_id;
} gsp_pkt_hdr_t;

typedef struct {
    uint16_t surface_id;
    uint16_t gen;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_surface_dl_t;

typedef struct {
    uint16_t dl_id;
    uint16_t ver;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_cache_dl_t;

typedef struct {
    uint16_t tex_id;
    uint16_t ver;
    uint8_t  fmt;
    uint8_t  rsv;
    uint16_t w;
    uint16_t h;
    uint16_t pad;
    uint32_t total_len;
    uint32_t offset;
} gsp_msg_tex_def_t;

/* Complete declarative descriptor for one visible surface inside FRAME_SYNC. */
typedef struct {
    uint16_t surface_id;
    uint16_t gen;
    int16_t  z_order;
    uint16_t rsv;
    int16_t  x;
    int16_t  y;
    int16_t  w;
    int16_t  h;
} gsp_sync_surf_t;

typedef struct {
    uint16_t    canvas_w;
    uint16_t    canvas_h;
    gsp_color_t clear_col;
    uint16_t    surface_count; /* followed by surface_count * gsp_sync_surf_t */
    uint16_t    rsv;
} gsp_msg_frame_sync_t;

typedef struct {
    uint8_t  res_kind; /* gsp_res_kind_t: CACHE_DL / TEX / SURFACE_DL */
    uint8_t  rsv;
    uint16_t res_id;
} gsp_msg_res_nack_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gsp_pkt_hdr_t)        == 16, "gsp_pkt_hdr_t ABI size");
_Static_assert(sizeof(gsp_msg_surface_dl_t) == 12, "gsp_msg_surface_dl_t ABI size");
_Static_assert(sizeof(gsp_msg_cache_dl_t)   == 12, "gsp_msg_cache_dl_t ABI size");
_Static_assert(sizeof(gsp_msg_tex_def_t)    == 20, "gsp_msg_tex_def_t ABI size");
_Static_assert(sizeof(gsp_sync_surf_t)      == 16, "gsp_sync_surf_t ABI size");
_Static_assert(sizeof(gsp_msg_frame_sync_t) == 12, "gsp_msg_frame_sync_t ABI size");
_Static_assert(sizeof(gsp_msg_res_nack_t)   == 4,  "gsp_msg_res_nack_t ABI size");
#endif

/* Streaming CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). */
uint16_t gsp_crc16_update(uint16_t crc, const void *data, size_t len);
uint16_t gsp_crc16_ccitt(const void *data, size_t len);

/* Transport callback: returns bytes written (< 0 on error). */
typedef int32_t (*gsp_wire_write_fn)(void *user, const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Wire TX Serializer Driver (Caller-Owned Packet Buffer -> ZERO Stack Bloat)
 * ============================================================================ */

typedef struct {
    gsp_driver_t      base;
    gsp_wire_write_fn write_fn;
    void             *write_user;
    uint8_t          *pkt_buf;
    uint16_t          mtu;              /* equals pkt_cap (>= 64) */
    uint16_t          seq;
    uint16_t          carousel_period;  /* unidirectional self-heal period in frames (0=off) */
    uint16_t          carousel_cursor;
    bool              keyframe_pending;
    bool              only_dirty_surfaces;

    uint32_t          last_frame_bytes;
    uint32_t          last_frame_pkts;
    uint64_t          total_bytes;
    uint64_t          total_pkts;
} gsp_wire_tx_t;

gsp_err_t gsp_wire_tx_init(gsp_wire_tx_t *tx, gsp_wire_write_fn write_fn, void *write_user,
                           uint8_t *pkt_buf, uint16_t pkt_cap);
void      gsp_wire_tx_request_keyframe(gsp_wire_tx_t *tx);
gsp_err_t gsp_wire_tx_handle_nack(gsp_wire_tx_t *tx, const gsp_scene_t *sc,
                                  const uint8_t *pkt, uint32_t len);

/* ============================================================================
 * Wire RX Deserializer (Pointer-Swapped Staging + Strict Atomic FRAME_SYNC)
 * ============================================================================ */

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t total_len;
    uint32_t recv_len;
    uint16_t id;
    uint16_t ver;
    uint16_t w, h;
    uint8_t  fmt;
    bool     in_use;
    bool     complete;
} gsp_rx_slot_t;

typedef struct {
    uint8_t  *arena;       /* caller-owned contiguous buffer for slots + 3 staging buffers */
    uint32_t  arena_size;  /* bytes available in arena */
    uint16_t  dl_slot_cap; /* bytes per DL slot & staging buffer (0 = auto) */
    uint16_t  tex_slot_cap;/* bytes per texture slot & staging buffer (0 = auto) */
    uint8_t   max_surfs;   /* <= GSP_MAX_SURFACES (0 = auto) */
    uint8_t   max_caches;  /* <= GSP_MAX_CACHE_DLS (0 = auto) */
    uint8_t   max_texs;    /* <= GSP_MAX_TEXTURES (0 = auto) */
} gsp_rx_cfg_t;

typedef struct {
    bool                 valid;
    uint32_t             frame_id;
    uint16_t             canvas_w;
    uint16_t             canvas_h;
    gsp_color_t          clear_col;
    uint16_t             surface_count;
    gsp_sync_surf_t      surfs[GSP_MAX_SURFACES];
} gsp_rx_pending_sync_t;

typedef struct {
    gsp_scene_t           scene;
    gsp_wire_write_fn     nack_fn;
    void                 *nack_user;
    uint16_t              nack_seq;

    uint8_t               surf_cap;
    uint8_t               cache_cap;
    uint8_t               tex_cap;
    gsp_rx_slot_t         surf_slots[GSP_MAX_SURFACES];
    gsp_rx_slot_t         cache_slots[GSP_MAX_CACHE_DLS];
    gsp_rx_slot_t         tex_slots[GSP_MAX_TEXTURES];

    /* 3 dedicated staging slots (+1 per kind, pointer-swapped O(1) on validated completion). */
    gsp_rx_slot_t         staging_surf;
    gsp_rx_slot_t         staging_cache;
    gsp_rx_slot_t         staging_tex;

    gsp_rx_pending_sync_t pending_sync;

    uint32_t              frames_presented;
    uint32_t              pkts_ok;
    uint32_t              pkts_bad_crc;
    uint32_t              pkts_bad_magic;
    uint32_t              nacks_sent;
} gsp_wire_rx_t;

gsp_err_t gsp_wire_rx_init(gsp_wire_rx_t *rx, gsp_driver_t *render_drv,
                           const gsp_rx_cfg_t *cfg,
                           gsp_wire_write_fn nack_fn, void *nack_user);

/* Feed one complete framed packet. Sets *out_frame_ready = true ONLY when a complete,
 * internally consistent frame has been atomically committed and presented. */
gsp_err_t gsp_wire_rx_feed_pkt(gsp_wire_rx_t *rx, const uint8_t *pkt, uint32_t len,
                               bool *out_frame_ready);

#ifdef __cplusplus
}
#endif

#endif /* GSP_WIRE_H */
