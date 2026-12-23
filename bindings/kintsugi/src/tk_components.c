#include "tk_error.h"
#include "tk_components.h"

#include "kintsugi_plugin_api.h"
#include "VMInstruction.h"
#include "page.h"
#include "tk_node.h"
#include "tk_order.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TK_COMPONENT_NESTING 32

// ---------------------------------------------------------------------------
// Marcado -> objetos de Trama

// <Card> o <ui.Card>: un componente (del documento o del programa).
static bool is_component_tag(const char* tag) {
    return isupper((unsigned char)tag[0]) || strchr(tag, '.') != NULL;
}

// La función o el componente del programa para <Nombre> o <obj.Nombre>
// (una global, o un campo de una global: var ui = trama.components(...)).
static KValue program_component(struct VM* vm, const char* tag) {
    if (!vm) return KV_NULL;
    const char* dot = strchr(tag, '.');
    if (!dot) return vm_global_get(vm, tag);
    char base[64];
    size_t length = (size_t)(dot - tag);
    if (length == 0 || length >= sizeof base) return KV_NULL;
    memcpy(base, tag, length);
    base[length] = '\0';
    KValue object = vm_global_get(vm, base);
    return dc_is_dict(object) ? dc_dict_get(object, dot + 1) : KV_NULL;
}

// Los nombres de los atributos del nodo, en su orden (KV_NULL con menos de dos).
static KValue written_order(const MarkupNode* node) {
    if (node->attribute_count < 2) return KV_NULL;
    char names[MARKUP_MAX_NODE_ATTRIBUTES * (MARKUP_MAX_NAME_LENGTH + 1)];
    size_t used = 0;
    for (size_t i = 0; i < node->attribute_count; i++) {
        used += (size_t)snprintf(names + used, sizeof names - used, "%s%s", used ? " " : "", node->attributes[i].name);
    }
    return dc_string_new_len(names, used);
}

KValue tk_markup_value(struct VM* vm, const MarkupNode* node, char* error, size_t error_size) {
    if (node->type != MARKUP_NODE_ELEMENT) return dc_string_new(node->text);
    KValue attrs = dc_tree_new();
    for (size_t i = 0; i < node->attribute_count; i++) {
        KValue value = dc_string_new(node->attributes[i].value);
        dc_dict_put(attrs, node->attributes[i].name, value);
        dc_release(value);
    }
    KValue order = written_order(node);
    KValue children = dc_array_new(4);
    bool ok = true;
    for (const MarkupNode* child = node->children; child && ok; child = child->next) {
        KValue item = tk_markup_value(vm, child, error, error_size);
        ok = !kv_is_null(item);
        dc_array_push(children, item);
        dc_release(item);
    }
    KValue result = KV_NULL;
    if (!ok) {
        // el error ya está escrito
    } else if (vm && is_component_tag(node->name)) {
        // Una etiqueta propia que no es <component>: una función del programa.
        KValue fn = program_component(vm, node->name);
        if (vm_is_callable(fn)) {
            result = tk_element(vm, fn, attrs, children, order, error, error_size);
        } else {
            snprintf(error, error_size, "unknown component <%s> (line %u): define it with <component> "
                     "or in the program", node->name, node->line);
        }
    } else {
        result = tk_node_new(node->name, attrs, children, order);
    }
    dc_release(order);
    dc_release(attrs);
    dc_release(children);
    return result;
}

// ---------------------------------------------------------------------------
// Leer el documento (ruta o texto)

typedef struct {
    TramaPage* page;   // documento, fuente y ruta base (sin preparar)
} Source;

