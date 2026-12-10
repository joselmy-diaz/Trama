#ifndef TRAMA_LAYOUT_BYTECODE_H
#define TRAMA_LAYOUT_BYTECODE_H

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TRAMA_BYTECODE_MAX_BYTES (MARKUP_MAX_NODES * 8)

typedef enum {
    TRAMA_BYTECODE_OPEN_ELEMENT = 1,
    TRAMA_BYTECODE_DRAW_ELEMENT,
    TRAMA_BYTECODE_CLOSE_ELEMENT,
    TRAMA_BYTECODE_OPEN_GRID_ROW
} TramaBytecodeOpcode;

typedef struct {
    uint8_t bytes[TRAMA_BYTECODE_MAX_BYTES];
    size_t length;
    const MarkupNode *nodes[MARKUP_MAX_NODES];
    size_t node_count;
} TramaBytecode;

bool trama_bytecode_compile(
    const MarkupNode *root,
    TramaBytecode *program,
    char *error,
    size_t error_size
);
bool trama_bytecode_compile_at_width(
    const MarkupNode *root,
    TramaBytecode *program,
    unsigned viewport_width,
    char *error,
    size_t error_size
);

#endif
