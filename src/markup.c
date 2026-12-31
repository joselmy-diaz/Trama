#include "markup.h"

#include "markup_parser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *MarkupParserAlloc(void *(*allocator)(size_t));
void MarkupParser(void *parser, int token_type, MarkupToken token, MarkupDocument *document);
void MarkupParserFree(void *parser, void (*deallocator)(void *));

void markup_set_error(MarkupDocument *document, unsigned line, const char *message) {
    if (document->failed) {
        return;
    }
    document->failed = true;
    document->error_line = line;
    snprintf(document->error, sizeof(document->error), "%s", message);
}

// ---------------------------------------------------------------- textos

// Trozos donde se copian los textos del documento, uno tras otro. Se liberan
// todos juntos en markup_free.
#define MARKUP_STRINGS_CHUNK 8192
struct MarkupStrings {
    MarkupStrings *next;
    size_t used, capacity;
    _Alignas(MarkupAttribute) char data[];
};

// `size` bytes del documento, a un múltiplo de `align` (potencia de 2).
static void *document_alloc(MarkupDocument *document, size_t size, size_t align) {
    MarkupStrings *chunk = document->strings;
    size_t start = chunk ? (chunk->used + align - 1) & ~(align - 1) : 0;
    if (!chunk || start > chunk->capacity || chunk->capacity - start < size) {
        size_t capacity = size > MARKUP_STRINGS_CHUNK ? size : MARKUP_STRINGS_CHUNK;
        MarkupStrings *grown = malloc(sizeof *grown + capacity);
        if (!grown) {
            markup_set_error(document, 0, "out of memory");
            return NULL;
        }
        grown->used = 0;
        grown->capacity = capacity;
        // Un texto que no cabe en un trozo normal va en uno suyo, detrás del
        // actual (en el actual aún caben los siguientes).
        if (chunk && capacity > MARKUP_STRINGS_CHUNK) {
            grown->next = chunk->next;
            chunk->next = grown;
        } else {
            grown->next = chunk;
            document->strings = grown;
        }
        chunk = grown;
        start = 0;
    }
    chunk->used = start + size;
    return chunk->data + start;
}