static bool open_source(KValue source, const char* script_path, Source* out,
                        char* error, size_t error_size) {
    if (!dc_is_string(source)) {
        snprintf(error, error_size, "expected the path of a .trama file or its markup");
        return false;
    }
    const char* text = dc_string_chars(source);
    const char* first = text;
    while (isspace((unsigned char)*first)) first++;
    TramaPage* page = calloc(1, sizeof *page);
    if (!page) {
        snprintf(error, error_size, "out of memory");
        return false;
    }
    const char* slash = script_path ? strrchr(script_path, '/') : NULL;
    if (*first == '<') {
        // El marcado mismo: sus <import> son relativos al script.
        snprintf(page->path, sizeof page->path, "%s", script_path ? script_path : "");
        page->source = strdup(text);
    } else {
        if (text[0] != '/' && slash) {
            snprintf(page->path, sizeof page->path, "%.*s/%s", (int)(slash - script_path), script_path, text);
        } else {
            snprintf(page->path, sizeof page->path, "%s", text);
        }
        FILE* file = fopen(page->path, "rb");
        if (file) {
            fseek(file, 0, SEEK_END);
            long size = ftell(file);
            fseek(file, 0, SEEK_SET);
            page->source = size >= 0 && size < (16L << 20) ? malloc((size_t)size + 1) : NULL;
            if (page->source) page->source[fread(page->source, 1, (size_t)size, file)] = '\0';
            fclose(file);
        }
        if (!page->source) {
            snprintf(error, error_size, "could not read the file: %s", text);
            free(page);
            return false;
        }
    }
    if (!page->source) {
        free(page);
        snprintf(error, error_size, "out of memory");
        return false;
    }
    out->page = page;
    return true;
}

static void close_source(Source* source) {
    trama_page_destroy(source->page);
    free(source->page);
}

