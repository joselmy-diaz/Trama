#ifndef TRAMA_THEME_H
#define TRAMA_THEME_H

#include "clay.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char font_path[4096];
    char font_mono_path[4096];   // font_mono: la de font="mono" (se carga al usarla)
    char font_icons_path[4096];  // font_icons: dónde buscar lo que no tienen las demás
    char font_bold_path[4096];   // font_bold: la de bold (si no, la negrita de `font`)
    Clay_Color canvas;
    Clay_Color text;
    Clay_Color muted;
    Clay_Color surface;
    Clay_Color primary;
    Clay_Color secondary;
    Clay_Color accent;
    Clay_Color success;
    Clay_Color warning;
    Clay_Color danger;
    Clay_Color border;
    Clay_Color input_background;
    Clay_Color input_text;
    Clay_Color input_placeholder;
    Clay_Color input_border;
    Clay_Color input_border_focused;
    Clay_Color selection;
    Clay_Color separator;
    Clay_Color rect;
    Clay_Color button;
    Clay_Color button_hover;
    Clay_Color button_pressed;
    Clay_Color button_text;
    Clay_Color scroll_track;
    Clay_Color scroll_thumb;
    Clay_Color context_background;
    Clay_Color context_header;
    Clay_Color context_highlight;
    Clay_Color context_text;
    Clay_Color context_text_hover;
    Clay_Color inspector_background;
    Clay_Color inspector_title;
    Clay_Color inspector_line;
    float default_text_size;
    float button_text_size;
    float input_text_size;
    float context_header_size;
    float context_item_size;
    float inspector_title_size;
    float inspector_line_size;
} TramaTheme;

void trama_theme_reset(void);
/**
 * Carga el tema por capas: el de por defecto, el de la app (nombre de un
 * preset o archivo; NULL: ninguno) y encima el del usuario: `user_theme`,
 * si no TRAMA_THEME, si no ~/.config/trama/theme.conf (si existe).
 */
bool trama_theme_load_layers(const char *app_theme, const char *user_theme, char *error, size_t error_size);
/** trama_theme_load_layers(NULL, explicit_path, ...): el tema que pide el usuario. */
bool trama_theme_load(const char *explicit_path, char *error, size_t error_size);
/** Si el archivo del usuario cambió, vuelve a cargar las capas. true si cambió el tema. */
bool trama_theme_reload_if_changed(void);
/** Ruta de ~/.config/trama/theme.conf (con XDG_CONFIG_HOME). */
bool trama_theme_user_path(char *out, size_t size);
size_t trama_theme_preset_count(void);
const char *trama_theme_preset_name(size_t index);
/** ¿La línea `key = value` vale en un theme.conf? (preset, colores, tamaños, font) */
bool trama_theme_check_setting(const char *key, const char *value);
const TramaTheme *trama_theme_get(void);
bool trama_theme_resolve_color(const char *name, Clay_Color *color);

/**
 * Legibilidad: un texto con menos contraste que TRAMA_MIN_CONTRAST con su
 * fondo se aclara u oscurece (conservando el tono) hasta
 * TRAMA_READABLE_CONTRAST. Lo usan la ventana y TramaWeb para todo texto.
 */
#define TRAMA_MIN_CONTRAST 3.0f
#define TRAMA_READABLE_CONTRAST 4.5f
/** Contraste WCAG entre dos colores (1 a 21). */
float trama_color_contrast(Clay_Color a, Clay_Color b);
/** Aclara (amount > 0) u oscurece (amount < 0) un color. */
Clay_Color trama_color_adjust(Clay_Color color, float amount);
/** `top` (con su transparencia) pintado sobre `bottom`: un color opaco. */
Clay_Color trama_color_over(Clay_Color top, Clay_Color bottom);
/** `text`, o uno parecido que se lea sobre `background`. */
Clay_Color trama_color_readable(Clay_Color text, Clay_Color background);

/** Color "#rrggbb" o "#rrggbbaa". */
bool trama_parse_hex_color(const char *text, Clay_Color *color);

/** Color hexadecimal o del tema ("primary", "white"...), con opacidad opcional ("primary/50"). */
bool trama_parse_color(const char *text, Clay_Color *color);

/** Sombra de una caja (shadow="md"): hacia abajo `offset_y`, difuminada
 *  `blur` (como en CSS: unas dos sigmas), `spread` (negativo: más pequeña que
 *  la caja) y su opacidad sobre negro (o sobre shadow-color). */
typedef struct {
    float offset_y, blur, spread;
    float alpha;   // de 0 a 1
} TramaShadow;
/** Las de Tailwind (sm, base, md, lg, xl, 2xl) y none (sin sombra), algo más
 *  marcadas para que se vean también en los temas oscuros. */
bool trama_shadow_preset(const char *name, TramaShadow *shadow);
/** Color de la sombra: shadow-color si está (con su alfa), si no negro con
 *  la opacidad de la sombra. */
Clay_Color trama_shadow_color(const TramaShadow *shadow, const char *color_text);

#endif