char *markup_strdup(MarkupDocument *document, const char *text, size_t length) {
    char *copy = document_alloc(document, length + 1, 1);
    if (!copy) return NULL;
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

bool markup_reserve_attributes(MarkupDocument *document, MarkupNode *node, size_t count) {
    if (count <= node->attribute_capacity) return true;
    if (count > MARKUP_MAX_NODE_ATTRIBUTES) {
        markup_set_error(document, node->line, "too many attributes in an element");
        return false;
    }
    MarkupAttribute *grown = document_alloc(document, count * sizeof *grown, _Alignof(MarkupAttribute));
    if (!grown) return false;
    if (node->attribute_count) memcpy(grown, node->attributes, node->attribute_count * sizeof *grown);
    node->attributes = grown;
    node->attribute_capacity = count;
    return true;
}

bool markup_set_attribute(MarkupDocument *document, MarkupNode *node, const char *name, const char *value) {
    size_t i = 0;
    while (i < node->attribute_count && strcmp(node->attributes[i].name, name) != 0) i++;
    if (i == node->attribute_count) {
        if (strlen(name) >= MARKUP_MAX_NAME_LENGTH) {
            markup_set_error(document, node->line, "attribute name too long");
            return false;
        }
        // De cuatro en cuatro: al añadir de uno en uno no se copia cada vez.
        size_t room = i + 4 < MARKUP_MAX_NODE_ATTRIBUTES ? i + 4 : MARKUP_MAX_NODE_ATTRIBUTES;
        if (i == node->attribute_capacity &&
            !markup_reserve_attributes(document, node, room > i ? room : i + 1)) return false;
        snprintf(node->attributes[i].name, sizeof node->attributes[i].name, "%s", name);
        node->attributes[i].value = "";
        node->attribute_count++;
    }
    const char *copy = markup_strdup(document, value, strlen(value));
    if (!copy) return false;
    node->attributes[i].value = copy;
    return true;
}

// ---------------------------------------------------------------- nodos

static MarkupNode *markup_allocate_node(MarkupDocument *document, MarkupNodeType type, unsigned line) {
    if (document->node_count >= MARKUP_MAX_NODES) {
        markup_set_error(document, line, "too many elements (at most 60000)");
        return NULL;
    }

    MarkupNode *node = malloc(sizeof(*node));
    if (!node) {
        markup_set_error(document, line, "out of memory creating an element");
        return NULL;
    }
    node->name[0] = '\0';
    node->text = "";
    node->attribute_count = node->attribute_capacity = 0;
    node->attributes = NULL;
    node->children = NULL;
    node->next = NULL;
    node->render_data = NULL;
    node->type = type;
    node->line = line;
    node->allocated_next = document->allocated_nodes;
    document->allocated_nodes = node;
    document->node_count++;
    return node;
}

static bool markup_copy_token(
    MarkupDocument *document,
    char *destination,
    size_t destination_size,
    MarkupToken token,
    const char *description
) {
    if (token.length >= destination_size) {
        markup_set_error(document, token.line, description);
        return false;
    }
    memcpy(destination, token.chars, token.length);
    destination[token.length] = '\0';
    return true;
}

// Copia el token en la memoria del documento (hasta MARKUP_MAX_VALUE_LENGTH).
static char *markup_copy_string(MarkupDocument *document, MarkupToken token, const char *description) {
    if (token.length >= MARKUP_MAX_VALUE_LENGTH) {
        markup_set_error(document, token.line, description);
        return NULL;
    }
    return markup_strdup(document, token.chars, token.length);
}

void markup_attributes_add(
    MarkupDocument *document,
    MarkupAttributes *attributes,
    MarkupToken name,
    MarkupToken value
) {
    if (attributes->count >= MARKUP_MAX_ATTRIBUTES) {
        markup_set_error(document, name.line, "too many attributes in an element");
        return;
    }
    attributes->items[attributes->count++] = (MarkupAttributeToken) { name, value };
}

MarkupNode *markup_new_node(MarkupDocument *document, MarkupNodeType type, unsigned line) {
    return markup_allocate_node(document, type, line);
}

// Etiquetas cuyos atributos no son utilidades: <context> (variables),
// <component> (props con su valor por defecto), <slot> y los usos de un
// componente (<Card>, <ui.Card>: props; las utilidades que lleve van a su
// raíz al expandirlo, markup_components.c o tk_components.c).
static bool markup_keeps_attributes(const char *name) {
    return strcmp(name, "context") == 0 || strcmp(name, "component") == 0 ||
        strcmp(name, "slot") == 0 || isupper((unsigned char)name[0]) || strchr(name, '.') != NULL;
}

MarkupNode *markup_make_text(MarkupDocument *document, MarkupToken text) {
    bool only_whitespace = true;
    for (size_t i = 0; i < text.length; i++) {
        if (!isspace((unsigned char)text.chars[i])) {
            only_whitespace = false;
            break;
        }
    }
    if (only_whitespace) {
        return NULL;
    }

    MarkupNode *node = markup_allocate_node(document, MARKUP_NODE_TEXT, text.line);
    if (node) {
        // Sin límite: el de MARKUP_MAX_VALUE_LENGTH es de los atributos.
        const char *copy = markup_strdup(document, text.chars, text.length);
        if (!copy) return NULL;
        node->text = copy;
    }
    return node;
}

MarkupNode *markup_make_source_text(MarkupDocument *document, MarkupToken text) {
    MarkupNode *node = markup_make_text(document, text);
    if (!node) {
        return NULL;
    }
    static const struct { const char *entity; char c; } entities[] = {
        { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&quot;", '"' },
        // Para escribir {/* como texto sin que sea un comentario.
        { "&lbrace;", '{' }, { "&rbrace;", '}' },
    };
    // El texto es una copia propia: se puede cambiar en su sitio (solo encoge).
    char *out = (char *)node->text;
    for (const char *in = node->text; *in;) {
        bool replaced = false;
        if (*in == '&') {
            for (size_t i = 0; i < sizeof entities / sizeof entities[0]; i++) {
                size_t n = strlen(entities[i].entity);
                if (strncmp(in, entities[i].entity, n) == 0) {
                    *out++ = entities[i].c;
                    in += n;
                    replaced = true;
                    break;
                }
            }
        }
        if (!replaced) {
            *out++ = *in++;
        }
    }
    *out = '\0';
    return node;
}

MarkupNode *markup_make_element(
    MarkupDocument *document,
    MarkupToken name,
    MarkupAttributes attributes,
    MarkupNode *children,
    const MarkupToken *closing_name
) {
    char closing[MARKUP_MAX_NAME_LENGTH];
    if (closing_name) {
        if (!markup_copy_token(
                document,
                closing,
                sizeof(closing),
                *closing_name,
                "tag name too long")) {
            return NULL;
        }
        if (name.length != closing_name->length ||
            memcmp(name.chars, closing_name->chars, name.length) != 0) {
            markup_set_error(document, closing_name->line, "opening and closing tags do not match");
            return NULL;
        }
    }

    MarkupNode *node = markup_allocate_node(document, MARKUP_NODE_ELEMENT, name.line);
    if (!node) {
        return NULL;
    }
    if (!markup_copy_token(
            document,
            node->name,
            sizeof(node->name),
            name,
            "tag name too long")) {
        return NULL;
    }

    node->children = children;
    if (!markup_reserve_attributes(document, node, attributes.count)) return NULL;
    for (size_t i = 0; i < attributes.count; i++) {
        if (!markup_copy_token(
                document,
                node->attributes[i].name,
                sizeof(node->attributes[i].name),
                attributes.items[i].name,
                "attribute name too long") ||
            !(node->attributes[i].value = markup_copy_string(
                document, attributes.items[i].value, "attribute value too long"))) {
            return NULL;
        }
        for (size_t j = 0; j < i; j++) {
            if (strcmp(node->attributes[i].name, node->attributes[j].name) == 0) {
                markup_set_error(document, attributes.items[i].name.line, "atributo duplicado");
                return NULL;
            }
        }
        node->attribute_count++;
    }
    if (!markup_keeps_attributes(node->name) && !markup_expand_utilities(document, node)) {
        return NULL;
    }
    return node;
}

MarkupNode *markup_append_node(MarkupNode *head, MarkupNode *node) {
    if (!node) {
        return head;
    }
    if (!head) {
        return node;
    }
    MarkupNode *tail = head;
    while (tail->next) {
        tail = tail->next;
    }
    tail->next = node;
    return head;
}

const char *markup_get_attribute(const MarkupNode *node, const char *name) {
    for (size_t i = 0; i < node->attribute_count; i++) {
        if (strcmp(node->attributes[i].name, name) == 0) {
            return node->attributes[i].value;
        }
    }
    return NULL;
}

// Los prefijos de estado (hover:, active:...), en el orden de MarkupState.
static const char *const STATE_NAMES[] = {
    [MARKUP_STATE_HOVER] = "hover",       [MARKUP_STATE_ACTIVE] = "active", [MARKUP_STATE_FOCUS] = "focus",
    [MARKUP_STATE_DRAGGING] = "dragging", [MARKUP_STATE_DROP] = "drop",
    [MARKUP_STATE_DISABLED] = "disabled", [MARKUP_STATE_SELECTED] = "selected",
};

static MarkupState state_named(const char *prefix, size_t length) {
    for (int s = MARKUP_STATE_HOVER; s <= MARKUP_STATE_LAST; s++) {
        if (strlen(STATE_NAMES[s]) == length && memcmp(prefix, STATE_NAMES[s], length) == 0) return (MarkupState)s;
    }
    return MARKUP_STATE_NONE;
}

bool markup_parse_attribute_variant(
    const char *attribute,
    char *base_name,
    size_t base_name_size,
    unsigned *min_width
) {
    const char *separator = strchr(attribute, ':');
    const char *base = attribute;
    size_t prefix_length = 0;
    unsigned breakpoint = 0;

    if (separator) {
        prefix_length = (size_t)(separator - attribute);
        base = separator + 1;
        if (prefix_length == 2 && memcmp(attribute, "sm", 2) == 0) {
            breakpoint = 640;
        } else if (prefix_length == 2 && memcmp(attribute, "md", 2) == 0) {
            breakpoint = 768;
        } else if (prefix_length == 2 && memcmp(attribute, "lg", 2) == 0) {
            breakpoint = 1024;
        } else if (prefix_length == 2 && memcmp(attribute, "xl", 2) == 0) {
            breakpoint = 1280;
        } else if (prefix_length == 3 && memcmp(attribute, "2xl", 3) == 0) {
            breakpoint = 1536;
        } else if (state_named(attribute, prefix_length) != MARKUP_STATE_NONE) {
            breakpoint = 0;   // estado: no depende del ancho
        } else {
            return false;
        }
    }

    size_t base_length = strlen(base);
    if (!base_length || base_length >= base_name_size) {
        return false;
    }
    memcpy(base_name, base, base_length + 1);
    if (min_width) {
        *min_width = breakpoint;
    }
    return true;
}

MarkupState markup_attribute_state(const char *attribute) {
    const char *colon = strchr(attribute, ':');
    return colon ? state_named(attribute, (size_t)(colon - attribute)) : MARKUP_STATE_NONE;
}

const char *markup_state_name(MarkupState state) {
    return state > MARKUP_STATE_NONE && state <= MARKUP_STATE_LAST ? STATE_NAMES[state] : NULL;
}

const char *markup_get_state_attribute(const MarkupNode *node, MarkupState state, const char *name) {
    const char *prefix = markup_state_name(state);
    if (!prefix) return NULL;
    char attribute[MARKUP_MAX_NAME_LENGTH];
    snprintf(attribute, sizeof attribute, "%s:%s", prefix, name);
    return markup_get_attribute(node, attribute);
}

bool markup_state_property(const char *name) {
    static const char *const properties[] = {
        "background", "color", "border", "border-width", "opacity", "shadow", "shadow-color",
        "translate-x", "translate-y", "scale", "rotate", "ring", "ring-width"
    };
    for (size_t i = 0; i < sizeof properties / sizeof properties[0]; i++) {
        if (strcmp(name, properties[i]) == 0) return true;
    }
    return false;
}

// Gana el estado más fuerte, como en Tailwind: active, luego focus, luego hover.
const char *markup_get_attribute_in_state(const MarkupNode *node, const char *name, MarkupState state,
                                          bool focused) {
    const char *value = NULL;
    if (state == MARKUP_STATE_ACTIVE && (value = markup_get_state_attribute(node, MARKUP_STATE_ACTIVE, name))) {
        return value;
    }
    if (focused && (value = markup_get_state_attribute(node, MARKUP_STATE_FOCUS, name))) return value;
    if (state == MARKUP_STATE_NONE) return NULL;
    return markup_get_state_attribute(node, MARKUP_STATE_HOVER, name);
}

const char *markup_get_attribute_at_width(
    const MarkupNode *node,
    const char *name,
    unsigned viewport_width
) {
    const char *value = markup_get_attribute(node, name);
    unsigned selected_breakpoint = 0;
    for (size_t i = 0; i < node->attribute_count; i++) {
        char base_name[MARKUP_MAX_NAME_LENGTH];
        unsigned breakpoint = 0;
        const char *attribute = node->attributes[i].name;
        if (!strchr(attribute, ':') ||
            markup_attribute_state(attribute) != MARKUP_STATE_NONE ||
            !markup_parse_attribute_variant(
                attribute,
                base_name,
                sizeof(base_name),
                &breakpoint
            ) ||
            strcmp(base_name, name) != 0 ||
            breakpoint > viewport_width ||
            breakpoint < selected_breakpoint) {
            continue;
        }
        selected_breakpoint = breakpoint;
        value = node->attributes[i].value;
    }
    return value;
}

// ¿Empieza `text` en la posición actual?
static bool lexer_at(const MarkupLexer *lexer, const char *text) {
    size_t n = strlen(text);
    return lexer->position + n <= lexer->length &&
           memcmp(lexer->source + lexer->position, text, n) == 0;
}

// Salta hasta después de `end` contando las líneas. false (y el error) si no está.
static bool lexer_skip_to(MarkupLexer *lexer, const char *end, MarkupDocument *document,
                          const char *message) {
    unsigned line = lexer->line;
    while (lexer->position < lexer->length && !lexer_at(lexer, end)) {
        if (lexer->source[lexer->position++] == '\n') lexer->line++;
    }
    if (lexer->position >= lexer->length) {
        markup_set_error(document, line, message);
        return false;
    }
    lexer->position += strlen(end);
    return true;
}

// Comentarios:
//   <!-- ... -->      entre etiquetas (también antes y después de <ui>)
//   {/* ... */}       dentro del texto, como en JSX
//   /* ... */, // ... entre los atributos de una etiqueta
// No llegan al documento. Devuelve false si había uno sin cerrar.
static bool lexer_skip_comments(MarkupLexer *lexer, MarkupDocument *document) {
    for (;;) {
        if (!lexer->in_tag && lexer_at(lexer, "<!--")) {
            lexer->position += 4;
            if (!lexer_skip_to(lexer, "-->", document, "missing --> at the end of a comment")) return false;
        } else if (!lexer->in_tag && lexer_at(lexer, "{/*")) {
            lexer->position += 3;
            if (!lexer_skip_to(lexer, "*/", document, "missing */} at the end of a comment")) return false;
            while (lexer->position < lexer->length && isspace((unsigned char)lexer->source[lexer->position])) {
                if (lexer->source[lexer->position++] == '\n') lexer->line++;
            }
            if (!lexer_at(lexer, "}")) {
                markup_set_error(document, lexer->line, "missing } after a {/* comment */}");
                return false;
            }
            lexer->position++;
        } else if (lexer->in_tag && lexer_at(lexer, "/*")) {
            lexer->position += 2;
            if (!lexer_skip_to(lexer, "*/", document, "missing */ at the end of a comment")) return false;
        } else if (lexer->in_tag && lexer_at(lexer, "//")) {
            while (lexer->position < lexer->length && lexer->source[lexer->position] != '\n') lexer->position++;
        } else {
            return true;
        }
        if (lexer->in_tag) {
            while (lexer->position < lexer->length && isspace((unsigned char)lexer->source[lexer->position])) {
                if (lexer->source[lexer->position++] == '\n') lexer->line++;
            }
        }
    }
}

int markup_lexer_next(MarkupLexer *lexer, MarkupToken *token, MarkupDocument *document) {
    if (!lexer->in_tag && !lexer_skip_comments(lexer, document)) return 0;
    *token = (MarkupToken) { .chars = lexer->source + lexer->position, .line = lexer->line };
    if (lexer->position >= lexer->length) {
        return 0;
    }

    if (!lexer->in_tag) {
        if (lexer->source[lexer->position] == '<') {
            lexer->position++;
            lexer->in_tag = true;
            token->length = 1;
            return MARKUP_TOKEN_LT;
        }
        size_t start = lexer->position;
        while (lexer->position < lexer->length && lexer->source[lexer->position] != '<' &&
               !lexer_at(lexer, "{/*")) {
            if (lexer->source[lexer->position++] == '\n') {
                lexer->line++;
            }
        }
        token->chars = lexer->source + start;
        token->length = lexer->position - start;
        return MARKUP_TOKEN_TEXT;
    }

    while (lexer->position < lexer->length &&
           isspace((unsigned char)lexer->source[lexer->position])) {
        if (lexer->source[lexer->position++] == '\n') {
            lexer->line++;
        }
    }
    if (!lexer_skip_comments(lexer, document)) return 0;
    if (lexer->position >= lexer->length) {
        markup_set_error(document, lexer->line, "unclosed tag");
        return 0;
    }

    char current = lexer->source[lexer->position++];
    token->chars = lexer->source + lexer->position - 1;
    token->length = 1;
    if (current == '>') {
        lexer->in_tag = false;
        return MARKUP_TOKEN_GT;
    }
    if (current == '/') {
        return MARKUP_TOKEN_SLASH;
    }
    if (current == '=') {
        return MARKUP_TOKEN_EQUAL;
    }
    if (current == '"' || current == '\'') {
        size_t start = lexer->position;
        while (lexer->position < lexer->length &&
               lexer->source[lexer->position] != current) {
            if (lexer->source[lexer->position++] == '\n') {
                lexer->line++;
            }
        }
        if (lexer->position >= lexer->length) {
            markup_set_error(document, token->line, "unclosed attribute value");
            return 0;
        }
        token->chars = lexer->source + start;
        token->length = lexer->position - start;
        lexer->position++;
        return MARKUP_TOKEN_STRING;
    }

    if (isspace((unsigned char)current)) {
        return markup_lexer_next(lexer, token, document);
    }
    size_t start = lexer->position - 1;
    while (lexer->position < lexer->length) {
        char next = lexer->source[lexer->position];
        bool closes = next == '/' && (lexer->position + 1 >= lexer->length ||
                                      lexer->source[lexer->position + 1] == '>');
        if (isspace((unsigned char)next) || closes || next == '=' || next == '>') {
            break;
        }
        lexer->position++;
    }
    token->chars = lexer->source + start;
    token->length = lexer->position - start;
    return MARKUP_TOKEN_NAME;
}

bool markup_parse(MarkupDocument *document, const char *source, size_t length) {
    memset(document, 0, sizeof(*document));
    MarkupLexer lexer = { .source = source, .length = length, .line = 1 };
    void *parser = MarkupParserAlloc(malloc);
    if (!parser) {
        markup_set_error(document, 0, "out of memory starting the parser");
        return false;
    }

    while (!document->failed) {
        MarkupToken token = { 0 };
        int token_type = markup_lexer_next(&lexer, &token, document);
        if (document->failed) {
            break;
        }
        MarkupParser(parser, token_type, token, document);
        if (token_type == 0) {
            break;
        }
    }
    MarkupParserFree(parser, free);
    return !document->failed;
}

bool markup_can_focus(const char *tag) {
    return strcmp(tag, "context") != 0 && strcmp(tag, "ui") != 0 && strcmp(tag, "spacer") != 0 &&
           strcmp(tag, "separator") != 0;
}

bool markup_attribute_allowed(const char *tag, const char *attribute) {
    static const char *const base_attributes[] = {
        "id", "onClick", "onhover", "onwheel", "onmousedown", "onmouseup", "onmousemove",
        "onkeydown", "onkeyup", "onkey", "onresize", "menu"
    };
    static const char *const motion_attributes[] = {
        "opacity", "transition", "duration", "ease", "delay",
        "translate-x", "translate-y", "scale", "rotate", "animate",
        "layout", "enter", "exit", "cursor"
    };
    // Topes del tamaño (max-w-md, min-h-10): todo lo que tiene uno flexible.
    static const char *const limit_attributes[] = { "min-width", "max-width", "min-height", "max-height" };
    // Fuera del flujo (encima de lo demás) y arrastrar: lo que se dibuja,
    // salvo la raíz.
    static const char *const layer_attributes[] = {
        "position", "top", "right", "bottom", "left", "z", "anchor", "drag", "drag-handle", "resize",
        // Arrastrar y soltar.
        "draggable", "drag-data", "drag-type", "drop-accept", "drop-zone",
        "ondragstart", "ondragend", "ondragenter", "ondragleave", "ondrop",
        // Lo que se selecciona en un <selection>.
        "select-data", "onselect", "onunselect"
    };
    // Lo que tiene toda caja: fondo, relleno (también por lados), esquinas,
    // borde y sombra. Cada etiqueta lo admite entero salvo donde no tiene
    // sentido (spacer, separator, image).
#define MARKUP_BOX_ATTRIBUTES \
        "background", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left", \
        "radius", "border", "border-width", "shadow", "shadow-color"
    static const char *const ui_attributes[] = {
        "background", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left",
        "gap", "width", "height", "direction", "align", "valign", "justify", "as", "action"
    };
    static const char *const container_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "gap", "width", "height", "direction", "align", "valign", "justify", "clip", "lazy",
        "modal", "onClose", "as", "href", "action"
    };
    static const char *const grid_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "gap", "width", "height", "columns", "clip", "lazy", "modal", "onClose",
        "as", "href", "action"
    };
    static const char *const text_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "width", "height", "align", "valign", "color", "size", "underline", "selectable", "bind", "ansi", "font", "bold",
        "as", "href"
    };
    static const char *const button_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "color", "size", "width", "height", "gap", "align", "valign", "clip", "font", "bold", "disabled",
        "href", "type"
    };
    static const char *const input_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "color", "size", "width", "height", "bind", "placeholder", "placeholder-color",
        "font", "bold", "disabled", "onChange", "onSubmit", "type", "min", "max", "step"
    };
    // colors: el texto del campo con colores y texto virtual (solo <textarea>).
    static const char *const textarea_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "color", "size", "width", "height", "bind", "placeholder", "placeholder-color",
        "colors", "wrap", "font", "bold", "disabled", "onChange"
    };
    static const char *const rect_attributes[] = {
        "color", "width", "height", "radius", "border", "border-width", "shadow", "shadow-color"
    };
    static const char *const spacer_attributes[] = {
        "width", "height"
    };
    static const char *const separator_attributes[] = {
        "color", "thickness", "orientation", "width", "height"
    };
    static const char *const image_attributes[] = {
        "src", "srcset", "alt", "width", "height", "fit", "border", "border-width"
    };
    static const char *const video_attributes[] = {
        "src", "width", "height", "fit", "autoplay", "loop", "muted", "controls", "border", "border-width"
    };
    static const char *const canvas_attributes[] = {
        "points", "lines", "background", "width", "height", "radius", "border", "border-width"
    };
    static const char *const outlet_attributes[] = {
        MARKUP_BOX_ATTRIBUTES, "src", "gap", "width", "height", "direction"
    };
