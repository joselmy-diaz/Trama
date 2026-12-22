// Capas (absolute, fixed, inset, anchor, z), arrastrar (drag, drag-handle,
// impulso y límites al soltar), movimiento del layout (layout, con las
// transiciones de Clay) y arrastrar y soltar (draggable, ondrop) sobre
// trama_ui_build, sin ventana y con un reloj propio (1/60 s por fotograma).

#include "animation.h"
#include "page.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)config;
    (void)data;
    return (Clay_Dimensions){ 10.0f * (float)text.length, 20.0f };
}

static TramaPage page;
static TramaEventState events;
static char error[512];
static double clock_now = 1.0;

static double fake_clock(void) { return clock_now; }

static void frame(void) {
    clock_now += 1.0 / 60.0;
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(640, 480);
    if (!trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    (void)trama_ui_end_frame(trama_animation_frame_delta());
    TramaEventState clean = { .mouse_position = events.mouse_position, .mouse_down = events.mouse_down };
    events = clean;
}

static void frames(int count) {
    for (int i = 0; i < count; i++) frame();
}

static Clay_BoundingBox box_of(const char *name) {
    Clay_ElementData data = Clay_GetElementData(Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(name), .chars = name }));
    assert(data.found);
    return data.boundingBox;
}

static bool near(float a, float b, float tolerance) { return fabsf(a - b) <= tolerance; }

static void press_at(float x, float y) {
    events.mouse_position = (Clay_Vector2){ x, y };
    events.mouse_down = true;
    events.mouse_pressed = true;
    events.mouse_clicked = true;
    frame();
}

static void move_to(float x, float y) {
    events.mouse_position = (Clay_Vector2){ x, y };
    frame();
}

static void release(void) {
    events.mouse_down = false;
    events.mouse_released = true;
    frame();
}

static MarkupNode *find(MarkupNode *node, const char *id) {
    for (; node; node = node->next) {
        const char *own = node->type == MARKUP_NODE_ELEMENT ? markup_get_attribute(node, "id") : NULL;
        if (own && strcmp(own, id) == 0) return node;
        MarkupNode *inner = find(node->children, id);
        if (inner) return inner;
    }
    return NULL;
}

static uint32_t clay_id(const char *name) {
    return Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(name), .chars = name }).id;
}

static int counter(const char *name) {
    const char *value = trama_scope_get(trama_page_scope(&page), name);
    assert(value);
    return atoi(value);
}

