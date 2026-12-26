// Texto: medirlo, emitirlo a Clay y saber qué letra hay bajo el ratón (ui_text),
// y lo seleccionado en un <text selectable> (ui_selection).
#include "ui_internal.h"

#include "ansi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

UiText ui_text;

UiSelection ui_selection;

static TramaTextRenderState *text_state_at(size_t index) {
    return &ui_text.state_blocks[index / TEXT_STATE_BLOCK][index % TEXT_STATE_BLOCK];
}

// El siguiente estado de texto del frame, o NULL (con el motivo) si no cabe.
TramaTextRenderState *ui_next_text_state(char *error, size_t error_size) {
    size_t block = ui_text.state_count / TEXT_STATE_BLOCK;
    if (ui_text.state_count >= TRAMA_MAX_TEXT_RUNS) {
        snprintf(error, error_size, "too many text fragments to render");
        return NULL;
    }
    if (!ui_text.state_blocks[block]) {
        ui_text.state_blocks[block] = malloc(TEXT_STATE_BLOCK * sizeof(TramaTextRenderState));
        if (!ui_text.state_blocks[block]) {
            snprintf(error, error_size, "out of memory for the text");
            return NULL;
        }
    }
    return text_state_at(ui_text.state_count++);
}

void ui_free_text_states(void) {
    for (size_t i = 0; i < sizeof ui_text.state_blocks / sizeof ui_text.state_blocks[0]; i++) {
        free(ui_text.state_blocks[i]);
        ui_text.state_blocks[i] = NULL;
    }
}

size_t ui_utf8_clamp_offset(const char *text, size_t length, size_t offset) {
    if (offset > length) {
        offset = length;
    }
    while (offset > 0 && offset < length &&
           (((unsigned char)text[offset] & 0xC0) == 0x80)) {
        offset--;
    }
    return offset;
}

bool ui_emit_text_run(
    const char *text,
    const MarkupNode *node,
    size_t source_offset,
    Clay_Color color,
    uint16_t font_size,
    bool underline,
    bool selectable,
    char *error,
    size_t error_size
) {
    if (!text || !text[0]) {
        return true;
    }
    // El texto partido en varias líneas ocupa el ancho entero: dentro de él,
    // cada línea va también a su lado.
    const char *align = ui_style_attribute(node, "align");
    TramaTextRenderState *state = ui_next_text_state(error, error_size);
    if (!state) return false;
    *state = (TramaTextRenderState) {
        .node = node,
        .source_text = text,
        .source_length = strlen(text),
        .source_offset = source_offset,
        .font_size = font_size,
        .font_id = ui_text.font_id,
        .underline = underline,
        .selectable = selectable
    };
    Clay_String clay_text = {
        .isStaticallyAllocated = false,
        .length = (int32_t)strlen(text),
        .chars = text
    };
    Clay__OpenTextElement(clay_text, (Clay_TextElementConfig) {
        .userData = state,
        .textColor = color,
        .fontSize = font_size,
        .fontId = ui_text.font_id,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
        .textAlignment = !align ? CLAY_TEXT_ALIGN_LEFT
            : strcmp(align, "center") == 0 ? CLAY_TEXT_ALIGN_CENTER
            : strcmp(align, "right") == 0 ? CLAY_TEXT_ALIGN_RIGHT : CLAY_TEXT_ALIGN_LEFT
    });
    return true;
}

bool ui_emit_plain_text(
    const char *text,
    const MarkupNode *node,
    Clay_Color color,
    uint16_t font_size,
    size_t selection_start,
    size_t selection_end,
    bool caret,
    size_t caret_offset,
    bool single_line,
    char *error,
    size_t error_size
) {
    if (!text || (!text[0] && !caret)) {
        return true;
    }
    TramaTextRenderState *state = NULL;
    size_t length = strlen(text);
    if (node || selection_end > selection_start || caret) {
        state = ui_next_text_state(error, error_size);
        if (!state) return false;
        *state = (TramaTextRenderState) {
            .node = node,
            .source_text = text,
            .source_length = length,
            .selection_start = selection_start,
            .selection_end = selection_end,
            .font_size = font_size,
            .font_id = ui_text.font_id,
            .selectable = node != NULL || selection_end > selection_start,
            .input = single_line,
            .caret = caret,
            .caret_offset = caret_offset
        };
    }
    Clay_String clay_text = {
        .isStaticallyAllocated = false,
        .length = (int32_t)length,
        .chars = text
    };
    Clay__OpenTextElement(clay_text, (Clay_TextElementConfig) {
        .userData = state,
        .textColor = color,
        .fontSize = font_size,
        .fontId = ui_text.font_id,
        .wrapMode = single_line ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT
    });
    return true;
}

