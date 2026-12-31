// El campo con foco (ui_field): el cursor, la selección, lo que se escribe, se
// borra y se pega, y su desplazamiento. Cómo se dibuja, en ui_input.c.
#include "ui_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

UiField ui_field;

void ui_clear_input_focus(void) {
    ui_field.bind[0] = '\0';
    ui_field.element[0] = '\0';
    ui_field.node = NULL;
    ui_field.scope = NULL;
    ui_field.id_found = false;
    ui_field.placeholder = false;
    ui_field.viewport_width = 0.0f;
    ui_field.viewport_height = 0.0f;
    ui_field.wrap_width = 0.0f;
    ui_field.multiline = false;
    ui_field.spec = (TramaInputSpec){ 0 };
    ui_field.draft.active = false;
    ui_field.rejected = false;
    ui_field.anchor = 0;
    ui_field.caret = 0;
    ui_field.scroll_x = 0.0f;
    ui_field.scroll_y = 0.0f;
    ui_field.selecting = false;
}

// Inicio y fin de la selección del campo con foco (en bytes).
size_t ui_selection_low(void) {
    return ui_field.anchor < ui_field.caret ? ui_field.anchor : ui_field.caret;
}

size_t ui_selection_high(void) {
    return ui_field.anchor > ui_field.caret ? ui_field.anchor : ui_field.caret;
}

// Lo que se ve en el campo con foco: su variable o, en uno numérico, lo que
// está a medio escribir. NULL si la variable no existe.
const char *ui_focused_text(const TramaScope *scope) {
    const char *stored = trama_scope_get(scope, ui_field.bind);
    if (!ui_field.draft.active || !stored) return stored;
    if (trama_input_is_numeric(ui_field.spec.type) && strcmp(stored, ui_field.draft.stored) == 0) {
        return ui_field.draft.text;
    }
    ui_field.draft.active = false;   // la cambió el programa
    return stored;
}

// Guarda el texto del campo con foco. En uno numérico, la variable solo toma
// números dentro de min y max; lo demás se queda en ui_field.draft.
static bool store_focused_text(TramaScope *scope, const char *text, char *error, size_t error_size) {
    if (!trama_input_is_numeric(ui_field.spec.type)) {
        if (!trama_scope_set(scope, ui_field.bind, text, error, error_size)) return false;
        ui_field.changed = true;
        return true;
    }
    const char *stored = trama_scope_get(scope, ui_field.bind);
    char before[TRAMA_INPUT_NUMBER_LENGTH];
    snprintf(before, sizeof before, "%s", stored ? stored : "");
    char number_text[TRAMA_INPUT_NUMBER_LENGTH];
    snprintf(number_text, sizeof number_text, "%s", text);
    double number;
    bool complete = trama_input_number(text, &number);
    if (complete) {
        double inside = trama_input_clamp(&ui_field.spec, number);
        size_t length = strlen(number_text);
        if (inside != number) trama_input_format(inside, number_text, sizeof number_text);
        else if (number_text[length - 1] == '.') number_text[length - 1] = '\0';
    }
    if ((complete || !text[0]) &&
        !trama_scope_set_as(scope, ui_field.bind, number_text, TRAMA_VALUE_NUMBER, error, error_size)) {
        return false;
    }
    stored = trama_scope_get(scope, ui_field.bind);
    if (!stored) stored = "";
    if (strcmp(stored, before) != 0) ui_field.changed = true;
    snprintf(ui_field.draft.stored, sizeof ui_field.draft.stored, "%s", stored);
    snprintf(ui_field.draft.text, sizeof ui_field.draft.text, "%s", text);
    ui_field.draft.active = strcmp(ui_field.draft.stored, ui_field.draft.text) != 0;
    return true;
}

// Lo que no cabe no entra, ni un trozo: el campo sigue como estaba, con el borde
// de error hasta el siguiente cambio, y el motivo sale una vez por stderr.
static void reject_edit(const char *reason) {
    if (!ui_field.rejected) fprintf(stderr, "Not entered: %s\n", reason);
    ui_field.rejected = ui_field.bind[0] != '\0';
}

// Texto de la variable del campo con foco, o NULL (con el error) si no existe.
static const char *focused_value(TramaScope *scope, char *error, size_t error_size) {
    const char *value = ui_focused_text(scope);
    if (!value) {
        snprintf(error, error_size, "input variable not declared: '%s'", ui_field.bind);
    }
    return value;
}

