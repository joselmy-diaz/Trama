// Texto con colores de la terminal (ansi.h): <text ansi> y <textarea colors={x}>.
#include "ui_internal.h"

#include "ansi.h"
#include "font_fallback.h"
#include "theme.h"

#include <math.h>
#include <string.h>

// Texto con secuencias de la terminal (ansi.h), línea a línea: <text ansi> y
// <textarea colors={x}>. Las dos cosas que lo recorren (dibujarlo y medir
// dónde queda el cursor) usan este mismo recorrido, para no dar sitios
// distintos.
//
// En un campo (`input`), cada línea del texto lleva un trozo real (vacío si
// la línea no tiene nada real) para que se pueda poner el cursor en ella; va
// delante si la línea empieza con texto virtual (el cursor queda antes de la
// pista) y no va en una línea que solo es virtual (acaba en un salto virtual).
typedef struct ColoredWalk ColoredWalk;
struct ColoredWalk {
    bool input;
    bool (*row_open)(ColoredWalk *walk);
    bool (*run)(ColoredWalk *walk, const TramaAnsiPiece *piece);   // length 0: el trozo vacío
    bool (*row_close)(ColoredWalk *walk);
    UiLines lines;             // wrap="true": por dónde se parten las líneas del campo (count 0: no)
    bool soft;                 // el trozo acaba donde se partió: el cursor ahí es de la línea de abajo
};

// Un trozo, en tantas líneas como haga falta. Lo virtual no se parte: no es del texto.
static bool walk_run(ColoredWalk *walk, const TramaAnsiPiece *piece) {
    TramaAnsiPiece rest = *piece;
    if (walk->lines.count && !piece->is_virtual && piece->length) {
        size_t next = ui_line_of(walk->lines, piece->visible_offset);
        // Empieza justo donde se partió: el trozo de antes no llegó a saltar de línea.
        if (walk->soft && !walk->row_close(walk)) return false;
        if (walk->soft && !walk->row_open(walk)) return false;
        walk->soft = false;
        while (++next < walk->lines.count && walk->lines.starts[next] <= rest.visible_offset + rest.length) {
            size_t used = walk->lines.starts[next] - rest.visible_offset;
            TramaAnsiPiece part = rest;
            part.length = used;
            walk->soft = true;
            if (!walk->run(walk, &part)) return false;
            rest.chars += used;
            rest.length -= used;
            rest.raw_offset += used;
            rest.visible_offset += used;
            if (!rest.length) return true;   // salta de línea el siguiente trozo, si lo hay
            if (!walk->row_close(walk) || !walk->row_open(walk)) return false;
            walk->soft = false;
        }
    }
    return walk->run(walk, &rest);
}

static bool walk_blank(ColoredWalk *walk, size_t visible_offset) {
    TramaAnsiPiece blank = { .type = TRAMA_ANSI_RUN, .chars = "", .visible_offset = visible_offset };
    return walk->run(walk, &blank);
}

// ¿Lo virtual que empieza aquí acaba en un salto virtual (es una línea
// entera que no es del texto, como "3 references" encima de una función)?
static bool virtual_line_ahead(const TramaAnsiMerge *merge) {
    TramaAnsiMerge ahead = *merge;
    TramaAnsiPiece piece;
    while (trama_ansi_merge_next(&ahead, &piece)) {
        if (!piece.is_virtual) return false;
        if (piece.type == TRAMA_ANSI_NEWLINE) return true;
    }
    return false;
}

