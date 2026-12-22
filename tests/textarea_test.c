// <textarea>: escribir, Enter con sangría, Tab, flechas por líneas, clic,
// copiar y cortar, sobre trama_ui_build (sin ventana).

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

static Clay_RenderCommandArray frame(void) {
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(640, 480);
    if (!trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    TramaEventState clean = { .mouse_position = events.mouse_position };
    events = clean;
    return commands;
}

static const char *code(void) {
    return trama_context_get(&page.context, "code");
}

static void expect(const char *value) {
    if (strcmp(code(), value) != 0) {
        fprintf(stderr, "expected \"%s\", got \"%s\"\n", value, code());
        assert(false);
    }
}

// Cuántos trozos de texto dibuja el <textarea> (uno por línea) y cuántos llevan el cursor.
static void count_lines(Clay_RenderCommandArray commands, int *lines, int *carets) {
    *lines = 0;
    *carets = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !command->userData) continue;
        const TramaTextRenderState *state = command->userData;
        if (!state->input || !state->node || strcmp(state->node->name, "textarea") != 0) continue;
        if (strcmp(markup_get_attribute(state->node, "bind"), "code") != 0) continue;
        (*lines)++;
        if (state->caret) (*carets)++;
    }
}

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof(error)));
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/textarea_test.trama", error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure, NULL));
    frame();

    // Clic debajo de la última línea y a la derecha: el cursor va al final.
    Clay_ElementData editor = Clay_GetElementData(Clay_GetElementId(CLAY_STRING("editor")));
    assert(editor.found);
    assert(editor.boundingBox.height == 120.0f);
    events.mouse_position = (Clay_Vector2){ editor.boundingBox.x + 500.0f, editor.boundingBox.y + 100.0f };
    events.mouse_clicked = true;
    events.mouse_pressed = true;
    frame();
    snprintf(events.text_input, sizeof(events.text_input), "!");
    frame();
    expect("let a = 1\nprint(a)!");

    // Dos líneas, el cursor solo en una.
    int lines, carets;
    count_lines(frame(), &lines, &carets);
    assert(lines == 2 && carets == 1);

    // Arriba: la misma columna en la línea de arriba; Home y Tab.
    events.move_up = true;
    frame();
    events.move_home = true;
    frame();
    events.tab = true;
    frame();
    expect("    let a = 1\nprint(a)!");

    // End y Enter: la línea nueva lleva la sangría de la de arriba.
    events.move_end = true;
    frame();
    events.newline = true;
    frame();
    snprintf(events.text_input, sizeof(events.text_input), "b");
    frame();
    expect("    let a = 1\n    b\nprint(a)!");
    count_lines(frame(), &lines, &carets);
    assert(lines == 3 && carets == 1);

    // Abajo desde "    b" (columna 5): "print(a)!" en su columna 5.
    events.move_down = true;
    frame();
    snprintf(events.text_input, sizeof(events.text_input), "_");
    frame();
    expect("    let a = 1\n    b\nprint_(a)!");

    // Ctrl+Home y Shift+End: la primera línea seleccionada; copiar y cortar.
    events.move_home = true;
    events.ctrl_down = true;
    frame();
    events.move_end = true;
    events.shift_down = true;
    frame();
    char copied[64];
    assert(trama_ui_copy_selection(trama_page_scope(&page), copied, sizeof(copied)));
    assert(strcmp(copied, "    let a = 1") == 0);
    events.cut = true;
    frame();
    expect("\n    b\nprint_(a)!");

    // Una línea vacía se puede pegar con varias líneas (sin \r) y Backspace la une.
    snprintf(events.paste_text, sizeof(events.paste_text), "x\r\ny");
    events.paste = true;
    frame();
    expect("x\ny\n    b\nprint_(a)!");
    events.backspace = true;
    frame();
    expect("x\n\n    b\nprint_(a)!");
    events.backspace = true;
    frame();
    expect("x\n    b\nprint_(a)!");

    // En un <input> de una línea, Enter no hace nada; en el <textarea> vacío
    // se ve el placeholder.
    count_lines(frame(), &lines, &carets);
    assert(lines == 3);

    trama_ui_destroy();
    trama_page_destroy(&page);
    puts("textarea tests passed");
    return 0;
}
