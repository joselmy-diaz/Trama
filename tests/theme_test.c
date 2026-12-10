#include "theme.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    const char *path = "/tmp/trama-theme-test.conf";
    FILE *file = fopen(path, "w");
    assert(file);
    fputs(
        "primary=#111111\n"
        "preset=dracula\n"
        "font=/tmp/test-font.ttf\n"
        "text_size=30\n"
        "button_text_size=18\n"
        "input_text_size=17\n"
        "context_header_size=14\n"
        "context_item_size=15\n"
        "inspector_title_size=16\n"
        "inspector_line_size=11\n"
        "canvas=#010203\n"
        "text=#AABBCCDD\n"
        "primary=#123456\n"
        "accent=#654321\n",
        file
    );
    fclose(file);

    char error[256] = { 0 };
    assert(trama_theme_load(path, error, sizeof(error)));
    const TramaTheme *theme = trama_theme_get();
    assert(strcmp(theme->font_path, "/tmp/test-font.ttf") == 0);
    assert(theme->default_text_size == 30.0f);
    assert(theme->button_text_size == 18.0f);
    assert(theme->input_text_size == 17.0f);
    assert(theme->context_header_size == 14.0f);
    assert(theme->context_item_size == 15.0f);
    assert(theme->inspector_title_size == 16.0f);
    assert(theme->inspector_line_size == 11.0f);
    assert(theme->canvas.r == 1 && theme->canvas.g == 2 && theme->canvas.b == 3);
    assert(theme->text.r == 170 && theme->text.g == 187 && theme->text.b == 204);
    assert(theme->text.a == 221);
    Clay_Color resolved;
    assert(trama_theme_resolve_color("primary", &resolved));
    assert(resolved.r == 18 && resolved.g == 52 && resolved.b == 86);
    assert(trama_theme_resolve_color("accent", &resolved));
    assert(resolved.r == 101 && resolved.g == 67 && resolved.b == 33);
    assert(!trama_theme_resolve_color("categoria_inexistente", &resolved));
    assert(theme->canvas.r == 1 && theme->canvas.g == 2 && theme->canvas.b == 3);
    assert(theme->surface.r == 68 && theme->surface.g == 71 && theme->surface.b == 90);

    static const char *const preset_names[] = {
        "default", "dracula", "nord", "tokyo-night", "catppuccin-mocha", "solarized-dark"
    };
    for (size_t i = 0; i < sizeof(preset_names) / sizeof(preset_names[0]); i++) {
        file = fopen(path, "w");
        assert(file);
        fprintf(file, "preset=%s\n", preset_names[i]);
        fclose(file);
        assert(trama_theme_load(path, error, sizeof(error)));
    }

    file = fopen(path, "w");
    assert(file);
    fputs("preset=unknown\n", file);
    fclose(file);
    assert(!trama_theme_load(path, error, sizeof(error)));

    file = fopen(path, "w");
    assert(file);
    fputs("text_size=300\n", file);
    fclose(file);
    assert(!trama_theme_load(path, error, sizeof(error)));
    assert(strstr(error, "Tema") != NULL || strstr(error, "tamano") != NULL ||
           strstr(error, "Tama") != NULL);

    remove(path);
    return 0;
}
