#ifndef TRAMA_FRAME_STATS_H
#define TRAMA_FRAME_STATS_H

// Visor de fotogramas: cuánto tarda cada frame. Lo dibuja el renderer encima
// de todo (arriba a la izquierda). Se activa con la opción `fps` de
// trama.window, con TRAMA_FPS=1 o con F3. Guarda los últimos frames en un
// anillo y renueva el texto dos veces por segundo, así que mirarlo no cuesta:
// un número que cambia en cada frame no se puede leer y obliga a medir y
// dibujar texto nuevo siempre.

#include <stdbool.h>

enum { TRAMA_FRAME_STATS_HISTORY = 120 };

// Partes del trabajo de un frame (la tercera línea del visor).
typedef enum {
    TRAMA_FRAME_PHASE_LAYOUT,   // construir la interfaz y el layout (Clay)
    TRAMA_FRAME_PHASE_UPDATE,   // el documento: scripts, recargas
    TRAMA_FRAME_PHASE_SCENE,    // pasar los comandos a una escena de ThorVG
    TRAMA_FRAME_PHASE_RASTER,   // ThorVG pinta la escena (draw + sync)
    TRAMA_FRAME_PHASE_PRESENT,  // llevar los píxeles a la pantalla (con el vsync)
    TRAMA_FRAME_PHASE_COUNT
} TramaFramePhase;

typedef struct {
    bool visible;
    // Anillo: el frame más nuevo está en next - 1.
    float frame_ms[TRAMA_FRAME_STATS_HISTORY];   // de un frame al siguiente
    float work_ms[TRAMA_FRAME_STATS_HISTORY];    // de eso, trabajando (sin esperar al vsync)
    unsigned next;
    unsigned count;
    // Medio segundo en curso: de aquí salen los textos.
    double window_start;
    unsigned window_frames;
    double window_work_ms;
    float window_worst_ms;
    char title[32];    // "60 fps"
    char detail[96];   // "16.7 ms · work 4.2 ms · worst 18.1 ms"
    // Partes: las del frame en curso y la suma del medio segundo.
    double phase_s[TRAMA_FRAME_PHASE_COUNT];
    double window_phase_ms[TRAMA_FRAME_PHASE_COUNT];
    char phases[128];  // "layout 1.2 · update 0.3 · scene 0.8 · raster 3.1 · present 0.4"
    bool log;          // TRAMA_FPS=log: además, cada medio segundo a stderr
} TramaFrameStats;

// Visible si `requested` o si TRAMA_FPS está puesto (y no es "0").
// TRAMA_FPS=log escribe también las líneas en stderr (para medir sin mirar).
void trama_frame_stats_init(TramaFrameStats *stats, bool requested);

// Un frame más: `now` (segundos, CLOCK_MONOTONIC) es cuando empieza el
// siguiente; `frame_s`, lo que duró; `work_s`, la parte trabajando.
void trama_frame_stats_add(TramaFrameStats *stats, double now, double frame_s, double work_s);

// Suma `seconds` a una parte del frame en curso (la cuenta trama_frame_stats_add).
static inline void trama_frame_stats_phase(TramaFrameStats *stats, TramaFramePhase phase, double seconds) {
    if (seconds > 0.0) stats->phase_s[phase] += seconds;
}

#endif
