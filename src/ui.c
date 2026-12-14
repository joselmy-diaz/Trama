#include "ui.h"

#include "image.h"
#include "page.h"
#include "theme.h"
#include "video.h"
#include "ui_style.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const MarkupNode *last_hover_node;
static const MarkupNode *inspected_node;
static const MarkupNode *selected_text_node;
static TramaScope *selected_text_scope;
static const TramaEventState *frame_events;
static void *clay_memory;
static char focused_input[MARKUP_MAX_NAME_LENGTH];
static const MarkupNode *focused_input_node;
static TramaScope *focused_input_scope;
static Clay_ElementId focused_input_id;
static bool focused_input_id_found;
static bool focused_input_placeholder;
static float focused_input_viewport_width;
static unsigned responsive_viewport_width;
static size_t input_selection_anchor;
static size_t input_selection_caret;
static float input_horizontal_offset;
static size_t selection_anchor;
static size_t selection_caret;
static bool selection_dragging;
static TramaTextRenderState text_render_states[MARKUP_MAX_NODES];
static size_t text_render_state_count;
static Clay_ElementId scroll_container_ids[MARKUP_MAX_NODES];
static size_t scroll_container_count;
static Clay_ElementId dragged_scrollbar_id;
static float scrollbar_drag_offset;
static bool scrollbar_dragging;
static bool pointer_held_from_previous_page;
static Clay_Dimensions (*measure_text_function)(Clay_StringSlice, Clay_TextElementConfig *, void *);
static void *measure_text_user_data;
static TramaBytecode responsive_program;
static const TramaBytecode *responsive_program_source;
static const MarkupNode *responsive_program_root;
static unsigned responsive_program_breakpoint;

static size_t utf8_next_offset(const char *text, size_t length, size_t offset);
static size_t utf8_previous_offset(const char *text, size_t offset);
static bool execute_layout_bytecode(
    const TramaBytecode *program,
    TramaScope *scope,
    char *error,
    size_t error_size
);

static size_t utf8_clamp_offset(const char *text, size_t length, size_t offset) {
    if (offset > length) {
        offset = length;
    }
    while (offset > 0 && offset < length &&
           (((unsigned char)text[offset] & 0xC0) == 0x80)) {
        offset--;
    }
    return offset;
}

static void clear_input_focus(void) {
    focused_input[0] = '\0';
    focused_input_node = NULL;
    focused_input_scope = NULL;
    focused_input_id_found = false;
    focused_input_placeholder = false;
    focused_input_viewport_width = 0.0f;
    input_selection_anchor = 0;
    input_selection_caret = 0;
    input_horizontal_offset = 0.0f;
}

static unsigned active_responsive_breakpoint(unsigned width) {
    if (width >= 1536) return 1536;
    if (width >= 1280) return 1280;
    if (width >= 1024) return 1024;
    if (width >= 768) return 768;
    if (width >= 640) return 640;
    return 0;
}

static void invalidate_responsive_program(void) {
    responsive_program_source = NULL;
    responsive_program_root = NULL;
}

static void handle_clay_error(Clay_ErrorData error) {
    fprintf(stderr, "Clay: %s\n", error.errorText.chars);
}

bool trama_ui_initialize(
    int width,
    int height,
    Clay_Dimensions (*measure_text)(Clay_StringSlice, Clay_TextElementConfig *, void *),
    void *measure_text_data
) {
    measure_text_function = measure_text;
    measure_text_user_data = measure_text_data;
    size_t memory_size = Clay_MinMemorySize();
    clay_memory = malloc(memory_size);
    if (!clay_memory) {
        return false;
    }

    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(memory_size, clay_memory);
    Clay_Initialize(
        arena,
        (Clay_Dimensions){ (float)width, (float)height },
        (Clay_ErrorHandler){ .errorHandlerFunction = handle_clay_error }
    );
    Clay_SetMeasureTextFunction(measure_text, measure_text_data);
    return true;
}

void trama_ui_destroy(void) {
    Clay_SetCurrentContext(NULL);
    free(clay_memory);
    clay_memory = NULL;
    clear_input_focus();
    selected_text_node = NULL;
    selected_text_scope = NULL;
    inspected_node = NULL;
    last_hover_node = NULL;
    selection_anchor = 0;
    selection_caret = 0;
    selection_dragging = false;
    scrollbar_dragging = false;
    dragged_scrollbar_id = (Clay_ElementId){ 0 };
    pointer_held_from_previous_page = false;
    text_render_state_count = 0;
    scroll_container_count = 0;
    invalidate_responsive_program();
}

void trama_ui_reset_page_state(void) {
    last_hover_node = NULL;
    inspected_node = NULL;
    selected_text_node = NULL;
    selected_text_scope = NULL;
    clear_input_focus();
    selection_anchor = 0;
    selection_caret = 0;
    selection_dragging = false;
    scrollbar_dragging = false;
    dragged_scrollbar_id = (Clay_ElementId){ 0 };
    // El clic que provoco el cambio de pagina puede seguir pulsado: no debe
    // convertirse en un arrastre de scroll sobre la pagina nueva.
    pointer_held_from_previous_page = true;
    text_render_state_count = 0;
    scroll_container_count = 0;
    invalidate_responsive_program();
}

void trama_ui_forget_nodes(void) {
    last_hover_node = NULL;
    inspected_node = NULL;
    selected_text_node = NULL;
    selected_text_scope = NULL;
    selection_anchor = 0;
    selection_caret = 0;
    selection_dragging = false;
    focused_input_node = NULL;
    text_render_state_count = 0;
    scroll_container_count = 0;
    invalidate_responsive_program();
}

void trama_ui_filter_pointer_after_navigation(TramaEventState *events) {
    if (!events || !pointer_held_from_previous_page) {
        return;
    }
    if (events->mouse_clicked) {
        // Pulsacion nueva sobre la pagina actual.
        pointer_held_from_previous_page = false;
        return;
    }
    if (events->mouse_down) {
        events->mouse_down = false;
        events->mouse_pressed = false;
        return;
    }
    // Se solto el clic que venia de la pagina anterior.
    events->mouse_released = false;
    pointer_held_from_previous_page = false;
}

static bool dispatch_markup_event(
    const MarkupNode *node,
    const char *event_name,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    const char *action = markup_get_attribute(node, event_name);
    if (!action) {
        return true;
    }
    if (trama_events_dispatch(&scope->events, node, event_name, action, error, error_size)) {
        return true;
    }
    char detail[192];
    snprintf(detail, sizeof(detail), "%s", error);
    snprintf(error, error_size, "<%s> %s: %s", node->name, event_name, detail);
    return false;
}

