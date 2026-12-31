#include "tk_document.h"

#include "markup_builder.h"
#include "tk_node.h"
#include "tk_order.h"
#include "tk_values.h"
#include "kintsugi_sdk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Marca de los atributos que guardan una referencia a `handlers`: no puede
// aparecer en un nombre de función escrito a mano.
#define TK_HANDLER_MARK '\x1f'
// Igual para los puntos o las líneas de un <canvas> (TkDocument.canvases).
#define TK_POINTS_MARK '\x1e'
// Y para menu={lista o función} (también en `handlers`).
#define TK_MENU_MARK '\x1d'
#define TK_POINT_STRIDE 5
#define TK_LINE_STRIDE 7

typedef struct Builder Builder;

typedef struct {
    char   names[MARKUP_MAX_ATTRIBUTES][MARKUP_MAX_NAME_LENGTH];
    char   values[MARKUP_MAX_ATTRIBUTES][MARKUP_MAX_VALUE_LENGTH];
    size_t count;
    bool   failed;
    Builder* builder;
} AttributeList;

struct Builder {
    TkDocument* doc;
    struct VM*  vm;
    unsigned    next_line;   // orden de los elementos: identifica <scroll> entre reconstrucciones
    char*       error;
    size_t      error_size;
    bool        located;     // el error ya dice dónde
    // Dónde se escribió cada elemento (por su orden, next_line): el "at" del
    // nodo del script (tk_node_at), para decir la línea en los errores.
    size_t*     at;
    size_t      at_cap;
    // Una sola lista para todos los elementos (32 KB): los atributos de uno
    // se leen después de sus hijos, justo antes de crearlo.
    AttributeList* attrs;
};

static bool set_error(Builder* b, const char* message, const char* detail) {
    if (!b->error[0]) snprintf(b->error, b->error_size, "%s%s%s", message, detail ? ": " : "", detail ? detail : "");
    return false;
}

static void remember_at(Builder* b, unsigned line, size_t at) {
    if (line >= b->at_cap) {
        size_t cap = b->at_cap ? b->at_cap * 2 : 64;
        while (cap <= line) cap *= 2;
        size_t* grown = realloc(b->at, cap * sizeof *grown);
        if (!grown) return;   // sin memoria: el error no dirá la línea
        memset(grown + b->at_cap, 0, (cap - b->at_cap) * sizeof *grown);
        b->at = grown;
        b->at_cap = cap;
    }
    b->at[line] = at;
}

// Pone delante del error dónde se escribió el elemento número `line`
// ("app.pz:12 (in Card): "), si se sabe y aún no lo dice.
static void locate_error(Builder* b, unsigned line) {
    if (b->located || !b->vm || !b->error[0] || line >= b->at_cap || b->at[line] == 0) return;
    char where[192];
    vm_where(b->vm, b->at[line] - 1, where, sizeof where);
    if (where[0] == '[') return;   // sin información de depuración: "[0042]" no ayuda
    size_t n = strlen(where), len = strlen(b->error);
    if (n + 1 + len + 1 > b->error_size) len = b->error_size > n + 2 ? b->error_size - n - 2 : 0;
    memmove(b->error + n + 1, b->error, len);
    memcpy(b->error, where, n);
    b->error[n] = ' ';
    b->error[n + 1 + len] = '\0';
    b->located = true;
}

static bool is_event_attribute(const char* name) {
    return strncmp(name, "on", 2) == 0;
}

static float number_of(KValue v) { return kv_is_number(v) ? (float)kv_to_number(v) : 0.0f; }

