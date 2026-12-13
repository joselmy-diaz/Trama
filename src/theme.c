/* realpath() es POSIX: debe declararse antes de incluir cabeceras del sistema. */
#define _XOPEN_SOURCE 700

#include "theme.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <unistd.h>

#define COLOR_FIELD(name, field) { name, offsetof(TramaTheme, field) },
#define THEME_COLOR_FIELDS(X) \
    X("canvas", canvas) \
    X("text", text) \
    X("muted", muted) \
    X("surface", surface) \
    X("primary", primary) \
    X("secondary", secondary) \
    X("accent", accent) \
    X("success", success) \
    X("warning", warning) \
    X("danger", danger) \
    X("border", border) \
    X("input_background", input_background) \
    X("input_text", input_text) \
    X("input_placeholder", input_placeholder) \
    X("input_border", input_border) \
    X("input_border_focused", input_border_focused) \
    X("selection", selection) \
    X("separator", separator) \
    X("rect", rect) \
    X("button", button) \
    X("button_hover", button_hover) \
    X("button_pressed", button_pressed) \
    X("button_text", button_text) \
    X("scroll_track", scroll_track) \
    X("scroll_thumb", scroll_thumb) \
    X("context_background", context_background) \
    X("context_header", context_header) \
    X("context_highlight", context_highlight) \
    X("context_text", context_text) \
    X("context_text_hover", context_text_hover) \
    X("inspector_background", inspector_background) \
    X("inspector_title", inspector_title) \
    X("inspector_line", inspector_line)

typedef struct {
    const char *name;
    size_t offset;
} ThemeField;

typedef struct {
    const char *name;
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
} ThemePreset;

#define COLOR(r, g, b) { r, g, b, 255 }

static const ThemeField color_fields[] = {
    THEME_COLOR_FIELDS(COLOR_FIELD)
};

static const ThemeField size_fields[] = {
    { "text_size", offsetof(TramaTheme, default_text_size) },
    { "button_text_size", offsetof(TramaTheme, button_text_size) },
    { "input_text_size", offsetof(TramaTheme, input_text_size) },
    { "context_header_size", offsetof(TramaTheme, context_header_size) },
    { "context_item_size", offsetof(TramaTheme, context_item_size) },
    { "inspector_title_size", offsetof(TramaTheme, inspector_title_size) },
    { "inspector_line_size", offsetof(TramaTheme, inspector_line_size) }
};

static const ThemePreset presets[] = {
    { "default", COLOR(18,20,23), COLOR(240,243,247), COLOR(170,180,192),
      COLOR(32,40,51), COLOR(46,139,255), COLOR(52,65,85), COLOR(139,92,246),
      COLOR(34,197,94), COLOR(245,158,11), COLOR(239,68,68), COLOR(52,65,85) },
    { "dracula", COLOR(40,42,54), COLOR(248,248,242), COLOR(189,147,249),
      COLOR(68,71,90), COLOR(189,147,249), COLOR(68,71,90), COLOR(255,121,198),
      COLOR(80,250,123), COLOR(241,250,140), COLOR(255,85,85), COLOR(98,114,164) },
    { "nord", COLOR(46,52,64), COLOR(236,239,244), COLOR(216,222,233),
      COLOR(59,66,82), COLOR(136,192,208), COLOR(67,76,94), COLOR(129,161,193),
      COLOR(163,190,140), COLOR(235,203,139), COLOR(191,97,106), COLOR(76,86,106) },
    { "tokyo-night", COLOR(26,27,38), COLOR(192,202,245), COLOR(169,177,214),
      COLOR(36,40,59), COLOR(122,162,247), COLOR(41,46,66), COLOR(187,154,247),
      COLOR(158,206,106), COLOR(224,175,104), COLOR(247,118,142), COLOR(65,72,104) },
    { "catppuccin-mocha", COLOR(30,30,46), COLOR(205,214,244), COLOR(166,173,200),
      COLOR(49,50,68), COLOR(137,180,250), COLOR(69,71,90), COLOR(203,166,247),
      COLOR(166,227,161), COLOR(249,226,175), COLOR(243,139,168), COLOR(88,91,112) },
    { "solarized-dark", COLOR(0,43,54), COLOR(131,148,150), COLOR(147,161,161),
      COLOR(7,54,66), COLOR(38,139,210), COLOR(88,110,117), COLOR(108,113,196),
      COLOR(133,153,0), COLOR(181,137,0), COLOR(220,50,47), COLOR(88,110,117) }
};

#undef COLOR
#undef COLOR_FIELD

static TramaTheme theme;
static bool theme_initialized;

static const ThemeField *find_field(const ThemeField *fields, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(fields[i].name, name) == 0) {
            return &fields[i];
        }
    }
    return NULL;
}

