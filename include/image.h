#ifndef TRAMA_IMAGE_H
#define TRAMA_IMAGE_H

#include <blend2d.h>

typedef enum {
    TRAMA_IMAGE_FIT_CONTAIN,
    TRAMA_IMAGE_FIT_COVER,
    TRAMA_IMAGE_FIT_FILL
} TramaImageFit;

typedef struct {
    BLImageCore bitmap;
    TramaImageFit fit;
    int width;
    int height;
} TramaImageResource;

#endif
