#ifndef TRAMA_THEME_H
#define TRAMA_THEME_H

#include "clay.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char font_path[4096];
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
bool trama_theme_load(const char *explicit_path, char *error, size_t error_size);
const TramaTheme *trama_theme_get(void);
bool trama_theme_resolve_color(const char *name, Clay_Color *color);

/** Color "#rrggbb" o "#rrggbbaa". */
bool trama_parse_hex_color(const char *text, Clay_Color *color);

/** Color hexadecimal o nombre del tema ("primary", "danger", "input"...). */
bool trama_parse_color(const char *text, Clay_Color *color);

#endif
