// Seleccionar texto con el ratón en los <text selectable> (ui_selection): de una
// letra a otra, también entre varios textos; doble clic, la palabra; triple, la
// línea; Mayúsculas y clic, hasta ahí. En un campo, ui_field.c.
//
// La selección va por la clave de cada texto (ui_next_element_key), así que
// sigue cuando un script reconstruye el documento. Solo une textos del mismo
// <scroll> y del mismo modal.
#include "ui_internal.h"

#include "ansi.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

UiSelection ui_selection;

// ---------------------------------------------------------------- clics

#define CLICK_SECONDS 0.4
#define CLICK_DISTANCE 4.0f

void ui_count_clicks(const TramaEventState *events) {
    static double last_time;
    static Clay_Vector2 last;
    if (!events->mouse_clicked) return;
    double now = trama_animation_frame_time();
    Clay_Vector2 at = events->mouse_position;
    bool again = now >= last_time && now - last_time <= CLICK_SECONDS &&
        fabsf(at.x - last.x) <= CLICK_DISTANCE && fabsf(at.y - last.y) <= CLICK_DISTANCE;
    ui_frame.clicks = again ? ui_frame.clicks % 3 + 1 : 1;
    last_time = now;
    last = at;
}

// Lo que no es ASCII cuenta como letra (á, ñ, 日).
static bool word_byte(char c) {
    unsigned char byte = (unsigned char)c;
    return byte >= 0x80 || isalnum(byte) || byte == '_';
}

// Lo que se coge en `offset`: con un clic, nada; con dos, la palabra (o los
// espacios seguidos, o un signo); con tres, la línea.
void ui_text_span(const char *text, size_t length, size_t offset, int clicks, size_t *low, size_t *high) {
    if (offset > length) offset = length;
    *low = *high = offset;
    if (clicks <= 1 || !length) return;
    if (clicks >= 3) {
        while (*low > 0 && text[*low - 1] != '\n') --*low;
        while (*high < length && text[*high] != '\n') ++*high;
        return;
    }
    // Al final de una palabra el sitio más cercano ya es el de detrás.
    if (*low > 0 && text[*low - 1] != '\n' &&
        (*low == length || (!word_byte(text[*low]) && word_byte(text[*low - 1])))) {
        *low = ui_utf8_previous_offset(text, *low);
    }
    *high = ui_utf8_next_offset(text, length, *low);
    char first = text[*low];
    if (first == '\n') {
        *high = *low;
    } else if (word_byte(first)) {
        while (*low > 0 && word_byte(text[*low - 1])) --*low;
        while (*high < length && word_byte(text[*high])) ++*high;
    } else if (first == ' ' || first == '\t') {
        while (*low > 0 && text[*low - 1] == first) --*low;
        while (*high < length && text[*high] == first) ++*high;
    }
}

// ---------------------------------------------------------------- los textos

void ui_selection_frame_start(void) {
    ui_selection.count = 0;
    ui_selection.was_active = ui_selection.active;
}

void ui_selection_clear(void) {
    ui_selection.active = false;
    ui_selection.dragging = false;
}

void ui_selection_free(void) {
    free(ui_selection.texts);
    ui_selection = (UiSelection){ 0 };
}

// Un <text selectable> recién emitido (aún abierto): sus trozos son los
// estados desde `first_state`.
void ui_selection_note(const MarkupNode *node, TramaScope *scope, uint64_t key, bool hovered, size_t first_state) {
    if (ui_selection.count == ui_selection.capacity) {
        size_t capacity = ui_selection.capacity ? ui_selection.capacity * 2 : 32;
        SelectableText *grown = realloc(ui_selection.texts, capacity * sizeof *grown);
        if (!grown) return;   // sin memoria: este no se selecciona
        ui_selection.texts = grown;
        ui_selection.capacity = capacity;
    }
    const OpenFrame *parent = ui_top_frame();
    ui_selection.texts[ui_selection.count++] = (SelectableText){
        .key = key, .modal = parent->modal, .node = node, .scope = scope,
        .clay_id = Clay_GetOpenElementId(), .scroll = parent->scroll, .hovered = hovered,
    };
    for (size_t i = first_state; i < ui_text.state_count; i++) {
        TramaTextRenderState *state = ui_text_state_at(i);
        if (state->selectable) state->text_index = (uint32_t)ui_selection.count;
    }
}

// Todo su texto, que hay que liberar. NULL si no lo tiene.
static char *text_of(const SelectableText *text, size_t *length) {
    *length = ui_copy_text_range(text->node, text->scope, 0, 0, NULL, 0);
    char *copy = *length != SIZE_MAX ? malloc(*length + 1) : NULL;
    if (copy) ui_copy_text_range(text->node, text->scope, 0, *length, copy, *length + 1);
    return copy;
}

