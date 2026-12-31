#include "renderer.h"

#include "box_glyphs.h"
#include "cell_width.h"
#include "glyph_layer.h"

#include "image.h"
#include "media.h"
#include "text_render.h"
#include "theme.h"
#include "trama_scope.h"
#include "ui.h"
#include "video.h"

#include <thorvg_capi.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// ThorVG mide las fuentes en puntos (96/72 px por punto); Clay, en píxeles.
#define TRAMA_POINTS_PER_PIXEL (72.0f / 96.0f)
#define TRAMA_MAX_CLIP_DEPTH 16       // recortes y transformaciones abiertos a la vez

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void set_fill(Tvg_Paint shape, Clay_Color color) {
    tvg_shape_set_fill_color(
        shape,
        (uint8_t)color.r,
        (uint8_t)color.g,
        (uint8_t)color.b,
        (uint8_t)color.a
    );
}

static Tvg_Paint add_rect(
    Tvg_Paint parent,
    float x,
    float y,
    float width,
    float height,
    float radius,
    Clay_Color color
) {
    // Menos de medio paso de alfa no se ve (ui_motion.c usa 0.01 para que Clay dé
    // el fondo de un elemento con sombra).
    if (width <= 0.0f || height <= 0.0f || color.a < 0.5f) {
        return NULL;
    }
    Tvg_Paint shape = tvg_shape_new();
    if (!shape) {
        return NULL;
    }
    float limit = fminf(width, height) / 2.0f;
    float r = fminf(fmaxf(radius, 0.0f), limit);
    tvg_shape_append_rect(shape, x, y, width, height, r, r, true);
    set_fill(shape, color);
    tvg_scene_add(parent, shape);
    return shape;
}

// Al píxel más cercano. Lo que cae justo a la mitad (una columna de 13,5 px)
// va siempre al mismo lado, aunque a cada vecino le salga con otro error de
// redondeo: si no, quedaría un hueco entre los dos.
static float snap_pixel(float value, float scale) {
    return floorf(value * scale + 0.502f);
}

// Una longitud en píxeles enteros de la pantalla (si no es 0, al menos uno).
static float snap_length(float length, float scale) {
    return length > 0.0f ? fmaxf(1.0f, roundf(length * scale)) / scale : length;
}

// Una caja con los bordes en píxeles enteros: lo centrado o repartido cae a
// mitad de uno, y ahí un borde de 1 px sale como dos apagados. Lo muy fino
// (una línea) mide siempre lo mismo, esté donde esté.
static Clay_BoundingBox snap_box(Clay_BoundingBox box, float scale) {
    float x = snap_pixel(box.x, scale) / scale, y = snap_pixel(box.y, scale) / scale;
    float right = snap_pixel(box.x + box.width, scale) / scale;
    float bottom = snap_pixel(box.y + box.height, scale) / scale;
    return (Clay_BoundingBox){
        x, y,
        box.width * scale < 4.0f ? snap_length(box.width, scale) : right - x,
        box.height * scale < 4.0f ? snap_length(box.height, scale) : bottom - y,
    };
}

// Texto terminado en '\0' a partir de un trozo de Clay (que no lo está).
typedef struct {
    char inline_buffer[1024];
    char *chars;
} TextCopy;

static const char *text_copy(TextCopy *copy, const char *chars, size_t length) {
    copy->chars = copy->inline_buffer;
    if (length >= sizeof(copy->inline_buffer)) {
        copy->chars = malloc(length + 1);
        if (!copy->chars) {
            return NULL;
        }
    }
    memcpy(copy->chars, chars, length);
    copy->chars[length] = '\0';
    return copy->chars;
}

static void text_copy_free(TextCopy *copy) {
    if (copy->chars && copy->chars != copy->inline_buffer) {
        free(copy->chars);
    }
    copy->chars = NULL;
}

// ---------------------------------------------------------------------------
// Texto
// ---------------------------------------------------------------------------

// Una fuente: sus textos para medir, sus medidas por tamaño y su nombre en
// ThorVG (NULL: la primera cargada, la del tema).
typedef struct {
    Tvg_Paint left, right;
    TramaFontMetrics *metrics;
    const char *name;
    bool thicken;   // negrita sin archivo propio: la normal con un contorno
    bool mono;
    const TramaFontMap *map;   // qué caracteres tiene (NULL: no se sabe)
    bool slant;     // cursiva sin archivo propio: la normal inclinada
    // De verdad de ancho fijo: lo que avanza una celda por píxel de tamaño (el
    // de la normal, también en negrita y cursiva). 0: no lo es.
    float cell;
    bool on_grid;   // sus letras avanzan justo una celda
} Face;

// La monoespaciada: TRAMA_FONT_MONO, la de la ventana, la del tema (font_mono)
// o una del sistema. Una elegida que no está se dice, y se usa la siguiente.
static const char *find_mono_font(const TramaRenderer *renderer) {
    const char *const chosen[] = { getenv("TRAMA_FONT_MONO"), renderer->font_mono, trama_theme_get()->font_mono_path };
    for (size_t i = 0; i < sizeof chosen / sizeof chosen[0]; i++) {
        if (!chosen[i] || !chosen[i][0]) continue;
        if (access(chosen[i], R_OK) == 0) return chosen[i];
        fprintf(stderr, "Could not read the monospace font: %s\n", chosen[i]);
    }
    static const char *const candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/gnu-free/FreeMono.otf",
    };
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        if (access(candidates[i], R_OK) == 0) return candidates[i];
    }
    return NULL;
}

// La negrita y la cursiva de una fuente son otros archivos: el del tema (la
// negrita: font_bold, TRAMA_FONT_BOLD) o el que está al lado con su nombre
// (Sans.ttf o Sans-Regular.ttf -> Sans-Bold.ttf). false si no hay.
static bool find_style_font(const char *regular, uint16_t font_id, char *path, size_t size) {
    bool plain_bold = (font_id & (TRAMA_FONT_BOLD | TRAMA_FONT_ITALIC)) == TRAMA_FONT_BOLD;
    bool own = plain_bold && !(font_id & TRAMA_FONT_MONO);   // la que se puede elegir
    const char *configured = own ? getenv("TRAMA_FONT_BOLD") : NULL;
    if (own && (!configured || !configured[0])) configured = trama_theme_get()->font_bold_path;
    if (configured && configured[0]) {
        snprintf(path, size, "%s", configured);
        return true;
    }
    if (!regular) return false;
    const char *slash = strrchr(regular, '/');
    const char *dot = strrchr(regular, '.');
    if (!dot || (slash && dot < slash)) return false;
    size_t length = (size_t)(dot - regular);
    static const char *const endings[] = { "-Regular", "Regular" };
    for (size_t i = 0; i < sizeof endings / sizeof endings[0]; i++) {
        size_t n = strlen(endings[i]);
        if (length > n && strncmp(dot - n, endings[i], n) == 0) {
            length -= n;
            break;
        }
    }
    static const char *const names[3][4] = {
        { "-Bold", "Bold" },
        { "-Italic", "Italic", "-Oblique", "Oblique" },
        { "-BoldItalic", "BoldItalic", "-BoldOblique", "BoldOblique" },
    };
    const char *const *styles = names[(font_id >> 1) - 1];   // BOLD, ITALIC o los dos
    for (size_t i = 0; i < 4 && styles[i]; i++) {
        int written = snprintf(path, size, "%.*s%s%s", (int)length, regular, styles[i], dot);
        if (written > 0 && (size_t)written < size && access(path, R_OK) == 0) return true;
    }
    return false;
}

// Carga el archivo y prepara los textos para medir con él.
static bool load_font(struct TramaExtraFont *font, const char *path) {
    if (tvg_font_load(path) != TVG_RESULT_SUCCESS) return false;
    // ThorVG la nombra como el archivo sin carpeta ni extensión.
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    size_t length = dot && dot > base ? (size_t)(dot - base) : strlen(base);
    if (length >= sizeof font->name) return false;
    memcpy(font->name, base, length);
    font->name[length] = '\0';
    font->left = tvg_text_new();
    font->right = tvg_text_new();
    if (!font->left || !font->right ||
        tvg_text_set_font(font->left, font->name) != TVG_RESULT_SUCCESS ||
        tvg_text_set_font(font->right, font->name) != TVG_RESULT_SUCCESS) return false;
    tvg_text_align(font->right, 1.0f, 0.0f);
    return true;
}

// Carga una fuente la primera vez (un programa que no la usa no la lee).
static bool font_ready(TramaRenderer *renderer, uint16_t font_id) {
    struct TramaExtraFont *font = &renderer->fonts[font_id - 1];
    if (font->state != 0) return font->state > 0;
    font->state = -1;
    char styled[4096];
    const char *path = font_id & TRAMA_FONT_MONO ? find_mono_font(renderer) : renderer->font_path;
    bool style = font_id & (TRAMA_FONT_BOLD | TRAMA_FONT_ITALIC);
    if (style) {
        path = find_style_font(path, font_id, styled, sizeof styled) ? styled : NULL;
        if (!path) return false;   // se engorda o se inclina la normal (face_for)
    }
    if (!path || !load_font(font, path)) {
        if (style) fprintf(stderr, "Could not load the %s font: %s\n",
                           font_id & TRAMA_FONT_BOLD ? "bold" : "italic", path ? path : "");
        else fprintf(stderr, "No monospace font found (font_mono in the theme or TRAMA_FONT_MONO): "
                             "font=\"mono\" uses the normal one\n");
        return false;
    }
    font->map = trama_font_map_open(path);
    font->state = 1;
    return true;
}

// Suma de los avances de los glifos (sin kerning). Solo para textos sin
// tinta, como los que son solo espacios.
static float glyph_advance_sum(Tvg_Paint text, const char *chars) {
    float width = 0.0f;
    const char *cursor = chars;
    while (*cursor) {
        Tvg_Glyph_Metrics glyph;
        const char *next = NULL;
        if (tvg_text_get_glyph_metrics(text, cursor, &glyph, &next) != TVG_RESULT_SUCCESS ||
            !next || next <= cursor) {
            // Carácter sin glifo: se salta un byte UTF-8 completo.
            cursor++;
            while ((*cursor & 0xC0) == 0x80) cursor++;
            continue;
        }
        width += glyph.advance;
        cursor = next;
    }
    return width;
}

// Ancho exacto (con kerning) del texto: ThorVG no lo expone, pero sí permite
// anclar el texto por la derecha. Un objeto ancla a la izquierda y otro a la
// derecha; sus cajas difieren justo en el avance de la línea.
static float face_width(const Face *face, const char *chars, float font_size) {
    float points = font_size * TRAMA_POINTS_PER_PIXEL;
    tvg_text_set_size(face->left, points);
    tvg_text_set_size(face->right, points);
    tvg_text_set_text(face->left, chars);
    tvg_text_set_text(face->right, chars);
    float left = 0.0f;
    float right = 0.0f;
    float ink = 0.0f;
    if (tvg_paint_get_aabb(face->left, &left, NULL, &ink, NULL) == TVG_RESULT_SUCCESS &&
        tvg_paint_get_aabb(face->right, &right, NULL, NULL, NULL) == TVG_RESULT_SUCCESS &&
        isfinite(left) && isfinite(right) && isfinite(ink) && ink >= 0.0f &&
        left - right >= 0.0f) {
        return left - right;
    }
    return glyph_advance_sum(face->left, chars);
}

// Lo que avanza cada letra, por píxel de tamaño. 0 si no es siempre lo mismo:
// entonces el texto se mide de verdad, aunque se llame monoespaciada.
static float fixed_advance(struct TramaExtraFont *font) {
    if (font->advance == 0.0f) {
        static const char sample[] = "0iMW. fi->AV@";
        const float size = 200.0f;
        Face face = { .left = font->left, .right = font->right };
        float advance = face_width(&face, "0", size);
        bool fixed = advance > 0.0f &&
            fabsf(face_width(&face, sample, size) - advance * (float)(sizeof sample - 1)) < 0.01f * size &&
            fabsf(face_width(&face, "iiii", size) - 4.0f * advance) < 0.01f * size;
        font->advance = fixed ? advance / size : -1.0f;
    }
    return font->advance > 0.0f ? font->advance : 0.0f;
}

// La fuente `font_id`, ya cargada. La negrita o la cursiva que no tienen su
// archivo salen de la más parecida: engordada, inclinada o las dos cosas.
static Face face_for(TramaRenderer *renderer, uint16_t font_id) {
    if (font_id >= TRAMA_FONT_COUNT) font_id = 0;
    Face face = { .left = renderer->measure_left, .right = renderer->measure_right,
                  .metrics = renderer->font_metrics, .map = renderer->font_map };
    if ((font_id & TRAMA_FONT_ITALIC) && !font_ready(renderer, font_id)) {
        face.slant = true;
        font_id &= (uint16_t)~TRAMA_FONT_ITALIC;
    }
    if ((font_id & TRAMA_FONT_BOLD) && !font_ready(renderer, font_id)) {
        face.thicken = true;
        font_id &= (uint16_t)~TRAMA_FONT_BOLD;
    }
    if (!font_id || !font_ready(renderer, font_id)) return face;
    struct TramaExtraFont *font = &renderer->fonts[font_id - 1];
    face.left = font->left;
    face.right = font->right;
    face.metrics = font->metrics;
    face.name = font->name;
    face.map = font->map;
    if (!(font_id & TRAMA_FONT_MONO)) return face;
    face.mono = true;
    // La celda y el alto de la línea son los de la normal: la negrita y la
    // cursiva no mueven nada.
    struct TramaExtraFont *regular = &renderer->fonts[TRAMA_FONT_MONO - 1];
    if (font_ready(renderer, TRAMA_FONT_MONO) && (face.cell = fixed_advance(regular)) > 0.0f) {
        face.on_grid = font == regular || fabsf(fixed_advance(font) - face.cell) < 0.0005f;
    }
    return face;
}

static const TramaFontMetrics *face_metrics(TramaRenderer *renderer, const Face *face, float font_size) {
    int index = (int)lroundf(font_size);
    if (index < 1) index = 1;
    if (index >= TRAMA_FONT_SIZE_CACHE) index = TRAMA_FONT_SIZE_CACHE - 1;
    TramaFontMetrics *metrics = &face->metrics[index];
    if (!metrics->known) {
        Tvg_Text_Metrics values = { 0 };
        tvg_text_set_size(face->left, (float)index * TRAMA_POINTS_PER_PIXEL);
        if (tvg_text_get_text_metrics(face->left, &values) != TVG_RESULT_SUCCESS) {
            renderer->text_measure_failed = true;
            values.ascent = (float)index;
        }
        metrics->ascent = values.ascent;
        metrics->descent = fabsf(values.descent);
        metrics->line_gap = values.linegap;
        float ink = 0.0f;
        tvg_text_set_text(face->left, "x");
        if (tvg_paint_get_aabb(face->left, NULL, NULL, NULL, &ink) == TVG_RESULT_SUCCESS && isfinite(ink)) {
            metrics->x_height = ink;
        }
        metrics->known = true;
    }
    return metrics;
}