static bool replace_input_selection(
    TramaScope *scope,
    const char *text,
    char *error,
    size_t error_size
) {
    const char *current = focused_value(scope, error, error_size);
    if (!current) {
        return false;
    }
    size_t current_length = strlen(current);
    size_t start = ui_selection_low();
    size_t end = ui_selection_high();
    size_t text_length = strlen(text);
    if (start > current_length || end > current_length) {
        snprintf(error, error_size, "invalid selection in the field");
        return false;
    }
    // Sin límite propio: quien guarda el valor decide (las variables de
    // <context> tienen 256 bytes; las de un script, las que haga falta).
    size_t updated_length = start + text_length + current_length - end;
    char *updated = malloc(updated_length + 1 + TRAMA_INPUT_ACCEPT_EXTRA);
    if (!updated) {
        snprintf(error, error_size, "out of memory while editing the field");
        return false;
    }
    memcpy(updated, current, start);
    memcpy(updated + start, text, text_length);
    memcpy(updated + start + text_length, current + end, current_length - end + 1);
    size_t caret = start + text_length;
    if (text_length > 0 && !trama_input_accept(&ui_field.spec, updated, &caret)) {
        free(updated);   // una letra en un número: el campo se queda como estaba
        return true;
    }
    bool stored = store_focused_text(scope, updated, error, error_size);
    free(updated);
    if (!stored) {   // p. ej., una variable de <context> no tiene sitio para tanto
        reject_edit(error);
        if (error_size) error[0] = '\0';
        return true;
    }
    ui_field.rejected = false;
    ui_field.anchor = caret;
    ui_field.caret = ui_field.anchor;
    return true;
}

static bool delete_input_selection(
    TramaScope *scope,
    bool backwards,
    char *error,
    size_t error_size
) {
    const char *current = focused_value(scope, error, error_size);
    if (!current) {
        return false;
    }
    size_t length = strlen(current);
    size_t start = ui_selection_low();
    size_t end = ui_selection_high();
    if (start == end) {
        if (backwards && start > 0) {
            start = ui_utf8_previous_offset(current, start);
        } else if (!backwards && end < length) {
            end = ui_utf8_next_offset(current, length, end);
        } else {
            return true;
        }
    }
    ui_field.anchor = start;
    ui_field.caret = end;
    return replace_input_selection(scope, "", error, error_size);
}

// <textarea>: dónde empieza la línea del texto (de '\n' a '\n') que contiene `offset`.
static size_t line_start_at(const char *text, size_t offset) {
    while (offset > 0 && text[offset - 1] != '\n') offset--;
    return offset;
}

// Las líneas que se ven del campo con foco.
static UiLines field_lines(const char *text, size_t length) {
    ui_text.font_id = ui_field.font_id;
    return ui_wrap_lines(text, length, ui_field.wrap_width, ui_field.font_size);
}

// La posición de la línea [start, end) más cerca de `x` píxeles desde su inicio.
static size_t offset_near_x(const char *text, size_t start, size_t end, float x) {
    size_t best = start;
    float best_distance = INFINITY;
    for (size_t offset = start;; offset = ui_utf8_next_offset(text, end, offset)) {
        ui_text.font_id = ui_field.font_id;
        float width = ui_measure_text_prefix(text + start, offset - start, ui_field.font_size);
        float distance = fabsf(width - x);
        if (distance < best_distance) {
            best = offset;
            best_distance = distance;
        } else {
            break;   // el ancho solo crece: ya no se acerca más
        }
        if (offset >= end) break;
    }
    return best;
}

// Arriba/abajo en un <textarea>: la misma posición horizontal en la línea de
// al lado (o el principio/final del texto si no hay más líneas).
static size_t vertical_cursor(const char *text, size_t length, size_t cursor, bool up) {
    UiLines lines = field_lines(text, length);
    size_t line = ui_line_of(lines, cursor), start = lines.starts[line];
    float x = ui_measure_text_prefix(text + start, cursor - start, ui_field.font_size);
    if (up) {
        if (line == 0) return 0;
        return offset_near_x(text, lines.starts[line - 1], ui_line_last(lines, text, length, line - 1), x);
    }
    if (line + 1 >= lines.count) return length;
    return offset_near_x(text, lines.starts[line + 1], ui_line_last(lines, text, length, line + 1), x);
}

