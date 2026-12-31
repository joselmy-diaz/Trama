#ifndef TRAMA_TEXT_RENDER_H
#define TRAMA_TEXT_RENDER_H

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Fuentes (fontId de Clay): 0 la del tema; la monoespaciada se carga la
// primera vez que algo la usa, y la negrita y la cursiva (de cualquiera de las
// dos), igual.
#define TRAMA_FONT_MONO 1
#define TRAMA_FONT_BOLD 2
#define TRAMA_FONT_ITALIC 4
#define TRAMA_FONT_COUNT 8

typedef struct {
    const MarkupNode *node;
    const char *source_text;
    size_t source_length;
    size_t source_offset;
    size_t selection_start;
    size_t selection_end;
    uint16_t font_size;
    uint16_t font_id;    // TRAMA_FONT_MONO (font="mono"), TRAMA_FONT_BOLD e ITALIC, sumados
    bool underline;
    bool selectable;
    bool input;
    bool caret;
    size_t caret_offset;
    uint32_t text_index; // de un <text selectable>: cuál es en el fotograma (desde 1; 0: no lo es)
    bool strike;
} TramaTextRenderState;

#endif
