#include "tk_view.h"

#include "VMInstruction.h"
#include "tk_document.h"
#include "tk_events.h"
#include "tk_node.h"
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
};

static bool is_function(KValue value) {
    return kv_type(value) == TYPE_USER_FUNCTION || kv_type(value) == TYPE_FUNCTION;
}

// Ejecuta la vista y construye su documento.
static TkDocument* render(TkView* view, char* error, size_t error_size) {
    KValue node;
    if (is_function(view->view)) {
        KValue props = tk_props_empty();
        node = vm_call(view->vm, view->view, &props, 1);
        dc_release(props);
    } else {
        node = view->view;
        dc_retain(node);
    }
    TkDocument* document = tk_document_build(node, view->base_path, error, error_size);
    dc_release(node);
    view->rendered_version = vm_state_version(view->vm);
    return document;
}

TkView* tk_view_new(struct VM* vm, KValue view_value, const char* base_path, char* error, size_t error_size) {
    TkView* view = calloc(1, sizeof *view);
    if (!view) {
        snprintf(error, error_size, "sin memoria para la vista");
        return NULL;
    }
    view->vm = vm;
    view->view = view_value;
    dc_retain(view_value);
    snprintf(view->base_path, sizeof view->base_path, "%s", base_path ? base_path : "");
    tk_values_init(&view->values, vm);
    tk_events_init(&view->events, vm);
    view->scope.values = tk_values_store(&view->values);
    view->scope.events = tk_events_sink(&view->events);

    view->current = render(view, error, error_size);
    if (!view->current) {
        tk_view_destroy(view);
        return NULL;
    }
    tk_events_set_document(&view->events, view->current);
    return view;
}

void tk_view_destroy(TkView* view) {
    if (!view) return;
    tk_document_destroy(view->previous);
    tk_document_destroy(view->current);
    tk_values_destroy(&view->values);
    dc_release(view->view);
    free(view);
}

const struct TkDocument* tk_view_document(const TkView* view) {
    return view ? view->current : NULL;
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

    tk_watch_check(view->vm);
    if (!is_function(view->view) || vm_state_version(view->vm) == view->rendered_version) return true;

    char detail[512] = { 0 };
    TkDocument* document = render(view, detail, sizeof detail);
    if (!document) {
        // No es fatal: se queda el documento anterior hasta el próximo cambio.
        fprintf(stderr, "❌ trama: no se pudo actualizar la vista: %s\n", detail);
        (void)error;
        (void)error_size;
        return true;
    }
    view->previous = view->current;
    view->current = document;
    tk_events_set_document(&view->events, document);
    *change = TRAMA_DOCUMENT_REBUILT;
    return true;
}

void tk_view_source(TkView* view, TramaDocumentSource* source) {
    *source = (TramaDocumentSource){
        .self = view,
        .program = view_program,
        .scope = view_scope,
        .update = view_update,
    };
}