// Las de la línea: en celdas, las de la normal, para que la negrita y la
// cursiva no cambien el alto de la fila ni la línea base.
static const TramaFontMetrics *line_metrics(TramaRenderer *renderer, const Face *face, float font_size) {
    if (!(face->cell > 0.0f)) return face_metrics(renderer, face, font_size);
    struct TramaExtraFont *font = &renderer->fonts[TRAMA_FONT_MONO - 1];
    Face regular = { .left = font->left, .metrics = font->metrics };
    return face_metrics(renderer, &regular, font_size);
}

// ---------------------------------------------------------------------------
// Caracteres que la fuente no tiene (font_fallback.h)
// ---------------------------------------------------------------------------

// Un trozo del texto: varios caracteres de su fuente, o uno de otra.
typedef struct {
    const char *chars;
    size_t length;
    uint32_t code;                       // con `font`: el carácter
    struct TramaExtraFont *font;         // NULL: la del texto
    bool hidden;                         // no se ve ni ocupa
} TextRun;

// La primera de las otras fuentes que tiene `code`; NULL si ninguna. De cada
// una se mira la tabla; el archivo solo se carga si hace falta.
static struct TramaExtraFont *fallback_for(TramaRenderer *renderer, uint32_t code) {
    if (!renderer->fallbacks) {
        renderer->fallbacks = calloc(TRAMA_FONT_FALLBACK_MAX, sizeof *renderer->fallbacks);
        if (!renderer->fallbacks) return NULL;
    }
    for (size_t i = 0; i < TRAMA_FONT_FALLBACK_MAX; i++) {
        struct TramaExtraFont *font = &renderer->fallbacks[i];
        if (font->state < 0) continue;
        char path[4096];
        if (!font->map) {
            if (!trama_font_fallback_path(i, path, sizeof path) || !(font->map = trama_font_map_open(path))) {
                font->state = -1;
                continue;
            }
        }
        if (!trama_font_map_has(font->map, code)) continue;
        if (font->state == 0) {
            bool loaded = trama_font_fallback_path(i, path, sizeof path) && load_font(font, path);
            font->state = loaded ? 1 : -1;
        }
        if (font->state > 0) return font;
    }
    return NULL;
}

// El siguiente trozo desde `*cursor` (que avanza). false al acabar.
static bool next_run(TramaRenderer *renderer, const Face *face, const char **cursor, TextRun *run) {
    if (!**cursor) return false;
    *run = (TextRun){ .chars = *cursor };
    while (**cursor) {
        const char *start = *cursor;
        if ((unsigned char)*start < 0x80) {
            (*cursor)++;
            continue;
        }
        uint32_t code = trama_utf8_next(cursor);
        if (!face->map || trama_font_map_has(face->map, code)) continue;
        // Los selectores de variante y el que une emojis no se dibujan solos.
        bool hidden = code == 0xFE0E || code == 0xFE0F || code == 0x200D;
        struct TramaExtraFont *font = hidden ? NULL : fallback_for(renderer, code);
        if (!font && !hidden) continue;   // nadie lo tiene: el cuadro de su fuente
        if (start > run->chars) {
            *cursor = start;              // antes, lo que ya había
            break;
        }
        *run = (TextRun){ start, (size_t)(*cursor - start), code, font, hidden };
        return true;
    }
    run->length = (size_t)(*cursor - run->chars);
    return true;
}

static bool plain_ascii(const char *chars) {
    while (*chars && (unsigned char)*chars < 0x80) chars++;
    return !*chars;
}

static Face fallback_face(const struct TramaExtraFont *font) {
    return (Face){ .left = font->left, .right = font->right, .metrics = (TramaFontMetrics *)font->metrics,
                   .name = font->name, .map = font->map };
}

// Con la monoespaciada, lo de otra fuente ocupa justo una columna.
static float run_width(const Face *face, const TextRun *run, float font_size) {
    if (run->hidden) return 0.0f;
    if (run->font && face->mono) return face_width(face, "0", font_size);
    TextCopy copy;
    const char *chars = text_copy(&copy, run->chars, run->length);
    if (!chars) return 0.0f;
    Face other = run->font ? fallback_face(run->font) : *face;
    float width = face_width(&other, chars, font_size);
    text_copy_free(&copy);
    return width;
}

// Las celdas que ocupa un texto con la monoespaciada.
static size_t text_cells(const char *chars, size_t length) {
    size_t cells = 0;
    const char *end = chars + length;
    while (chars < end) {
        if ((unsigned char)*chars < 0x80) {
            chars++;
            cells++;
        } else {
            cells += (size_t)cell_width(trama_utf8_next(&chars));
        }
    }
    return cells;
}

static float text_width(TramaRenderer *renderer, const Face *face, const char *chars, float font_size) {
    if (plain_ascii(chars)) return face_width(face, chars, font_size);
    float width = 0.0f;
    TextRun run;
    while (next_run(renderer, face, &chars, &run)) width += run_width(face, &run, font_size);
    return width;
}

static float measure_width(TramaRenderer *renderer, const char *chars, float font_size) {
    Face face = face_for(renderer, 0);
    return text_width(renderer, &face, chars, font_size);
}

Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
) {
    TramaRenderer *renderer = user_data;
    Clay_Dimensions dimensions = { 0 };
    Face face = face_for(renderer, config->fontId);
    const TramaFontMetrics *metrics = line_metrics(renderer, &face, (float)config->fontSize);
    dimensions.height = fmaxf(
        (float)config->fontSize,
        metrics->ascent + metrics->descent + metrics->line_gap
    );
    if (text.length <= 0) {
        return dimensions;
    }
    if (face.cell > 0.0f) {
        dimensions.width = (float)text_cells(text.chars, (size_t)text.length) * face.cell * (float)config->fontSize +
            (float)config->letterSpacing * (float)(text.length - 1);
        return dimensions;
    }
    TextCopy copy;
    const char *chars = text_copy(&copy, text.chars, (size_t)text.length);
    if (!chars) {
        renderer->text_measure_failed = true;
        return dimensions;
    }
    dimensions.width = text_width(renderer, &face, chars, (float)config->fontSize) +
        (float)config->letterSpacing * (float)(text.length - 1);
    text_copy_free(&copy);
    return dimensions;
}

static float measure_prefix(TramaRenderer *renderer, const char *chars, size_t length, float font_size,
                            uint16_t font_id) {
    if (length == 0) {
        return 0.0f;
    }
    Clay_TextElementConfig config = { .fontSize = (uint16_t)font_size, .fontId = font_id };
    Clay_StringSlice slice = { .length = (int32_t)length, .chars = chars, .baseChars = chars };
    return trama_renderer_measure_text(slice, &config, renderer).width;
}

static Tvg_Paint new_text(const Face *face, const char *chars, float font_size, Clay_Color color) {
    Tvg_Paint text = tvg_text_new();
    if (!text) return NULL;
    tvg_text_set_font(text, face->name);
    tvg_text_set_size(text, font_size * TRAMA_POINTS_PER_PIXEL);
    tvg_text_set_text(text, chars);
    tvg_text_set_color(text, (uint8_t)color.r, (uint8_t)color.g, (uint8_t)color.b);
    if (face->thicken) {
        tvg_text_set_outline(text, font_size * 0.05f, (uint8_t)color.r, (uint8_t)color.g, (uint8_t)color.b);
    }
    if (face->slant) tvg_text_set_italic(text, 0.2f);
    if (color.a < 255.0f) tvg_paint_set_opacity(text, (uint8_t)color.a);
    return text;
}

// Un carácter de otra fuente en su columna (monoespaciada): centrado, y más
// pequeño si no cabe. Las flechas de powerline la llenan entera, para que se
// unan con el fondo de al lado.
static void place_in_cell(Tvg_Paint text, uint32_t code, float x, float top, float cell, float height, float natural_y) {
    float ink_x = 0.0f, ink_y = 0.0f, ink_w = 0.0f, ink_h = 0.0f;
    if (tvg_paint_get_aabb(text, &ink_x, &ink_y, &ink_w, &ink_h) != TVG_RESULT_SUCCESS ||
        !(ink_w > 0.0f) || !(ink_h > 0.0f)) {
        tvg_paint_translate(text, x, natural_y);
        return;
    }
    float sx = fminf(1.0f, fminf(cell / ink_w, height / ink_h)), sy = sx;
    float y = top + (height - ink_h * sy) / 2.0f - ink_y * sy;
    if (code >= 0xE0B0 && code <= 0xE0BF) {
        sx = cell / ink_w;
        sy = height / ink_h;
        y = top - ink_y * sy;
    } else if (code < 0xE000) {
        y = natural_y + (1.0f - sy) * (ink_y + ink_h);   // un símbolo se apoya donde las letras
    }
    Tvg_Matrix matrix = { sx, 0.0f, x + (cell - ink_w * sx) / 2.0f - ink_x * sx, 0.0f, sy, y, 0.0f, 0.0f, 1.0f };
    tvg_paint_set_transform(text, &matrix);
}

// ThorVG no ajusta las letras a los píxeles (hinting): si la altura de la «x»
// cae a mitad de uno, los trazos horizontales salen en dos filas grises. Con
// letra pequeña, cuánto estirarlas a lo alto para que sea un número entero; el
// ancho no cambia, así que lo medido sigue valiendo.
static float crisp_stretch(const TramaRenderer *renderer, const TramaFontMetrics *metrics) {
    float pixels = metrics->x_height * renderer->scale;
    if (!(pixels >= 4.0f) || pixels > 16.0f) return 1.0f;
    float stretch = floorf(pixels + 0.6f) / pixels;   // mejor un poco más alta que más baja
    return fabsf(stretch - 1.0f) <= 0.13f ? stretch : 1.0f;
}

// ---------------------------------------------------------------------------
// Texto en celdas (la monoespaciada)
// ---------------------------------------------------------------------------

// Dónde cae cada columna: medir, dibujar, el cursor y la selección usan lo
// mismo (cell_width.h por el ancho de la celda).
typedef struct {
    TramaRenderer *renderer;
    Tvg_Paint parent;
    GlyphLayer *layer;      // el bloque de letras ya dibujadas, o NULL (figuras)
    const Face *face;
    const TramaFontMetrics *metrics;   // de la línea
    float ascent;           // el de `face`: ThorVG coloca el texto por arriba
    float font_size, x, cell;
    float top, height;      // la celda entera, de una fila a la siguiente
    float baseline;         // en un píxel entero
    float stretch;
    Clay_Color color;
    uint16_t font_id;
    BoxPath boxes, shades[3];
} Grid;

// Una cosa que dibujar en sus celdas.
typedef struct {
    enum { GRID_LETTER = 1, GRID_MARK, GRID_BOX } kind;
    const char *chars;
    size_t length;
    uint32_t code;
    float x;                // dónde empiezan sus celdas
    int cells;
    uint32_t letter;        // GRID_MARK: la letra que lleva debajo (0: ninguna)
} GridItem;

static float grid_x(const Grid *g, size_t column) {
    return g->x + (float)column * g->cell;
}

// Las celdas de `item`, en píxeles de la pantalla.
static BoxCell grid_cell(const Grid *g, const GridItem *item) {
    float scale = g->renderer->scale;
    return (BoxCell){
        (int)snap_pixel(item->x, scale), (int)snap_pixel(g->top, scale),
        (int)snap_pixel(item->x + (float)item->cells * g->cell, scale), (int)snap_pixel(g->top + g->height, scale),
    };
}

// Letras seguidas de la propia fuente: avanzan solas una celda cada una.
static Tvg_Paint grid_run(const Grid *g, const char *chars, size_t length, float x) {
    TextCopy copy;
    const char *terminated = text_copy(&copy, chars, length);
    Tvg_Paint text = terminated ? new_text(g->face, terminated, g->font_size, g->color) : NULL;
    if (text) {
        Tvg_Matrix matrix = { 1.0f, 0.0f, x, 0.0f, g->stretch, g->baseline - g->ascent * g->stretch,
                              0.0f, 0.0f, 1.0f };
        tvg_paint_set_transform(text, &matrix);
    }
    text_copy_free(&copy);
    return text;
}

// ¿Va tal cual con las de al lado? Es de la fuente y avanza justo una celda:
// alguna monoespaciada tiene símbolos más anchos, y moverían a los de detrás.
static bool grid_plain(const Grid *g, const GridItem *item) {
    if (item->cells != 1 || !g->face->on_grid || item->kind != GRID_LETTER) return false;
    if (item->code < 0x80) return true;
    char glyph[8];
    Tvg_Glyph_Metrics metrics;
    if (item->code == 0xFFFD || item->length >= sizeof glyph ||
        (g->face->map && !trama_font_map_has(g->face->map, item->code))) return false;
    memcpy(glyph, item->chars, item->length);
    glyph[item->length] = '\0';
    tvg_text_set_size(g->face->left, g->font_size * TRAMA_POINTS_PER_PIXEL);
    return tvg_text_get_glyph_metrics(g->face->left, glyph, &metrics, NULL) == TVG_RESULT_SUCCESS &&
        fabsf(metrics.advance - g->cell) < 0.01f * g->font_size;
}

// Una letra sola: ancha, de otra fuente o que no avanza una celda. Va
// centrada en las suyas, y más pequeña si no cabe.
static Tvg_Paint grid_glyph(const Grid *g, const GridItem *item) {
    TramaRenderer *renderer = g->renderer;
    char glyph[8];
    if (item->length >= sizeof glyph) return NULL;
    memcpy(glyph, item->chars, item->length);
    glyph[item->length] = '\0';
    if (item->code == 0xFFFD) memcpy(glyph, "\xEF\xBF\xBD", 4);   // mal escrita
    bool own = !g->face->map || trama_font_map_has(g->face->map, item->code);
    struct TramaExtraFont *font = own ? NULL : fallback_for(renderer, item->code);
    Face other = font ? fallback_face(font) : *g->face;
    Tvg_Paint text = new_text(&other, glyph, g->font_size, g->color);
    if (!text) return NULL;
    float slot = (float)item->cells * g->cell;
    float ascent = font ? face_metrics(renderer, &other, g->font_size)->ascent : g->ascent;
    if (font && item->cells == 1) {
        BoxCell c = grid_cell(g, item);
        float s = renderer->scale, top = (float)c.y0 / s, height = (float)(c.y1 - c.y0) / s;
        bool joined = item->code >= 0xE0B0 && item->code <= 0xE0BF;   // powerline: se une con el fondo de al lado
        place_in_cell(text, item->code, joined ? (float)c.x0 / s : item->x, top,
                      joined ? (float)(c.x1 - c.x0) / s : slot, height, g->baseline - ascent);
        return text;
    }
    float advance = face_width(&other, glyph, g->font_size);
    float size = advance > slot ? slot / advance : 1.0f;
    float tall = font ? size : size * g->stretch;
    Tvg_Matrix matrix = { size, 0.0f, item->x + (slot - advance * size) / 2.0f, 0.0f, tall,
                          g->baseline - ascent * tall, 0.0f, 0.0f, 1.0f };
    tvg_paint_set_transform(text, &matrix);
    return text;
}

// La tinta de `chars` sobre la línea base: su lado de arriba y el de abajo.
static bool ink_extent(const Face *face, const char *chars, float font_size, float ascent, float *over, float *under) {
    float y = 0.0f, height = 0.0f;
    tvg_text_set_size(face->left, font_size * TRAMA_POINTS_PER_PIXEL);
    tvg_text_set_text(face->left, chars);
    if (tvg_paint_get_aabb(face->left, NULL, &y, NULL, &height) != TVG_RESULT_SUCCESS || !(height > 0.0f)) return false;
    *over = ascent - y;
    *under = ascent - y - height;
    return true;
}

