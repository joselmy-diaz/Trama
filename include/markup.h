#ifndef TRAMA_MARKUP_H
#define TRAMA_MARKUP_H

#include <stdbool.h>
#include <stddef.h>

#define MARKUP_MAX_ATTRIBUTES 32
// Una utilidad puede dar varios atributos (size-4, center, px-2...).
#define MARKUP_MAX_NODE_ATTRIBUTES 40
// Tope de seguridad (un bucle que no para de añadir), no un tamaño reservado.
#define MARKUP_MAX_NODES 60000
#define MARKUP_MAX_NAME_LENGTH 32
// Límite de un valor o de un texto (no es lo que ocupa: se guarda lo justo).
#define MARKUP_MAX_VALUE_LENGTH 1024

typedef struct {
    const char *chars;
    size_t length;
    unsigned line;
} MarkupToken;

typedef struct {
    MarkupToken name;
    MarkupToken value;
} MarkupAttributeToken;

typedef struct {
    size_t count;
    MarkupAttributeToken items[MARKUP_MAX_ATTRIBUTES];
} MarkupAttributes;

typedef enum {
    MARKUP_NODE_ELEMENT,
    MARKUP_NODE_TEXT
} MarkupNodeType;

// Los textos de un nodo (text y los valores) viven en la memoria de su
// documento (markup_strdup) hasta markup_free: el nodo guarda solo el
// puntero. No se escriben en su sitio: para cambiar uno se apunta a otro
// (markup_set_attribute). Antes cada nodo reservaba 1 KB por valor (30 KB
// por nodo, también un texto de una palabra).
typedef struct {
    char name[MARKUP_MAX_NAME_LENGTH];
    const char *value;   // nunca NULL
} MarkupAttribute;

typedef struct MarkupNode {
    MarkupNodeType type;
    char name[MARKUP_MAX_NAME_LENGTH];
    const char *text;    // el de un nodo de texto; "" en un elemento (nunca NULL)
    unsigned line;
    // Los justos, en la memoria del documento (markup_reserve_attributes).
    size_t attribute_count, attribute_capacity;
    MarkupAttribute *attributes;
    struct MarkupNode *children;
    struct MarkupNode *next;
    struct MarkupNode *allocated_next;
    void *render_data;
} MarkupNode;

typedef struct MarkupStrings MarkupStrings;

typedef struct {
    MarkupNode *root;
    MarkupNode *allocated_nodes;
    MarkupStrings *strings;     // memoria de los textos (markup_strdup)
    size_t node_count;
    bool failed;
    unsigned error_line;
    char error[192];
    // Un programa resuelve él las etiquetas con mayúscula o con punto que no
    // son <component> (trama.window, trama.load): se dejan como están en vez
    // de dar error.
    bool keep_unknown_components;
} MarkupDocument;

typedef struct {
    const char *source;
    size_t length;
    size_t position;
    unsigned line;
    bool in_tag;
} MarkupLexer;

void markup_set_error(MarkupDocument *document, unsigned line, const char *message);
void markup_attributes_add(
    MarkupDocument *document,
    MarkupAttributes *attributes,
    MarkupToken name,
    MarkupToken value
);
MarkupNode *markup_make_text(MarkupDocument *document, MarkupToken text);
/** Texto de un documento .trama: como markup_make_text, y además convierte
 *  &lt; &gt; &amp; &quot; (un .trama no puede tener '<' en un texto). */
MarkupNode *markup_make_source_text(MarkupDocument *document, MarkupToken text);
MarkupNode *markup_make_element(
    MarkupDocument *document,
    MarkupToken name,
    MarkupAttributes attributes,
    MarkupNode *children,
    const MarkupToken *closing_name
);
MarkupNode *markup_append_node(MarkupNode *head, MarkupNode *node);
/** Copia `length` bytes de `text` (y un '\0') en la memoria del documento;
 *  vive hasta markup_free. NULL (y el error puesto) si no hay memoria. */
char *markup_strdup(MarkupDocument *document, const char *text, size_t length);
/** Pone el atributo `name` del nodo (lo cambia si ya está, si no lo añade),
 *  con una copia de `value` en la memoria del documento. */
