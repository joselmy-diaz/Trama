#ifndef TRAMA_LAYOUT_BYTECODE_H
#define TRAMA_LAYOUT_BYTECODE_H

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    TRAMA_BYTECODE_OPEN_ELEMENT = 1,
    TRAMA_BYTECODE_DRAW_ELEMENT,
    TRAMA_BYTECODE_CLOSE_ELEMENT,
    TRAMA_BYTECODE_OPEN_GRID_ROW
} TramaBytecodeOpcode;

typedef struct {
    TramaBytecodeOpcode opcode;
    const MarkupNode *node;   // NULL en CLOSE_ELEMENT
} TramaBytecodeInstruction;

// El programa de un documento. Crece según haga falta: se empieza con
// { 0 }, se puede volver a compilar encima (aprovecha la memoria) y se
// suelta con trama_bytecode_free.
typedef struct {
    TramaBytecodeInstruction *code;
    size_t length, capacity;
} TramaBytecode;

void trama_bytecode_free(TramaBytecode *program);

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
