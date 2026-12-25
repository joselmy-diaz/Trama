#ifndef TK_EVENTS_H
#define TK_EVENTS_H

// TramaEventSink que ejecuta funciones del script. El valor de un atributo
// on* puede ser una función del documento (onClick={sumar}) o el nombre de
// una función global (onClick="sumar"). La función recibe un objeto
// { event: "onClick", id: "..." } que puede ignorar.
// Un manejador que hace `await` de una espera pendiente no congela la
// ventana: se para (vm_call_task) y tk_events_resume lo sigue en un frame
// posterior, cuando la espera termina.

#include "DataCore.h"
#include "trama_scope.h"

struct VM;
struct TkDocument;

struct VmTask;

typedef struct TkEvents {
    struct VM* vm;
    const struct TkDocument* document;   // documento en pantalla (manejadores por referencia)
    struct VmTask** tasks;               // manejadores parados en un await
    size_t ntasks, tasks_cap;
} TkEvents;

void           tk_events_init(TkEvents* events, struct VM* vm);
/** Sigue los manejadores cuya espera terminó (fuera del layout: en update). */
void           tk_events_resume(TkEvents* events);
/** Suelta los manejadores que siguen parados (al cerrar la ventana). */
void           tk_events_destroy(TkEvents* events);
void           tk_events_set_document(TkEvents* events, const struct TkDocument* document);
TramaEventSink tk_events_sink(TkEvents* events);
/** Llama a `fn` con `event` (prestado) como un manejador: si hace await, sigue en otro frame. */
void           tk_events_call(TkEvents* events, KValue fn, KValue event);
/** El objeto que recibe un manejador: {event, evento (el nombre de antes), id}
 *  (sin id si es NULL o vacío). Referencia nueva. */
KValue         tk_event_new(const char* name, const char* id);
/** onChange y onSubmit: value (lo que tiene el campo, con su tipo) y valid. */
void           tk_event_put_field(KValue event, const MarkupNode* node, const char* text);
/** Llama al manejador `handler` del nodo con `event` (prestado). false si no existe. */
bool           tk_events_fire(TkEvents* events, const MarkupNode* node, const char* event_name, const char* handler,
                              KValue event, char* error, size_t error_size);

#endif
