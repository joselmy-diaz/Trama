#ifndef TRAMA_SCOPE_H
#define TRAMA_SCOPE_H

// Interfaces que la capa de interfaz (ui.c) necesita de quien aloja un
// documento. Están separadas (principio de segregación de interfaces): quien
// solo lee o escribe valores enlazados no depende de cómo se ejecutan los
// eventos, y al revés.
//
// Implementaciones:
//   - TramaContext (actions.h): variables de <context> y el lenguaje de
//     acciones de los archivos .trama.
//   - Kintsugi (bindings/kintsugi): variables globales del script y funciones
//     de la VM como manejadores de eventos.

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

// Valores enlazados con `bind` (texto de <text>, contenido de <input>).
typedef struct TramaValueStore {
    void *self;
    // Valor actual como texto, o NULL si la variable no existe. El puntero
    // sigue siendo válido al menos hasta la siguiente llamada a set().
    const char *(*get)(void *self, const char *name);
    bool (*set)(
        void *self,
        const char *name,
        const char *value,
        char *error,
        size_t error_size
    );
} TramaValueStore;

// Manejadores de eventos (`onclick`, `onkeydown`, ...). `handler` es el valor
// del atributo tal como aparece en el nodo; cada implementación decide qué
// significa (acciones de Trama, nombre de una función, referencia a un valor).
typedef struct TramaEventSink {
    void *self;
    bool (*dispatch)(
        void *self,
        const MarkupNode *node,
        const char *event_name,
        const char *handler,
        char *error,
        size_t error_size
    );
} TramaEventSink;

// Lo que ui.c necesita de un documento. La dirección del TramaScope identifica
// al documento (p. ej. para saber a qué campo pertenece el foco), así que debe
// mantenerse estable mientras el documento esté en pantalla.
typedef struct TramaScope {
    TramaValueStore values;
    TramaEventSink events;
} TramaScope;

static inline const char *trama_values_get(const TramaValueStore *values, const char *name) {
    return values && values->get ? values->get(values->self, name) : NULL;
}

static inline bool trama_values_set(
    const TramaValueStore *values,
    const char *name,
    const char *value,
    char *error,
    size_t error_size
) {
    if (!values || !values->set) {
        if (error && error_size) {
            error[0] = '\0';
        }
        return false;
    }
    return values->set(values->self, name, value, error, error_size);
}

static inline bool trama_events_dispatch(
    const TramaEventSink *events,
    const MarkupNode *node,
    const char *event_name,
    const char *handler,
    char *error,
    size_t error_size
) {
    // Sin sumidero de eventos los atributos de evento no hacen nada.
    return !events || !events->dispatch ||
        events->dispatch(events->self, node, event_name, handler, error, error_size);
}

static inline const char *trama_scope_get(const TramaScope *scope, const char *name) {
    return scope ? trama_values_get(&scope->values, name) : NULL;
}

static inline bool trama_scope_set(
    const TramaScope *scope,
    const char *name,
    const char *value,
    char *error,
    size_t error_size
) {
    return scope && trama_values_set(&scope->values, name, value, error, error_size);
}

#endif
