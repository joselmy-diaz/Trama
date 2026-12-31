// Seleccionar elementos (<selection>, con el botón derecho) y texto (<text
// selectable>: entre varios, por palabras y líneas, con Mayúsculas; y en un
// campo) sobre trama_ui_build, sin ventana y con un reloj propio.
#include "animation.h"
#include "page.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Cada letra, 10 px (é cuenta como una).
static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)config;
    (void)data;
    int letters = 0;
    for (int i = 0; i < text.length; i++) letters += ((unsigned char)text.chars[i] & 0xC0) != 0x80;
    return (Clay_Dimensions){ 10.0f * (float)letters, 20.0f };
}

static TramaPage page;
static TramaEventState events;
static char error[512];
static double clock_now = 1.0;
static double fake_clock(void) { return clock_now; }
static char dispatched[128];   // lo que dijo trama_ui_selected_next en el último onselection
static Clay_RenderCommandArray commands;

static bool note_event(void *self, const MarkupNode *node, const char *name, const char *action, char *message,
                       size_t size);

static void frame(void) {
    clock_now += 1.0 / 60.0;
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_update_scroll_containers(true, (Clay_Vector2){ 0, 0 }, 1.0f / 60.0f);
    trama_ui_begin_frame(640, 480);
    TramaScope *scope = trama_page_scope(&page);   // enlaza sus eventos cada vez: los de la prueba, después
    scope->events = (TramaEventSink){ .dispatch = note_event };
    if (!trama_ui_build(&page.program, &events, scope, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    commands = trama_ui_end_frame(trama_animation_frame_delta());
    events = (TramaEventState){ .mouse_position = events.mouse_position, .mouse_down = events.mouse_down,
                                .right_down = events.right_down, .mouse_shift = events.mouse_shift };
}

static int counter(const char *name) { return atoi(trama_scope_get(trama_page_scope(&page), name)); }

static Clay_BoundingBox box_of(const char *name) {
    Clay_ElementData data =
        Clay_GetElementData(Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(name), .chars = name }));
    assert(data.found);
    return data.boundingBox;
}

static void move_to(float x, float y) {
    events.mouse_position = (Clay_Vector2){ x, y };
    frame();
}

static void right_press(float x, float y) {
    events.right_pressed = events.right_down = true;
    move_to(x, y);
}

static void right_release(void) {
    events.right_down = false;
    frame();
}

static void press(float x, float y) {
    events.mouse_down = events.mouse_pressed = events.mouse_clicked = true;
    move_to(x, y);
}

static void release(void) {
    events.mouse_down = false;
    events.mouse_released = true;
    frame();
}

static void click(float x, float y) {
    press(x, y);
    release();
}

static void pause_clicks(void) { clock_now += 1.0; }

static void expect_copy(const char *wanted) {
    char copied[256] = "";
    bool ok = trama_ui_copy_selection(trama_page_scope(&page), copied, sizeof copied);
    if (ok != (wanted[0] != '\0') || strcmp(copied, wanted) != 0) {
        fprintf(stderr, "copied \"%s\", expected \"%s\"\n", copied, wanted);
        assert(false);
    }
}

static bool background_drawn(const char *name, float r, float g, float b) {
    Clay_BoundingBox box = box_of(name);
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_RECTANGLE || c->boundingBox.y != box.y ||
            c->boundingBox.x != box.x || c->boundingBox.width != box.width) continue;
        Clay_Color color = c->renderData.rectangle.backgroundColor;
        return color.r == r && color.g == g && color.b == b;
    }
    return false;
}

static void test_elements(void) {
    Clay_BoundingBox a = box_of("a"), b = box_of("b");
    Clay_Color danger;
    assert(trama_theme_resolve_color("danger", &danger));

    // Un clic derecho sin moverse no selecciona (abre el menú, app.c).
    right_press(150.0f, 10.0f);
    assert(trama_ui_selecting() == TRAMA_SELECTING_PENDING);
    right_release();
    assert(trama_ui_selecting() == TRAMA_SELECTING_NONE && counter("changes") == 0);

    // Desde el hueco de la derecha hasta tocar la primera: solo esa, en el acto.
    right_press(150.0f, 10.0f);
    move_to(a.x + a.width - 5.0f, 20.0f);
    assert(trama_ui_selecting() == TRAMA_SELECTING_DRAGGING);
    assert(counter("ins") == 1 && counter("outs") == 0 && counter("changes") == 0);
    assert(background_drawn("a", danger.r, danger.g, danger.b));
    // Más abajo, también la segunda; al volver, la suelta.
    move_to(50.0f, b.y + 10.0f);
    assert(counter("ins") == 2);
    move_to(50.0f, 20.0f);
    assert(counter("ins") == 2 && counter("outs") == 1);
    move_to(50.0f, b.y + 10.0f);
    // onselection, una vez y al soltar; lo que no lleva select-data no cuenta.
    dispatched[0] = '\0';
    right_release();
    assert(trama_ui_selecting() == TRAMA_SELECTING_DRAGGING && counter("changes") == 1);
    assert(strcmp(dispatched, "alpha,b,") == 0);
    frame();
    assert(trama_ui_selecting() == TRAMA_SELECTING_NONE && counter("changes") == 1);

    // Con Mayúsculas se añade; sin ella, empieza de nuevo.
    right_press(150.0f, 10.0f);
    move_to(90.0f, 20.0f);
    right_release();
    assert(strcmp(dispatched, "alpha,") == 0 && counter("changes") == 2);
    events.mouse_shift = true;
    right_press(150.0f, b.y + 5.0f);
    move_to(90.0f, b.y + 20.0f);
    right_release();
    events.mouse_shift = false;
    assert(strcmp(dispatched, "alpha,b,") == 0 && counter("changes") == 3);

    // Un botón de dentro no quita la selección; un clic en un hueco, sí.
    Clay_BoundingBox button = box_of("press");
    click(button.x + 5.0f, button.y + 5.0f);
    frame();
    assert(counter("clicks") == 1 && counter("changes") == 3);
    click(300.0f, 20.0f);
    frame();
    assert(counter("changes") == 4 && dispatched[0] == '\0');

    // Fuera de un <selection> no pasa nada.
    right_press(500.0f, 20.0f);
    assert(trama_ui_selecting() == TRAMA_SELECTING_NONE);
    right_release();
}

