/*
 * GraphicSpot Ground-Station Remote GPU UDP Receiver (example consumer).
 * Uses caller-supplied Arena + external Cairo adapter; supports live X11 or headless PNG.
 */
#define _POSIX_C_SOURCE 200809L
#include "gsp/wire.h"
#include "../adapters/drv_cairo.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifdef GSP_HAS_X11
#include <X11/Xlib.h>
#include <cairo-xlib.h>
#endif

typedef struct {
    int                fd;
    struct sockaddr_in peer;
    bool               has_peer;
} rx_udp_t;

static int32_t rx_nack_send(void *user, const uint8_t *pkt, uint32_t len)
{
    rx_udp_t *u = (rx_udp_t *)user;
    if (!u->has_peer) return 0;
    ssize_t n = sendto(u->fd, pkt, len, 0, (struct sockaddr *)&u->peer, sizeof(u->peer));
    return (n < 0) ? -1 : (int32_t)n;
}

static void viewer_backdrop(cairo_t *cr, int w, int h, void *user)
{
    (void)w; (void)user;
    cairo_pattern_t *sky = cairo_pattern_create_linear(0, 0, 0, h);
    cairo_pattern_add_color_stop_rgb(sky, 0.0,  0.06, 0.13, 0.26);
    cairo_pattern_add_color_stop_rgb(sky, 0.58, 0.48, 0.44, 0.44);
    cairo_pattern_add_color_stop_rgb(sky, 0.60, 0.16, 0.23, 0.20);
    cairo_pattern_add_color_stop_rgb(sky, 1.0,  0.07, 0.11, 0.11);
    cairo_set_source(cr, sky);
    cairo_paint(cr);
    cairo_pattern_destroy(sky);
}

int main(int argc, char **argv)
{
    int port = 7239, w = 1280, h = 720, max_f = 0;
    const char *out_png = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) w = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) h = atoi(argv[++i]);
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) max_f = atoi(argv[++i]);
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_png = argv[++i];
    }

    rx_udp_t u;
    memset(&u, 0, sizeof(u));
    u.fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (u.fd < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(u.fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct timeval tv = { 0, 25000 }; /* 25 ms idle tick for lost-COMMIT / lost-NACK recovery */
    setsockopt(u.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in baddr;
    memset(&baddr, 0, sizeof(baddr));
    baddr.sin_family      = AF_INET;
    baddr.sin_port        = htons((uint16_t)port);
    baddr.sin_addr.s_addr = INADDR_ANY;
    if (bind(u.fd, (struct sockaddr *)&baddr, sizeof(baddr)) < 0) {
        perror("bind"); close(u.fd); return 1;
    }

    cairo_surface_t *csurf = NULL;
#ifdef GSP_HAS_X11
    Display *dpy = NULL;
    Window   win = 0;
    if (!out_png && getenv("DISPLAY")) {
        dpy = XOpenDisplay(NULL);
        if (dpy) {
            int scr = DefaultScreen(dpy);
            win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, (unsigned)w, (unsigned)h, 0, 0, 0);
            XStoreName(dpy, win, "GraphicSpot Remote GPU Viewer");
            XMapWindow(dpy, win);
            XFlush(dpy);
            csurf = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, scr), w, h);
        }
    }
#endif
    if (!csurf) csurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);

    ex_cairo_drv_t cb;
    example_cairo_drv_init(&cb, csurf, w, h);
    cb.draw_backdrop = viewer_backdrop;

    static uint8_t arena[196608];
    gsp_rx_cfg_t rcfg = { arena, sizeof(arena), 8192u, 16384u, 8u, 4u };
    gsp_wire_rx_t rx;
    gsp_wire_rx_init(&rx, &cb.base, &rcfg, rx_nack_send, &u);

    printf("[gsp_udp_viewer] Listening on UDP :%d (%dx%d, mode=%s)\n",
           port, w, h, out_png ? "headless-png" : "x11/image");
    fflush(stdout);

    uint8_t pkt[2048];
    while (max_f <= 0 || (int)rx.frames_presented < max_f) {
        socklen_t plen = sizeof(u.peer);
        ssize_t n = recvfrom(u.fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&u.peer, &plen);
        if (n <= 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) gsp_wire_rx_tick(&rx);
            continue;
        }
        u.has_peer = true;
        bool ready = false;
        gsp_wire_rx_feed_pkt(&rx, pkt, (uint32_t)n, &ready);
        if (ready) {
#ifdef GSP_HAS_X11
            if (dpy) XFlush(dpy);
#endif
            if ((rx.frames_presented % 25u) == 0u || (max_f > 0 && (int)rx.frames_presented == max_f)) {
                printf("[gsp_udp_viewer] epoch=0x%X t=%u rendered=%u skipped=%u pkts_ok=%u stale=%u nacks=%u\n",
                       rx.epoch, rx.committed_t, rx.frames_presented, rx.frames_skipped,
                       rx.pkts_ok, rx.pkts_stale, rx.nacks_sent);
                fflush(stdout);
            }
        }
    }

    if (out_png) {
        cairo_surface_write_to_png(csurf, out_png);
        printf("[gsp_udp_viewer] Saved %s\n", out_png);
    }
    example_cairo_drv_fini(&cb);
    cairo_surface_destroy(csurf);
#ifdef GSP_HAS_X11
    if (dpy) XCloseDisplay(dpy);
#endif
    close(u.fd);
    return 0;
}
