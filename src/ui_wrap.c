// Las líneas que se ven de un <textarea>: las que parte un '\n' y, con wrap, las
// que no caben a lo ancho. Todo lo que va por líneas (dibujar, el cursor, las
// flechas, Inicio y Fin, el clic) usa estas, para no dar sitios distintos.
//
// Una línea se parte detrás de un espacio (que se queda en ella, aunque no quepa)
// o, si una palabra sola no cabe, por donde llegue: como white-space: pre-wrap y
// overflow-wrap: break-word en el navegador.
//
// Se pide el ancho del fotograma anterior: el de este no se sabe hasta el layout.
// Si cambia, ui_wrap_frame_end pide otro fotograma.
#include "ui_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Partir mide cada palabra: se guardan las líneas de los últimos textos.
#define WRAP_CACHE 32
typedef struct {
    uint64_t hash, used;
    size_t length, count, capacity;
    float width;
    uint16_t font_size, font_id;
    size_t *starts;
} WrappedText;
static WrappedText cache[WRAP_CACHE];
static uint64_t clock_now;

// Los <textarea> con wrap del fotograma y el ancho con el que se partieron.
#define WRAP_MAX_FIELDS 128
static struct { uint32_t id; float width; } fields[WRAP_MAX_FIELDS];
static size_t field_count;

bool ui_textarea_wraps(const MarkupNode *node) {
    const char *wrap = markup_get_attribute(node, "wrap");
    return wrap ? strcmp(wrap, "true") == 0 : markup_get_attribute(node, "colors") == NULL;
}

static bool add_start(WrappedText *text, size_t start) {
    if (text->count == text->capacity) {
        size_t capacity = text->capacity ? text->capacity * 2 : 16;
        size_t *grown = realloc(text->starts, capacity * sizeof *grown);
        if (!grown) return false;   // sin memoria: el resto, en la última línea
        text->starts = grown;
        text->capacity = capacity;
    }
    text->starts[text->count++] = start;
    return true;
}

// Cuánto de [start, end) cabe en `width`: al menos una letra.
static size_t fitting(const char *text, size_t start, size_t end, float width, uint16_t font_size) {
    size_t good = ui_utf8_next_offset(text, end, start), bad = end;
    while (good < bad) {   // [start, good) cabe; [start, bad) no
        size_t half = ui_utf8_clamp_offset(text, end, good + (bad - good) / 2);
        if (half <= good) half = ui_utf8_next_offset(text, end, good);
        if (half >= bad) break;
        if (ui_measure_text_prefix(text + start, half - start, font_size) <= width) good = half;
        else bad = half;
    }
    return good;
}

static bool wrap_line(WrappedText *out, const char *text, size_t start, size_t end) {
    float x = 0.0f;
    size_t line = start;
    for (size_t at = start; at < end;) {
        size_t word = at;
        while (at < end && text[at] != ' ' && text[at] != '\t') at++;
        float width = at > word ? ui_measure_text_prefix(text + word, at - word, out->font_size) : 0.0f;
        if (x + width > out->width && word > line) {
            if (!add_start(out, word)) return false;
            line = word;
            x = 0.0f;
        }
        while (width > out->width) {   // sola en su línea y no cabe
            size_t cut = fitting(text, line, at, out->width, out->font_size);
            if (cut >= at) break;
            if (!add_start(out, cut)) return false;
            line = cut;
            width = ui_measure_text_prefix(text + line, at - line, out->font_size);
        }
        size_t spaces = at;
        while (at < end && (text[at] == ' ' || text[at] == '\t')) at++;
        x += width + (at > spaces ? ui_measure_text_prefix(text + spaces, at - spaces, out->font_size) : 0.0f);
    }
    return true;
}

static uint64_t text_hash(const char *text, size_t length) {   // FNV-1a
    uint64_t hash = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < length; i++) hash = (hash ^ (unsigned char)text[i]) * 0x100000001B3ull;
    return hash;
}

