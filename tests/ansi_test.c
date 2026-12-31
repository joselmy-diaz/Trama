// Texto con secuencias de la terminal (ansi.h): el lector, <textarea colors>
// (el texto del campo sin secuencias, colores y texto virtual aparte) y
// <text ansi> (salida de una terminal), sobre trama_ui_build (sin ventana).

#include "ansi.h"
#include "page.h"
#include "text_render.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------- el lector

static size_t read_all(const char *text, TramaAnsiPiece *pieces, size_t capacity) {
    TramaAnsiReader reader;
    trama_ansi_begin(&reader, text, strlen(text));
    size_t count = 0;
    while (count < capacity && trama_ansi_next(&reader, &pieces[count])) count++;
    return count;
}

static void expect_run(const TramaAnsiPiece *piece, const char *text, size_t visible, bool is_virtual) {
    assert(piece->type == TRAMA_ANSI_RUN);
    assert(piece->length == strlen(text) && memcmp(piece->chars, text, piece->length) == 0);
    assert(piece->visible_offset == visible);
    assert(piece->is_virtual == is_virtual);
}

// Lo que da TramaAnsiMerge, como texto: "[texto]" lo real (con "@posición"),
// "{texto}" lo virtual, "/" un salto; ":c" el color si no es el normal.
static void merged(const char *colored, const char *plain, char *out, size_t size) {
    TramaAnsiMerge merge;
    assert(trama_ansi_merge_begin(&merge, colored, plain));
    TramaAnsiPiece piece;
    size_t used = 0;
    out[0] = '\0';
    while (trama_ansi_merge_next(&merge, &piece) && used < size) {
        if (piece.type == TRAMA_ANSI_NEWLINE) {
            used += (size_t)snprintf(out + used, size - used, "%s/", piece.is_virtual ? "v" : "");
            continue;
        }
        used += (size_t)snprintf(out + used, size - used, piece.is_virtual ? "{%.*s}" : "[%.*s@%zu", (int)piece.length,
                                 piece.chars, piece.visible_offset);
        if (!piece.is_virtual) used += (size_t)snprintf(out + used, size - used, "]");
        if (piece.color.kind == TRAMA_ANSI_COLOR_INDEX) {
            used += (size_t)snprintf(out + used, size - used, ":%u", piece.color.index);
        }
    }
}

static void expect_merge(const char *colored, const char *plain, const char *expected) {
    char got[256];
    merged(colored, plain, got, sizeof got);
    if (strcmp(got, expected) != 0) {
        fprintf(stderr, "merge \"%s\": expected %s, got %s\n", plain, expected, got);
        assert(false);
    }
}

static void test_merge(void) {
    // Igual: tal cual.
    expect_merge("\x1b[34mvar\x1b[39m x", "var x", "[var@0]:4[ x@3]");
    // Una letra al final de una palabra: su color; la pista sigue al final.
    expect_merge("\x1b[33m1\x1b[39m\x1b[?8800h~\x1b[?8800l", "12", "[1@0]:3[2@1]:3{~}");
    // En medio de una palabra: se parte y sigue con su color.
    expect_merge("\x1b[34mvar\x1b[39m x", "vaar x", "[va@0]:4[a@2]:4[r@3]:4[ x@4]");
    // Borrar: lo de después vuelve a su sitio, sin lo borrado.
    expect_merge("a \x1b[31mbad\x1b[39m c", "a c", "[a @0][c@2]");
    // Una línea nueva debajo de una línea virtual: la virtual no se mueve.
    expect_merge("\x1b[?8800h2 lines\n\x1b[?8800la\nb", "a\nx\nb", "{2 lines}v/[a@0]/[x@2]/[b@4]");
    // Dos cambios a la vez (arriba y en medio): la línea virtual del
    // principio sigue siendo la primera.
    expect_merge("\x1b[?8800hN\n\x1b[?8800lab\ncd", "x\naab\ncd", "{N}v/[x@0]/[a@2][ab@3]/[cd@6]");
    // Una pista dentro de lo borrado desaparece; las de fuera siguen.
    expect_merge("ab\x1b[?8800h!\x1b[?8800lcd\x1b[?8800h?\x1b[?8800l", "ad", "[a@0][d@1]{?}");
    // UTF-8: nunca se parte una letra (y lo nuevo toma el color de lo que cambia).
    expect_merge("\x1b[31m\xc3\xa1\x1b[39m", "\xc3\xa9", "[\xc3\xa9@0]:1");
    // Sin texto del campo (un <text ansi>): solo leer.
    expect_merge("\x1b[32mok", NULL, "[ok@0]:2");
}

