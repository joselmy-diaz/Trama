// Pruebas de la interfaz sin ventana, con el documento escrito en la misma prueba:
// cada letra mide 10 px y cada línea 20.
#ifndef TRAMA_TEST_UI_CASE_H
#define TRAMA_TEST_UI_CASE_H

#include "page.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static TramaPage page;
static TramaEventState events;
static char error[512];
static unsigned window_width = 800, window_height = 600;
static float wheel;

static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)config;
    (void)data;
    return (Clay_Dimensions){ 10.0f * (float)text.length, 20.0f };
}

static Clay_RenderCommandArray frame(void) {
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_update_scroll_containers(false, (Clay_Vector2){ 0, wheel }, 1.0f / 60.0f);
    wheel = 0.0f;
    trama_ui_begin_frame(window_width, window_height);
    if (!trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    events = (TramaEventState){ .mouse_position = events.mouse_position };
    return commands;
}

static bool load(const char *document) {
    char path[] = "/tmp/trama-case-XXXXXX";
    int file = mkstemp(path);
    assert(file >= 0);
    assert(write(file, document, strlen(document)) == (ssize_t)strlen(document));
    close(file);
    bool ok = trama_page_load(&page, path, error, sizeof error);
    unlink(path);
    return ok;
}

static void open_case(const char *document) {
    if (!load(document)) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    assert(trama_ui_initialize(window_width, window_height, measure, NULL));
    events = (TramaEventState){ 0 };
    frame();
    frame();
}

static void close_case(void) {
    trama_ui_destroy();
    trama_page_destroy(&page);
}

static Clay_ElementId id_of(const char *id) {
    return Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(id), .chars = id });
}

static __attribute__((unused)) Clay_BoundingBox box(const char *id) {
    Clay_ElementData data = Clay_GetElementData(id_of(id));
    if (!data.found) fprintf(stderr, "no element %s\n", id);
    assert(data.found);
    return data.boundingBox;
}

// Todas las diferencias, no solo la primera.
static int failures;
static __attribute__((unused)) void same(const char *what, float got, float wanted) {
    if (fabsf(got - wanted) < 0.6f) return;
    fprintf(stderr, "%s: %g, expected %g\n", what, got, wanted);
    failures++;
}

#endif
