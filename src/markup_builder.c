#include "markup_builder.h"

#include <string.h>

static MarkupToken token_from(const char *text, unsigned line) {
    return (MarkupToken) {
        .chars = text ? text : "",
        .length = text ? strlen(text) : 0,
        .line = line
    };
}

MarkupNode *markup_build_text(MarkupDocument *document, const char *text, unsigned line) {
    if (!document || document->failed) {
        return NULL;
    }
    return markup_make_text(document, token_from(text, line));
}

MarkupNode *markup_build_element(
    MarkupDocument *document,
    const char *name,
    const char *const *attribute_names,
    const char *const *attribute_values,
    size_t attribute_count,
    MarkupNode *children,
    unsigned line
) {
    if (!document || document->failed) {
        return NULL;
    }
    if (!name || !name[0]) {
        markup_set_error(document, line, "elemento sin nombre de etiqueta");
        return NULL;
    }
    MarkupAttributes attributes = { 0 };
    for (size_t i = 0; i < attribute_count; i++) {
        markup_attributes_add(
            document,
            &attributes,
            token_from(attribute_names[i], line),
            token_from(attribute_values[i], line)
        );
        if (document->failed) {
            return NULL;
        }
    }
    return markup_make_element(document, token_from(name, line), attributes, children, NULL);
}

MarkupNode *markup_build_append(MarkupNode *list, MarkupNode *node) {
    return markup_append_node(list, node);
}

bool markup_build_finish(MarkupDocument *document, MarkupNode *root) {
    if (!document) {
        return false;
    }
    document->root = root;
    return markup_validate(document);
}
