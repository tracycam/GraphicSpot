#ifndef EXAMPLE_DRV_CAIRO_H
#define EXAMPLE_DRV_CAIRO_H

/* Example consumer-side Linux HiDPI 1080p/4K Cairo vector driver.
 * Consumes GraphicSpot's canonical gsp_dl_iter_t directly; lives OUTSIDE GraphicSpot library! */
#include "gsp/scene.h"
#include <cairo.h>

typedef struct {
    gsp_driver_t     base;
    cairo_surface_t *surface;
    cairo_t         *cr;
    int              phys_w;
    int              phys_h;
    const char      *font_family;
    void (*draw_backdrop)(cairo_t *cr, int w, int h, void *user);
    void *backdrop_user;
} ex_cairo_drv_t;

gsp_err_t example_cairo_drv_init(ex_cairo_drv_t *cb, cairo_surface_t *surface, int phys_w, int phys_h);
void      example_cairo_drv_fini(ex_cairo_drv_t *cb);

#endif /* EXAMPLE_DRV_CAIRO_H */
