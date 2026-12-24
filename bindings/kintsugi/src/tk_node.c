#include "tk_node.h"

#include "tk_order.h"
#include "kintsugi_sdk.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

bool tk_is_node(KValue value) {
    return dc_is_dict(value) && dc_is_string(dc_dict_get(value, "trama"));
}

const char* tk_node_tag(KValue node) {
    KValue tag = dc_is_dict(node) ? dc_dict_get(node, "trama") : KV_NULL;
    return dc_is_string(tag) ? dc_string_chars(tag) : "";
}

KValue tk_node_attrs(KValue node) {
    KValue attrs = dc_is_dict(node) ? dc_dict_get(node, "attrs") : KV_NULL;
    return vm_is_closure(attrs) ? KV_NULL : attrs;   // {trama: "row", attrs: f}
}

KValue tk_node_children(KValue node) {
    return dc_is_dict(node) ? dc_dict_get(node, "children") : KV_NULL;
}

KValue tk_node_order(KValue node) {
    return dc_is_dict(node) ? dc_dict_get(node, "order") : KV_NULL;
}

KValue tk_node_new(const char* tag, KValue attrs, KValue children, KValue order) {
    KValue node = dc_tree_new();
    KValue name = dc_string_new(tag ? tag : "");
    dc_dict_put(node, "trama", name);
    dc_release(name);
    KValue own_attrs = dc_is_dict(attrs) ? (dc_retain(attrs), attrs) : dc_tree_new();
    KValue own_children = dc_is_array(children) ? (dc_retain(children), children) : dc_array_new(0);
    dc_dict_put(node, "attrs", own_attrs);
    dc_dict_put(node, "children", own_children);
    if (dc_is_string(order)) dc_dict_put(node, "order", order);
    dc_release(own_attrs);
    dc_release(own_children);
    return node;
}

