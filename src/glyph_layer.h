#ifndef GLYPH_LAYER_H
#define GLYPH_LAYER_H

// Letras ya dibujadas, para el texto en celdas (renderer_thorvg.c). ThorVG
// rellena cada letra como una figura en cada fotograma; en una terminal que
// cambia entera son miles. Aquí cada una se dibuja una vez, en una máscara, y
// un bloque de texto seguido (con sus fondos) se compone en una imagen, que va
// a la escena como una sola pieza.
//
// Todo en píxeles de la pantalla.

#include "clay.h"

#include <thorvg_capi.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct GlyphLayer GlyphLayer;
typedef struct GlyphMask GlyphMask;

// Lo que distingue a una letra de otra. Se compara entera: a cero antes de
// rellenarla (memset).
typedef struct {
    uint32_t code, letter;     // letter: en un acento, la letra que lleva debajo
    float size;
    uint16_t font_id;
    uint8_t kind;              // de quien la dibuja
    uint8_t phase;             // en qué cuarto de píxel empieza
    int16_t width, height, base;   // la celda, si lo dibujado depende de ella
    int16_t line;
} GlyphKey;

GlyphLayer *glyph_layer_new(void);
void glyph_layer_free(GlyphLayer *layer);
/** Al empezar un fotograma: con otra escala las letras son otras. */
void glyph_layer_begin(GlyphLayer *layer, float scale);

/** La letra, si ya está. */
const GlyphMask *glyph_layer_find(GlyphLayer *layer, const GlyphKey *key);
/** La dibuja: `paint` (blanco, en unidades lógicas; pasa a ser suyo) en un
 *  lienzo de width x height con el origen en (left, top). NULL si no se pudo. */
const GlyphMask *glyph_layer_add(GlyphLayer *layer, const GlyphKey *key, Tvg_Paint paint, int left, int top,
                                 int width, int height);

// El bloque: lo que se va poniendo, en orden.
bool glyph_layer_open(const GlyphLayer *layer);
void glyph_layer_put(GlyphLayer *layer, const GlyphMask *mask, int x, int y, Clay_Color color);
void glyph_layer_rect(GlyphLayer *layer, int x0, int y0, int x1, int y1, Clay_Color color);
/** Lo cierra: su sitio en la escena queda en `parent`, vacío hasta componerlo.
 *  `clip` (x0, y0, x1, y1): lo que se ve de él. false: sin memoria. */
bool glyph_layer_close(GlyphLayer *layer, Tvg_Paint parent, const int clip[4]);
/** Compone los bloques del fotograma, solo lo que cae en `area` (lo que se va
 *  a volver a pintar). `gpu`: con el orden de colores de OpenGL. */
bool glyph_layer_compose(GlyphLayer *layer, const int area[4], bool gpu);

#endif
