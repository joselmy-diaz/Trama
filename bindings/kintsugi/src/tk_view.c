#include "tk_error.h"
#include "tk_view.h"

#include "kintsugi_sdk.h"
#include "tk_document.h"
#include "tk_events.h"
#include "tk_node.h"
#include "tk_route.h"
#include "tk_values.h"
#include "tk_watch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct TkView {
    struct VM*  vm;
    KValue      view;          // función componente u objeto de Trama (retenido)
    char        base_path[TRAMA_PAGE_PATH_LENGTH];
    TkDocument* current;
    TkDocument* previous;      // su frame todavía se dibuja: se libera en el siguiente update
    TkValues    values;
    TkEvents    events;
    TramaScope  scope;         // dirección estable: ui.c la usa para el foco
    uint64_t    rendered_version;
    KValue      onroute;       // onroute de trama.window (retenido) o null
    uint64_t    seen_route;    // la última ruta que se le dio a onroute
    bool        route_seen;    // ya se le dio la primera
    uint64_t    rendered_route;
    KValue      window_menu;   // menu de trama.window: lista o función (retenido) o null
    KValue      open_menu;     // opciones del menú abierto (lista, retenida) o null
    char        open_menu_id[MARKUP_MAX_VALUE_LENGTH];
};

// Ejecuta la vista y construye su documento.
static TkDocument* render(TkView* view, char* error, size_t error_size) {
    KValue node;
    if (vm_is_callable(view->view)) {
        KValue props = tk_props_empty();
        node = vm_call(view->vm, view->view, &props, 1);
        dc_release(props);
    } else {
        node = view->view;
        dc_retain(node);
    }
    TkDocument* document = tk_document_build(view->vm, node, view->base_path, error, error_size);
    dc_release(node);
    view->rendered_version = kvm_state_version(view->vm);
    view->rendered_route = tk_route_version(view->vm);
    return document;
}

static const TramaPoint* view_points(void* self, const char* value, size_t* count) {
    return tk_document_points(((TkView*)self)->current, value, count);
}

// ---------------------------------------------------------------- menú

// Una opción: "-" (o {separator: true}) es una línea; si no, {label,
// onselect, enabled}. false (con el motivo) si no vale.
static bool menu_item(KValue entry, TramaMenuItem* item, const char** problem) {
    *item = (TramaMenuItem){ 0 };
    if (dc_is_string(entry) && strcmp(dc_string_chars(entry), "-") == 0) {
        item->separator = true;
        return true;
    }
    if (!dc_is_dict(entry)) {
        *problem = "use {label, onselect} or \"-\" for a line";
        return false;
    }
    if (kv_is_true(dc_dict_get(entry, "separator"))) {
        item->separator = true;
        return true;
    }
    KValue label = dc_dict_get(entry, "label");
    if (!dc_is_string(label)) {
        *problem = "label must be text";
        return false;
    }
    KValue onselect = dc_dict_get(entry, "onselect");
    if (!kv_is_null(onselect) && !vm_is_callable(onselect)) {
        *problem = "onselect must be a function";
        return false;
    }
    snprintf(item->label, sizeof item->label, "%s", dc_string_chars(label));
    KValue enabled = dc_dict_get(entry, "enabled");
    item->disabled = !kv_is_null(enabled) && !kv_is_true(enabled);
    return true;
}

static KValue menu_event(const char* name, const char* id, const char* label) {
    KValue event = tk_event_new(name, id);
    if (label) {
        KValue text = dc_string_new(label);
        dc_dict_put(event, "label", text);
        dc_release(text);
    }
    return event;
}

// La lista de `menu`: tal cual, o lo que devuelve la función (se llama al
// abrir, con {id}: así el menú depende del estado de ese momento).
static KValue menu_list(TkView* view, KValue menu, const char* element_id) {
    if (dc_is_array(menu)) {
        dc_retain(menu);
        return menu;
    }
    if (!vm_is_callable(menu)) return KV_NULL;
    KValue event = menu_event("menu", element_id, NULL);
    KValue list = vm_call(view->vm, menu, &event, 1);
    dc_release(event);
    if (dc_is_array(list) || kv_is_null(list)) return list;
    TK_ERROR("trama: menu: the function must return a list of options, not %s\n", dc_kind_name(list));
    dc_release(list);
    return KV_NULL;
}

size_t tk_view_open_menu(TkView* view, const TkDocument* document, const char* value, const char* element_id,
                         TramaMenuItem* items, size_t max) {
    dc_release(view->open_menu);
    view->open_menu = KV_NULL;
    KValue menu = value ? tk_document_menu(document, value) : view->window_menu;
    KValue list = menu_list(view, menu, element_id);
    if (kv_is_null(list)) return 0;
    uint32_t length = dc_array_len(list);
    size_t count = 0;
    for (uint32_t i = 0; i < length && count < max; i++) {
        const char* problem = NULL;
        if (!menu_item(dc_array_get(list, i), &items[count], &problem)) {
            // Una opción mal escrita no tumba la ventana: se avisa y se queda el menú sin ella.
            TK_ERROR("trama: menu: option %u: %s\n", i + 1, problem);
            dc_release(list);
            return 0;
        }
        count++;
    }
    if (length > max) TK_ERROR("trama: menu: only the first %zu options are shown\n", max);
    view->open_menu = list;
    snprintf(view->open_menu_id, sizeof view->open_menu_id, "%s", element_id ? element_id : "");
    return count;
}

static size_t view_menu_open(void* self, const char* value, const char* element_id, TramaMenuItem* items,
                             size_t max) {
    TkView* view = self;
    // La etiqueta se anotó al construir el frame que se dibujó: si después
    // el documento se rehízo, ese frame es el de `previous`.
    return tk_view_open_menu(view, view->previous ? view->previous : view->current, value, element_id, items, max);
}

