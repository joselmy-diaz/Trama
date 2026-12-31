// Texto en celdas (la fuente de ancho fijo): lo que mide cada carácter, que las
// cajas y los bloques (U+2500 a U+259F) se tocan de una celda a otra, y que las
// letras ya dibujadas (glyph_layer.h) salen como las figuras y por zonas igual
// que enteras.

#include "app.h"
#include "../src/box_glyphs.h"
#include "../src/cell_width.h"
#include "font_fallback.h"
#include "renderer.h"
#include "text_render.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH 240
#define HEIGHT 160

static const Clay_Color white = { 255, 255, 255, 255 };

static Clay_Dimensions measure(TramaRenderer *renderer, const char *text, uint16_t size, uint16_t font_id) {
    Clay_StringSlice slice = { .length = (int32_t)strlen(text), .chars = text, .baseChars = text };
    Clay_TextElementConfig config = { .fontSize = size, .fontId = font_id };
    return trama_renderer_measure_text(slice, &config, renderer);
}

static void test_widths(TramaRenderer *renderer) {
    static const struct { const char *text; int cells; } texts[] = {
        { "hello", 5 }, { "iiiii", 5 }, { "a b  c", 6 }, { "\t", 1 },
        { "ñáé", 3 }, { "│─█░", 4 }, { "日本", 4 }, { "a日b", 4 }, { "🚀", 2 },
        { "e\u0301", 1 }, { "n\u0303o\u0308", 2 }, { "→", 1 }, { "\u200B", 0 },
    };
    for (uint16_t size = 9; size <= 32; size++) {
        float cell = measure(renderer, "0", size, TRAMA_FONT_MONO).width;
        float height = measure(renderer, "0", size, TRAMA_FONT_MONO).height;
        for (uint16_t style = 0; style < TRAMA_FONT_COUNT; style++) {
            if (!(style & TRAMA_FONT_MONO)) continue;
            for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
                Clay_Dimensions got = measure(renderer, texts[i].text, size, style);
                if (fabsf(got.width - cell * (float)texts[i].cells) > 0.01f || got.height != height) {
                    fprintf(stderr, "\"%s\" style %u size %u: %.3f x %.3f, cell %.3f x %.3f\n", texts[i].text, style,
                            size, (double)got.width, (double)got.height, (double)cell, (double)height);
                    assert(false);
                }
            }
        }
    }
    // Una línea larga no acumula error: columnas por el avance.
    char line[201];
    memset(line, 'm', 200);
    line[200] = '\0';
    float cell = measure(renderer, "0", 13, TRAMA_FONT_MONO).width;
    assert(fabsf(measure(renderer, line, 13, TRAMA_FONT_MONO).width - 200.0f * cell) < 0.05f);
}

// Los textos de un frame, uno por fila.
typedef struct {
    Clay_RenderCommand commands[8];
    TramaTextRenderState states[8];
    int32_t count;
} Rows;

static float add_row(Rows *rows, TramaRenderer *renderer, const char *text, float x, float y, uint16_t size,
                     uint16_t font_id) {
    Clay_Dimensions box = measure(renderer, text, size, font_id);
    int32_t i = rows->count++;
    assert(i < 8);
    rows->states[i] = (TramaTextRenderState){ .source_text = text, .source_length = strlen(text), .font_size = size,
                                              .font_id = font_id };
    Clay_RenderCommand *command = &rows->commands[i];
    *command = (Clay_RenderCommand){ .commandType = CLAY_RENDER_COMMAND_TYPE_TEXT, .id = (uint32_t)i + 1 };
    command->boundingBox = (Clay_BoundingBox){ x, y, box.width, box.height };
    command->userData = &rows->states[i];
    command->renderData.text = (Clay_TextRenderData){
        .stringContents = { .length = (int32_t)strlen(text), .chars = text, .baseChars = text },
        .textColor = white, .fontId = font_id, .fontSize = size,
    };
    return y + box.height;
}

static void draw(TramaRenderer *renderer, Rows *rows) {
    Clay_RenderCommandArray commands = { .capacity = 8, .length = rows->count, .internalArray = rows->commands };
    assert(trama_renderer_draw(renderer, commands, NULL));
}

static int level(const TramaRenderer *renderer, int x, int y) {
    assert(x >= 0 && y >= 0 && x < renderer->pixel_width && y < renderer->pixel_height);
    return (int)(renderer->pixels[(size_t)y * (size_t)renderer->pixel_width + (size_t)x] >> 8 & 0xFF);
}

static void write_code(uint32_t code, char *out) {   // solo de tres bytes
    out[0] = (char)(0xE0 | code >> 12);
    out[1] = (char)(0x80 | (code >> 6 & 0x3F));
    out[2] = (char)(0x80 | (code & 0x3F));
}