// draggable y ondrop: se levanta pasados 3 px, va pegado al ratón (por
// donde se cogió), la zona más interior que lo acepta recibe ondragenter,
// ondragleave y ondrop, y al soltarlo vuelve a su sitio con un muelle.
static void test_dnd(void) {
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/dnd_test.trama", error, sizeof(error)));
    events = (TramaEventState){ .mouse_position = { 639.0f, 479.0f } };
    frames(3);
    Clay_BoundingBox a = box_of("a"), zone = box_of("zone");
    assert(near(a.x, 16.0f, 0.5f) && near(a.y, 16.0f, 0.5f));
    TramaDragInfo info;
    float x = 0.0f, y = 0.0f;

    // Un clic sin moverse no arrastra.
    press_at(50.0f, 30.0f);
    release();
    frame();
    assert(counter("starts") == 0 && !trama_ui_drag_info(&info));

    // 2 px: aún no. 10 px: levantado, por donde se cogió (34, 14).
    press_at(50.0f, 30.0f);
    move_to(52.0f, 30.0f);
    assert(!trama_ui_drag_info(&info) && !trama_ui_lifted(clay_id("a"), &x, &y));
    move_to(60.0f, 36.0f);
    assert(trama_ui_drag_info(&info));
    assert(strcmp(info.data, "alpha") == 0 && strcmp(info.source, "a") == 0 && strcmp(info.type, "card") == 0);
    assert(counter("starts") == 1);
    assert(trama_ui_lifted(clay_id("a"), &x, &y) && near(x, 26.0f, 0.01f) && near(y, 22.0f, 0.01f));
    // Su sitio sigue ahí (el hueco).
    assert(near(box_of("a").y, 16.0f, 0.5f));

    // Encima de la zona (y de una de dentro que no acepta "card"): la de fuera.
    move_to(zone.x + 80.0f, zone.y + 30.0f);
    frame();
    assert(trama_ui_drag_info(&info) && strcmp(info.target, "zone") == 0);
    assert(counter("enters") == 1 && counter("leaves") == 0);
    assert(trama_ui_lifted(clay_id("a"), &x, &y) && near(x, zone.x + 80.0f - 34.0f, 0.01f));
    // Fuera: ondragleave; otra vez dentro: otro ondragenter.
    move_to(600.0f, 450.0f);
    frame();
    assert(counter("leaves") == 1 && trama_ui_drag_info(&info) && info.target[0] == '\0');
    move_to(zone.x + 150.0f, zone.y + 70.0f);
    frame();
    assert(counter("enters") == 2);
    // Se suelta: ondrop en la zona, ondragend en lo arrastrado.
    release();
    assert(counter("drops") == 1 && counter("ends") == 1 && counter("inner") == 0);
    assert(!trama_ui_drag_info(&info));
    // Vuelve a su sitio con un muelle (sin saltos) y deja de estar levantado.
    frame();
    float lx = 0.0f, ly = 0.0f;
    assert(trama_ui_lifted(clay_id("a"), &lx, &ly));
    assert(ly > 16.5f && ly <= zone.y + 70.0f - 14.0f + 0.5f);
    float last = ly;
    for (int i = 0; i < 10; i++) {
        frame();
        if (!trama_ui_lifted(clay_id("a"), &lx, &ly)) break;
        assert(ly <= last + 0.01f);
        last = ly;
    }
    frames(60);
    assert(!trama_ui_lifted(clay_id("a"), &lx, &ly));

    // Pulsar un botón de dentro no lo levanta.
    Clay_BoundingBox bb = box_of("bb");
    press_at(bb.x + 10.0f, bb.y + 10.0f);
    move_to(300.0f, 300.0f);
    frame();
    assert(!trama_ui_drag_info(&info) && !trama_ui_lifted(clay_id("b"), &x, &y));
    release();
    frame();

    // Soltado fuera de toda zona: nada de ondrop, y vuelve.
    Clay_BoundingBox b = box_of("b");
    press_at(b.x + 150.0f, b.y + 20.0f);
    move_to(b.x + 160.0f, b.y + 200.0f);
    move_to(500.0f, 400.0f);
    frame();
    // Sin drag-data: su id.
    assert(trama_ui_drag_info(&info) && strcmp(info.data, "b") == 0 && info.type[0] == 0);
    release();
    assert(counter("drops") == 1);
    frame();
    assert(trama_ui_lifted(clay_id("b"), &x, &y));
    frames(90);
    assert(!trama_ui_lifted(clay_id("b"), &x, &y));
    assert(near(box_of("b").y, b.y, 0.5f));
    trama_page_destroy(&page);
}

