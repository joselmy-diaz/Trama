#ifndef TRAMA_MARKUP_H
#define TRAMA_MARKUP_H

#include <stdbool.h>
#include <stddef.h>

#define MARKUP_MAX_ATTRIBUTES 24
// size-4 y center dan dos atributos cada una (utilidades, markup_utilities.c).
#define MARKUP_MAX_NODE_ATTRIBUTES 28
#define MARKUP_MAX_NODES 512
#define MARKUP_MAX_NAME_LENGTH 32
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

typedef struct MarkupNode {
    MarkupNodeType type;
    char name[MARKUP_MAX_NAME_LENGTH];
    char text[MARKUP_MAX_VALUE_LENGTH];
    unsigned line;
    size_t attribute_count;
    struct {
        char name[MARKUP_MAX_NAME_LENGTH];
        char value[MARKUP_MAX_VALUE_LENGTH];
    } attributes[MARKUP_MAX_NODE_ATTRIBUTES];
    struct MarkupNode *children;
    struct MarkupNode *next;
    struct MarkupNode *allocated_next;
    void *render_data;
} MarkupNode;

typedef struct {
    MarkupNode *root;
    MarkupNode *allocated_nodes;
    size_t node_count;
    bool failed;
    unsigned error_line;
    char error[192];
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
const char *markup_get_attribute(const MarkupNode *node, const char *name);
const char *markup_get_attribute_at_width(
    const MarkupNode *node,
    const char *name,
    unsigned viewport_width
);
bool markup_parse_attribute_variant(
    const char *attribute,
    char *base_name,
    size_t base_name_size,
    unsigned *min_width
);
/** ¿La etiqueta acepta el atributo (con o sin prefijo responsivo)? */
bool markup_attribute_allowed(const char *tag, const char *attribute);
/** Convierte las utilidades (<row p-4 bg-primary>) en atributos (markup_utilities.c). */
bool markup_expand_utilities(MarkupDocument *document, MarkupNode *node);
bool markup_parse(MarkupDocument *document, const char *source, size_t length);
bool markup_validate(MarkupDocument *document);
void markup_free(MarkupDocument *document);
int markup_lexer_next(MarkupLexer *lexer, MarkupToken *token, MarkupDocument *document);

#endif
