#ifndef TRAMA_DOCUMENT_RUN_H
#define TRAMA_DOCUMENT_RUN_H

// Abre un documento .trama tal cual, sin ningún lenguaje detrás: Trama ejecuta
// sus propias acciones (set, inc, render...). Lo usan el programa `trama`
// (src/cli.c) y el plugin de Kintsugi (`kintsugictl archivo.trama`).

#include <stdbool.h>

typedef struct {
    const char*   theme_path;    // NULL: tema por defecto (o TRAMA_THEME)
    bool          check_only;    // solo validar el documento
    int           width, height; // 0: ventana maximizada
    unsigned long max_frames;    // 0: hasta cerrar la ventana
    const char*   capture_path;  // NULL: sin captura
    bool          screen;        // pantalla completa; sin escritorio, con KMS/DRM (--screen)
    double        max_fps;       // límite de fotogramas por segundo (--max-fps); 0: sin límite
} TramaDocumentRunOptions;

/** 0 si todo fue bien; si no, imprime el error en stderr y devuelve 1. */
int trama_document_run(const char* path, const TramaDocumentRunOptions* options);

#endif