#undef MARKUP_BOX_ATTRIBUTES
    const char *const *allowed = NULL;
    size_t count = 0;
    char base_name[MARKUP_MAX_NAME_LENGTH];
    bool responsive = strchr(attribute, ':') != NULL;
    if (!markup_parse_attribute_variant(
            attribute,
            base_name,
            sizeof(base_name),
            NULL)) {
        return false;
    }
    // hover:/active:/focus: cambian colores, borde, opacidad, sombra y
    // transformación; focus: solo existe en lo que puede tener el foco, y
    // disabled: en lo que tiene disabled.
    MarkupState state = markup_attribute_state(attribute);
    if (state != MARKUP_STATE_NONE && !markup_state_property(base_name)) {
        return false;
    }
    if (state == MARKUP_STATE_FOCUS && !markup_can_focus(tag)) {
        return false;
    }
    if (state == MARKUP_STATE_DISABLED && !markup_attribute_allowed(tag, "disabled")) {
        return false;
    }
    if (strcmp(base_name, "ring") == 0 || strcmp(base_name, "ring-width") == 0) {
        return state == MARKUP_STATE_FOCUS;
    }
    if (responsive &&
        (strcmp(base_name, "bind") == 0 ||
         strcmp(base_name, "as") == 0 ||
         strcmp(base_name, "href") == 0 ||
         strcmp(base_name, "action") == 0 ||
         strcmp(base_name, "colors") == 0 ||
         strcmp(base_name, "wrap") == 0 ||
         strcmp(base_name, "stick") == 0 ||
         strcmp(base_name, "lazy") == 0 ||
         strcmp(base_name, "disabled") == 0 ||
         strcmp(base_name, "modal") == 0 ||
         strcmp(base_name, "onClose") == 0 ||
         strcmp(base_name, "onChange") == 0 ||
         strcmp(base_name, "onSubmit") == 0 ||
         strcmp(base_name, "type") == 0 ||
         strcmp(base_name, "min") == 0 ||
         strcmp(base_name, "max") == 0 ||
         strcmp(base_name, "step") == 0 ||
         strcmp(base_name, "ansi") == 0 ||
         strcmp(base_name, "fit") == 0 ||
         strcmp(base_name, "placeholder") == 0 ||
         strcmp(base_name, "src") == 0 ||
         strcmp(base_name, "srcset") == 0 ||
         strcmp(base_name, "alt") == 0 ||
         strcmp(base_name, "autoplay") == 0 ||
         strcmp(base_name, "loop") == 0 ||
         strcmp(base_name, "muted") == 0 ||
         strcmp(base_name, "controls") == 0)) {
        return false;
    }

    if (!responsive && strcmp(tag, "context") == 0) {
        return true;
    }
    if (strcmp(base_name, "onselection") == 0) {
        return !responsive && strcmp(tag, "selection") == 0;
    }
    if (!responsive) {
        for (size_t i = 0; i < sizeof(base_attributes) / sizeof(base_attributes[0]); i++) {
            if (strcmp(base_name, base_attributes[i]) == 0) {
                return true;
            }
        }
    }
    // Opacidad, transiciones, transformaciones y animate: todo lo que se dibuja.
    if (strcmp(tag, "spacer") != 0 && strcmp(tag, "context") != 0) {
        for (size_t i = 0; i < sizeof(motion_attributes) / sizeof(motion_attributes[0]); i++) {
            if (strcmp(base_name, motion_attributes[i]) == 0) {
                return true;
            }
        }
    }
    if (strcmp(tag, "rect") != 0 && strcmp(tag, "image") != 0 && strcmp(tag, "video") != 0 &&
        strcmp(tag, "context") != 0) {
        for (size_t i = 0; i < sizeof(limit_attributes) / sizeof(limit_attributes[0]); i++) {
            if (strcmp(base_name, limit_attributes[i]) == 0) {
                return true;
            }
        }
    }
    if (strcmp(tag, "spacer") != 0 && strcmp(tag, "context") != 0 && strcmp(tag, "ui") != 0) {
        for (size_t i = 0; i < sizeof(layer_attributes) / sizeof(layer_attributes[0]); i++) {
            if (strcmp(base_name, layer_attributes[i]) == 0) {
                return true;
            }
        }
    }
    // stick="bottom": sigue al final mientras no se suba (un chat).
    if (strcmp(tag, "scroll") == 0 && strcmp(base_name, "stick") == 0) return true;
    // onend: queda poco por ver (traer lo siguiente de una lista larga).
    if (!responsive && strcmp(tag, "scroll") == 0 && strcmp(base_name, "onend") == 0) return true;
    if (strcmp(tag, "ui") == 0) {
        allowed = ui_attributes;
        count = sizeof(ui_attributes) / sizeof(ui_attributes[0]);
    } else if (strcmp(tag, "column") == 0 || strcmp(tag, "row") == 0 || strcmp(tag, "selection") == 0) {
        allowed = container_attributes;
        count = sizeof(container_attributes) / sizeof(container_attributes[0]);
    } else if (strcmp(tag, "grid") == 0) {
        allowed = grid_attributes;
        count = sizeof(grid_attributes) / sizeof(grid_attributes[0]);
    } else if (strcmp(tag, "text") == 0) {
        allowed = text_attributes;
        count = sizeof(text_attributes) / sizeof(text_attributes[0]);
    } else if (strcmp(tag, "button") == 0) {
        allowed = button_attributes;
        count = sizeof(button_attributes) / sizeof(button_attributes[0]);
    } else if (strcmp(tag, "input") == 0) {
        allowed = input_attributes;
        count = sizeof(input_attributes) / sizeof(input_attributes[0]);
    } else if (strcmp(tag, "textarea") == 0) {
        allowed = textarea_attributes;
        count = sizeof(textarea_attributes) / sizeof(textarea_attributes[0]);
    } else if (strcmp(tag, "rect") == 0) {
        allowed = rect_attributes;
        count = sizeof(rect_attributes) / sizeof(rect_attributes[0]);
    } else if (strcmp(tag, "scroll") == 0) {
        allowed = container_attributes;
        count = sizeof(container_attributes) / sizeof(container_attributes[0]);
    } else if (strcmp(tag, "spacer") == 0) {
        allowed = spacer_attributes;
        count = sizeof(spacer_attributes) / sizeof(spacer_attributes[0]);
    } else if (strcmp(tag, "separator") == 0) {
        allowed = separator_attributes;
        count = sizeof(separator_attributes) / sizeof(separator_attributes[0]);
    } else if (strcmp(tag, "image") == 0) {
        allowed = image_attributes;
        count = sizeof(image_attributes) / sizeof(image_attributes[0]);
    } else if (strcmp(tag, "video") == 0) {
        allowed = video_attributes;
        count = sizeof(video_attributes) / sizeof(video_attributes[0]);
    } else if (strcmp(tag, "canvas") == 0) {
        allowed = canvas_attributes;
        count = sizeof(canvas_attributes) / sizeof(canvas_attributes[0]);
    } else if (strcmp(tag, "outlet") == 0) {
        allowed = outlet_attributes;
        count = sizeof(outlet_attributes) / sizeof(outlet_attributes[0]);
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(base_name, allowed[i]) == 0) {
            return true;
        }
    }
    return false;
}