// Pegado al borde de abajo, el <scroll> baja y lo que se deja atrás sigue seleccionado.
static void test_scroll(void) {
    Clay_BoundingBox view = box_of("scroll");
    right_press(200.0f, view.y + 10.0f);
    move_to(50.0f, view.y + view.height + 60.0f);
    for (int i = 0; i < 90; i++) frame();
    assert(box_of("r0").y + 80.0f < view.y);   // ya no se ve
    right_release();
    assert(strcmp(dispatched, "0,1,2,3,") == 0);
    // Lo tapado por el recorte del <scroll> no se toca desde fuera.
    right_press(200.0f, view.y + 90.0f);
    move_to(50.0f, view.y + 50.0f);
    right_release();
    assert(strcmp(dispatched, "3,") == 0);
}

static void test_text(void) {
    Clay_BoundingBox t1 = box_of("t1"), t2 = box_of("t2"), t3 = box_of("t3");
    // Arrastrar de un texto a otro, y al revés.
    press(t1.x + 41.0f, t1.y + 10.0f);
    move_to(t2.x + 29.0f, t2.y + 10.0f);
    release();
    expect_copy("two thr");
    pause_clicks();
    press(t3.x + 39.0f, t3.y + 10.0f);
    move_to(t2.x + 1.0f, t2.y + 10.0f);
    release();
    expect_copy("three\ncafé");
    // Al reconstruir el documento, la selección sigue.
    trama_ui_forget_nodes();
    frame();
    expect_copy("three\ncafé");

    // Doble clic, la palabra (también con el ratón en su última letra); arrastrar, por palabras.
    pause_clicks();
    click(t3.x + 38.0f, t3.y + 10.0f);
    press(t3.x + 38.0f, t3.y + 10.0f);
    expect_copy("café");
    move_to(t3.x + 72.0f, t3.y + 10.0f);
    expect_copy("café four_4");
    move_to(t2.x + 12.0f, t2.y + 10.0f);
    expect_copy("three\ncafé");
    release();
    // Triple, la línea.
    pause_clicks();
    for (int i = 0; i < 3; i++) click(t3.x + 72.0f, t3.y + 10.0f);
    expect_copy("café four_4, end");

    // Mayúsculas y clic: hasta ahí. Un clic normal no deja nada.
    pause_clicks();
    click(t1.x + 1.0f, t1.y + 10.0f);
    expect_copy("");
    events.mouse_shift = true;
    click(t1.x + 31.0f, t1.y + 10.0f);
    expect_copy("one");
    click(t2.x + 49.0f, t2.y + 10.0f);
    expect_copy("one two three");
    events.mouse_shift = false;
    // Ctrl+A: el texto en el que está.
    events.select_all = true;
    frame();
    expect_copy("three");
}

static void test_field(void) {
    Clay_BoundingBox field = box_of("input");
    float y = field.y + 20.0f;
    pause_clicks();
    click(field.x + 72.0f, y);
    click(field.x + 72.0f, y);
    expect_copy("beta");
    click(field.x + 72.0f, y);
    expect_copy("alpha beta gamma");
    events.move_home = true;
    frame();
    frame();
    pause_clicks();
    click(field.x + 1.0f, y);
    events.mouse_shift = true;
    click(field.x + 49.0f, y);
    events.mouse_shift = false;
    expect_copy("alpha");
    // Desplazado hasta el final, un clic no lo devuelve al principio.
    events.move_end = true;
    frame();
    frame();
    pause_clicks();
    click(field.x + 100.0f, y);
    click(field.x + 100.0f, y);
    expect_copy("gamma");
}

int main(void) {
    assert(trama_ui_initialize(640, 480, measure, NULL));
    trama_animation_set_clock(fake_clock);
    if (!trama_page_load(&page, TRAMA_TEST_DIR "/selection_test.trama", error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    events.mouse_position = (Clay_Vector2){ 639.0f, 479.0f };
    frame();
    frame();
    test_elements();
    test_scroll();
    test_text();
    test_field();
    trama_page_destroy(&page);
    trama_ui_destroy();
    puts("Selection tests passed");
    return 0;
}

// Apunta lo seleccionado y suma uno al contador de «inc nombre».
static bool note_event(void *self, const MarkupNode *node, const char *name, const char *action, char *message,
                       size_t size) {
    (void)self;
    (void)node;
    if (strcmp(name, "onselection") == 0) {
        size_t cursor = 0;
        const char *data;
        dispatched[0] = '\0';
        while (trama_ui_selected_next(&cursor, &data)) {
            strncat(dispatched, data, sizeof dispatched - strlen(dispatched) - 1);
            strncat(dispatched, ",", sizeof dispatched - strlen(dispatched) - 1);
        }
    }
    char value[16];
    snprintf(value, sizeof value, "%d", counter(action + strlen("inc ")) + 1);
    bool ok = trama_scope_set(trama_page_scope(&page), action + strlen("inc "), value, message, size);
    page.scope.events = (TramaEventSink){ .dispatch = note_event };
    return ok;
}
