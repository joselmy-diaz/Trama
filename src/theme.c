/* realpath() es POSIX: debe declararse antes de incluir cabeceras del sistema. */
#define _XOPEN_SOURCE 700

#include "theme.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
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
      COLOR(68,71,90), COLOR(189,147,249), COLOR(90,95,125), COLOR(255,121,198),
      COLOR(80,250,123), COLOR(241,250,140), COLOR(255,85,85), COLOR(98,114,164) },
    { "nord", COLOR(46,52,64), COLOR(236,239,244), COLOR(216,222,233),
      COLOR(59,66,82), COLOR(136,192,208), COLOR(76,86,106), COLOR(129,161,193),
      COLOR(163,190,140), COLOR(235,203,139), COLOR(191,97,106), COLOR(76,86,106) },
    { "tokyo-night", COLOR(26,27,38), COLOR(192,202,245), COLOR(169,177,214),
      COLOR(36,40,59), COLOR(122,162,247), COLOR(54,60,90), COLOR(187,154,247),
      COLOR(158,206,106), COLOR(224,175,104), COLOR(247,118,142), COLOR(65,72,104) },
    { "catppuccin-mocha", COLOR(30,30,46), COLOR(205,214,244), COLOR(166,173,200),
      COLOR(49,50,68), COLOR(137,180,250), COLOR(69,71,90), COLOR(203,166,247),
      COLOR(166,227,161), COLOR(249,226,175), COLOR(243,139,168), COLOR(88,91,112) },
    { "solarized-dark", COLOR(0,43,54), COLOR(147,161,161), COLOR(131,148,150),
      COLOR(7,54,66), COLOR(38,139,210), COLOR(24,80,96), COLOR(108,113,196),
      COLOR(133,153,0), COLOR(181,137,0), COLOR(220,50,47), COLOR(88,110,117) },
    // Claros
    { "light", COLOR(246,247,249), COLOR(24,28,34), COLOR(100,110,124),
      COLOR(255,255,255), COLOR(37,99,235), COLOR(221,227,236), COLOR(124,58,237),
      COLOR(22,163,74), COLOR(217,119,6), COLOR(220,38,38), COLOR(214,219,227) },
    { "catppuccin-latte", COLOR(239,241,245), COLOR(76,79,105), COLOR(92,95,119),
      COLOR(230,233,239), COLOR(30,102,245), COLOR(204,208,218), COLOR(136,57,239),
      COLOR(64,160,43), COLOR(223,142,29), COLOR(210,15,57), COLOR(188,192,204) },
    { "solarized-light", COLOR(253,246,227), COLOR(59,80,88), COLOR(101,123,131),
      COLOR(238,232,213), COLOR(38,139,210), COLOR(215,205,175), COLOR(108,113,196),
      COLOR(133,153,0), COLOR(181,137,0), COLOR(220,50,47), COLOR(147,161,161) }
};

#define PRESET_COUNT (sizeof(presets) / sizeof(presets[0]))
// Los 11 primeros campos de color son la base; el resto se deriva de ellos.
#define BASE_COLOR_COUNT 11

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

static void derive_colors(void);

static bool apply_preset(const char *name) {
    for (size_t i = 0; i < PRESET_COUNT; i++) {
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
        derive_colors();
        return true;
    }
    return false;
}

// El texto de los botones: el claro o el oscuro del tema (text o canvas), el
// que más se lea sobre su color.
static Clay_Color button_text_on(Clay_Color button) {
    return trama_color_contrast(theme.text, button) >= trama_color_contrast(theme.canvas, button)
        ? theme.text : theme.canvas;
}

