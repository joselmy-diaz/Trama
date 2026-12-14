// Utilidades al estilo de Tailwind CSS escritas como atributos sin valor:
// <row p-4 gap-2 bg-surface rounded-lg md:flex-col>. Al crear el nodo cada
// una se convierte en el atributo que ya existe (p-4 -> padding="16"), así
// que el resto de Trama (ventana, web, validación) no sabe nada de ellas.
// Con un valor booleano se activan o no: bg-primary={activa}. Un atributo
// escrito con su nombre (padding="8") gana a la utilidad; entre
// utilidades, gana la última.
#include "markup.h"
#include "theme.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLASS_MAX_LENGTH 64

typedef struct {
    MarkupDocument *document;
    MarkupNode *node;
    const char *class_name;          // la utilidad entera, para los errores
    // Atributos resultantes (los escritos y luego los de las utilidades).
    size_t count;
    char names[MARKUP_MAX_NODE_ATTRIBUTES][MARKUP_MAX_NAME_LENGTH];
    const char *values[MARKUP_MAX_NODE_ATTRIBUTES];
    char own[MARKUP_MAX_NODE_ATTRIBUTES][CLASS_MAX_LENGTH];   // valores de utilidades
    bool from_class[MARKUP_MAX_NODE_ATTRIBUTES];
} Expansion;

static bool class_error(Expansion *e, const char *reason) {
    char message[192];
    snprintf(message, sizeof message, "%s: '%s'", reason, e->class_name);
    markup_set_error(e->document, e->node->line, message);
    return false;
}

// Pone prefix:name = value, salvo que el atributo esté escrito a mano.
static bool put(Expansion *e, const char *prefix, const char *name, const char *value) {
    char full[MARKUP_MAX_NAME_LENGTH];
    if (prefix[0]) snprintf(full, sizeof full, "%s:%s", prefix, name);
    else snprintf(full, sizeof full, "%s", name);
    if (!markup_attribute_allowed(e->node->name, full)) {
        char reason[96];
        snprintf(reason, sizeof reason, "this utility does not apply to <%s>", e->node->name);
        return class_error(e, reason);
    }
    for (size_t i = 0; i < e->count; i++) {
        if (strcmp(e->names[i], full) != 0) continue;
        if (!e->from_class[i]) return true;          // el atributo escrito gana
        snprintf(e->own[i], sizeof e->own[i], "%s", value);
        return true;
    }
    if (e->count >= MARKUP_MAX_NODE_ATTRIBUTES) {
        return class_error(e, "too many attributes in an element");
    }
    size_t i = e->count++;
    snprintf(e->names[i], sizeof e->names[i], "%s", full);
    snprintf(e->own[i], sizeof e->own[i], "%s", value);
    e->values[i] = e->own[i];
    e->from_class[i] = true;
    return true;
}

// Número de la escala (1 = 4 px, como Tailwind), "px" (1 px) o "[24]" (24 px).
static bool spacing(const char *text, char *out, size_t size) {
    if (strcmp(text, "px") == 0) {
        snprintf(out, size, "1");
        return true;
    }
    bool literal = text[0] == '[';
    char number[CLASS_MAX_LENGTH];
    snprintf(number, sizeof number, "%s", literal ? text + 1 : text);
    if (literal) {
        size_t length = strlen(number);
        if (!length || number[length - 1] != ']') return false;
        number[--length] = '\0';
        if (length > 2 && strcmp(number + length - 2, "px") == 0) number[length - 2] = '\0';
    }
    char *end = NULL;
    float value = strtof(number, &end);
    if (end == number || *end || value < 0.0f) return false;
    snprintf(out, size, "%g", literal ? value : value * 4.0f);
    return true;
}

// Color del tema ("primary"), "white"/"black"/"transparent", "[#rrggbb]",
// con opacidad opcional ("primary/50"). Se guarda como texto para que el
// color salga del tema al dibujar (y cambie si cambia el tema).
static bool color(const char *text, char *out, size_t size) {
    char value[CLASS_MAX_LENGTH];
    snprintf(value, sizeof value, "%s", text);
    if (value[0] == '[') {
        char *close = strchr(value, ']');
        if (!close) return false;
        memmove(close, close + 1, strlen(close + 1) + 1);
        memmove(value, value + 1, strlen(value));
    }
    Clay_Color parsed;
    if (!trama_parse_color(value, &parsed)) return false;
    snprintf(out, size, "%s", value);
    return true;
}

// Tamaños de texto de Tailwind (en px).
static bool text_size(const char *text, char *out, size_t size) {
    static const struct { const char *name; int px; } sizes[] = {
        { "xs", 12 }, { "sm", 14 }, { "base", 16 }, { "lg", 18 }, { "xl", 20 },
        { "2xl", 24 }, { "3xl", 30 }, { "4xl", 36 }, { "5xl", 48 }, { "6xl", 60 },
        { "7xl", 72 }, { "8xl", 96 }, { "9xl", 128 }
    };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        if (strcmp(text, sizes[i].name) == 0) {
            snprintf(out, size, "%d", sizes[i].px);
            return true;
        }
    }
    if (text[0] == '[' && isdigit((unsigned char)text[1])) return spacing(text, out, size);
    return false;
}