static bool dispatch_element_events(
    const MarkupNode *node,
    bool hovered,
    bool text_event_order,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    const char *event_names[5];
    bool hover_started = hovered && last_hover_node != node;
    bool clicked = hovered && frame_events->mouse_clicked && !frame_events->inspector_enabled;
    bool pressed = hovered && frame_events->mouse_pressed;
    bool released = hovered && frame_events->mouse_released;
    bool wheeled = hovered && frame_events->wheel_moved;
    bool event_active[5];
    if (text_event_order) {
        const char *text_names[] = {
            "onclick", "onhover", "onmousedown", "onmouseup", "onwheel"
        };
        memcpy(event_names, text_names, sizeof(text_names));
        bool text_active[] = { clicked, hover_started, pressed, released, wheeled };
        memcpy(event_active, text_active, sizeof(text_active));
    } else {
        const char *element_names[] = {
            "onclick", "onmousedown", "onmouseup", "onwheel", "onhover"
        };
        memcpy(event_names, element_names, sizeof(element_names));
        bool element_active[] = { clicked, pressed, released, wheeled, hover_started };
        memcpy(event_active, element_active, sizeof(element_active));
    }
    if (hover_started) {
        last_hover_node = node;
    }
    for (size_t i = 0; i < 5; i++) {
        if (event_active[i] &&
            !dispatch_markup_event(node, event_names[i], scope, error, error_size)) {
            return false;
        }
    }
    if (frame_events->key_pressed &&
        !dispatch_markup_event(node, "onkeydown", scope, error, error_size)) {
        return false;
    }
    if (frame_events->key_released &&
        !dispatch_markup_event(node, "onkeyup", scope, error, error_size)) {
        return false;
    }
    return strcmp(node->name, "ui") != 0 ||
        !frame_events->window_resized ||
        dispatch_markup_event(node, "onresize", scope, error, error_size);
}

// Inicio y fin de la selección del campo con foco (en bytes).
static size_t selection_low(void) {
    return input_selection_anchor < input_selection_caret ? input_selection_anchor : input_selection_caret;
}

static size_t selection_high(void) {
    return input_selection_anchor > input_selection_caret ? input_selection_anchor : input_selection_caret;
}

// Texto de la variable del campo con foco, o NULL (con el error) si no existe.
static const char *focused_value(TramaScope *scope, char *error, size_t error_size) {
    const char *value = trama_scope_get(scope, focused_input);
    if (!value) {
        snprintf(error, error_size, "input variable not declared: '%s'", focused_input);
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
    size_t start = selection_low();
    size_t end = selection_high();
    size_t text_length = strlen(text);
    if (start > current_length || end > current_length ||
        start + text_length + current_length - end >= TRAMA_CONTEXT_VALUE_LENGTH) {
        snprintf(error, error_size, "the text exceeds the field limit");
        return false;
    }
    char updated[TRAMA_CONTEXT_VALUE_LENGTH];
    memcpy(updated, current, start);
    memcpy(updated + start, text, text_length);
    memcpy(updated + start + text_length, current + end, current_length - end + 1);
    if (!trama_scope_set(scope, focused_input, updated, error, error_size)) {
        return false;
    }
    input_selection_anchor = start + text_length;
    input_selection_caret = input_selection_anchor;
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
    size_t start = selection_low();
    size_t end = selection_high();
    if (start == end) {
        if (backwards && start > 0) {
            start = utf8_previous_offset(current, start);
        } else if (!backwards && end < length) {
            end = utf8_next_offset(current, length, end);
        } else {
            return true;
        }
    }
    input_selection_anchor = start;
    input_selection_caret = end;
    return replace_input_selection(scope, "", error, error_size);
}

static void move_input_cursor(const TramaEventState *events, const char *current) {
    size_t length = strlen(current);
    size_t start = selection_low();
    size_t end = selection_high();
    size_t cursor = input_selection_caret;
    if (!events->shift_down && start != end) {
        if (events->move_left) cursor = start;
        else if (events->move_right) cursor = end;
        else if (events->move_home) cursor = 0;
        else cursor = length;
    } else if (events->move_left) {
        cursor = utf8_previous_offset(current, cursor);
    } else if (events->move_right) {
        cursor = utf8_next_offset(current, length, cursor);
    } else if (events->move_home) {
        cursor = 0;
    } else if (events->move_end) {
        cursor = length;
    }
    if (events->shift_down) {
        if (start == end) {
            input_selection_anchor = input_selection_caret;
        }
        input_selection_caret = cursor;
    } else {
        input_selection_anchor = cursor;
        input_selection_caret = cursor;
    }
}

static bool process_input_events(
    const TramaEventState *events,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    if (events->input_error[0]) {
        snprintf(error, error_size, "%s", events->input_error);
        return false;
    }
    if (focused_input[0] == '\0') {
        return true;
    }
    const char *stored = focused_value(scope, error, error_size);
    if (!stored) {
        return false;
    }
    size_t stored_length = strlen(stored);
    input_selection_anchor = utf8_clamp_offset(stored, stored_length, input_selection_anchor);
    input_selection_caret = utf8_clamp_offset(stored, stored_length, input_selection_caret);
    if (events->select_all) {
        input_selection_anchor = 0;
        input_selection_caret = strlen(stored);
    }
    if (events->move_left || events->move_right || events->move_home || events->move_end) {
        move_input_cursor(events, trama_scope_get(scope, focused_input));
    }
    if ((events->backspace || events->delete_forward) &&
        !delete_input_selection(scope, events->backspace, error, error_size)) {
        return false;
    }
    if (events->paste &&
        !replace_input_selection(scope, events->paste_text, error, error_size)) {
        return false;
    }
    return !events->text_input[0] ||
        replace_input_selection(scope, events->text_input, error, error_size);
}

static bool emit_text_run(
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
    if (text_render_state_count >= MARKUP_MAX_NODES) {
        snprintf(error, error_size, "too many text fragments to render");
        return false;
    }
    TramaTextRenderState *state = &text_render_states[text_render_state_count++];
    *state = (TramaTextRenderState) {
        .node = node,
        .source_text = text,
        .source_length = strlen(text),
        .source_offset = source_offset,
        .font_size = font_size,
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
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT
    });
    return true;
}

static bool emit_plain_text(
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
        if (text_render_state_count >= MARKUP_MAX_NODES) {
            snprintf(error, error_size, "too many text fragments to render");
            return false;
        }
        state = &text_render_states[text_render_state_count++];
        *state = (TramaTextRenderState) {
            .node = node,
            .source_text = text,
            .source_length = length,
            .selection_start = selection_start,
            .selection_end = selection_end,
            .font_size = font_size,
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
        .wrapMode = single_line ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT
    });
    return true;
}

static bool get_text_content(
    const MarkupNode *node,
    const TramaScope *scope,
    char *text,
    size_t text_size,
    size_t *text_length
) {
    const char *binding = markup_get_attribute(node, "bind");
    if (binding) {
        const char *value = trama_scope_get(scope, binding);
        if (!value || strlen(value) >= text_size) {
            return false;
        }
        *text_length = strlen(value);
        memcpy(text, value, *text_length + 1);
        return true;
    }

    size_t length = 0;
    for (const MarkupNode *child = node->children; child; child = child->next) {
        size_t child_length = strlen(child->text);
        if (length + child_length >= text_size) {
            return false;
        }
        memcpy(text + length, child->text, child_length);
        length += child_length;
    }
    text[length] = '\0';
    *text_length = length;
    return true;
}

static size_t utf8_next_offset(const char *text, size_t length, size_t offset) {
    if (offset >= length) {
        return length;
    }
    offset++;
    while (offset < length && (((unsigned char)text[offset] & 0xC0) == 0x80)) {
        offset++;
    }
    return offset;
}

