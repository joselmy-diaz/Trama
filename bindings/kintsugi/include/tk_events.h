#ifndef TK_EVENTS_H
#define TK_EVENTS_H

// TramaEventSink que ejecuta funciones del script. El valor de un atributo
// on* puede ser una función del documento (onclick={sumar}) o el nombre de
// una función global (onclick="sumar"). La función recibe un objeto
// { evento: "onclick", id: "..." } que puede ignorar.

#include "trama_scope.h"

struct VM;
struct TkDocument;

typedef struct TkEvents {
    struct VM* vm;
    const struct TkDocument* document;   // documento en pantalla (manejadores por referencia)
} TkEvents;

void           tk_events_init(TkEvents* events, struct VM* vm);
void           tk_events_set_document(TkEvents* events, const struct TkDocument* document);
TramaEventSink tk_events_sink(TkEvents* events);

#endif
