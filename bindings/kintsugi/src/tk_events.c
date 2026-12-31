#include "tk_error.h"
#include "tk_events.h"

#include "kintsugi_sdk.h"
#include "animation.h"
#include "input_type.h"
#include "tk_document.h"
#include "ui.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tk_events_init(TkEvents* events, struct VM* vm) {
    *events = (TkEvents){ .vm = vm };
}

static void keep_task(TkEvents* events, VmTask* task) {
    if (!task) return;
    if (events->ntasks == events->tasks_cap) {
        size_t cap = events->tasks_cap ? events->tasks_cap * 2 : 8;
        VmTask** grown = realloc(events->tasks, cap * sizeof *grown);
        if (!grown) {
            TK_ERROR("trama: out of memory; an event handler that was waiting is dropped\n");
            vm_task_free(task);
            return;
        }
        events->tasks = grown;
        events->tasks_cap = cap;
    }
    events->tasks[events->ntasks++] = task;
}

void tk_events_resume(TkEvents* events) {
    // Uno que se vuelve a parar ocupa el sitio del que siguió. Aquí no
    // llegan tareas nuevas: los eventos se disparan durante el layout.
    size_t n = events->ntasks;
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        VmTask* task = events->tasks[i];
        if (!vm_task_ready(task)) {
            events->tasks[kept++] = task;
            continue;
        }
        VmTask* next = NULL;
        dc_release(vm_task_resume(events->vm, task, &next));
        if (next) events->tasks[kept++] = next;
    }
    events->ntasks = kept;
}

void tk_events_destroy(TkEvents* events) {
    for (size_t i = 0; i < events->ntasks; i++) vm_task_free(events->tasks[i]);
    free(events->tasks);
    events->tasks = NULL;
    events->ntasks = events->tasks_cap = 0;
}

void tk_events_set_document(TkEvents* events, const struct TkDocument* document) {
    events->document = document;
}

// Busca una función por nombre: globales del programa y luego root.
static KValue function_named(VM* vm, const char* name) {
    KValue fn = vm_global_get(vm, name);
    if (vm_is_callable(fn)) return fn;
    fn = kvm_root_get(vm, name);
    dc_release(fn);   // lo de root es inmortal: sigue valiendo, prestado
    return vm_is_callable(fn) ? fn : KV_NULL;
}

KValue tk_event_new(const char* name, const char* id) {
    KValue event = dc_tree_new();
    KValue text = dc_string_new(name);
    kfn_put(event, "event", text);
    if (id && *id) {
        text = dc_string_new(id);
        kfn_put(event, "id", text);
    }
    return event;
}

bool tk_events_fire(TkEvents* events, const MarkupNode* node, const char* event_name, const char* handler,
                    KValue event, char* error, size_t error_size) {
    KValue fn = tk_document_handler(events->document, handler);
    if (kv_is_null(fn)) fn = function_named(events->vm, handler);
    // onClick="replay id": la acción de los .trama, también en la vista de un
    // script (una página de trama.load).
    if (kv_is_null(fn) && strncmp(handler, "replay ", 7) == 0) {
        const char* id = handler + 7;
        while (*id == ' ') id++;
        char clean[MARKUP_MAX_VALUE_LENGTH];
        size_t n = strcspn(id, " ;");
        if (n && n < sizeof clean) {
            memcpy(clean, id, n);
            clean[n] = '\0';
            trama_animation_replay(clean);
            return true;
        }
    }
    if (kv_is_null(fn)) {
        snprintf(error, error_size, "<%s> %s: there is no function called '%s'", node->name, event_name, handler);
        return false;
    }
    tk_events_call(events, fn, event);
    return true;
}

void tk_event_put_field(KValue event, const MarkupNode* node, const char* field) {
    TramaInputSpec spec = trama_input_spec(node);
    double number;
    KValue value;
    if (spec.type == TRAMA_INPUT_TYPE_CHECKBOX) {
        value = strcmp(field, "true") == 0 ? KV_TRUE : KV_FALSE;
    } else if (trama_input_is_numeric(spec.type) && trama_input_number(field, &number)) {
        value = number == floor(number) && fabs(number) < 1e15 ? kv_int((int64_t)number) : kv_double(number);
    } else {
        value = dc_string_new(field);
    }
    dc_dict_put(event, "value", value);
    dc_release(value);
    dc_dict_put(event, "valid", trama_input_valid(&spec, field) ? KV_TRUE : KV_FALSE);
}

