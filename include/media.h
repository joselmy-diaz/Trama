#ifndef TRAMA_MEDIA_H
#define TRAMA_MEDIA_H

// Imágenes y videos de los documentos (<image>, <video>).
//
// page.c no sabe cómo se decodifican: usa un TramaMediaLoader. El de serie
// (trama_media_default_loader) decodifica con ThorVG (PNG, JPEG, WebP, SVG)
// y abre los videos con FFmpeg. TramaWeb pone uno que no decodifica nada: el
// navegador carga los archivos.

#include "image.h"
#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct TramaMediaLoader {
    // Carga el recurso de `node` (<image> o <video>) desde `path`, ya
    // resuelto. *resource puede quedar en NULL si el anfitrión no lo necesita.
    bool (*load)(
        const MarkupNode *node,
        const char *path,
        TramaImageResource **resource,
        char *error,
        size_t error_size
    );
    void (*release)(TramaImageResource *resource);
} TramaMediaLoader;

const TramaMediaLoader *trama_media_default_loader(void);

// Motor de ThorVG compartido por el renderer y las imágenes. Cada acquire
// exitoso necesita su release. Solo desde el hilo de la interfaz.
bool trama_graphics_acquire(void);
void trama_graphics_release(void);

// ¿La extensión es de una imagen o un video que Trama sabe abrir?
bool trama_media_is_image_path(const char *path);
bool trama_media_is_video_path(const char *path);
/** ¿El archivo de un <image> o <video> tiene un formato que Trama sabe abrir? Si no, el error. */
bool trama_media_supported(const MarkupNode *node, const char *path, char *error, size_t error_size);

#endif