static bool parse_source(Source* source, bool keep_unknown, char* error, size_t error_size, unsigned* line) {
    MarkupDocument* document = &source->page->document;
    bool ok = markup_parse(document, source->page->source, strlen(source->page->source));
    document->keep_unknown_components = keep_unknown;
    if (!ok) {
        snprintf(error, error_size, "%s", document->error);
        *line = document->error_line;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// trama.load

static KValue fill_values(struct VM* vm, KValue view, KValue values, char* error, size_t error_size);

static void rebase_sources(MarkupDocument* document, MarkupNode* node, const char* dir, size_t dir_length) {
    for (; node; node = node->next) {
        if (node->type != MARKUP_NODE_ELEMENT) continue;
        for (size_t i = 0; i < node->attribute_count; i++) {
            const char* value = node->attributes[i].value;
            if (strcmp(node->attributes[i].name, "src") != 0 || value[0] == '/' || !value[0]) continue;
            char joined[MARKUP_MAX_VALUE_LENGTH];
            if (dir_length + strlen(value) >= sizeof joined) continue;
            snprintf(joined, sizeof joined, "%.*s%s", (int)dir_length, dir, value);
            const char* copy = markup_strdup(document, joined, strlen(joined));
            if (copy) node->attributes[i].value = copy;
        }
        rebase_sources(document, node->children, dir, dir_length);
    }
}

KValue tk_load(struct VM* vm, KValue source, KValue values, const char* script_path,
               char* error, size_t error_size, unsigned* line) {
    *line = 0;
    Source src;
    if (!open_source(source, script_path, &src, error, error_size)) return KV_NULL;
    MarkupDocument* document = &src.page->document;
    KValue result = KV_NULL;
    if (parse_source(&src, true, error, error_size, line)) {
        if (!markup_expand_components(document)) {
            snprintf(error, error_size, "%s", document->error);
            *line = document->error_line;
        } else {
            // Las rutas src de una página leída de un archivo son relativas a
            // ella; en la vista del programa, a su script.
            const char* text = dc_string_chars(source);
            const char* cut = strrchr(text, '/');
            if (*text != '<' && *text != '/' && cut) rebase_sources(document, document->root, text, (size_t)(cut - text + 1));
            // <ui> -> <column> (para ir dentro de otra vista) y sin <context>.
            KValue list = dc_array_new(2);
            bool ok = true;
            for (MarkupNode* node = document->root; node && ok; node = node->next) {
                if (node->type == MARKUP_NODE_ELEMENT && strcmp(node->name, "ui") == 0) {
                    snprintf(node->name, sizeof node->name, "column");
                    // onresize es de la ventana: dentro de otra vista no vale.
                    for (size_t i = 0; i < node->attribute_count; i++) {
                        if (strcmp(node->attributes[i].name, "onresize") != 0) continue;
                        node->attributes[i] = node->attributes[--node->attribute_count];
                        break;
                    }
                    MarkupNode** link = &node->children;
                    while (*link) {
                        if ((*link)->type == MARKUP_NODE_ELEMENT && strcmp((*link)->name, "context") == 0) {
                            *link = (*link)->next;
                        } else {
                            link = &(*link)->next;
                        }
                    }
                }
                // Con valores, las etiquetas del programa se llaman al cambiarlos
                // (fill_values), para que reciban el valor y no "{nombre}".
                KValue item = tk_markup_value(dc_is_dict(values) ? NULL : vm, node, error, error_size);
                ok = !kv_is_null(item);
                dc_array_push(list, item);
                dc_release(item);
            }
            if (ok && dc_is_dict(values)) {
                KValue filled = fill_values(vm, list, values, error, error_size);
                ok = !kv_is_null(filled);
                dc_release(list);
                list = ok ? filled : dc_array_new(0);
            }
            if (ok && dc_array_len(list) == 1) {
                result = dc_array_get(list, 0);
                dc_retain(result);
            } else if (ok) {
                result = list;
                dc_retain(result);
            }
            dc_release(list);
        }
    }
    close_source(&src);
    return result;
}

// ---------------------------------------------------------------------------
// trama.components
//
// Cada componente es un objeto llamable:
//   {__call, name, defs}   defs = {Nombre: {props: {...}, body: nodo}, ...}
// (defs es de todos los del documento: un componente usa a los otros). Al
// llamarlo (<ui.Card title="x">...</ui.Card>) se copia su cuerpo con:
//   - "{prop}" como valor entero: el valor tal cual (una función, un número,
//     otro objeto de Trama); dentro de un texto, su texto;
//   - <slot/>: props.children;
//   - <Otro>: otro componente del documento, o una función del programa;
//   - las props que no declara: a la raíz (le ganan a las suyas).

typedef struct {
    KValue defs;
    struct VM* vm;
    char* error;
    size_t error_size;
} Collect;

static void collect_definition(void* data, const MarkupNode* definition) {
    Collect* c = data;
    KValue props = dc_tree_new();
    for (size_t i = 0; i < definition->attribute_count; i++) {
        if (strcmp(definition->attributes[i].name, "name") == 0) continue;
        KValue value = dc_string_new(definition->attributes[i].value);
        dc_dict_put(props, definition->attributes[i].name, value);
        dc_release(value);
    }
    // Sin vm: las etiquetas con mayúscula se quedan como nombres (se resuelven al llamar).
    KValue body = tk_markup_value(NULL, definition->children, c->error, c->error_size);
    KValue entry = dc_tree_new();
    dc_dict_put(entry, "props", props);
    dc_dict_put(entry, "body", body);
    dc_dict_put(c->defs, markup_get_attribute(definition, "name"), entry);
    dc_release(entry);
    dc_release(props);
    dc_release(body);
}

typedef struct {
    struct VM* vm;
    KValue defs;
    KValue declared;   // props de la definición, con su valor por defecto
    KValue props;      // las del uso (con children)
    unsigned depth;
    char error[256];
} Instance;

static KValue instantiate(struct VM* vm, KValue defs, const char* name, KValue props,
                          unsigned depth, char* error, size_t error_size);

// El valor de la prop `name` (del uso o el de por defecto); KV_NULL si no la declara.
static KValue prop_of(const Instance* in, const char* name, size_t length, bool* declared) {
    char key[64];
    *declared = false;
    if (length == 0 || length >= sizeof key) return KV_NULL;
    memcpy(key, name, length);
    key[length] = '\0';
    KValue fallback = dc_dict_get(in->declared, key);
    if (kv_is_null(fallback)) return KV_NULL;
    *declared = true;
    KValue given = dc_is_dict(in->props) ? dc_dict_get(in->props, key) : KV_NULL;
    return kv_is_null(given) ? fallback : given;
}

static bool text_of(KValue value, char* out, size_t size) {
    if (tk_value_text(value, out, size)) return true;
    out[0] = '\0';
    return kv_is_null(value);
}

// "{prop}" entero da el valor tal cual; si no, un texto con las props cambiadas.
static KValue substitute(const Instance* in, KValue value) {
    if (!dc_is_string(value)) {
        dc_retain(value);
        return value;
    }
    const char* text = dc_string_chars(value);
    size_t length = strlen(text);
    bool declared = false;
    if (length > 2 && text[0] == '{' && text[length - 1] == '}' && !memchr(text + 1, '{', length - 2)) {
        KValue whole = prop_of(in, text + 1, length - 2, &declared);
        if (declared) {
            dc_retain(whole);
            return whole;
        }
    }
    if (!strchr(text, '{')) {
        dc_retain(value);
        return value;
    }
    size_t capacity = length + 64, used = 0;
    char* out = malloc(capacity);
    if (!out) return KV_NULL;
    for (const char* at = text; *at;) {
        const char* close = *at == '{' ? strchr(at + 1, '}') : NULL;
        KValue prop = close ? prop_of(in, at + 1, (size_t)(close - at - 1), &declared) : KV_NULL;
        char piece[1024];
        size_t n = 1;
        if (close && declared) {
            if (dc_is_string(prop)) {
                snprintf(piece, sizeof piece, "%s", dc_string_chars(prop));
            } else {
                text_of(prop, piece, sizeof piece);
            }
            n = strlen(piece);
        } else {
            piece[0] = *at;
        }
        if (used + n + 1 > capacity) {
            capacity = (used + n + 1) * 2;
            char* grown = realloc(out, capacity);
            if (!grown) { free(out); return KV_NULL; }
            out = grown;
        }
        memcpy(out + used, piece, n);
        used += n;
        at = close && declared ? close + 1 : at + 1;
    }
    KValue result = dc_string_new_len(out, used);
    free(out);
    return result;
}

typedef struct {
    const Instance* in;
    KValue attrs;
} AttrCopy;

static bool copy_attr(const char* key, KValue value, void* data) {
    AttrCopy* c = data;
    KValue copy = substitute(c->in, value);
    dc_dict_put(c->attrs, key, copy);
    dc_release(copy);
    return true;
}

static bool copy_plain(const char* key, KValue value, void* data) {
    dc_dict_put(*(KValue*)data, key, value);
    return true;
}

static void push_flat(KValue list, KValue value) {
    if (dc_is_array(value)) {
        for (uint32_t i = 0; i < dc_array_len(value); i++) push_flat(list, dc_array_get(value, i));
    } else if (!kv_is_null(value)) {
        dc_array_push(list, value);
    }
}

// Copia un nodo del cuerpo (o un texto) para este uso. KV_NULL si falla (in->error).
static KValue copy_body(Instance* in, KValue node) {
    if (!tk_is_node(node)) return substitute(in, node);
    const char* tag = tk_node_tag(node);
    if (strcmp(tag, "slot") == 0) {
        KValue children = dc_is_dict(in->props) ? dc_dict_get(in->props, "children") : KV_NULL;
        KValue list = dc_array_new(4);
        push_flat(list, children);
        return list;
    }
    AttrCopy c = { .in = in, .attrs = dc_tree_new() };
    dc_dict_foreach(tk_node_attrs(node), copy_attr, &c);
    KValue children = dc_array_new(4);
    KValue source = tk_node_children(node);
    bool ok = true;
    for (uint32_t i = 0; ok && i < dc_array_len(source); i++) {
        KValue child = copy_body(in, dc_array_get(source, i));
        ok = !kv_is_null(child) || !in->error[0];
        push_flat(children, child);
        dc_release(child);
    }
    KValue result = KV_NULL;
    if (ok && is_component_tag(tag)) {
        if (dc_is_dict(in->defs) && !strchr(tag, '.') && dc_is_dict(dc_dict_get(in->defs, tag))) {
            KValue resolved, names;
            tk_order_resolve(NULL, KV_NULL, KV_NULL, c.attrs, tk_node_order(node), &resolved, &names);
            KValue props = dc_tree_new();
            dc_dict_foreach(resolved, copy_plain, &props);
            dc_release(resolved);
            dc_release(names);
            dc_dict_put(props, "children", children);
            result = instantiate(in->vm, in->defs, tag, props, in->depth + 1, in->error, sizeof in->error);
            dc_release(props);
        } else {
            KValue fn = program_component(in->vm, tag);
            if (vm_is_callable(fn)) {
                result = tk_element(in->vm, fn, c.attrs, children, tk_node_order(node),
                                    in->error, sizeof in->error);
            } else {
                snprintf(in->error, sizeof in->error, "unknown component <%s>: define it with <component> "
                         "or in the program", tag);
            }
        }
    } else if (ok) {
        result = tk_node_new(tag, c.attrs, children, tk_node_order(node));
    }
    dc_release(c.attrs);
    dc_release(children);
    return result;
}

typedef struct {
    KValue declared;
    KValue attrs;
    MarkupNode* utilities;   // las utilidades (p-8={true}), para convertirlas con la etiqueta de la raíz
    MarkupDocument* scratch; // donde se guardan sus valores
} FallThrough;

static bool fall_through(const char* key, KValue value, void* data) {
    FallThrough* f = data;
    if (strcmp(key, "children") == 0 || !kv_is_null(dc_dict_get(f->declared, key))) return true;
    bool flag = kv_is_bool(value) ||
        (dc_is_string(value) && (strcmp(dc_string_chars(value), "true") == 0 ||
                                 strcmp(dc_string_chars(value), "false") == 0));
    MarkupNode* u = f->utilities;
    if (flag && u && u->attribute_count < MARKUP_MAX_NODE_ATTRIBUTES && strlen(key) < MARKUP_MAX_NAME_LENGTH) {
        (void)markup_set_attribute(f->scratch, u, key,
                                   kv_is_bool(value) ? (kv_is_true(value) ? "true" : "false") : dc_string_chars(value));
    } else {
        dc_dict_put(f->attrs, key, value);
    }
    return true;
}

// Las utilidades que pasan a la raíz, ya convertidas, le ganan a sus atributos.
static bool apply_utilities(MarkupDocument* document, MarkupNode* utilities, KValue attrs,
                            char* error, size_t error_size) {
    if (utilities->attribute_count == 0) return true;
    if (document->failed || !markup_expand_utilities(document, utilities)) {
        snprintf(error, error_size, "%s", document->error);
        return false;
    }
    for (size_t i = 0; i < utilities->attribute_count; i++) {
        KValue value = dc_string_new(utilities->attributes[i].value);
        dc_dict_put(attrs, utilities->attributes[i].name, value);
        dc_release(value);
    }
    return true;
}

static KValue instantiate(struct VM* vm, KValue defs, const char* name, KValue props,
                          unsigned depth, char* error, size_t error_size) {
    KValue def = dc_dict_get(defs, name);
    if (!dc_is_dict(def)) {
        snprintf(error, error_size, "unknown component <%s>", name);
        return KV_NULL;
    }
    if (depth >= TK_COMPONENT_NESTING) {
        snprintf(error, error_size, "components nested too deep (does <%s> use itself?)", name);
        return KV_NULL;
    }
    Instance in = { .vm = vm, .defs = defs, .declared = dc_dict_get(def, "props"), .props = props, .depth = depth };
    KValue root = copy_body(&in, dc_dict_get(def, "body"));
    if (in.error[0]) {
        snprintf(error, error_size, "%s", in.error);
        dc_release(root);
        return KV_NULL;
    }
    if (tk_is_node(root) && dc_is_dict(props)) {
        // Las props que no declara van a la raíz (en una copia de sus atributos).
        KValue attrs = dc_tree_new();
        dc_dict_foreach(tk_node_attrs(root), copy_plain, &attrs);
        MarkupNode* utilities = calloc(1, sizeof *utilities);
        MarkupDocument scratch = { 0 };
        if (utilities) {
            utilities->type = MARKUP_NODE_ELEMENT;
            utilities->text = "";
            snprintf(utilities->name, sizeof utilities->name, "%s", tk_node_tag(root));
        }
        FallThrough f = { .declared = in.declared, .attrs = attrs, .utilities = utilities, .scratch = &scratch };
        tk_order_foreach(props, KV_NULL, fall_through, &f);
        bool ok = !utilities || apply_utilities(&scratch, utilities, attrs, error, error_size);
        markup_free(&scratch);
        free(utilities);
        KValue updated = ok ? tk_node_new(tk_node_tag(root), attrs, tk_node_children(root),
                                          tk_node_order(root)) : KV_NULL;
        dc_release(attrs);
        dc_release(root);
        root = updated;
    }
    return root;
}

// trama.load(fuente, valores): {nombre} de la página como las props de un componente.
static KValue fill_values(struct VM* vm, KValue view, KValue values, char* error, size_t error_size) {
    Instance in = { .vm = vm, .defs = KV_NULL, .declared = values, .props = values };
    KValue list = dc_array_new(dc_array_len(view));
    for (uint32_t i = 0; i < dc_array_len(view) && !in.error[0]; i++) {
        KValue item = copy_body(&in, dc_array_get(view, i));
        push_flat(list, item);
        dc_release(item);
    }
    if (in.error[0]) {
        snprintf(error, error_size, "%s", in.error);
        dc_release(list);
        return KV_NULL;
    }
    return list;
}

// __call de cada componente: self es {__call, name, defs}.
static KValue component_call(KContext* ctx, KValue args, KValue self) {
    KValue name = dc_dict_get(self, "name");
    KValue props = kfn_arg(args, 0);
    char error[256] = { 0 };
    KValue result = instantiate(kctx_vm(ctx), dc_dict_get(self, "defs"),
                                dc_is_string(name) ? dc_string_chars(name) : "", props, 0, error, sizeof error);
    if (error[0]) TK_ERROR("trama: <%s>: %s\n", dc_is_string(name) ? dc_string_chars(name) : "?", error);
    return result;
}

typedef struct {
    KValue defs;
    KValue result;
} Callables;

static bool make_callable(const char* key, KValue value, void* data) {
    (void)value;
    Callables* c = data;
    KValue object = dc_tree_new();
    KValue call = newFunction(component_call);
    KValue name = dc_string_new(key);
    dc_dict_put(object, "__call", call);
    dc_dict_put(object, "name", name);
    dc_dict_put(object, "defs", c->defs);
    dc_dict_put(c->result, key, object);
    dc_release(call);
    dc_release(name);
    dc_release(object);
    return true;
}

// ---------------------------------------------------------------------------
// trama.window("app.trama"): la página como vista. Es un objeto llamable que
// la carga en cada reconstrucción (cuando cambia una global), así que sus
// <Componentes/> del programa y sus valores van al día.

static KValue page_call(KContext* ctx, KValue args, KValue self) {
    (void)args;
    char error[512] = { 0 };
    unsigned line = 0;
    KValue path = dc_dict_get(self, "path");
    KValue result = tk_load(kctx_vm(ctx), path, dc_dict_get(self, "values"), NULL, error, sizeof error, &line);
    if (kv_is_null(result)) {
        TK_ERROR("trama: %s%s%u: %s\n", dc_is_string(path) ? dc_string_chars(path) : "?",
                line ? ":" : "", line, error);
    }
    return result;
}

KValue tk_page_view(KValue source, KValue values, const char* script_path, char* error, size_t error_size) {
    if (!dc_is_string(source)) {
        snprintf(error, error_size, "expected the path of a .trama file or its markup");
        return KV_NULL;
    }
    // La ruta se fija ahora (relativa al script); el marcado se guarda tal cual.
    const char* text = dc_string_chars(source);
    const char* first = text;
    while (isspace((unsigned char)*first)) first++;
    char path[TRAMA_PAGE_PATH_LENGTH] = "";
    const char* slash = script_path ? strrchr(script_path, '/') : NULL;
    if (*first != '<' && text[0] != '/' && slash) {
        snprintf(path, sizeof path, "%.*s/%s", (int)(slash - script_path), script_path, text);
    } else if (*first != '<') {
        snprintf(path, sizeof path, "%s", text);
    }
    if (*first != '<') {
        FILE* file = fopen(path, "rb");
        if (!file) {
            snprintf(error, error_size, "could not read the file: %s", text);
            return KV_NULL;
        }
        fclose(file);
    }
    KValue view = dc_tree_new();
    KValue call = newFunction(page_call);
    KValue stored = *first == '<' ? source : dc_string_new(path);
    if (*first == '<') dc_retain(stored);
    dc_dict_put(view, "__call", call);
    dc_dict_put(view, "path", stored);
    if (dc_is_dict(values)) dc_dict_put(view, "values", values);
    dc_release(call);
    dc_release(stored);
    return view;
}

KValue tk_components(struct VM* vm, KValue source, const char* script_path,
                     char* error, size_t error_size, unsigned* line) {
    *line = 0;
    Source src;
    if (!open_source(source, script_path, &src, error, error_size)) return KV_NULL;
    KValue result = KV_NULL;
    if (parse_source(&src, true, error, error_size, line)) {
        Collect c = { .defs = dc_tree_new(), .vm = vm, .error = error, .error_size = error_size };
        error[0] = '\0';
        if (!markup_component_definitions(&src.page->document, collect_definition, &c)) {
            snprintf(error, error_size, "%s", src.page->document.error);
            *line = src.page->document.error_line;
        } else if (!error[0]) {
            result = dc_tree_new();
            Callables callables = { .defs = c.defs, .result = result };
            dc_dict_foreach(c.defs, make_callable, &callables);
        }
        dc_release(c.defs);
    }
    close_source(&src);
    return result;
}
