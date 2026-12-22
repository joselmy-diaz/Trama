// Visor de fotogramas: las cuentas (anillo, fps y textos cada medio segundo).

#include "frame_stats.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    TramaFrameStats stats;
    unsetenv("TRAMA_FPS");
    trama_frame_stats_init(&stats, false);
    assert(!stats.visible && stats.count == 0);
    trama_frame_stats_init(&stats, true);
    assert(stats.visible);
    setenv("TRAMA_FPS", "0", 1);
    trama_frame_stats_init(&stats, false);
    assert(!stats.visible);
    setenv("TRAMA_FPS", "1", 1);
    trama_frame_stats_init(&stats, false);
    assert(stats.visible);
    assert(strcmp(stats.title, "-- fps") == 0);

    // 30 frames de 1/60 s (4 ms de trabajo): todavía no pasó medio segundo.
    double now = 100.0;
    for (int i = 0; i < 29; i++) {
        now += 1.0 / 60.0;
        trama_frame_stats_add(&stats, now, 1.0 / 60.0, 0.004);
    }
    assert(strcmp(stats.title, "-- fps") == 0);
    now += 1.0 / 60.0;
    trama_frame_stats_add(&stats, now, 1.0 / 60.0, 0.004);
    assert(strcmp(stats.title, "60 fps") == 0);
    assert(strstr(stats.detail, "16.7 ms") && strstr(stats.detail, "work 4.0 ms"));
    assert(stats.count == 30 && stats.next == 30);

    // Un frame lento sale como el peor; uno sin dibujar (trabajo negativo o
    // mayor que el frame) cuenta entero.
    now += 0.05;
    trama_frame_stats_add(&stats, now, 0.05, -1.0);
    assert(stats.work_ms[30] == stats.frame_ms[30]);
    for (int i = 0; i < 30; i++) {
        now += 1.0 / 60.0;
        trama_frame_stats_add(&stats, now, 1.0 / 60.0, 0.004);
    }
    assert(strstr(stats.detail, "worst 50.0 ms"));

    // El anillo se queda con los últimos 120.
    for (int i = 0; i < 500; i++) {
        now += 0.01;
        trama_frame_stats_add(&stats, now, 0.01, 0.002);
    }
    assert(stats.count == TRAMA_FRAME_STATS_HISTORY);
    assert(stats.frame_ms[(stats.next + TRAMA_FRAME_STATS_HISTORY - 1) % TRAMA_FRAME_STATS_HISTORY] == 10.0f);
    assert(strcmp(stats.title, "100 fps") == 0);
    // Un frame de duración 0 no cuenta.
    unsigned count = stats.next;
    trama_frame_stats_add(&stats, now, 0.0, 0.0);
    assert(stats.next == count);
    puts("frame stats tests passed");
    return 0;
}