// `plain` (un campo): el texto del campo, que puede ser algo más nuevo que
// el de colores (TramaAnsiMerge); NULL en un <text ansi>.
static bool walk_colored(ColoredWalk *walk, const char *text, const char *plain) {
    TramaAnsiMerge reader;
    if (!trama_ansi_merge_begin(&reader, text, plain)) {
        trama_ansi_merge_begin(&reader, plain, NULL);   // sin memoria: sin colores
    }
    TramaAnsiPiece piece;
    bool row_open = false, row_virtual = false, row_real = false, row_any = false;
    while (trama_ansi_merge_next(&reader, &piece)) {
        if (!row_open) {
            if (!walk->row_open(walk)) return false;
            row_open = true;
            row_real = row_any = false;
        }
        if (piece.type == TRAMA_ANSI_RUN) {
            if (walk->input && !row_any && piece.is_virtual && !row_virtual && !virtual_line_ahead(&reader)) {
                if (!walk_blank(walk, piece.visible_offset)) return false;
                row_real = true;
            }
            if (!walk_run(walk, &piece)) return false;
            row_real = row_real || !piece.is_virtual;
            row_any = true;
            continue;
        }
        // Un salto de línea: una línea vacía también ocupa su alto.
        bool blank = walk->input ? !row_real && !piece.is_virtual : !row_any;
        if ((blank && !walk_blank(walk, piece.visible_offset)) || !walk->row_close(walk)) return false;
        row_open = false;
        row_virtual = piece.is_virtual;
    }
    if (row_open) {
        bool blank = walk->input ? !row_real : !row_any;
        return (!blank || walk_blank(walk, trama_ansi_merge_end(&reader))) && walk->row_close(walk);
    }
    // Tras un '\n' real del campo queda una línea vacía donde poner el cursor.
    if (walk->input && !row_virtual) {
        return walk->row_open(walk) && walk_blank(walk, trama_ansi_merge_end(&reader)) && walk->row_close(walk);
    }
    return true;
}

// Dibujarlo: una fila por línea con un trozo de texto por color.
typedef struct {
    ColoredWalk walk;
    const MarkupNode *node;
    Clay_Color color;          // el del elemento (lo de 39 y 0)
    uint16_t font_size;
    bool focused;              // campo con foco: selección y cursor
    bool selectable;           // <text select-text>
    bool caret_done;           // el cursor va en el primer trozo que lo tiene
    size_t raw_base;           // <text>: dónde empieza este texto entre sus hijos
    float row_height;          // alto de una línea
    // Campo: solo las líneas que se ven; las demás son un hueco de su alto.
    float line_height;
    size_t first_row, last_row, row;
    size_t skipped;            // líneas saltadas sin hueco todavía
    char *error;
    size_t error_size;
} ColoredEmit;

static bool colored_row_visible(const ColoredEmit *e) {
    return e->line_height <= 0.0f || (e->row >= e->first_row && e->row <= e->last_row);
}

static void colored_emit_gap(ColoredEmit *e) {
    if (e->skipped == 0) return;
    Clay__OpenElement();
    Clay__ConfigureOpenElement((Clay_ElementDeclaration){
        .layout = { .sizing = { CLAY_SIZING_FIXED(1), CLAY_SIZING_FIXED(e->line_height * (float)e->skipped) } },
    });
    Clay__CloseElement();
    e->skipped = 0;
}

static bool colored_emit_row_open(ColoredWalk *walk) {
    ColoredEmit *e = (ColoredEmit *)walk;
    if (!colored_row_visible(e)) {
        e->skipped++;
        return true;
    }
    colored_emit_gap(e);
    // Clay no da alto a un texto que solo es un espacio (el trozo vacío):
    // cada fila mide al menos una línea.
    Clay__OpenElement();
    Clay__ConfigureOpenElement((Clay_ElementDeclaration){
        .layout = {
            .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(e->row_height, 0) },
            .layoutDirection = CLAY_LEFT_TO_RIGHT,
        },
    });
    return true;
}

static bool colored_emit_row_close(ColoredWalk *walk) {
    ColoredEmit *e = (ColoredEmit *)walk;
    if (colored_row_visible(e)) Clay__CloseElement();
    e->row++;
    return true;
}

// Un trozo de solo espacios no tiene letra que haya que leer.
static bool is_blank(const TramaAnsiPiece *piece) {
    for (size_t i = 0; i < piece->length; i++) if (piece->chars[i] != ' ') return false;
    return true;
}

