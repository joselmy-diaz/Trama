// kintsugictl check: las etiquetas de un programa, sin ejecutarlo
// (KFN_PLUGIN_CHECK_MARKUP). Los errores son los de la ventana: cada elemento se
// construye y se valida con las mismas funciones que tk_document.c.
//
// Solo se dice lo que es un error valga lo que valga lo desconocido. Un atributo
// que sale de una expresión está, pero no se mira su valor; uno escrito antes de
// {...props} lo puede cambiar ese objeto, y cuenta igual.

#include "kintsugi_sdk.h"
#include "markup_builder.h"
#include "tk_node.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// El valor de un atributo que no se sabe: no se puede escribir en un programa.
#define UNKNOWN "\x1c"

typedef struct {
    KPluginMarkupReport report;
    void* data;
} Reporter;

typedef struct {
    const char* names[MARKUP_MAX_ATTRIBUTES];
    char        values[MARKUP_MAX_ATTRIBUTES][MARKUP_MAX_VALUE_LENGTH];
    size_t      count;
} Written;

static const char* text_of(KValue element, const char* key) {
    KValue value = dc_dict_get(element, key);
    return dc_is_string(value) ? dc_string_chars(value) : "";
}

static bool leaf(const char* tag) {
    static const char* const tags[] = { "text", "button", "rect", "input", "textarea", "context", "spacer",
                                        "separator", "image", "video", "outlet", "canvas" };
    for (size_t i = 0; i < sizeof tags / sizeof tags[0]; i++)
        if (strcmp(tag, tags[i]) == 0) return true;
    return false;
}

static bool written_has(const Written* w, const char* name) {
    for (size_t i = 0; i < w->count; i++)
        if (strcmp(w->names[i], name) == 0) return true;
    return false;
}

// Escrito dos veces, vale el último y en su sitio.
static bool written_add(Written* w, const char* name, const char* value) {
    for (size_t i = 0; i < w->count; i++) {
        if (strcmp(w->names[i], name) != 0) continue;
        w->count--;
        memmove(w->names + i, w->names + i + 1, (w->count - i) * sizeof w->names[0]);
        memmove(w->values + i, w->values + i + 1, (w->count - i) * sizeof w->values[0]);
        break;
    }
    if (w->count >= MARKUP_MAX_ATTRIBUTES) return false;
    w->names[w->count] = name;
    snprintf(w->values[w->count++], MARKUP_MAX_VALUE_LENGTH, "%s", value);
    return true;
}

static MarkupNode* build(MarkupDocument* doc, const char* tag, const Written* w, MarkupNode* children, unsigned line) {
    const char* values[MARKUP_MAX_ATTRIBUTES];
    for (size_t i = 0; w && i < w->count; i++) values[i] = w->values[i];
    return markup_build_element(doc, tag, w ? w->names : NULL, values, w ? w->count : 0, children, line);
}

// Lo de detrás de "(line 3)" y "on line 3": aquí el número no es el del programa.
static void without_line(char* message) {
    static const char* const marks[] = { " (line ", " on line " };
    for (size_t i = 0; i < 2; i++) {
        char* found = NULL;
        for (char* p = message; (p = strstr(p, marks[i])); p++) found = p;
        if (!found) continue;
        const char* end = found + strlen(marks[i]);
        end += strspn(end, "0123456789");
        if (*end == ')') end++;
        if (*end == '\0') *found = '\0';
    }
}

// El mismo texto que da la ventana: con la etiqueta, si no la nombra ya.
static void report_build(const Reporter* r, KValue element, const char* tag, const char* error) {
    char named[MARKUP_MAX_NAME_LENGTH + 3], message[320];
    snprintf(named, sizeof named, "<%.*s>", MARKUP_MAX_NAME_LENGTH - 1, tag);
    bool says = strstr(error, named) != NULL;
    snprintf(message, sizeof message, "%s%s%s", error, says ? "" : ": ", says ? "" : tag);
    r->report(r->data, element, message);
}

static bool utility_error(const char* tag, const char* name, char* error, size_t size) {
    MarkupDocument doc = { 0 };
    Written one = { .count = 0 };
    written_add(&one, name, "true");
    build(&doc, tag, &one, NULL, 1);
    bool failed = doc.failed;
    if (failed) snprintf(error, size, "%s", doc.error);
    markup_free(&doc);
    return failed;
}