static size_t utf8_previous_offset(const char *text, size_t offset) {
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
        offset = utf8_next_offset(text, length, offset);
    }
    return offset;
}

static float measure_text_prefix(const char *text, size_t length, uint16_t font_size) {
    if (length == 0) {
        return 0.0f;
    }
    Clay_StringSlice slice = {
        .length = (int32_t)length,
        .chars = text,
        .baseChars = text
    };
    Clay_TextElementConfig config = { .fontSize = font_size };
    Clay_Dimensions dimensions = measure_text_function(
        slice,
        &config,
        measure_text_user_data
    );
    return dimensions.width;
}

static size_t text_cursor_index(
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
        offset = utf8_next_offset(line.chars, length, offset);
    }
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
        float width = measure_text_prefix(line.chars, byte_offset, state->font_size);
        if (width < target_width) {
            lower = middle + 1;
        } else {
            upper = middle;
        }
    }
    size_t right_offset = utf8_offset_for_characters(line.chars, length, lower);
    if (lower > 0) {
        size_t left_offset = utf8_offset_for_characters(line.chars, length, lower - 1);
        float left_width = measure_text_prefix(line.chars, left_offset, state->font_size);
        float right_width = measure_text_prefix(line.chars, right_offset, state->font_size);
        if (target_width - left_width <= right_width - target_width) {
            right_offset = left_offset;
        }
    }
    return state->source_offset + line_offset + right_offset;
}

static bool point_in_box(Clay_BoundingBox box, Clay_Vector2 point) {
    return point.x >= box.x && point.x <= box.x + box.width &&
        point.y >= box.y && point.y <= box.y + box.height;
}

static float distance_to_box(Clay_BoundingBox box, Clay_Vector2 point) {
    float dx = point.x < box.x
        ? box.x - point.x
        : (point.x > box.x + box.width ? point.x - box.x - box.width : 0.0f);
    float dy = point.y < box.y
        ? box.y - point.y
        : (point.y > box.y + box.height ? point.y - box.y - box.height : 0.0f);
    return dx * dx + dy * dy;
}

static const Clay_RenderCommand *find_text_command(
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
        if (point_in_box(command->boundingBox, point)) {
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
            point_in_box(command->boundingBox, point)) {
            return command;
        }
    }
    return NULL;
}

// ============================================================================
// Un elemento del documento: tipo, estilo, declaración de Clay y contenido
// ============================================================================

typedef struct {
    bool text, button, input, grid, spacer, separator, row, rect;
    bool video, image, scroll, outlet, container;
} ElementKind;

typedef struct {
    Clay_Color background;
    Clay_Color text_color;
    float padding, gap, width, height, radius, thickness;
    bool separator_vertical;
    float input_text_width;    // ancho del texto del <input> (para desplazarlo)
    float input_caret_width;   // ancho hasta el cursor del <input>
} ElementStyle;

static ElementKind element_kind(const char *name) {
    ElementKind k = { 0 };
    k.text = strcmp(name, "text") == 0;
    k.button = strcmp(name, "button") == 0;
    k.input = strcmp(name, "input") == 0;
    k.grid = strcmp(name, "grid") == 0;
    k.spacer = strcmp(name, "spacer") == 0;
    k.separator = strcmp(name, "separator") == 0;
    k.row = strcmp(name, "row") == 0;
    k.rect = strcmp(name, "rect") == 0;
    k.video = strcmp(name, "video") == 0;
    k.image = strcmp(name, "image") == 0 || k.video;
    k.scroll = strcmp(name, "scroll") == 0;
    k.outlet = strcmp(name, "outlet") == 0;
    k.container = strcmp(name, "ui") == 0 || strcmp(name, "column") == 0 ||
        k.row || k.scroll || k.grid || k.outlet;
    return k;
}

static ElementStyle default_style(const ElementKind *k) {
    const TramaTheme *theme = trama_theme_get();
    return (ElementStyle) {
        .background = { 0, 0, 0, 0 },
        .text_color = theme->text,
        .padding = k->input ? 8.0f : (k->button ? 10.0f : 0.0f),
        .height = k->input ? 40.0f : 0.0f,
        .radius = (k->input || k->button) ? 8.0f : 0.0f,
        .thickness = 1.0f,
    };
}

// ¿Es este <input> el que tiene el foco?
static bool input_has_focus(const MarkupNode *node, const TramaScope *scope) {
    const char *binding = markup_get_attribute(node, "bind");
    return focused_input_scope == scope && binding && strcmp(focused_input, binding) == 0;
}

// Un clic fuera de un <input> o texto seleccionable quita el foco y la selección.
static void clear_focus_and_selection(void) {
    clear_input_focus();
    selected_text_node = NULL;
    selected_text_scope = NULL;
    selection_dragging = false;
}

static bool open_element_with_attribute_id(const MarkupNode *node) {
    const char *id = markup_get_attribute(node, "id");
    if (!id) return false;
    Clay_String id_string = { .isStaticallyAllocated = false, .length = (int32_t)strlen(id), .chars = id };
    Clay_ElementId element_id = Clay_GetElementId(id_string);
    Clay__OpenElementWithId(element_id);
    return true;
}

// <text>: un elemento que se ajusta a su texto (o al valor de bind).
// Fondo efectivo (ya mezclado con los de debajo) de cada contenedor abierto:
// el texto se compara con él para que siempre se lea (trama_color_readable).
#define BACKDROP_MAX 128
static Clay_Color backdrop_stack[BACKDROP_MAX];
static size_t backdrop_depth;

static Clay_Color backdrop(void) {
    if (!backdrop_depth) return trama_theme_get()->canvas;
    return backdrop_stack[(backdrop_depth < BACKDROP_MAX ? backdrop_depth : BACKDROP_MAX) - 1];
}

static void backdrop_push(Clay_Color background) {
    Clay_Color effective = trama_color_over(background, backdrop());
    if (backdrop_depth < BACKDROP_MAX) backdrop_stack[backdrop_depth] = effective;
    backdrop_depth++;
}

static void backdrop_pop(void) {
    if (backdrop_depth) backdrop_depth--;
}