bool tk_value_text(KValue value, char* out, size_t size) {
    if (!out || size == 0) return false;
    if (dc_is_string(value)) {
        snprintf(out, size, "%s", dc_string_chars(value));
    } else if (kv_is_int(value)) {
        snprintf(out, size, "%" PRId64, kv_to_int64(value));
    } else if (kv_is_double(value)) {
        double d = kv_to_number(value);
        // 3.0 se escribe 3; los demás con hasta 10 cifras significativas.
        if (isfinite(d) && d == floor(d) && fabs(d) < 1e15) snprintf(out, size, "%.0f", d);
        else snprintf(out, size, "%.10g", d);
    } else if (kv_is_bool(value)) {
        snprintf(out, size, "%s", kv_is_true(value) ? "true" : "false");
    } else {
        out[0] = '\0';
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------

static bool copy_entry(const char* key, KValue value, void* ud) {
    dc_dict_put(*(KValue*)ud, key, value);
    return true;
}

static bool copy_attribute(const char* key, KValue value, void* ud) {
    if (strcmp(key, "children") != 0) dc_dict_put(*(KValue*)ud, key, value);
    return true;
}

static KValue copy_dict(KValue dict) {
    KValue copy = dc_tree_new();
    if (dc_is_dict(dict)) dc_dict_foreach(dict, copy_entry, &copy);
    return copy;
}

// Añade `value` a `out` aplanando arrays y quitando null y los booleanos,
// como en React: {lista.length > 0 && <Lista/>} no pinta nada si es false.
static bool push_child(KValue out, KValue value, char* error, size_t error_size, int depth) {
    if (kv_is_null(value) || kv_is_bool(value)) return true;
    if (dc_is_array(value)) {
        if (depth > 32) {
            snprintf(error, error_size, "children nested too deep (more than 32 arrays)");
            return false;
        }
        uint32_t n = dc_array_len(value);
        for (uint32_t i = 0; i < n; i++) {
            if (!push_child(out, dc_array_get(value, i), error, error_size, depth + 1)) return false;
        }
        return true;
    }
    char text[32];
    if (tk_is_node(value) || dc_is_string(value) || tk_value_text(value, text, sizeof text)) {
        dc_array_push(out, value);
        return true;
    }
    if (dc_is_dict(value)) {
        snprintf(error, error_size, "an object cannot be shown as a child: show one of its fields "
                 "({task.title}) or turn it into a tag ({tasks.map(t => <text>{t.title}</text>)})");
    } else if (vm_is_callable(value)) {
        snprintf(error, error_size, "a function cannot be shown as a child: call it ({f()}) "
                 "or use it as a tag (<F/>)");
    } else {
        snprintf(error, error_size, "a child of an element cannot be of type %s", dc_kind_name(value));
    }
    return false;
}

// Dónde se escribió el elemento (el pc de la llamada a trama.element), para
// que los errores del documento digan su línea: tk_document_where.
static void tk_node_mark(struct VM* vm, KValue node) {
    if (kvm_position(vm) > 0 && dc_is_dict(node)) dc_dict_put(node, "at", kv_int((int64_t)kvm_position(vm)));
}

size_t tk_node_at(KValue node) {
    KValue at = dc_is_dict(node) ? dc_dict_get(node, "at") : KV_NULL;
    return kv_is_int(at) && kv_to_int64(at) > 0 ? (size_t)kv_to_int64(at) : 0;
}

KValue tk_element(struct VM* vm, KValue tag, KValue attrs, KValue children, KValue order,
                  char* error, size_t error_size) {
    if (!kv_is_null(attrs) && (!dc_is_dict(attrs) || vm_is_closure(attrs))) {
        snprintf(error, error_size, "the attributes must be an object");
        return KV_NULL;
    }
    KValue flat = dc_array_new(dc_is_array(children) ? dc_array_len(children) : 0);
    if (!push_child(flat, children, error, error_size, 0)) {
        dc_release(flat);
        return KV_NULL;
    }

    KValue result = KV_NULL;
    if (dc_is_string(tag)) {
        // <row {...props}>: los hijos que vengan en el objeto no son un
        // atributo; se usan si la etiqueta no lleva otros.
        KValue own = attrs;
        KValue passed = dc_is_dict(attrs) ? dc_dict_get(attrs, "children") : KV_NULL;
        if (!kv_is_null(passed)) {
            if (dc_array_len(flat) == 0 && !push_child(flat, passed, error, error_size, 0)) {
                dc_release(flat);
                return KV_NULL;
            }
            own = dc_tree_new();
            dc_dict_foreach(attrs, copy_attribute, &own);
        }
        KValue resolved, names;
        tk_order_resolve(dc_string_chars(tag), KV_NULL, KV_NULL, own, order, &resolved, &names);
        result = tk_node_new(dc_string_chars(tag), resolved, flat, names);
        tk_node_mark(vm, result);
        dc_release(resolved);
        dc_release(names);
        if (!kv_is_null(passed)) dc_release(own);
    } else if (vm_is_callable(tag) && !tk_is_node(tag)) {
        // Componente, como en React: el primer argumento es props, un objeto
        // con los atributos y `children` (siempre un arreglo, vacío si no hay
        // hijos). Se copia para no tocar el objeto de quien llama.
        KValue resolved, names;
        tk_order_resolve(NULL, KV_NULL, KV_NULL, attrs, order, &resolved, &names);
        KValue props = copy_dict(resolved);
        dc_release(resolved);
        dc_release(names);
        dc_dict_put(props, "children", flat);
        result = vm ? vm_call(vm, tag, &props, 1) : KV_NULL;
        dc_release(props);
    } else if (tk_is_node(tag)) {
        bool extend = (dc_is_dict(attrs) && dc_dict_count(attrs) > 0) || dc_array_len(flat) > 0;
        if (!extend) {
            dc_retain(tag);
            result = tag;
        } else {
            // <MiNodo color="x">más</MiNodo>: copia con atributos e hijos extra.
            KValue merged, names;
            tk_order_resolve(tk_node_tag(tag), tk_node_attrs(tag), tk_node_order(tag), attrs, order, &merged, &names);
            KValue all = dc_array_new(0);
            push_child(all, tk_node_children(tag), error, error_size, 0);
            push_child(all, flat, error, error_size, 0);
            result = tk_node_new(tk_node_tag(tag), merged, all, names);
            tk_node_mark(vm, result);
            dc_release(merged);
            dc_release(names);
            dc_release(all);
        }
    } else {
        snprintf(error, error_size, "a tag must be a name, a component function "
                 "or a Trama object (got: %s)", dc_kind_name(tag));
    }
    dc_release(flat);
    return result;
}

KValue tk_props_empty(void) {
    KValue props = dc_tree_new();
    KValue children = dc_array_new(0);
    dc_dict_put(props, "children", children);
    dc_release(children);
    return props;
}