// resize: la esquina agranda ancho y alto 1 a 1 con el ratón, el borde
// derecho solo el ancho, fuera de los bordes no hace nada, no baja de 24 px
// ni pasa de la ventana, el cursor cambia y al soltar llega onresize. En
// algo con drag, la esquina agranda y no mueve.
static void test_resize(void) {
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/resize_test.trama", error, sizeof(error)));
    events = (TramaEventState){ .mouse_position = { 639.0f, 479.0f } };
    frames(3);
    Clay_BoundingBox sizer = box_of("sizer");
    assert(near(sizer.width, 100.0f, 0.5f) && near(sizer.height, 60.0f, 0.5f));
    assert(trama_ui_cursor() == TRAMA_CURSOR_DEFAULT);

    // El ratón en la esquina: el cursor de las dos flechas.
    float corner_x = sizer.x + sizer.width - 3.0f, corner_y = sizer.y + sizer.height - 3.0f;
    move_to(corner_x, corner_y);
    frame();
    assert(trama_ui_cursor() == TRAMA_CURSOR_RESIZE_NWSE);
    press_at(corner_x, corner_y);
    move_to(corner_x + 50.0f, corner_y + 30.0f);
    frame();
    sizer = box_of("sizer");
    assert(near(sizer.width, 150.0f, 0.5f) && near(sizer.height, 90.0f, 0.5f));
    assert(trama_ui_cursor() == TRAMA_CURSOR_RESIZE_NWSE);
    assert(counter("resized") == 0);
    // Muy pequeño: se queda en 24 px.
    move_to(corner_x - 500.0f, corner_y - 500.0f);
    frame();
    sizer = box_of("sizer");
    assert(near(sizer.width, 24.0f, 0.5f) && near(sizer.height, 24.0f, 0.5f));
    move_to(corner_x + 20.0f, corner_y + 10.0f);
    release();
    frame();
    assert(counter("resized") == 1);
    sizer = box_of("sizer");
    assert(near(sizer.width, 120.0f, 0.5f) && near(sizer.height, 70.0f, 0.5f));
    frames(5);   // se queda así
    assert(near(box_of("sizer").width, 120.0f, 0.5f));

    // En medio (fuera de los bordes) no agranda.
    sizer = box_of("sizer");
    press_at(sizer.x + 60.0f, sizer.y + 35.0f);
    move_to(sizer.x + 100.0f, sizer.y + 60.0f);
    frame();
    release();
    frame();
    assert(near(box_of("sizer").width, 120.0f, 0.5f) && counter("resized") == 1);

    // resize-x: el borde derecho cambia el ancho; el de abajo, nada.
    Clay_BoundingBox wide = box_of("wide");
    move_to(wide.x + wide.width - 2.0f, wide.y + 20.0f);
    frame();
    assert(trama_ui_cursor() == TRAMA_CURSOR_RESIZE_EW);
    press_at(wide.x + wide.width - 2.0f, wide.y + 20.0f);
    move_to(wide.x + wide.width + 78.0f, wide.y + 60.0f);
    frame();
    release();
    frame();
    wide = box_of("wide");
    assert(near(wide.width, 200.0f, 0.5f) && near(wide.height, 40.0f, 0.5f));
    move_to(wide.x + 50.0f, wide.y + wide.height - 2.0f);
    frame();
    assert(trama_ui_cursor() == TRAMA_CURSOR_DEFAULT);

    // Con drag: la esquina agranda sin moverlo; no pasa del borde de la ventana.
    Clay_BoundingBox win = box_of("win");
    press_at(win.x + win.width - 2.0f, win.y + win.height - 2.0f);
    move_to(win.x + win.width + 600.0f, win.y + win.height + 20.0f);
    frame();
    release();
    frames(30);
    Clay_BoundingBox after = box_of("win");
    assert(near(after.x, win.x, 0.5f) && near(after.y, win.y, 0.5f));
    assert(near(after.x + after.width, 640.0f, 0.5f) && near(after.height, 102.0f, 0.5f));
    // Por el centro sí se mueve (drag).
    press_at(after.x + 40.0f, after.y + 40.0f);
    move_to(after.x + 40.0f - 30.0f, after.y + 40.0f);
    move_to(after.x + 40.0f - 60.0f, after.y + 40.0f);
    frame();
    frames(10);
    release();
    frames(60);
    assert(near(box_of("win").x, after.x - 60.0f, 1.0f) && near(box_of("win").width, after.width, 0.5f));
    trama_page_destroy(&page);
}