// ¿Hay tinta en el rectángulo, y en todas sus filas o columnas?
static bool every_row(const TramaRenderer *r, int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; y++) {
        int most = 0;
        for (int x = x0; x < x1; x++) if (level(r, x, y) > most) most = level(r, x, y);
        if (most < 230) return false;
    }
    return true;
}

static bool every_column(const TramaRenderer *r, int x0, int y0, int x1, int y1) {
    for (int x = x0; x < x1; x++) {
        int most = 0;
        for (int y = y0; y < y1; y++) if (level(r, x, y) > most) most = level(r, x, y);
        if (most < 230) return false;
    }
    return true;
}

static void test_boxes(TramaRenderer *renderer, uint16_t size, float x) {
    float s = renderer->scale, cell = measure(renderer, "0", size, TRAMA_FONT_MONO).width;
    static const char *const down[] = { "│││", "┃┃┃", "║║║", "███", "▌▌▌", "▐▐▐" };
    for (size_t i = 0; i < sizeof down / sizeof down[0]; i++) {
        Rows rows = { 0 };
        float y = 7.3f, top = y;
        for (int row = 0; row < 4; row++) y = add_row(&rows, renderer, down[i], x, y, size, TRAMA_FONT_MONO);
        draw(renderer, &rows);
        int x0 = (int)ceilf(x * s), x1 = (int)floorf((x + cell) * s);
        if (!every_row(renderer, x0, (int)ceilf(top * s), x1, (int)floorf(y * s))) {
            fprintf(stderr, "%s: cut between rows (size %u, scale %.2f, x %.2f)\n", down[i], size, (double)s, (double)x);
            assert(false);
        }
    }
    static const char *const across[] = { "────────", "━━━━━━━━", "════════", "████████", "▄▄▄▄▄▄▄▄", "▀▀▀▀▀▀▀▀", "┼┼┬┴├┤┼┼" };
    for (size_t i = 0; i < sizeof across / sizeof across[0]; i++) {
        Rows rows = { 0 };
        float y = add_row(&rows, renderer, across[i], x, 9.7f, size, TRAMA_FONT_MONO);
        draw(renderer, &rows);
        int x0 = (int)ceilf(x * s), x1 = (int)floorf((x + 8.0f * cell) * s);
        bool joined = i < 6 ? every_column(renderer, x0, (int)ceilf(9.7f * s), x1, (int)floorf(y * s))
                            // ├ y ┤ no llegan a los dos lados: solo el principio y el final.
                            : every_column(renderer, x0, (int)ceilf(9.7f * s), (int)floorf((x + 4.0f * cell) * s),
                                           (int)floorf(y * s));
        if (!joined) {
            fprintf(stderr, "%s: cut between columns (size %u, scale %.2f, x %.2f)\n", across[i], size, (double)s,
                    (double)x);
            assert(false);
        }
    }
    // El bloque entero llena la celda por completo, sin bordes a medias.
    Rows rows = { 0 };
    float y = add_row(&rows, renderer, "██", x, 5.4f, size, TRAMA_FONT_MONO);
    y = add_row(&rows, renderer, "██", x, y, size, TRAMA_FONT_MONO);
    draw(renderer, &rows);
    for (int py = (int)ceilf(5.4f * s); py < (int)floorf(y * s); py++) {
        for (int px = (int)ceilf(x * s); px < (int)floorf((x + 2.0f * cell) * s); px++) assert(level(renderer, px, py) == 255);
    }
}

// Todas las cajas y los bloques dibujan algo, y nada se sale de su celda.
static void test_every_box(TramaRenderer *renderer) {
    float s = renderer->scale;
    for (uint32_t code = 0x2500; code <= 0x259F; code++) {
        assert(box_glyph(code) && cell_width(code) == 1);
        char text[4] = "";
        write_code(code, text);
        Rows rows = { 0 };
        float cell = measure(renderer, text, 16, TRAMA_FONT_MONO).width;
        float bottom = add_row(&rows, renderer, text, 40.0f, 40.0f, 16, TRAMA_FONT_MONO);
        draw(renderer, &rows);
        int base = level(renderer, 2, 2);
        size_t inside = 0, outside = 0;
        for (int y = 0; y < renderer->pixel_height; y++) {
            for (int x = 0; x < renderer->pixel_width; x++) {
                if (abs(level(renderer, x, y) - base) < 12) continue;
                bool in = (float)x >= 40.0f * s - 1.5f && (float)x < (40.0f + cell) * s + 1.5f &&
                    (float)y >= 40.0f * s - 1.5f && (float)y < bottom * s + 1.5f;
                *(in ? &inside : &outside) += 1;
            }
        }
        if (!inside || outside) {
            fprintf(stderr, "U+%04X: %zu pixels inside, %zu outside\n", code, inside, outside);
            assert(false);
        }
    }
    assert(!box_glyph(0x24FF) && !box_glyph(0x25A0));
}

