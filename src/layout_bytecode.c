#include "layout_bytecode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool is_container(const MarkupNode *node) {
    return strcmp(node->name, "ui") == 0 ||
        strcmp(node->name, "column") == 0 ||
        strcmp(node->name, "row") == 0 ||
        strcmp(node->name, "scroll") == 0 ||
        strcmp(node->name, "selection") == 0 ||
        strcmp(node->name, "grid") == 0 ||
        strcmp(node->name, "outlet") == 0;
}

static bool grid_column_count(
    const MarkupNode *node,
    unsigned viewport_width,
    size_t *columns
) {
    const char *value = markup_get_attribute_at_width(node, "columns", viewport_width);
    if (!value) {
        return false;
    }
    char *end = NULL;
    unsigned long parsed = strtoul(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0 || parsed > 64) {
        return false;
    }
    *columns = (size_t)parsed;
    return true;
}

static bool emit_instruction(
    TramaBytecode *program,
    TramaBytecodeOpcode opcode,
    const MarkupNode *node,
    char *error,
    size_t error_size
) {
    if (program->length == program->capacity) {
        size_t capacity = program->capacity ? program->capacity * 2 : 64;
        TramaBytecodeInstruction *grown = realloc(program->code, capacity * sizeof *grown);
        if (!grown) {
            snprintf(error, error_size, "out of memory for the layout");
            return false;
        }
        program->code = grown;
        program->capacity = capacity;
    }
    program->code[program->length++] = (TramaBytecodeInstruction){ opcode, node };
    return true;
}

static bool compile_node(
    TramaBytecode *program,
    const MarkupNode *node,
    unsigned viewport_width,
    char *error,
    size_t error_size
) {
    if (node->type != MARKUP_NODE_ELEMENT) {
        snprintf(error, error_size, "text node outside of a compilable element");
        return false;
    }
    if (strcmp(node->name, "context") == 0) {
        return true;
    }

    if (!is_container(node)) {
        return emit_instruction(
            program,
            TRAMA_BYTECODE_DRAW_ELEMENT,
            node,
            error,
            error_size
        );
    }

    if (!emit_instruction(
            program,
            TRAMA_BYTECODE_OPEN_ELEMENT,
            node,
            error,
            error_size)) {
        return false;
    }

    bool is_grid = strcmp(node->name, "grid") == 0;
    size_t columns = 0;
    if (is_grid && !grid_column_count(node, viewport_width, &columns)) {
        snprintf(error, error_size, "grid requiere columns entre 1 y 64 (linea %u)", node->line);
        return false;
    }

    size_t child_index = 0;
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (is_grid && child_index % columns == 0 &&
            !emit_instruction(
                program,
                TRAMA_BYTECODE_OPEN_GRID_ROW,
                node,
                error,
                error_size)) {
            return false;
        }
        if (!compile_node(program, child, viewport_width, error, error_size)) {
            return false;
        }
        child_index++;
        if (is_grid &&
            (child_index % columns == 0 || child->next == NULL) &&
            !emit_instruction(
                program,
                TRAMA_BYTECODE_CLOSE_ELEMENT,
                NULL,
                error,
                error_size)) {
            return false;
        }
    }

    return emit_instruction(
        program,
        TRAMA_BYTECODE_CLOSE_ELEMENT,
        NULL,
        error,
        error_size
    );
}

bool trama_bytecode_compile(
    const MarkupNode *root,
    TramaBytecode *program,
    char *error,
    size_t error_size
) {
    return trama_bytecode_compile_at_width(root, program, 0, error, error_size);
}

bool trama_bytecode_compile_at_width(
    const MarkupNode *root,
    TramaBytecode *program,
    unsigned viewport_width,
    char *error,
    size_t error_size
) {
    if (!root || !program) {
        snprintf(error, error_size, "cannot compile an empty document");
        return false;
    }
    program->length = 0;
    if (!compile_node(program, root, viewport_width, error, error_size)) {
        program->length = 0;
        return false;
    }
    return true;
}

void trama_bytecode_free(TramaBytecode *program) {
    if (!program) return;
    free(program->code);
    *program = (TramaBytecode){ 0 };
}
