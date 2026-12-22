#ifndef GSP_CAIRO_H
#define GSP_CAIRO_H

#include "gsp_wm.h"
#include <cairo.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Optional HiDPI vector backend (1080p/4K PC Ground Station Remote GPU) powered by Cairo. */
typedef struct {
    gsp_backend_t    base;
    cairo_surface_t *surface;
    cairo_t         *cr;
    int              phys_w;
    int              phys_h;
    const char      *font_family; /* default: "DejaVu Sans Mono" */
    /* Optional backdrop callback invoked after clear, before surfaces (e.g., camera feed / sky). */
    void (*draw_backdrop)(cairo_t *cr, int w, int h, void *user);
    void *backdrop_user;
} gsp_cairo_backend_t;

gsp_err_t gsp_cairo_backend_init(gsp_cairo_backend_t *cb, cairo_surface_t *surface,
                                 int phys_w, int phys_h);
void      gsp_cairo_backend_fini(gsp_cairo_backend_t *cb);

#ifdef __cplusplus
}
#endif

#endif /* GSP_CAIRO_H */