bool markup_set_attribute(MarkupDocument *document, MarkupNode *node, const char *name, const char *value);
const char *markup_get_attribute(const MarkupNode *node, const char *name);
const char *markup_get_attribute_at_width(
    const MarkupNode *node,
    const char *name,
    unsigned viewport_width
);
/** Separa el prefijo de un atributo: responsivo (sm, md, lg, xl, 2xl: su
 *  ancho mínimo en min_width) o de estado (hover, active, focus: min_width 0). */
bool markup_parse_attribute_variant(
    const char *attribute,
    char *base_name,
    size_t base_name_size,
    unsigned *min_width
);

/** Estado de un elemento (prefijos hover:, active:, focus:, dragging:, drop:, disabled: y selected:). */
typedef enum {
    MARKUP_STATE_NONE,
    MARKUP_STATE_HOVER,    // el puntero está encima
    MARKUP_STATE_ACTIVE,   // y además pulsado
    MARKUP_STATE_FOCUS,    // el campo tiene el foco (solo prefijo: va aparte del puntero)
    MARKUP_STATE_DRAGGING, // se está arrastrando (draggable; solo prefijo)
    MARKUP_STATE_DROP,     // lo arrastrado está encima y se puede soltar (ondrop; solo prefijo)
    MARKUP_STATE_DISABLED, // con disabled (solo prefijo)
    MARKUP_STATE_SELECTED, // seleccionado en un <selection> (select-data; solo prefijo)
} MarkupState;

#define MARKUP_STATE_LAST MARKUP_STATE_SELECTED

/** El estado del prefijo del atributo (MARKUP_STATE_NONE si no lleva). */
MarkupState markup_attribute_state(const char *attribute);
/** El nombre del prefijo ("hover", "drop"...), o NULL con MARKUP_STATE_NONE. */
const char *markup_state_name(MarkupState state);
/** El valor de `name` en ese estado (el atributo "hover:name"...), o NULL. */
const char *markup_get_state_attribute(const MarkupNode *node, MarkupState state, const char *name);
/** ¿Se puede cambiar con hover:/active:/focus:? background, color, border,
 *  border-width, opacity, shadow, shadow-color y transformación; y ring y
 *  ring-width (el anillo del foco), que solo existen con focus:. */
bool markup_state_property(const char *name);
/** Valor de `name` con el puntero en `state` (NONE, HOVER o ACTIVE) y el
 *  foco: active: si lo hay, si no focus:, si no hover: (activo también es
 *  encima); NULL si no cambia. */
const char *markup_get_attribute_in_state(const MarkupNode *node, const char *name, MarkupState state,
                                          bool focused);
/** ¿La etiqueta acepta el atributo (con o sin prefijo responsivo)? */
/** ¿La etiqueta puede tener el foco (focus:)? Los campos, los botones y lo
 *  que puede llevar onClick (que también se pulsa con el teclado). */
bool markup_can_focus(const char *tag);
bool markup_attribute_allowed(const char *tag, const char *attribute);
/** Convierte las utilidades (<row p-4 bg-primary>) en atributos (markup_utilities.c). */
bool markup_expand_utilities(MarkupDocument *document, MarkupNode *node);
bool markup_parse(MarkupDocument *document, const char *source, size_t length);
/** Elementos propios (markup_components.c): quita las <component> e <import>
 *  y cambia cada <Nombre> por una copia del suyo, con sus {props} y sus
 *  hijos en <slot/>. markup_validate lo hace antes de comprobar. */
bool markup_expand_components(MarkupDocument *document);
/** Las <component> del documento y de sus <import>, una a una (el nodo vale
 *  solo durante la llamada). Las quita del árbol. */
bool markup_component_definitions(MarkupDocument *document,
                                  void (*each)(void *data, const MarkupNode *definition),
                                  void *data);
/** Sitio para `count` atributos en total (hasta MARKUP_MAX_NODE_ATTRIBUTES).
 *  false (y el error puesto) si no caben o no hay memoria. */
bool markup_reserve_attributes(MarkupDocument *document, MarkupNode *node, size_t count);
/** Un nodo nuevo del documento (cuenta para MARKUP_MAX_NODES). */
MarkupNode *markup_new_node(MarkupDocument *document, MarkupNodeType type, unsigned line);
bool markup_validate(MarkupDocument *document);
void markup_free(MarkupDocument *document);
int markup_lexer_next(MarkupLexer *lexer, MarkupToken *token, MarkupDocument *document);

#endif
