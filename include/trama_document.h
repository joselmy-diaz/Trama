#ifndef TRAMA_DOCUMENT_H
#define TRAMA_DOCUMENT_H

// Origen del documento que muestra la ventana (app.c). La app solo necesita
// esta interfaz: no sabe si el árbol viene de un archivo .trama (page.h) o de
// un script que lo vuelve a construir cuando cambia su estado (Kintsugi).

#include "layout_bytecode.h"
#include "trama_scope.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    // Nada cambió: se dibuja el frame.
    TRAMA_DOCUMENT_UNCHANGED = 0,
    // Mismo documento con un árbol nuevo (p. ej. un componente se volvió a
    // ejecutar). Se conserva el foco por nombre de bind; se olvidan los nodos.
    TRAMA_DOCUMENT_REBUILT,
    // Otro documento (navegación). Se reinicia el estado de la interfaz y no
    // se dibuja el frame, cuyos comandos apuntan al documento anterior.
    TRAMA_DOCUMENT_REPLACED,
    // El documento pide cerrar la ventana (p. ej. el script llamó a exit()):
    // no se dibuja el frame y la app termina sin error.
    TRAMA_DOCUMENT_CLOSE
} TramaDocumentChange;

typedef struct TramaDocumentSource {
    void *self;
    // Programa de layout que se construye en el frame actual.
    const TramaBytecode *(*program)(void *self);
    // Valores enlazados y eventos del documento. Dirección estable mientras
    // el documento no se reemplace.
    TramaScope *(*scope)(void *self);
    // Después de construir cada frame: navegación, cambios de estado, etc.
    // Un árbol anterior debe seguir vivo hasta la siguiente llamada si se
    // devuelve TRAMA_DOCUMENT_REBUILT (el frame actual todavía se dibuja).
    bool (*update)(
        void *self,
        TramaDocumentChange *change,
        char *error,
        size_t error_size
    );
    // Atrás (-1) o adelante (1): Alt con las flechas y los botones laterales
    // del ratón. false si no hay adónde ir (la tecla sigue su camino). NULL si
    // el documento no tiene rutas.
    bool (*navigate)(void *self, int direction);
} TramaDocumentSource;

#endif