static void test_reader(void) {
    TramaAnsiPiece p[16];

    // Colores del tema y vuelta al del elemento.
    assert(read_all("a\x1b[31mb\x1b[0mc", p, 16) == 3);
    expect_run(&p[0], "a", 0, false);
    expect_run(&p[1], "b", 1, false);
    expect_run(&p[2], "c", 2, false);
    assert(p[0].color.kind == TRAMA_ANSI_COLOR_DEFAULT);
    assert(p[1].color.kind == TRAMA_ANSI_COLOR_INDEX && p[1].color.index == 1);
    assert(p[2].color.kind == TRAMA_ANSI_COLOR_DEFAULT);

    // Brillantes, 256 colores y RGB; la negrita (1) no cambia el color.
    assert(read_all("\x1b[1;92ma\x1b[38;5;196mb\x1b[38;2;1;2;3mc", p, 16) == 3);
    assert(p[0].color.index == 10);
    assert(p[1].color.kind == TRAMA_ANSI_COLOR_INDEX && p[1].color.index == 196);
    Clay_Color red = trama_ansi_resolve(p[1].color, (Clay_Color){ 0, 0, 0, 200 });
    assert(red.r == 255 && red.g == 0 && red.b == 0 && red.a == 200);
    assert(p[2].color.kind == TRAMA_ANSI_COLOR_RGB && p[2].color.r == 1 && p[2].color.g == 2 && p[2].color.b == 3);

    // Del tema: 31 es danger, 32 success, 39 el color del elemento.
    const TramaTheme *theme = trama_theme_get();
    Clay_Color fallback = { 1, 2, 3, 255 };
    Clay_Color danger = trama_ansi_resolve((TramaAnsiColor){ .kind = TRAMA_ANSI_COLOR_INDEX, .index = 1 }, fallback);
    assert(danger.r == theme->danger.r && danger.g == theme->danger.g && danger.b == theme->danger.b);
    Clay_Color plain = trama_ansi_resolve((TramaAnsiColor){ .kind = TRAMA_ANSI_COLOR_DEFAULT }, fallback);
    assert(plain.r == 1 && plain.g == 2 && plain.b == 3);

    // Lo demás se salta: OSC (título), borrar línea, ESC suelto, CSI sin acabar.
    assert(read_all("\x1b]0;title\ax\x1b[2Ky\x1b" "7z\x1b[", p, 16) == 3);
    expect_run(&p[0], "x", 0, false);
    expect_run(&p[1], "y", 1, false);
    expect_run(&p[2], "z", 2, false);

    // Texto virtual: no cuenta en las posiciones y guarda el color de fuera.
    assert(read_all("\x1b[31ma\x1b[?8800h\x1b[32mvv\x1b[?8800lb", p, 16) == 3);
    expect_run(&p[0], "a", 0, false);
    expect_run(&p[1], "vv", 1, true);
    expect_run(&p[2], "b", 1, false);
    assert(p[1].color.index == 2 && p[2].color.index == 1);

    // Fondos e inverso (el cursor de una terminal); 0 lo quita todo.
    assert(read_all("\x1b[41mA\x1b[7mB\x1b[48;5;22;27mC\x1b[0mD", p, 16) == 4);
    assert(p[0].background.kind == TRAMA_ANSI_COLOR_INDEX && p[0].background.index == 1 && !p[0].inverse);
    assert(p[1].background.index == 1 && p[1].inverse);
    assert(p[2].background.index == 22 && !p[2].inverse);
    assert(p[3].background.kind == TRAMA_ANSI_COLOR_DEFAULT && !p[3].inverse);

    // Estilos: 22 quita negrita y tenue; 23, 24 y 29, el suyo; 0, todos.
    assert(read_all("\x1b[1;2;3;4;9mA\x1b[22mB\x1b[23;24mC\x1b[29mD\x1b[1mE\x1b[mF", p, 16) == 6);
    assert(p[0].style == (TRAMA_ANSI_BOLD | TRAMA_ANSI_DIM | TRAMA_ANSI_ITALIC | TRAMA_ANSI_UNDERLINE |
                          TRAMA_ANSI_STRIKE));
    assert(p[1].style == (TRAMA_ANSI_ITALIC | TRAMA_ANSI_UNDERLINE | TRAMA_ANSI_STRIKE));
    assert(p[2].style == TRAMA_ANSI_STRIKE && p[3].style == 0);
    assert(p[4].style == TRAMA_ANSI_BOLD && p[5].style == 0);
    // Con dos puntos: 4:3 (ondulado) subraya, 4:0 lo quita; 38:2::r:g:b.
    assert(read_all("\x1b[4:3mA\x1b[4:0mB\x1b[38:2::7:8:9mC\x1b[38:5:4;1mD", p, 16) == 4);
    assert(p[0].style == TRAMA_ANSI_UNDERLINE && p[1].style == 0);
    assert(p[2].color.kind == TRAMA_ANSI_COLOR_RGB && p[2].color.r == 7 && p[2].color.g == 8 && p[2].color.b == 9);
    assert(p[3].color.index == 4 && p[3].style == TRAMA_ANSI_BOLD);

    // El cursor: su forma, solo en lo que lleva dentro, con sus estilos.
    assert(read_all("a\x1b[?8801;3h\x1b[1mb\x1b[?8801lc", p, 16) == 3);
    assert(p[0].cursor == 0 && p[1].cursor == TRAMA_ANSI_CURSOR_BAR && p[2].cursor == 0);
    assert(p[1].style == TRAMA_ANSI_BOLD && p[2].style == TRAMA_ANSI_BOLD);
    assert(read_all("\x1b[?8801;1ha\x1b[?8801l\x1b[?8801;2hb\x1b[?8801l\x1b[?8801;4hc\x1b[?8801l", p, 16) == 3);
    assert(p[0].cursor == TRAMA_ANSI_CURSOR_BLOCK && p[1].cursor == TRAMA_ANSI_CURSOR_UNDERLINE &&
           p[2].cursor == TRAMA_ANSI_CURSOR_HOLLOW);

    // \r cuenta como texto pero no se dibuja; los saltos dicen dónde están.
    assert(read_all("a\r\nb", p, 16) == 3);
    expect_run(&p[0], "a", 0, false);
    assert(p[1].type == TRAMA_ANSI_NEWLINE && p[1].visible_offset == 2 && !p[1].is_virtual);
    expect_run(&p[2], "b", 3, false);

    // Comparar con el texto sin colores y quitarlos.
    const char *colored = "\x1b[31mab\x1b[?8800hzz\nzz\x1b[?8800lc\x1b[0m";
    assert(trama_ansi_matches(colored, "abc"));
    assert(!trama_ansi_matches(colored, "abd"));
    assert(!trama_ansi_matches(colored, "ab"));
    assert(!trama_ansi_matches(colored, "abcd"));
    char buffer[64];
    snprintf(buffer, sizeof buffer, "%s", colored);
    assert(trama_ansi_strip(buffer) == 3 && strcmp(buffer, "abc") == 0);
}

