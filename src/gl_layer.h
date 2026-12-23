#ifndef TRAMA_GL_LAYER_H
#define TRAMA_GL_LAYER_H

// La textura de la interfaz cuando hay una capa (trama_layer.h) y la mezcla
// de las dos en la ventana. Solo se usa si la ventana tiene una capa.

#include "trama_layer.h"

#include <stdbool.h>

typedef struct TramaGlLayer TramaGlLayer;

/** Con el contexto activo. NULL (con el motivo) si falla. */
TramaGlLayer *trama_gl_layer_open(TramaGlProc proc, void *host, char *error, size_t error_size);
/** El framebuffer en el que tiene que pintar la interfaz (no cambia). */
unsigned trama_gl_layer_framebuffer(const TramaGlLayer *layer);
bool trama_gl_layer_resize(TramaGlLayer *layer, int pixel_width, int pixel_height);
/** Pinta la capa en la ventana y la interfaz encima. */
void trama_gl_layer_compose(TramaGlLayer *layer, const TramaLayer *content, const TramaLayerFrame *frame);
void trama_gl_layer_close(TramaGlLayer *layer);

#endif
