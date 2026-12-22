#ifndef TRAMA_MARKUP_BUILDER_H
#define TRAMA_MARKUP_BUILDER_H

// Construcción de documentos desde código, sin texto de marcado. La usan los
// lenguajes que alojan a Trama (p. ej. los scripts .pz de Kintsugi) para
// convertir sus propios objetos en un MarkupDocument. Aplica las mismas reglas
// que el parser: límites de tamaño, atributos duplicados y validación final.

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

// Nodo de texto. Devuelve NULL si el texto solo tiene espacios (se ignora,
// igual que en los archivos .trama) o si hubo un error (document->failed).
MarkupNode *markup_build_text(MarkupDocument *document, const char *text, unsigned line);

// Elemento con sus atributos y la lista enlazada de hijos (puede ser NULL).
MarkupNode *markup_build_element(
    MarkupDocument *document,
    const char *name,
    const char *const *attribute_names,
    const char *const *attribute_values,
    size_t attribute_count,
    MarkupNode *children,
    unsigned line
);

// Añade `node` al final de la lista `list` y devuelve la cabeza.
MarkupNode *markup_build_append(MarkupNode *list, MarkupNode *node);

// Fija la raíz y valida el documento completo (la raíz debe ser <ui>).
bool markup_build_finish(MarkupDocument *document, MarkupNode *root);

#endif