static void write_utf8(uint32_t code, char out[8]) {
    int length = code < 0x80 ? 1 : code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
    out[length] = '\0';
    for (int i = length - 1; i > 0; i--, code >>= 6) out[i] = (char)(0x80 | (code & 0x3F));
    out[0] = (char)(length == 1 ? code : (0xF00u >> length & 0xFF) | code);
}

// Los de ancho 0 que solo cambian a otros (unir emojis, variantes) no se dibujan.
static bool grid_hidden(uint32_t code) {
    return (code >= 0x200B && code <= 0x200D) || code == 0x2060 || code == 0xFEFF ||
           (code >= 0xFE00 && code <= 0xFE0F) || code >= 0xE0000;
}

// Un acento combinado (o algo así, de ancho 0), encima de su letra: centrado
// en ella, y más arriba si la letra es alta (É).
static Tvg_Paint grid_mark(const Grid *g, const GridItem *item) {
    TramaRenderer *renderer = g->renderer;
    bool own = !g->face->map || trama_font_map_has(g->face->map, item->code);
    struct TramaExtraFont *font = own ? NULL : fallback_for(renderer, item->code);
    if (!own && !font) return NULL;   // mejor sin acento que un cuadro encima de la letra
    char mark[8], letter[8] = "";
    if (item->length >= sizeof mark) return NULL;
    memcpy(mark, item->chars, item->length);
    mark[item->length] = '\0';
    if (item->letter) write_utf8(item->letter, letter);
    Face other = font ? fallback_face(font) : *g->face;
    float ascent = font ? face_metrics(renderer, &other, g->font_size)->ascent : g->ascent;
    float raise = 0.0f, letter_over, letter_under, over, under;
    if (letter[0] && ink_extent(g->face, letter, g->font_size, g->ascent, &letter_over, &letter_under) &&
        ink_extent(&other, mark, g->font_size, ascent, &over, &under) && under > g->metrics->x_height * 0.7f) {
        raise = fmaxf(0.0f, letter_over + g->font_size * 0.05f - under);
    }
    Tvg_Paint text = new_text(&other, mark, g->font_size, g->color);
    if (!text) return NULL;
    float ink_x = 0.0f, ink_width = 0.0f;
    tvg_paint_get_aabb(text, &ink_x, NULL, &ink_width, NULL);
    tvg_paint_translate(text, item->x + ((float)item->cells * g->cell - ink_width) / 2.0f - ink_x,
                        g->baseline - ascent - raise);
    return text;
}

static bool new_box_path(const Grid *g, BoxPath *path, Clay_Color color) {
    *path = (BoxPath){ .shape = tvg_shape_new(), .scale = g->renderer->scale,
                       .line = box_line(g->cell * g->renderer->scale) };
    if (path->shape) set_fill(path->shape, color);
    return path->shape != NULL;
}

// Una letra ya dibujada: si no lo está, se dibuja aparte, con la letra en
// (GLYPH_PAD, línea base).
static void layer_item(const Grid *g, const GridItem *item) {
    float scale = g->renderer->scale;
    BoxCell cell = grid_cell(g, item);
    int baseline = (int)lroundf(g->baseline * scale);
    // Las letras caen en cuartos de píxel; las cajas, en su celda.
    int quarter = (int)floorf(item->x * scale * 4.0f + 0.5f);
    int x = quarter >> 2;
    GlyphKey key;
    memset(&key, 0, sizeof key);
    key.code = item->code;
    key.letter = item->letter;
    key.size = g->font_size;
    key.font_id = g->font_id;
    key.kind = (uint8_t)item->kind;
    if (item->kind == GRID_BOX) {
        x = cell.x0;
        key.font_id = 0;
        key.size = 0.0f;
        key.line = (int16_t)box_line(g->cell * scale);
    } else {
        key.phase = (uint8_t)(quarter & 3);
    }
    if (item->code >= 0x80) {
        key.width = (int16_t)(cell.x1 - x);
        key.height = (int16_t)(cell.y1 - cell.y0);
        key.base = (int16_t)(baseline - cell.y0);
    }
    if (item->kind == GRID_BOX) key.base = 0;
    int row = item->kind == GRID_BOX ? cell.y0 : baseline;
    Clay_Color color = g->color;
    if (item->kind == GRID_BOX) color.a *= box_shade(item->code);
    const GlyphMask *mask = glyph_layer_find(g->layer, &key);
    if (!mask) {
        int height = cell.y1 - cell.y0, width = cell.x1 - cell.x0;
        int pad = height;   // lo que se sale: la cursiva, un acento en alto
        int left = pad, top = pad + (item->kind == GRID_BOX ? 0 : baseline - cell.y0);
        Grid local = *g;
        GridItem moved = *item;
        local.color = (Clay_Color){ 255, 255, 255, 255 };
        local.baseline = (float)top / scale;
        local.top = (float)pad / scale;
        local.height = (float)height / scale;
        moved.x = ((float)left + (float)key.phase * 0.25f) / scale;
        Tvg_Paint paint = NULL;
        if (item->kind == GRID_BOX) {
            BoxPath path;
            if (new_box_path(&local, &path, local.color)) {
                box_add(&path, item->code, (BoxCell){ left, pad, left + width, pad + height });
                box_finish(&path);
                paint = path.shape;
            }
        } else if (item->kind == GRID_MARK) {
            paint = grid_mark(&local, &moved);
        } else {
            paint = grid_plain(&local, &moved) ? grid_run(&local, moved.chars, moved.length, moved.x)
                                               : grid_glyph(&local, &moved);
        }
        if (!paint) return;
        mask = glyph_layer_add(g->layer, &key, paint, left, top, width + 2 * pad, height + 2 * pad);
        if (!mask) return;
    }
    glyph_layer_put(g->layer, mask, x, row, color);
}

// Lo mismo como figuras de la escena.
static void shape_item(Grid *g, const GridItem *item) {
    if (item->kind == GRID_BOX) {
        float shade = box_shade(item->code);
        BoxPath *path = shade < 1.0f ? &g->shades[item->code - 0x2591] : &g->boxes;
        Clay_Color color = g->color;
        color.a *= shade;
        if (path->shape || new_box_path(g, path, color)) box_add(path, item->code, grid_cell(g, item));
        return;
    }
    Tvg_Paint paint = item->kind == GRID_MARK ? grid_mark(g, item) : grid_glyph(g, item);
    if (paint) tvg_scene_add(g->parent, paint);
}

static void add_grid_text(TramaRenderer *renderer, Tvg_Paint parent, GlyphLayer *layer, const Face *face,
                          const TramaFontMetrics *metrics, const char *chars, size_t length, float font_size, float x,
                          float baseline, Clay_Color color, uint16_t font_id) {
    float glyph_height = metrics->ascent + metrics->descent;
    float height = fmaxf(font_size, glyph_height + metrics->line_gap);   // como trama_renderer_measure_text
    Grid g = {
        .renderer = renderer, .parent = parent, .layer = layer, .face = face, .metrics = metrics,
        .ascent = face_metrics(renderer, face, font_size)->ascent, .font_size = font_size, .x = x,
        .cell = face->cell * font_size, .top = baseline - metrics->ascent - (height - glyph_height) * 0.5f,
        .height = height, .baseline = roundf(baseline * renderer->scale) / renderer->scale,
        .stretch = crisp_stretch(renderer, metrics), .color = color, .font_id = font_id,
    };
    const char *end = chars + length;
    const char *run = NULL, *run_end = NULL;   // letras seguidas que van en un solo texto
    size_t column = 0, run_column = 0;
    uint32_t letter = 0;       // la última, para los acentos
    int letter_cells = 1;
    while (chars < end) {
        const char *start = chars;
        uint32_t code = (unsigned char)*chars < 0x80 ? (uint32_t)(unsigned char)*chars++ : trama_utf8_next(&chars);
        if (chars > end) chars = end;
        int cells = code < 0x80 ? 1 : cell_width(code);
        GridItem item = {
            .kind = cells == 0 ? GRID_MARK : box_glyph(code) ? GRID_BOX : GRID_LETTER,
            .chars = start, .length = (size_t)(chars - start), .code = code,
            .x = grid_x(&g, column), .cells = cells,
        };
        column += (size_t)cells;
        if (code == ' ') {
            letter = 0;
            letter_cells = 1;
            continue;
        }
        if (cells == 0) {
            if (grid_hidden(code)) continue;
            item.cells = letter_cells;
            item.letter = letter;
            item.x -= (float)letter_cells * g.cell;   // la letra puede ser del trozo de antes
        } else {
            letter = code;
            letter_cells = cells;
        }
        if (layer) {
            layer_item(&g, &item);
        } else if (grid_plain(&g, &item)) {
            if (!run) {
                run = start;
                run_column = column - 1;
            }
            run_end = chars;
            continue;
        } else {
            if (run) {
                Tvg_Paint text = grid_run(&g, run, (size_t)(run_end - run), grid_x(&g, run_column));
                if (text) tvg_scene_add(parent, text);
                run = NULL;
            }
            shape_item(&g, &item);
        }
    }
    if (run) {
        Tvg_Paint text = grid_run(&g, run, (size_t)(run_end - run), grid_x(&g, run_column));
        if (text) tvg_scene_add(parent, text);
    }
    BoxPath *paths[] = { &g.boxes, &g.shades[0], &g.shades[1], &g.shades[2] };
    for (size_t i = 0; i < 4; i++) {
        if (!paths[i]->shape) continue;
        box_finish(paths[i]);
        tvg_scene_add(parent, paths[i]->shape);
    }
}

// Dibuja `chars` con la línea base en `baseline`, en la fuente `font_id`; lo
// que esa fuente no tiene, con otra.
static void add_text_font(
    TramaRenderer *renderer,
    Tvg_Paint parent,
    const char *chars,
    size_t length,
    float font_size,
    float x,
    float baseline,
    Clay_Color color,
    uint16_t font_id,
    GlyphLayer *layer
) {
    if (length == 0 || color.a <= 0.0f) {
        return;
    }
    Face face = face_for(renderer, font_id);
    const TramaFontMetrics *metrics = line_metrics(renderer, &face, font_size);
    if (face.cell > 0.0f) {
        add_grid_text(renderer, parent, layer, &face, metrics, chars, length, font_size, x, baseline, color, font_id);
        return;
    }
    TextCopy copy;
    const char *cursor = text_copy(&copy, chars, length);
    if (!cursor) {
        return;
    }
    // La línea base, en un píxel entero: ahí se apoyan casi todas las letras.
    baseline = roundf(baseline * renderer->scale) / renderer->scale;
    float stretch = crisp_stretch(renderer, metrics);
    // El origen del texto en ThorVG es la parte de arriba de la línea.
    float top = baseline - metrics->ascent;
    bool plain = plain_ascii(cursor);
    TextRun run = { .chars = cursor, .length = length };
    while (plain || next_run(renderer, &face, &cursor, &run)) {
        bool last = plain || !*cursor;
        TextCopy piece;
        const char *terminated = run.hidden ? NULL : text_copy(&piece, run.chars, run.length);
        if (terminated) {
            Face other = run.font ? fallback_face(run.font) : face;
            Tvg_Paint text = new_text(&other, terminated, font_size, color);
            if (text) {
                float y = run.font ? baseline - face_metrics(renderer, &other, font_size)->ascent : top;
                if (run.font && face.mono) {
                    place_in_cell(text, run.code, x, top, run_width(&face, &run, font_size),
                                  metrics->ascent + metrics->descent + metrics->line_gap, y);
                } else if (run.font) {
                    tvg_paint_translate(text, x, y);
                } else {
                    Tvg_Matrix matrix = { 1.0f, 0.0f, x, 0.0f, stretch, baseline - metrics->ascent * stretch,
                                          0.0f, 0.0f, 1.0f };
                    tvg_paint_set_transform(text, &matrix);
                }
                tvg_scene_add(parent, text);
            }
            text_copy_free(&piece);
        }
        if (last) break;
        x += run_width(&face, &run, font_size);
    }
    text_copy_free(&copy);
}

static void add_text(TramaRenderer *renderer, Tvg_Paint parent, const char *chars, size_t length, float font_size,
                     float x, float baseline, Clay_Color color) {
    add_text_font(renderer, parent, chars, length, font_size, x, baseline, color, 0, NULL);
}

// ---------------------------------------------------------------------------
// Zonas que cambian
// ---------------------------------------------------------------------------
//
// Al dibujar, cada orden deja una huella: un número con todo lo que la hace
// verse como se ve (caja, colores, texto, imagen, sombra, y los recortes y
// transformaciones en que está) y el rectángulo de pantalla que pinta. Se
// comparan con las del frame anterior: lo que pintan las huellas que solo
// están en uno de los dos es lo que cambió. Si nada cambió, no se pinta ni
// se presenta; si no, ThorVG pinta solo esa zona (viewport del canvas).

typedef struct {
    uint64_t hash;
    float x0, y0, x1, y1;   // unidades lógicas, ya en pantalla
    bool blur;              // sombra difuminada: o se repinta entera o nada
} Mark;

typedef struct {
    uint64_t hash;
    uint32_t count;         // 0: libre
    uint32_t mark;          // índice en previous
} MarkSlot;

struct TramaDamage {
    Mark *marks, *previous;
    size_t count, previous_count, capacity, previous_capacity;
    MarkSlot *slots;
    size_t slot_capacity;
    uint64_t order, previous_order;   // la secuencia entera (cambia si solo cambia el orden)
    uint64_t key, previous_key;       // tamaño, escala y tema: si cambian, todo
    bool valid;                       // hay un frame anterior con el que comparar
    bool failed;                      // sin memoria en este frame: todo
};

#define HASH_SEED 0xcbf29ce484222325ull

