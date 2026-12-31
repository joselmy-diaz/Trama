// Estilos de los elementos de Trama: leer atributos (según el ancho de la
// ventana), colores, tamaños y alineación. Interno de trama_ui.
#ifndef TRAMA_UI_STYLE_H
#define TRAMA_UI_STYLE_H

#include "animation.h"
#include "clay.h"
#include "markup.h"
#include "ui.h"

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
/** Los topes min-/max- de `length` ("width" o "height") sobre `axis`. */
void ui_style_limit(const MarkupNode *node, const char *length, Clay_SizingAxis *axis);
/** min-w-0 o min-h-0 en algo que crece por `axis`: puede medir menos que lo de dentro. */
bool ui_style_shrinks(const MarkupNode *node, const char *length, const Clay_SizingAxis *axis);
/** cursor="pointer"...: false si no existe. */
bool ui_style_cursor(const char *value, TramaCursor *cursor);
/** transition, duration, ease y delay del elemento (sin transition: ninguna). */
// ¿Vale `value` para layout, enter, exit, position, anchor, drag,
// drag-handle o clip?
bool ui_style_layer_value(const char *name, const char *value);
bool ui_style_transition(const MarkupNode *node, TramaTransition *transition);
/** Pone en `transform` el valor de translate-x, translate-y, scale o rotate
 *  escrito en `text`. false si no es uno de ellos o no es válido. */
bool ui_style_transform_value(const char *name, const char *text, TramaTransform *transform);
/** align y valign: dónde quedan los hijos dentro del contenedor. */
bool ui_style_alignment(const MarkupNode *node, Clay_ChildAlignment *alignment,
                        char *error, size_t error_size);

#endif
