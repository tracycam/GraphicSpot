/*
 * GraphicSpot Remote GPU UDP Sender (simulates embedded VTX / MCU running fpv_hud_app.o).
 * Streams Display Lists over UDP to ground station receiver; handles RES_NACK backchannel.
 */
#define _POSIX_C_SOURCE 200809L
#include "fpv_hud_app.h"
#include "gsp/gsp_remote.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int                fd;
    struct sockaddr_in dst;
} udp_ctx_t;

static int32_t udp_write(void *user, const uint8_t *pkt, uint32_t len)
{
    udp_ctx_t *u = (udp_ctx_t *)user;
    ssize_t n = sendto(u->fd, pkt, len, 0, (struct sockaddr *)&u->dst, sizeof(u->dst));
    return (n < 0) ? -1 : (int32_t)n;
}

static uint64_t now_ms_mono(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

int main(int argc, char **argv)
{
    const char *host   = (argc > 1) ? argv[1] : "127.0.0.1";
    int         port   = (argc > 2) ? atoi(argv[2]) : 7239;
    int         frames = (argc > 3) ? atoi(argv[3]) : 0; /* 0 = stream forever */

    udp_ctx_t u;
    memset(&u, 0, sizeof(u));
    u.fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (u.fd < 0) { perror("socket"); return 1; }
    fcntl(u.fd, F_SETFL, O_NONBLOCK);

    u.dst.sin_family = AF_INET;
    u.dst.sin_port   = htons((uint16_t)port);
    inet_pton(AF_INET, host, &u.dst.sin_addr);

    gsp_remote_tx_t tx;
    gsp_remote_tx_init(&tx, udp_write, &u, 1400u);

    gsp_wm_t wm;
    fpv_hud_app_t app;
    gsp_wm_init(&wm, FPV_HUD_W, FPV_HUD_H, &tx.base);
    fpv_hud_init(&app, &wm);

    printf("[gsp_udp_tx] Streaming unmodified fpv_hud_app to %s:%d @ 50 Hz (frames=%d)...\n",
           host, port, frames);

    uint64_t t0 = now_ms_mono();
    int sent = 0;
    while (frames <= 0 || sent < frames) {
        /* Service optional RES_NACK backchannel from ground-station viewer */
        uint8_t nbuf[64];
        ssize_t rn;
        while ((rn = recvfrom(u.fd, nbuf, sizeof(nbuf), 0, NULL, NULL)) > 0) {
            gsp_remote_tx_handle_nack(&tx, &wm, nbuf, (uint32_t)rn);
        }

        uint32_t elapsed = (uint32_t)(now_ms_mono() - t0);
        fpv_hud_tick(&app, elapsed);
        gsp_wm_present(&wm);
        sent++;

        if ((sent % 50) == 0) {
            printf("[gsp_udp_tx] frame=%d last=%uB (%u pkts) total=%.1f KB\n",
                   sent, tx.last_frame_bytes, tx.last_frame_pkts, (double)tx.total_bytes / 1024.0);
            fflush(stdout);
        }
        struct timespec req = { 0, 20 * 1000 * 1000 }; /* 50 Hz */
        nanosleep(&req, NULL);
    }

    close(u.fd);
    return 0;
}