// Dónde empieza cada línea del texto. `width` 0: solo las de '\n'. Vale hasta que se
// pidan las de otros textos.
UiLines ui_wrap_lines(const char *text, size_t length, float width, uint16_t font_size) {
    static const size_t whole[] = { 0 };
    uint64_t hash = text_hash(text, length);
    WrappedText *oldest = &cache[0];
    for (size_t i = 0; i < WRAP_CACHE; i++) {
        WrappedText *c = &cache[i];
        if (c->count && c->hash == hash && c->length == length && c->width == width && c->font_size == font_size &&
            c->font_id == ui_text.font_id) {
            c->used = ++clock_now;
            return (UiLines){ c->starts, c->count };
        }
        if (c->used < oldest->used) oldest = c;
    }
    *oldest = (WrappedText){ .hash = hash, .used = ++clock_now, .length = length, .capacity = oldest->capacity,
                             .width = width, .font_size = font_size, .font_id = ui_text.font_id,
                             .starts = oldest->starts };
    for (size_t start = 0; start <= length;) {
        const char *newline = memchr(text + start, '\n', length - start);
        size_t end = newline ? (size_t)(newline - text) : length;
        if (!add_start(oldest, start) || (width > 0.0f && !wrap_line(oldest, text, start, end))) break;
        start = end + 1;
    }
    return oldest->count ? (UiLines){ oldest->starts, oldest->count } : (UiLines){ whole, 1 };
}

// La línea en la que está el cursor: en un corte sin '\n', la de abajo.
size_t ui_line_of(UiLines lines, size_t offset) {
    size_t low = 0, high = lines.count;
    while (high - low > 1) {
        size_t half = low + (high - low) / 2;
        if (lines.starts[half] <= offset) low = half;
        else high = half;
    }
    return low;
}

// Dónde acaba una línea, sin su '\n'.
size_t ui_line_end(UiLines lines, const char *text, size_t length, size_t line) {
    if (line + 1 >= lines.count) return length;
    size_t next = lines.starts[line + 1];
    return text[next - 1] == '\n' ? next - 1 : next;
}

// El último sitio del cursor en una línea. Donde se partió sin '\n' es una letra
// antes (casi siempre, el espacio): detrás ya es la línea de abajo.
size_t ui_line_last(UiLines lines, const char *text, size_t length, size_t line) {
    size_t end = ui_line_end(lines, text, length, line);
    bool soft = line + 1 < lines.count && end == lines.starts[line + 1];
    return soft ? ui_utf8_previous_offset(text, end) : end;
}

// El ancho para las líneas del <textarea> que se está dibujando (abierto en Clay).
// 0: no se parten, o aún no se sabe cuánto mide.
float ui_wrap_width(const MarkupNode *node, const ElementStyle *st) {
    if (!ui_textarea_wraps(node)) return 0.0f;
    uint32_t id = Clay_GetOpenElementId();
    Clay_ElementData box = Clay_GetElementData((Clay_ElementId){ .id = id });
    float outer = box.found ? box.boundingBox.width : 0.0f;
    if (field_count < WRAP_MAX_FIELDS) {
        fields[field_count].id = id;
        fields[field_count++].width = outer;
    }
    return fmaxf(0.0f, outer - st->pad_left - st->pad_right - UI_CARET_ROOM);
}

void ui_wrap_frame_start(void) { field_count = 0; }

// Con el layout hecho: si alguno mide otra cosa, sus líneas ya no son esas.
void ui_wrap_frame_end(void) {
    for (size_t i = 0; i < field_count; i++) {
        Clay_ElementData box = Clay_GetElementData((Clay_ElementId){ .id = fields[i].id });
        if (box.found && fabsf(box.boundingBox.width - fields[i].width) > 0.5f) trama_animation_keep_running();
    }
}

void ui_wrap_free(void) {
    for (size_t i = 0; i < WRAP_CACHE; i++) free(cache[i].starts);
    memset(cache, 0, sizeof cache);
    clock_now = 0;
    field_count = 0;
}