// Las flechas de powerline (U+E0B0 a U+E0BF) y los bloques (U+2580 a U+259F)
// son formas, no letras: con otro color no se unirían con el fondo de al lado,
// ni saldrían bien las imágenes hechas con ▀ y ▄.
static bool is_shape(const TramaAnsiPiece *piece) {
    const char *p = piece->chars, *end = p + piece->length;
    if (!piece->length || (unsigned char)*p < 0xE2) return false;
    while (p < end) {
        uint32_t code = trama_utf8_next(&p);
        if (!(code >= 0xE0B0 && code <= 0xE0BF) && !(code >= 0x2580 && code <= 0x259F) && code != ' ') return false;
    }
    return true;
}

// La letra del trozo: la del elemento, con su negrita y su cursiva.
static uint16_t piece_font(const TramaAnsiPiece *piece) {
    return (uint16_t)(ui_text.font_id | (piece->style & TRAMA_ANSI_BOLD ? TRAMA_FONT_BOLD : 0) |
                      (piece->style & TRAMA_ANSI_ITALIC ? TRAMA_FONT_ITALIC : 0));
}

static float piece_width(const TramaAnsiPiece *piece, size_t length, uint16_t font_size) {
    uint16_t before = ui_text.font_id;
    ui_text.font_id = piece_font(piece);
    float width = ui_measure_text_prefix(piece->chars, length, font_size);
    ui_text.font_id = before;
    return width;
}

static Clay_Color mix(Clay_Color a, Clay_Color b, float amount) {
    return (Clay_Color){ a.r + (b.r - a.r) * amount, a.g + (b.g - a.g) * amount, a.b + (b.b - a.b) * amount, a.a };
}

// El cursor que no es un bloque es un borde de su caja: entero (hueco), solo
// abajo o solo a la izquierda.
static Clay_BorderElementConfig cursor_border(uint8_t cursor, Clay_Color color, uint16_t font_size) {
    uint16_t line = (uint16_t)(font_size >= 24 ? font_size / 12 : 2);
    Clay_BorderElementConfig border = { .color = color };
    if (cursor == TRAMA_ANSI_CURSOR_UNDERLINE) border.width.bottom = line;
    else if (cursor == TRAMA_ANSI_CURSOR_BAR) border.width.left = line;
    else if (cursor == TRAMA_ANSI_CURSOR_HOLLOW) border.width = (Clay_BorderWidth){ 1, 1, 1, 1, 0 };
    return border;
}