// Colores que salen de la base (botones, campos, menú...).
static void derive_colors(void) {
    {
        theme.input_background = theme.surface;
        theme.input_text = theme.text;
        theme.input_placeholder = theme.muted;
        // border es para separar cajas y puede ser tenue; el de un campo dice
        // dónde se escribe: 3:1 con lo que tiene dentro y fuera.
        theme.input_border = theme.border;
        for (int step = 1; step <= 20; step++) {
            if (trama_color_contrast(theme.input_border, theme.canvas) >= TRAMA_MIN_CONTRAST &&
                trama_color_contrast(theme.input_border, theme.surface) >= TRAMA_MIN_CONTRAST) break;
            Clay_Color ink = theme.text;
            ink.a = 255.0f * 0.05f * (float)step;
            theme.input_border = trama_color_over(ink, theme.border);
        }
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
        // Aclararlo no puede dejar ilegible su texto (que, si no, cambiaría de
        // color al pasar el ratón): entonces se oscurece.
        if (trama_color_contrast(button_text_on(theme.primary), theme.button_hover) < TRAMA_MIN_CONTRAST) {
            theme.button_hover = trama_color_adjust(theme.primary, -0.08f);
        }
        theme.button_pressed = (Clay_Color) {
            theme.primary.r * 0.84f,
            theme.primary.g * 0.84f,
            theme.primary.b * 0.84f,
            theme.primary.a
        };
        theme.button_text = button_text_on(theme.primary);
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
    }
}