static bool sizing(const char *text, char *out, size_t size) {
    if (strcmp(text, "full") == 0 || strcmp(text, "screen") == 0) {
        snprintf(out, size, "fill");
        return true;
    }
    if (strcmp(text, "auto") == 0 || strcmp(text, "fit") == 0) {
        snprintf(out, size, "auto");
        return true;
    }
    return spacing(text, out, size);
}

static bool radius(const char *text, char *out, size_t size) {
    static const struct { const char *name; int px; } radii[] = {
        { "", 4 }, { "-none", 0 }, { "-sm", 2 }, { "-md", 6 }, { "-lg", 8 },
        { "-xl", 12 }, { "-2xl", 16 }, { "-3xl", 24 }, { "-full", 9999 }
    };
    for (size_t i = 0; i < sizeof radii / sizeof radii[0]; i++) {
        if (strcmp(text, radii[i].name) == 0) {
            snprintf(out, size, "%d", radii[i].px);
            return true;
        }
    }
    return text[0] == '-' && text[1] == '[' && spacing(text + 1, out, size);
}

// "start"/"center"/"end" en el eje horizontal o vertical de Trama.
static const char *axis_value(const char *text, bool horizontal) {
    if (strcmp(text, "center") == 0) return "center";
    if (strcmp(text, "start") == 0) return horizontal ? "left" : "top";
    if (strcmp(text, "end") == 0) return horizontal ? "right" : "bottom";
    return NULL;
}

// ¿El atributo es una utilidad activa (sin valor o ={true})?
static bool utility_on(const char *value) { return strcmp(value, "true") == 0; }

// Dirección con un prefijo ("" = sin prefijo): 1 fila, 0 columna, -1 sin decir.
static int direction_at(const MarkupNode *node, const char *prefix) {
    char name[MARKUP_MAX_NAME_LENGTH], row[CLASS_MAX_LENGTH], column[CLASS_MAX_LENGTH];
    const char *colon = prefix[0] ? ":" : "";
    snprintf(name, sizeof name, "%s%sdirection", prefix, colon);
    snprintf(row, sizeof row, "%s%sflex-row", prefix, colon);
    snprintf(column, sizeof column, "%s%sflex-col", prefix, colon);
    int found = -1;
    for (size_t i = 0; i < node->attribute_count; i++) {
        const char *attribute = node->attributes[i].name;
        const char *value = node->attributes[i].value;
        if (strcmp(attribute, name) == 0) return strcmp(value, "row") == 0;
        if (strcmp(attribute, row) == 0 && utility_on(value)) found = 1;
        if (strcmp(attribute, column) == 0 && utility_on(value)) found = 0;
    }
    return found;
}

// ¿Los hijos van en fila? Atributo direction o utilidad flex-row/flex-col
// (con el prefijo, si no sin él) y si no, la etiqueta (<row>, <button>).
static bool is_row(const MarkupNode *node, const char *prefix) {
    int found = prefix[0] ? direction_at(node, prefix) : -1;
    if (found < 0) found = direction_at(node, "");
    // Un botón solo lleva texto: justify-center lo centra en horizontal.
    return found >= 0 ? found == 1 : strcmp(node->name, "row") == 0 || strcmp(node->name, "button") == 0;
}

static bool starts(const char *text, const char *prefix, const char **rest) {
    size_t length = strlen(prefix);
    if (strncmp(text, prefix, length) != 0) return false;
    *rest = text + length;
    return true;
}

