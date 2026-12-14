#ifndef TRAMA_APP_H
#define TRAMA_APP_H

#include "trama_document.h"

#include <stdbool.h>

typedef struct {
    bool size_provided;
    int width;
    int height;
    const char *title;        // NULL = "Trama"
    unsigned long max_frames; // 0 = hasta cerrar la ventana (pruebas: N frames)
    const char *capture_path; // si no es NULL, al cerrar guarda el último frame (PNG, BMP, QOI)
    bool fullscreen;          // pantalla completa (trama.screen, --screen); Ctrl+Q la cierra
    const char *video_driver; // driver de vídeo de SDL ("kmsdrm"...); NULL: el de SDL
} TramaWindowOptions;

// Driver para la pantalla completa: "kmsdrm" si no hay escritorio (ni
// DISPLAY ni WAYLAND_DISPLAY) y SDL_VIDEODRIVER no elige otro; si no, NULL
// (pantalla completa en el escritorio). KMS/DRM dibuja directo en la tarjeta
// gráfica: sirve en una TTY, en un kiosco o en un instalador, sin X ni Wayland.
const char *trama_app_screen_driver(void);

// Fuente para el texto: TRAMA_FONT, la del tema o una del sistema. NULL si no hay.
const char *trama_app_find_font(void);

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
);

#endif