static uint64_t hash_bytes(uint64_t h, const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) {
        h ^= bytes[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static uint64_t hash_u64(uint64_t h, uint64_t value) {
    h ^= value + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdull;
    return h ^ (h >> 33);
}

static uint64_t hash_float(uint64_t h, float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    return hash_u64(h, bits);
}

static uint64_t hash_color(uint64_t h, Clay_Color c) {
    return hash_float(hash_float(hash_float(hash_float(h, c.r), c.g), c.b), c.a);
}

static uint64_t hash_box(uint64_t h, Clay_BoundingBox b) {
    return hash_float(hash_float(hash_float(hash_float(h, b.x), b.y), b.width), b.height);
}

static void damage_begin(TramaRenderer *renderer) {
    struct TramaDamage *d = renderer->damage;
    if (!d) return;
    d->count = 0;
    d->order = HASH_SEED;
    d->failed = false;
    const TramaTheme *theme = trama_theme_get();
    uint64_t key = hash_bytes(HASH_SEED, theme, sizeof(*theme));
    key = hash_u64(key, (uint64_t)renderer->pixel_width << 32 | (uint32_t)renderer->pixel_height);
    d->key = hash_float(key, renderer->scale);
}

// Recortes y transformaciones abiertos (ver render_commands): la matriz
// acumulada (lógico → pantalla), el recorte en pantalla y su huella.
typedef struct {
    float m[6];             // x' = m0 x + m1 y + m2; y' = m3 x + m4 y + m5
    float clip[4];          // x0, y0, x1, y1
    uint64_t state;
} MarkState;

static void mark_rect(TramaRenderer *renderer, const MarkState *state, uint64_t hash,
                      float x0, float y0, float x1, float y1, bool blur) {
    struct TramaDamage *d = renderer->damage;
    if (!d || d->failed) return;
    const float *m = state->m;
    float xs[4] = { x0, x1, x0, x1 }, ys[4] = { y0, y0, y1, y1 };
    float rx0 = INFINITY, ry0 = INFINITY, rx1 = -INFINITY, ry1 = -INFINITY;
    for (int k = 0; k < 4; k++) {
        float px = m[0] * xs[k] + m[1] * ys[k] + m[2];
        float py = m[3] * xs[k] + m[4] * ys[k] + m[5];
        rx0 = fminf(rx0, px); ry0 = fminf(ry0, py);
        rx1 = fmaxf(rx1, px); ry1 = fmaxf(ry1, py);
    }
    rx0 = fmaxf(rx0, state->clip[0]); ry0 = fmaxf(ry0, state->clip[1]);
    rx1 = fminf(rx1, state->clip[2]); ry1 = fminf(ry1, state->clip[3]);
    if (!(rx1 > rx0 && ry1 > ry0)) return;   // no se ve: no importa si cambia
    hash = hash_u64(state->state, hash);
    if (d->count == d->capacity) {
        size_t capacity = d->capacity ? d->capacity * 2 : 256;
        Mark *marks = realloc(d->marks, capacity * sizeof(*marks));
        if (!marks) {
            d->failed = true;
            return;
        }
        d->marks = marks;
        d->capacity = capacity;
    }
    d->marks[d->count++] = (Mark){ hash, rx0, ry0, rx1, ry1, blur };
    d->order = hash_u64(d->order, hash);
}

typedef struct {
    float x0, y0, x1, y1;
} Area;

static bool area_empty(Area a) { return !(a.x1 > a.x0 && a.y1 > a.y0); }

static void area_add(Area *a, float x0, float y0, float x1, float y1) {
    if (area_empty(*a)) {
        *a = (Area){ x0, y0, x1, y1 };
        return;
    }
    a->x0 = fminf(a->x0, x0); a->y0 = fminf(a->y0, y0);
    a->x1 = fmaxf(a->x1, x1); a->y1 = fmaxf(a->y1, y1);
}

static bool area_overlaps(Area a, Area b, float gap) {
    return a.x0 < b.x1 + gap && b.x0 < a.x1 + gap && a.y0 < b.y1 + gap && b.y0 < a.y1 + gap;
}

static float area_size(Area a) { return area_empty(a) ? 0.0f : (a.x1 - a.x0) * (a.y1 - a.y0); }

static Area area_union(Area a, Area b) {
    area_add(&a, b.x0, b.y0, b.x1, b.y1);
    return a;
}

// Zonas separadas que cambiaron (unidades lógicas): las que se tocan o
// están muy cerca se juntan; si hay demasiadas, se juntan las dos que menos
// área añaden.
typedef struct {
    Area items[TRAMA_RENDER_REGIONS];
    int count;
} Areas;

static void areas_add(Areas *areas, Area r) {
    if (area_empty(r)) return;
    for (bool merged = true; merged;) {
        merged = false;
        for (int i = 0; i < areas->count; i++) {
            if (!area_overlaps(areas->items[i], r, 8.0f)) continue;
            r = area_union(r, areas->items[i]);
            areas->items[i] = areas->items[--areas->count];
            merged = true;
            break;
        }
    }
    if (areas->count < TRAMA_RENDER_REGIONS) {
        areas->items[areas->count++] = r;
        return;
    }
    int best = 0;
    float best_cost = INFINITY;
    for (int i = 0; i < areas->count; i++) {
        Area u = area_union(areas->items[i], r);
        float cost = area_size(u) - area_size(areas->items[i]) - area_size(r);
        if (cost < best_cost) {
            best_cost = cost;
            best = i;
        }
    }
    Area u = area_union(areas->items[best], r);
    areas->items[best] = areas->items[--areas->count];
    areas_add(areas, u);   // puede tocar a otras
}

static bool damage_compare(struct TramaDamage *d, Areas *areas) {
    size_t needed = 16;
    while (needed < d->previous_count * 2) needed *= 2;
    if (needed > d->slot_capacity) {
        MarkSlot *slots = realloc(d->slots, needed * sizeof(*slots));
        if (!slots) return false;
        d->slots = slots;
        d->slot_capacity = needed;
    }
    size_t mask = needed - 1;
    memset(d->slots, 0, needed * sizeof(*d->slots));
    for (size_t i = 0; i < d->previous_count; i++) {
        uint64_t h = d->previous[i].hash;
        for (size_t at = (size_t)h & mask;; at = (at + 1) & mask) {
            MarkSlot *slot = &d->slots[at];
            if (slot->count == 0) {
                *slot = (MarkSlot){ h, 1, (uint32_t)i };
                break;
            }
            if (slot->hash == h) {
                slot->count++;
                break;
            }
        }
    }
    for (size_t i = 0; i < d->count; i++) {
        const Mark *mark = &d->marks[i];
        bool found = false;
        for (size_t at = (size_t)mark->hash & mask;; at = (at + 1) & mask) {
            MarkSlot *slot = &d->slots[at];
            if (slot->count == 0 && slot->hash == 0) break;
            if (slot->hash == mark->hash) {
                if (slot->count > 0) {
                    slot->count--;
                    found = true;
                }
                break;
            }
        }
        if (!found) areas_add(areas, (Area){ mark->x0, mark->y0, mark->x1, mark->y1 });
    }
    for (size_t at = 0; at < needed; at++) {
        if (d->slots[at].count == 0) continue;
        // Las que ya no están (o están menos veces): lo que pintaban se borra.
        const Mark *gone = &d->previous[d->slots[at].mark];
        areas_add(areas, (Area){ gone->x0, gone->y0, gone->x1, gone->y1 });
    }
    return true;
}

// Una sombra difuminada que toca una zona se repinta entera (el desenfoque
// necesita lo de alrededor); eso puede agrandar la zona y tocar otras.
static bool damage_grow_blurs(const Mark *marks, size_t count, Areas *areas) {
    bool grew = false;
    for (size_t i = 0; i < count; i++) {
        const Mark *m = &marks[i];
        if (!m->blur) continue;
        Area r = { m->x0, m->y0, m->x1, m->y1 };
        for (int k = 0; k < areas->count; k++) {
            Area a = areas->items[k];
            if (!area_overlaps(a, r, 0.0f)) continue;
            if (r.x0 < a.x0 || r.y0 < a.y0 || r.x1 > a.x1 || r.y1 > a.y1) {
                areas_add(areas, r);
                grew = true;
            }
            break;
        }
    }
    return grew;
}

static bool region_overlaps(TramaRegion a, TramaRegion b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

static TramaRegion region_union(TramaRegion a, TramaRegion b) {
    int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    int x1 = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    int y1 = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    return (TramaRegion){ x0, y0, x1 - x0, y1 - y0 };
}

// Qué hay que repintar (renderer->regions, en píxeles) y deja este frame
// como el anterior.
static void damage_finish(TramaRenderer *renderer) {
    TramaRegion all = { 0, 0, renderer->pixel_width, renderer->pixel_height };
    struct TramaDamage *d = renderer->damage;
    bool full = !d || !renderer->partial || renderer->redraw_all || d->failed || !d->valid ||
                d->key != d->previous_key;
    Areas areas = { .count = 0 };
    if (!full && !damage_compare(d, &areas)) full = true;
    if (!full && areas.count == 0 && d->order != d->previous_order) full = true;   // solo cambió el orden
    if (!full && areas.count > 0) {
        for (int round = 0; round < 8; round++) {
            bool grew = damage_grow_blurs(d->marks, d->count, &areas);
            grew |= damage_grow_blurs(d->previous, d->previous_count, &areas);
            if (!grew) break;
        }
    }

    if (d) {
        // Este frame pasa a ser el anterior.
        Mark *marks = d->previous;
        size_t capacity = d->previous_capacity;
        d->previous = d->marks;
        d->previous_capacity = d->capacity;
        d->previous_count = d->failed ? 0 : d->count;
        d->marks = marks;
        d->capacity = capacity;
        d->previous_order = d->order;
        d->previous_key = d->key;
        d->valid = !d->failed;
    }
    renderer->redraw_all = false;
    renderer->region_count = 0;
    renderer->changed = (TramaRegion){ 0 };
    if (full) {
        renderer->regions[renderer->region_count++] = all;
        renderer->changed = all;
        return;
    }
    // Con la GPU se pinta en la ventana, que después de mostrarla no
    // guarda lo de antes: todo o nada (pintar es barato; lo que se ahorra es
    // no pintar ni mostrar cuando nada cambió).
    if (renderer->gpu) {
        if (areas.count > 0) {
            renderer->regions[renderer->region_count++] = all;
            renderer->changed = all;
        }
        return;
    }
    // A píxeles, con margen para el suavizado de los bordes; las que se
    // pisan después de redondear se juntan.
    float scale = renderer->scale;
    double total = 0.0;
    for (int i = 0; i < areas.count; i++) {
        Area a = areas.items[i];
        int x0 = (int)floorf(a.x0 * scale) - 2, y0 = (int)floorf(a.y0 * scale) - 2;
        int x1 = (int)ceilf(a.x1 * scale) + 2, y1 = (int)ceilf(a.y1 * scale) + 2;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > renderer->pixel_width) x1 = renderer->pixel_width;
        if (y1 > renderer->pixel_height) y1 = renderer->pixel_height;
        if (x1 <= x0 || y1 <= y0) continue;
        TramaRegion r = { x0, y0, x1 - x0, y1 - y0 };
        for (int k = 0; k < renderer->region_count;) {
            if (!region_overlaps(renderer->regions[k], r)) {
                k++;
                continue;
            }
            r = region_union(r, renderer->regions[k]);
            renderer->regions[k] = renderer->regions[--renderer->region_count];
            k = 0;
        }
        renderer->regions[renderer->region_count++] = r;
    }
    for (int i = 0; i < renderer->region_count; i++) {
        TramaRegion r = renderer->regions[i];
        total += (double)r.width * r.height;
        renderer->changed = i == 0 ? r : region_union(renderer->changed, r);
    }
    // Casi todo: más simple (y no más lento) pintarlo todo de una vez.
    if (total > 0.6 * (double)renderer->pixel_width * renderer->pixel_height) {
        renderer->region_count = 1;
        renderer->regions[0] = all;
        renderer->changed = all;
    }
}

// ---------------------------------------------------------------------------
// Comandos de Clay
// ---------------------------------------------------------------------------

static Tvg_Paint push_clip(Tvg_Paint parent, float x, float y, float width, float height, float radius) {
    Tvg_Paint scene = tvg_scene_new();
    Tvg_Paint clip = tvg_shape_new();
    if (!scene || !clip) {
        if (scene) tvg_paint_rel(scene);
        if (clip) tvg_paint_rel(clip);
        return NULL;
    }
    width = fmaxf(0.0f, width);
    height = fmaxf(0.0f, height);
    radius = fminf(fmaxf(0.0f, radius), fminf(width, height) / 2.0f);   // las esquinas del elemento
    tvg_shape_append_rect(clip, x, y, width, height, radius, radius, true);
    tvg_paint_set_clip(scene, clip);
    tvg_scene_add(parent, scene);
    return scene;
}

static size_t text_line_offset(const Clay_TextRenderData *data, const TramaTextRenderState *state) {
    if (data->stringContents.baseChars == state->source_text &&
        data->stringContents.chars >= data->stringContents.baseChars) {
        return (size_t)(data->stringContents.chars - data->stringContents.baseChars);
    }
    return 0;
}

// ¿Este texto puede ir en un bloque de letras ya dibujadas (glyph_layer.h)? Es
// de ancho fijo y no muy grande: una letra enorme sale igual de bien (y sin
// gastar memoria) como figura.
static bool layered_text(TramaRenderer *renderer, const Clay_RenderCommand *command) {
    if (!renderer->glyphs || command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) return false;
    const Clay_TextRenderData *data = &command->renderData.text;
    return (data->fontId & TRAMA_FONT_MONO) && (float)data->fontSize * renderer->scale <= 64.0f &&
        face_for(renderer, data->fontId).cell > 0.0f;
}

// Un rectángulo liso, en el bloque de texto si hay uno abierto.
static void paint_rect(TramaRenderer *renderer, GlyphLayer *layer, Tvg_Paint parent, Clay_BoundingBox box,
                       Clay_Color color) {
    if (!layer) {
        add_rect(parent, box.x, box.y, box.width, box.height, 0.0f, color);
        return;
    }
    float scale = renderer->scale;
    glyph_layer_rect(layer, (int)lroundf(box.x * scale), (int)lroundf(box.y * scale),
                     (int)lroundf((box.x + box.width) * scale), (int)lroundf((box.y + box.height) * scale), color);
}

// `layer`: NULL, o el bloque al que va.
static void render_text_command(
    TramaRenderer *renderer,
    Tvg_Paint parent,
    GlyphLayer *layer,
    const Clay_RenderCommand *command
) {
    Clay_TextRenderData data = command->renderData.text;
    Clay_BoundingBox box = command->boundingBox;
    const TramaTextRenderState *state = command->userData;
    const char *chars = data.stringContents.chars;
    size_t length = (size_t)data.stringContents.length;
    float font_size = (float)data.fontSize;

    if (state && state->selectable && state->selection_end > state->selection_start) {
        size_t line_start = state->source_offset + text_line_offset(&data, state);
        size_t line_end = line_start + length;
        size_t selected_start = state->selection_start > line_start ? state->selection_start : line_start;
        size_t selected_end = state->selection_end < line_end ? state->selection_end : line_end;
        if (selected_end > selected_start) {
            float x_start = measure_prefix(renderer, chars, selected_start - line_start, font_size, data.fontId);
            float x_end = measure_prefix(renderer, chars, selected_end - line_start, font_size, data.fontId);
            Clay_BoundingBox marked = snap_box((Clay_BoundingBox){
                box.x + x_start, box.y, fmaxf(0.0f, x_end - x_start), box.height }, renderer->scale);
            paint_rect(renderer, layer, parent, marked, trama_theme_get()->selection);
        }
    }

    Face face = face_for(renderer, data.fontId);
    const TramaFontMetrics *metrics = line_metrics(renderer, &face, font_size);
    float glyph_height = metrics->ascent + metrics->descent;
    float line_gap = fmaxf(0.0f, box.height - glyph_height);
    float baseline = box.y + line_gap * 0.5f + metrics->ascent;
    add_text_font(renderer, parent, chars, length, font_size, box.x, baseline, data.textColor, data.fontId, layer);

    for (int i = 0; state && i < 2; i++) {
        if (i == 0 ? !state->underline : !state->strike) continue;
        float y = i == 0 ? baseline + fmaxf(1.0f, metrics->descent * 0.35f)
                         : baseline - (metrics->x_height > 0.0f ? metrics->x_height : metrics->ascent * 0.7f) * 0.5f;
        Clay_BoundingBox line = snap_box((Clay_BoundingBox){ box.x, y, box.width, 1.25f }, renderer->scale);
        paint_rect(renderer, layer, parent, line, data.textColor);
    }
    if (state && state->caret) {
        float caret_x = box.x;
        if (length > 0) {
            size_t line_offset = text_line_offset(&data, state);
            size_t prefix = state->caret_offset > line_offset ? state->caret_offset - line_offset : 0;
            if (prefix > length) {
                prefix = length;
            }
            caret_x += measure_prefix(renderer, chars, prefix, font_size, data.fontId);
        }
        Clay_BoundingBox caret = snap_box((Clay_BoundingBox){
            caret_x, baseline - metrics->ascent, 1.0f, fmaxf(1.0f, glyph_height) }, renderer->scale);
        paint_rect(renderer, layer, parent, caret, data.textColor);
    }
}

// Botón de play sobre un video en pausa.
static void render_play_badge(Tvg_Paint parent, Clay_BoundingBox box) {
    float diameter = fminf(64.0f, fminf(box.width, box.height) * 0.4f);
    if (diameter < 12.0f) {
        return;
    }
    float cx = box.x + box.width / 2.0f;
    float cy = box.y + box.height / 2.0f;
    Tvg_Paint circle = tvg_shape_new();
    tvg_shape_append_circle(circle, cx, cy, diameter / 2.0f, diameter / 2.0f, true);
    tvg_shape_set_fill_color(circle, 0, 0, 0, 150);
    tvg_scene_add(parent, circle);

    float side = diameter * 0.36f;
    Tvg_Paint triangle = tvg_shape_new();
    tvg_shape_move_to(triangle, cx - side * 0.4f, cy - side * 0.6f);
    tvg_shape_line_to(triangle, cx + side * 0.65f, cy);
    tvg_shape_line_to(triangle, cx - side * 0.4f, cy + side * 0.6f);
    tvg_shape_close(triangle);
    tvg_shape_set_fill_color(triangle, 255, 255, 255, 235);
    tvg_scene_add(parent, triangle);
}

static void render_image_command(Tvg_Paint parent, const Clay_RenderCommand *command) {
    const TramaImageResource *image = command->renderData.image.imageData;
    Clay_BoundingBox box = command->boundingBox;
    if (!image || box.width <= 0.0f || box.height <= 0.0f) {
        return;
    }
    if (!image->picture) {
        // Video sin su primer cuadro todavía.
        add_rect(parent, box.x, box.y, box.width, box.height, 0.0f, (Clay_Color){ 0, 0, 0, 255 });
        return;
    }
    float image_width = (float)image->width;
    float image_height = (float)image->height;
    float x = box.x;
    float y = box.y;
    float width = box.width;
    float height = box.height;
    Tvg_Paint target = parent;
    if (image->fit == TRAMA_IMAGE_FIT_CONTAIN) {
        float scale = fminf(box.width / image_width, box.height / image_height);
        width = image_width * scale;
        height = image_height * scale;
        x += (box.width - width) / 2.0f;
        y += (box.height - height) / 2.0f;
    } else if (image->fit == TRAMA_IMAGE_FIT_COVER) {
        float scale = fmaxf(box.width / image_width, box.height / image_height);
        width = image_width * scale;
        height = image_height * scale;
        x += (box.width - width) / 2.0f;
        y += (box.height - height) / 2.0f;
        Tvg_Paint clipped = push_clip(parent, box.x, box.y, box.width, box.height, 0.0f);
        if (clipped) {
            target = clipped;
        }
    }
    // La copia comparte los píxeles con la original (no se vuelve a decodificar).
    Tvg_Paint picture = tvg_paint_duplicate(image->picture);
    if (!picture) {
        return;
    }
    tvg_picture_set_size(picture, width, height);
    tvg_paint_translate(picture, x, y);
    // Opacidad del elemento: ui_motion.c pone un tinte blanco con ese alfa.
    Clay_Color tint = command->renderData.image.backgroundColor;
    if (tint.r == 255.0f && tint.g == 255.0f && tint.b == 255.0f && tint.a < 255.0f) {
        tvg_paint_set_opacity(picture, (uint8_t)tint.a);
    }
    tvg_scene_add(target, picture);

    if (image->video && trama_video_has_controls(image->video) &&
        !trama_video_playing(image->video)) {
        render_play_badge(parent, box);
    }
}

static void render_border_command(Tvg_Paint parent, const Clay_RenderCommand *command, float scale) {
    Clay_BorderRenderData data = command->renderData.border;
    Clay_BoundingBox box = command->boundingBox;
    float left = snap_length((float)data.width.left, scale);
    float right = snap_length((float)data.width.right, scale);
    float top = snap_length((float)data.width.top, scale);
    float bottom = snap_length((float)data.width.bottom, scale);
    float radius = data.cornerRadius.topLeft;
    if (left > 0.0f && left == right && left == top && left == bottom) {
        // Borde uniforme: un trazo centrado dentro de la caja que sigue la
        // misma forma que el fondo (redondeada o no).
        float half = left / 2.0f;
        float width = fmaxf(0.0f, box.width - left);
        float height = fmaxf(0.0f, box.height - left);
        float r = fminf(fmaxf(0.0f, radius - half), fminf(width, height) / 2.0f);
        Tvg_Paint outline = tvg_shape_new();
        tvg_shape_append_rect(outline, box.x + half, box.y + half, width, height, r, r, true);
        tvg_shape_set_stroke_width(outline, left);
        tvg_shape_set_stroke_color(
            outline,
            (uint8_t)data.color.r,
            (uint8_t)data.color.g,
            (uint8_t)data.color.b,
            (uint8_t)data.color.a
        );
        tvg_scene_add(parent, outline);
        return;
    }
    add_rect(parent, box.x, box.y, box.width, top, 0.0f, data.color);
    add_rect(parent, box.x, box.y + box.height - bottom, box.width, bottom, 0.0f, data.color);
    add_rect(parent, box.x, box.y + top, left, fmaxf(0.0f, box.height - top - bottom), 0.0f, data.color);
    add_rect(
        parent,
        box.x + box.width - right,
        box.y + top,
        right,
        fmaxf(0.0f, box.height - top - bottom),
        0.0f,
        data.color
    );
}

// <canvas>: las líneas y, encima, un círculo por punto. Los del mismo color van en una
// sola figura (tabla de colores por lienzo), así mil puntos con pocos colores son pocas
// figuras para ThorVG.
#define CANVAS_COLOR_SLOTS 256

typedef struct CanvasShapes {
    Tvg_Paint scene;
    uint32_t colors[CANVAS_COLOR_SLOTS];
    Tvg_Paint shapes[CANVAS_COLOR_SLOTS];
} CanvasShapes;

static Tvg_Paint canvas_new_shape(CanvasShapes *canvas, uint32_t color) {
    Tvg_Paint shape = tvg_shape_new();
    if (!shape) return NULL;
    tvg_shape_set_fill_color(shape, (uint8_t)(color >> 24), (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color);
    tvg_scene_add(canvas->scene, shape);
    return shape;
}

static Tvg_Paint canvas_shape(CanvasShapes *canvas, uint32_t color) {
    uint32_t h = (color * 2654435761u) >> 24;
    for (int probe = 0; probe < CANVAS_COLOR_SLOTS; probe++) {
        uint32_t slot = (h + (uint32_t)probe) & (CANVAS_COLOR_SLOTS - 1);
        if (!canvas->shapes[slot]) {
            canvas->colors[slot] = color;
            return canvas->shapes[slot] = canvas_new_shape(canvas, color);
        }
        if (canvas->colors[slot] == color) return canvas->shapes[slot];
    }
    return canvas_new_shape(canvas, color);   // la tabla está llena: una figura suelta
}

static bool canvas_outside(float low, float high, float size) { return !(high >= 0.0f && low <= size); }

// Una línea es un rectángulo girado. Todos se recorren en el mismo sentido: donde se
// cruzan dos del mismo color no queda un hueco.
static void canvas_line(CanvasShapes *canvas, const TramaPoint *a, const TramaPoint *b, Clay_BoundingBox box) {
    float r = a->radius < 0.25f ? 0.25f : a->radius;
    float dx = b->x - a->x, dy = b->y - a->y, length = hypotf(dx, dy);
    if ((a->color & 0xFFu) == 0 || !(length > 0.0f) || !isfinite(length) ||
        canvas_outside(fminf(a->x, b->x) - r, fmaxf(a->x, b->x) + r, box.width) ||
        canvas_outside(fminf(a->y, b->y) - r, fmaxf(a->y, b->y) + r, box.height)) return;
    Tvg_Paint shape = canvas_shape(canvas, a->color);
    if (!shape) return;
    float nx = -dy / length * r, ny = dx / length * r;
    float ax = box.x + a->x, ay = box.y + a->y, bx = box.x + b->x, by = box.y + b->y;
    tvg_shape_move_to(shape, ax + nx, ay + ny);
    tvg_shape_line_to(shape, bx + nx, by + ny);
    tvg_shape_line_to(shape, bx - nx, by - ny);
    tvg_shape_line_to(shape, ax - nx, ay - ny);
    tvg_shape_close(shape);
}

static void render_canvas_command(Tvg_Paint parent, const Clay_RenderCommand *command) {
    const TramaCanvasDraw *draw = command->renderData.custom.customData;
    Clay_BoundingBox box = command->boundingBox;
    if (!draw || (!draw->count && !draw->line_count) || box.width <= 0.0f || box.height <= 0.0f) return;
    if (draw->opacity <= 0.0f) return;
    Tvg_Paint clipped = push_clip(parent, box.x, box.y, box.width, box.height, 0.0f);
    if (!clipped) return;
    if (draw->opacity < 1.0f) tvg_paint_set_opacity(clipped, (uint8_t)(draw->opacity * 255.0f));
    CanvasShapes canvas = { .scene = clipped };
    for (size_t i = 0; i < draw->line_count; i++) {
        canvas_line(&canvas, &draw->lines[2 * i], &draw->lines[2 * i + 1], box);
    }
    // Un punto del color de una línea no puede ir en su figura: quedaría debajo de otras.
    if (draw->line_count) memset(canvas.shapes, 0, sizeof canvas.shapes);
    for (size_t i = 0; i < draw->count; i++) {
        const TramaPoint *p = &draw->points[i];
        float r = p->radius < 0.5f ? 0.5f : p->radius;
        if ((p->color & 0xFFu) == 0 || canvas_outside(p->x - r, p->x + r, box.width) ||
            canvas_outside(p->y - r, p->y + r, box.height)) continue;   // invisible o fuera
        Tvg_Paint shape = canvas_shape(&canvas, p->color);
        if (shape) tvg_shape_append_circle(shape, box.x + p->x, box.y + p->y, r, r, true);
    }
}

// Sombra de una caja (shadow="md"): la caja agrandada o encogida (spread),
// bajada (offset_y) y difuminada con un desenfoque gaussiano (blur, como en
// CSS: unas dos sigmas).
static void render_shadow(Tvg_Paint parent, Clay_BoundingBox box, float radius, const TramaShadowDraw *shadow) {
    if (shadow->color.a < 0.5f) return;
    float width = box.width + 2.0f * shadow->spread;
    float height = box.height + 2.0f * shadow->spread;
    if (width <= 0.0f || height <= 0.0f) return;
    Tvg_Paint scene = tvg_scene_new();
    if (!scene) return;
    float r = fminf(fmaxf(radius + shadow->spread, 0.0f), fminf(width, height) / 2.0f);
    Tvg_Paint shape = tvg_shape_new();
    if (!shape) {
        tvg_paint_rel(scene);
        return;
    }
    tvg_shape_append_rect(shape, box.x - shadow->spread, box.y + shadow->offset_y - shadow->spread,
                          width, height, r, r, true);
    set_fill(shape, shadow->color);
    tvg_scene_add(scene, shape);
    if (shadow->blur > 0.0f) tvg_scene_add_effect_gaussian_blur(scene, shadow->blur / 2.0f, 0, 0, 75);
    tvg_scene_add(parent, scene);
}

// Una escena con la transformación del elemento (alrededor del centro de
// su caja): mover, girar y escalar. NULL si no hace falta o no hay memoria.
// Levantado (arrastrar y soltar): además se lleva su caja a (lift_x, lift_y).
static Tvg_Paint push_transform(Tvg_Paint parent, uint32_t element_id, float out[6], bool lifted,
                                float lift_x, float lift_y) {
    TramaTransform t = TRAMA_TRANSFORM_IDENTITY;
    if (!trama_ui_transform(element_id, &t) && !lifted) return NULL;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = element_id });
    if (!element.found) return NULL;
    Clay_BoundingBox box = element.boundingBox;
    float cx = box.x + box.width / 2.0f;
    float cy = box.y + box.height / 2.0f;
    float tx = t.x + t.rel_x * box.width;
    float ty = t.y + t.rel_y * box.height;
    if (lifted) {
        tx += lift_x - box.x;
        ty += lift_y - box.y;
    }
    float radians = t.rotate * 3.14159265358979f / 180.0f;
    float c = cosf(radians) * t.scale, s = sinf(radians) * t.scale;
    // p' = R·S·(p - centro) + centro + movimiento
    Tvg_Matrix m = {
        c, -s, cx + tx - (c * cx - s * cy),
        s, c, cy + ty - (s * cx + c * cy),
        0.0f, 0.0f, 1.0f,
    };
    const float values[6] = { m.e11, m.e12, m.e13, m.e21, m.e22, m.e23 };
    memcpy(out, values, sizeof values);
    Tvg_Paint scene = tvg_scene_new();
    if (!scene) return NULL;
    tvg_paint_set_transform(scene, &m);
    tvg_scene_add(parent, scene);
    return scene;
}

// Lo abierto mientras se dibujan las órdenes: recortes (SCISSOR_START/END)
// y transformaciones (OVERLAY_COLOR_START/END). Clay cierra la
// transformación de un elemento que también recorta antes que su recorte:
// se marca cerrada y sale cuando queda arriba.
typedef struct {
    Tvg_Paint paint;
    bool transform;
    bool closed;
    MarkState marks;   // lo mismo para las huellas
    uint32_t clip_id;  // de quién es el recorte (0: no es un recorte)
} Layer;

// Huella de lo que hace verse así a una orden (sin su recorte ni su
// transformación, que pone mark_rect).
static uint64_t command_hash(const Clay_RenderCommand *command, bool own_clip) {
    uint64_t h = hash_u64(HASH_SEED, (uint64_t)command->commandType);
    h = hash_box(h, command->boundingBox);
    switch (command->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
            Clay_RectangleRenderData data = command->renderData.rectangle;
            h = hash_color(h, data.backgroundColor);
            h = hash_float(h, data.cornerRadius.topLeft);
            const TramaShadowDraw *shadow = command->userData;
            if (shadow && !own_clip) {
                h = hash_float(hash_float(hash_float(h, shadow->offset_y), shadow->blur), shadow->spread);
                h = hash_color(h, shadow->color);
            }
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_TEXT: {
            Clay_TextRenderData data = command->renderData.text;
            h = hash_bytes(h, data.stringContents.chars, (size_t)data.stringContents.length);
            h = hash_color(h, data.textColor);
            h = hash_u64(h, (uint64_t)data.fontSize << 32 | (uint64_t)data.fontId << 16 | data.letterSpacing);
            const TramaTextRenderState *state = command->userData;
            if (state) {
                h = hash_u64(h, (uint64_t)state->underline | (uint64_t)state->selectable << 1 |
                                (uint64_t)state->caret << 2 | (uint64_t)state->input << 3 |
                                (uint64_t)state->strike << 4);
                h = hash_u64(h, state->selection_start);
                h = hash_u64(h, state->selection_end);
                h = hash_u64(h, state->caret_offset);
                h = hash_u64(h, state->source_offset + text_line_offset(&data, state));
            }
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
            const TramaImageResource *image = command->renderData.image.imageData;
            h = hash_color(h, command->renderData.image.backgroundColor);
            if (image) {
                // Un video publica cada cuadro nuevo en otra figura (video.c).
                h = hash_u64(h, (uint64_t)(uintptr_t)image->picture);
                h = hash_u64(h, (uint64_t)image->fit << 1 |
                                (image->video && trama_video_has_controls(image->video) &&
                                 !trama_video_playing(image->video)));
            }
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_BORDER: {
            Clay_BorderRenderData data = command->renderData.border;
            h = hash_color(h, data.color);
            h = hash_float(h, data.cornerRadius.topLeft);
            h = hash_u64(h, (uint64_t)data.width.left << 48 | (uint64_t)data.width.right << 32 |
                            (uint64_t)data.width.top << 16 | data.width.bottom);
            break;
        }
        case CLAY_RENDER_COMMAND_TYPE_CUSTOM: {
            const TramaCanvasDraw *draw = command->renderData.custom.customData;
            if (draw) {
                h = hash_float(hash_u64(h, draw->count), draw->opacity);
                if (draw->points) h = hash_bytes(h, draw->points, draw->count * sizeof(*draw->points));
                h = hash_u64(h, draw->line_count);
                if (draw->lines) h = hash_bytes(h, draw->lines, 2 * draw->line_count * sizeof(*draw->lines));
            }
            break;
        }
        default:
            break;
    }
    return h;
}

// La huella de una orden que dibuja: lo que pinta puede salirse de su caja
// (sombras, letras que bajan o se inclinan, el cursor del texto).
static void mark_command(TramaRenderer *renderer, const MarkState *state, const Clay_RenderCommand *command,
                         bool own_clip) {
    if (!renderer->damage) return;
    Clay_BoundingBox box = command->boundingBox;
    float grow = 1.0f, top = 0.0f, bottom = 0.0f;
    bool blur = false;
    if (command->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
        grow = 2.0f + (float)command->renderData.text.fontSize * 0.3f;
    } else if (command->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && command->userData && !own_clip) {
        const TramaShadowDraw *shadow = command->userData;
        grow += fmaxf(0.0f, shadow->spread) + 1.5f * fmaxf(0.0f, shadow->blur);
        top = fminf(0.0f, shadow->offset_y);
        bottom = fmaxf(0.0f, shadow->offset_y);
        blur = shadow->blur > 0.0f;
    }
    mark_rect(renderer, state, command_hash(command, own_clip), box.x - grow, box.y - grow + top,
              box.x + box.width + grow, box.y + box.height + grow + bottom, blur);
}

// La sombra de un elemento que recorta lo suyo (va fuera del recorte).
static void mark_own_clip_shadow(TramaRenderer *renderer, const MarkState *state, const Clay_RenderCommand *rect) {
    if (!renderer->damage) return;
    const TramaShadowDraw *shadow = rect->userData;
    Clay_BoundingBox box = rect->boundingBox;
    float grow = 1.0f + fmaxf(0.0f, shadow->spread) + 1.5f * fmaxf(0.0f, shadow->blur);
    uint64_t h = hash_u64(command_hash(rect, false), 0x5348);   // "SH"
    mark_rect(renderer, state, h, box.x - grow, box.y - grow + fminf(0.0f, shadow->offset_y),
              box.x + box.width + grow, box.y + box.height + grow + fmaxf(0.0f, shadow->offset_y),
              shadow->blur > 0.0f);
}

static void mul_matrix(const float a[6], const float b[6], float out[6]) {
    // out = a · b (b se aplica primero)
    float r[6] = {
        a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4], a[0] * b[2] + a[1] * b[5] + a[2],
        a[3] * b[0] + a[4] * b[3], a[3] * b[1] + a[4] * b[4], a[3] * b[2] + a[4] * b[5] + a[5],
    };
    memcpy(out, r, sizeof r);
}

// ---------------------------------------------------------------------------
// Salidas (exit=)
// ---------------------------------------------------------------------------
//
// De cada elemento con exit= se guarda (con una referencia de ThorVG) la
// escena en la que se dibujó, con dónde estaba: la matriz y el recorte de
// fuera y su caja. Si en el frame siguiente ya no está, se copia esa escena
// (tvg_paint_duplicate: lo de antes se suelta al cambiar de frame) y la
// copia, el "fantasma", se dibuja encima de todo mientras se va: se
// desvanece, encoge o se desliza (trama_presence_sample) con la curva de su
// salida. No depende del documento, que ya puede haberse liberado.

#define TRAMA_MAX_GHOSTS 32

typedef struct {
    uint32_t id;
    Tvg_Paint paint;          // con una referencia nuestra
    float m[6];               // la matriz de fuera (local -> pantalla lógica)
    float clip[4];            // el recorte de fuera (x0, y0, x1, y1 en pantalla)
    Clay_BoundingBox box;     // su caja (en coordenadas locales)
    TramaPresence presence;
    TramaTransition transition;
} Capture;

typedef struct {
    Capture where;            // dónde estaba y cómo se va (where.paint: la copia)
    TramaMotion motion;       // 0 (en su sitio) -> 1 (se fue)
} Ghost;

struct TramaGhosts {
    Capture *now, *before;    // las de este frame y las del anterior
    size_t now_count, before_count, capacity;
    Ghost ghosts[TRAMA_MAX_GHOSTS];
    size_t ghost_count;
};

static void release_captures(Capture *captures, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (captures[i].paint) tvg_paint_unref(captures[i].paint, true);
    }
}