static bool apply_preset(const char *name) {
    for (size_t i = 0; i < sizeof(presets) / sizeof(presets[0]); i++) {
        const ThemePreset *preset = &presets[i];
        if (strcmp(preset->name, name) != 0) {
            continue;
        }
        theme.canvas = preset->canvas;
        theme.text = preset->text;
        theme.muted = preset->muted;
        theme.surface = preset->surface;
        theme.primary = preset->primary;
        theme.secondary = preset->secondary;
        theme.accent = preset->accent;
        theme.success = preset->success;
        theme.warning = preset->warning;
        theme.danger = preset->danger;
        theme.border = preset->border;
        theme.input_background = theme.surface;
        theme.input_text = theme.text;
        theme.input_placeholder = theme.muted;
        theme.input_border = theme.border;
        theme.input_border_focused = theme.primary;
        theme.selection = (Clay_Color){ theme.primary.r, theme.primary.g, theme.primary.b, 160 };
        theme.separator = theme.border;
        theme.rect = theme.primary;
        theme.button = theme.primary;
        theme.button_hover = (Clay_Color) {
            theme.primary.r + (255.0f - theme.primary.r) * 0.12f,
            theme.primary.g + (255.0f - theme.primary.g) * 0.12f,
            theme.primary.b + (255.0f - theme.primary.b) * 0.12f,
            theme.primary.a
        };
        theme.button_pressed = (Clay_Color) {
            theme.primary.r * 0.84f,
            theme.primary.g * 0.84f,
            theme.primary.b * 0.84f,
            theme.primary.a
        };
        theme.button_text = theme.text;
        theme.scroll_track = (Clay_Color){ theme.surface.r, theme.surface.g, theme.surface.b, 180 };
        theme.scroll_thumb = theme.muted;
        theme.context_background = theme.surface;
        theme.context_header = theme.text;
        theme.context_highlight = theme.secondary;
        theme.context_text = theme.text;
        theme.context_text_hover = theme.accent;
        theme.inspector_background = (Clay_Color){ theme.surface.r, theme.surface.g, theme.surface.b, 240 };
        theme.inspector_title = theme.text;
        theme.inspector_line = theme.muted;
        return true;
    }
    return false;
}

void trama_theme_reset(void) {
    theme_initialized = true;
    theme.font_path[0] = '\0';
    apply_preset("default");
    theme.default_text_size = 24.0f;
    theme.button_text_size = 16.0f;
    theme.input_text_size = 16.0f;
    theme.context_header_size = 13.0f;
    theme.context_item_size = 13.0f;
    theme.inspector_title_size = 15.0f;
    theme.inspector_line_size = 12.0f;
}

bool trama_parse_hex_color(const char *text, Clay_Color *color) {
    if (!text || !color || text[0] != '#') return false;
    size_t length = strlen(text);
    if (length != 7 && length != 9) return false;
    // Solo dígitos hexadecimales (strtoul aceptaría "#-12345" o "#0x1234").
    unsigned long value = 0;
    for (size_t i = 1; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (!isxdigit(c)) return false;
        value = value * 16 + (unsigned long)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
    }
    if (length == 7) value = (value << 8) | 0xFF;   // sin alfa: opaco
    *color = (Clay_Color){
        (float)((value >> 24) & 0xFF),
        (float)((value >> 16) & 0xFF),
        (float)((value >> 8) & 0xFF),
        (float)(value & 0xFF)
    };
    return true;
}

bool trama_parse_color(const char *text, Clay_Color *color) {
    if (!text) return false;
    return text[0] == '#' ? trama_parse_hex_color(text, color) : trama_theme_resolve_color(text, color);
}

static bool set_key(const char *key, const char *value) {
    if (strcmp(key, "font") == 0) {
        if (!value[0] || strlen(value) >= sizeof(theme.font_path)) {
            return false;
        }
        snprintf(theme.font_path, sizeof(theme.font_path), "%s", value);
        return true;
    }
    const ThemeField *size_field = find_field(
        size_fields,
        sizeof(size_fields) / sizeof(size_fields[0]),
        key
    );
    if (size_field) {
        char *end = NULL;
        float size = strtof(value, &end);
        if (end == value || *end != '\0' || size < 1.0f || size > 256.0f) {
            return false;
        }
        *(float *)((char *)&theme + size_field->offset) = size;
        return true;
    }
    Clay_Color color;
    if (!trama_parse_hex_color(value, &color)) {
        return false;
    }
    const ThemeField *color_field = find_field(
        color_fields,
        sizeof(color_fields) / sizeof(color_fields[0]),
        key
    );
    if (!color_field) return false;
    *(Clay_Color *)((char *)&theme + color_field->offset) = color;
    return true;
}

