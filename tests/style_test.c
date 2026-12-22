// Estilos que dependen del estado (foco, puntero) sobre trama_ui_build, sin
// ventana: el borde de los campos con y sin foco (border-0 lo quita también
// con el foco, focus:border-* lo cambia), hover:border-2, sombras y <text>
// como caja.

#include "page.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// Cada carácter mide 10 px y cada línea 20 px.
static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)config;
    (void)data;
    return (Clay_Dimensions){ 10.0f * (float)text.length, 20.0f };
}

static TramaPage page;
static TramaEventState events;
static char error[512];
static Clay_RenderCommandArray commands;

static void frame(void) {
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(640, 480);
    if (!trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    commands = trama_ui_end_frame(1.0f / 60.0f);
    TramaEventState clean = { .mouse_position = events.mouse_position };
    events = clean;
}

static Clay_ElementId id_of(const char *name) {
    return Clay_GetElementId((Clay_String){ .length = (int32_t)strlen(name), .chars = name });
}

static Clay_BoundingBox box_of(const char *name) {
    Clay_ElementData data = Clay_GetElementData(id_of(name));
    assert(data.found);
    return data.boundingBox;
}

// La orden de dibujo del elemento de ese tipo (NULL si no la hay).
static const Clay_RenderCommand *command_of(const char *name, Clay_RenderCommandType type) {
    uint32_t id = id_of(name).id;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->id == id && command->commandType == type) return command;
    }
    return NULL;
}

// El borde lleva otro id (Clay lo mezcla con el número de hijos): se busca por su caja.
static const Clay_RenderCommand *border_of(const char *name) {
    Clay_BoundingBox box = box_of(name);
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox b = command->boundingBox;
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_BORDER &&
            b.x == box.x && b.y == box.y && b.width == box.width && b.height == box.height) {
            return command;
        }
    }
    return NULL;
}

static uint16_t border_width(const char *name) {
    const Clay_RenderCommand *border = border_of(name);
    return border ? border->renderData.border.width.left : 0;
}

static bool same_color(Clay_Color a, Clay_Color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

static void click(const char *name) {
    Clay_BoundingBox box = box_of(name);
    events.mouse_position = (Clay_Vector2){ box.x + box.width / 2.0f, box.y + box.height / 2.0f };
    events.mouse_clicked = true;
    events.mouse_pressed = true;
    frame();
    frame();   // el foco se pone durante el frame del clic: se ve en el siguiente
}

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof(error)));
    const TramaTheme *theme = trama_theme_get();
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/style_test.trama", error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure, NULL));
    events.mouse_position = (Clay_Vector2){ 630.0f, 470.0f };
    frame();
    frame();

    // Sin foco: el campo normal lleva el borde del tema (1 px); border-0, ninguno.
    assert(border_width("plain") == 1);
    assert(same_color(border_of("plain")->renderData.border.color,
                      theme->input_border));
    assert(border_width("bare") == 0 && border_width("custom") == 0);

    // Con foco: el del tema, 2 px y input_border_focused.
    click("plain");
    assert(border_width("plain") == 2);
    assert(same_color(border_of("plain")->renderData.border.color,
                      theme->input_border_focused));
    // border-0: tampoco con el foco (lo que se pedía: quitarle el borde al activo).
    click("bare");
    assert(border_width("bare") == 0 && border_width("plain") == 1);
    // focus:border-4 focus:border-[#ff0000]: solo con el foco.
    click("custom");
    assert(border_width("custom") == 4);
    assert(same_color(border_of("custom")->renderData.border.color,
                      ((Clay_Color){ 255, 0, 0, 255 })));
    // px-6: relleno solo a los lados.
    assert(command_of("custom", CLAY_RENDER_COMMAND_TYPE_SCISSOR_START));

    // hover:border-2 sin color: el del tema, solo con el puntero encima.
    assert(border_width("hover") == 0);
    Clay_BoundingBox hover = box_of("hover");
    events.mouse_position = (Clay_Vector2){ hover.x + 5.0f, hover.y + 5.0f };
    frame();
    frame();
    assert(border_width("hover") == 2);
    assert(same_color(border_of("hover")->renderData.border.color, theme->border));

    // Sombra: va en el userData del fondo (aunque no tenga color propio).
    const Clay_RenderCommand *shadow = command_of("shadow", CLAY_RENDER_COMMAND_TYPE_RECTANGLE);
    assert(shadow && shadow->userData);
    const TramaShadowDraw *draw = shadow->userData;
    assert(draw->offset_y == 10.0f && draw->color.a > 0.0f);
    const Clay_RenderCommand *clipped = command_of("clipped", CLAY_RENDER_COMMAND_TYPE_RECTANGLE);
    assert(clipped && clipped->userData);

    // <text> como caja: fondo, relleno de 8 px alrededor del texto y borde.
    const Clay_RenderCommand *tag = command_of("tag", CLAY_RENDER_COMMAND_TYPE_RECTANGLE);
    assert(tag && tag->boundingBox.width == 30.0f + 16.0f && tag->boundingBox.height == 20.0f + 16.0f);
    assert(border_width("tag") == 1);

    trama_ui_destroy();
    trama_page_destroy(&page);
    printf("ok\n");
    return 0;
}