static bool emit_text_element(const MarkupNode *node, TramaScope *scope, char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    float font_size = theme->default_text_size;
    Clay_Color text_color = theme->text;
    if (!ui_style_number(node, "size", theme->default_text_size, &font_size) ||
        font_size < 1.0f || font_size > 256.0f ||
        !ui_style_color(node, "color", text_color, &text_color)) {
        snprintf(error, error_size, "invalid text style (line %u)", node->line);
        return false;
    }
    text_color = trama_color_readable(text_color, backdrop());
    const char *binding = markup_get_attribute(node, "bind");
    const char *bound_value = binding ? trama_scope_get(scope, binding) : NULL;
    if (binding && !bound_value) {
        snprintf(error, error_size, "variable not declared in bind: '%s'", binding);
        return false;
    }
    Clay_ElementDeclaration declaration = { 0 };
    declaration.layout.sizing.width = CLAY_SIZING_FIT(0);
    declaration.layout.sizing.height = CLAY_SIZING_FIT(0);
    if (!open_element_with_attribute_id(node)) Clay__OpenElement();
    Clay__ConfigureOpenElement(declaration);

    bool hovered = Clay_Hovered();
    bool selectable = ui_style_enabled(node, "selectable");
    bool clicked = hovered && frame_events->mouse_clicked;
    if (clicked && frame_events->inspector_enabled) {
        inspected_node = node;
    } else if (clicked && selectable) {
        selected_text_node = node;
        selected_text_scope = scope;
        clear_input_focus();
        selection_dragging = true;
    } else if (clicked) {
        clear_focus_and_selection();
    }
    if (!dispatch_element_events(node, hovered, true, scope, error, error_size)) {
        Clay__CloseElement();
        return false;
    }
    bool underline = ui_style_enabled(node, "underline");
    bool ok = true;
    if (bound_value) {
        ok = emit_text_run(bound_value, node, 0, text_color, (uint16_t)font_size,
                           underline, selectable, error, error_size);
    } else {
        size_t source_offset = 0;
        for (const MarkupNode *child = node->children; child && ok; child = child->next) {
            ok = emit_text_run(child->text, node, source_offset, text_color, (uint16_t)font_size,
                               underline, selectable, error, error_size);
            source_offset += strlen(child->text);
        }
    }
    Clay__CloseElement();
    return ok;
}

// ---------------------------------------------------------------- estilos

static bool read_input_style(const MarkupNode *node, TramaScope *scope, ElementStyle *st,
                             char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = binding ? trama_scope_get(scope, binding) : NULL;
    if (!binding || !value) {
        snprintf(error, error_size, "<input> needs a bind to a declared variable (line %u)", node->line);
        return false;
    }
    if (!ui_style_color(node, "background", theme->input_background, &st->background) ||
        !ui_style_color(node, "color", theme->input_text, &st->text_color) ||
        !ui_style_number(node, "height", 40.0f, &st->height) ||
        !ui_style_number(node, "padding", 8.0f, &st->padding) ||
        !ui_style_number(node, "radius", 8.0f, &st->radius)) {
        snprintf(error, error_size, "invalid <input> style (line %u)", node->line);
        return false;
    }
    size_t length = strlen(value);
    uint16_t size = (uint16_t)theme->input_text_size;
    st->input_text_width = measure_text_prefix(value, length, size);
    st->input_caret_width = measure_text_prefix(value, input_selection_caret < length ? input_selection_caret : length, size);
    bool is_placeholder = value[0] == '\0' && markup_get_attribute(node, "placeholder") != NULL;
    if (input_has_focus(node, scope)) focused_input_placeholder = is_placeholder;
    if (is_placeholder) {
        st->input_text_width = 0.0f;
        st->input_caret_width = 0.0f;
    }
    return true;
}

// <image> y <video>: el tamaño del recurso, o el pedido manteniendo la proporción.
static bool read_media_size(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    const TramaImageResource *image = node->render_data;
    if (!image) {
        snprintf(error, error_size, "<%s> resource not loaded (line %u)", node->name, node->line);
        return false;
    }
    float original_width = (float)image->width;
    float original_height = (float)image->height;
    const char *width_attribute = ui_style_attribute(node, "width");
    const char *height_attribute = ui_style_attribute(node, "height");
    if (width_attribute && !ui_style_number(node, "width", original_width, &st->width)) {
        snprintf(error, error_size, "invalid <%s> width (line %u)", node->name, node->line);
        return false;
    }
    if (height_attribute && !ui_style_number(node, "height", original_height, &st->height)) {
        snprintf(error, error_size, "invalid <%s> height (line %u)", node->name, node->line);
        return false;
    }
    if (!width_attribute && !height_attribute) {
        st->width = original_width;
        st->height = original_height;
    } else if (width_attribute && !height_attribute) {
        st->height = st->width * original_height / original_width;
    } else if (!width_attribute && height_attribute) {
        st->width = st->height * original_width / original_height;
    }
    if (st->width <= 0.0f || st->height <= 0.0f || st->width > 65535.0f || st->height > 65535.0f) {
        snprintf(error, error_size, "invalid resulting <%s> size (line %u)", node->name, node->line);
        return false;
    }
    return true;
}

static bool read_separator_style(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    const char *orientation = ui_style_attribute(node, "orientation");
    st->separator_vertical = orientation && strcmp(orientation, "vertical") == 0;
    if (!ui_style_color(node, "color", trama_theme_get()->separator, &st->background) ||
        !ui_style_number(node, "thickness", 1.0f, &st->thickness)) {
        snprintf(error, error_size, "invalid <separator> style (line %u)", node->line);
        return false;
    }
    return true;
}

static bool read_rect_style(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    if (!ui_style_color(node, "color", trama_theme_get()->rect, &st->background) ||
        !ui_style_number(node, "width", 120.0f, &st->width) ||
        !ui_style_number(node, "height", 48.0f, &st->height) ||
        !ui_style_number(node, "radius", 0.0f, &st->radius)) {
        snprintf(error, error_size, "invalid <rect> style (line %u)", node->line);
        return false;
    }
    return true;
}

// Contenedores y botones: fondo, relleno, separación, radio y tamaño.
static bool read_box_style(const MarkupNode *node, const ElementKind *k, ElementStyle *st,
                           char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    Clay_Color fallback = k->button ? theme->button : (k->outlet ? theme->surface : st->background);
    if (!ui_style_color(node, "background", fallback, &st->background) ||
        !ui_style_number(node, "padding", st->padding, &st->padding) ||
        !ui_style_number(node, "gap", st->gap, &st->gap) ||
        (k->button && !ui_style_color(node, "color", theme->button_text, &st->text_color)) ||
        ((k->container || k->button) && !ui_style_number(node, "radius", st->radius, &st->radius))) {
        snprintf(error, error_size, "invalid container style (line %u)", node->line);
        return false;
    }
    // Un botón sin color propio usa el color de texto que más contraste.
    if (k->button && !ui_style_attribute(node, "color") &&
        trama_color_contrast(theme->text, st->background) > trama_color_contrast(st->text_color, st->background)) {
        st->text_color = theme->text;
    }
    (void)ui_style_number(node, "width", 0.0f, &st->width);
    (void)ui_style_number(node, "height", 0.0f, &st->height);
    return true;
}

static bool read_element_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope,
                               ElementStyle *st, char *error, size_t error_size) {
    if (k->input) return read_input_style(node, scope, st, error, error_size);
    if (k->spacer) return true;
    if (k->image) return read_media_size(node, st, error, error_size);
    if (k->separator) return read_separator_style(node, st, error, error_size);
    if (k->rect) return read_rect_style(node, st, error, error_size);
    return read_box_style(node, k, st, error, error_size);
}

// ---------------------------------------------------------------- declaración