static char *trim(char *text) {
    while (*text == ' ' || *text == '\t') text++;
    char *end = text + strlen(text);
    while (end > text && (end[-1] == ' ' || end[-1] == '\t' ||
                          end[-1] == '\r' || end[-1] == '\n')) {
        *--end = '\0';
    }
    return text;
}

static bool split_setting(char *line, char **key, char **value) {
    char *content = trim(line);
    if (!content[0] || content[0] == '#' || content[0] == ';') {
        return false;
    }
    char *equals = strchr(content, '=');
    if (!equals) {
        return false;
    }
    *equals = '\0';
    *key = trim(content);
    *value = trim(equals + 1);
    return true;
}

bool trama_theme_load(const char *explicit_path, char *error, size_t error_size) {
    trama_theme_reset();
    const char *path = explicit_path;
    char default_path[4096];
    if (!path || !path[0]) {
        path = getenv("TRAMA_THEME");
    }
    if (!path || !path[0]) {
        const char *xdg = getenv("XDG_CONFIG_HOME");
        const char *home = getenv("HOME");
        if (xdg && xdg[0]) {
            snprintf(default_path, sizeof(default_path), "%s/trama/theme.conf", xdg);
        } else if (home && home[0]) {
            snprintf(default_path, sizeof(default_path), "%s/.config/trama/theme.conf", home);
        } else {
            default_path[0] = '\0';
        }
        path = default_path[0] ? default_path : NULL;
    }
    if (!path) {
        return true;
    }
    FILE *file = fopen(path, "r");
    if (!file) {
        if (explicit_path || (getenv("TRAMA_THEME") && getenv("TRAMA_THEME")[0])) {
            if (error && error_size) {
                snprintf(error, error_size, "Could not open the theme: %s", path);
            }
            return false;
        }
        return true;
    }
    char line[256];
    char preset_name[64] = "default";
    while (fgets(line, sizeof(line), file)) {
        char *key;
        char *value;
        if (split_setting(line, &key, &value) && strcmp(key, "preset") == 0) {
            if (!value[0] || strlen(value) >= sizeof(preset_name)) {
                fclose(file);
                if (error && error_size) snprintf(error, error_size, "Invalid preset name");
                return false;
            }
            snprintf(preset_name, sizeof(preset_name), "%s", value);
        }
    }
    if (ferror(file) || !apply_preset(preset_name) || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        if (error && error_size) {
            snprintf(error, error_size, "Could not read the preset '%s'", preset_name);
        }
        return false;
    }

    unsigned line_number = 0;
    while (fgets(line, sizeof(line), file)) {
        line_number++;
        char *key;
        char *value;
        if (!split_setting(line, &key, &value)) {
            char *content = trim(line);
            if (!content[0] || content[0] == '#' || content[0] == ';') continue;
            fclose(file);
            if (error && error_size) snprintf(error, error_size, "Invalid theme on line %u", line_number);
            return false;
        }
        if (strcmp(key, "preset") == 0) continue;
        if (!set_key(key, value)) {
            fclose(file);
            if (error && error_size) {
                snprintf(error, error_size, "Invalid key, size or color on theme line %u", line_number);
            }
            return false;
        }
    }
    fclose(file);
    if (theme.font_path[0] && theme.font_path[0] != '/' &&
        strchr(theme.font_path, ':') == NULL) {
        char resolved[4096];
        const char *slash = strrchr(path, '/');
        if (slash) {
            size_t directory_length = (size_t)(slash - path);
            if (directory_length + 1 + strlen(theme.font_path) < sizeof(resolved)) {
                memcpy(resolved, path, directory_length);
                resolved[directory_length] = '/';
                snprintf(resolved + directory_length + 1,
                    sizeof(resolved) - directory_length - 1,
                    "%s",
                    theme.font_path);
            } else {
                snprintf(resolved, sizeof(resolved), "%s", theme.font_path);
            }
        } else {
            snprintf(resolved, sizeof(resolved), "%s", theme.font_path);
        }
        char absolute[4096];
        if (realpath(resolved, absolute) != NULL) {
            snprintf(theme.font_path, sizeof(theme.font_path), "%s", absolute);
        } else {
            snprintf(theme.font_path, sizeof(theme.font_path), "%s", resolved);
        }
    }
    return true;
}

const TramaTheme *trama_theme_get(void) {
    if (!theme_initialized) {
        trama_theme_reset();
    }
    return &theme;
}

bool trama_theme_resolve_color(const char *name, Clay_Color *color) {
    if (!name || !color) {
        return false;
    }
    if (strcmp(name, "input") == 0) name = "input_background";
    const ThemeField *field = find_field(
        color_fields,
        sizeof(color_fields) / sizeof(color_fields[0]),
        name
    );
    if (!field) return false;
    const TramaTheme *theme_value = trama_theme_get();
    *color = *(const Clay_Color *)((const char *)theme_value + field->offset);
    return true;
}