static bool colored_emit_run(ColoredWalk *walk, const TramaAnsiPiece *piece) {
    static const char blank[] = " ";   // un trozo vacío también ocupa su alto
    ColoredEmit *e = (ColoredEmit *)walk;
    bool real = !piece->is_virtual;
    // En un campo, las posiciones son del texto sin secuencias (el de bind);
    // en un <text>, del texto con ellas (lo que se copia se limpia después).
    size_t offset = walk->input ? piece->visible_offset : e->raw_base + piece->raw_offset;
    bool caret = e->focused && real && !e->caret_done &&
        ui_field.caret >= offset && ui_field.caret + walk->soft <= offset + piece->length;
    if (caret) e->caret_done = true;
    if (!colored_row_visible(e)) return true;
    TramaTextRenderState *state = ui_next_text_state(e->error, e->error_size);
    if (!state) return false;
    const char *chars = piece->length ? piece->chars : blank;
    *state = (TramaTextRenderState){
        .node = e->node,
        .source_text = chars,
        .source_length = piece->length,
        .source_offset = offset,
        .selection_start = e->focused && real ? ui_selection_low() : 0,
        .selection_end = e->focused && real ? ui_selection_high() : 0,
        .font_size = e->font_size,
        .font_id = piece_font(piece),
        .underline = piece->style & TRAMA_ANSI_UNDERLINE,
        .strike = piece->style & TRAMA_ANSI_STRIKE,
        // Lo virtual no se selecciona ni recibe el cursor: no es del texto.
        .selectable = real && (walk->input || (e->selectable && piece->length > 0)),
        .input = walk->input,
        .caret = caret,
        .caret_offset = caret ? ui_field.caret - offset : 0,
    };
    Clay_String text = {
        .isStaticallyAllocated = false,
        .length = (int32_t)(piece->length ? piece->length : 1),
        .chars = chars,
    };
    // Un color del tema puede ser de fondo (secondary en algunos): se aclara
    // u oscurece hasta que se lea, como el resto del texto.
    Clay_Color color = e->color;
    // El cursor de bloque es el inverso de lo que haya.
    bool inverse = piece->inverse != (piece->cursor == TRAMA_ANSI_CURSOR_BLOCK);
    bool filled = piece->background.kind != TRAMA_ANSI_COLOR_DEFAULT || inverse || piece->inverse;
    bool boxed = filled || piece->cursor;
    Clay_Color paper = ui_backdrop();
    if (filled) {
        // Con fondo o en inverso: el trozo va en una caja de ese color.
        Clay_Color under = paper;
        under.a = 255.0f;
        Clay_Color ink = piece->color.kind != TRAMA_ANSI_COLOR_DEFAULT
            ? trama_ansi_resolve(piece->color, e->color) : e->color;
        paper = piece->background.kind != TRAMA_ANSI_COLOR_DEFAULT
            ? trama_ansi_resolve(piece->background, under) : under;
        if (inverse) {
            Clay_Color swap = ink;
            ink = paper;
            paper = swap;
        }
        paper.a = e->color.a;
        color = is_shape(piece) || (is_blank(piece) && !piece->cursor) ? ink : trama_color_readable(ink, paper);
    } else if (piece->color.kind != TRAMA_ANSI_COLOR_DEFAULT) {
        color = trama_ansi_resolve(piece->color, e->color);
        if (!is_shape(piece)) color = trama_color_readable(color, paper);
    }
    Clay_Color cursor = color;
    if (piece->style & TRAMA_ANSI_DIM) color = mix(color, paper, 0.4f);
    if (boxed) {
        // Clay no da tamaño a un texto que solo son espacios (el cursor
        // sobre una celda vacía): la caja mide al menos el texto y una línea.
        float width = piece->length ? piece_width(piece, piece->length, e->font_size)
                                    : ui_measure_text_prefix(blank, 1, e->font_size);
        Clay__OpenElement();
        Clay__ConfigureOpenElement((Clay_ElementDeclaration){
            .layout = { .sizing = { CLAY_SIZING_FIT(width, 0), CLAY_SIZING_FIT(e->row_height, 0) } },
            .backgroundColor = filled ? paper : (Clay_Color){ 0 },
            .border = cursor_border(piece->cursor, cursor, e->font_size),
        });
    }
    Clay__OpenTextElement(text, (Clay_TextElementConfig){
        .userData = state,
        .textColor = color,
        .fontSize = e->font_size,
        .fontId = piece_font(piece),
        .wrapMode = CLAY_TEXT_WRAP_NONE,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    });
    if (boxed) Clay__CloseElement();
    return true;
}

static ColoredEmit colored_emit_new(const MarkupNode *node, Clay_Color color, uint16_t font_size, bool input,
                                    char *error, size_t error_size) {
    return (ColoredEmit){
        .walk = { .input = input, .row_open = colored_emit_row_open, .run = colored_emit_run,
                  .row_close = colored_emit_row_close },
        .node = node,
        .color = color,
        .font_size = font_size,
        .row_height = ui_measure_line_height(font_size),
        .error = error,
        .error_size = error_size,
    };
}

// Medirlo (campo con foco): la línea y la x del cursor y la línea más ancha.
typedef struct {
    ColoredWalk walk;
    uint16_t font_size;
    size_t caret;
    bool caret_done;
    size_t row, caret_row;
    float x, caret_x, widest;
} ColoredMeasure;

static bool colored_measure_row_open(ColoredWalk *walk) {
    ((ColoredMeasure *)walk)->x = 0.0f;
    return true;
}

