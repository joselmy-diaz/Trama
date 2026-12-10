#ifndef TK_DOCUMENT_H
#define TK_DOCUMENT_H

// Convierte un objeto de Trama del script (tk_node.h) en un documento que la
// interfaz puede mostrar. Usa markup_builder.h, así que se aplican las mismas
// validaciones que a un archivo .trama, y trama_page_prepare para imágenes,
// <outlet> y el bytecode de layout.
//
// Los atributos de evento cuyo valor es una función (onclick={sumar}) no caben
// en un atributo de texto: la función se guarda en `handlers` y el atributo
// lleva una referencia que tk_document_handler() resuelve.

#include <stdbool.h>
#include <stddef.h>
#include "DataCore.h"
#include "page.h"

typedef struct TkDocument {
    TramaPage page;     // documento, imágenes, vistas embebidas y bytecode
    KValue    handlers; // array de funciones referenciadas desde atributos on*
} TkDocument;

/**
 * Construye el documento de `view` (un objeto de Trama, o un array de ellos).
 * Si la raíz no es <ui> se envuelve en una. `base_path` es el archivo desde
 * el que se resuelven las rutas relativas (imágenes, <outlet src>).
 * Devuelve NULL y rellena `error` si el objeto no es un documento válido.
 */
TkDocument* tk_document_build(KValue view, const char* base_path, char* error, size_t error_size);
void        tk_document_destroy(TkDocument* document);

/** Función a la que se refiere el valor de un atributo on*, o KV_NULL. Prestada. */
KValue      tk_document_handler(const TkDocument* document, const char* attribute_value);

/** El documento como texto .trama (para depurar y para pruebas). Hay que liberarlo con free. */
char*       tk_document_markup(const TkDocument* document);

#endif