static void view_menu_choose(void* self, size_t index) {
    TkView* view = self;
    KValue list = view->open_menu;
    view->open_menu = KV_NULL;
    if (!dc_is_array(list) || index >= dc_array_len(list)) {
        dc_release(list);
        return;
    }
    KValue entry = dc_array_get(list, (int64_t)index);
    KValue onselect = dc_is_dict(entry) ? dc_dict_get(entry, "onselect") : KV_NULL;
    if (vm_is_callable(onselect)) {
        KValue label = dc_dict_get(entry, "label");
        KValue event = menu_event("onselect", view->open_menu_id, dc_is_string(label) ? dc_string_chars(label) : NULL);
        tk_events_call(&view->events, onselect, event);
        dc_release(event);
    }
    dc_release(list);
}

// Da la ruta a onroute si es otra. Él puede llevar a otra (una redirección):
// se repite, con un límite para no colgar la ventana con un ciclo.
static void follow_route(TkView* view) {
    if (!vm_is_callable(view->onroute)) return;
    for (int round = 0; !view->route_seen || view->seen_route != tk_route_version(view->vm); round++) {
        view->seen_route = tk_route_version(view->vm);
        view->route_seen = true;
        if (round == 8) {
            TK_ERROR("trama: onroute changes the route every time it is called\n");
            return;
        }
        KValue route = tk_route_value(view->vm);
        tk_events_call(&view->events, view->onroute, route);
        dc_release(route);
    }
}

static bool view_navigate(void* self, int direction) { return tk_route_move(((TkView*)self)->vm, direction); }

void tk_view_set_menu(TkView* view, KValue menu) {
    dc_release(view->window_menu);
    view->window_menu = menu;
    dc_retain(menu);
}

bool tk_view_has_menu(const TkView* view) { return !kv_is_null(view->window_menu); }
TkDocument* tk_view_document(TkView* view) { return view->current; }
TkEvents* tk_view_events(TkView* view) { return &view->events; }
TkValues* tk_view_values(TkView* view) { return &view->values; }

TkDocument* tk_view_take_previous(TkView* view) {
    TkDocument* document = view->previous;
    view->previous = NULL;
    return document;
}

TkView* tk_view_new(struct VM* vm, KValue view_value, KValue onroute, const char* base_path, char* error, size_t error_size) {
    TkView* view = calloc(1, sizeof *view);
    if (!view) {
        snprintf(error, error_size, "out of memory for the view");
        return NULL;
    }
    view->vm = vm;
    view->view = view_value;
    dc_retain(view_value);
    view->onroute = onroute;
    dc_retain(onroute);
    snprintf(view->base_path, sizeof view->base_path, "%s", base_path ? base_path : "");
    tk_values_init(&view->values, vm);
    tk_events_init(&view->events, vm);
    view->scope.values = tk_values_store(&view->values);
    view->scope.events = tk_events_sink(&view->events);
    view->scope.canvas = (TramaCanvasSource){ .self = view, .points = view_points };
    view->scope.menu = (TramaMenuSource){ .self = view, .open = view_menu_open, .choose = view_menu_choose };

    follow_route(view);
    view->current = render(view, error, error_size);
    if (!view->current) {
        tk_view_destroy(view);
        return NULL;
    }
    tk_events_set_document(&view->events, view->current);
    tk_values_set_binds(&view->values, view->current->binds);
    return view;
}

void tk_view_destroy(TkView* view) {
    if (!view) return;
    tk_document_destroy(view->previous);
    tk_document_destroy(view->current);
    tk_events_destroy(&view->events);
    tk_values_destroy(&view->values);
    dc_release(view->window_menu);
    dc_release(view->open_menu);
    dc_release(view->onroute);
    dc_release(view->view);
    free(view);
}

static const TramaBytecode* view_program(void* self) {
    TkView* view = self;
    // Empieza un frame: el anterior ya se dibujó.
    tk_values_frame_start(&view->values);
    return &view->current->page.program;
}

static TramaScope* view_scope(void* self) {
    return &((TkView*)self)->scope;
}

static bool view_update(void* self, TramaDocumentChange* change, char* error, size_t error_size) {
    TkView* view = self;
    *change = TRAMA_DOCUMENT_UNCHANGED;
    tk_document_destroy(view->previous);
    view->previous = NULL;

    tk_events_resume(&view->events);   // manejadores que esperaban (await)
    follow_route(view);
    tk_watch_check(view->vm);
    // exit() en un evento, en onframe o en la vista: se cierra la ventana.
    if (kvm_exit_requested(view->vm, NULL)) {
        *change = TRAMA_DOCUMENT_CLOSE;
        return true;
    }
    if (!vm_is_callable(view->view) || (kvm_state_version(view->vm) == view->rendered_version &&
                                        tk_route_version(view->vm) == view->rendered_route)) return true;

    char detail[512] = { 0 };
    TkDocument* document = render(view, detail, sizeof detail);
    if (!document) {
        // No es fatal: se queda el documento anterior hasta el próximo cambio.
        TK_ERROR("trama: could not update the view: %s\n", detail);
        (void)error;
        (void)error_size;
        return true;
    }
    view->previous = view->current;
    view->current = document;
    tk_events_set_document(&view->events, document);
    tk_values_set_binds(&view->values, document->binds);
    *change = TRAMA_DOCUMENT_REBUILT;
    return true;
}

void tk_view_source(TkView* view, TramaDocumentSource* source) {
    *source = (TramaDocumentSource){
        .self = view,
        .program = view_program,
        .scope = view_scope,
        .update = view_update,
        .navigate = view_navigate,
    };
}