static void release_ghost(Ghost *ghost) {
    if (ghost->where.paint) tvg_paint_unref(ghost->where.paint, true);
    ghost->where.paint = NULL;
}

void trama_renderer_forget_ghosts(TramaRenderer *renderer) {
    struct TramaGhosts *g = renderer->ghosts;
    if (!g) return;
    release_captures(g->now, g->now_count);
    release_captures(g->before, g->before_count);
    for (size_t i = 0; i < g->ghost_count; i++) release_ghost(&g->ghosts[i]);
    g->now_count = g->before_count = g->ghost_count = 0;
}

static void free_ghosts(TramaRenderer *renderer) {
    trama_renderer_forget_ghosts(renderer);
    if (renderer->ghosts) {
        free(renderer->ghosts->now);
        free(renderer->ghosts->before);
        free(renderer->ghosts);
        renderer->ghosts = NULL;
    }
}

// Guarda la escena de un elemento con exit= (al abrirse su capa).
static void capture_exit(TramaRenderer *renderer, uint32_t id, Tvg_Paint scene, const MarkState *outer,
                         TramaPresence presence, const TramaTransition *transition) {
    if (!renderer->ghosts) {
        renderer->ghosts = calloc(1, sizeof *renderer->ghosts);
        if (!renderer->ghosts) return;
    }
    struct TramaGhosts *g = renderer->ghosts;
    if (g->now_count == g->capacity) {
        size_t capacity = g->capacity ? g->capacity * 2 : 16;
        Capture *now = realloc(g->now, capacity * sizeof *now);
        Capture *before = now ? realloc(g->before, capacity * sizeof *before) : NULL;
        if (now) g->now = now;
        if (!now || !before) return;
        g->before = before;
        g->capacity = capacity;
    }
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = id });
    if (!element.found) return;
    tvg_paint_ref(scene);
    Capture *c = &g->now[g->now_count++];
    *c = (Capture){ .id = id, .paint = scene, .box = element.boundingBox, .presence = presence,
                    .transition = *transition };
    memcpy(c->m, outer->m, sizeof c->m);
    memcpy(c->clip, outer->clip, sizeof c->clip);
}

