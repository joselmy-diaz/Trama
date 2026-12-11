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
} TramaWindowOptions;

// Fuente para el texto: TRAMA_FONT, la del tema o una del sistema. NULL si no hay.
const char *trama_app_find_font(void);

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
);

#endif