static bool events_dispatch(void* self, const MarkupNode* node, const char* event_name,
                            const char* handler, char* error, size_t error_size) {
    KValue event = tk_event_new(event_name, markup_get_attribute(node, "id"));
    // Arrastrar y soltar: qué se lleva y dónde.
    TramaDragInfo drag;
    if (strncmp(event_name, "ondrag", 6) == 0 || strcmp(event_name, "ondrop") == 0) {
        if (trama_ui_drag_info(&drag)) {
            const char* texts[][2] = {
                { "data", drag.data }, { "source", drag.source }, { "type", drag.type }, { "target", drag.target },
            };
            for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
                KValue text = dc_string_new(texts[i][1]);
                kfn_put(event, texts[i][0], text);
            }
            dc_dict_put(event, "dropped", drag.dropped ? KV_TRUE : KV_FALSE);
            dc_dict_put(event, "x", kv_double(drag.x));
            dc_dict_put(event, "y", kv_double(drag.y));
        }
    }
    // <selection>: lo seleccionado (onselection), o lo que cambió.
    if (strcmp(event_name, "onselection") == 0) {
        KValue items = dc_array_new(0);
        size_t cursor = 0;
        const char* data;
        while (trama_ui_selected_next(&cursor, &data)) {
            KValue text = dc_string_new(data);
            dc_array_push(items, text);
            dc_release(text);
        }
        kfn_put(event, "items", items);
    } else if (strcmp(event_name, "onselect") == 0 || strcmp(event_name, "onunselect") == 0) {
        const char* data = markup_get_attribute(node, "select-data");
        if (!data || !*data) data = markup_get_attribute(node, "id");
        KValue text = dc_string_new(data ? data : "");
        kfn_put(event, "data", text);
    }
    // Teclas: cuál, lo escrito, los modificadores y si un campo tiene el foco
    // (para no mandar a otro sitio lo que se escribe en él).
    TramaKeyInfo key;
    if (strncmp(event_name, "onkey", 5) == 0 && trama_ui_key_info(&key)) {
        KValue text = dc_string_new(key.key);
        kfn_put(event, "key", text);
        text = dc_string_new(key.text);
        kfn_put(event, "text", text);
        dc_dict_put(event, "ctrl", key.ctrl ? KV_TRUE : KV_FALSE);
        dc_dict_put(event, "shift", key.shift ? KV_TRUE : KV_FALSE);
        dc_dict_put(event, "alt", key.alt ? KV_TRUE : KV_FALSE);
        dc_dict_put(event, "field", key.field ? KV_TRUE : KV_FALSE);
        if (key.paste) {
            text = dc_string_new(key.paste);
            kfn_put(event, "paste", text);
        }
    }
    float dx, dy;
    if (strcmp(event_name, "onwheel") == 0 && trama_ui_wheel_info(&dx, &dy)) {
        dc_dict_put(event, "dx", kv_double(dx));
        dc_dict_put(event, "dy", kv_double(dy));
    }
    // El ratón: dónde, con qué botón (la rueda no tiene) y los modificadores.
    TramaMouseInfo mouse;
    if (trama_ui_mouse_info(&mouse)) {
        kfn_put(event, "x", kv_num_value(mouse.x));
        kfn_put(event, "y", kv_num_value(mouse.y));
        if (strcmp(event_name, "onwheel") != 0) {
            KValue text = dc_string_new(mouse.button);
            kfn_put(event, "button", text);
        }
        dc_dict_put(event, "ctrl", mouse.ctrl ? KV_TRUE : KV_FALSE);
        dc_dict_put(event, "shift", mouse.shift ? KV_TRUE : KV_FALSE);
        dc_dict_put(event, "alt", mouse.alt ? KV_TRUE : KV_FALSE);
    }
    // onChange y onSubmit: lo que tiene el campo, con su tipo (un número en
    // number, integer y range; true o false en checkbox), y si vale.
    const char* field = trama_ui_field_value();
    if (field) {
        tk_event_put_field(event, node, field);
    }
    // resize: lo que mide al soltarlo.
    float width, height;
    if (strcmp(event_name, "onresize") == 0 && trama_ui_resize_info(&width, &height)) {
        dc_dict_put(event, "width", kv_double(width));
        dc_dict_put(event, "height", kv_double(height));
    }
    bool ok = tk_events_fire(self, node, event_name, handler, event, error, error_size);
    dc_release(event);
    return ok;
}

void tk_events_call(TkEvents* events, KValue fn, KValue event) {
    VmTask* task = NULL;
    dc_release(vm_call_task(events->vm, fn, &event, 1, &task));
    keep_task(events, task);
}

TramaEventSink tk_events_sink(TkEvents* events) {
    return (TramaEventSink){ .self = events, .dispatch = events_dispatch };
}