// ---------------------------------------------------------------- en la interfaz

// Cada carácter mide 10 px y cada línea 20 px.
static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)config;
    (void)data;
    return (Clay_Dimensions){ 10.0f * (float)text.length, 20.0f };
}

static TramaPage page;
static TramaEventState events;
static char error[512];
static TramaScope *custom_scope;   // si no, el de la página

static TramaScope *scope_now(void) {
    return custom_scope ? custom_scope : trama_page_scope(&page);
}

static Clay_RenderCommandArray frame(void) {
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(640, 480);
    if (!trama_ui_build(&page.program, &events, scope_now(), error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    TramaEventState clean = { .mouse_position = events.mouse_position };
    events = clean;
    return commands;
}

static void set(const char *name, const char *value) {
    assert(trama_context_set(&page.context, name, value, error, sizeof(error)));
}

typedef struct {
    char text[32];
    Clay_Color color;
    Clay_BoundingBox box;
    bool selectable, caret;
    size_t offset;
} Run;

// Los trozos de texto que dibuja la etiqueta `tag`, en orden.
static size_t runs_of(Clay_RenderCommandArray commands, const char *tag, Run *runs, size_t capacity) {
    size_t count = 0;
    for (int32_t i = 0; i < commands.length && count < capacity; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !command->userData) continue;
        const TramaTextRenderState *state = command->userData;
        if (!state->node || strcmp(state->node->name, tag) != 0) continue;
        Run *run = &runs[count++];
        size_t length = state->source_length < sizeof run->text ? state->source_length : sizeof run->text - 1;
        memcpy(run->text, state->source_text, length);
        run->text[length] = '\0';
        run->color = command->renderData.text.textColor;
        run->box = command->boundingBox;
        run->selectable = state->selectable;
        run->caret = state->caret;
        run->offset = state->source_offset;
    }
    return count;
}

static bool same_rgb(Clay_Color a, Clay_Color b) {
    return (int)a.r == (int)b.r && (int)a.g == (int)b.g && (int)a.b == (int)b.b;
}

static void click(float x, float y) {
    events.mouse_position = (Clay_Vector2){ x, y };
    events.mouse_clicked = true;
    events.mouse_pressed = true;
    events.mouse_down = true;
    frame();
    events.mouse_released = true;
    frame();
}

static void test_textarea(void) {
    const TramaTheme *theme = trama_theme_get();
    Run runs[16];

    // Colores y una pista al final de la línea (virtual).
    set("painted", "\x1b[34mlet\x1b[0m a = \x1b[33m1\x1b[0m\x1b[?8800h\x1b[90m  // number\x1b[?8800l");
    size_t count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 4);
    assert(strcmp(runs[0].text, "let") == 0 && same_rgb(runs[0].color, theme->primary));
    assert(strcmp(runs[1].text, " a = ") == 0 && runs[1].offset == 3);
    assert(strcmp(runs[2].text, "1") == 0 && same_rgb(runs[2].color, theme->warning));
    assert(strcmp(runs[3].text, "  // number") == 0 && !runs[3].selectable && runs[3].offset == 9);
    assert(runs[0].selectable && runs[2].selectable);
    // En la misma línea, uno detrás de otro.
    assert(runs[1].box.y == runs[0].box.y && runs[1].box.x == runs[0].box.x + 30.0f);

    // Clic sobre la pista: el cursor va al final del texto real, no dentro de ella.
    click(runs[3].box.x + 50.0f, runs[3].box.y + 5.0f);
    count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 4 && runs[2].caret && !runs[3].caret);

    // Escribir cambia el texto (sin secuencias). Mientras el programa no
    // recalcula los colores, los viejos siguen en lo que no cambió: lo nuevo
    // toma el color del número y la pista sigue al final (nada parpadea).
    snprintf(events.text_input, sizeof(events.text_input), "0");
    frame();
    assert(strcmp(trama_context_get(&page.context, "code"), "let a = 10") == 0);
    count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 5);
    assert(strcmp(runs[0].text, "let") == 0 && same_rgb(runs[0].color, theme->primary));
    assert(strcmp(runs[3].text, "0") == 0 && runs[3].offset == 9 && same_rgb(runs[3].color, theme->warning));
    assert(runs[3].caret);
    assert(strcmp(runs[4].text, "  // number") == 0 && !runs[4].selectable && runs[4].offset == 10);

    // Una línea virtual encima (como "3 references"): sin cursor ni selección.
    set("painted", "\x1b[?8800h\x1b[90m3 references\n\x1b[?8800llet a = 10");
    count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 2);
    assert(strcmp(runs[0].text, "3 references") == 0 && !runs[0].selectable && !runs[0].caret);
    assert(strcmp(runs[1].text, "let a = 10") == 0 && runs[1].caret);
    assert(runs[1].box.y == runs[0].box.y + 20.0f);

    // Una línea vacía sin nada más: también tiene su trozo (y su alto).
    set("code", "}\n\nx");
    set("painted", "\x1b[33m}\x1b[39m\n\n\x1b[33mx\x1b[39m");
    count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 3 && runs[1].offset == 2 && runs[2].box.y == runs[0].box.y + 40.0f);

    // Una línea vacía con una pista: el trozo vacío va delante (ahí el cursor).
    set("code", "a\n\nb");
    set("painted", "\x1b[31ma\x1b[0m\n\x1b[?8800hhint\x1b[?8800l\nb");
    count = runs_of(frame(), "textarea", runs, 16);
    assert(count == 4);
    assert(strcmp(runs[1].text, "") == 0 && runs[1].offset == 2 && runs[1].selectable);
    assert(strcmp(runs[2].text, "hint") == 0 && !runs[2].selectable);
    assert(runs[3].offset == 3);

    // Copiar todo da el texto del archivo: ni colores ni pistas.
    events.move_home = true;
    events.ctrl_down = true;
    frame();
    events.move_end = true;
    events.ctrl_down = true;
    events.shift_down = true;
    frame();
    char copied[64];
    assert(trama_ui_copy_selection(trama_page_scope(&page), copied, sizeof(copied)));
    assert(strcmp(copied, "a\n\nb") == 0);
}