static Clay_Sizing element_sizing(const MarkupNode *node, const ElementKind *k, const ElementStyle *st) {
    bool has_width = ui_style_attribute(node, "width") != NULL;
    bool has_height = ui_style_attribute(node, "height") != NULL;
    if (k->rect || k->image) {
        return (Clay_Sizing){ CLAY_SIZING_FIXED(st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->input) {
        return (Clay_Sizing){ ui_style_sizing(node, "width", st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->spacer) {
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width) : CLAY_SIZING_FIXED(0),
            has_height ? ui_style_sizing(node, "height", st->height) : CLAY_SIZING_FIXED(0),
        };
    }
    if (k->separator) {
        bool v = st->separator_vertical;
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width)
                      : (v ? CLAY_SIZING_FIXED(st->thickness) : CLAY_SIZING_GROW(0)),
            has_height ? ui_style_sizing(node, "height", st->height)
                       : (v ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(st->thickness)),
        };
    }
    return (Clay_Sizing){
        ui_style_sizing(node, "width", st->width),
        k->button && !has_height ? CLAY_SIZING_FIT(0) : ui_style_sizing(node, "height", st->height),
    };
}

static Clay_CornerRadius uniform_radius(float radius) {
    uint16_t r = (uint16_t)radius;
    return (Clay_CornerRadius){ r, r, r, r };
}

static bool build_declaration(const MarkupNode *node, const ElementKind *k, const ElementStyle *st,
                              TramaScope *scope, Clay_ElementDeclaration *d,
                              char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    *d = (Clay_ElementDeclaration){ 0 };
    d->layout.sizing = element_sizing(node, k, st);
    if (k->image) d->image.imageData = node->render_data;
    const char *direction = ui_style_attribute(node, "direction");
    bool horizontal = direction ? strcmp(direction, "row") == 0 : k->row;
    d->layout.layoutDirection = horizontal ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;
    bool boxed = !k->rect && !k->spacer && !k->separator;   // con relleno y alineación
    if (boxed) {
        uint16_t p = (uint16_t)st->padding;
        d->layout.padding = (Clay_Padding){ .left = p, .right = p, .top = p, .bottom = p };
        d->layout.childGap = (uint16_t)st->gap;
    }
    d->backgroundColor = st->background;
    if (boxed && !ui_style_alignment(node, &d->layout.childAlignment, error, error_size)) {
        return false;
    }
    if (k->rect || k->container || k->button || k->input) {
        d->cornerRadius = uniform_radius(st->radius);
    }
    if (k->input) {
        bool focused = input_has_focus(node, scope);
        uint16_t w = focused ? 2 : 1;
        d->border.color = focused ? theme->input_border_focused : theme->input_border;
        d->border.width = (Clay_BorderWidth){ .left = w, .right = w, .top = w, .bottom = w };
        d->clip = (Clay_ClipElementConfig){
            .horizontal = true, .vertical = true, .childOffset = { -input_horizontal_offset, 0.0f }
        };
    } else if (ui_style_attribute(node, "border")) {
        // border="color": borde de 1 px que sigue las esquinas redondeadas.
        if (!ui_style_color(node, "border", theme->border, &d->border.color)) {
            snprintf(error, error_size, "invalid border color (line %u)", node->line);
            return false;
        }
        d->border.width = (Clay_BorderWidth){ 1, 1, 1, 1, 0 };
    }
    return true;
}

// Abre el elemento en Clay (con su id) y apunta los <scroll>.
static void open_element(const MarkupNode *node, const ElementKind *k) {
    const char *element_id = markup_get_attribute(node, "id");
    Clay_ElementId id;
    if (element_id) {
        Clay_String id_string = {
            .isStaticallyAllocated = false, .length = (int32_t)strlen(element_id), .chars = element_id
        };
        id = Clay_GetElementId(id_string);
    } else if (k->scroll) {
        id = Clay_GetElementIdWithIndex(CLAY_STRING("scroll"), (uint32_t)node->line);
    } else {
        Clay__OpenElement();
        return;
    }
    Clay__OpenElementWithId(id);
    if (k->scroll && scroll_container_count < MARKUP_MAX_NODES) {
        scroll_container_ids[scroll_container_count++] = id;
    }
}

// Desplaza el texto del <input> con foco para que el cursor siempre se vea.
static void keep_caret_visible(const ElementStyle *st, Clay_ElementDeclaration *d) {
    focused_input_id = (Clay_ElementId){ .id = Clay_GetOpenElementId() };
    focused_input_id_found = true;
    float available_width = focused_input_viewport_width - 2.0f * st->padding - 4.0f;
    if (available_width > 0.0f) {
        if (st->input_caret_width < input_horizontal_offset) {
            input_horizontal_offset = st->input_caret_width;
        } else if (st->input_caret_width > input_horizontal_offset + available_width) {
            input_horizontal_offset = st->input_caret_width - available_width;
        }
        float max_offset = fmaxf(0.0f, st->input_text_width - available_width);
        input_horizontal_offset = fminf(input_horizontal_offset, max_offset);
    }
    d->clip.childOffset.x = -input_horizontal_offset;
}

// ---------------------------------------------------------------- contenido

static bool emit_input_content(const MarkupNode *node, TramaScope *scope, Clay_Color text_color,
                               bool hovered, char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = trama_scope_get(scope, binding);
    if (hovered && frame_events->mouse_clicked && !frame_events->inspector_enabled) {
        snprintf(focused_input, sizeof(focused_input), "%s", binding);
        focused_input_node = node;
        focused_input_scope = scope;
        input_selection_anchor = strlen(value);
        input_selection_caret = input_selection_anchor;
        input_horizontal_offset = 0.0f;
        focused_input_viewport_width = 0.0f;
        selected_text_node = NULL;
        selected_text_scope = NULL;
        selection_dragging = false;
    }
    bool focused = input_has_focus(node, scope);
    bool has_value = value[0] != '\0';
    size_t lo = selection_low();
    size_t hi = selection_high();
    size_t selection_start = focused && has_value ? lo : 0;
    size_t selection_end = focused && has_value ? hi : 0;
    if (!has_value && markup_get_attribute(node, "placeholder")) {
        value = markup_get_attribute(node, "placeholder");
        text_color = theme->input_placeholder;
    }
    text_color = trama_color_readable(text_color, backdrop());
    return emit_plain_text(value, node, text_color, (uint16_t)theme->input_text_size,
                           selection_start, selection_end, focused,
                           has_value ? input_selection_caret : 0, true, error, error_size);
}

static bool emit_button_content(const MarkupNode *node, Clay_Color text_color, char *error, size_t error_size) {
    float size_value;
    if (!ui_style_number(node, "size", trama_theme_get()->button_text_size, &size_value) || size_value < 1.0f) {
        snprintf(error, error_size, "invalid <button> size (line %u)", node->line);
        return false;
    }
    uint16_t size = (uint16_t)size_value;
    text_color = trama_color_readable(text_color, backdrop());
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (!emit_plain_text(child->text, NULL, text_color, size, 0, 0, false, 0, false, error, error_size)) {
            return false;
        }
    }
    return true;
}

// <outlet>: la página activa del enrutador, compilada para el ancho actual.
static bool emit_outlet_content(const MarkupNode *node, char *error, size_t error_size) {
    TramaPageView *view = node->render_data;
    if (!view || !view->active_page) {
        snprintf(error, error_size, "<outlet> has no active page (line %u)", node->line);
        return false;
    }
    TramaBytecode program;
    return trama_bytecode_compile_at_width(view->active_page->document.root, &program,
                                           responsive_viewport_width, error, error_size) &&
           execute_layout_bytecode(&program, trama_page_scope(view->active_page), error, error_size);
}