static bool captured_now(const struct TramaGhosts *g, uint32_t id) {
    for (size_t i = 0; i < g->now_count; i++) {
        if (g->now[i].id == id) return true;
    }
    return false;
}

// Tras dibujar las órdenes: los que estaban y ya no están empiezan a irse;
// los que vuelven dejan de irse.
static void update_ghosts(struct TramaGhosts *g, double now) {
    for (size_t i = 0; i < g->ghost_count;) {
        if (captured_now(g, g->ghosts[i].where.id)) {
            release_ghost(&g->ghosts[i]);
            g->ghosts[i] = g->ghosts[--g->ghost_count];
        } else {
            i++;
        }
    }
    for (size_t i = 0; i < g->before_count; i++) {
        const Capture *gone = &g->before[i];
        if (captured_now(g, gone->id) || g->ghost_count >= TRAMA_MAX_GHOSTS) continue;
        Tvg_Paint copy = tvg_paint_duplicate(gone->paint);
        if (!copy) continue;
        tvg_paint_ref(copy);
        Ghost *ghost = &g->ghosts[g->ghost_count++];
        *ghost = (Ghost){ .where = *gone };
        ghost->where.paint = copy;
        trama_motion_to(&ghost->motion, 1.0f, now);
    }
    // Lo del frame anterior ya no hace falta: las de este pasan a ser las de antes.
    release_captures(g->before, g->before_count);
    Capture *swap = g->before;
    g->before = g->now;
    g->before_count = g->now_count;
    g->now = swap;
    g->now_count = 0;
}

static void render_ghosts(TramaRenderer *renderer, Tvg_Paint root) {
    struct TramaGhosts *g = renderer->ghosts;
    if (!g) return;
    double now = trama_animation_frame_time();
    update_ghosts(g, now);
    for (size_t i = 0; i < g->ghost_count;) {
        Ghost *ghost = &g->ghosts[i];
        bool moving = trama_motion_step(&ghost->motion, &ghost->where.transition, now);
        TramaTransform t = TRAMA_TRANSFORM_IDENTITY;
        float opacity = 1.0f;
        trama_presence_sample(ghost->where.presence, ghost->motion.value, &t, &opacity);
        if (!moving || opacity <= 0.002f) {
            release_ghost(ghost);
            g->ghosts[i] = g->ghosts[--g->ghost_count];
            continue;
        }
        i++;
        trama_animation_keep_running();
        const Capture *w = &ghost->where;
        Tvg_Paint copy = tvg_paint_duplicate(w->paint);
        Tvg_Paint clipped = copy ? push_clip(root, w->clip[0], w->clip[1], w->clip[2] - w->clip[0],
                                             w->clip[3] - w->clip[1], 0.0f) : NULL;
        Tvg_Paint moved = clipped ? tvg_scene_new() : NULL;
        if (!moved) {
            if (copy) tvg_paint_rel(copy);
            continue;
        }
        // fuera · (escala alrededor del centro de su caja y desplazamiento)
        float cx = w->box.x + w->box.width / 2.0f, cy = w->box.y + w->box.height / 2.0f;
        float local[6] = { t.scale, 0.0f, cx + t.x - t.scale * cx, 0.0f, t.scale, cy + t.y - t.scale * cy };
        float m[6];
        mul_matrix(w->m, local, m);
        Tvg_Matrix matrix = { m[0], m[1], m[2], m[3], m[4], m[5], 0.0f, 0.0f, 1.0f };
        tvg_paint_set_transform(moved, &matrix);
        tvg_paint_set_opacity(moved, (uint8_t)lroundf(fminf(1.0f, opacity) * 255.0f));
        tvg_scene_add(moved, copy);
        tvg_scene_add(clipped, moved);
        // Su huella cambia cada frame (se repinta) y desaparece al terminar.
        MarkState marks = { .clip = { w->clip[0], w->clip[1], w->clip[2], w->clip[3] }, .state = 0x47484f53 };   // "GHOS"
        memcpy(marks.m, m, sizeof marks.m);
        const float grow = 128.0f;   // sombras (shadow-2xl: 25 px abajo y 50 de desenfoque, ×1,5)
        mark_rect(renderer, &marks, hash_float(hash_float(HASH_SEED, ghost->motion.value), (float)w->id),
                  w->box.x - grow, w->box.y - grow, w->box.x + w->box.width + grow,
                  w->box.y + w->box.height + grow, true);
    }
}

// La barra de un <scroll>, al cerrar su recorte: encima de lo suyo, pero
// debajo de lo que vaya encima (un modal) y dentro de los recortes y
// transformaciones de fuera.
static void render_scrollbar(TramaRenderer *renderer, Tvg_Paint parent, const MarkState *marks,
                             const TramaScrollbarInfo *scroll) {
    if (scroll->thumb.height <= 0.0f) return;
    const TramaTheme *theme = trama_theme_get();
    Clay_BoundingBox track = scroll->track, thumb = scroll->thumb;
    add_rect(parent, track.x, track.y, track.width, track.height, 3.0f, theme->scroll_track);
    add_rect(parent, thumb.x, thumb.y, thumb.width, thumb.height, 3.0f, theme->scroll_thumb);
    // El pulgar puede salirse de una pista más baja que él.
    mark_rect(renderer, marks, hash_box(hash_box(HASH_SEED, track), thumb), track.x - 1.0f,
              fminf(track.y, thumb.y) - 1.0f, track.x + track.width + 1.0f,
              fmaxf(track.y + track.height, thumb.y + thumb.height) + 1.0f, false);
}

static void add_outline(Tvg_Paint parent, Clay_BoundingBox box, float radius, float width, Clay_Color color, float scale) {
    uint16_t w = (uint16_t)width;
    Clay_RenderCommand command = { .boundingBox = box };
    command.renderData.border = (Clay_BorderRenderData){
        .color = color, .cornerRadius = { radius, radius, radius, radius }, .width = { w, w, w, w, 0 },
    };
    render_border_command(parent, &command, scale);
}

// El anillo de lo que tiene el foco, separado 2 px de su caja. Donde
// no cabe (un botón pegado al borde de un <scroll>) se mete dentro, y la
// separación, pintada, lo sigue distinguiendo del botón.
static void render_focus_ring(TramaRenderer *renderer, const Layer *layer, const Clay_RenderCommand *command,
                              const TramaFocusRing *focus) {
    Clay_BoundingBox box = command->boundingBox;
    const float w = focus->width, out = w + 2.0f;
    float x0 = box.x - out, y0 = box.y - out, x1 = box.x + box.width + out, y1 = box.y + box.height + out;
    const float *m = layer->marks.m, *clip = layer->marks.clip;
    if (m[0] == 1.0f && m[1] == 0.0f && m[3] == 0.0f && m[4] == 1.0f) {
        // Solo por los lados en los que el botón sí cabe: uno a medio
        // desplazar se recorta con su anillo.
        if (box.x + m[2] >= clip[0]) x0 = fmaxf(x0, clip[0] - m[2]);
        if (box.y + m[5] >= clip[1]) y0 = fmaxf(y0, clip[1] - m[5]);
        if (box.x + box.width + m[2] <= clip[2]) x1 = fminf(x1, clip[2] - m[2]);
        if (box.y + box.height + m[5] <= clip[3]) y1 = fminf(y1, clip[3] - m[5]);
    }
    if (x1 - x0 < 2.0f * out || y1 - y0 < 2.0f * out) return;
    float radius = command->renderData.border.cornerRadius.topLeft;
    Clay_BoundingBox ring = { x0, y0, x1 - x0, y1 - y0 };
    Clay_BoundingBox inner = { x0 + w, y0 + w, x1 - x0 - 2.0f * w, y1 - y0 - 2.0f * w };
    add_outline(layer->paint, inner, radius > 0.0f ? radius + 2.0f : 0.0f, 2.0f, focus->gap, renderer->scale);
    add_outline(layer->paint, ring, radius > 0.0f ? radius + out : 0.0f, w, focus->color, renderer->scale);
    uint64_t hash = hash_color(hash_color(hash_box(HASH_SEED, ring), focus->color), focus->gap);
    mark_rect(renderer, &layer->marks, hash_float(hash_float(hash, radius), w), x0 - 1.0f, y0 - 1.0f, x1 + 1.0f, y1 + 1.0f, false);
}