static void move_input_cursor(const TramaEventState *events, const char *current) {
    size_t length = strlen(current);
    size_t start = ui_selection_low();
    size_t end = ui_selection_high();
    size_t cursor = ui_field.caret;
    bool multiline = ui_field.multiline;
    // Inicio/fin: de la línea que se ve en un <textarea> (con Ctrl, del texto).
    size_t home = 0, finish = length;
    if (multiline && !events->ctrl_down && (events->move_home || events->move_end)) {
        UiLines lines = field_lines(current, length);
        size_t line = ui_line_of(lines, cursor);
        home = lines.starts[line];
        finish = ui_line_last(lines, current, length, line);
    }
    if (multiline && (events->move_up || events->move_down)) {
        cursor = vertical_cursor(current, length, cursor, events->move_up);
    } else if (!events->shift_down && start != end) {
        if (events->move_left) cursor = start;
        else if (events->move_right) cursor = end;
        else if (events->move_home) cursor = home;
        else cursor = finish;
    } else if (events->move_left) {
        cursor = ui_utf8_previous_offset(current, cursor);
    } else if (events->move_right) {
        cursor = ui_utf8_next_offset(current, length, cursor);
    } else if (events->move_home) {
        cursor = home;
    } else if (events->move_end) {
        cursor = finish;
    }
    if (events->shift_down) {
        if (start == end) {
            ui_field.anchor = ui_field.caret;
        }
        ui_field.caret = cursor;
    } else {
        ui_field.anchor = cursor;
        ui_field.caret = cursor;
    }
}

bool ui_process_input_events(
    const TramaEventState *events,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    if (events->input_error[0]) reject_edit(events->input_error);
    if (ui_field.bind[0] == '\0') {
        return true;
    }
    const char *stored = ui_focused_text(scope);
    if (!stored) {   // ya no está (el objeto de una lista que se quitó)
        ui_clear_input_focus();
        return true;
    }
    size_t stored_length = strlen(stored);
    ui_field.anchor = ui_utf8_clamp_offset(stored, stored_length, ui_field.anchor);
    ui_field.caret = ui_utf8_clamp_offset(stored, stored_length, ui_field.caret);
    if (events->select_all) {
        ui_field.anchor = 0;
        ui_field.caret = strlen(stored);
    }
    bool vertical = ui_field.multiline && (events->move_up || events->move_down);
    if (events->move_left || events->move_right || events->move_home || events->move_end || vertical) {
        move_input_cursor(events, stored);
    }
    if (trama_input_is_numeric(ui_field.spec.type) && events->move_up != events->move_down) {
        char stepped[TRAMA_INPUT_NUMBER_LENGTH];
        trama_input_format(trama_input_step(&ui_field.spec, stored, events->move_up), stepped, sizeof stepped);
        if (!store_focused_text(scope, stepped, error, error_size)) return false;
        ui_field.anchor = ui_field.caret = strlen(stepped);
    }
    if ((events->backspace || events->delete_forward) &&
        !delete_input_selection(scope, events->backspace, error, error_size)) {
        return false;
    }
    // Una contraseña no se copia: cortarla sería perderla.
    if (events->cut && ui_field.spec.type != TRAMA_INPUT_TYPE_PASSWORD && ui_selection_low() != ui_selection_high() &&
        !replace_input_selection(scope, "", error, error_size)) {
        return false;
    }
    if (events->paste) {
        // En una sola línea, los saltos de línea pegados pasan a espacios.
        // (\r se quita siempre: el portapapeles puede traer \r\n).
        char *pasted = malloc(strlen(events->paste_text) + 1);
        if (!pasted) {
            snprintf(error, error_size, "out of memory while pasting");
            return false;
        }
        size_t used = 0;
        for (const char *c = events->paste_text; *c; c++) {
            if (*c == '\r') continue;
            pasted[used++] = !ui_field.multiline && (*c == '\n' || *c == '\t') ? ' ' : *c;
        }
        pasted[used] = '\0';
        bool pasted_ok = replace_input_selection(scope, pasted, error, error_size);
        free(pasted);
        if (!pasted_ok) return false;
    }
    if (ui_field.multiline && (events->newline || events->tab)) {
        // Enter mantiene la sangría de la línea; Tab escribe cuatro espacios.
        char inserted[132] = "    ";
        if (events->newline) {
            const char *current = trama_scope_get(scope, ui_field.bind);
            size_t start = line_start_at(current, ui_selection_low());
            size_t indent = 0;
            while (indent < 128 && (current[start + indent] == ' ' || current[start + indent] == '\t') &&
                   start + indent < ui_selection_low()) {
                indent++;
            }
            inserted[0] = '\n';
            memcpy(inserted + 1, current + start, indent);
            inserted[indent + 1] = '\0';
        }
        if (!replace_input_selection(scope, inserted, error, error_size)) return false;
    }
    return !events->text_input[0] ||
        replace_input_selection(scope, events->text_input, error, error_size);
}

