#ifndef TRAMA_PNG_WRITER_H
#define TRAMA_PNG_WRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Guarda píxeles ARGB8888 premultiplicados (los del canvas) como PNG RGBA,
// BMP o QOI según la extensión de `path` (PNG si no es .bmp ni .qoi). Sin
// dependencias: el PNG va sin comprimir; QOI comprime sin pérdida.
bool trama_write_image(
    const char *path,
    const uint32_t *pixels,
    int width,
    int height,
    size_t stride_pixels
);

#endif