// Sin mover ni girar: lo que se compone en píxeles cae en su sitio.
static bool unmoved(const MarkState *state) {
    static const float identity[6] = { 1, 0, 0, 0, 1, 0 };
    return memcmp(state->m, identity, sizeof identity) == 0;
}

// ¿Va en el bloque de texto? Las letras de ancho fijo y los fondos lisos que
// llevan entre ellas.
static bool joins_layer(TramaRenderer *renderer, Clay_RenderCommandArray commands, int32_t i, const MarkState *state) {
    if (!renderer->glyphs || !unmoved(state)) return false;
    const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
    if (command->commandType != CLAY_RENDER_COMMAND_TYPE_RECTANGLE) return layered_text(renderer, command);
    if (command->userData || command->renderData.rectangle.cornerRadius.topLeft > 0.0f) return false;
    return glyph_layer_open(renderer->glyphs) ||
        (i + 1 < commands.length && layered_text(renderer, Clay_RenderCommandArray_Get(&commands, i + 1)));
}

static void close_layer(TramaRenderer *renderer, const Layer *place) {
    if (!renderer->glyphs || !glyph_layer_open(renderer->glyphs)) return;
    const float *c = place->marks.clip;
    float scale = renderer->scale;
    int clip[4] = { (int)floorf(c[0] * scale), (int)floorf(c[1] * scale), (int)ceilf(c[2] * scale),
                    (int)ceilf(c[3] * scale) };
    if (!glyph_layer_close(renderer->glyphs, place->paint, clip)) renderer->text_measure_failed = true;
}

// Compone los bloques: solo lo que se va a repintar. Entero si alguna escena se
// guarda para su animación de salida, que la enseña después.
static bool compose_layers(TramaRenderer *renderer) {
    if (!renderer->glyphs) return true;
    int area[4] = { renderer->pixel_width, renderer->pixel_height, 0, 0 };
    for (int i = 0; i < renderer->region_count; i++) {
        TramaRegion r = renderer->regions[i];
        if (r.x < area[0]) area[0] = r.x;
        if (r.y < area[1]) area[1] = r.y;
        if (r.x + r.width > area[2]) area[2] = r.x + r.width;
        if (r.y + r.height > area[3]) area[3] = r.y + r.height;
    }
    if (renderer->gpu || (renderer->ghosts && renderer->ghosts->now_count + renderer->ghosts->before_count > 0)) {
        area[0] = area[1] = 0;
        area[2] = renderer->pixel_width;
        area[3] = renderer->pixel_height;
    }
    return glyph_layer_compose(renderer->glyphs, area, renderer->gpu);
}

static void render_commands(TramaRenderer *renderer, Tvg_Paint root, Clay_RenderCommandArray commands) {
    // Lo levantado (arrastrar y soltar) se dibuja aquí, encima de todo.
    Tvg_Paint top = tvg_scene_new();
    Layer stack[TRAMA_MAX_CLIP_DEPTH + 1] = { {
        .paint = root,
        .marks = { .m = { 1, 0, 0, 0, 1, 0 }, .clip = { 0, 0, (float)renderer->width, (float)renderer->height },
                   .state = HASH_SEED },
    } };
    TramaFocusRing ring;
    bool ringed = trama_ui_focus_ring(&ring);
    if (ringed) ring.box = snap_box(ring.box, renderer->scale);
    // Todo en píxeles enteros, menos el texto (add_text_font ajusta el suyo) y
    // las transformaciones, que se mueven poco a poco.
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT &&
            command->commandType != CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_START &&
            command->commandType != CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_END) {
            command->boundingBox = snap_box(command->boundingBox, renderer->scale);
        }
    }
    TramaScrollbarInfo scrollbars[TRAMA_MAX_SCROLLS];
    size_t scrollbar_count = trama_ui_get_scrollbar_info(scrollbars, TRAMA_MAX_SCROLLS);
    int depth = 0;
    int ignored_clips = 0;
    int ignored_transforms = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox box = command->boundingBox;
        Tvg_Paint parent = stack[depth].paint;
        // El bloque de texto se cierra antes de lo que no va en él: queda debajo.
        GlyphLayer *layer = joins_layer(renderer, commands, i, &stack[depth].marks) ? renderer->glyphs : NULL;
        if (!layer) close_layer(renderer, &stack[depth]);
        switch (command->commandType) {
            case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
                Clay_RectangleRenderData data = command->renderData.rectangle;
                // La sombra de un elemento que recorta lo suyo ya se dibujó
                // al abrir su recorte (SCISSOR_START).
                bool own_clip = i > 0 &&
                    Clay_RenderCommandArray_Get(&commands, i - 1)->commandType == CLAY_RENDER_COMMAND_TYPE_SCISSOR_START &&
                    Clay_RenderCommandArray_Get(&commands, i - 1)->id == command->id;
                if (command->userData && !own_clip) {
                    render_shadow(parent, box, data.cornerRadius.topLeft, command->userData);
                }
                mark_command(renderer, &stack[depth].marks, command, own_clip);
                if (layer) {
                    paint_rect(renderer, layer, parent, box, data.backgroundColor);
                    break;
                }
                add_rect(
                    parent,
                    box.x,
                    box.y,
                    box.width,
                    box.height,
                    data.cornerRadius.topLeft,
                    data.backgroundColor
                );
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_TEXT:
                render_text_command(renderer, parent, layer, command);
                mark_command(renderer, &stack[depth].marks, command, false);
                break;
            case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
                // El "fondo" de una imagen es su opacidad (ui_motion.c), y Clay lo
                // manda además como un rectángulo detrás de ella: la taparía.
                const Clay_RenderCommand *next = i + 1 < commands.length ? Clay_RenderCommandArray_Get(&commands, i + 1) : NULL;
                if (next && next->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && next->id == command->id) i++;
                render_image_command(parent, command);
                mark_command(renderer, &stack[depth].marks, command, false);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_BORDER:
                render_border_command(parent, command, renderer->scale);
                mark_command(renderer, &stack[depth].marks, command, false);
                // Clay da a la orden del borde un id propio: se reconoce por
                // su caja (cierra antes que lo que lo rodea).
                if (ringed && memcmp(&box, &ring.box, sizeof box) == 0) {
                    ringed = false;
                    // Lo que recorta lo suyo (un campo) cierra el borde antes que
                    // su recorte: el anillo va fuera de él.
                    int at = depth > 0 && stack[depth].clip_id == ring.id ? depth - 1 : depth;
                    render_focus_ring(renderer, &stack[at], command, &ring);
                }
                break;
            case CLAY_RENDER_COMMAND_TYPE_CUSTOM:
                render_canvas_command(parent, command);
                mark_command(renderer, &stack[depth].marks, command, false);
                break;
            case CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_START: {
                // Lleno: se ignora (lo de dentro se dibuja sin moverse). Sin
                // transformación, una capa que dibuja en la de abajo, para
                // que su END cierre la suya y no otra.
                if (depth >= TRAMA_MAX_CLIP_DEPTH) {
                    ignored_transforms++;
                    break;
                }
                float m[6] = { 1, 0, 0, 0, 1, 0 };
                float lift_x = 0.0f, lift_y = 0.0f;
                bool lifted = top && trama_ui_lifted(command->id, &lift_x, &lift_y);
                Tvg_Paint moved = push_transform(lifted ? top : parent, command->id, m, lifted, lift_x, lift_y);
                if (!moved) lifted = false;
                // Con exit=: una escena propia (aunque no se mueva) que se guarda.
                TramaPresence presence;
                TramaTransition exit_transition;
                if (trama_ui_exit(command->id, &presence, &exit_transition)) {
                    if (!moved) {
                        moved = tvg_scene_new();
                        if (moved) tvg_scene_add(parent, moved);
                    }
                    if (moved) capture_exit(renderer, command->id, moved, &stack[depth].marks, presence, &exit_transition);
                }
                // Levantado: fuera de los recortes y transformaciones de fuera.
                const MarkState *outer = lifted ? &stack[0].marks : &stack[depth].marks;
                MarkState marks = *outer;
                if (lifted) marks.state = hash_u64(marks.state, 0x4c494654);   // "LIFT"
                if (moved) {
                    mul_matrix(outer->m, m, marks.m);
                    for (int k = 0; k < 6; k++) marks.state = hash_float(marks.state, m[k]);
                }
                stack[depth + 1] = (Layer){ .paint = moved ? moved : parent, .transform = true, .marks = marks };
                depth++;
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_END:
                if (ignored_transforms > 0) {
                    ignored_transforms--;
                    break;
                }
                for (int d = depth; d > 0; d--) {
                    if (stack[d].transform && !stack[d].closed) {
                        stack[d].closed = true;
                        break;
                    }
                }
                while (depth > 0 && stack[depth].transform && stack[depth].closed) depth--;
                break;
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
                // Un elemento que recorta (un campo, un <scroll>) da su
                // recorte antes que su fondo: su sombra va debajo, fuera.
                if (i + 1 < commands.length) {
                    Clay_RenderCommand *next = Clay_RenderCommandArray_Get(&commands, i + 1);
                    if (next->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && next->id == command->id &&
                        next->userData) {
                        render_shadow(parent, next->boundingBox, next->renderData.rectangle.cornerRadius.topLeft,
                                      next->userData);
                        mark_own_clip_shadow(renderer, &stack[depth].marks, next);
                    }
                }
                // Recorta con las esquinas del elemento (las de su fondo).
                float clip_radius = 0.0f;
                if (i + 1 < commands.length) {
                    Clay_RenderCommand *next = Clay_RenderCommandArray_Get(&commands, i + 1);
                    if (next->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && next->id == command->id) {
                        clip_radius = next->renderData.rectangle.cornerRadius.topLeft;
                    }
                }
                Tvg_Paint clipped = depth < TRAMA_MAX_CLIP_DEPTH
                    ? push_clip(parent, box.x, box.y, box.width, box.height, clip_radius)
                    : NULL;
                if (clipped) {
                    // El recorte en pantalla: la caja transformada (su
                    // contorno) dentro del recorte de fuera.
                    MarkState marks = stack[depth].marks;
                    const float *m = marks.m;
                    float xs[4] = { box.x, box.x + box.width, box.x, box.x + box.width };
                    float ys[4] = { box.y, box.y, box.y + box.height, box.y + box.height };
                    float c[4] = { INFINITY, INFINITY, -INFINITY, -INFINITY };
                    for (int k = 0; k < 4; k++) {
                        float px = m[0] * xs[k] + m[1] * ys[k] + m[2], py = m[3] * xs[k] + m[4] * ys[k] + m[5];
                        c[0] = fminf(c[0], px); c[1] = fminf(c[1], py);
                        c[2] = fmaxf(c[2], px); c[3] = fmaxf(c[3], py);
                    }
                    marks.clip[0] = fmaxf(marks.clip[0], c[0]); marks.clip[1] = fmaxf(marks.clip[1], c[1]);
                    marks.clip[2] = fminf(marks.clip[2], c[2]); marks.clip[3] = fminf(marks.clip[3], c[3]);
                    marks.state = hash_box(hash_u64(marks.state, 0x434c4950), box);   // "CLIP"
                    stack[++depth] = (Layer){ .paint = clipped, .marks = marks, .clip_id = command->id };
                } else {
                    ignored_clips++;
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
                if (ignored_clips > 0) {
                    ignored_clips--;
                } else {
                    while (depth > 0 && stack[depth].transform && stack[depth].closed) depth--;
                    if (depth > 0 && !stack[depth].transform) {
                        for (size_t k = 0; k < scrollbar_count; k++) {
                            if (scrollbars[k].id.id != stack[depth].clip_id) continue;
                            render_scrollbar(renderer, stack[depth].paint, &stack[depth].marks, &scrollbars[k]);
                            break;
                        }
                        depth--;
                    }
                    while (depth > 0 && stack[depth].transform && stack[depth].closed) depth--;
                }
                break;
            default:
                break;
        }
    }
    close_layer(renderer, &stack[depth]);
    if (top) tvg_scene_add(root, top);
}

// ---------------------------------------------------------------------------
// Menú contextual
// ---------------------------------------------------------------------------

// Lo que se dibuja encima de todo (menú, visor): sin recortes.
static MarkState screen_marks(const TramaRenderer *renderer) {
    return (MarkState){ .m = { 1, 0, 0, 0, 1, 0 },
                        .clip = { 0, 0, (float)renderer->width, (float)renderer->height },
                        .state = 0x4f564552 };   // "OVER"
}

static void render_context_menu(TramaRenderer *renderer, Tvg_Paint root, const TramaContextMenu *menu) {
    if (!menu || !menu->visible) {
        return;
    }
    if (renderer->damage) {
        MarkState marks = screen_marks(renderer);
        uint64_t h = hash_u64(HASH_SEED, (uint64_t)(uint32_t)menu->x << 32 | (uint32_t)menu->y);
        h = hash_u64(h, (uint64_t)(uint32_t)menu->width << 32 | (uint32_t)menu->row_count);
        h = hash_u64(h, (uint64_t)(int64_t)trama_context_menu_row_at(menu, menu->mouse_x, menu->mouse_y));
        for (int i = 0; i < menu->row_count; i++) {
            const TramaMenuRow *row = &menu->rows[i];
            h = hash_u64(h, (uint64_t)row->separator | (uint64_t)row->disabled << 1);
            h = hash_bytes(h, row->label, strlen(row->label));
        }
        mark_rect(renderer, &marks, h, (float)menu->x - 2.0f, (float)menu->y - 2.0f,
                  (float)(menu->x + menu->width) + 2.0f, (float)(menu->y + trama_context_menu_height(menu)) + 2.0f,
                  false);
    }
    const TramaTheme *theme = trama_theme_get();
    const float x = (float)menu->x;
    const float width = (float)menu->width;
    add_rect(root, x, (float)menu->y, width, (float)trama_context_menu_height(menu), 7.0f,
             theme->context_background);
    const int hovered_row = trama_context_menu_row_at(menu, menu->mouse_x, menu->mouse_y);
    float row_y = (float)(menu->y + TRAMA_CONTEXT_MENU_PADDING);
    for (int i = 0; i < menu->row_count; i++) {
        const TramaMenuRow *row = &menu->rows[i];
        const float height = (float)trama_context_menu_row_height(row);
        if (row->separator) {
            Clay_Color line = theme->context_header;
            line.a *= 0.35f;
            add_rect(root, x + 8.0f, row_y + height * 0.5f - 0.5f, width - 16.0f, 1.0f, 0.0f, line);
        } else {
            if (i == hovered_row) {
                add_rect(root, x + 4.0f, row_y, width - 8.0f, height, 4.0f, theme->context_highlight);
            }
            Clay_Color color = i == hovered_row ? theme->context_text_hover : theme->context_text;
            if (row->disabled) color.a *= 0.45f;
            add_text(renderer, root, row->label, strlen(row->label), theme->context_item_size,
                     x + TRAMA_CONTEXT_MENU_PADDING, row_y + 19.0f, color);
        }
        row_y += height;
    }
}

