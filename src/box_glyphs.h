#ifndef BOX_GLYPHS_H
#define BOX_GLYPHS_H

// Las líneas y los bloques de una terminal (U+2500 a U+259F: ┌─┐ ▄█▒), como
// formas que llenan su celda en vez de letras: con las de la fuente quedan
// cortes entre filas y columnas. Las celdas van en píxeles enteros de la
// pantalla, así que las de al lado se tocan justo.

#include <thorvg_capi.h>

#include <stdbool.h>
#include <stdint.h>

static inline bool box_glyph(uint32_t code) {
    return code >= 0x2500 && code <= 0x259F;
}

typedef struct {
    int x0, y0, x1, y1;
} BoxCell;

// Una figura a la que se van añadiendo. Las sombras (░▒▓) son a medio color:
// van en figuras aparte (box_shade).
typedef struct {
    Tvg_Paint shape;
    float scale;      // píxeles por unidad lógica
    int line;         // grosor de una línea fina, en píxeles
    BoxCell pending;  // el último rectángulo, por si el siguiente lo alarga
} BoxPath;

/** Grosor de una línea fina para celdas de `width` píxeles. */
int box_line(float width);
/** Cuánto color lleva: 1, o 0.25, 0.5 y 0.75 en ░, ▒ y ▓. */
float box_shade(uint32_t code);
void box_add(BoxPath *path, uint32_t code, BoxCell cell);
/** Al acabar: el rectángulo que quede. */
void box_finish(BoxPath *path);

#endif