// Una utilidad (sin el prefijo responsivo).
static bool expand_one(Expansion *e, const char *prefix, const char *name) {
    char value[MARKUP_MAX_VALUE_LENGTH];
    const char *rest;
    const char *tag = e->node->name;
    bool shape = strcmp(tag, "rect") == 0 || strcmp(tag, "separator") == 0;

    if (starts(name, "p-", &rest))
        return spacing(rest, value, sizeof value) ? put(e, prefix, "padding", value) : class_error(e, "invalid spacing");
    if (starts(name, "gap-", &rest))
        return spacing(rest, value, sizeof value) ? put(e, prefix, "gap", value) : class_error(e, "invalid spacing");
    if (starts(name, "w-", &rest))
        return sizing(rest, value, sizeof value) ? put(e, prefix, "width", value) : class_error(e, "invalid width");
    if (starts(name, "h-", &rest))
        return sizing(rest, value, sizeof value) ? put(e, prefix, "height", value) : class_error(e, "invalid height");
    if (starts(name, "size-", &rest)) {
        if (!sizing(rest, value, sizeof value)) return class_error(e, "invalid size");
        return put(e, prefix, "width", value) && put(e, prefix, "height", value);
    }
    if (starts(name, "bg-", &rest)) {
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown color");
        return put(e, prefix, shape ? "color" : "background", value);
    }
    if (starts(name, "text-", &rest)) {
        if (text_size(rest, value, sizeof value)) return put(e, prefix, "size", value);
        if (color(rest, value, sizeof value)) return put(e, prefix, "color", value);
        return class_error(e, "unknown text size or color");
    }
    if (strcmp(name, "border") == 0) return put(e, prefix, "border", "border");
    if (starts(name, "border-", &rest)) {
        if (strcmp(tag, "separator") == 0 && strspn(rest, "0123456789") == strlen(rest))
            return put(e, prefix, "thickness", rest);   // border-2 = 2 px, como en Tailwind
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown border color");
        return put(e, prefix, strcmp(tag, "separator") == 0 ? "color" : "border", value);
    }
    if (starts(name, "rounded", &rest))
        return radius(rest, value, sizeof value) ? put(e, prefix, "radius", value) : class_error(e, "unknown radius");
    if (strcmp(name, "flex-row") == 0) return put(e, prefix, "direction", "row");
    if (strcmp(name, "flex-col") == 0) return put(e, prefix, "direction", "column");
    // items-* es el eje cruzado y justify-* el principal, como en flexbox.
    bool items = starts(name, "items-", &rest);
    if (items || starts(name, "justify-", &rest)) {
        bool row = is_row(e->node, prefix);
        bool horizontal = items ? !row : row;
        const char *axis = axis_value(rest, horizontal);
        if (!axis) return class_error(e, "only start, center and end are supported");
        return put(e, prefix, horizontal ? "align" : "valign", axis);
    }
    if (strcmp(name, "center") == 0)   // atajo de Trama: centra en los dos ejes
        return put(e, prefix, "align", "center") && put(e, prefix, "valign", "center");
    if (starts(name, "grid-cols-", &rest)) return put(e, prefix, "columns", rest);
    if (starts(name, "object-", &rest)) return put(e, prefix, "fit", rest);
    if (strcmp(name, "underline") == 0) return put(e, prefix, "underline", "true");
    if (strcmp(name, "select-text") == 0) return put(e, prefix, "selectable", "true");
    if (strcmp(name, "vertical") == 0) return put(e, prefix, "orientation", "vertical");
    return class_error(e, "unknown attribute or utility");
}

// ¿Es una utilidad? Un nombre que la etiqueta no tiene como atributo, sin
// valor o con un booleano. `border` sin valor también (border="color").
static bool is_utility(const MarkupNode *node, const char *name, const char *value) {
    if (strcmp(value, "true") != 0 && strcmp(value, "false") != 0) return false;
    if (strcmp(name, "border") == 0) return true;
    return !markup_attribute_allowed(node->name, name);
}

bool markup_expand_utilities(MarkupDocument *document, MarkupNode *node) {
    bool any = false;
    for (size_t i = 0; i < node->attribute_count && !any; i++) {
        any = is_utility(node, node->attributes[i].name, node->attributes[i].value);
    }
    if (!any) return true;

    Expansion *e = calloc(1, sizeof *e);
    if (!e) {
        markup_set_error(document, node->line, "out of memory");
        return false;
    }
    e->document = document;
    e->node = node;
    // Primero los atributos escritos, que ganan a las utilidades.
    for (size_t i = 0; i < node->attribute_count; i++) {
        if (is_utility(node, node->attributes[i].name, node->attributes[i].value)) continue;
        snprintf(e->names[e->count], sizeof e->names[0], "%s", node->attributes[i].name);
        e->values[e->count++] = node->attributes[i].value;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < node->attribute_count; i++) {
        const char *token = node->attributes[i].name;
        if (!is_utility(node, token, node->attributes[i].value) ||
            !utility_on(node->attributes[i].value)) {
            continue;   // ={false}: la utilidad no se aplica
        }
        e->class_name = token;
        char prefix[8] = "";
        const char *name = token;
        const char *colon = strchr(token, ':');
        if (colon) {
            char base[MARKUP_MAX_NAME_LENGTH];
            size_t prefix_length = (size_t)(colon - token);
            if (prefix_length >= sizeof prefix ||
                !markup_parse_attribute_variant(token, base, sizeof base, NULL)) {
                ok = class_error(e, "unknown responsive prefix (sm, md, lg, xl, 2xl)");
                break;
            }
            memcpy(prefix, token, prefix_length);
            prefix[prefix_length] = '\0';
            name = colon + 1;
        }
        ok = expand_one(e, prefix, name);
    }
    if (ok) {
        // Los valores escritos apuntan al propio nodo, siempre a una posición
        // igual o posterior a la suya: se copian en orden sin pisar nada.
        node->attribute_count = e->count;
        for (size_t i = 0; i < e->count; i++) {
            snprintf(node->attributes[i].name, sizeof node->attributes[i].name, "%s", e->names[i]);
            if (e->values[i] != node->attributes[i].value) {
                memmove(node->attributes[i].value, e->values[i], strlen(e->values[i]) + 1);
            }
        }
    }
    free(e);
    return ok;
}