// Lo que se ve en el campo: la variable, o lo que se está escribiendo en él.
const char *ui_input_text(const MarkupNode *node, const TramaScope *scope) {
    return ui_input_has_focus(node, scope) ? ui_focused_text(scope)
                                        : trama_scope_get(scope, markup_get_attribute(node, "bind"));
}

// ¿Es este <input> el que tiene el foco?
bool ui_input_has_focus(const MarkupNode *node, const TramaScope *scope) {
    const char *binding = markup_get_attribute(node, "bind");
    if (ui_field.scope != scope || !binding || !ui_field.bind[0]) return false;
    const char *id = markup_get_attribute(node, "id");
    if (id || ui_field.element[0]) return id && strcmp(ui_field.element, id) == 0;
    return strcmp(ui_field.bind, binding) == 0;
}

// Pone el foco en un campo, con todo su texto seleccionado (`select_all`, el
// tabulador) o el cursor al final.
void ui_focus_input(const MarkupNode *node, TramaScope *scope, const char *value, bool select_all) {
    if (!ui_input_has_focus(node, scope)) {
        ui_field.scroll_x = 0.0f;
        ui_field.scroll_y = 0.0f;
        ui_field.draft.active = false;
        ui_field.rejected = false;
    }
    snprintf(ui_field.bind, sizeof(ui_field.bind), "%s", markup_get_attribute(node, "bind"));
    const char *id = markup_get_attribute(node, "id");
    snprintf(ui_field.element, sizeof ui_field.element, "%s", id ? id : "");
    ui_field.scope = scope;
    ui_field.caret = strlen(value);
    ui_field.anchor = select_all ? 0 : ui_field.caret;
    ui_field.viewport_width = 0.0f;
    ui_field.viewport_height = 0.0f;
    ui_focus.button = 0;
    ui_selection_clear();
}

// Un clic fuera de un <input> o texto seleccionable quita el foco y la selección.
void ui_clear_focus_and_selection(void) {
    // Pulsar otra vez en el campo con foco no lo suelta (ni su desplazamiento).
    if (!ui_field.clicked_again) ui_clear_input_focus();
    ui_focus.button = 0;
    ui_selection_clear();
}

// Desplaza el texto del campo con foco para que el cursor siempre se vea
// (en un <textarea>, también hacia arriba y abajo).
void ui_keep_caret_visible(const ElementStyle *st, Clay_ElementDeclaration *d) {
    ui_field.id = (Clay_ElementId){ .id = Clay_GetOpenElementId() };
    ui_field.id_found = true;
    float available_height = ui_field.viewport_height - st->pad_top - st->pad_bottom;
    if (st->line_height > 0.0f && available_height > 0.0f) {
        if (st->input_caret_y < ui_field.scroll_y) {
            ui_field.scroll_y = st->input_caret_y;
        } else if (st->input_caret_y + st->line_height > ui_field.scroll_y + available_height) {
            ui_field.scroll_y = st->input_caret_y + st->line_height - available_height;
        }
        if (ui_field.scroll_y < 0.0f) ui_field.scroll_y = 0.0f;
        d->clip.childOffset.y = -ui_field.scroll_y;
    }
    float available_width = ui_field.viewport_width - st->pad_left - st->pad_right - st->lead - UI_CARET_ROOM;
    if (available_width > 0.0f) {
        if (st->input_caret_width < ui_field.scroll_x) {
            ui_field.scroll_x = st->input_caret_width;
        } else if (st->input_caret_width > ui_field.scroll_x + available_width) {
            ui_field.scroll_x = st->input_caret_width - available_width;
        }
        float max_offset = fmaxf(0.0f, st->input_text_width - available_width);
        ui_field.scroll_x = fminf(ui_field.scroll_x, max_offset);
    }
    d->clip.childOffset.x = -ui_field.scroll_x;
}

const char *trama_ui_field_value(void) { return ui_field.event_value; }

