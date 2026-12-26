#ifndef TK_ROUTE_H
#define TK_ROUTE_H

// Rutas: por dónde va el programa ("/scripts/notes?tab=logs"), con su
// historial. Cada VM tiene la suya. En la web es lo que va tras # en la
// dirección (KintsugiWed/trama/src/routes.js: las mismas reglas, si cambian
// aquí cambian allí).
//
// Una ruta se guarda en su forma única: partes y claves codificadas como
// encodeURIComponent, sin barras de más y con las claves en orden.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "DataCore.h"

struct VM;

enum { TK_ROUTE_MAX = 2048, TK_ROUTE_HISTORY = 200 };

/** Al abrir la ventana: `fallback` (o NULL) es la ruta si nadie dio otra
 *  (KINTSUGI_ROUTE desde fuera, o trama.go antes de abrirla). */
bool     tk_route_open(struct VM* vm, const char* fallback, char* error, size_t error_size);
/** {path, parts, query, text, back, forward}. */
KValue   tk_route_value(struct VM* vm);
/** target: "/a/b?x=1", ["a", "b"] o "" (la misma); options: {query, replace}.
 *  false con `error` si no vale; *changed dice si la ruta es otra. */
bool     tk_route_go(struct VM* vm, KValue target, KValue options, bool* changed, char* error, size_t error_size);
/** Una atrás (-1) o adelante (1) en el historial. false si no hay. */
bool     tk_route_move(struct VM* vm, int direction);
/** "/scripts/:name" o "/files/" y un asterisco (el resto): {name} o {rest}; null si la ruta es otra. */
KValue   tk_route_match(struct VM* vm, const char* pattern);
/** Sube cada vez que cambia la ruta. */
uint64_t tk_route_version(struct VM* vm);

#endif
