#include "tk_values.h"

#include "kintsugi_sdk.h"
#include "actions.h"
#include "tk_node.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct TkText {
    char* name;
    char* text;
};

static void retire(TkValues* values, char* text);

void tk_values_init(TkValues* values, struct VM* vm) {
    *values = (TkValues){ .vm = vm, .binds = KV_NULL };
}

void tk_values_bind_name(KValue object, const char* field, char* out, size_t size) {
    unsigned char raw[sizeof object];
    memcpy(raw, &object, sizeof object);
    size_t at = 0;
    out[at++] = TK_BIND_MARK;
    for (size_t i = 0; i < sizeof raw; i++) at += (size_t)snprintf(out + at, size - at, "%02x", raw[i]);
    snprintf(out + at, size - at, ".%s", field);
}

// Los objetos del documento de antes ya no se muestran: sus textos se sueltan
// (si no, una lista que cambia los iría acumulando).
void tk_values_set_binds(TkValues* values, KValue binds) {
    values->binds = binds;
    size_t kept = 0;
    for (size_t i = 0; i < values->count; i++) {
        struct TkText text = values->texts[i];
        if (text.name[0] == TK_BIND_MARK) {
            retire(values, text.text);
            free(text.name);
        } else {
            values->texts[kept++] = text;
        }
    }
    values->count = kept;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// El objeto de un nombre de tk_values_bind_name, tal como se escribió: solo
// para compararlo con los del documento, no tiene referencia. false si al
// nombre le falta algún dígito o el punto del final.
static bool read_bind_object(const char* name, KValue* object) {
    unsigned char raw[sizeof *object];
    const char* at = name + 1;   // detrás de TK_BIND_MARK
    for (size_t i = 0; i < sizeof raw; i++, at += 2) {
        int high = hex_digit(at[0]);
        int low = high < 0 ? -1 : hex_digit(at[1]);
        if (low < 0) return false;
        raw[i] = (unsigned char)(high << 4 | low);
    }
    if (*at != '.') return false;
    memcpy(object, raw, sizeof raw);
    return true;
}

// Dónde está lo que nombra `name`: el objeto y el campo (el último trozo de la
// ruta). false si es una variable suelta, sin puntos; *owner null si no está.
static bool find_owner(TkValues* values, const char* name, KValue* owner, const char** field) {
    const char* dot = strchr(name, '.');
    if (!dot) return false;
    *owner = KV_NULL;
    *field = dot + 1;
    if (name[0] == TK_BIND_MARK) {
        uint32_t n = dc_is_array(values->binds) ? dc_array_len(values->binds) : 0;
        KValue wanted;
        if (!read_bind_object(name, &wanted)) return true;
        for (uint32_t i = 0; i < n; i++) {
            KValue object = dc_array_get(values->binds, i);
            if (memcmp(&object, &wanted, sizeof object) == 0) {
                *owner = object;
                break;
            }
        }
        return true;
    }
    char part[256];
    size_t length = (size_t)(dot - name);
    if (length >= sizeof part) return true;
    memcpy(part, name, length);
    part[length] = '\0';
    KValue at = vm_global_get(values->vm, part);
    while (dc_is_dict(at) && (dot = strchr(*field, '.'))) {
        length = (size_t)(dot - *field);
        if (length >= sizeof part) return true;
        memcpy(part, *field, length);
        part[length] = '\0';
        at = vm_field_get(at, part);
        *field = dot + 1;
    }
    if (dc_is_dict(at)) *owner = at;
    return true;
}

static void retire(TkValues* values, char* text) {
    if (!text) return;
    if (values->retired_count == values->retired_capacity) {
        size_t cap = values->retired_capacity ? values->retired_capacity * 2 : 16;
        char** grown = realloc(values->retired, cap * sizeof *grown);
        if (!grown) { free(text); return; }   // sin memoria: se pierde el dibujo, no la memoria
        values->retired = grown;
        values->retired_capacity = cap;
    }
    values->retired[values->retired_count++] = text;
}

static struct TkText* find_text(TkValues* values, const char* name) {
    for (size_t i = 0; i < values->count; i++) {
        if (strcmp(values->texts[i].name, name) == 0) return &values->texts[i];
    }
    if (values->count == values->capacity) {
        size_t cap = values->capacity ? values->capacity * 2 : 8;
        struct TkText* grown = realloc(values->texts, cap * sizeof *grown);
        if (!grown) return NULL;
        values->texts = grown;
        values->capacity = cap;
    }
    struct TkText* entry = &values->texts[values->count];
    entry->name = strdup(name);
    entry->text = NULL;
    if (!entry->name) return NULL;
    values->count++;
    return entry;
}

// El puntero devuelto se mantiene mientras el texto no cambie; si cambia, el
// viejo se retira hasta el frame siguiente (Clay lo dibuja después de construir).
static const char* values_get(void* self, const char* name) {
    TkValues* values = self;
    KValue owner;
    const char* field;
    bool in_object = find_owner(values, name, &owner, &field);
    if (in_object && kv_is_null(owner)) return NULL;
    KValue value = in_object ? vm_field_get(owner, field) : vm_global_get(values->vm, name);
    if (kv_is_null(value) && !in_object) return NULL;
    // Un texto se usa entero (sin límite: un <textarea> con un programa);
    // los demás valores se escriben en un búfer.
    char buffer[64];
    const char* text = buffer;
    if (kv_is_null(value)) {
        text = "";   // un campo que el objeto aún no tiene
    } else if (dc_is_string(value)) {
        text = dc_string_chars(value);
    } else if (!tk_value_text(value, buffer, sizeof buffer)) {
        snprintf(buffer, sizeof buffer, "[%s]", dc_kind_name(value));
    }
    struct TkText* entry = find_text(values, name);
    if (!entry) return NULL;
    if (!entry->text || strcmp(entry->text, text) != 0) {
        retire(values, entry->text);
        entry->text = strdup(text);
    }
    return entry->text;
}

static bool values_set_as(void* self, const char* name, const char* text, TramaValueKind kind,
                          char* error, size_t error_size) {
    TkValues* values = self;
    KValue owner;
    const char* field;
    bool in_object = find_owner(values, name, &owner, &field);
    KValue current = !in_object ? vm_global_get(values->vm, name)
                                : vm_field_get(owner, field);
    if (in_object ? kv_is_null(owner) : !vm_global_has(values->vm, name)) {
        snprintf(error, error_size, "variable not declared in bind: '%s'", name);
        return false;
    }
    if (in_object && vm_hidden_field(owner, field)) {
        snprintf(error, error_size, "cannot change '%s' of a function", field);
        return false;
    }
    // Si la variable era un número y el texto también lo es, sigue siendo número.
    // Un campo numérico lo escribe también donde no había nada (null), y vacío
    // no quita el que hay; en una variable de texto escribe texto.
    if (kind == TRAMA_VALUE_NUMBER && !text[0] && !dc_is_string(current)) return true;
    KValue value;
    char* end = NULL;
    double number = strtod(text, &end);
    if (kind == TRAMA_VALUE_BOOL) {
        value = strcmp(text, "true") == 0 ? KV_TRUE : KV_FALSE;
    } else if ((kv_is_number(current) || (kind == TRAMA_VALUE_NUMBER && kv_is_null(current))) &&
               text[0] && end && *end == '\0') {
        value = (number == (double)(int64_t)number) ? kv_int((int64_t)number) : kv_double(number);
    } else {
        value = dc_string_new(text);
    }
    if (in_object) {
        dc_dict_put(owner, field, value);
        vm_state_changed(values->vm);
    } else {
        vm_global_set(values->vm, name, value);
    }
    dc_release(value);
    return true;
}

static bool values_set(void* self, const char* name, const char* text, char* error, size_t error_size) {
    return values_set_as(self, name, text, TRAMA_VALUE_TEXT, error, error_size);
}

TramaValueStore tk_values_store(TkValues* values) {
    return (TramaValueStore){ .self = values, .get = values_get, .set = values_set, .set_as = values_set_as };
}

void tk_values_frame_start(TkValues* values) {
    for (size_t i = 0; i < values->retired_count; i++) free(values->retired[i]);
    values->retired_count = 0;
}

void tk_values_destroy(TkValues* values) {
    tk_values_frame_start(values);
    free(values->retired);
    for (size_t i = 0; i < values->count; i++) {
        free(values->texts[i].name);
        free(values->texts[i].text);
    }
    free(values->texts);
    *values = (TkValues){ 0 };
}
