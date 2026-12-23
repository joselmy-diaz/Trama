#ifndef TK_NODE_H
#define TK_NODE_H

// Objeto de Trama como valor de Kintsugi. Es un árbol normal del lenguaje:
//
//   { trama: "column", attrs: { gap: 8 }, children: [ "texto", <otro nodo> ] }
//
// así que se puede guardar en variables, pasar a funciones, devolver desde un
// componente o usar como etiqueta (<MiNodo/>).

#include <stdbool.h>
#include <stddef.h>
#include "DataCore.h"

struct VM;

bool        tk_is_node(KValue value);
/** Nodo nuevo (referencia nueva). attrs/children pueden ser KV_NULL; `order`,
 *  el orden en que se escribieron los atributos (tk_order.h), también. */
KValue      tk_node_new(const char* tag, KValue attrs, KValue children, KValue order);
const char* tk_node_tag(KValue node);        // "" si no es un nodo
KValue      tk_node_attrs(KValue node);      // prestado (objeto)
KValue      tk_node_children(KValue node);   // prestado (array)
KValue      tk_node_order(KValue node);      // prestado (texto o KV_NULL)

/**
 * trama.element(etiqueta, atributos, hijos, orden), que es en lo que se compila el
 * marcado de los scripts. `tag` puede ser:
 *   - un string: etiqueta de Trama (<column>, <text>...);
 *   - una función componente: se llama con los atributos como props (y los
 *     hijos en props.children) y se devuelve lo que devuelva;
 *   - un objeto de Trama: se usa tal cual, o una copia con los atributos
 *     sobrescritos y los hijos añadidos si se pasan.
 * Los hijos se aplanan (un array de nodos cuenta como varios hijos) y los null
 * y los booleanos se descartan (como en React: {ok && <Panel/>}). `order` (opcional) es el
 * orden en que se escribieron los atributos (tk_order.h).
 * Devuelve una referencia nueva, o KV_NULL con `error`.
 */
KValue tk_element(struct VM* vm, KValue tag, KValue attrs, KValue children, KValue order,
                  char* error, size_t error_size);

/** El pc de la VM cuando se creó el nodo (campo "at"; su línea con vm_where(vm, at - 1)), o 0. */
size_t tk_node_at(KValue node);

/** Texto de un valor simple (string, número, bool). false si no lo es. */
bool tk_value_text(KValue value, char* out, size_t size);

/** props vacío para una vista raíz: { children: [] }. Referencia nueva. */
KValue tk_props_empty(void);

#endif