// El texto de un <text>, a trozos (el de bind o el de sus hijos): copia en
// `out` lo que hay entre start y end, sin pasar de out_size, y devuelve cuánto
// mide todo. Con out NULL solo mide. SIZE_MAX: bind sin valor.
size_t ui_copy_text_range(const MarkupNode *node, const TramaScope *scope,
                              size_t start, size_t end, char *out, size_t out_size) {
    const char *binding = markup_get_attribute(node, "bind");
    const MarkupNode *child = binding ? NULL : node->children;
    const char *piece = binding ? trama_scope_get(scope, binding) : child ? child->text : "";
    if (!piece) return SIZE_MAX;
    size_t length = 0, used = 0;
    while (piece) {
        size_t piece_length = strlen(piece);
        size_t from = start > length ? start - length : 0;
        size_t to = end > length ? end - length : 0;
        if (to > piece_length) to = piece_length;
        if (out && from < to && used + (to - from) < out_size) {
            memcpy(out + used, piece + from, to - from);
            used += to - from;
        }
        length += piece_length;
        child = child ? child->next : NULL;
        piece = child ? child->text : NULL;
    }
    if (out && out_size > 0) out[used] = '\0';
    return length;
}

size_t ui_utf8_next_offset(const char *text, size_t length, size_t offset) {
    if (offset >= length) {
        return length;
    }
    offset++;
    while (offset < length && (((unsigned char)text[offset] & 0xC0) == 0x80)) {
        offset++;
    }
    return offset;
}

size_t ui_utf8_previous_offset(const char *text, size_t offset) {
    if (offset == 0) {
        return 0;
    }
    offset--;
    while (offset > 0 && (((unsigned char)text[offset] & 0xC0) == 0x80)) {
        offset--;
    }
    return offset;
}

static size_t utf8_offset_for_characters(const char *text, size_t length, size_t characters) {
    size_t offset = 0;
    while (characters-- > 0 && offset < length) {
        offset = ui_utf8_next_offset(text, length, offset);
    }
    return offset;
}

float ui_measure_text_prefix(const char *text, size_t length, uint16_t font_size) {
    if (length == 0) {
        return 0.0f;
    }
    Clay_StringSlice slice = {
        .length = (int32_t)length,
        .chars = text,
        .baseChars = text
    };
    Clay_TextElementConfig config = { .fontSize = font_size, .fontId = ui_text.font_id };
    Clay_Dimensions dimensions = ui_text.measure(
        slice,
        &config,
        ui_text.measure_data
    );
    return dimensions.width;
}

// Alto de una línea de texto de ese tamaño (para <textarea>).
float ui_measure_line_height(uint16_t font_size) {
    Clay_StringSlice slice = { .length = 2, .chars = "Ay", .baseChars = "Ay" };
    Clay_TextElementConfig config = { .fontSize = font_size, .fontId = ui_text.font_id };
    return ui_text.measure(slice, &config, ui_text.measure_data).height;
}

size_t ui_text_cursor_index(
    const TramaTextRenderState *state,
    const Clay_RenderCommand *command,
    float pointer_x
) {
    Clay_StringSlice line = command->renderData.text.stringContents;
    size_t length = (size_t)line.length;
    size_t line_offset = 0;
    if (line.baseChars == state->source_text && line.chars >= line.baseChars) {
        line_offset = (size_t)(line.chars - line.baseChars);
    }
    size_t character_count = 0;
    for (size_t offset = 0; offset < length; character_count++) {
        offset = ui_utf8_next_offset(line.chars, length, offset);
    }
    // Una línea vacía de <textarea> se dibuja como " ", pero no tiene nada.
    if (state->input && state->source_length == 0) {
        return state->source_offset;
    }
    ui_text.font_id = state->font_id;
    float target_width = pointer_x - command->boundingBox.x;
    if (target_width <= 0.0f) {
        return state->source_offset + line_offset;
    }
    if (target_width >= command->boundingBox.width) {
        return state->source_offset + line_offset + length;
    }

    size_t lower = 0;
    size_t upper = character_count;
    while (lower < upper) {
        size_t middle = lower + (upper - lower) / 2;
        size_t byte_offset = utf8_offset_for_characters(line.chars, length, middle);
        float width = ui_measure_text_prefix(line.chars, byte_offset, state->font_size);
        if (width < target_width) {
            lower = middle + 1;
        } else {
            upper = middle;
        }
    }
    size_t right_offset = utf8_offset_for_characters(line.chars, length, lower);
    if (lower > 0) {
        size_t left_offset = utf8_offset_for_characters(line.chars, length, lower - 1);
        float left_width = ui_measure_text_prefix(line.chars, left_offset, state->font_size);
        float right_width = ui_measure_text_prefix(line.chars, right_offset, state->font_size);
        if (target_width - left_width <= right_width - target_width) {
            right_offset = left_offset;
        }
    }
    return state->source_offset + line_offset + right_offset;
}

bool ui_point_in_box(Clay_BoundingBox box, Clay_Vector2 point) {
    return point.x >= box.x && point.x <= box.x + box.width &&
        point.y >= box.y && point.y <= box.y + box.height;
}