static bool colored_measure_run(ColoredWalk *walk, const TramaAnsiPiece *piece) {
    ColoredMeasure *m = (ColoredMeasure *)walk;
    if (!piece->is_virtual && !m->caret_done && m->caret >= piece->visible_offset &&
        m->caret + walk->soft <= piece->visible_offset + piece->length) {
        m->caret_done = true;
        m->caret_row = m->row;
        m->caret_x = m->x + piece_width(piece, m->caret - piece->visible_offset, m->font_size);
    }
    m->x += piece_width(piece, piece->length, m->font_size);
    return true;
}

static bool colored_measure_row_close(ColoredWalk *walk) {
    ColoredMeasure *m = (ColoredMeasure *)walk;
    m->widest = fmaxf(m->widest, m->x);
    m->row++;
    return true;
}

// Lo que ocupa un <textarea> con colores y dónde queda su cursor (`caret`).
void ui_measure_colored_field(const char *colors, const char *value, size_t caret, float wrap_width, ElementStyle *st) {
    ColoredMeasure m = {
        .walk = { .input = true, .row_open = colored_measure_row_open, .run = colored_measure_run,
                  .row_close = colored_measure_row_close },
        .font_size = st->font_size,
        .caret = caret,
    };
    if (wrap_width > 0.0f) m.walk.lines = ui_wrap_lines(value, strlen(value), wrap_width, st->font_size);
    walk_colored(&m.walk, colors, value);
    st->input_caret_y = (float)m.caret_row * st->line_height;
    st->input_caret_width = m.caret_x;
    st->input_text_width = m.widest;
}

// El texto con colores de un <textarea>, si lo tiene. Puede ir un fotograma
// por detrás del campo (el programa lo recalcula después de cada tecla): el
// recorrido pone sus colores sobre lo que no cambió (TramaAnsiMerge).
const char *ui_textarea_colors(const MarkupNode *node, const TramaScope *scope) {
    if (strcmp(node->name, "textarea") != 0) return NULL;
    const char *name = markup_get_attribute(node, "colors");
    const char *colors = name ? trama_scope_get(scope, name) : NULL;
    return colors && colors[0] ? colors : NULL;
}

// <text ansi>: el texto de bind o de sus hijos, con colores.
bool ui_emit_ansi_text(const MarkupNode *node, const char *bound_value, Clay_Color color,
                       uint16_t font_size, bool selectable, char *error, size_t error_size) {
    ColoredEmit e = colored_emit_new(node, color, font_size, false, error, error_size);
    e.selectable = selectable;
    if (bound_value) return walk_colored(&e.walk, bound_value, NULL);
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (!walk_colored(&e.walk, child->text, NULL)) return false;
        e.raw_base += strlen(child->text);
    }
    return true;
}

// <textarea colors={x}>: el texto del campo (`value`) con sus colores.
bool ui_emit_colored_field(const MarkupNode *node, const char *colors, const char *value, Clay_Color color,
                           const ElementStyle *st, float wrap_width, bool focused, char *error, size_t error_size) {
    ColoredEmit e = colored_emit_new(node, color, st->font_size, true, error, error_size);
    e.focused = focused;
    if (wrap_width > 0.0f) e.walk.lines = ui_wrap_lines(value, strlen(value), wrap_width, st->font_size);
    // Las líneas que se ven (y dos más por cada lado): el alto del campo
    // es el del frame anterior (el primero, uno grande).
    float top = focused ? ui_field.scroll_y : 0.0f;
    float height = focused ? ui_field.viewport_height : 0.0f;
    if (height <= 0.0f) {
        Clay_ElementData box = Clay_GetElementData((Clay_ElementId){ .id = Clay_GetOpenElementId() });
        height = box.found && box.boundingBox.height > 0.0f ? box.boundingBox.height : 2000.0f;
    }
    if (st->line_height > 0.0f) {
        e.line_height = st->line_height;
        float first = floorf(top / st->line_height) - 2.0f;
        e.first_row = first > 0.0f ? (size_t)first : 0;
        e.last_row = (size_t)ceilf((top + height) / st->line_height) + 2;
    }
    bool ok = walk_colored(&e.walk, colors, value);
    colored_emit_gap(&e);
    return ok;
}
