#include "tk_document.h"

#include "markup_builder.h"
#include "tk_node.h"
#include "VMInstruction.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Marca de los atributos que guardan una referencia a `handlers`: no puede
// aparecer en un nombre de función escrito a mano.
#define TK_HANDLER_MARK '\x1f'

typedef struct {
    TkDocument* doc;
    unsigned    next_line;   // orden de los elementos: identifica <scroll> entre reconstrucciones
    char*       error;
    size_t      error_size;
} Builder;

typedef struct {
    char   names[MARKUP_MAX_ATTRIBUTES][MARKUP_MAX_NAME_LENGTH];
    char   values[MARKUP_MAX_ATTRIBUTES][MARKUP_MAX_VALUE_LENGTH];
    size_t count;
    bool   failed;
    Builder* builder;
} AttributeList;

static bool set_error(Builder* b, const char* message, const char* detail) {
    if (!b->error[0]) snprintf(b->error, b->error_size, "%s%s%s", message, detail ? ": " : "", detail ? detail : "");
    return false;
}

static bool is_event_attribute(const char* name) {
    return strncmp(name, "on", 2) == 0;
}

static bool collect_attribute(const char* key, KValue value, void* ud) {
    AttributeList* list = ud;
    Builder* b = list->builder;
    if (kv_is_null(value)) return true;   // atributo={null}: como si no estuviera
    if (list->count >= MARKUP_MAX_ATTRIBUTES) {
        list->failed = set_error(b, "too many attributes in an element", key);
        return false;
    }
    if (strlen(key) >= MARKUP_MAX_NAME_LENGTH) {
        list->failed = set_error(b, "attribute name too long", key);
        return false;
    }
    char* out = list->values[list->count];
    if (vm_is_callable(value)) {   // también closures: onclick={() => ...}
        if (!is_event_attribute(key)) {
            list->failed = set_error(b, "only events (on...) accept a function", key);
            return false;
        }
        uint32_t index = dc_array_len(b->doc->handlers);
        dc_array_push(b->doc->handlers, value);
        snprintf(out, MARKUP_MAX_VALUE_LENGTH, "%c%u", TK_HANDLER_MARK, index);
    } else if (!tk_value_text(value, out, MARKUP_MAX_VALUE_LENGTH)) {
        list->failed = set_error(b, "attribute value not supported (use text, number, bool or function)", key);
        return false;
    }
    snprintf(list->names[list->count], MARKUP_MAX_NAME_LENGTH, "%s", key);
    list->count++;
    return true;
}

static MarkupNode* build_children(Builder* b, KValue children, bool* ok);

static MarkupNode* build_element(Builder* b, KValue node, bool* ok) {
    unsigned line = ++b->next_line;
    AttributeList* attrs = calloc(1, sizeof *attrs);
    if (!attrs) { *ok = set_error(b, "out of memory", NULL); return NULL; }
    attrs->builder = b;
    KValue attr_dict = tk_node_attrs(node);
    if (dc_is_dict(attr_dict)) dc_dict_foreach(attr_dict, collect_attribute, attrs);
    if (attrs->failed) {
        free(attrs);
        *ok = false;
        return NULL;
    }
    MarkupNode* children = build_children(b, tk_node_children(node), ok);
    if (!*ok) { free(attrs); return NULL; }

    const char* names[MARKUP_MAX_ATTRIBUTES];
    const char* values[MARKUP_MAX_ATTRIBUTES];
    for (size_t i = 0; i < attrs->count; i++) {
        names[i] = attrs->names[i];
        values[i] = attrs->values[i];
    }
    MarkupNode* element = markup_build_element(&b->doc->page.document, tk_node_tag(node),
                                               names, values, attrs->count, children, line);
    free(attrs);
    if (!element) *ok = set_error(b, b->doc->page.document.error, tk_node_tag(node));
    return element;
}

static MarkupNode* build_child(Builder* b, KValue child, bool* ok) {
    if (tk_is_node(child)) return build_element(b, child, ok);
    char text[MARKUP_MAX_VALUE_LENGTH];
    if (!tk_value_text(child, text, sizeof text)) {
        *ok = set_error(b, "hijo no admitido", dc_kind_name(child));
        return NULL;
    }
    MarkupNode* node = markup_build_text(&b->doc->page.document, text, b->next_line);
    if (b->doc->page.document.failed) *ok = set_error(b, b->doc->page.document.error, NULL);
    return node;
}

static MarkupNode* build_children(Builder* b, KValue children, bool* ok) {
    MarkupNode* list = NULL;
    uint32_t n = dc_is_array(children) ? dc_array_len(children) : 0;
    for (uint32_t i = 0; i < n && *ok; i++) {
        KValue child = dc_array_get(children, i);
        if (dc_is_array(child)) {
            list = markup_build_append(list, build_children(b, child, ok));
        } else if (!kv_is_null(child)) {
            list = markup_build_append(list, build_child(b, child, ok));
        }
    }
    return list;
}

TkDocument* tk_document_build(KValue view, const char* base_path, char* error, size_t error_size) {
    if (!error || error_size == 0) return NULL;
    error[0] = '\0';
    TkDocument* doc = calloc(1, sizeof *doc);
    if (!doc) {
        snprintf(error, error_size, "out of memory for the document");
        return NULL;
    }
    doc->handlers = dc_array_new(4);
    doc->page.host_events = true;
    snprintf(doc->page.path, sizeof doc->page.path, "%s", base_path ? base_path : "");

    Builder b = { .doc = doc, .error = error, .error_size = error_size };
    bool ok = true;
    MarkupNode* root = NULL;
    if (tk_is_node(view) && strcmp(tk_node_tag(view), "ui") == 0) {
        root = build_element(&b, view, &ok);
    } else if (tk_is_node(view) || dc_is_array(view)) {
        // La ventana necesita una raíz <ui>: se envuelve lo que devolvió el script.
        KValue list = dc_is_array(view) ? (dc_retain(view), view) : dc_array_new(1);
        if (!dc_is_array(view)) dc_array_push(list, view);
        MarkupNode* children = build_children(&b, list, &ok);
        dc_release(list);
        if (ok) {
            root = markup_build_element(&doc->page.document, "ui", NULL, NULL, 0, children, 0);
            if (!root) ok = set_error(&b, doc->page.document.error, NULL);
        }
    } else {
        ok = set_error(&b, "the view must be a Trama object", dc_kind_name(view));
    }

    if (ok && !markup_build_finish(&doc->page.document, root)) {
        char detail[192];
        snprintf(detail, sizeof detail, "%s", doc->page.document.error);
        ok = set_error(&b, "invalid Trama document", detail);
    }
    if (ok && !trama_page_prepare(&doc->page, error, error_size)) ok = false;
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
    free(document);
}

KValue tk_document_handler(const TkDocument* document, const char* attribute_value) {
    if (!document || !attribute_value || attribute_value[0] != TK_HANDLER_MARK) return KV_NULL;
    char* end = NULL;
    unsigned long index = strtoul(attribute_value + 1, &end, 10);
    if (!end || *end != '\0' || index >= dc_array_len(document->handlers)) return KV_NULL;
    return dc_array_get(document->handlers, (int64_t)index);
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