static bool same_place(const SelectableText *a, const SelectableText *b) {
    return a->scroll == b->scroll && a->modal == b->modal;
}

static uint64_t prefix_hash(const char *text, size_t length) {   // FNV-1a
    uint64_t hash = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < length; i++) hash = (hash ^ (unsigned char)text[i]) * 0x100000001B3ull;
    return hash;
}

static TextPoint point_at(const SelectableText *text, const char *content, size_t offset) {
    return (TextPoint){ text->key, prefix_hash(content, offset), offset };
}

// El texto de ese sitio (su índice), si sigue siendo el que era.
static bool find_point(const TextPoint *point, size_t *index) {
    for (size_t i = 0; i < ui_selection.count; i++) {
        if (ui_selection.texts[i].key != point->key) continue;
        size_t length;
        char *content = text_of(&ui_selection.texts[i], &length);
        bool same = content && point->offset <= length && prefix_hash(content, point->offset) == point->check;
        free(content);
        *index = i;
        return same;
    }
    return false;
}

// De dónde a dónde va la selección, en orden. false si no hay nada seleccionado.
typedef struct { size_t first, last, start, end; } SelectedRange;
static bool selected_range(SelectedRange *range) {
    size_t a, b;
    if (!ui_selection.active || !find_point(&ui_selection.anchor, &a) || !find_point(&ui_selection.caret, &b)) {
        return false;
    }
    size_t from = ui_selection.anchor.offset, to = ui_selection.caret.offset;
    bool forward = a < b || (a == b && from <= to);
    *range = forward ? (SelectedRange){ a, b, from, to } : (SelectedRange){ b, a, to, from };
    return a != b || from != to;
}

// ---------------------------------------------------------------- el ratón

// El trozo de texto más cercano al ratón: de `only`, o de los que están en el
// mismo sitio que `place`.
static const Clay_RenderCommand *nearest_command(Clay_RenderCommandArray commands, const SelectableText *only,
                                                 const SelectableText *place) {
    const Clay_RenderCommand *nearest = NULL;
    float nearest_distance = INFINITY;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !command->userData) continue;
        const TramaTextRenderState *state = command->userData;
        if (!state->text_index) continue;
        const SelectableText *text = &ui_selection.texts[state->text_index - 1];
        if (only ? text != only : !same_place(text, place)) continue;
        float distance = ui_distance_to_box(command->boundingBox, ui_frame.events->mouse_position);
        if (distance < nearest_distance) {
            nearest = command;
            nearest_distance = distance;
        }
    }
    return nearest;
}

// Lo que se coge en ese trozo, según los clics.
static bool span_at(const Clay_RenderCommand *command, TextPoint *low, TextPoint *high) {
    const TramaTextRenderState *state = command->userData;
    const SelectableText *text = &ui_selection.texts[state->text_index - 1];
    size_t length, from, to;
    char *content = text_of(text, &length);
    if (!content) return false;
    size_t at = ui_text_cursor_index(state, command, ui_frame.events->mouse_position.x);
    ui_text_span(content, length, at, ui_selection.clicks, &from, &to);
    if (ui_selection.clicks == 2 && ui_style_enabled(text->node, "ansi")) {
        // Las secuencias de color no son parte de la palabra.
        size_t start = state->source_offset, end = start + state->source_length;
        if (from < start) from = start;
        if (to > end) to = end;
    }
    *low = point_at(text, content, from);
    *high = point_at(text, content, to);
    free(content);
    return true;
}

static void press(Clay_RenderCommandArray commands) {
    const SelectableText *text = NULL;
    for (size_t i = 0; i < ui_selection.count; i++) {
        if (ui_selection.texts[i].hovered) text = &ui_selection.texts[i];
    }
    const Clay_RenderCommand *hit = text ? nearest_command(commands, text, NULL) : NULL;
    if (!hit) return;
    size_t start;
    bool extend = ui_frame.events->mouse_shift && ui_selection.was_active &&
        find_point(&ui_selection.anchor, &start) && same_place(&ui_selection.texts[start], text);
    ui_selection.clicks = extend ? 1 : ui_frame.clicks;
    TextPoint low, high;
    if (!span_at(hit, &low, &high)) return;
    if (extend) low = ui_selection.anchor;
    ui_selection.from = low;
    ui_selection.to = extend ? low : high;
    ui_selection.anchor = low;
    ui_selection.caret = high;
    ui_selection.active = true;
    ui_selection.dragging = ui_frame.events->mouse_down;
}

