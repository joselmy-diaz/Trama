#ifndef TK_WATCH_H
#define TK_WATCH_H

// trama.watch("variable", funcion): llama a funcion(nuevo, anterior) cuando
// cambia una variable global. Las comprobaciones las hace la ventana después
// de cada frame (y solo si la VM registró algún cambio de estado).

#include <stdbool.h>
#include "DataCore.h"

struct VM;

bool tk_watch_add(struct VM* vm, const char* name, KValue function);
/** Llama a los observadores cuyas variables cambiaron. */
void tk_watch_check(struct VM* vm);
/** Quita los observadores de una VM (o de todas si vm es NULL). */
void tk_watch_clear(struct VM* vm);

#endif
