// <textarea> parte las líneas largas (wrap): dibujarlas, el cursor, las flechas,
// Inicio y Fin, el clic y el desplazamiento van por las líneas que se ven.
#include "ui_case.h"

#include "animation.h"

// Las líneas dibujadas del <textarea>, unidas con '|', y el cursor con '^'.
static char drawn[1024];
static const char *lines(void) {
    Clay_RenderCommandArray commands = frame();
    float y = 0.0f;
    bool first = true;
    size_t used = 0;
    drawn[0] = '\0';
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !c->userData) continue;
        const TramaTextRenderState *state = c->userData;
        if (!state->input) continue;
        if (!first && c->boundingBox.y != y) drawn[used++] = '|';
        first = false;
        y = c->boundingBox.y;
        size_t caret = state->caret ? state->caret_offset : state->source_length + 1;
        for (size_t j = 0; j <= state->source_length && used < sizeof drawn - 3; j++) {
            if (j == caret) drawn[used++] = '^';
            if (j < state->source_length) drawn[used++] = state->source_text[j];
        }
    }
    drawn[used] = '\0';
    return drawn;
}

static void expect(const char *what, const char *wanted) {
    const char *got = lines();
    if (strcmp(got, wanted) == 0) return;
    fprintf(stderr, "%s: \"%s\", expected \"%s\"\n", what, got, wanted);
    failures++;
}

static void type(const char *text) {
    snprintf(events.text_input, sizeof events.text_input, "%s", text);
    frame();
}

static void click(float x, float y) {
    Clay_BoundingBox b = box("t");
    events.mouse_position = (Clay_Vector2){ b.x + x, b.y + y };
    frame();
    events.mouse_clicked = events.mouse_pressed = true;
    frame();
    events.mouse_released = true;
    frame();
}

#define PRESS(...) do { TramaEventState key = { .mouse_position = events.mouse_position, __VA_ARGS__ }; \
                        events = key; frame(); } while (0)

// Ancho 124: 10 letras de 10 px, 10 de relleno por lado y 4 para el cursor.
#define FIELD(text, more) "<ui><context t=\"" text "\" c=\"" text "\"/>" \
                          "<textarea id=\"t\" bind=\"t\" width=\"124\" padding=\"10\" " more "/></ui>"

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof error));
    assert(!load(FIELD("x", "wrap=\"yes\"")) && strstr(error, "'wrap' must be true or false (line 1)"));

    // Por palabras; el espacio se queda en su línea; una palabra larga, por donde llegue.
    open_case(FIELD("one two three four\nabcdefghijklmno pq", ""));
    expect("words", "one two |three four|abcdefghij|klmno pq");

    click(110, 20);   // a la derecha de la primera: en ella, delante del espacio
    expect("click", "one two^ |three four|abcdefghij|klmno pq");
    PRESS(.move_right = true);
    expect("right: the next line", "one two |^three four|abcdefghij|klmno pq");
    PRESS(.move_end = true);
    expect("end", "one two |three four^|abcdefghij|klmno pq");
    PRESS(.move_home = true);
    expect("home", "one two |^three four|abcdefghij|klmno pq");
    PRESS(.move_down = true);
    PRESS(.move_down = true);
    expect("down", "one two |three four|abcdefghij|^klmno pq");
    PRESS(.move_end = true);
    PRESS(.move_up = true);
    expect("up, same column", "one two |three four|abcdefgh^ij|klmno pq");
    PRESS(.move_end = true);
    expect("end of a cut word", "one two |three four|abcdefghi^j|klmno pq");
    PRESS(.move_home = true, .ctrl_down = true);
    PRESS(.move_end = true, .shift_down = true);
    char copied[64];
    assert(trama_ui_copy_selection(trama_page_scope(&page), copied, sizeof copied));
    assert(strcmp(copied, "one two") == 0);
    PRESS(.move_end = true, .ctrl_down = true);
    expect("ctrl+end", "one two |three four|abcdefghij|klmno pq^");
    type(" rst");
    expect("typing", "one two |three four|abcdefghij|klmno pq |rst^");
    assert(strcmp(trama_context_get(&page.context, "t"), "one two three four\nabcdefghijklmno pq rst") == 0);
    close_case();

    // Un alto fijo se desplaza por las líneas que se ven.
    open_case(FIELD("one two three four five six seven eight nine", "height=\"60\""));
    click(20, 20);
    PRESS(.move_end = true, .ctrl_down = true);
    frame();
    Clay_RenderCommandArray commands = frame();
    bool seen = false;
    Clay_BoundingBox b = box("t");
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
        const TramaTextRenderState *state = c->userData;
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !state || !state->caret) continue;
        seen = c->boundingBox.y >= b.y && c->boundingBox.y + 20 <= b.y + b.height;
    }
    if (!seen) { fprintf(stderr, "the caret is out of the field\n"); failures++; }
    close_case();

    open_case(FIELD("one two three", "wrap=\"false\""));
    expect("wrap=false", "one two three");
    close_case();
    open_case(FIELD("one two three", "colors=\"c\""));
    expect("colors", "one two three");
    close_case();
    open_case(FIELD("one two three four\nabcdefghijklmno", "colors=\"c\" wrap=\"true\""));
    expect("colors and wrap", "one two |three four|abcdefghij|klmno");
    click(110, 20);
    PRESS(.move_right = true);
    expect("colors: the caret is in one line", "one two |^three four|abcdefghij|klmno");
    type("X");
    expect("colors: typing", "one two |X^three |four|abcdefghij|klmno");
    close_case();

    // UTF-8: una letra no se parte por la mitad (aquí cada byte mide 10 px).
    open_case(FIELD("ñññññññ", ""));
    expect("utf-8", "ñññññ|ññ");
    close_case();

    // Si cambia el ancho, se vuelven a partir.
    open_case("<ui><context t=\"one two three four\"/><textarea id=\"t\" bind=\"t\" w-full padding=\"10\"/></ui>");
    expect("wide", "one two three four");
    window_width = 124;
    frame();
    assert(trama_animation_running());
    expect("narrow", "one two |three four");
    close_case();

    if (failures) return 1;
    puts("wrap tests passed");
    return 0;
}
