#include "tk_values.h"

#include "VMInstruction.h"
#include "actions.h"
#include "tk_node.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct TkText {
    char* name;
    char* text;
};

void tk_values_init(TkValues* values, struct VM* vm) {
    *values = (TkValues){ .vm = vm };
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
    KValue value = vm_global_get(values->vm, name);
    if (kv_is_null(value)) return NULL;
    char text[TRAMA_CONTEXT_VALUE_LENGTH];
    if (!tk_value_text(value, text, sizeof text)) {
        snprintf(text, sizeof text, "[%s]", dc_kind_name(value));
    }
    struct TkText* entry = find_text(values, name);
    if (!entry) return NULL;
    if (!entry->text || strcmp(entry->text, text) != 0) {
        retire(values, entry->text);
        entry->text = strdup(text);
    }
    return entry->text;
}

static bool values_set(void* self, const char* name, const char* text, char* error, size_t error_size) {
    TkValues* values = self;
    KValue current = vm_global_get(values->vm, name);
    if (!vm_global_has(values->vm, name)) {
        snprintf(error, error_size, "variable not declared in bind: '%s'", name);
        return false;
    }
    // Si la variable era un número y el texto también lo es, sigue siendo número.
    KValue value;
    char* end = NULL;
    double number = strtod(text, &end);
    if (kv_is_number(current) && text[0] && end && *end == '\0') {
        value = (number == (double)(int64_t)number) ? kv_int((int64_t)number) : kv_double(number);
    } else {
        value = dc_string_new(text);
    }
    vm_global_set(values->vm, name, value);
    dc_release(value);
    return true;
}

TramaValueStore tk_values_store(TkValues* values) {
    return (TramaValueStore){ .self = values, .get = values_get, .set = values_set };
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
