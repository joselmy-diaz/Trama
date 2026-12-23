#ifndef TK_ORDER_H
#define TK_ORDER_H

// En qué orden se escribieron los atributos de un elemento. Un objeto del
// lenguaje recorre sus claves en orden alfabético, y entre utilidades gana la
// última escrita (<button p-4 p-1>), así que el compilador lo pasa aparte
// (markup.yinc) y el nodo lo guarda en su campo "order": los nombres
// separados por espacios.

#include <stdbool.h>
#include "DataCore.h"

/**
 * Los atributos de un elemento, ya resueltos. `order` es el cuarto argumento
 * de trama.element: KV_NULL, los nombres, o (con {...objeto}) un arreglo con
 * lo de cada tramo. Entre tramos gana el último, también una utilidad a un
 * atributo (padding="16" y luego p-1), y los class se suman.
 *
 * `tag` es NULL para un componente: sus props son un objeto sin orden, así
 * que se quitan las utilidades que pierden y por eso no hace falta guardarlo.
 *
 * `base` y `base_order`: los de un nodo que se usa como etiqueta (van antes),
 * o KV_NULL. Deja referencias nuevas en `out` y `out_order` (KV_NULL si no hay).
 */
void tk_order_resolve(const char* tag, KValue base, KValue base_order, KValue attrs, KValue order,
                      KValue* out, KValue* out_order);

/** Recorre `attrs` en el orden de `order` (KV_NULL: de lo general a lo
 *  concreto, p-4 px-2 pl-1, y alfabético). Cada clave una vez. */
void tk_order_foreach(KValue attrs, KValue order, DcEntryVisitor visit, void* data);

#endif