// Un archivo largo: solo se dibujan las líneas que se ven (y unas pocas más).
// <context> guarda 256 bytes por valor; aquí los valores son del propio test,
// como los de un script (sin límite).
static char long_code[8192], long_painted[16384];

static const char *long_get(void *self, const char *name) {
    (void)self;
    if (strcmp(name, "code") == 0) return long_code;
    if (strcmp(name, "painted") == 0) return long_painted;
    return "";
}

static bool long_set(void *self, const char *name, const char *value, char *err, size_t err_size) {
    (void)self;
    (void)err;
    (void)err_size;
    if (strcmp(name, "code") == 0) snprintf(long_code, sizeof long_code, "%s", value);
    return true;
}

static void test_long_file(void) {
    size_t c = 0, p = 0;
    for (int i = 0; i < 300; i++) {
        c += (size_t)snprintf(long_code + c, sizeof long_code - c, "%sx%d", i ? "\n" : "", i);
        p += (size_t)snprintf(long_painted + p, sizeof long_painted - p, "%s\x1b[31mx\x1b[0m%d", i ? "\n" : "", i);
    }
    static TramaScope scope;
    scope = *trama_page_scope(&page);
    scope.values = (TramaValueStore){ .get = long_get, .set = long_set };
    custom_scope = &scope;
    frame();
    Run runs[64];
    size_t count = runs_of(frame(), "textarea", runs, 64);
    assert(count > 0 && count < 40);
    assert(strcmp(runs[0].text, "x") == 0 && strcmp(runs[1].text, "0") == 0);

    // Al ir al final, se ven las últimas y el cursor está en la última.
    click(runs[0].box.x + 1.0f, runs[0].box.y + 5.0f);
    events.move_end = true;
    events.ctrl_down = true;
    frame();
    frame();
    count = runs_of(frame(), "textarea", runs, 64);
    assert(count > 0 && count < 40);
    assert(strcmp(runs[count - 1].text, "299") == 0 && runs[count - 1].caret);
    Clay_ElementData editor = Clay_GetElementData(Clay_GetElementId(CLAY_STRING("editor")));
    assert(runs[count - 1].box.y >= editor.boundingBox.y &&
           runs[count - 1].box.y + 20.0f <= editor.boundingBox.y + editor.boundingBox.height);
    custom_scope = NULL;
    frame();
}

