#ifndef TK_VALUES_H
#define TK_VALUES_H

// TramaValueStore sobre las variables globales de un script: <text bind="x">
// muestra la variable global x y <input bind="x"> la cambia. Cambiarla sube
// la versión de estado de la VM, así que la vista se vuelve a construir.

#include <stdbool.h>
#include <stddef.h>
#include "trama_scope.h"
#include "DataCore.h"

struct VM;

typedef struct TkValues {
    struct VM* vm;
    struct TkText* texts;   // último texto entregado por variable
    size_t count;
    size_t capacity;
    char** retired;         // textos viejos que el frame actual aún puede dibujar
    size_t retired_count;
    size_t retired_capacity;
    KValue binds;           // los objetos enlazados del documento actual (prestado)
} TkValues;

/** bind={form.name} busca la variable global y baja por sus campos. Un campo
 *  de una local (bind={task.done}) no tiene nombre: el documento guarda el
 *  objeto y el nombre enlazado es la marca, su identidad y el campo. Así el
 *  foco sigue en el mismo objeto aunque la lista cambie de orden. */
#define TK_BIND_MARK '\x1c'
void            tk_values_bind_name(KValue object, const char* field, char* out, size_t size);
/** Los objetos enlazados del documento que se muestra (al cambiar de documento). */
void            tk_values_set_binds(TkValues* values, KValue binds);
void            tk_values_init(TkValues* values, struct VM* vm);
TramaValueStore tk_values_store(TkValues* values);
/** Libera los textos retirados. Llamar al empezar un frame (el anterior ya se dibujó). */
void            tk_values_frame_start(TkValues* values);
void            tk_values_destroy(TkValues* values);

#endif
