#ifndef EXAMPLE_SINK_Y6UV44A2_H
#define EXAMPLE_SINK_Y6UV44A2_H

/* Example BSP-side planar 4:1:0 Y6+UV44+A2 OSD sink (matches CH32H415 analog CVBS OSD).
 * Lives strictly OUTSIDE GraphicSpot core library! */
#include "gsp/sw.h"

typedef struct {
    uint32_t *y6_words;         /* (w * 6 / 32) u32 per line, h lines */
    uint8_t  *uv44_bytes;       /* (w / 4) bytes per line, (h / 2) lines */
    uint32_t *a2_words;         /* (w / 4 * 2 / 32) u32 per line, (h / 2) lines */
    uint16_t  y_words_per_line;
    uint16_t  uv_stride;
    uint16_t  a2_words_per_line;
} ex_y6uv44a2_planes_t;

void example_sink_y6uv44a2_init(gsp_sink_t *s, ex_y6uv44a2_planes_t *planes, uint16_t w, uint16_t h);

void example_y6uv44a2_decode_argb8888(const ex_y6uv44a2_planes_t *planes,
                                      uint16_t w, uint16_t h,
                                      const uint32_t *backdrop_argb,
                                      uint32_t *out_argb);

#endif /* EXAMPLE_SINK_Y6UV44A2_H */