// Los atributos de `element` en `w`. false: ya se ha dicho un error.
static bool read_attributes(const Reporter* r, KValue element, const char* tag, Written* w, bool* spread) {
    KValue attributes = dc_dict_get(element, "attributes");
    uint32_t n = dc_array_len(attributes), last = 0;   // detrás del último {...objeto}
    for (uint32_t i = 0; i < n; i++)
        if (kv_is_true(dc_dict_get(dc_array_get(attributes, i), "spread"))) last = i + 1;
    *spread = last > 0;
    bool fits = true;
    for (uint32_t i = 0; i < n && fits; i++) {
        KValue one = dc_array_get(attributes, i);
        if (kv_is_true(dc_dict_get(one, "spread"))) continue;
        const char* name = text_of(one, "name");
        bool known = !kv_is_true(dc_dict_get(one, "unknown"));
        char value[MARKUP_MAX_VALUE_LENGTH];
        if (known && !tk_value_text(dc_dict_get(one, "value"), value, sizeof value)) continue;
        if (strcmp(name, "class") == 0) {
            if (known && i >= last) fits = written_add(w, name, value);
            continue;
        }
        bool attribute = strlen(name) < MARKUP_MAX_NAME_LENGTH && markup_attribute_allowed(tag, name);
        if (attribute) {
            fits = written_add(w, name, known && i >= last ? value : UNKNOWN);
        } else if (known && strcmp(value, "true") != 0) {
            // Una utilidad apagada no está; con otro valor, es un nombre que no existe.
            if (strcmp(value, "false") != 0) fits = written_add(w, name, value);
        } else if (i >= last) {
            fits = written_add(w, name, "true");   // {condición}: cuando sea cierta
        } else {
            char error[192];
            if (utility_error(tag, name, error, sizeof error)) {
                report_build(r, element, tag, error);
                return false;
            }
        }
    }
    // Con un {...objeto} puede estar todo lo que otro atributo o la etiqueta necesita.
    static const char* const needed[] = { "onClick", "select-data", "id", "src" };
    for (size_t i = 0; *spread && i < sizeof needed / sizeof needed[0]; i++) {
        if (!written_has(w, needed[i]) && markup_attribute_allowed(tag, needed[i])) fits = fits && written_add(w, needed[i], UNKNOWN);
    }
    return fits;   // con más de 32 no se sigue
}

// Quita lo desconocido, y min, max y step si no se sabe el tipo del campo.
static void keep_known(MarkupNode* node, bool spread) {
    const char* type = markup_get_attribute(node, "type");
    bool any_type = (type && strcmp(type, UNKNOWN) == 0) || (!type && spread);
    size_t kept = 0;
    for (size_t i = 0; i < node->attribute_count; i++) {
        const MarkupAttribute* a = &node->attributes[i];
        if (strcmp(a->value, UNKNOWN) == 0) continue;
        if (any_type && (strcmp(a->name, "min") == 0 || strcmp(a->name, "max") == 0 || strcmp(a->name, "step") == 0)) continue;
        node->attributes[kept++] = *a;
    }
    node->attribute_count = kept;
}

// `element` sin lo de dentro, salvo los hijos que no puede tener.
static void check_alone(const Reporter* r, KValue element) {
    const char* tag = text_of(element, "tag");
    Written* w = calloc(1, sizeof *w);
    bool spread;
    if (!w || !read_attributes(r, element, tag, w, &spread)) { free(w); return; }

    MarkupDocument doc = { 0 };
    bool ui = strcmp(tag, "ui") == 0;
    KValue children = dc_dict_get(element, "children");
    MarkupNode* inside = NULL;
    for (uint32_t i = 0; i < dc_array_len(children); i++) {
        KValue child = dc_array_get(children, i);
        unsigned line = 2 + i;
        if (dc_is_string(child)) {
            if (leaf(tag)) inside = markup_build_append(inside, markup_build_text(&doc, dc_string_chars(child), line));
            continue;
        }
        const char* name = text_of(child, "tag");
        if (leaf(tag) || strcmp(name, "ui") == 0 || (!ui && strcmp(name, "context") == 0))
            inside = markup_build_append(inside, build(&doc, name, NULL, NULL, line));
    }
    MarkupNode* node = build(&doc, tag, w, inside, 1);
    if (!node) {
        report_build(r, element, tag, doc.error);
    } else {
        // Un <ui> dentro de otra etiqueta ya lo dice quien lo contiene.
        MarkupNode* root = ui ? node : build(&doc, "ui", NULL, node, 0);
        if (!markup_build_finish(&doc, root)) {
            uint32_t at = doc.error_line >= 2 ? doc.error_line - 2 : UINT32_MAX;
            KValue wrong = at < dc_array_len(children) ? dc_array_get(children, at) : KV_NULL;
            r->report(r->data, dc_is_dict(wrong) ? wrong : element, doc.error);
        } else {
            char error[192] = { 0 };
            node->children = NULL;
            keep_known(node, spread);
            if (!trama_ui_validate_styles(node, error, sizeof error)) {
                without_line(error);
                r->report(r->data, element, error);
            }
        }
    }
    markup_free(&doc);
    free(w);
}

static bool writes(KValue element, const char* name) {
    KValue attributes = dc_dict_get(element, "attributes");
    for (uint32_t i = 0; i < dc_array_len(attributes); i++) {
        KValue one = dc_array_get(attributes, i);
        if (strcmp(text_of(one, "name"), name) == 0 && !kv_is_true(dc_dict_get(one, "unknown"))) return true;
    }
    return false;
}

// link y form: dentro de una etiqueta con href o action.
static void check(const Reporter* r, KValue element, bool link, bool form) {
    check_alone(r, element);
    bool here_link = writes(element, "href"), here_form = writes(element, "action");
    if (link && here_link) r->report(r->data, element, "'href' cannot be inside another 'href'");
    if (form && here_form) r->report(r->data, element, "'action' cannot be inside another 'action'");
    KValue children = dc_dict_get(element, "children");
    for (uint32_t i = 0; i < dc_array_len(children); i++) {
        KValue child = dc_array_get(children, i);
        if (dc_is_dict(child)) check(r, child, link || here_link, form || here_form);
    }
}

KFN_PLUGIN_CHECK_MARKUP(element, report, data) {
    Reporter r = { .report = report, .data = data };
    check(&r, element, false, false);
}