// Pasa los números del script a TramaPoint (una vez por documento): un punto son
// TK_POINT_STRIDE (x, y, radio, color, opacidad) y una línea, TK_LINE_STRIDE (x1, y1,
// x2, y2, grosor, color, opacidad), que da dos TramaPoint. Se leen directamente de los
// elementos del arreglo, con una sola búsqueda en la arena (dc_array_get buscaba el
// arreglo otra vez para cada número: miles por frame en un lienzo animado).
static uint32_t color_of(KValue color, KValue opacity) {
    float alpha = number_of(opacity);
    alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    return ((uint32_t)kv_num_to_i64(number_of(color)) & 0xFFFFFFu) << 8 | (uint32_t)(alpha * 255.0f + 0.5f);
}
static bool add_points(Builder* b, KValue array, bool lines, size_t* index) {
    TkDocument* doc = b->doc;
    TkCanvasPoints* grown = realloc(doc->canvases, (doc->ncanvases + 1) * sizeof *grown);
    if (!grown) return false;
    doc->canvases = grown;
    DcArray* a = dc_is_array(array) ? arena_get(array) : NULL;
    const KValue* items = a ? a->items : NULL;
    size_t stride = lines ? TK_LINE_STRIDE : TK_POINT_STRIDE;
    size_t n = a ? a->length / stride : 0;
    size_t count = lines ? 2 * n : n;
    TramaPoint* points = count ? malloc(count * sizeof *points) : NULL;
    if (count && !points) return false;
    for (size_t i = 0; i < n; i++) {
        const KValue* p = items + i * stride;
        if (!lines) {
            points[i] = (TramaPoint){ number_of(p[0]), number_of(p[1]), number_of(p[2]), color_of(p[3], p[4]) };
            continue;
        }
        float half = number_of(p[4]) / 2.0f;
        uint32_t color = color_of(p[5], p[6]);
        points[2 * i] = (TramaPoint){ number_of(p[0]), number_of(p[1]), half, color };
        points[2 * i + 1] = (TramaPoint){ number_of(p[2]), number_of(p[3]), half, color };
    }
    *index = doc->ncanvases;
    doc->canvases[doc->ncanvases++] = (TkCanvasPoints){ points, count };
    return true;
}

// Un atributo que no vale: el motivo y se para (el elemento no se construye).
static bool fail(AttributeList* list, const char* message, const char* detail) {
    set_error(list->builder, message, detail);
    list->failed = true;
    return false;
}

static bool collect_attribute(const char* key, KValue value, void* ud) {
    AttributeList* list = ud;
    Builder* b = list->builder;
    if (kv_is_null(value)) return true;   // atributo={null}: como si no estuviera
    if (list->count >= MARKUP_MAX_ATTRIBUTES) {
        return fail(list, "too many attributes in an element", key);
    }
    if (strlen(key) >= MARKUP_MAX_NAME_LENGTH) {
        return fail(list, "attribute name too long", key);
    }
    char* out = list->values[list->count];
    if (strcmp(key, "menu") == 0) {
        // Se lee al abrir el menú (tk_view.c): así refleja el estado de ese momento.
        if (!dc_is_array(value) && !vm_is_callable(value)) {
            return fail(list, "menu must be a list of options or a function that returns one", key);
        }
        uint32_t index = dc_array_len(b->doc->handlers);
        dc_array_push(b->doc->handlers, value);
        snprintf(out, MARKUP_MAX_VALUE_LENGTH, "%c%u", TK_MENU_MARK, index);
    } else if (strcmp(key, "bind") == 0 && dc_is_dict(value)) {
        // bind={task.name} con task local: {object, field} (markup.yinc).
        KValue object = dc_dict_get(value, "object"), field = dc_dict_get(value, "field");
        if (!dc_is_dict(object) || !dc_is_string(field)) {
            return fail(list, "bind needs a field of an object", dc_is_string(field) ? dc_string_chars(field) : key);
        }
        dc_array_push(b->doc->binds, object);
        tk_values_bind_name(object, dc_string_chars(field), out, MARKUP_MAX_VALUE_LENGTH);
    } else if (strcmp(key, "class") == 0 && kv_is_bool(value)) {
        return true;   // class={active && "bg-primary"} con active a false
    } else if ((strcmp(key, "points") == 0 || strcmp(key, "lines") == 0) && dc_is_array(value)) {
        size_t index;
        if (!add_points(b, value, key[0] == 'l', &index)) {
            return fail(list, "out of memory for a <canvas>", key);
        }
        snprintf(out, MARKUP_MAX_VALUE_LENGTH, "%c%zu", TK_POINTS_MARK, index);
    } else if (vm_is_callable(value)) {   // también closures: onClick={() => ...}
        if (!is_event_attribute(key)) {
            return fail(list, "only events (on...) accept a function", key);
        }
        uint32_t index = dc_array_len(b->doc->handlers);
        dc_array_push(b->doc->handlers, value);
        snprintf(out, MARKUP_MAX_VALUE_LENGTH, "%c%u", TK_HANDLER_MARK, index);
    } else if (!tk_value_text(value, out, MARKUP_MAX_VALUE_LENGTH)) {
        return fail(list, "attribute value not supported (use text, number, bool or function)", key);
    }
    snprintf(list->names[list->count], MARKUP_MAX_NAME_LENGTH, "%s", key);
    list->count++;
    return true;
}

