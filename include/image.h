#ifndef TRAMA_IMAGE_H
#define TRAMA_IMAGE_H

// Recurso de <image> y <video> que page.c guarda en node->render_data y que
// el renderer dibuja. No depende de ThorVG ni de FFmpeg: `picture` es un
// Tvg_Paint (media.c) y `video` el reproductor de video.h.

#include <stdbool.h>

typedef enum {
    TRAMA_IMAGE_FIT_CONTAIN,
    TRAMA_IMAGE_FIT_COVER,
    TRAMA_IMAGE_FIT_FILL
} TramaImageFit;

struct TramaVideo;

typedef struct {
    // Imagen ya decodificada (Tvg_Paint de ThorVG). Cada frame se dibuja una
    // copia que comparte los píxeles. En un video, el último cuadro mostrado
    // (NULL hasta que llega el primero).
    void *picture;
    struct TramaVideo *video;
    TramaImageFit fit;
    int width;
    int height;
} TramaImageResource;

#endif
