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
#include "clay.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lo que guarda un campo según su type: un número (number, integer, range) o
// un sí o no (checkbox). Los demás, texto.
typedef enum { TRAMA_VALUE_TEXT, TRAMA_VALUE_NUMBER, TRAMA_VALUE_BOOL } TramaValueKind;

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
    // Opcional: guarda el texto con su tipo. Sin él (los .trama, donde todo
    // es texto), set(). Un número vacío no cambia una variable que ya tiene un
    // número: quien la usa siempre encuentra uno.
    bool (*set_as)(
        void *self,
        const char *name,
        const char *value,
        TramaValueKind kind,
        char *error,
        size_t error_size
    );
} TramaValueStore;

// Manejadores de eventos (`onClick`, `onkeydown`, ...). `handler` es el valor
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

// Un punto de <canvas>: posición dentro del lienzo, radio y color 0xRRGGBBAA.
typedef struct TramaPoint {
    float x, y, radius;
    uint32_t color;
} TramaPoint;

// Lo que dibuja un <canvas> (ui_element.c lo pasa al renderer como elemento propio de Clay).
typedef struct TramaCanvasDraw {
    const TramaPoint *points;
    size_t count;
    float opacity;   // del elemento y sus contenedores (opacity), de 0 a 1
    // Las líneas, debajo de los puntos: cada una son dos seguidos, sus extremos, con el color del
    // primero y `radius`, la mitad de su grosor.
    const TramaPoint *lines;
    size_t line_count;
} TramaCanvasDraw;

// La sombra de un elemento (shadow="md"): ui_motion.c la pone en el userData de su
// fondo y el renderer la dibuja debajo, fuera de su recorte.
typedef struct TramaShadowDraw {
    float offset_y, blur, spread;
    Clay_Color color;   // ya con la opacidad del elemento
} TramaShadowDraw;

// Puntos de un <canvas points=...>, o los extremos de sus líneas (lines=...). `value` es el atributo tal como está en el
// nodo; cada implementación decide qué significa (en Kintsugi, una referencia
// a un arreglo del script). Los puntos deben seguir válidos hasta que se
// dibuje el frame. NULL (y count 0) si no hay.
typedef struct TramaCanvasSource {
    void *self;
    const TramaPoint *(*points)(void *self, const char *value, size_t *count);
} TramaCanvasSource;

// Menú del clic derecho que pone la app. `menu` en una etiqueta (o en la
// ventana) es un valor que interpreta quien aloja el documento (en Kintsugi,
// una lista o una función del script).
#define TRAMA_MENU_MAX_ITEMS 16
#define TRAMA_MENU_LABEL_LENGTH 64

typedef struct TramaMenuItem {
    char label[TRAMA_MENU_LABEL_LENGTH];
    bool separator;
    bool disabled;
} TramaMenuItem;

typedef struct TramaMenuSource {
    void *self;
    // Opciones del menú `value` (el atributo menu de la etiqueta bajo el
    // ratón; NULL: el de la ventana) para el elemento `element_id` (NULL si
    // no tiene id). Devuelve cuántas puso en `items` (0: ninguna). Quien aloja
    // recuerda el menú abierto hasta la siguiente llamada a open o a choose.
    size_t (*open)(void *self, const char *value, const char *element_id, TramaMenuItem *items, size_t max);
    // Se eligió la opción `index` del último menú abierto.
    void (*choose)(void *self, size_t index);
} TramaMenuSource;

// Lo que ui.c necesita de un documento. La dirección del TramaScope identifica
// al documento (p. ej. para saber a qué campo pertenece el foco), así que debe
// mantenerse estable mientras el documento esté en pantalla.
typedef struct TramaScope {
    TramaValueStore values;
    TramaEventSink events;
    TramaCanvasSource canvas;   // opcional: sin él, <canvas> queda vacío
    TramaMenuSource menu;       // opcional: sin él, el menú solo tiene lo de Trama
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

static inline bool trama_scope_set_as(
    const TramaScope *scope,
    const char *name,
    const char *value,
    TramaValueKind kind,
    char *error,
    size_t error_size
) {
    if (!scope || !scope->values.set_as) return trama_scope_set(scope, name, value, error, error_size);
    return scope->values.set_as(scope->values.self, name, value, kind, error, error_size);
}

#endif
