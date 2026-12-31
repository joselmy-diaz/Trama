// Utilidades al estilo de Tailwind CSS escritas como atributos sin valor:
// <row p-4 gap-2 bg-surface rounded-lg shadow-md md:flex-col hover:bg-primary
// focus:border-0 transition hover:scale-105 animate-spin>. Al crear el nodo cada
// una se convierte en el atributo que ya existe (p-4 -> padding="16"), así
// que el resto de Trama (ventana, web, validación) no sabe nada de ellas.
// Con un valor booleano se activan o no: bg-primary={activa}. Un atributo
// escrito con su nombre (padding="8") gana a la utilidad; entre
// utilidades, gana la última. Una lista que se repite se puede guardar en un
// texto y ponerla con class: class="p-4 bg-surface rounded-lg".
#include "animation.h"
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
    MarkupState state = markup_attribute_state(full);
    if (state != MARKUP_STATE_NONE && !markup_state_property(name)) {
        return class_error(e, "hover:, active:, focus:, disabled:, dragging:, drop: and selected: only change background, color, border, "
                              "opacity, shadow and transform");
    }
    if (state == MARKUP_STATE_FOCUS && !markup_can_focus(e->node->name)) {
        return class_error(e, "focus: does not apply to this tag");
    }
    if (state == MARKUP_STATE_DISABLED && !markup_attribute_allowed(e->node->name, "disabled")) {
        return class_error(e, "disabled: only applies to <input>, <textarea> and <button>");
    }
    if (state != MARKUP_STATE_FOCUS && strncmp(name, "ring", 4) == 0) {
        return class_error(e, "the ring is the one of the focus: focus:ring-2, focus:ring-accent");
    }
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