// El navegador no admite un enlace dentro de otro, ni un formulario.
static const MarkupNode *find_nested(const MarkupNode *node, const char *name) {
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (child->type != MARKUP_NODE_ELEMENT) continue;
        if (markup_get_attribute(child, name)) return child;
        const MarkupNode *found = find_nested(child, name);
        if (found) return found;
    }
    return NULL;
}

static bool markup_validate_node(
    MarkupDocument *document,
    const MarkupNode *node,
    bool text_parent,
    bool root_child
) {
    if (node->type == MARKUP_NODE_TEXT) {
        if (!text_parent) {
            // Con un trozo del texto, para encontrarlo.
            char message[sizeof document->error];
            const char *t = node->text;
            while (*t == ' ' || *t == '\n' || *t == '\t') t++;
            int n = 0;
            while (n < 30 && t[n] && t[n] != '\n') n++;
            snprintf(message, sizeof message, "text must be inside a <text> tag: <text>%.*s%s</text>",
                     n, t, t[n] && t[n] != '\n' ? "..." : "");
            markup_set_error(document, node->line, message);
            return false;
        }
        return true;
    }

    if (strcmp(node->name, "ui") != 0 &&
        strcmp(node->name, "column") != 0 &&
        strcmp(node->name, "row") != 0 &&
        strcmp(node->name, "grid") != 0 &&
        strcmp(node->name, "scroll") != 0 &&
        strcmp(node->name, "selection") != 0 &&
        strcmp(node->name, "text") != 0 &&
        strcmp(node->name, "button") != 0 &&
        strcmp(node->name, "input") != 0 &&
        strcmp(node->name, "textarea") != 0 &&
        strcmp(node->name, "context") != 0 &&
        strcmp(node->name, "spacer") != 0 &&
        strcmp(node->name, "separator") != 0 &&
        strcmp(node->name, "rect") != 0 &&
        strcmp(node->name, "image") != 0 &&
        strcmp(node->name, "video") != 0 &&
        strcmp(node->name, "canvas") != 0 &&
        strcmp(node->name, "outlet") != 0) {
        char message[96];
        snprintf(message, sizeof(message), "unknown tag: <%.64s>", node->name);
        markup_set_error(document, node->line, message);
        return false;
    }
    if (strcmp(node->name, "ui") == 0 && node != document->root) {
        markup_set_error(document, node->line, "<ui> can only be the root of the document");
        return false;
    }
    if (strcmp(node->name, "context") == 0 && !root_child) {
        markup_set_error(document, node->line, "<context> must be a direct child of <ui>");
        return false;
    }
    for (size_t i = 0; i < node->attribute_count; i++) {
        if (!markup_attribute_allowed(node->name, node->attributes[i].name)) {
            char message[160];
            snprintf(message, sizeof message, "unknown attribute for <%s>: '%s'",
                     node->name, node->attributes[i].name);
            markup_set_error(document, node->line, message);
            return false;
        }
        // Se mira aquí y no al leer la utilidad: en un componente, el onClick
        // puede ponerlo quien lo usa.
        if (markup_attribute_state(node->attributes[i].name) == MARKUP_STATE_FOCUS &&
            !markup_attribute_allowed(node->name, "disabled") && !markup_get_attribute(node, "onClick") &&
            !markup_get_attribute(node, "href")) {
            char message[160];
            snprintf(message, sizeof message, "focus: needs an onClick on <%s> (without it, it never has the focus): "
                     "'%s'", node->name, node->attributes[i].name);
            markup_set_error(document, node->line, message);
            return false;
        }
        if (markup_attribute_state(node->attributes[i].name) == MARKUP_STATE_SELECTED &&
            !markup_get_attribute(node, "select-data")) {
            char message[160];
            snprintf(message, sizeof message, "selected: needs select-data on <%s> (without it, it is never "
                     "selected): '%s'", node->name, node->attributes[i].name);
            markup_set_error(document, node->line, message);
            return false;
        }
    }

    static const char *const alone[] = { "href", "action" };
    for (size_t i = 0; i < 2 && strcmp(node->name, "context") != 0; i++) {
        const MarkupNode *nested = markup_get_attribute(node, alone[i]) ? find_nested(node, alone[i]) : NULL;
        if (!nested) continue;
        char message[96];
        snprintf(message, sizeof message, "'%s' cannot be inside another '%s'", alone[i], alone[i]);
        markup_set_error(document, nested->line, message);
        return false;
    }
    bool is_text = strcmp(node->name, "text") == 0;
    bool is_button = strcmp(node->name, "button") == 0;
    bool is_rect = strcmp(node->name, "rect") == 0;
    bool is_input = strcmp(node->name, "input") == 0 || strcmp(node->name, "textarea") == 0;
    bool is_context = strcmp(node->name, "context") == 0;
    bool is_spacer = strcmp(node->name, "spacer") == 0;
    bool is_separator = strcmp(node->name, "separator") == 0;
    bool is_image = strcmp(node->name, "image") == 0 || strcmp(node->name, "video") == 0;
    bool is_outlet = strcmp(node->name, "outlet") == 0;
    bool is_canvas = strcmp(node->name, "canvas") == 0;
    if (is_text || is_button) {
        for (const MarkupNode *child = node->children; child; child = child->next) {
            if (child->type != MARKUP_NODE_TEXT) {
                char message[sizeof document->error];
                snprintf(message, sizeof message,
                         "<%s> only accepts text, not <%s>: write the text directly inside "
                         "(<%s>Save</%s>) and put the styles on the <%s>",
                         node->name, child->name, node->name, node->name, node->name);
                markup_set_error(document, child->line, message);
                return false;
            }
        }
    } else if (is_rect || is_input || is_context || is_spacer || is_separator || is_image || is_outlet ||
               is_canvas) {
        if (node->children) {
            markup_set_error(
                document,
                node->line,
                is_outlet
                    ? "<outlet> gets its content from the file given in src"
                    : "this tag cannot have content"
            );
            return false;
        }
    } else {
        for (const MarkupNode *child = node->children; child; child = child->next) {
            if (!markup_validate_node(
                    document,
                    child,
                    false,
                    strcmp(node->name, "ui") == 0)) {
                return false;
            }
        }
    }
    if (is_outlet &&
        (!markup_get_attribute(node, "id") || !markup_get_attribute(node, "src"))) {
        markup_set_error(document, node->line, "<outlet> requiere id y src");
        return false;
    }
    return true;
}