void trama_theme_reset(void) {
    theme_initialized = true;
    theme.font_path[0] = '\0';
    theme.font_mono_path[0] = '\0';
    theme.font_bold_path[0] = '\0';
    theme.font_icons_path[0] = '\0';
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

// "primary", "#rrggbb" o cualquiera de los dos con opacidad: "primary/50".
bool trama_parse_color(const char *text, Clay_Color *color) {
    if (!text) return false;
    const char *slash = strchr(text, '/');
    char base[64];
    if (slash) {
        size_t length = (size_t)(slash - text);
        if (length >= sizeof base) return false;
        memcpy(base, text, length);
        base[length] = '\0';
        text = base;
    }
    bool ok = text[0] == '#' ? trama_parse_hex_color(text, color) : trama_theme_resolve_color(text, color);
    if (!ok || !slash) return ok;
    char *end = NULL;
    long percent = strtol(slash + 1, &end, 10);
    if (end == slash + 1 || *end || percent < 0 || percent > 100) return false;
    color->a = color->a * (float)percent / 100.0f;
    return true;
}

bool trama_shadow_preset(const char *name, TramaShadow *shadow) {
    static const struct { const char *name; TramaShadow shadow; } presets[] = {
        { "none", { 0, 0, 0, 0 } },
        { "sm", { 1, 2, 0, 0.15f } },
        { "base", { 1, 3, 0, 0.2f } },
        { "md", { 4, 6, -1, 0.25f } },
        { "lg", { 10, 15, -3, 0.3f } },
        { "xl", { 20, 25, -5, 0.35f } },
        { "2xl", { 25, 50, -12, 0.5f } },
    };
    for (size_t i = 0; i < sizeof presets / sizeof presets[0]; i++) {
        if (strcmp(name, presets[i].name) == 0) {
            *shadow = presets[i].shadow;
            return true;
        }
    }
    return false;
}

Clay_Color trama_shadow_color(const TramaShadow *shadow, const char *color_text) {
    Clay_Color color;
    if (color_text && trama_parse_color(color_text, &color)) return color;
    return (Clay_Color){ 0, 0, 0, 255.0f * shadow->alpha };
}

// Pone una clave. `pass` 0: base (colores base, tamaños, fuente); 1: los
// colores derivados (para que ganen a los que salen de la base).
static bool set_key(const char *key, const char *value, int pass) {
    const ThemeField *color_field = find_field(
        color_fields,
        sizeof(color_fields) / sizeof(color_fields[0]),
        key
    );
    bool derived = color_field && (size_t)(color_field - color_fields) >= BASE_COLOR_COUNT;
    if (derived != (pass == 1)) {
        // Se pone en la otra pasada; aquí solo se comprueba.
        Clay_Color ignored;
        return color_field ? trama_parse_hex_color(value, &ignored) : true;
    }
    if (strcmp(key, "font") == 0 || strcmp(key, "font_mono") == 0 || strcmp(key, "font_bold") == 0 ||
        strcmp(key, "font_icons") == 0) {
        char *field = strcmp(key, "font") == 0 ? theme.font_path
            : strcmp(key, "font_mono") == 0 ? theme.font_mono_path
            : strcmp(key, "font_icons") == 0 ? theme.font_icons_path : theme.font_bold_path;
        if (!value[0] || strlen(value) >= sizeof(theme.font_path)) {
            return false;
        }
        snprintf(field, sizeof(theme.font_path), "%s", value);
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
    if (!color_field || !trama_parse_hex_color(value, &color)) {
        return false;
    }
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

static void set_error(char *error, size_t error_size, const char *format, ...) {
    if (!error || !error_size) return;
    va_list args;
    va_start(args, format);
    vsnprintf(error, error_size, format, args);
    va_end(args);
}

static const ThemePreset *find_preset(const char *name) {
    for (size_t i = 0; i < PRESET_COUNT; i++) {
        if (strcmp(presets[i].name, name) == 0) return &presets[i];
    }
    return NULL;
}

// Una fuente relativa es relativa al archivo del tema.
static void resolve_font_field(char *font, const char *theme_path) {
    if (!font[0] || font[0] == '/' || strchr(font, ':')) return;
    const char *slash = strrchr(theme_path, '/');
    char resolved[4096];
    if (slash && (size_t)(slash - theme_path) + 1 + strlen(font) < sizeof resolved) {
        snprintf(resolved, sizeof resolved, "%.*s/%s", (int)(slash - theme_path), theme_path, font);
    } else {
        snprintf(resolved, sizeof resolved, "%s", font);
    }
    char absolute[4096];
    snprintf(font, sizeof theme.font_path, "%s", realpath(resolved, absolute) ? absolute : resolved);
}

static void resolve_font(const char *theme_path) {
    resolve_font_field(theme.font_path, theme_path);
    resolve_font_field(theme.font_mono_path, theme_path);
    resolve_font_field(theme.font_bold_path, theme_path);
    resolve_font_field(theme.font_icons_path, theme_path);
}

// Aplica un archivo de tema encima del tema actual: su `preset` (si lo
// tiene) y luego sus claves. Las que no pone se quedan como estaban.
static bool apply_file(const char *path, char *error, size_t error_size) {
    FILE *file = fopen(path, "r");
    if (!file) {
        set_error(error, error_size, "Could not open the theme: %s", path);
        return false;
    }
    char line[256];
    unsigned line_number = 0;
    bool ok = true;
    // Pasada 0: preset; 1: base, tamaños y fuente; 2: colores derivados.
    for (int pass = 0; ok && pass < 3; pass++) {
        if (pass == 2) derive_colors();
        rewind(file);
        line_number = 0;
        while (ok && fgets(line, sizeof line, file)) {
            line_number++;
            char *key;
            char *value;
            if (!split_setting(line, &key, &value)) {
                char *content = trim(line);
                if (content[0] && content[0] != '#' && content[0] != ';') {
                    set_error(error, error_size, "Invalid theme line %u", line_number);
                    ok = false;
                }
                continue;
            }
            if (strcmp(key, "preset") == 0) {
                if (pass == 0 && !apply_preset(value)) {
                    set_error(error, error_size, "Unknown preset '%s' (line %u)", value, line_number);
                    ok = false;
                }
                continue;
            }
            if (pass > 0 && !set_key(key, value, pass - 1)) {
                set_error(error, error_size, "Invalid key, size or color '%s' on theme line %u", key, line_number);
                ok = false;
            }
        }
    }
    if (ok && ferror(file)) {
        set_error(error, error_size, "Could not read the theme: %s", path);
        ok = false;
    }
    fclose(file);
    if (ok) resolve_font(path);
    return ok;
}

// Un tema por nombre ("nord") o un archivo.
static bool apply_theme(const char *name_or_path, char *error, size_t error_size) {
    if (!strchr(name_or_path, '/') && find_preset(name_or_path)) return apply_preset(name_or_path);
    return apply_file(name_or_path, error, error_size);
}

// Capas: el tema por defecto, el de la app (trama.window(v, {theme: ...}))
// y encima el del usuario. Se recuerdan para volver a cargarlas cuando el
// archivo del usuario cambia.
static char app_layer[4096];
static char user_layer[4096];
static bool user_required;
static struct stat user_stat;
static bool user_stat_known;

bool trama_theme_user_path(char *out, size_t size) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && xdg[0]) snprintf(out, size, "%s/trama/theme.conf", xdg);
    else if (home && home[0]) snprintf(out, size, "%s/.config/trama/theme.conf", home);
    else return false;
    return true;
}

static void remember_user_stat(void) {
    user_stat_known = user_layer[0] && strchr(user_layer, '/') && stat(user_layer, &user_stat) == 0;
}

static bool apply_layers(char *error, size_t error_size) {
    trama_theme_reset();
    if (app_layer[0] && !apply_theme(app_layer, error, error_size)) return false;
    if (!user_layer[0]) return true;
    if (!user_required && strchr(user_layer, '/') && access(user_layer, F_OK) != 0) return true;
    return apply_theme(user_layer, error, error_size);
}

bool trama_theme_load_layers(const char *app_theme, const char *user_theme, char *error, size_t error_size) {
    snprintf(app_layer, sizeof app_layer, "%s", app_theme ? app_theme : "");
    const char *env = getenv("TRAMA_THEME");
    user_required = true;
    if (user_theme && user_theme[0]) {
        snprintf(user_layer, sizeof user_layer, "%s", user_theme);
    } else if (env && env[0]) {
        snprintf(user_layer, sizeof user_layer, "%s", env);
    } else {
        user_required = false;   // ~/.config/trama/theme.conf puede no existir
        if (!trama_theme_user_path(user_layer, sizeof user_layer)) user_layer[0] = '\0';
    }
    bool ok = apply_layers(error, error_size);
    remember_user_stat();
    return ok;
}

bool trama_theme_load(const char *explicit_path, char *error, size_t error_size) {
    return trama_theme_load_layers(NULL, explicit_path, error, error_size);
}

bool trama_theme_reload_if_changed(void) {
    if (!user_layer[0] || !strchr(user_layer, '/')) return false;
    struct stat now;
    bool exists = stat(user_layer, &now) == 0;
    if (exists == user_stat_known &&
        (!exists || (now.st_mtim.tv_sec == user_stat.st_mtim.tv_sec &&
                     now.st_mtim.tv_nsec == user_stat.st_mtim.tv_nsec &&
                     now.st_size == user_stat.st_size))) {
        return false;
    }
    user_stat = now;
    user_stat_known = exists;
    // A medio guardar el archivo puede no valer: se queda el tema de antes.
    TramaTheme previous = theme;
    char error[256] = { 0 };
    if (!apply_layers(error, sizeof error)) {
        theme = previous;
        fprintf(stderr, "⚠️  theme not reloaded: %s\n", error);
        return false;
    }
    // La fuente no cambia en caliente (el renderer ya la cargó).
    memcpy(theme.font_path, previous.font_path, sizeof theme.font_path);
    memcpy(theme.font_mono_path, previous.font_mono_path, sizeof theme.font_mono_path);
    memcpy(theme.font_bold_path, previous.font_bold_path, sizeof theme.font_bold_path);
    memcpy(theme.font_icons_path, previous.font_icons_path, sizeof theme.font_icons_path);
    return true;
}

size_t trama_theme_preset_count(void) { return PRESET_COUNT; }

const char *trama_theme_preset_name(size_t index) {
    return index < PRESET_COUNT ? presets[index].name : NULL;
}

bool trama_theme_check_setting(const char *key, const char *value) {
    TramaTheme saved = theme;
    bool ok;
    if (strcmp(key, "preset") == 0) ok = find_preset(value) != NULL;
    else ok = set_key(key, value, 0) && set_key(key, value, 1);
    theme = saved;
    return ok;
}

// ============================================================================
// Colores: contraste y legibilidad
// ============================================================================

static float color_channel(float channel) {
    float normalized = channel / 255.0f;
    return normalized <= 0.04045f ? normalized / 12.92f : powf((normalized + 0.055f) / 1.055f, 2.4f);
}

static float color_luminance(Clay_Color color) {
    return 0.2126f * color_channel(color.r) + 0.7152f * color_channel(color.g) +
        0.0722f * color_channel(color.b);
}

float trama_color_contrast(Clay_Color a, Clay_Color b) {
    float la = color_luminance(a);
    float lb = color_luminance(b);
    return (fmaxf(la, lb) + 0.05f) / (fminf(la, lb) + 0.05f);
}

Clay_Color trama_color_adjust(Clay_Color color, float amount) {
    float target = amount > 0.0f ? 255.0f : 0.0f;
    float strength = fabsf(amount);
    return (Clay_Color){
        color.r + (target - color.r) * strength,
        color.g + (target - color.g) * strength,
        color.b + (target - color.b) * strength,
        color.a
    };
}

Clay_Color trama_color_over(Clay_Color top, Clay_Color bottom) {
    float a = top.a / 255.0f;
    return (Clay_Color){
        top.r * a + bottom.r * (1.0f - a),
        top.g * a + bottom.g * (1.0f - a),
        top.b * a + bottom.b * (1.0f - a),
        255.0f
    };
}

static Clay_Color find_readable(Clay_Color text, Clay_Color background) {
    Clay_Color seen = trama_color_over(text, background);
    if (trama_color_contrast(seen, background) >= TRAMA_MIN_CONTRAST) return text;
    // Hacia el blanco o el negro, el que más contraste pueda dar; el tono se
    // conserva todo lo posible (se mezcla poco a poco).
    bool lighter = trama_color_contrast((Clay_Color){ 255, 255, 255, 255 }, background) >=
        trama_color_contrast((Clay_Color){ 0, 0, 0, 255 }, background);
    seen.a = 255.0f;
    Clay_Color result = seen;
    for (int step = 1; step <= 20; step++) {
        result = trama_color_adjust(seen, (lighter ? 0.05f : -0.05f) * (float)step);
        if (trama_color_contrast(result, background) >= TRAMA_READABLE_CONTRAST) break;
    }
    return result;
}

// Calcularlo cuesta (varias potencias por color) y un texto de colores repite
// las mismas parejas en cada fotograma: se guardan las últimas.
Clay_Color trama_color_readable(Clay_Color text, Clay_Color background) {
    static struct { Clay_Color text, background, result; bool set; } known[512];
    if (background.a < 255.0f) background = trama_color_over(background, trama_theme_get()->canvas);
    const Clay_Color pair[2] = { text, background };
    uint32_t words[8], hash = 2166136261u;
    memcpy(words, pair, sizeof words);
    for (size_t i = 0; i < 8; i++) hash = (hash ^ words[i] ^ words[i] >> 16) * 16777619u;
    size_t at = (hash ^ hash >> 15) % (sizeof known / sizeof known[0]);
    if (!known[at].set || memcmp(&known[at].text, &text, sizeof text) != 0 ||
        memcmp(&known[at].background, &background, sizeof background) != 0) {
        known[at].text = text;
        known[at].background = background;
        known[at].result = find_readable(text, background);
        known[at].set = true;
    }
    return known[at].result;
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
    if (strcmp(name, "white") == 0) { *color = (Clay_Color){ 255, 255, 255, 255 }; return true; }
    if (strcmp(name, "black") == 0) { *color = (Clay_Color){ 0, 0, 0, 255 }; return true; }
    if (strcmp(name, "transparent") == 0) { *color = (Clay_Color){ 0, 0, 0, 0 }; return true; }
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