// Lo lejos que está el punto de una línea de texto: primero cuenta la
// altura (la línea a esa altura, aunque otra más larga quede más cerca en
// diagonal) y luego la distancia horizontal.
static float distance_to_box(Clay_BoundingBox box, Clay_Vector2 point) {
    float dx = point.x < box.x
        ? box.x - point.x
        : (point.x > box.x + box.width ? point.x - box.x - box.width : 0.0f);
    float dy = point.y < box.y
        ? box.y - point.y
        : (point.y > box.y + box.height ? point.y - box.y - box.height : 0.0f);
    return dy * 100000.0f + dx;
}

const Clay_RenderCommand *ui_find_text_command(
    Clay_RenderCommandArray commands,
    const MarkupNode *node,
    Clay_Vector2 point,
    bool require_hit
) {
    const Clay_RenderCommand *nearest = NULL;
    float nearest_distance = INFINITY;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !command->userData) {
            continue;
        }
        const TramaTextRenderState *state = command->userData;
        if (!state->selectable || state->node != node) {
            continue;
        }
        if (ui_point_in_box(command->boundingBox, point)) {
            return command;
        }
        if (!require_hit) {
            float distance = distance_to_box(command->boundingBox, point);
            if (distance < nearest_distance) {
                nearest = command;
                nearest_distance = distance;
            }
        }
    }
    return nearest;
}

static const Clay_RenderCommand *find_selectable_text_command(
    Clay_RenderCommandArray commands,
    Clay_Vector2 point
) {
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !command->userData) {
            continue;
        }
        const TramaTextRenderState *state = command->userData;
        if (state->node && state->selectable && !state->input &&
            ui_point_in_box(command->boundingBox, point)) {
            return command;
        }
    }
    return NULL;
}

// Lo seleccionado en un <text selectable>, si cabe en `text`.
bool ui_selection_copy(const TramaScope *scope, char *text, size_t text_size) {
    if (!ui_selection.node) {
        return false;
    }
    const TramaScope *selection_scope = ui_selection.scope
        ? ui_selection.scope
        : scope;
    size_t start = ui_selection.anchor < ui_selection.caret ? ui_selection.anchor : ui_selection.caret;
    size_t end = ui_selection.anchor > ui_selection.caret ? ui_selection.anchor : ui_selection.caret;
    size_t content_length = ui_copy_text_range(ui_selection.node, selection_scope, 0, 0, NULL, 0);
    if (content_length == SIZE_MAX) {
        return false;
    }
    if (end > content_length) {
        end = content_length;
    }
    if (end <= start || end - start >= text_size) {
        return false;
    }
    ui_copy_text_range(ui_selection.node, selection_scope, start, end, text, text_size);
    // <text ansi>: la selección empieza en texto real; se copia sin
    // secuencias ni texto virtual.
    if (ui_style_enabled(ui_selection.node, "ansi")) trama_ansi_strip(text);
    return true;
}

// El ratón en el texto seleccionable, y lo seleccionado para el renderer.
void ui_selection_end_frame(Clay_RenderCommandArray commands) {
    if (ui_frame.events->mouse_clicked) {
        const Clay_RenderCommand *hit = find_selectable_text_command(
            commands,
            ui_frame.events->mouse_position
        );
        if (hit) {
            const TramaTextRenderState *state = hit->userData;
            ui_selection.node = state->node;
            ui_selection.anchor = ui_text_cursor_index(
                state,
                hit,
                ui_frame.events->mouse_position.x
            );
            ui_selection.caret = ui_selection.anchor;
            ui_selection.dragging = ui_frame.events->mouse_down;
        }
    } else if (ui_selection.node && ui_selection.dragging &&
               (ui_frame.events->mouse_down || ui_frame.events->mouse_released)) {
        const Clay_RenderCommand *hit = ui_find_text_command(
            commands,
            ui_selection.node,
            ui_frame.events->mouse_position,
            false
        );
        if (hit) {
            const TramaTextRenderState *state = hit->userData;
            ui_selection.caret = ui_text_cursor_index(
                state,
                hit,
                ui_frame.events->mouse_position.x
            );
        }
    }
    if (ui_frame.events->mouse_released) {
        ui_selection.dragging = false;
    }

    size_t selected_start = ui_selection.anchor < ui_selection.caret
        ? ui_selection.anchor
        : ui_selection.caret;
    size_t selected_end = ui_selection.anchor > ui_selection.caret
        ? ui_selection.anchor
        : ui_selection.caret;
    for (size_t i = 0; i < ui_text.state_count; i++) {
        TramaTextRenderState *state = text_state_at(i);
        if (ui_selection.node && state->node == ui_selection.node && state->selectable) {
            state->selection_start = selected_start;
            state->selection_end = selected_end;
        }
    }
}