// Clics sobre el elemento: inspector, foco y el video (pausa/reanuda).
static void handle_element_click(const MarkupNode *node, const ElementKind *k, bool hovered) {
    if (!hovered || !frame_events->mouse_clicked) return;
    if (frame_events->inspector_enabled) {
        inspected_node = node;
        return;
    }
    if (!k->input) clear_focus_and_selection();
}

static void toggle_video_on_click(const MarkupNode *node, bool hovered) {
    if (!hovered || !frame_events->mouse_clicked || frame_events->inspector_enabled) return;
    // Con controls (por defecto) un clic pausa o reanuda el video.
    const TramaImageResource *video = node->render_data;
    if (video && trama_video_has_controls(video->video)) trama_video_toggle(video->video);
}

// Emite un elemento. Los contenedores quedan abiertos (keep_open) para que
// el bytecode añada sus hijos; los demás se cierran aquí.
static bool emit_layout_element(
    const MarkupNode *node,
    TramaScope *scope,
    bool keep_open,
    char *error,
    size_t error_size
) {
    if (node->type != MARKUP_NODE_ELEMENT) {
        snprintf(error, error_size, "text outside of a tag that accepts it (line %u)", node->line);
        return false;
    }
    if (strcmp(node->name, "context") == 0) return true;

    ElementKind k = element_kind(node->name);
    if (k.container != keep_open) {
        snprintf(error, error_size, "bytecode instruction not valid for <%s>", node->name);
        return false;
    }
    if (k.text) return emit_text_element(node, scope, error, error_size);

    ElementStyle st = default_style(&k);
    Clay_ElementDeclaration d;
    if (!read_element_style(node, &k, scope, &st, error, error_size) ||
        !build_declaration(node, &k, &st, scope, &d, error, error_size)) {
        return false;
    }
    open_element(node, &k);
    if (k.input && input_has_focus(node, scope)) keep_caret_visible(&st, &d);
    if (k.scroll) {
        d.clip = (Clay_ClipElementConfig){
            .horizontal = false, .vertical = true, .childOffset = Clay_GetScrollOffset()
        };
    }
    Clay__ConfigureOpenElement(d);

    bool hovered = Clay_Hovered();
    if (k.button && hovered) {
        const TramaTheme *theme = trama_theme_get();
        bool custom_background = ui_style_attribute(node, "background") != NULL;
        d.backgroundColor = custom_background
            ? trama_color_adjust(st.background, frame_events->mouse_down ? -0.16f : 0.12f)
            : (frame_events->mouse_down ? theme->button_pressed : theme->button_hover);
        Clay__ConfigureOpenElement(d);
    }
    handle_element_click(node, &k, hovered);
    if (!dispatch_element_events(node, hovered, false, scope, error, error_size)) {
        Clay__CloseElement();
        return false;
    }
    if (k.video) toggle_video_on_click(node, hovered);

    // El contenido se dibuja sobre el fondo del elemento (un contenedor lo
    // deja puesto hasta su CLOSE_ELEMENT).
    backdrop_push(d.backgroundColor);
    bool ok = true;
    if (k.input) ok = emit_input_content(node, scope, st.text_color, hovered, error, error_size);
    else if (k.button) ok = emit_button_content(node, st.text_color, error, error_size);
    else if (k.outlet) ok = emit_outlet_content(node, error, error_size);

    if (!ok || !k.container) {
        backdrop_pop();
        Clay__CloseElement();
    }
    return ok;
}

static bool open_grid_row(
    const MarkupNode *grid,
    char *error,
    size_t error_size
) {
    float gap = 0.0f;
    if (!ui_style_number(grid, "gap", 0.0f, &gap)) {
        snprintf(error, error_size, "invalid gap in <grid> (line %u)", grid->line);
        return false;
    }
    Clay_ElementDeclaration declaration = { 0 };
    declaration.layout.sizing.width = CLAY_SIZING_GROW(0);
    declaration.layout.sizing.height = CLAY_SIZING_FIT(0);
    declaration.layout.layoutDirection = CLAY_LEFT_TO_RIGHT;
    declaration.layout.childGap = (uint16_t)gap;
    Clay__OpenElement();
    Clay__ConfigureOpenElement(declaration);
    return true;
}

static bool read_bytecode_node(
    const TramaBytecode *program,
    size_t *offset,
    const MarkupNode **node,
    char *error,
    size_t error_size
) {
    if (program->length - *offset < 2) {
        snprintf(error, error_size, "truncated operand in the layout bytecode");
        return false;
    }
    uint16_t index = (uint16_t)program->bytes[*offset] |
        (uint16_t)((uint16_t)program->bytes[*offset + 1] << 8);
    *offset += 2;
    if (index >= program->node_count || !program->nodes[index]) {
        snprintf(error, error_size, "invalid node reference in the layout bytecode");
        return false;
    }
    *node = program->nodes[index];
    return true;
}

static bool execute_layout_bytecode(
    const TramaBytecode *program,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    size_t offset = 0;
    size_t open_elements = 0;
    while (offset < program->length) {
        TramaBytecodeOpcode opcode = (TramaBytecodeOpcode)program->bytes[offset++];
        if (opcode == TRAMA_BYTECODE_CLOSE_ELEMENT) {
            if (open_elements == 0) {
                snprintf(error, error_size, "unexpected close in the layout bytecode");
                return false;
            }
            Clay__CloseElement();
            backdrop_pop();
            open_elements--;
            continue;
        }

        const MarkupNode *node = NULL;
        if (!read_bytecode_node(program, &offset, &node, error, error_size)) {
            return false;
        }
        if (opcode == TRAMA_BYTECODE_OPEN_GRID_ROW) {
            if (strcmp(node->name, "grid") != 0 ||
                !open_grid_row(node, error, error_size)) {
                if (!error[0]) {
                    snprintf(error, error_size, "invalid grid row instruction");
                }
                return false;
            }
            backdrop_push((Clay_Color){ 0, 0, 0, 0 });   // la fila no tiene fondo propio
            open_elements++;
        } else if (opcode == TRAMA_BYTECODE_OPEN_ELEMENT) {
            if (!emit_layout_element(node, scope, true, error, error_size)) {
                return false;
            }
            open_elements++;
        } else if (opcode == TRAMA_BYTECODE_DRAW_ELEMENT) {
            if (!emit_layout_element(node, scope, false, error, error_size)) {
                return false;
            }
        } else {
            snprintf(error, error_size, "unknown opcode in the layout bytecode");
            return false;
        }
    }
    if (open_elements != 0) {
        snprintf(error, error_size, "elements left open in the layout bytecode");
        return false;
    }
    return true;
}

void trama_ui_begin_frame(int width, int height) {
    last_hover_node = NULL;
    inspected_node = NULL;
    text_render_state_count = 0;
    scroll_container_count = 0;
    focused_input_id_found = false;
    responsive_viewport_width = width > 0 ? (unsigned)width : 0;
    ui_style_set_width(responsive_viewport_width);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)width, (float)height });
    Clay_BeginLayout();
}