static MarkupNode* build_children(Builder* b, KValue children, const char* parent,
                                  unsigned parent_line, bool* ok);

static MarkupNode* build_element(Builder* b, KValue node, bool* ok) {
    unsigned line = ++b->next_line;
    remember_at(b, line, tk_node_at(node));
    MarkupNode* children = build_children(b, tk_node_children(node), tk_node_tag(node), line, ok);
    if (!*ok) return NULL;
    AttributeList* attrs = b->attrs;
    attrs->count = 0;
    attrs->failed = false;
    attrs->builder = b;
    KValue attr_dict = tk_node_attrs(node);
    tk_order_foreach(attr_dict, tk_node_order(node), collect_attribute, attrs);
    if (attrs->failed) {
        locate_error(b, line);
        *ok = false;
        return NULL;
    }

    const char* names[MARKUP_MAX_ATTRIBUTES];
    const char* values[MARKUP_MAX_ATTRIBUTES];
    for (size_t i = 0; i < attrs->count; i++) {
        names[i] = attrs->names[i];
        values[i] = attrs->values[i];
    }
    MarkupNode* element = markup_build_element(&b->doc->page.document, tk_node_tag(node),
                                               names, values, attrs->count, children, line);
    if (!element) {
        // La etiqueta, si el mensaje no la nombra ya ("... <rect>: 'p-4'").
        const char* tag = tk_node_tag(node);
        char named[MARKUP_MAX_NAME_LENGTH + 3];
        snprintf(named, sizeof named, "<%s>", tag);
        bool says_tag = strstr(b->doc->page.document.error, named) != NULL;
        *ok = set_error(b, b->doc->page.document.error, says_tag ? NULL : tag);
        locate_error(b, line);
    }
    return element;
}

static bool is_text_value(KValue v) {
    return !tk_is_node(v) && !dc_is_array(v) && !kv_is_null(v);
}

// Los trozos de texto seguidos desde `children[*i]` (texto, número o
// booleano), en uno solo: «Hello {name}!» es una frase, no tres líneas. Con el
// número de su elemento; deja *i en el siguiente que no es texto.
static MarkupNode* build_text(Builder* b, KValue children, uint32_t* i, unsigned line, bool* ok) {
    // Casi siempre cabe en `small`; si no, crece (un texto no tiene límite).
    char small[MARKUP_MAX_VALUE_LENGTH];
    char* text = small;
    size_t length = 0, cap = sizeof small;
    uint32_t n = dc_array_len(children);
    MarkupNode* node = NULL;
    for (; *i < n; ++*i) {
        KValue child = dc_array_get(children, *i);
        if (kv_is_null(child)) continue;
        if (!is_text_value(child)) break;
        char number[64];
        const char* piece = number;
        if (dc_is_string(child)) {
            piece = dc_string_chars(child);
        } else if (!tk_value_text(child, number, sizeof number)) {
            *ok = set_error(b, "child not supported", dc_kind_name(child));
            locate_error(b, line);
            goto done;
        }
        size_t extra = strlen(piece);
        if (length + extra >= cap) {
            size_t grown_cap = (length + extra + 1) * 2;
            char* grown = realloc(text == small ? NULL : text, grown_cap);
            if (!grown) {
                *ok = set_error(b, "out of memory for the document", NULL);
                goto done;
            }
            if (text == small) memcpy(grown, small, length);
            text = grown;
            cap = grown_cap;
        }
        memcpy(text + length, piece, extra);
        length += extra;
    }
    text[length] = '\0';
    node = markup_build_text(&b->doc->page.document, text, line);
    if (b->doc->page.document.failed) {
        *ok = set_error(b, b->doc->page.document.error, NULL);
        locate_error(b, line);
    }
done:
    if (text != small) free(text);
    return node;
}

