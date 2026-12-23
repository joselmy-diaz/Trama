// Los caracteres que la fuente no tiene se buscan en otras (font_fallback.h).
#include "app.h"
#include "renderer.h"
#include "text_render.h"
#include "theme.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Una fuente mínima: solo la tabla cmap, con «A» y U+E0A0 (formato 4) o
// U+1F600 (formato 12).
static const uint8_t FORMAT_4[] = {
    0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 'c', 'm', 'a', 'p', 0, 0, 0, 0, 0, 0, 0, 28, 0, 0, 0, 52,
    0, 0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 12,
    0, 4, 0, 40, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0,
    0, 0x41, 0xE0, 0xA0, 0xFF, 0xFF, 0, 0, 0, 0x41, 0xE0, 0xA0, 0xFF, 0xFF,
    0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0,
};
static const uint8_t FORMAT_12[] = {
    0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 'c', 'm', 'a', 'p', 0, 0, 0, 0, 0, 0, 0, 28, 0, 0, 0, 40,
    0, 0, 0, 1, 0, 3, 0, 10, 0, 0, 0, 12,
    0, 12, 0, 0, 0, 0, 0, 28, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0xF6, 0, 0, 1, 0xF6, 9, 0, 0, 0, 5,
};

static void test_map(const uint8_t *font, size_t size, uint32_t yes, uint32_t no) {
    TramaFontMap *map = trama_font_map_from(font, size);
    assert(map && trama_font_map_has(map, yes) && !trama_font_map_has(map, no));
    trama_font_map_close(map);
    // Un archivo cortado o cambiado no se lee fuera (lo mira ASan).
    for (size_t cut = 0; cut < size; cut++) {
        uint8_t *copy = malloc(cut ? cut : 1);
        assert(copy);
        memcpy(copy, font, cut);
        if ((map = trama_font_map_from(copy, cut))) {
            (void)trama_font_map_has(map, yes);
            trama_font_map_close(map);
        }
        free(copy);
        copy = malloc(size);
        assert(copy);
        memcpy(copy, font, size);
        copy[cut] = 0xFF;
        if ((map = trama_font_map_from(copy, size))) {
            (void)trama_font_map_has(map, yes);
            (void)trama_font_map_has(map, 0x10FFFF);
            trama_font_map_close(map);
        }
        free(copy);
    }
}

static float width(TramaRenderer *renderer, const char *text, uint16_t font_id) {
    Clay_StringSlice slice = { .length = (int32_t)strlen(text), .chars = text, .baseChars = text };
    Clay_TextElementConfig config = { .fontSize = 20, .fontId = font_id };
    return trama_renderer_measure_text(slice, &config, renderer).width;
}

int main(void) {
    test_map(FORMAT_4, sizeof FORMAT_4, 0xE0A0, 0xE0A1);
    test_map(FORMAT_12, sizeof FORMAT_12, 0x1F600, 0x1F60A);
    const char *text = "a\xC3\xB1\xEE\x82\xA0\xF0\x9F\x98\x80\xFF";
    const uint32_t codes[] = { 'a', 0xF1, 0xE0A0, 0x1F600, 0xFFFD };
    for (size_t i = 0; i < 5; i++) assert(trama_utf8_next(&text) == codes[i]);
    assert(!*text);

    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, trama_app_find_font(), 100, 50, 1.0f));
    // Con la monoespaciada todo ocupa una columna, lo tenga quien lo tenga.
    float cell = width(&renderer, "0", TRAMA_FONT_MONO);
    bool any = false;
    static const char *const icons[] = { "\xEE\x82\xA0", "\xEE\x82\xB0", "\xEF\x81\xBB", "\xE2\x9C\x94" };
    for (size_t i = 0; i < 4; i++) {
        char line[32];
        snprintf(line, sizeof line, "a%sb", icons[i]);
        size_t loaded = 0;
        float measured = width(&renderer, line, TRAMA_FONT_MONO);
        for (size_t f = 0; renderer.fallbacks && f < TRAMA_FONT_FALLBACK_MAX; f++) loaded += renderer.fallbacks[f].state > 0;
        if (!loaded) continue;   // este equipo no tiene fuentes con iconos
        any = true;
        assert(fabsf(measured - 3.0f * cell) < 0.6f);
        assert(width(&renderer, line, 0) > width(&renderer, "ab", 0));
    }
    // El selector de variante no ocupa.
    assert(fabsf(width(&renderer, "a\xEF\xB8\x8F", 0) - width(&renderer, "a", 0)) < 0.6f);
    trama_renderer_destroy(&renderer);
    printf("font tests passed%s\n", any ? "" : " (no icon fonts here: drawing not checked)");
    return 0;
}
