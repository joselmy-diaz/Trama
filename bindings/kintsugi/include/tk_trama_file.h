#ifndef TK_TRAMA_FILE_H
#define TK_TRAMA_FILE_H

// Abre un documento .trama tal cual, sin la VM de Kintsugi: Trama ejecuta
// sus propias acciones (set, inc, render...). Es lo que hace
// `kintsugictl archivo.trama`. No depende de la VM ni del lenguaje.

#include <stdbool.h>

typedef struct {
    const char*   theme_path;    // NULL: tema por defecto (o TRAMA_THEME)
    bool          check_only;    // solo validar el documento
    int           width, height; // 0: ventana maximizada
    unsigned long max_frames;    // 0: hasta cerrar la ventana
    const char*   capture_path;  // NULL: sin captura
    bool          screen;        // pantalla completa; sin escritorio, con KMS/DRM (--screen)
    double        max_fps;       // límite de fotogramas por segundo (--max-fps); 0: sin límite
} TkTramaFileOptions;

/** 0 si todo fue bien; si no, imprime el error en stderr y devuelve 1. */
int tk_trama_file_run(const char* path, const TkTramaFileOptions* options);

#endif
