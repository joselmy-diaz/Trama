// Visor de fotogramas: las cuentas (el dibujo está en renderer_thorvg.c).
#include "frame_stats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_STATS_PERIOD 0.5   // segundos entre un texto y el siguiente

void trama_frame_stats_init(TramaFrameStats *stats, bool requested) {
    memset(stats, 0, sizeof(*stats));
    const char *env = getenv("TRAMA_FPS");
    stats->visible = requested || (env && env[0] && strcmp(env, "0") != 0);
    stats->log = env && strcmp(env, "log") == 0;
    snprintf(stats->title, sizeof(stats->title), "-- fps");
}

void trama_frame_stats_add(TramaFrameStats *stats, double now, double frame_s, double work_s) {
    if (!(frame_s > 0.0)) return;
    // Un frame que no llegó a dibujarse no tiene trabajo medido: cuenta entero.
    if (!(work_s >= 0.0) || work_s > frame_s) work_s = frame_s;
    float frame_ms = (float)(frame_s * 1000.0), work_ms = (float)(work_s * 1000.0);
    stats->frame_ms[stats->next] = frame_ms;
    stats->work_ms[stats->next] = work_ms;
    stats->next = (stats->next + 1) % TRAMA_FRAME_STATS_HISTORY;
    if (stats->count < TRAMA_FRAME_STATS_HISTORY) stats->count++;

    if (stats->window_frames == 0) stats->window_start = now - frame_s;
    stats->window_frames++;
    for (int i = 0; i < TRAMA_FRAME_PHASE_COUNT; i++) {
        stats->window_phase_ms[i] += stats->phase_s[i] * 1000.0;
        stats->phase_s[i] = 0.0;
    }
    stats->window_work_ms += work_ms;
    if (frame_ms > stats->window_worst_ms) stats->window_worst_ms = frame_ms;
    double elapsed = now - stats->window_start;
    if (elapsed < FRAME_STATS_PERIOD - 1e-6) return;   // (30 × 1/60 no llega a 0.5 justo)

    double fps = stats->window_frames / elapsed;
    snprintf(stats->title, sizeof(stats->title), "%.0f fps", fps);
    snprintf(stats->detail, sizeof(stats->detail), "%.1f ms \xC2\xB7 work %.1f ms \xC2\xB7 worst %.1f ms",
             elapsed * 1000.0 / stats->window_frames, stats->window_work_ms / stats->window_frames,
             stats->window_worst_ms);
    double n = stats->window_frames;
    const double *ph = stats->window_phase_ms;
    snprintf(stats->phases, sizeof(stats->phases),
             "layout %.1f \xC2\xB7 update %.1f \xC2\xB7 scene %.1f \xC2\xB7 raster %.1f \xC2\xB7 present %.1f",
             ph[TRAMA_FRAME_PHASE_LAYOUT] / n, ph[TRAMA_FRAME_PHASE_UPDATE] / n, ph[TRAMA_FRAME_PHASE_SCENE] / n,
             ph[TRAMA_FRAME_PHASE_RASTER] / n, ph[TRAMA_FRAME_PHASE_PRESENT] / n);
    if (stats->log) fprintf(stderr, "%s \xC2\xB7 %s \xC2\xB7 %s\n", stats->title, stats->detail, stats->phases);
    memset(stats->window_phase_ms, 0, sizeof(stats->window_phase_ms));
    stats->window_frames = 0;
    stats->window_work_ms = 0.0;
    stats->window_worst_ms = 0.0f;
}
