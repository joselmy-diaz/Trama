#ifndef TK_DOCUMENT_H
#define TK_DOCUMENT_H

// Convierte un objeto de Trama del script (tk_node.h) en un documento que la
// interfaz puede mostrar. Usa markup_builder.h, así que se aplican las mismas
// validaciones que a un archivo .trama, y trama_page_prepare para imágenes,
// <outlet> y el bytecode de layout.
//
// Los atributos de evento cuyo valor es una función (onClick={sumar}) no caben
// en un atributo de texto: la función se guarda en `handlers` y el atributo
// lleva una referencia que tk_document_handler() resuelve.
// Igual con <canvas points={arr}>: arr son grupos de 5 números
// (x, y, radio, color 0xRRGGBB, opacidad 0..1), y lines={arr}, de 7 (x1, y1, x2, y2,
// grosor, color, opacidad), que son dos TramaPoint; se pasan a TramaPoint al
// construir el documento; tk_document_points() los da al dibujar.
// Y con menu={lista o función}: se guarda en `handlers` y tk_document_menu()
// la da al abrir el menú del clic derecho.

#include <stdbool.h>
#include <stddef.h>
#include "DataCore.h"
#include "page.h"

struct VM;

typedef struct TkCanvasPoints {
    struct TramaPoint* points;
    size_t             count;
} TkCanvasPoints;

typedef struct TkDocument {
    TramaPage page;     // documento, imágenes, vistas embebidas y bytecode
    KValue    handlers; // array de funciones referenciadas desde atributos on*
    TkCanvasPoints* canvases;   // los de cada <canvas points={...} lines={...}>
    size_t          ncanvases;
    KValue    binds;    // array de los objetos de bind={local.field} (tk_values.h)
} TkDocument;

/**
 * Construye el documento de `view` (un objeto de Trama, o un array de ellos).
 * Si la raíz no es <ui> se envuelve en una. `base_path` es el archivo desde
 * el que se resuelven las rutas relativas (imágenes, <outlet src>).
 * Devuelve NULL y rellena `error` si el objeto no es un documento válido.
 * Con `vm`, los errores dicen dónde se escribió el elemento que falla
 * ("app.pz:12 (in Card): ..."). El texto suelto en un contenedor
 * (<column>Hola {n}</column>) va dentro de un <text>.
 */
TkDocument* tk_document_build(struct VM* vm, KValue view, const char* base_path,
                              char* error, size_t error_size);
void        tk_document_destroy(TkDocument* document);

/** Función a la que se refiere el valor de un atributo on*, o KV_NULL. Prestada. */
KValue      tk_document_handler(const TkDocument* document, const char* attribute_value);

/** Lista (o función que la devuelve) a la que se refiere el valor de un atributo menu, o KV_NULL. Prestada. */
KValue      tk_document_menu(const TkDocument* document, const char* attribute_value);

/** Puntos a los que se refiere el valor de un atributo points, o NULL. Del documento. */
const struct TramaPoint* tk_document_points(const TkDocument* document, const char* attribute_value,
                                            size_t* count);

/** El documento como texto .trama (para depurar y para pruebas). Hay que liberarlo con free. */
char*       tk_document_markup(const TkDocument* document);

#endif
