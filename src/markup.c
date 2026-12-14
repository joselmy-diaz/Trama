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

static MarkupNode *markup_allocate_node(MarkupDocument *document, MarkupNodeType type, unsigned line) {
    if (document->node_count >= MARKUP_MAX_NODES) {
        markup_set_error(document, line, "too many elements");
        return NULL;
    }

    MarkupNode *node = calloc(1, sizeof(*node));
    if (!node) {
        markup_set_error(document, line, "out of memory creating an element");
        return NULL;
    }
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
        markup_copy_token(
            document,
            node->text,
            sizeof(node->text),
            text,
            "texto demasiado largo"
        );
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
    };
    char *out = node->text;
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
    for (size_t i = 0; i < attributes.count; i++) {
        if (!markup_copy_token(
                document,
                node->attributes[i].name,
                sizeof(node->attributes[i].name),
                attributes.items[i].name,
                "attribute name too long") ||
            !markup_copy_token(
                document,
                node->attributes[i].value,
                sizeof(node->attributes[i].value),
                attributes.items[i].value,
                "attribute value too long")) {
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
    if (strcmp(node->name, "context") != 0 && !markup_expand_utilities(document, node)) {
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

int markup_lexer_next(MarkupLexer *lexer, MarkupToken *token, MarkupDocument *document) {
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
        while (lexer->position < lexer->length && lexer->source[lexer->position] != '<') {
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

bool markup_attribute_allowed(const char *tag, const char *attribute) {
    static const char *const base_attributes[] = {
        "id", "onclick", "onhover", "onwheel", "onmousedown", "onmouseup",
        "onkeydown", "onkeyup", "onresize"
    };
    static const char *const ui_attributes[] = {
        "background", "padding", "gap", "width", "height", "direction", "align", "valign"
    };
    static const char *const container_attributes[] = {
        "background", "padding", "gap", "width", "height", "direction",
        "radius", "border", "align", "valign"
    };
    static const char *const grid_attributes[] = {
        "background", "padding", "gap", "width", "height", "columns",
        "radius", "border"
    };
    static const char *const text_attributes[] = {
        "color", "size", "underline", "selectable", "bind"
    };
    static const char *const button_attributes[] = {
        "background", "color", "size", "width", "height", "radius", "padding", "gap",
        "border", "align", "valign"
    };
    static const char *const input_attributes[] = {
        "background", "color", "width", "height", "radius", "padding", "bind",
        "placeholder"
    };
    static const char *const rect_attributes[] = {
        "color", "width", "height", "radius"
    };
    static const char *const scroll_attributes[] = {
        "background", "padding", "gap", "width", "height", "radius", "direction",
        "border", "align", "valign"
    };
    static const char *const spacer_attributes[] = {
        "width", "height"
    };
    static const char *const separator_attributes[] = {
        "color", "thickness", "orientation", "width", "height"
    };
    static const char *const image_attributes[] = {
        "src", "width", "height", "fit"
    };
    static const char *const video_attributes[] = {
        "src", "width", "height", "fit", "autoplay", "loop", "muted", "controls"
    };
    static const char *const outlet_attributes[] = {
        "src", "background", "padding", "gap", "width", "height", "direction"
    };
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
    if (responsive &&
        (strcmp(base_name, "bind") == 0 ||
         strcmp(base_name, "fit") == 0 ||
         strcmp(base_name, "placeholder") == 0 ||
         strcmp(base_name, "src") == 0 ||
         strcmp(base_name, "autoplay") == 0 ||
         strcmp(base_name, "loop") == 0 ||
         strcmp(base_name, "muted") == 0 ||
         strcmp(base_name, "controls") == 0)) {
        return false;
    }

    if (!responsive && strcmp(tag, "context") == 0) {
        return true;
    }
    if (!responsive) {
        for (size_t i = 0; i < sizeof(base_attributes) / sizeof(base_attributes[0]); i++) {
            if (strcmp(base_name, base_attributes[i]) == 0) {
                return true;
            }
        }
    }
    if (strcmp(tag, "ui") == 0) {
        allowed = ui_attributes;
        count = sizeof(ui_attributes) / sizeof(ui_attributes[0]);
    } else if (strcmp(tag, "column") == 0 || strcmp(tag, "row") == 0) {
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
    } else if (strcmp(tag, "rect") == 0) {
        allowed = rect_attributes;
        count = sizeof(rect_attributes) / sizeof(rect_attributes[0]);
    } else if (strcmp(tag, "scroll") == 0) {
        allowed = scroll_attributes;
        count = sizeof(scroll_attributes) / sizeof(scroll_attributes[0]);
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

static bool markup_validate_node(
    MarkupDocument *document,
    const MarkupNode *node,
    bool text_parent,
    bool root_child
) {
    if (node->type == MARKUP_NODE_TEXT) {
        if (!text_parent) {
            markup_set_error(document, node->line, "text must be inside a <text> tag");
            return false;
        }
        return true;
    }

    if (strcmp(node->name, "ui") != 0 &&
        strcmp(node->name, "column") != 0 &&
        strcmp(node->name, "row") != 0 &&
        strcmp(node->name, "grid") != 0 &&
        strcmp(node->name, "scroll") != 0 &&
        strcmp(node->name, "text") != 0 &&
        strcmp(node->name, "button") != 0 &&
        strcmp(node->name, "input") != 0 &&
        strcmp(node->name, "context") != 0 &&
        strcmp(node->name, "spacer") != 0 &&
        strcmp(node->name, "separator") != 0 &&
        strcmp(node->name, "rect") != 0 &&
        strcmp(node->name, "image") != 0 &&
        strcmp(node->name, "video") != 0 &&
        strcmp(node->name, "outlet") != 0) {
        markup_set_error(document, node->line, "etiqueta desconocida");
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
    }

    bool is_text = strcmp(node->name, "text") == 0;
    bool is_button = strcmp(node->name, "button") == 0;
    bool is_rect = strcmp(node->name, "rect") == 0;
    bool is_input = strcmp(node->name, "input") == 0;
    bool is_context = strcmp(node->name, "context") == 0;
    bool is_spacer = strcmp(node->name, "spacer") == 0;
    bool is_separator = strcmp(node->name, "separator") == 0;
    bool is_image = strcmp(node->name, "image") == 0 || strcmp(node->name, "video") == 0;
    bool is_outlet = strcmp(node->name, "outlet") == 0;
    if (is_text || is_button) {
        for (const MarkupNode *child = node->children; child; child = child->next) {
            if (child->type != MARKUP_NODE_TEXT) {
                markup_set_error(document, child->line, "a text tag only accepts text");
                return false;
            }
        }
    } else if (is_rect || is_input || is_context || is_spacer || is_separator || is_image || is_outlet) {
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
    memset(document, 0, sizeof(*document));
}
