#include "tk_node.h"

#include "VMInstruction.h"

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
    return dc_is_dict(node) ? dc_dict_get(node, "attrs") : KV_NULL;
}

KValue tk_node_children(KValue node) {
    return dc_is_dict(node) ? dc_dict_get(node, "children") : KV_NULL;
}

KValue tk_node_new(const char* tag, KValue attrs, KValue children) {
    KValue node = dc_tree_new();
    KValue name = dc_string_new(tag ? tag : "");
    dc_dict_put(node, "trama", name);
    dc_release(name);
    KValue own_attrs = dc_is_dict(attrs) ? (dc_retain(attrs), attrs) : dc_tree_new();
    KValue own_children = dc_is_array(children) ? (dc_retain(children), children) : dc_array_new(0);
    dc_dict_put(node, "attrs", own_attrs);
    dc_dict_put(node, "children", own_children);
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

static KValue copy_dict(KValue dict) {
    KValue copy = dc_tree_new();
    if (dc_is_dict(dict)) dc_dict_foreach(dict, copy_entry, &copy);
    return copy;
}

// Añade `value` a `out` aplanando arrays y quitando null.
static bool push_child(KValue out, KValue value, char* error, size_t error_size, int depth) {
    if (kv_is_null(value)) return true;
    if (dc_is_array(value)) {
        if (depth > 32) {
            snprintf(error, error_size, "hijos anidados demasiado profundos");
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
    snprintf(error, error_size, "un hijo de un elemento no puede ser de tipo %s", dc_kind_name(value));
    return false;
}

KValue tk_element(struct VM* vm, KValue tag, KValue attrs, KValue children,
                  char* error, size_t error_size) {
    if (!kv_is_null(attrs) && !dc_is_dict(attrs)) {
        snprintf(error, error_size, "los atributos deben ser un objeto");
        return KV_NULL;
    }
    KValue flat = dc_array_new(dc_is_array(children) ? dc_array_len(children) : 0);
    if (!push_child(flat, children, error, error_size, 0)) {
        dc_release(flat);
        return KV_NULL;
    }

    KValue result = KV_NULL;
    uint8_t type = kv_type(tag);
    if (dc_is_string(tag)) {
        result = tk_node_new(dc_string_chars(tag), attrs, flat);
    } else if (type == TYPE_USER_FUNCTION || type == TYPE_FUNCTION) {
        // Componente, como en React: el primer argumento es props, un objeto
        // con los atributos y `children` (siempre un arreglo, vacío si no hay
        // hijos). Se copia para no tocar el objeto de quien llama.
        KValue props = copy_dict(attrs);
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
            KValue merged = copy_dict(tk_node_attrs(tag));
            if (dc_is_dict(attrs)) dc_dict_foreach(attrs, copy_entry, &merged);
            KValue all = dc_array_new(0);
            push_child(all, tk_node_children(tag), error, error_size, 0);
            push_child(all, flat, error, error_size, 0);
            result = tk_node_new(tk_node_tag(tag), merged, all);
            dc_release(merged);
            dc_release(all);
        }
    } else {
        snprintf(error, error_size, "una etiqueta debe ser un nombre, una función componente "
                 "o un objeto de Trama (recibido: %s)", dc_kind_name(tag));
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