int main(void) {
    trama_animation_set_clock(fake_clock);
    assert(trama_theme_load(NULL, error, sizeof(error)));
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/layers_test.trama", error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure, NULL));
    events.mouse_position = (Clay_Vector2){ 639.0f, 479.0f };
    frames(3);

    // absolute top-2 right-3: arriba a la derecha de su padre, a 8 y 12 px.
    Clay_BoundingBox host = box_of("host"), badge = box_of("badge");
    assert(near(badge.y, host.y + 8.0f, 0.5f));
    assert(near(badge.x + badge.width, host.x + host.width - 12.0f, 0.5f));
    // fixed inset-0: la ventana entera (aunque esté dentro de <ui p-4>).
    Clay_BoundingBox backdrop = box_of("backdrop");
    assert(backdrop.x == 0.0f && backdrop.y == 0.0f && backdrop.width == 640.0f && backdrop.height == 480.0f);
    // fixed anchor-center: en el centro de la ventana.
    Clay_BoundingBox win = box_of("win");
    assert(near(win.x, 220.0f, 0.5f) && near(win.y, 190.0f, 0.5f));

    // Arrastrar por el drag-handle: 1 a 1 con el ratón (tras 3 px).
    Clay_BoundingBox bar = box_of("bar");
    float grab_x = bar.x + 20.0f, grab_y = bar.y + 10.0f;
    press_at(grab_x, grab_y);
    move_to(grab_x + 40.0f, grab_y + 10.0f);
    move_to(grab_x + 80.0f, grab_y + 20.0f);
    frame();   // lo movido en un frame se ve en el layout del siguiente
    win = box_of("win");
    assert(near(win.x, 300.0f, 0.5f) && near(win.y, 210.0f, 0.5f));
    // Quieto antes de soltar: sin impulso, se queda donde está.
    frames(10);
    release();
    frames(60);
    win = box_of("win");
    assert(near(win.x, 300.0f, 0.5f) && near(win.y, 210.0f, 0.5f));

    // Fuera del drag-handle (en el cuerpo) no se coge.
    Clay_BoundingBox ok = box_of("ok");
    press_at(win.x + 150.0f, win.y + 80.0f);
    move_to(win.x + 150.0f + 60.0f, win.y + 80.0f);
    frames(2);
    release();
    frames(5);
    assert(near(box_of("win").x, 300.0f, 0.5f));
    (void)ok;

    // Soltarla lejos fuera de la ventana: vuelve con un muelle hasta verse entera.
    bar = box_of("bar");
    press_at(bar.x + 20.0f, bar.y + 10.0f);
    move_to(bar.x + 20.0f + 200.0f, bar.y + 10.0f);
    move_to(bar.x + 20.0f + 600.0f, bar.y + 10.0f);
    frame();
    float outside = box_of("win").x;
    assert(outside > 440.0f && outside < 300.0f + 600.0f);   // tira, pero cuesta (goma)
    release();
    frames(120);
    win = box_of("win");
    assert(near(win.x + win.width, 640.0f, 1.0f));   // pegada al borde derecho, dentro

    // Un botón dentro de lo que se arrastra no lo mueve.
    Clay_BoundingBox inside = box_of("inside");
    press_at(inside.x + 5.0f, inside.y + 5.0f);
    move_to(inside.x + 5.0f + 50.0f, inside.y + 5.0f + 50.0f);
    frames(2);
    release();
    frames(5);
    Clay_BoundingBox free_box = box_of("free");
    assert(near(free_box.x, 10.0f, 0.5f) && near(free_box.y, 10.0f, 0.5f));
    // Por su fondo, sí.
    press_at(free_box.x + 70.0f, free_box.y + 50.0f);
    move_to(free_box.x + 70.0f + 30.0f, free_box.y + 50.0f + 30.0f);
    frame();
    free_box = box_of("free");
    assert(near(free_box.x, 40.0f, 0.5f) && near(free_box.y, 40.0f, 0.5f));
    release();
    frames(5);

    // layout: el ancho cambia con un muelle (lo de dentro se vuelve a colocar).
    assert(near(box_of("grow").width, 100.0f, 0.01f));
    MarkupNode *grow = find(page.document.root, "grow");
    assert(grow && markup_set_attribute(&page.document, grow, "width", "300"));
    frames(2);
    float during = box_of("grow").width;
    assert(during > 100.5f && during < 299.5f);
    frames(4);
    assert(box_of("grow").width > during);
    frames(90);
    assert(near(box_of("grow").width, 300.0f, 0.01f));

    trama_page_destroy(&page);
    test_dnd();
    test_resize();

    trama_ui_destroy();
    trama_animation_free();
    puts("layers_test: OK");
    return 0;
}
