#ifndef TRAMA_ACTIONS_H
#define TRAMA_ACTIONS_H

#include "markup.h"
#include "trama_scope.h"

#include <stdbool.h>
#include <stddef.h>

#define TRAMA_CONTEXT_MAX_VARIABLES 32
#define TRAMA_CONTEXT_VALUE_LENGTH 256

typedef struct {
    char name[MARKUP_MAX_NAME_LENGTH];
    char value[TRAMA_CONTEXT_VALUE_LENGTH];
} TramaVariable;

typedef struct {
    size_t count;
    TramaVariable variables[TRAMA_CONTEXT_MAX_VARIABLES];
    bool render_requested;
    char render_path[MARKUP_MAX_VALUE_LENGTH];
    bool view_requested;
    char view_id[MARKUP_MAX_NAME_LENGTH];
    char view_path[MARKUP_MAX_VALUE_LENGTH];
} TramaContext;

bool trama_context_initialize(
    TramaContext *context,
    const MarkupNode *root,
    char *error,
    size_t error_size
);
const char *trama_context_get(const TramaContext *context, const char *name);
bool trama_context_set(
    TramaContext *context,
    const char *name,
    const char *value,
    char *error,
    size_t error_size
);
bool trama_action_execute(
    TramaContext *context,
    const char *source,
    char *error,
    size_t error_size
);
// Expone el contexto a ui.c: valores = variables de <context>, eventos =
// lenguaje de acciones de Trama. `scope` guarda la dirección de `context`.
void trama_context_bind_scope(TramaContext *context, TramaScope *scope);

bool trama_actions_validate(
    const MarkupNode *root,
    const TramaContext *context,
    char *error,
    size_t error_size
);

#endif
