#include "theme.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    char path[64];   // propio: puede haber dos suites a la vez
    snprintf(path, sizeof path, "/tmp/trama-theme-test-%ld.conf", (long)getpid());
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
        "default", "dracula", "nord", "tokyo-night", "catppuccin-mocha", "solarized-dark",
        "light", "catppuccin-latte", "solarized-light"
    };
    assert(trama_theme_preset_count() == sizeof(preset_names) / sizeof(preset_names[0]));
    for (size_t i = 0; i < sizeof(preset_names) / sizeof(preset_names[0]); i++) {
        file = fopen(path, "w");
        assert(file);
        fprintf(file, "preset=%s\n", preset_names[i]);
        fclose(file);
        assert(trama_theme_load(path, error, sizeof(error)));
        // Cada preset: el texto se lee en sus fondos y las superficies se
        // distinguen entre sí.
        const TramaTheme *t = trama_theme_get();
        struct { const char *what; Clay_Color a, b; float minimum; } checks[] = {
            { "text/canvas", t->text, t->canvas, 4.5f },
            { "text/surface", t->text, t->surface, 4.5f },
            { "text/secondary", t->text, t->secondary, 3.0f },
            { "muted/canvas", t->muted, t->canvas, 3.0f },
            { "muted/surface", t->muted, t->surface, 3.0f },
            { "button_text/primary", t->button_text, t->primary, 3.0f },
            { "button_text/button_hover", t->button_text, t->button_hover, 3.0f },
            { "input_border/canvas", t->input_border, t->canvas, 3.0f },
            { "input_border/surface", t->input_border, t->surface, 3.0f },
            { "focus/canvas", t->input_border_focused, t->canvas, 3.0f },
            { "input_text/input_background", t->input_text, t->input_background, 4.5f },
            { "secondary/surface", t->secondary, t->surface, 1.25f },
        };
        for (size_t j = 0; j < sizeof checks / sizeof checks[0]; j++) {
            float c = trama_color_contrast(checks[j].a, checks[j].b);
            if (c < checks[j].minimum) {
                fprintf(stderr, "%s: %s = %.2f (< %.2f)\n", preset_names[i], checks[j].what, c, checks[j].minimum);
                assert(0);
            }
        }
        // Cualquier color del tema sobre cualquier otro se termina leyendo.
        const Clay_Color colors[] = { t->canvas, t->text, t->muted, t->surface, t->primary, t->secondary,
                                      t->accent, t->success, t->warning, t->danger, t->border };
        for (size_t a = 0; a < sizeof colors / sizeof colors[0]; a++) {
            for (size_t b = 0; b < sizeof colors / sizeof colors[0]; b++) {
                Clay_Color readable = trama_color_readable(colors[a], colors[b]);
                assert(trama_color_contrast(readable, colors[b]) >= TRAMA_MIN_CONTRAST);
            }
        }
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
    assert(strstr(error, "theme") != NULL || strstr(error, "Theme") != NULL);

    // Opacidad y colores con nombre.
    trama_theme_reset();
    Clay_Color color;
    assert(trama_parse_color("primary/50", &color) && color.a == 127.5f);
    assert(trama_parse_color("#ff000080", &color) && color.r == 255 && color.a == 128);
    assert(trama_parse_color("#ff0000/25", &color) && color.a == 63.75f);
    assert(trama_parse_color("white", &color) && color.g == 255);
    assert(trama_parse_color("transparent", &color) && color.a == 0);
    assert(!trama_parse_color("primary/150", &color));
    assert(!trama_parse_color("primary/", &color));

    // Legibilidad: el mismo color de fondo y de texto deja de serlo; uno
    // que ya se lee no cambia; la transparencia cuenta.
    Clay_Color same = { 189, 147, 249, 255 };
    Clay_Color fixed = trama_color_readable(same, same);
    assert(trama_color_contrast(fixed, same) >= TRAMA_READABLE_CONTRAST);
    Clay_Color white = { 255, 255, 255, 255 }, black = { 0, 0, 0, 255 };
    fixed = trama_color_readable(white, black);
    assert(fixed.r == 255 && fixed.g == 255);
    Clay_Color faint = { 255, 255, 255, 20 };   // casi transparente sobre negro
    assert(trama_color_contrast(trama_color_readable(faint, black), black) >= TRAMA_MIN_CONTRAST);
    Clay_Color yellow_bg = { 241, 250, 140, 255 }, light_text = { 248, 248, 242, 255 };
    fixed = trama_color_readable(light_text, yellow_bg);   // se oscurece
    assert(fixed.r < 200 && trama_color_contrast(fixed, yellow_bg) >= TRAMA_READABLE_CONTRAST);

    // Capas: la app pide un preset y el usuario cambia solo primary encima.
    file = fopen(path, "w");
    assert(file);
    fputs("primary=#102030\n", file);
    fclose(file);
    assert(trama_theme_load_layers("nord", path, error, sizeof(error)));
    theme = trama_theme_get();
    assert(theme->canvas.r == 46 && theme->canvas.g == 52);          // de nord
    assert(theme->primary.r == 16 && theme->primary.b == 48);         // del usuario
    assert(theme->button.r == 16 && theme->input_border_focused.b == 48);   // derivados
    // Un tema del usuario con preset gana al de la app.
    file = fopen(path, "w");
    assert(file);
    fputs("preset=light\n", file);
    fclose(file);
    assert(trama_theme_load_layers("nord", path, error, sizeof(error)));
    assert(trama_theme_get()->canvas.r == 246);
    assert(trama_theme_get()->button_text.r == 246);   // claro sobre el azul
    // Sin archivo del usuario: el de la app. Un archivo pedido que falta es error.
    assert(!trama_theme_load_layers("nord", "/tmp/trama-theme-missing.conf", error, sizeof(error)));
    assert(!trama_theme_load_layers("no-such-preset", NULL, error, sizeof(error)));

    // Recarga: si el archivo cambia, el tema cambia; si queda mal, se mantiene.
    file = fopen(path, "w");
    assert(file);
    fputs("preset=dracula\n", file);
    fclose(file);
    assert(trama_theme_load_layers(NULL, path, error, sizeof(error)));
    assert(!trama_theme_reload_if_changed());
    assert(trama_theme_get()->canvas.r == 40);
    file = fopen(path, "w");
    assert(file);
    fputs("preset=solarized-light\ncanvas=#000001\n", file);
    fclose(file);
    assert(trama_theme_reload_if_changed());
    assert(trama_theme_get()->canvas.b == 1);
    file = fopen(path, "w");
    assert(file);
    fputs("preset=nope-nope\n", file);   // otro tamaño: cuenta como cambio
    fclose(file);
    assert(!trama_theme_reload_if_changed());
    assert(trama_theme_get()->canvas.b == 1);

    assert(trama_theme_check_setting("preset", "nord"));
    assert(trama_theme_check_setting("primary", "#112233"));
    assert(trama_theme_check_setting("button_hover", "#112233"));
    assert(trama_theme_check_setting("text_size", "20"));
    assert(!trama_theme_check_setting("primary", "blue"));
    assert(!trama_theme_check_setting("nope", "#112233"));
    assert(!trama_theme_check_setting("preset", "nope"));

    remove(path);
    return 0;
}