// onkey: cada tecla (también mantenida) y lo escrito llaman al manejador.
static void test_onkey(void) {
    events.key_typed = true;
    snprintf(events.key_name, sizeof events.key_name, "Up");
    frame();
    assert(strcmp(trama_context_get(&page.context, "keys"), "1") == 0);
    snprintf(events.text_input, sizeof events.text_input, "x");
    frame();
    assert(strcmp(trama_context_get(&page.context, "keys"), "2") == 0);
    frame();   // sin teclas, nada
    assert(strcmp(trama_context_get(&page.context, "keys"), "2") == 0);
}

// El fondo de un trozo: el rectángulo que lo tiene debajo.
static bool background_under(Clay_RenderCommandArray commands, Clay_BoundingBox box, Clay_Color *color) {
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_RECTANGLE) continue;
        Clay_BoundingBox b = command->boundingBox;
        if (b.x <= box.x && b.y <= box.y && b.x + b.width >= box.x + box.width && b.width < 200.0f) {
            *color = command->renderData.rectangle.backgroundColor;
            return true;
        }
    }
    return false;
}

// Estilos y cursor de un <text ansi>: qué fuente, qué rayas y qué caja lleva
// cada trozo.
static void test_styles(void) {
    set("out", "\x1b[1mB\x1b[22;3mI\x1b[0;4mU\x1b[0;9mS\x1b[0;2mD\x1b[0mN"
               "\x1b[?8801;1h1\x1b[?8801l\x1b[?8801;2h2\x1b[?8801l\x1b[?8801;3h3\x1b[?8801l\x1b[?8801;4h4\x1b[?8801l");
    Clay_RenderCommandArray commands = frame();
    size_t texts = 0, borders = 0;   // el cuarto borde es el del <textarea>
    Clay_Color normal = { 0 }, dim = { 0 }, block = { 0 };
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
        if (c->commandType == CLAY_RENDER_COMMAND_TYPE_BORDER) {
            Clay_BorderWidth w = c->renderData.border.width;
            borders++;
            if (w.bottom && !w.left && !w.top) assert(w.bottom >= 2 && !w.right);
            else if (w.left && !w.bottom) assert(w.left >= 2 && !w.right && !w.top);
            else assert(w.left == 1 && w.right == 1 && w.top == 1 && w.bottom == 1);
        }
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) continue;
        const TramaTextRenderState *state = c->userData;
        if (!state || !state->node || strcmp(state->node->name, "text") != 0) continue;
        uint16_t style = c->renderData.text.fontId & (TRAMA_FONT_BOLD | TRAMA_FONT_ITALIC);
        char letter = c->renderData.text.stringContents.chars[0];
        assert(state->font_id == c->renderData.text.fontId);
        assert((style == TRAMA_FONT_BOLD) == (letter == 'B') && (style == TRAMA_FONT_ITALIC) == (letter == 'I'));
        assert(state->underline == (letter == 'U') && state->strike == (letter == 'S'));
        if (letter == 'N') normal = c->renderData.text.textColor;
        if (letter == 'D') dim = c->renderData.text.textColor;
        if (letter == '1') block = c->renderData.text.textColor;
        texts++;
    }
    if (texts != 10 || borders != 4) {
        fprintf(stderr, "styles: %zu texts, %zu borders\n", texts, borders);
        assert(false);
    }
    assert(!same_rgb(normal, dim) && dim.a == normal.a);
    assert(!same_rgb(normal, block));   // el bloque: la letra, del color del fondo
}