// Los hijos de `parent`. En <text> y <button> el texto va tal cual; en un
// contenedor, cada tramo de texto seguido (<column>Total: {n}</column>) va
// dentro de un <text> propio, como si se hubiera escrito.
static MarkupNode* build_children(Builder* b, KValue children, const char* parent,
                                  unsigned parent_line, bool* ok) {
    bool text_parent = strcmp(parent, "text") == 0 || strcmp(parent, "button") == 0;
    MarkupNode* list = NULL;
    uint32_t n = dc_is_array(children) ? dc_array_len(children) : 0;
    for (uint32_t i = 0; i < n && *ok; i++) {
        KValue child = dc_array_get(children, i);
        if (dc_is_array(child)) {
            list = markup_build_append(list, build_children(b, child, parent, parent_line, ok));
        } else if (tk_is_node(child)) {
            list = markup_build_append(list, build_element(b, child, ok));
        } else if (kv_is_null(child)) {
            continue;
        } else if (text_parent) {
            list = markup_build_append(list, build_text(b, children, &i, parent_line, ok));
            i--;   // el bucle de fuera pasa al siguiente
        } else {
            unsigned line = ++b->next_line;
            remember_at(b, line, parent_line < b->at_cap ? b->at[parent_line] : 0);
            MarkupNode* texts = NULL;
            while (i < n && *ok && is_text_value(dc_array_get(children, i))) {
                texts = markup_build_append(texts, build_text(b, children, &i, line, ok));
            }
            i--;   // el bucle de fuera pasa al siguiente que no es texto
            if (!*ok) break;
            MarkupNode* wrap = markup_build_element(&b->doc->page.document, "text", NULL, NULL, 0, texts, line);
            if (!wrap) {
                *ok = set_error(b, b->doc->page.document.error, "text");
                locate_error(b, line);
            }
            list = markup_build_append(list, wrap);
        }
    }
    return list;
}

TkDocument* tk_document_build(struct VM* vm, KValue view, const char* base_path,
                              char* error, size_t error_size) {
    if (!error || error_size == 0) return NULL;
    error[0] = '\0';
    TkDocument* doc = calloc(1, sizeof *doc);
    if (!doc) {
        snprintf(error, error_size, "out of memory for the document");
        return NULL;
    }
    doc->handlers = dc_array_new(4);
    doc->binds = dc_array_new(0);
    doc->page.host_events = true;
    snprintf(doc->page.path, sizeof doc->page.path, "%s", base_path ? base_path : "");

    Builder b = { .doc = doc, .vm = vm, .error = error, .error_size = error_size,
                  .attrs = malloc(sizeof(AttributeList)) };
    bool ok = b.attrs != NULL;
    if (!ok) set_error(&b, "out of memory for the document", NULL);
    MarkupNode* root = NULL;
    if (!ok) {
        // sin memoria: el error ya está puesto
    } else if (tk_is_node(view) && strcmp(tk_node_tag(view), "ui") == 0) {
        root = build_element(&b, view, &ok);
    } else if (tk_is_node(view) || dc_is_array(view)) {
        // La ventana necesita una raíz <ui>: se envuelve lo que devolvió el script.
        KValue list = dc_is_array(view) ? (dc_retain(view), view) : dc_array_new(1);
        if (!dc_is_array(view)) dc_array_push(list, view);
        MarkupNode* children = build_children(&b, list, "ui", 0, &ok);
        dc_release(list);
        if (ok) {
            root = markup_build_element(&doc->page.document, "ui", NULL, NULL, 0, children, 0);
            if (!root) ok = set_error(&b, doc->page.document.error, NULL);
        }
    } else {
        ok = set_error(&b, "the view must be a Trama object", dc_kind_name(view));
    }

    if (ok && !markup_build_finish(&doc->page.document, root)) {
        // El orden del elemento que falla (error_line) dice dónde se escribió.
        set_error(&b, doc->page.document.error, NULL);
        locate_error(&b, doc->page.document.error_line);
        char detail[384];
        snprintf(detail, sizeof detail, "%s", error);
        error[0] = '\0';
        ok = set_error(&b, "invalid Trama document", detail);
    }
    if (ok && !trama_page_prepare(&doc->page, error, error_size)) ok = false;
    free(b.attrs);
    free(b.at);
    if (!ok) {
        tk_document_destroy(doc);
        return NULL;
    }
    return doc;
}