bool trama_ui_build(
    const TramaBytecode *program,
    const TramaEventState *events,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    frame_events = events;
    if (events->inspector_enabled) {
        clear_input_focus();
        selected_text_node = NULL;
        selected_text_scope = NULL;
        selection_dragging = false;
    }
    TramaScope *input_scope = focused_input_scope
        ? focused_input_scope
        : scope;
    if (!process_input_events(events, input_scope, error, error_size)) {
        return false;
    }
    if (events->select_all && selected_text_node && !focused_input[0]) {
        char content[MARKUP_MAX_VALUE_LENGTH];
        size_t content_length = 0;
        TramaScope *selection_scope = selected_text_scope
            ? selected_text_scope
            : scope;
        if (!get_text_content(
                selected_text_node,
                selection_scope,
                content,
                sizeof(content),
                &content_length)) {
            snprintf(error, error_size, "could not select the whole text");
            return false;
        }
        selection_anchor = 0;
        selection_caret = content_length;
        selection_dragging = false;
    }
    if (program->node_count == 0 || !program->nodes[0]) {
        snprintf(error, error_size, "the layout program has no root");
        return false;
    }

    const MarkupNode *root = program->nodes[0];
    unsigned breakpoint = active_responsive_breakpoint(responsive_viewport_width);
    if (responsive_program_source != program ||
        responsive_program_root != root ||
        responsive_program_breakpoint != breakpoint) {
        if (!trama_bytecode_compile_at_width(
                root,
                &responsive_program,
                responsive_viewport_width,
                error,
                error_size)) {
            return false;
        }
        responsive_program_source = program;
        responsive_program_root = root;
        responsive_program_breakpoint = breakpoint;
    }
    backdrop_depth = 0;
    return execute_layout_bytecode(&responsive_program, scope, error, error_size);
}