static void test_terminal(void) {
    const TramaTheme *theme = trama_theme_get();
    Run runs[16];

    // Fondo y cursor (inverso sobre una celda vacía: también se ve).
    set("out", "\x1b[41m err \x1b[0m ok\n\x1b[7m \x1b[0m");
    Clay_RenderCommandArray commands = frame();
    size_t found = runs_of(commands, "text", runs, 16);
    assert(found == 3);
    Clay_Color under;
    assert(background_under(commands, runs[0].box, &under) && same_rgb(under, theme->danger));
    assert(!background_under(commands, runs[1].box, &under));
    assert(background_under(commands, runs[2].box, &under) && runs[2].box.width >= 10.0f);
    assert(same_rgb(under, theme->text) || under.r > 100.0f);   // el texto, de fondo
    set("out", "\x1b[32mok\x1b[0m done\n\x1b[1;31mfail\x1b[0m");
    size_t count = runs_of(frame(), "text", runs, 16);
    assert(count == 3);
    assert(strcmp(runs[0].text, "ok") == 0 && same_rgb(runs[0].color, theme->success));
    assert(strcmp(runs[1].text, " done") == 0 && runs[1].box.y == runs[0].box.y);
    assert(strcmp(runs[2].text, "fail") == 0 && same_rgb(runs[2].color, theme->danger));
    assert(runs[2].box.y == runs[0].box.y + 20.0f);

    // Seleccionar todo con el ratón y copiar: sin secuencias.
    events.mouse_position = (Clay_Vector2){ runs[0].box.x + 1.0f, runs[0].box.y + 5.0f };
    events.mouse_clicked = true;
    events.mouse_pressed = true;
    events.mouse_down = true;
    frame();
    events.mouse_position = (Clay_Vector2){ runs[2].box.x + 39.0f, runs[2].box.y + 5.0f };
    events.mouse_down = true;
    frame();
    events.mouse_released = true;
    frame();
    char copied[64];
    assert(trama_ui_copy_selection(trama_page_scope(&page), copied, sizeof(copied)));
    if (strcmp(copied, "ok done\nfail") != 0) {
        fprintf(stderr, "copied \"%s\"\n", copied);
        assert(false);
    }
}

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof(error)));
    test_reader();
    test_merge();
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/ansi_test.trama", error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure, NULL));
    test_onkey();
    test_textarea();
    test_long_file();
    test_terminal();
    test_styles();
    trama_ui_destroy();
    trama_page_destroy(&page);
    puts("ansi tests passed");
    return 0;
}
