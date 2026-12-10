#ifndef TK_VALUES_H
#define TK_VALUES_H

// TramaValueStore sobre las variables globales de un script: <text bind="x">
// muestra la variable global x y <input bind="x"> la cambia. Cambiarla sube
// la versión de estado de la VM, así que la vista se vuelve a construir.

#include <stdbool.h>
#include <stddef.h>
#include "trama_scope.h"

struct VM;

typedef struct TkValues {
    struct VM* vm;
    struct TkText* texts;   // último texto entregado por variable
    size_t count;
    size_t capacity;
    char** retired;         // textos viejos que el frame actual aún puede dibujar
    size_t retired_count;
    size_t retired_capacity;
} TkValues;

void            tk_values_init(TkValues* values, struct VM* vm);
TramaValueStore tk_values_store(TkValues* values);
/** Libera los textos retirados. Llamar al empezar un frame (el anterior ya se dibujó). */
void            tk_values_frame_start(TkValues* values);
void            tk_values_destroy(TkValues* values);

#endif