// La selección del campo con foco (sin ninguna, todo lo suyo), si cabe en `text`.
bool ui_field_copy(const TramaScope *scope, char *text, size_t text_size) {
    const TramaScope *input_scope = ui_field.scope
        ? ui_field.scope
        : scope;
    if (ui_field.spec.type == TRAMA_INPUT_TYPE_PASSWORD) return false;
    const char *value = ui_focused_text(input_scope);
    if (!value) {
        return false;
    }
    size_t length = strlen(value);
    size_t start = ui_selection_low();
    size_t end = ui_selection_high();
    if (start == end) {
        start = 0;
        end = length;
    }
    if (end > length || end - start >= text_size) {
        return false;
    }
    memcpy(text, value + start, end - start);
    text[end - start] = '\0';
    return true;
}

// Dónde queda el cursor del campo con foco: en una contraseña, los puntos no
// ocupan lo mismo que su texto.
static size_t field_cursor_index(const Clay_RenderCommand *hit) {
    size_t index = ui_text_cursor_index(hit->userData, hit, ui_frame.events->mouse_position.x);
    if (ui_field.spec.type != TRAMA_INPUT_TYPE_PASSWORD) return index;
    const char *value = trama_scope_get(ui_field.scope, ui_field.bind);
    return value ? trama_input_unmask_offset(value, index) : 0;
}

// Lo que se coge en ese sitio: nada, la palabra o la línea. Una contraseña,
// entera: no se dice dónde acaban sus palabras.
static void field_span(size_t at, size_t *low, size_t *high) {
    const char *value = ui_focused_text(ui_field.scope);
    size_t length = value ? strlen(value) : 0;
    if (ui_field.spec.type == TRAMA_INPUT_TYPE_PASSWORD && ui_field.clicks > 1) {
        *low = 0;
        *high = length;
        return;
    }
    ui_text_span(value ? value : "", length, at, ui_field.clicks, low, high);
}

// Con el texto ya colocado: la caja del campo y el ratón en él.
void ui_field_end_frame(Clay_RenderCommandArray commands) {
    if (ui_field.id_found) {
        Clay_ElementData input = Clay_GetElementData(ui_field.id);
        if (input.found) {
            ui_field.viewport_width = input.boundingBox.width;
            ui_field.viewport_height = input.boundingBox.height;
        }
    }
    // Clic en el campo: el cursor va ahí. Arrastrar con el botón pulsado selecciona.
    bool dragging_input = ui_field.selecting && !ui_frame.events->mouse_clicked &&
        (ui_frame.events->mouse_down || ui_frame.events->mouse_released);
    if (dragging_input && ui_field.node && !ui_field.placeholder) {
        const Clay_RenderCommand *hit = ui_find_text_command(
            commands,
            ui_field.node,
            ui_frame.events->mouse_position,
            false
        );
        if (hit) {
            size_t low, high;
            field_span(field_cursor_index(hit), &low, &high);
            bool backwards = low < ui_field.from;
            ui_field.anchor = backwards ? ui_field.to : ui_field.from;
            ui_field.caret = backwards ? low : high > ui_field.to ? high : ui_field.to;
        }
    }
    if (ui_frame.events->mouse_released || !ui_frame.events->mouse_down) {
        ui_field.selecting = ui_frame.events->mouse_clicked && ui_frame.events->mouse_down && ui_field.selecting;
    }
    if (ui_frame.events->mouse_clicked && ui_field.node) {
        const Clay_RenderCommand *hit = ui_find_text_command(
            commands,
            ui_field.node,
            ui_frame.events->mouse_position,
            false
        );
        if (hit) {
            size_t at = ui_field.placeholder ? 0 : field_cursor_index(hit);
            const char *value = ui_field.multiline && !ui_field.placeholder ? ui_focused_text(ui_field.scope) : NULL;
            if (value && ui_field.wrap_width > 0.0f) {
                // A la derecha de una línea partida: en ella, no al principio de la de abajo.
                const TramaTextRenderState *state = hit->userData;
                size_t length = strlen(value);
                UiLines lines = field_lines(value, length);
                size_t last = ui_line_last(lines, value, length, ui_line_of(lines, state->source_offset));
                if (at > last) at = last;
            }
            // Mayúsculas y clic: hasta ahí desde donde empezaba.
            bool extend = ui_field.clicked_again && ui_frame.events->mouse_shift;
            ui_field.clicks = extend || ui_field.placeholder ? 1 : ui_frame.clicks;
            field_span(at, &ui_field.from, &ui_field.to);
            if (extend) ui_field.from = ui_field.to = ui_field.anchor_before;
            ui_field.anchor = ui_field.from;
            ui_field.caret = extend ? at : ui_field.to;
        }
    }
}
