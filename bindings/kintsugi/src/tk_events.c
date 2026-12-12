#include "tk_events.h"

#include "VMInstruction.h"
#include "tk_document.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

void tk_events_init(TkEvents* events, struct VM* vm) {
    *events = (TkEvents){ .vm = vm };
}

void tk_events_set_document(TkEvents* events, const struct TkDocument* document) {
    events->document = document;
}

static bool is_function(KValue value) {
    return kv_type(value) == TYPE_USER_FUNCTION || kv_type(value) == TYPE_FUNCTION;
}

// Busca una función por nombre: globales del programa y luego root.
static KValue function_named(VM* vm, const char* name) {
    KValue fn = vm_global_get(vm, name);
    if (is_function(fn)) return fn;
    pthread_rwlock_rdlock(&root_lock);
    fn = dc_is_dict(root) ? dc_dict_get(root, name) : KV_NULL;
    pthread_rwlock_unlock(&root_lock);
    return is_function(fn) ? fn : KV_NULL;
}

static bool events_dispatch(void* self, const MarkupNode* node, const char* event_name,
                            const char* handler, char* error, size_t error_size) {
    TkEvents* events = self;
    KValue fn = tk_document_handler(events->document, handler);
    if (kv_is_null(fn)) fn = function_named(events->vm, handler);
    if (kv_is_null(fn)) {
        snprintf(error, error_size, "<%s> %s: there is no function called '%s'", node->name, event_name, handler);
        return false;
    }
    KValue event = dc_tree_new();
    KValue name = dc_string_new(event_name);
    dc_dict_put(event, "evento", name);
    dc_release(name);
    const char* id = markup_get_attribute(node, "id");
    if (id) {
        KValue id_value = dc_string_new(id);
        dc_dict_put(event, "id", id_value);
        dc_release(id_value);
    }
    dc_release(vm_call(events->vm, fn, &event, 1));
    dc_release(event);
    return true;
}

TramaEventSink tk_events_sink(TkEvents* events) {
    return (TramaEventSink){ .self = events, .dispatch = events_dispatch };
}