bool trama_ui_copy_selection(const TramaScope *scope, char *text, size_t text_size) {
    if (!text || text_size == 0) {
        return false;
    }
    text[0] = '\0';
    if (focused_input[0]) {
        const TramaScope *input_scope = focused_input_scope
            ? focused_input_scope
            : scope;
        const char *value = trama_scope_get(input_scope, focused_input);
        if (!value) {
            return false;
        }
        size_t length = strlen(value);
        size_t start = selection_low();
        size_t end = selection_high();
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
    if (!selected_text_node) {
        return false;
    }
    size_t content_length = 0;
    const TramaScope *selection_scope = selected_text_scope
        ? selected_text_scope
        : scope;
    if (!get_text_content(
            selected_text_node,
            selection_scope,
            text,
            text_size,
            &content_length)) {
        text[0] = '\0';
        return false;
    }
    size_t start = selection_anchor < selection_caret ? selection_anchor : selection_caret;
    size_t end = selection_anchor > selection_caret ? selection_anchor : selection_caret;
    if (end > content_length) {
        end = content_length;
    }
    if (end <= start) {
        text[0] = '\0';
        return false;
    }
    size_t selected_length = end - start;
    if (selected_length >= text_size) {
        text[0] = '\0';
        return false;
    }
    memmove(text, text + start, selected_length);
    text[selected_length] = '\0';
    return true;
}

bool trama_ui_get_inspection_info(char *text, size_t text_size) {
    if (!text || text_size == 0 || !inspected_node) {
        return false;
    }

    const char *id = markup_get_attribute(inspected_node, "id");
    int written = snprintf(
        text,
        text_size,
        "<%s> line=%u id=%s\n",
        inspected_node->name,
        inspected_node->line,
        id ? id : "(no id)"
    );
    if (written < 0 || (size_t)written >= text_size) {
        return false;
    }
    size_t used = (size_t)written;
    for (size_t i = 0; i < inspected_node->attribute_count; i++) {
        written = snprintf(
            text + used,
            text_size - used,
            "%s%s=\"%s\"",
            i == 0 ? "" : "\n",
            inspected_node->attributes[i].name,
            inspected_node->attributes[i].value
        );
        if (written < 0 || (size_t)written >= text_size - used) {
            static const char truncated[] = "\n... (atributos truncados)";
            size_t marker_length = sizeof(truncated);
            if (text_size > marker_length) {
                memcpy(text + text_size - marker_length, truncated, marker_length);
            }
            return true;
        }
        used += (size_t)written;
    }
    return true;
}

Clay_RenderCommandArray trama_ui_end_frame(float delta_time) {
    Clay_RenderCommandArray commands = Clay_EndLayout(delta_time);
    if (focused_input_id_found) {
        Clay_ElementData input = Clay_GetElementData(focused_input_id);
        if (input.found) {
            focused_input_viewport_width = input.boundingBox.width;
        }
    }
    if (frame_events->mouse_clicked && focused_input_node) {
        const Clay_RenderCommand *hit = find_text_command(
            commands,
            focused_input_node,
            frame_events->mouse_position,
            false
        );
        if (hit) {
            const TramaTextRenderState *state = hit->userData;
            input_selection_anchor = focused_input_placeholder
                ? 0
                : text_cursor_index(state, hit, frame_events->mouse_position.x);
            input_selection_caret = input_selection_anchor;
        }
    }
    if (frame_events->mouse_clicked) {
        const Clay_RenderCommand *hit = find_selectable_text_command(
            commands,
            frame_events->mouse_position
        );
        if (hit) {
            const TramaTextRenderState *state = hit->userData;
            selected_text_node = state->node;
            selection_anchor = text_cursor_index(
                state,
                hit,
                frame_events->mouse_position.x
            );
            selection_caret = selection_anchor;
            selection_dragging = frame_events->mouse_down;
        }
    } else if (selected_text_node && selection_dragging &&
               (frame_events->mouse_down || frame_events->mouse_released)) {
        const Clay_RenderCommand *hit = find_text_command(
            commands,
            selected_text_node,
            frame_events->mouse_position,
            false
        );
        if (hit) {
            const TramaTextRenderState *state = hit->userData;
            selection_caret = text_cursor_index(
                state,
                hit,
                frame_events->mouse_position.x
            );
        }
    }
    if (frame_events->mouse_released) {
        selection_dragging = false;
    }

    size_t selected_start = selection_anchor < selection_caret
        ? selection_anchor
        : selection_caret;
    size_t selected_end = selection_anchor > selection_caret
        ? selection_anchor
        : selection_caret;
    for (size_t i = 0; i < text_render_state_count; i++) {
        TramaTextRenderState *state = &text_render_states[i];
        if (selected_text_node && state->node == selected_text_node && state->selectable) {
            state->selection_start = selected_start;
            state->selection_end = selected_end;
        }
    }
    return commands;
}

size_t trama_ui_get_scrollbar_info(TramaScrollbarInfo *items, size_t capacity) {
    if (!items) {
        return 0;
    }
    size_t count = 0;
    for (size_t i = 0; i < scroll_container_count && count < capacity; i++) {
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(scroll_container_ids[i]);
        Clay_ElementData element = Clay_GetElementData(scroll_container_ids[i]);
        if (!scroll.found || !element.found || !scroll.scrollPosition) {
            continue;
        }
        float track_width = 6.0f;
        float track_height = element.boundingBox.height - 10.0f;
        float max_scroll = scroll.contentDimensions.height -
            scroll.scrollContainerDimensions.height;
        Clay_BoundingBox track = {
            .x = element.boundingBox.x + element.boundingBox.width - track_width - 5.0f,
            .y = element.boundingBox.y + 5.0f,
            .width = track_width,
            .height = track_height
        };
        Clay_BoundingBox thumb = { 0 };
        if (max_scroll > 0.0f && track_height > 0.0f &&
            scroll.contentDimensions.height > 0.0f) {
            float ratio = scroll.scrollContainerDimensions.height /
                scroll.contentDimensions.height;
            float thumb_height = fminf(
                track_height,
                fmaxf(24.0f, track_height * ratio)
            );
            float progress = fminf(
                1.0f,
                fmaxf(0.0f, -scroll.scrollPosition->y / max_scroll)
            );
            thumb = (Clay_BoundingBox) {
                .x = track.x,
                .y = track.y + (track_height - thumb_height) * progress,
                .width = track_width,
                .height = thumb_height
            };
        }
        items[count++] = (TramaScrollbarInfo) {
            .id = scroll_container_ids[i],
            .bounds = element.boundingBox,
            .track = track,
            .thumb = thumb,
            .content_height = scroll.contentDimensions.height,
            .viewport_height = scroll.scrollContainerDimensions.height,
            .scroll_y = scroll.scrollPosition->y
        };
    }
    return count;
}

static bool point_inside_box(Clay_Vector2 point, Clay_BoundingBox box) {
    return point.x >= box.x && point.x <= box.x + box.width &&
        point.y >= box.y && point.y <= box.y + box.height;
}

static float scroll_position_after_delta(
    float position,
    float content_size,
    float viewport_size,
    float delta
) {
    float max_scroll = fmaxf(0.0f, content_size - viewport_size);
    return fminf(0.0f, fmaxf(-max_scroll, position + delta * 10.0f));
}

void trama_ui_update_scroll_containers(
    bool enable_drag_scrolling,
    Clay_Vector2 scroll_delta,
    float delta_time
) {
    Clay_ElementId hovered_scrolls[MARKUP_MAX_NODES];
    size_t hovered_scroll_count = 0;
    Clay_ElementIdArray pointer_over_ids = Clay_GetPointerOverIds();
    for (int32_t i = 0; i < pointer_over_ids.length &&
         hovered_scroll_count < MARKUP_MAX_NODES; i++) {
        Clay_ElementId *pointer_over_id = &pointer_over_ids.internalArray[i];
        for (size_t j = 0; j < scroll_container_count; j++) {
            if (pointer_over_id->id == scroll_container_ids[j].id) {
                hovered_scrolls[hovered_scroll_count++] = scroll_container_ids[j];
                break;
            }
        }
    }

    Clay_ElementId scroll_chain_target = { 0 };
    bool has_scroll_chain_target = false;
    if (scroll_delta.y != 0.0f && hovered_scroll_count > 1) {
        Clay_ScrollContainerData deepest = Clay_GetScrollContainerData(
            hovered_scrolls[hovered_scroll_count - 1]
        );
        if (deepest.found && deepest.scrollPosition) {
            float next_position = scroll_position_after_delta(
                deepest.scrollPosition->y,
                deepest.contentDimensions.height,
                deepest.scrollContainerDimensions.height,
                scroll_delta.y
            );
            if (fabsf(next_position - deepest.scrollPosition->y) < 0.01f) {
                for (size_t i = hovered_scroll_count - 1; i > 0; i--) {
                    Clay_ScrollContainerData ancestor =
                        Clay_GetScrollContainerData(hovered_scrolls[i - 1]);
                    if (!ancestor.found || !ancestor.scrollPosition) {
                        continue;
                    }
                    next_position = scroll_position_after_delta(
                        ancestor.scrollPosition->y,
                        ancestor.contentDimensions.height,
                        ancestor.scrollContainerDimensions.height,
                        scroll_delta.y
                    );
                    if (fabsf(next_position - ancestor.scrollPosition->y) >= 0.01f) {
                        scroll_chain_target = hovered_scrolls[i - 1];
                        has_scroll_chain_target = true;
                        break;
                    }
                }
            }
        }
    }

    Clay_UpdateScrollContainers(enable_drag_scrolling, scroll_delta, delta_time);
    if (has_scroll_chain_target) {
        Clay_ScrollContainerData target =
            Clay_GetScrollContainerData(scroll_chain_target);
        if (target.found && target.scrollPosition) {
            target.scrollPosition->y = scroll_position_after_delta(
                target.scrollPosition->y,
                target.contentDimensions.height,
                target.scrollContainerDimensions.height,
                scroll_delta.y
            );
        }
    }
}

bool trama_ui_handle_scrollbar_input(const TramaEventState *events) {
    if (!events) {
        return false;
    }

    TramaScrollbarInfo scrollbars[MARKUP_MAX_NODES];
    size_t count = trama_ui_get_scrollbar_info(
        scrollbars,
        sizeof(scrollbars) / sizeof(scrollbars[0])
    );

    bool started_drag = false;
    if (events->mouse_clicked) {
        const TramaScrollbarInfo *hit = NULL;
        for (size_t i = 0; i < count; i++) {
            if (scrollbars[i].thumb.height > 0.0f &&
                point_inside_box(events->mouse_position, scrollbars[i].track)) {
                hit = &scrollbars[i];
            }
        }
        if (hit) {
            dragged_scrollbar_id = hit->id;
            scrollbar_dragging = true;
            started_drag = true;
            scrollbar_drag_offset = point_inside_box(
                events->mouse_position,
                hit->thumb
            )
                ? events->mouse_position.y - hit->thumb.y
                : hit->thumb.height / 2.0f;
        }
    }

    if (!scrollbar_dragging) {
        return false;
    }

    const TramaScrollbarInfo *dragged = NULL;
    for (size_t i = 0; i < count; i++) {
        if (scrollbars[i].id.id == dragged_scrollbar_id.id) {
            dragged = &scrollbars[i];
            break;
        }
    }
    if (!dragged || dragged->thumb.height <= 0.0f) {
        scrollbar_dragging = false;
        dragged_scrollbar_id = (Clay_ElementId){ 0 };
        return false;
    }

    if (events->mouse_down || events->mouse_released || started_drag) {
        float available_track = dragged->track.height - dragged->thumb.height;
        float max_scroll = dragged->content_height - dragged->viewport_height;
        float progress = available_track > 0.0f
            ? (events->mouse_position.y - scrollbar_drag_offset -
               dragged->track.y) / available_track
            : 0.0f;
        progress = fminf(1.0f, fmaxf(0.0f, progress));
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(dragged->id);
        if (scroll.found && scroll.scrollPosition && max_scroll > 0.0f) {
            scroll.scrollPosition->y = -progress * max_scroll;
        }
    }

    bool captured = events->mouse_down || events->mouse_released || started_drag;
    if (events->mouse_released ||
        (!events->mouse_down && !events->mouse_clicked)) {
        scrollbar_dragging = false;
        dragged_scrollbar_id = (Clay_ElementId){ 0 };
    }
    return captured;
}