// Topes del tamaño: la escala de espacios, los anchos de Tailwind (sm = 384
// px... 7xl) o none (sin tope).
static bool size_limit(const char *text, char *out, size_t size) {
    static const struct { const char *name; int px; } widths[] = {
        { "none", 0 }, { "xs", 320 }, { "sm", 384 }, { "md", 448 }, { "lg", 512 }, { "xl", 576 }, { "2xl", 672 },
        { "3xl", 768 }, { "4xl", 896 }, { "5xl", 1024 }, { "6xl", 1152 }, { "7xl", 1280 }
    };
    for (size_t i = 0; i < sizeof widths / sizeof widths[0]; i++) {
        if (strcmp(text, widths[i].name) == 0) {
            snprintf(out, size, "%d", widths[i].px);
            return true;
        }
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

// Milisegundos de duration-N y delay-N: "300" o "[300]" (también "[300ms]").
static bool milliseconds(const char *text, char *out, size_t size) {
    char number[CLASS_MAX_LENGTH];
    snprintf(number, sizeof number, "%s", text);
    size_t length = strlen(number);
    if (number[0] == '[') {
        if (length < 3 || number[length - 1] != ']') return false;
        number[--length] = '\0';
        memmove(number, number + 1, length);
        length--;
        if (length > 2 && strcmp(number + length - 2, "ms") == 0) number[length - 2] = '\0';
    }
    if (!number[0] || strspn(number, "0123456789") != strlen(number)) return false;
    unsigned long ms = strtoul(number, NULL, 10);
    if (ms > 60000) return false;
    snprintf(out, size, "%lu", ms);
    return true;
}

// opacity-N: de 0 a 100 (opacity-50 = 0.5), u opacity-[0.35].
static bool opacity(const char *text, char *out, size_t size) {
    char *end = NULL;
    if (text[0] == '[') {
        float value = strtof(text + 1, &end);
        if (end == text + 1 || strcmp(end, "]") != 0 || value < 0.0f || value > 1.0f) return false;
        snprintf(out, size, "%g", value);
        return true;
    }
    if (!text[0] || strspn(text, "0123456789") != strlen(text)) return false;
    unsigned long percent = strtoul(text, NULL, 10);
    if (percent > 100) return false;
    snprintf(out, size, "%g", (float)percent / 100.0f);
    return true;
}

// scale-N: en tanto por ciento (scale-110 = 1.1), o scale-[1.25] (el factor).
static bool scale_factor(const char *text, char *out, size_t size) {
    char *end = NULL;
    if (text[0] == '[') {
        float value = strtof(text + 1, &end);
        if (end == text + 1 || strcmp(end, "]") != 0 || !(value >= 0.0f) || value > 64.0f) return false;
        snprintf(out, size, "%g", value);
        return true;
    }
    if (!text[0] || strspn(text, "0123456789") != strlen(text)) return false;
    unsigned long percent = strtoul(text, NULL, 10);
    if (percent > 6400) return false;
    snprintf(out, size, "%g", (float)percent / 100.0f);
    return true;
}

// rotate-N: grados (rotate-45), o rotate-[17.5].
static bool degrees(const char *text, char *out, size_t size) {
    char number[CLASS_MAX_LENGTH];
    snprintf(number, sizeof number, "%s", text);
    size_t length = strlen(number);
    if (number[0] == '[') {
        if (length < 3 || number[length - 1] != ']') return false;
        number[length - 1] = '\0';
        memmove(number, number + 1, length - 1);
        length = strlen(number);
        if (length > 3 && strcmp(number + length - 3, "deg") == 0) number[length - 3] = '\0';
    } else if (!number[0] || strspn(number, "0123456789") != length) {
        return false;
    }
    char *end = NULL;
    float value = strtof(number, &end);
    if (end == number || *end || !(value >= 0.0f) || value > 36000.0f) return false;
    snprintf(out, size, "%g", value);
    return true;
}

// Cambia el signo de un número escrito ("16" -> "-16"; "0" se queda).
static void negate(char *value, size_t size) {
    if (strcmp(value, "0") == 0) return;
    char copy[CLASS_MAX_LENGTH];
    snprintf(copy, sizeof copy, "%s", value);
    snprintf(value, size, "-%s", copy);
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
    // Relleno por lados: px/py (dos lados) y pt/pr/pb/pl.
    static const struct { const char *utility; const char *first, *second; } sides[] = {
        { "px-", "padding-left", "padding-right" }, { "py-", "padding-top", "padding-bottom" },
        { "pt-", "padding-top", NULL }, { "pr-", "padding-right", NULL },
        { "pb-", "padding-bottom", NULL }, { "pl-", "padding-left", NULL },
    };
    for (size_t i = 0; i < sizeof sides / sizeof sides[0]; i++) {
        if (!starts(name, sides[i].utility, &rest)) continue;
        if (!spacing(rest, value, sizeof value)) return class_error(e, "invalid spacing");
        return put(e, prefix, sides[i].first, value) &&
               (!sides[i].second || put(e, prefix, sides[i].second, value));
    }
    if (starts(name, "gap-", &rest))
        return spacing(rest, value, sizeof value) ? put(e, prefix, "gap", value) : class_error(e, "invalid spacing");
    if (starts(name, "w-", &rest))
        return sizing(rest, value, sizeof value) ? put(e, prefix, "width", value) : class_error(e, "invalid width");
    if (starts(name, "h-", &rest))
        return sizing(rest, value, sizeof value) ? put(e, prefix, "height", value) : class_error(e, "invalid height");
    static const struct { const char *utility, *attribute; } limits[] = {
        { "min-w-", "min-width" }, { "max-w-", "max-width" }, { "min-h-", "min-height" }, { "max-h-", "max-height" },
    };
    for (size_t i = 0; i < sizeof limits / sizeof limits[0]; i++) {
        if (!starts(name, limits[i].utility, &rest)) continue;
        return size_limit(rest, value, sizeof value) ? put(e, prefix, limits[i].attribute, value)
                                                     : class_error(e, "invalid size limit (a number, sm to 7xl or none)");
    }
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
        if (strcmp(rest, "center") == 0 || strcmp(rest, "left") == 0 || strcmp(rest, "right") == 0) {
            // En un <text>: hace falta que sea más ancho que sus letras (w-full).
            if (strcmp(tag, "text") == 0 || strcmp(tag, "button") == 0) return put(e, prefix, "align", rest);
            return class_error(e, "goes on the <text>, with w-full; to place it from its container, items-center");
        }
        return class_error(e, "unknown text size or color");
    }
    if (strcmp(name, "border") == 0) return put(e, prefix, "border", "border");
    if (starts(name, "border-", &rest)) {
        // Grosor: border-0, border-2, border-[3px], border-none (= 0). En un
        // <separator> es su grosor.
        bool digits = rest[0] && strspn(rest, "0123456789") == strlen(rest);
        bool literal = rest[0] == '[' && isdigit((unsigned char)rest[1]);
        if (strcmp(rest, "none") == 0 || digits || literal) {
            if (strcmp(rest, "none") == 0) snprintf(value, sizeof value, "0");
            else if (digits) snprintf(value, sizeof value, "%s", rest);
            else if (!spacing(rest, value, sizeof value)) return class_error(e, "invalid border width");
            if (strcmp(tag, "separator") == 0) return put(e, prefix, "thickness", value);
            return put(e, prefix, "border-width", value);
        }
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown border color or width");
        return put(e, prefix, strcmp(tag, "separator") == 0 ? "color" : "border", value);
    }
    // El anillo del foco: focus:ring, focus:ring-4, focus:ring-0, focus:ring-accent.
    if (strcmp(name, "ring") == 0) return put(e, prefix, "ring-width", "2");
    if (starts(name, "ring-", &rest)) {
        if (rest[0] && strspn(rest, "0123456789") == strlen(rest)) return put(e, prefix, "ring-width", rest);
        if (rest[0] == '[' && isdigit((unsigned char)rest[1])) {
            return spacing(rest, value, sizeof value) ? put(e, prefix, "ring-width", value)
                                                      : class_error(e, "invalid ring width");
        }
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown ring color or width");
        return put(e, prefix, "ring", value);
    }
    // Sombra: shadow, shadow-sm ... shadow-2xl, shadow-none; shadow-COLOR su color.
    if (strcmp(name, "shadow") == 0) return put(e, prefix, "shadow", "base");
    if (starts(name, "shadow-", &rest)) {
        TramaShadow shadow;
        if (trama_shadow_preset(rest, &shadow)) return put(e, prefix, "shadow", rest);
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown shadow (sm, md, lg, xl, 2xl, none or a color)");
        return put(e, prefix, "shadow-color", value);
    }
    if (starts(name, "placeholder-", &rest)) {
        if (!color(rest, value, sizeof value)) return class_error(e, "unknown placeholder color");
        return put(e, prefix, "placeholder-color", value);
    }
    if (starts(name, "rounded", &rest))
        return radius(rest, value, sizeof value) ? put(e, prefix, "radius", value) : class_error(e, "unknown radius");
    if (strcmp(name, "flex-row") == 0) return put(e, prefix, "direction", "row");
    if (strcmp(name, "flex-col") == 0) return put(e, prefix, "direction", "column");
    // items-* es el eje cruzado y justify-* el principal, como en flexbox.
    if (strcmp(name, "justify-between") == 0) return put(e, prefix, "justify", "between");
    bool items = starts(name, "items-", &rest);
    if (items || starts(name, "justify-", &rest)) {
        bool row = is_row(e->node, prefix);
        bool horizontal = items ? !row : row;
        const char *axis = axis_value(rest, horizontal);
        if (!axis) return class_error(e, items ? "only start, center and end are supported"
                                               : "only start, center, end and between are supported");
        return put(e, prefix, horizontal ? "align" : "valign", axis);
    }
    if (strcmp(name, "center") == 0)   // atajo de Trama: centra en los dos ejes
        return put(e, prefix, "align", "center") && put(e, prefix, "valign", "center");
    if (starts(name, "grid-cols-", &rest)) return put(e, prefix, "columns", rest);
    if (starts(name, "object-", &rest)) return put(e, prefix, "fit", rest);
    if (starts(name, "opacity-", &rest))
        return opacity(rest, value, sizeof value) ? put(e, prefix, "opacity", value) : class_error(e, "invalid opacity (0 to 100)");
    // Transiciones (motor de animaciones, animation.c): qué se anima, cuánto
    // tarda, cuándo empieza y con qué curva.
    if (strcmp(name, "transition") == 0) return put(e, prefix, "transition", "all");
    if (starts(name, "transition-", &rest)) {
        unsigned properties;
        return trama_transition_parse_properties(rest, &properties)
            ? put(e, prefix, "transition", rest)
            : class_error(e, "unknown transition (all, colors, opacity, transform, none)");
    }
    if (starts(name, "duration-", &rest))
        return milliseconds(rest, value, sizeof value) ? put(e, prefix, "duration", value) : class_error(e, "invalid duration (0 to 60000 ms)");
    if (starts(name, "delay-", &rest))
        return milliseconds(rest, value, sizeof value) ? put(e, prefix, "delay", value) : class_error(e, "invalid delay (0 to 60000 ms)");
    if (starts(name, "ease-", &rest)) {
        TramaEase ease;
        return trama_ease_parse(rest, &ease) ? put(e, prefix, "ease", rest)
                                             : class_error(e, "unknown ease (linear, in, out, in-out, emphasized, "
                                                              "spring, snappy, bouncy)");
    }
    // Movimiento del layout, entrada y salida (animation.h, ui_layer.c).
    if (strcmp(name, "layout") == 0) return put(e, prefix, "layout", "all");
    if (strcmp(name, "layout-position") == 0) return put(e, prefix, "layout", "position");
    if (strcmp(name, "layout-size") == 0) return put(e, prefix, "layout", "size");
    if (starts(name, "enter-", &rest) || starts(name, "exit-", &rest)) {
        bool exit = name[1] == 'x';
        TramaPresence presence;
        if (!trama_presence_parse(rest, &presence) ||
            (exit && (presence == TRAMA_PRESENCE_EXPAND || presence == TRAMA_PRESENCE_EXPAND_X))) {
            return class_error(e, exit ? "unknown exit (fade, zoom, pop, slide-up/down/left/right, none)"
                                       : "unknown enter (fade, zoom, pop, slide-up/down/left/right, expand, expand-x, none)");
        }
        return put(e, prefix, exit ? "exit" : "enter", rest);
    }
    // Encima de lo demás: absolute (en su padre), fixed (en la ventana),
    // top-4, -left-2, inset-0, z-10, anchor-center.
    if (strcmp(name, "absolute") == 0 || strcmp(name, "fixed") == 0 || strcmp(name, "static") == 0)
        return put(e, prefix, "position", name);
    if (starts(name, "anchor-", &rest)) return put(e, prefix, "anchor", rest);
    if (starts(name, "z-", &rest)) {
        char *end = NULL;
        long z = strtol(rest, &end, 10);
        if (end == rest || *end || z < 0 || z > 1000) return class_error(e, "invalid z (0 to 1000)");
        return put(e, prefix, "z", rest);
    }
    {
        bool minus = name[0] == '-';
        const char *side_name = minus ? name + 1 : name;
        static const char *const sides[] = { "top", "right", "bottom", "left" };
        if (starts(side_name, "inset-", &rest)) {
            if (!spacing(rest, value, sizeof value)) return class_error(e, "invalid inset");
            if (minus) negate(value, sizeof value);
            for (size_t i = 0; i < 4; i++) if (!put(e, prefix, sides[i], value)) return false;
            return true;
        }
        for (size_t i = 0; i < 4; i++) {
            char side_prefix[16];
            snprintf(side_prefix, sizeof side_prefix, "%s-", sides[i]);
            if (starts(side_name, side_prefix, &rest)) {
                if (!spacing(rest, value, sizeof value)) return class_error(e, "invalid offset");
                if (minus) negate(value, sizeof value);
                return put(e, prefix, sides[i], value);
            }
        }
    }
    // Arrastrar: drag (libre), drag-x, drag-y; drag-handle es por dónde se coge.
    if (strcmp(name, "drag") == 0) return put(e, prefix, "drag", "true");
    if (strcmp(name, "drag-x") == 0) return put(e, prefix, "drag", "x");
    if (strcmp(name, "drag-y") == 0) return put(e, prefix, "drag", "y");
    if (strcmp(name, "drag-handle") == 0) return put(e, prefix, "drag-handle", "true");
    // Cambiar el tamaño desde la esquina (resize) o un borde (resize-x, resize-y).
    if (strcmp(name, "resize") == 0) return put(e, prefix, "resize", "true");
    if (strcmp(name, "resize-x") == 0) return put(e, prefix, "resize", "x");
    if (strcmp(name, "resize-y") == 0) return put(e, prefix, "resize", "y");
    if (strcmp(name, "resize-none") == 0) return put(e, prefix, "resize", "false");
    // Arrastrar y soltar: se coge, se lleva y se suelta en un ondrop.
    if (strcmp(name, "draggable") == 0) return put(e, prefix, "draggable", "true");
    if (strcmp(name, "drop-zone") == 0) return put(e, prefix, "drop-zone", "true");
    if (strcmp(name, "clip") == 0 || strcmp(name, "overflow-hidden") == 0) return put(e, prefix, "clip", "true");
    // Transformaciones (alrededor del centro; no cambian el layout):
    // translate-x-4 (16 px), -translate-y-2, scale-110, rotate-45, -rotate-6.
    bool negative = name[0] == '-';
    const char *positive = negative ? name + 1 : name;
    if (starts(positive, "translate-x-", &rest) || starts(positive, "translate-y-", &rest)) {
        if (!spacing(rest, value, sizeof value)) return class_error(e, "invalid translate");
        if (negative) negate(value, sizeof value);
        return put(e, prefix, positive[10] == 'x' ? "translate-x" : "translate-y", value);
    }
    if (starts(positive, "rotate-", &rest)) {
        if (!degrees(rest, value, sizeof value)) return class_error(e, "invalid rotate (degrees)");
        if (negative) negate(value, sizeof value);
        return put(e, prefix, "rotate", value);
    }
    if (negative) return class_error(e, "only translate-x/y and rotate can be negative");
    if (starts(name, "scale-", &rest))
        return scale_factor(rest, value, sizeof value) ? put(e, prefix, "scale", value) : class_error(e, "invalid scale (percent: scale-110)");
    // Animaciones con fotogramas clave: animate-spin, animate-slide-up...
    if (starts(name, "animate-", &rest)) {
        TramaKeyframes keyframes;
        return trama_keyframes_parse(rest, &keyframes)
            ? put(e, prefix, "animate", rest)
            : class_error(e, "unknown animation (spin, ping, pulse, bounce, wiggle, float, fade-in, "
                             "slide-up/down/left/right, zoom-in, shake, none)");
    }
    if (strcmp(name, "underline") == 0) return put(e, prefix, "underline", "true");
    if (strcmp(name, "select-text") == 0) return put(e, prefix, "selectable", "true");
    if (strcmp(name, "ansi") == 0) return put(e, prefix, "ansi", "true");
    if (strcmp(name, "font-mono") == 0) return put(e, prefix, "font", "mono");
    if (strcmp(name, "font-sans") == 0) return put(e, prefix, "font", "sans");
    if (strcmp(name, "font-bold") == 0 || strcmp(name, "font-semibold") == 0) return put(e, prefix, "bold", "true");
    if (strcmp(name, "font-normal") == 0) return put(e, prefix, "bold", "false");
    if (starts(name, "font-", &rest)) return class_error(e, "unknown font (bold, semibold, normal, mono or sans)");
    if (starts(name, "cursor-", &rest)) return put(e, prefix, "cursor", rest);
    if (strcmp(name, "vertical") == 0) return put(e, prefix, "orientation", "vertical");
    return class_error(e, "unknown attribute or utility");
}

// ¿Es una utilidad? Un nombre que la etiqueta no tiene como atributo, sin
// valor o con un booleano. `border` y `shadow` sin valor también (son
// atributos con otro valor: border="color", shadow="md").
static bool is_utility(const MarkupNode *node, const char *name, const char *value) {
    if (strcmp(value, "true") != 0 && strcmp(value, "false") != 0) return false;
    if (strcmp(name, "border") == 0 || strcmp(name, "shadow") == 0) return true;
    return !markup_attribute_allowed(node->name, name);
}

// class="p-4 gap-2": cada palabra, como si se hubiera escrito en la etiqueta.
static bool expand_class(MarkupDocument *document, MarkupNode *node) {
    size_t at = 0;
    while (at < node->attribute_count && strcmp(node->attributes[at].name, "class") != 0) at++;
    if (at == node->attribute_count) return true;
    const char *text = node->attributes[at].value;
    if (strcmp(text, "true") == 0 || strcmp(text, "false") == 0) text = "";
    size_t words = 0;
    for (const char *c = text; *(c += strspn(c, " \t\r\n")); c += strcspn(c, " \t\r\n")) words++;
    size_t count = node->attribute_count - 1 + words;
    if (count > MARKUP_MAX_NODE_ATTRIBUTES) {
        markup_set_error(document, node->line, "too many attributes in an element");
        return false;
    }
    MarkupAttribute all[MARKUP_MAX_NODE_ATTRIBUTES];
    size_t n = 0;
    for (size_t i = 0; i < node->attribute_count; i++) {
        if (i != at) {
            all[n++] = node->attributes[i];
            continue;
        }
        for (const char *c = text; *(c += strspn(c, " \t\r\n"));) {
            size_t length = strcspn(c, " \t\r\n");
            if (length >= sizeof all[n].name) {
                char message[96];
                snprintf(message, sizeof message, "unknown utility in class: '%.40s'", c);
                markup_set_error(document, node->line, message);
                return false;
            }
            memcpy(all[n].name, c, length);
            all[n].name[length] = '\0';
            all[n++].value = "true";
            c += length;
        }
    }
    if (!markup_reserve_attributes(document, node, n)) return false;
    memcpy(node->attributes, all, n * sizeof *all);
    node->attribute_count = n;
    return true;
}

bool markup_expand_utilities(MarkupDocument *document, MarkupNode *node) {
    if (!expand_class(document, node)) return false;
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
        char prefix[12] = "";
        const char *name = token;
        const char *colon = strchr(token, ':');
        if (colon) {
            char base[MARKUP_MAX_NAME_LENGTH];
            size_t prefix_length = (size_t)(colon - token);
            if (prefix_length >= sizeof prefix ||
                !markup_parse_attribute_variant(token, base, sizeof base, NULL)) {
                ok = class_error(e, "unknown prefix (sm, md, lg, xl, 2xl, hover, active, focus, disabled, dragging, drop, selected)");
                break;
            }
            memcpy(prefix, token, prefix_length);
            prefix[prefix_length] = '\0';
            name = colon + 1;
        }
        ok = expand_one(e, prefix, name);
    }
    if (ok) {
        // Los valores escritos ya están en la memoria del documento; los de
        // las utilidades se copian allí.
        for (size_t i = 0; ok && i < e->count; i++) {
            if (e->from_class[i] && !(e->values[i] = markup_strdup(document, e->own[i], strlen(e->own[i])))) {
                ok = false;
            }
        }
    }
    if (ok) ok = markup_reserve_attributes(document, node, e->count);
    if (ok) {
        node->attribute_count = e->count;
        for (size_t i = 0; i < e->count; i++) {
            snprintf(node->attributes[i].name, sizeof node->attributes[i].name, "%s", e->names[i]);
            node->attributes[i].value = e->values[i];
        }
    }
    free(e);
    return ok;
}
