// El foco con el tabulador se ve: el anillo del botón va por fuera y se lee en
// todos los temas, los <scroll> se desplazan hasta lo que lo tiene, y la barra
// de un <scroll> queda debajo de lo que va encima (un modal).

#include "app.h"
#include "page.h"
#include "renderer.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define WIDTH 400
#define HEIGHT 400

static TramaPage page;
static TramaRenderer renderer;
static TramaEventState events;

static void frame(void) {
    char error[256] = { 0 };
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(WIDTH, HEIGHT);
    if (!trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    assert(trama_renderer_draw(&renderer, trama_ui_end_frame(1.0f / 60.0f), NULL));
    events = (TramaEventState){ .mouse_position = { -1.0f, -1.0f } };
}

static void tab(bool backwards) {
    events.tab = true;
    events.shift_down = backwards;
    frame();
    frame();   // el desplazamiento se ve en el siguiente
}

static Clay_BoundingBox box_of(const char *id) {
    Clay_String text = { .length = (int32_t)strlen(id), .chars = id };
    Clay_ElementData data = Clay_GetElementData(Clay_GetElementId(text));
    assert(data.found);
    return data.boundingBox;
}

static Clay_Color pixel(float x, float y) {
    int px = (int)(x * renderer.scale), py = (int)(y * renderer.scale);
    assert(px >= 0 && py >= 0 && px < renderer.pixel_width && py < renderer.pixel_height);
    uint32_t p = renderer.pixels[(size_t)py * (size_t)renderer.pixel_width + (size_t)px];
    return (Clay_Color){ (float)(p >> 16 & 0xFF), (float)(p >> 8 & 0xFF), (float)(p & 0xFF), 255.0f };
}

static bool close_to(Clay_Color a, Clay_Color b) {
    return fabsf(a.r - b.r) <= 3.0f && fabsf(a.g - b.g) <= 3.0f && fabsf(a.b - b.b) <= 3.0f;
}

static bool inside(const char *id, const char *view_id) {
    Clay_BoundingBox box = box_of(id), view = box_of(view_id);
    return box.y >= view.y && box.y + box.height <= view.y + view.height;
}

// ¿Hay anillo de `width` px alrededor? Se mira encima, en el medio.
static bool ringed(const char *id, float width) {
    TramaFocusRing ring;
    Clay_BoundingBox box = box_of(id);
    return trama_ui_focus_ring(&ring) && ring.width == width && memcmp(&ring.box, &box, sizeof box) == 0 &&
           close_to(pixel(box.x + box.width / 2.0f, box.y - 2.0f - width / 2.0f), ring.color);
}

static void key(const char *name) {
    events.key_pressed = events.key_typed = true;
    events.newline = strcmp(name, "Return") == 0;
    snprintf(events.key_name, sizeof events.key_name, "%s", name);
    frame();
    frame();
    frame();
}

static const char *value(const char *name) { return trama_context_get(&page.context, name); }

static void open_page(const char *file) {
    char error[256] = { 0 };
    char path[512];
    snprintf(path, sizeof path, "%s/%s", TRAMA_TEST_DIR, file);
    if (!trama_page_load(&page, path, error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    assert(trama_renderer_initialize(&renderer, trama_app_find_font(), WIDTH, HEIGHT, 1.0f));
    assert(trama_ui_initialize(WIDTH, HEIGHT, trama_renderer_measure_text, &renderer));
    events = (TramaEventState){ .mouse_position = { -1.0f, -1.0f } };
    frame();
}

static void close_page(void) {
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

// Lo que tiene onClick también se pulsa con el teclado; disabled: y focus:ring-*.
static void check_controls(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("modal_test.trama");
    const TramaTheme *theme = trama_theme_get();
    Clay_BoundingBox off = box_of("off");
    assert(close_to(pixel(off.x + 80.0f, off.y + 5.0f), theme->danger));   // sin la media tinta
    tab(false);
    assert(ringed("opener", 2.0f));
    tab(false);
    assert(ringed("card", 2.0f));
    key("Return");
    assert(strcmp(value("n"), "1") == 0);
    tab(false);   // el fondo vacío (backdrop) no recibe el foco
    assert(ringed("link", 2.0f));
    key("Return");
    assert(strcmp(value("n"), "2") == 0);
    tab(false);   // un campo con border-0 y su anillo, por fuera de su recorte
    assert(ringed("field", 4.0f));
    TramaFocusRing ring;
    assert(trama_ui_focus_ring(&ring) && close_to(ring.color, theme->accent));
    tab(false);   // "off" se salta; focus:ring-0: sin anillo
    assert(!trama_ui_focus_ring(&ring));
    tab(false);
    assert(ringed("opener", 2.0f));
    close_page();
}

// Con transparent, lo que no se pinta queda sin fondo; sin ella, el del tema.
static void check_transparent(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("modal_test.trama");
    assert(renderer.pixels[0] >> 24 == 255);
    MarkupNode *root = page.document.root;
    for (size_t i = 0; i < root->attribute_count; i++) {
        if (strcmp(root->attributes[i].name, "background") == 0) {
            root->attributes[i].value = "canvas/60";
        }
    }
    renderer.transparent = renderer.redraw_all = true;
    frame();
    assert(renderer.pixels[0] >> 24 == 153);
    close_page();
}

// <text> mide lo que su texto, o lo que digan width y height.
static void check_text_box(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("text_box_test.trama");
    Clay_BoundingBox parent = box_of("parent"), fit = box_of("fit"), full = box_of("full");
    assert(fit.width < 100.0f && fit.height < 40.0f);
    assert(full.width == parent.width && full.y + full.height == parent.y + parent.height);
    assert(box_of("wide").width == parent.width && box_of("wide").height == fit.height);
    close_page();
}

// Las letras pequeñas se apoyan en un píxel entero, caiga donde caiga su
// caja: la fila de abajo de unas «z» es de color lleno y la siguiente, fondo.
static void check_crisp_text(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("crisp_text_test.trama");
    static const char *const ids[] = { "t12", "t14", "t15", "t16", "t18" };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        Clay_BoundingBox box = box_of(ids[i]);
        float rows[64] = { 0 }, most = 0.0f;
        int count = (int)box.height + 2, last = 0;
        assert(count < 64);
        for (int y = 0; y < count; y++) {
            const uint32_t *line = renderer.pixels + ((int)box.y + y) * renderer.pixel_width;
            for (int x = (int)box.x; x < (int)(box.x + box.width); x++) {
                rows[y] += (float)(line[x] & 0xFF) - (float)(renderer.pixels[0] & 0xFF);
            }
            if (rows[y] > most) most = rows[y];
        }
        for (int y = 0; y < count; y++) if (rows[y] > most * 0.05f) last = y;
        if (rows[last] < most * 0.7f) fprintf(stderr, "%s: last row %.2f\n", ids[i], rows[last] / most);
        assert(rows[last] >= most * 0.7f);
    }
    close_page();
}

// Un borde de 1 px centrado (a mitad de píxel) es una columna de su color, con
// el fondo tal cual a los lados; también con una pantalla a escala 1,25.
static void check_crisp_boxes(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("crisp_text_test.trama");
    const TramaTheme *theme = trama_theme_get();
    static const float scales[] = { 1.0f, 1.25f, 2.0f };
    for (size_t s = 0; s < 3; s++) {
        assert(trama_renderer_resize(&renderer, WIDTH, HEIGHT, scales[s]));
        frame();
        static const char *const ids[] = { "square", "round" };
        for (size_t i = 0; i < 2; i++) {
            Clay_BoundingBox box = box_of(ids[i]);
            int y = (int)((box.y + box.height / 2.0f) * scales[s]);
            const uint32_t *line = renderer.pixels + y * renderer.pixel_width;
            int full = 0, other = 0;
            for (int x = (int)(box.x * scales[s]) - 3; x < (int)((box.x + box.width) * scales[s]) + 3; x++) {
                Clay_Color c = { (float)(line[x] >> 16 & 0xFF), (float)(line[x] >> 8 & 0xFF), (float)(line[x] & 0xFF), 255 };
                if (close_to(c, theme->primary)) full++;
                else if (!close_to(c, theme->canvas)) other++;
            }
            if (other) fprintf(stderr, "%s at %.2f: %d full, %d faded\n", ids[i], scales[s], full, other);
            assert(other == 0 && full == (scales[s] == 2.0f ? 4 : 2));
        }
    }
    close_page();
}

// El texto de un botón o un campo bajo queda en el medio, sin cortarse.
static void check_low_controls(void) {
    char error[256] = { 0 };
    assert(trama_theme_load("default", error, sizeof error));
    open_page("crisp_text_test.trama");
    static const char *const ids[] = { "low-button", "low-input" };
    for (size_t i = 0; i < 2; i++) {
        Clay_BoundingBox box = box_of(ids[i]);
        int first = -1, last = -1;
        uint32_t paper = renderer.pixels[(int)(box.y + 3) * renderer.pixel_width + (int)(box.x + 40)];
        for (int y = (int)box.y + 2; y < (int)(box.y + box.height) - 2; y++) {
            for (int x = (int)box.x + 10; x < (int)box.x + 40; x++) {
                if (renderer.pixels[y * renderer.pixel_width + x] == paper) continue;
                if (first < 0) first = y;
                last = y;
            }
        }
        int above = first - (int)box.y, below = (int)(box.y + box.height) - 1 - last;
        if (above < 3 || below < 3 || abs(above - below) > 3) fprintf(stderr, "%s: %d above, %d below\n", ids[i], above, below);
        assert(above >= 3 && below >= 3 && abs(above - below) <= 3);
    }
    close_page();
}

static void check(const char *preset, float scale) {
    char error[256] = { 0 };
    assert(trama_theme_load(preset, error, sizeof error));
    const TramaTheme *theme = trama_theme_get();
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/focus_test.trama", error, sizeof error));
    assert(trama_renderer_initialize(&renderer, trama_app_find_font(), WIDTH, HEIGHT, scale));
    assert(trama_ui_initialize(WIDTH, HEIGHT, trama_renderer_measure_text, &renderer));
    events = (TramaEventState){ .mouse_position = { -1.0f, -1.0f } };
    frame();
    frame();

    // Sin foco no hay anillo; con él, 2 px separados otros 2 del botón.
    Clay_BoundingBox plain = box_of("plain");
    float middle = plain.x + plain.width / 2.0f;
    assert(close_to(pixel(middle, plain.y - 3.0f), theme->canvas));
    tab(false);
    Clay_Color ring = pixel(middle, plain.y - 3.0f);
    assert(trama_color_contrast(ring, theme->canvas) >= 3.0f);
    assert(close_to(pixel(middle, plain.y - 1.0f), theme->canvas));
    assert(close_to(pixel(middle, plain.y + 3.0f), theme->button));   // el botón no cambia

    // focus:border-* manda: su borde, por dentro, y sin anillo. El de antes se borra.
    tab(false);
    Clay_BoundingBox own = box_of("own");
    middle = own.x + own.width / 2.0f;
    assert(close_to(pixel(middle, plain.y - 3.0f), theme->canvas));
    assert(close_to(pixel(middle, own.y + 2.0f), theme->warning));
    assert(close_to(pixel(middle, own.y - 3.0f), theme->canvas));

    // Los dos <scroll>, el de dentro y el de fuera, siguen al foco.
    static const char *const ids[] = { "one", "two", "three", "four" };
    for (size_t i = 0; i < 4; i++) {
        tab(false);
        assert(inside(ids[i], "inner") && inside(ids[i], "outer"));
    }
    for (size_t i = 4; i-- > 1;) {
        tab(true);
        assert(inside(ids[i - 1], "inner") && inside(ids[i - 1], "outer"));
    }

    // La barra de fuera pasa por debajo del modal, que la tapa por la mitad.
    TramaScrollbarInfo bars[4];
    size_t count = trama_ui_get_scrollbar_info(bars, 4);
    assert(count == 2);
    Clay_BoundingBox track = bars[0].track, modal = box_of("modal");
    assert(track.x > modal.x && track.y < modal.y + modal.height && track.y + track.height > modal.y + modal.height);
    Clay_Color magenta = { 255, 0, 255, 255 };
    for (float y = modal.y + 1.0f; y < modal.y + modal.height - 1.0f; y += 1.0f) {
        assert(close_to(pixel(track.x + 3.0f, y), magenta));
    }
    assert(!close_to(pixel(track.x + 3.0f, modal.y + modal.height + 4.0f), magenta));
    // Y a través de él no se coge.
    events.mouse_position = (Clay_Vector2){ track.x + 3.0f, modal.y + modal.height - 5.0f };
    events.mouse_clicked = events.mouse_down = true;
    Clay_SetPointerState(events.mouse_position, true);
    assert(!trama_ui_handle_scrollbar_input(&events));
    events.mouse_position.y = modal.y + modal.height + 5.0f;
    Clay_SetPointerState(events.mouse_position, true);
    assert(trama_ui_handle_scrollbar_input(&events));

    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

int main(void) {
    if (!trama_app_find_font()) {
        puts("focus tests skipped: no font (set TRAMA_FONT)");
        return 0;
    }
    for (size_t i = 0; i < trama_theme_preset_count(); i++) {
        check(trama_theme_preset_name(i), 1.0f);
        check(trama_theme_preset_name(i), 2.0f);
    }
    check_controls();
    check_transparent();
    check_text_box();
    check_crisp_text();
    check_crisp_boxes();
    check_low_controls();
    puts("focus tests passed");
    return 0;
}