bool markup_validate(MarkupDocument *document) {
    if (document->failed) {
        return false;
    }
    if (!document->root) {
        markup_set_error(document, 1, "the document is empty");
        return false;
    }
    if (!markup_expand_components(document)) {
        return false;
    }
    if (document->root->next) {
        markup_set_error(document, document->root->next->line, "the document must have a single root");
        return false;
    }
    if (document->root->type != MARKUP_NODE_ELEMENT ||
        strcmp(document->root->name, "ui") != 0) {
        markup_set_error(document, document->root->line, "the root of the document must be <ui>");
        return false;
    }
    size_t context_count = 0;
    for (const MarkupNode *node = document->root->children; node; node = node->next) {
        if (node->type == MARKUP_NODE_ELEMENT && strcmp(node->name, "context") == 0) {
            context_count++;
        }
    }
    if (context_count > 1) {
        markup_set_error(document, document->root->line, "only one <context> is allowed");
        return false;
    }
    return markup_validate_node(document, document->root, false, false);
}

void markup_free(MarkupDocument *document) {
    MarkupNode *node = document->allocated_nodes;
    while (node) {
        MarkupNode *next = node->allocated_next;
        free(node);
        node = next;
    }
    MarkupStrings *chunk = document->strings;
    while (chunk) {
        MarkupStrings *next = chunk->next;
        free(chunk);
        chunk = next;
    }
    memset(document, 0, sizeof(*document));
}
