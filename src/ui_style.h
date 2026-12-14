// Estilos de los elementos de Trama: leer atributos (según el ancho de la
// ventana), colores, tamaños y alineación. Interno de trama_ui.
#ifndef TRAMA_UI_STYLE_H
#define TRAMA_UI_STYLE_H

#include "clay.h"
#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

/** Ancho de la ventana con el que se eligen los atributos responsivos (md:width...). */
void ui_style_set_width(unsigned width);

/** Valor del atributo para el ancho actual (NULL si no está). */
const char *ui_style_attribute(const MarkupNode *node, const char *name);
/** Número entre 0 y 65535; `fallback` si falta. false si no es válido. */
bool ui_style_number(const MarkupNode *node, const char *name, float fallback, float *value);
/** Color (hex o del tema); `fallback` si falta. false si no es válido. */
bool ui_style_color(const MarkupNode *node, const char *name, Clay_Color fallback, Clay_Color *color);
/** ¿El atributo vale "true"? */
bool ui_style_enabled(const MarkupNode *node, const char *name);
/** width/height: "fill" crece, "auto" se ajusta y un número es fijo. */
Clay_SizingAxis ui_style_sizing(const MarkupNode *node, const char *name, float fit_size);
/** align y valign: dónde quedan los hijos dentro del contenedor. */
bool ui_style_alignment(const MarkupNode *node, Clay_ChildAlignment *alignment,
                        char *error, size_t error_size);

#endif