void tk_document_destroy(TkDocument* document) {
    if (!document) return;
    trama_page_destroy(&document->page);
    dc_release(document->handlers);
    dc_release(document->binds);
    for (size_t i = 0; i < document->ncanvases; i++) free(document->canvases[i].points);
    free(document->canvases);
    free(document);
}

const TramaPoint* tk_document_points(const TkDocument* document, const char* attribute_value,
                                     size_t* count) {
    *count = 0;
    if (!document || !attribute_value || attribute_value[0] != TK_POINTS_MARK) return NULL;
    char* end = NULL;
    unsigned long index = strtoul(attribute_value + 1, &end, 10);
    if (!end || *end != '\0' || index >= document->ncanvases) return NULL;
    *count = document->canvases[index].count;
    return document->canvases[index].points;
}

static KValue stored_value(const TkDocument* document, const char* attribute_value, char mark) {
    if (!document || !attribute_value || attribute_value[0] != mark) return KV_NULL;
    char* end = NULL;
    unsigned long index = strtoul(attribute_value + 1, &end, 10);
    if (!end || *end != '\0' || index >= dc_array_len(document->handlers)) return KV_NULL;
    return dc_array_get(document->handlers, (int64_t)index);
}

KValue tk_document_handler(const TkDocument* document, const char* attribute_value) {
    return stored_value(document, attribute_value, TK_HANDLER_MARK);
}

KValue tk_document_menu(const TkDocument* document, const char* attribute_value) {
    return stored_value(document, attribute_value, TK_MENU_MARK);
}

// ---------------------------------------------------------------------------
// Texto .trama

typedef struct {
    char*  data;
    size_t len;
    size_t cap;
} Out;

static void out_add(Out* o, const char* s) {
    size_t n = strlen(s);
    if (o->len + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap : 256;
        while (o->len + n + 1 > cap) cap *= 2;
        char* data = realloc(o->data, cap);
        if (!data) return;
        o->data = data;
        o->cap = cap;
    }
    memcpy(o->data + o->len, s, n + 1);
    o->len += n;
}

static void write_node(Out* o, const MarkupNode* node, int depth) {
    for (int i = 0; i < depth; i++) out_add(o, "  ");
    if (node->type == MARKUP_NODE_TEXT) {
        // Como en un .trama: '<' y '&' van como entidades para poder leerlo otra vez.
        char one[2] = { 0, 0 };
        for (const char* c = node->text; *c; c++) {
            if (*c == '<') out_add(o, "&lt;");
            else if (*c == '&') out_add(o, "&amp;");
            else { one[0] = *c; out_add(o, one); }
        }
        out_add(o, "\n");
        return;
    }
    out_add(o, "<");
    out_add(o, node->name);
    for (size_t i = 0; i < node->attribute_count; i++) {
        out_add(o, " ");
        out_add(o, node->attributes[i].name);
        // Las funciones del script se muestran como {función}.
        out_add(o, node->attributes[i].value[0] == TK_HANDLER_MARK ? "={funcion}" : "=\"");
        if (node->attributes[i].value[0] != TK_HANDLER_MARK) {
            out_add(o, node->attributes[i].value);
            out_add(o, "\"");
        }
    }
    if (!node->children) {
        out_add(o, "/>\n");
        return;
    }
    out_add(o, ">\n");
    for (const MarkupNode* child = node->children; child; child = child->next) write_node(o, child, depth + 1);
    for (int i = 0; i < depth; i++) out_add(o, "  ");
    out_add(o, "</");
    out_add(o, node->name);
    out_add(o, ">\n");
}

char* tk_document_markup(const TkDocument* document) {
    Out o = { 0 };
    out_add(&o, "");
    if (document && document->page.document.root) write_node(&o, document->page.document.root, 0);
    return o.data;
}