static void fill_page(Rows *rows, TramaRenderer *renderer, const char *second) {
    static const char *const text[] = { "The quick brown fox", NULL, "┌──┬──┐ ░▒▓ ▀▄█", "é e\u0301 ñ 日本 → end" };
    float y = 4.0f;
    for (size_t i = 0; i < 4; i++) {
        y = add_row(rows, renderer, text[i] ? text[i] : second, 6.4f, y, 16,
                    (uint16_t)(TRAMA_FONT_MONO | (i == 1 ? TRAMA_FONT_BOLD : 0)));
    }
    rows->states[1].underline = rows->states[1].strike = true;
    rows->states[0].selectable = true;
    rows->states[0].selection_start = 4;
    rows->states[0].selection_end = 9;
}

// Las letras ya dibujadas salen como las figuras: cambia, como mucho, el
// suavizado (caen en cuartos de píxel).
static void test_layer(const char *font, float scale) {
    TramaRenderer layer, shapes, zones;
    assert(trama_renderer_initialize(&layer, font, WIDTH, HEIGHT, scale));
    assert(trama_renderer_initialize(&shapes, font, WIDTH, HEIGHT, scale));
    assert(trama_renderer_initialize(&zones, font, WIDTH, HEIGHT, scale));
    struct GlyphLayer *unused = shapes.glyphs;
    shapes.glyphs = NULL;
    zones.partial = true;
    size_t count = (size_t)layer.pixel_width * (size_t)layer.pixel_height;
    static const char *const seconds[] = { "bold line", "bold other", "", "last \u2502 one" };
    for (size_t i = 0; i < 4; i++) {
        Rows rows = { 0 };
        fill_page(&rows, &layer, seconds[i]);
        draw(&layer, &rows);
        draw(&shapes, &rows);
        draw(&zones, &rows);
        if (i > 0) assert(zones.changed.height > 0 && zones.changed.height < zones.pixel_height / 2);
        double ink = 0, different = 0;
        for (size_t p = 0; p < count; p++) {
            int a = (int)(layer.pixels[p] >> 8 & 0xFF), b = (int)(shapes.pixels[p] >> 8 & 0xFF);
            ink += b;
            different += abs(a - b);
            // Por zonas, igual que entero.
            int c = (int)(zones.pixels[p] >> 8 & 0xFF);
            if (abs(a - c) > 1) {
                fprintf(stderr, "frame %zu, pixel (%zu, %zu): %d whole, %d by zones\n", i,
                        p % (size_t)layer.pixel_width, p / (size_t)layer.pixel_width, a, c);
                assert(false);
            }
        }
        if (different > ink * 0.06) {
            fprintf(stderr, "scale %.2f: %.1f%% of the ink is different\n", (double)scale, 100.0 * different / ink);
            assert(false);
        }
    }
    shapes.glyphs = unused;
    trama_renderer_destroy(&layer);
    trama_renderer_destroy(&shapes);
    trama_renderer_destroy(&zones);
}

int main(void) {
    const char *font = trama_app_find_font();
    TramaRenderer renderer;
    if (!font || !trama_renderer_initialize(&renderer, font, WIDTH, HEIGHT, 1.0f)) {
        puts("grid text tests skipped: no font (set TRAMA_FONT)");
        return 0;
    }
    float narrow = measure(&renderer, "i", 16, TRAMA_FONT_MONO).width, wide = measure(&renderer, "W", 16, TRAMA_FONT_MONO).width;
    if (fabsf(narrow - wide) > 0.01f || !(renderer.fonts[TRAMA_FONT_MONO - 1].advance > 0.0f)) {
        puts("grid text tests skipped: no fixed-width font (set TRAMA_FONT_MONO)");
        trama_renderer_destroy(&renderer);
        return 0;
    }
    test_widths(&renderer);
    test_every_box(&renderer);
    trama_renderer_destroy(&renderer);
    static const float scales[] = { 1.0f, 1.25f, 1.5f, 2.0f };
    for (size_t i = 0; i < 4; i++) {
        assert(trama_renderer_initialize(&renderer, font, WIDTH, HEIGHT, scales[i]));
        for (uint16_t size = 10; size <= 22; size = (uint16_t)(size + 3)) {
            test_boxes(&renderer, size, 5.0f);
            test_boxes(&renderer, size, 8.37f);
        }
        trama_renderer_destroy(&renderer);
        test_layer(font, scales[i]);
    }
    puts("grid text tests passed");
    return 0;
}
