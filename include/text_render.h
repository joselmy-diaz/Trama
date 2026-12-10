#ifndef TRAMA_TEXT_RENDER_H
#define TRAMA_TEXT_RENDER_H

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const MarkupNode *node;
    const char *source_text;
    size_t source_length;
    size_t source_offset;
    size_t selection_start;
    size_t selection_end;
    uint16_t font_size;
    bool underline;
    bool selectable;
    bool input;
    bool caret;
    size_t caret_offset;
} TramaTextRenderState;

#endif