// Visor de fotogramas, arriba a la izquierda: fps, tiempos y una barra por
// frame (los últimos 120). La altura es lo que duró el frame; la parte clara
// de abajo, lo que trabajó (el resto es esperar al vsync). Las barras van en
// cuatro figuras (a tiempo, justo, tarde y el trabajo), no una por frame.
static void render_frame_stats(TramaRenderer *renderer, Tvg_Paint root, const TramaFrameStats *stats) {
    if (!stats || !stats->visible) return;
    const TramaTheme *theme = trama_theme_get();
    const float bar = 1.5f, graph_h = 28.0f, x = 8.0f, y = 8.0f;
    // Ancho: el de la gráfica o el de la línea de partes, si es más larga.
    const float width = fmaxf(16.0f + bar * TRAMA_FRAME_STATS_HISTORY,
                              16.0f + measure_width(renderer, stats->phases, 10.0f)), height = 88.0f;
    const float limit_ms = 50.0f;   // la gráfica llega hasta 50 ms (20 fps)
    if (renderer->width < (int)(width + x) || renderer->height < (int)(height + y)) return;
    if (renderer->damage) {
        // Cambia en cada frame (la gráfica): se repinta solo su recuadro.
        MarkState marks = screen_marks(renderer);
        uint64_t h = hash_u64(HASH_SEED, (uint64_t)stats->next << 32 | stats->count);
        h = hash_bytes(h, stats->title, strlen(stats->title));
        h = hash_bytes(h, stats->detail, strlen(stats->detail));
        h = hash_bytes(h, stats->phases, strlen(stats->phases));
        h = hash_bytes(h, stats->frame_ms, sizeof(stats->frame_ms));
        mark_rect(renderer, &marks, h, x - 1.0f, y - 1.0f, x + width + 1.0f, y + height + 1.0f, false);
    }
    add_rect(root, x, y, width, height, 6.0f, theme->inspector_background);
    char title[48];
    snprintf(title, sizeof title, "%s \xC2\xB7 %s", stats->title, renderer->gpu ? "GPU" : "CPU");
    add_text(renderer, root, title, strlen(title), 15.0f, x + 8.0f, y + 19.0f, theme->inspector_title);
    add_text(renderer, root, stats->detail, strlen(stats->detail), 10.0f, x + 8.0f, y + 34.0f,
             theme->inspector_line);
    add_text(renderer, root, stats->phases, strlen(stats->phases), 10.0f, x + 8.0f, y + 48.0f,
             theme->inspector_line);

    const float base = y + height - 6.0f;   // abajo de la gráfica
    static const Clay_Color colors[4] = {
        { 90, 200, 120, 255 },   // a tiempo para 60 Hz (<= 16.7 ms)
        { 235, 190, 70, 255 },   // hasta 33.3 ms (30 fps)
        { 235, 90, 80, 255 },    // más
        { 255, 255, 255, 110 },  // el trabajo, encima
    };
    Tvg_Paint shapes[4] = { NULL, NULL, NULL, NULL };
    for (unsigned i = 0; i < stats->count; i++) {
        // De la más vieja (izquierda) a la más nueva (derecha).
        unsigned at = (stats->next + TRAMA_FRAME_STATS_HISTORY - stats->count + i) % TRAMA_FRAME_STATS_HISTORY;
        float ms = stats->frame_ms[at];
        int kind = ms <= 16.7f ? 0 : (ms <= 33.4f ? 1 : 2);
        if (!shapes[kind]) shapes[kind] = tvg_shape_new();
        if (!shapes[kind]) continue;
        float h = fminf(ms, limit_ms) / limit_ms * graph_h;
        float bx = x + 8.0f + bar * (float)(TRAMA_FRAME_STATS_HISTORY - stats->count + i);
        tvg_shape_append_rect(shapes[kind], bx, base - h, bar, fmaxf(h, 1.0f), 0.0f, 0.0f, true);
        float w = fminf(stats->work_ms[at], limit_ms) / limit_ms * graph_h;
        if (w >= 0.5f) {
            if (!shapes[3]) shapes[3] = tvg_shape_new();
            if (shapes[3]) tvg_shape_append_rect(shapes[3], bx, base - w, bar, w, 0.0f, 0.0f, true);
        }
    }
    for (int k = 0; k < 4; k++) {
        if (!shapes[k]) continue;
        set_fill(shapes[k], colors[k]);
        tvg_scene_add(root, shapes[k]);
    }
    // Línea de 16.7 ms (60 fps).
    add_rect(root, x + 8.0f, base - 16.7f / limit_ms * graph_h, bar * TRAMA_FRAME_STATS_HISTORY, 1.0f, 0.0f,
             (Clay_Color){ 255, 255, 255, 70 });
}

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------

bool trama_renderer_resize(TramaRenderer *renderer, int width, int height, float scale) {
    if (width <= 0 || height <= 0 || !(scale > 0.0f) || scale > 8.0f) {
        return false;
    }
    int pixel_width = (int)lroundf((float)width * scale);
    int pixel_height = (int)lroundf((float)height * scale);
    if (pixel_width <= 0 || pixel_height <= 0 || pixel_width > 16384 || pixel_height > 16384) {
        return false;
    }
    if (renderer->gpu) {
        // Pinta en gl_framebuffer (0: la ventana) del contexto de OpenGL, que
        // está activo; no hay `pixels`.
        if (tvg_glcanvas_set_target(renderer->canvas, NULL, NULL, renderer->gl_context,
                                    (int32_t)renderer->gl_framebuffer, (uint32_t)pixel_width, (uint32_t)pixel_height,
                                    TVG_COLORSPACE_ABGR8888S) != TVG_RESULT_SUCCESS) {
            return false;
        }
        renderer->redraw_all = true;
        renderer->width = width;
        renderer->height = height;
        renderer->pixel_width = pixel_width;
        renderer->pixel_height = pixel_height;
        renderer->scale = scale;
        return true;
    }
    uint32_t *pixels = calloc((size_t)pixel_width * (size_t)pixel_height, sizeof(*pixels));
    if (!pixels) {
        return false;
    }
    if (tvg_swcanvas_set_target(
            renderer->canvas,
            pixels,
            (uint32_t)pixel_width,
            (uint32_t)pixel_width,
            (uint32_t)pixel_height,
            TVG_COLORSPACE_ARGB8888
        ) != TVG_RESULT_SUCCESS) {
        free(pixels);
        return false;
    }
    free(renderer->pixels);
    renderer->pixels = pixels;
    renderer->redraw_all = true;
    renderer->width = width;
    renderer->height = height;
    renderer->pixel_width = pixel_width;
    renderer->pixel_height = pixel_height;
    renderer->scale = scale;
    return true;
}

static bool renderer_start(TramaRenderer *renderer, const char *font_path, int width, int height, float scale,
                           void *gl_context) {
    memset(renderer, 0, sizeof(*renderer));
    renderer->gpu = gl_context != NULL;
    renderer->gl_context = gl_context;
    if (!trama_graphics_acquire()) {
        fprintf(stderr, "Could not start the ThorVG engine\n");
        return false;
    }
    renderer->graphics_acquired = true;
    // Pintar solo lo que cambia; TRAMA_REDRAW=full pinta siempre todo (para
    // comparar o si algo se viera mal). Sin memoria para las huellas, todo.
    const char *redraw = getenv("TRAMA_REDRAW");
    renderer->partial = !(redraw && strcmp(redraw, "full") == 0);
    renderer->damage = calloc(1, sizeof(*renderer->damage));
    renderer->glyphs = glyph_layer_new();
    renderer->canvas = renderer->gpu ? tvg_glcanvas_create(TVG_ENGINE_OPTION_DEFAULT)
                                     : tvg_swcanvas_create(TVG_ENGINE_OPTION_DEFAULT);
    if (!renderer->canvas) {
        fprintf(stderr, "Could not create the ThorVG %s canvas\n", renderer->gpu ? "OpenGL" : "CPU");
        return false;
    }
    if (!font_path || tvg_font_load(font_path) != TVG_RESULT_SUCCESS) {
        fprintf(stderr, "Could not load the configured font: %s\n", font_path ? font_path : "(none)");
        return false;
    }
    snprintf(renderer->font_path, sizeof renderer->font_path, "%s", font_path);
    renderer->font_map = trama_font_map_open(font_path);
    renderer->measure_left = tvg_text_new();
    renderer->measure_right = tvg_text_new();
    if (!renderer->measure_left || !renderer->measure_right ||
        tvg_text_set_font(renderer->measure_left, NULL) != TVG_RESULT_SUCCESS ||
        tvg_text_set_font(renderer->measure_right, NULL) != TVG_RESULT_SUCCESS) {
        fprintf(stderr, "Could not create the rendering font: %s\n", font_path);
        return false;
    }
    // Ancla a la derecha (ver measure_width). Antes de poner texto: ThorVG
    // solo recalcula la línea cuando cambia el texto o el tamaño.
    tvg_text_align(renderer->measure_right, 1.0f, 0.0f);
    if (!trama_renderer_resize(renderer, width, height, scale)) {
        fprintf(stderr, "Could not create the %dx%d canvas\n", width, height);
        return false;
    }
    return true;
}

bool trama_renderer_initialize(TramaRenderer *renderer, const char *font_path, int width, int height, float scale) {
    return renderer_start(renderer, font_path, width, height, scale, NULL);
}

bool trama_renderer_initialize_gl(TramaRenderer *renderer, const char *font_path, int width, int height, float scale,
                                  void *gl_context) {
    if (!gl_context) return false;
    return renderer_start(renderer, font_path, width, height, scale, gl_context);
}

// Píxeles de `region` a cero.
static void clear_region(TramaRenderer *renderer, TramaRegion region) {
    for (int y = region.y; y < region.y + region.height; y++) {
        memset(renderer->pixels + (size_t)y * (size_t)renderer->pixel_width + (size_t)region.x, 0,
               (size_t)region.width * sizeof(*renderer->pixels));
    }
}

bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu
) {
    double started = now_seconds();
    TramaFrameStats *stats = renderer->frame_stats;
    // La escena se arma aparte: si nada cambió, se tira y el canvas se
    // queda con la del frame anterior (y `pixels` con sus píxeles).
    Tvg_Paint frame = tvg_scene_new();
    if (!frame) {
        return false;
    }
    tvg_paint_scale(frame, renderer->scale);
    damage_begin(renderer);
    if (renderer->glyphs) glyph_layer_begin(renderer->glyphs, renderer->scale);
    if (!renderer->transparent) {
        add_rect(frame, 0.0f, 0.0f, (float)renderer->width, (float)renderer->height, 0.0f,
                 trama_theme_get()->canvas);
    }
    render_commands(renderer, frame, commands);
    render_ghosts(renderer, frame);
    render_context_menu(renderer, frame, context_menu);
    render_frame_stats(renderer, frame, stats);
    damage_finish(renderer);
    if (!compose_layers(renderer)) renderer->text_measure_failed = true;
    double scene_done = now_seconds();
    if (stats) trama_frame_stats_phase(stats, TRAMA_FRAME_PHASE_SCENE, scene_done - started);
    if (renderer->region_count == 0) {
        tvg_paint_rel(frame);
        renderer->drawn_at = scene_done;
        return true;
    }

    // Cada zona, con su viewport (se cambia con el canvas en reposo, antes
    // de tocar la escena: ThorVG lo pide así).
    for (int i = 0; i < renderer->region_count; i++) {
        TramaRegion region = renderer->regions[i];
        bool whole = region.width == renderer->pixel_width && region.height == renderer->pixel_height;
        if (tvg_canvas_set_viewport(renderer->canvas, region.x, region.y, region.width, region.height) !=
            TVG_RESULT_SUCCESS) {
            if (i == 0) tvg_paint_rel(frame);
            renderer->redraw_all = true;
            return false;
        }
        if (i == 0) {
            // La escena del frame anterior se suelta entera (sus copias de
            // imágenes y textos se liberan con ella).
            if (renderer->frame) {
                tvg_canvas_remove(renderer->canvas, renderer->frame);
                renderer->frame = NULL;
            }
            if (tvg_canvas_add(renderer->canvas, frame) != TVG_RESULT_SUCCESS) {
                tvg_paint_rel(frame);
                renderer->redraw_all = true;
                return false;
            }
            renderer->frame = frame;
        }
        // ThorVG pinta encima de lo que hay y solo dentro del viewport (el
        // clear de draw borraría todo el canvas).
        if (!whole && renderer->pixels) clear_region(renderer, region);
        if (tvg_canvas_draw(renderer->canvas, whole) != TVG_RESULT_SUCCESS ||
            tvg_canvas_sync(renderer->canvas) != TVG_RESULT_SUCCESS) {
            renderer->redraw_all = true;
            return false;
        }
    }
    renderer->drawn_at = now_seconds();
    if (stats) trama_frame_stats_phase(stats, TRAMA_FRAME_PHASE_RASTER, renderer->drawn_at - scene_done);
    return true;
}

void trama_renderer_destroy(TramaRenderer *renderer) {
    if (renderer->canvas) {
        tvg_canvas_destroy(renderer->canvas); // libera también la escena del frame
    }
    if (renderer->measure_left) {
        tvg_paint_rel(renderer->measure_left);
    }
    for (size_t i = 0; i < TRAMA_FONT_COUNT - 1; i++) {
        if (renderer->fonts[i].left) tvg_paint_rel(renderer->fonts[i].left);
        if (renderer->fonts[i].right) tvg_paint_rel(renderer->fonts[i].right);
        trama_font_map_close(renderer->fonts[i].map);
    }
    for (size_t i = 0; renderer->fallbacks && i < TRAMA_FONT_FALLBACK_MAX; i++) {
        if (renderer->fallbacks[i].left) tvg_paint_rel(renderer->fallbacks[i].left);
        if (renderer->fallbacks[i].right) tvg_paint_rel(renderer->fallbacks[i].right);
        trama_font_map_close(renderer->fallbacks[i].map);
    }
    free(renderer->fallbacks);
    trama_font_map_close(renderer->font_map);
    if (renderer->measure_right) {
        tvg_paint_rel(renderer->measure_right);
    }
    glyph_layer_free(renderer->glyphs);
    free_ghosts(renderer);   // sus escenas llevan una referencia nuestra: siguen vivas sin el canvas
    if (renderer->damage) {
        free(renderer->damage->marks);
        free(renderer->damage->previous);
        free(renderer->damage->slots);
        free(renderer->damage);
    }
    if (renderer->graphics_acquired) {
        trama_graphics_release();
    }
    free(renderer->pixels);
    memset(renderer, 0, sizeof(*renderer));
}