// Arrastrando: de lo que se cogió al pulsar a lo que hay bajo el ratón.
static void drag(Clay_RenderCommandArray commands) {
    size_t start, now;
    if (!find_point(&ui_selection.from, &start)) return;
    const SelectableText *place = &ui_selection.texts[start];
    const Clay_RenderCommand *hit = nearest_command(commands, NULL, place);
    TextPoint low, high;
    if (!hit || !span_at(hit, &low, &high)) return;
    now = ((const TramaTextRenderState *)hit->userData)->text_index - 1;
    bool backwards = now < start || (now == start && low.offset < ui_selection.from.offset);
    bool inside = now == start && high.offset < ui_selection.to.offset;
    ui_selection.anchor = backwards ? ui_selection.to : ui_selection.from;
    ui_selection.caret = backwards ? low : inside ? ui_selection.to : high;
    if (ui_frame.events->mouse_down && ui_selection.anchor.offset != ui_selection.caret.offset) {
        ui_autoscroll(place->scroll, ui_frame.events->mouse_position.y);
    }
}

// Ctrl+A: todo el texto en el que está la selección.
static void select_all(void) {
    size_t index, length;
    if (!find_point(&ui_selection.caret, &index)) return;
    const SelectableText *text = &ui_selection.texts[index];
    char *content = text_of(text, &length);
    if (!content) return;
    ui_selection.anchor = point_at(text, content, 0);
    ui_selection.caret = point_at(text, content, length);
    ui_selection.dragging = false;
    free(content);
}

// Con el texto ya colocado: el ratón, y lo seleccionado para el renderer.
void ui_selection_end_frame(Clay_RenderCommandArray commands) {
    const TramaEventState *events = ui_frame.events;
    if (!events) return;
    if (events->mouse_clicked) press(commands);
    else if (ui_selection.active && ui_selection.dragging && (events->mouse_down || events->mouse_released)) drag(commands);
    if (events->mouse_released) ui_selection.dragging = false;
    if (events->select_all && ui_selection.active && !ui_field.bind[0]) select_all();
    if (!ui_selection.active) return;

    SelectedRange range;
    size_t index;
    if (!selected_range(&range)) {
        // Sus textos ya no están, o dicen otra cosa.
        if (!find_point(&ui_selection.anchor, &index) || !find_point(&ui_selection.caret, &index)) ui_selection_clear();
        return;
    }
    const SelectableText *place = &ui_selection.texts[range.first];
    for (size_t i = 0; i < ui_text.state_count; i++) {
        TramaTextRenderState *state = ui_text_state_at(i);
        if (!state->text_index) continue;
        size_t text = state->text_index - 1;
        if (text < range.first || text > range.last || !same_place(&ui_selection.texts[text], place)) continue;
        state->selection_start = text == range.first ? range.start : 0;
        state->selection_end = text == range.last ? range.end : SIZE_MAX;
    }
}

// ---------------------------------------------------------------- copiar

// ¿Se ven uno al lado del otro?
static bool same_line(const SelectableText *a, const SelectableText *b) {
    Clay_ElementData x = Clay_GetElementData((Clay_ElementId){ .id = a->clay_id });
    Clay_ElementData y = Clay_GetElementData((Clay_ElementId){ .id = b->clay_id });
    if (!x.found || !y.found) return false;
    float middle = y.boundingBox.y + y.boundingBox.height / 2.0f;
    return middle > x.boundingBox.y && middle < x.boundingBox.y + x.boundingBox.height;
}

// Lo seleccionado, si cabe en `text`: cada <text> en su línea, salvo los que
// están uno al lado del otro.
bool ui_selection_copy(char *text, size_t text_size) {
    SelectedRange range;
    if (!selected_range(&range)) return false;
    const SelectableText *previous = NULL, *place = &ui_selection.texts[range.first];
    size_t used = 0;
    for (size_t i = range.first; i <= range.last; i++) {
        const SelectableText *part = &ui_selection.texts[i];
        if (!same_place(part, place)) continue;
        size_t length;
        char *content = text_of(part, &length);
        if (!content) return false;
        size_t start = i == range.first ? range.start : 0;
        if (i == range.last) content[range.end] = '\0';
        // <text ansi>: se copia sin secuencias.
        if (ui_style_enabled(part->node, "ansi")) trama_ansi_strip(content + start);
        length = strlen(content + start);
        bool fits = used + length + 2 <= text_size;
        if (fits && length) {
            if (previous) text[used++] = same_line(previous, part) ? ' ' : '\n';
            memcpy(text + used, content + start, length);
            used += length;
            previous = part;
        }
        free(content);
        if (!fits) return false;
    }
    text[used] = '\0';
    return used > 0;
}
