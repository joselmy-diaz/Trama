// Construir un fotograma: el programa de layout del documento (bytecode) se
// recorre emitiendo cada elemento a Clay. También abrir, cerrar y vaciar la
// interfaz. Suyo: `responsive` (el programa para el ancho actual). Lo demás, por
// asuntos, en ui_*.c; quién lleva cada parte del estado, en ui_internal.h.
#include "ui_internal.h"

#include "page.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Elementos de Clay en un fotograma (cada texto es uno más que su etiqueta).
#define TRAMA_MAX_LAYOUT_ELEMENTS 65536
static void *clay_memory;
static bool pointer_held_from_previous_page;
// El programa de layout del documento, compilado para el ancho actual.
static struct {
    TramaBytecode program;
    const TramaBytecode *source;
    const MarkupNode *root;
    unsigned breakpoint;
} responsive;

static bool execute_layout_bytecode(
    const TramaBytecode *program,
    TramaScope *scope,
    char *error,
    size_t error_size
);

static unsigned active_responsive_breakpoint(unsigned width) {
    if (width >= 1536) return 1536;
    if (width >= 1280) return 1280;
    if (width >= 1024) return 1024;
    if (width >= 768) return 768;
    if (width >= 640) return 640;
    return 0;
}

static void invalidate_responsive_program(void) {
    responsive.source = NULL;
    responsive.root = NULL;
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
    ui_text.measure = measure_text;
    ui_text.measure_data = measure_text_data;
    // Clay reserva de una vez para el máximo, pero el sistema solo da las
    // páginas que se tocan: una ventana pequeña no gasta más.
    Clay_SetMaxElementCount(TRAMA_MAX_LAYOUT_ELEMENTS);
    Clay_SetMaxMeasureTextCacheWordCount(TRAMA_MAX_LAYOUT_ELEMENTS);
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
    trama_animation_free();
    trama_bytecode_free(&responsive.program);
    ui_free_frame_draws();
    ui_free_text_states();
    free(clay_memory);
    clay_memory = NULL;
    ui_clear_input_focus();
    free(ui_focus.items);
    ui_focus.items = NULL;
    ui_focus.count = ui_focus.capacity = 0;
    ui_focus.modal_count = 0;
    ui_focus.moves = false;
    ui_focus.button = 0;
    ui_selection_free();
    ui_select_free();
    ui_wrap_free();
    ui_scroll_reset();
    ui_frame.hover_node = NULL;
    ui_scroll.bar_dragging = false;
    ui_scroll.bar_id = (Clay_ElementId){ 0 };
    pointer_held_from_previous_page = false;
    ui_text.state_count = 0;
    ui_scroll.count = 0;
    invalidate_responsive_program();
}

void trama_ui_reset_page_state(void) {
    ui_modals_reset();
    ui_mouse_reset();
    ui_frame.hover_node = NULL;
    ui_frame.menu.found = false;   // su documento ya no está
    ui_selection_clear();
    ui_selection.count = 0;
    ui_select_reset();
    ui_clear_input_focus();
    ui_focus.count = 0;
    ui_focus.button = 0;
    ui_scroll.bar_dragging = false;
    ui_scroll.bar_id = (Clay_ElementId){ 0 };
    // El clic que provoco el cambio de pagina puede seguir pulsado: no debe
    // convertirse en un arrastre de scroll sobre la pagina nueva.
    pointer_held_from_previous_page = true;
    trama_animation_reset();   // otra página: sus elementos no vienen de los de antes
    ui_drag_reset();              // ni lo que se movió en ella
    ui_text.state_count = 0;
    ui_scroll.count = 0;
    invalidate_responsive_program();
}

void trama_ui_forget_nodes(void) {
    ui_frame.hover_node = NULL;
    ui_selection.count = 0;   // lo seleccionado sigue: va por clave
    ui_field.node = NULL;
    ui_text.state_count = 0;
    // Los <scroll> no se olvidan: son identificadores de Clay, no nodos, y
    // este fotograma aún tiene que dibujar sus barras (y seguir un arrastre).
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

bool trama_ui_measure_text(const char *text, size_t length, uint16_t font_size, bool mono,
                           float *width, float *height) {
    if (!clay_memory || !ui_text.measure || length > INT32_MAX) return false;
    uint16_t previous = ui_text.font_id;   // puede llamarse a mitad de un fotograma
    ui_text.font_id = mono ? TRAMA_FONT_MONO : 0;
    *width = ui_measure_text_prefix(text, length, font_size);
    *height = ui_measure_line_height(font_size);
    ui_text.font_id = previous;
    return true;
}

// <outlet>: la página activa del enrutador, compilada para el ancho actual.
static bool emit_outlet_content(const MarkupNode *node, char *error, size_t error_size) {
    TramaPageView *view = node->render_data;
    if (!view || !view->active_page) {
        snprintf(error, error_size, "<outlet> has no active page (line %u)", node->line);
        return false;
    }
    TramaBytecode program = { 0 };
    bool ok = trama_bytecode_compile_at_width(view->active_page->document.root, &program,
                                              ui_frame.width, error, error_size) &&
              execute_layout_bytecode(&program, trama_page_scope(view->active_page), error, error_size);
    trama_bytecode_free(&program);
    return ok;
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
    const char *font = ui_style_attribute(node, "font");
    ui_text.font_id = (uint16_t)((font && strcmp(font, "mono") == 0 ? TRAMA_FONT_MONO : 0) |
                              (ui_style_enabled(node, "bold") ? TRAMA_FONT_BOLD : 0));
    ui_note_onkey(node);
    ui_place_between(node);

    ElementKind k = ui_element_kind(node->name);
    if (k.container != keep_open) {
        snprintf(error, error_size, "bytecode instruction not valid for <%s>", node->name);
        return false;
    }
    if (k.input && !k.textarea) {
        k.type = trama_input_spec(node).type;
        k.control = trama_input_is_control(k.type);
        k.input = !k.control;
    }
    k.pressable = ui_is_pressable(node, &k);
    if (k.text) return ui_emit_text_element(node, scope, error, error_size);

    ElementStyle st = ui_default_style(&k);
    Clay_ElementDeclaration d;
    Motion motion;
    if (!ui_read_element_style(node, &k, scope, &st, error, error_size) ||
        !ui_build_declaration(node, &k, &st, scope, &d, error, error_size) ||
        !ui_motion_begin(node, &motion, error, error_size)) {
        return false;
    }
    ui_open_element(node, &k);
    motion.disabled = (k.input || k.button || k.control) && ui_style_enabled(node, "disabled");
    if (k.input || k.pressable) ui_update_focus(node, &k, scope, &motion);
    if (k.input && motion.focused) ui_keep_caret_visible(&st, &d);
    if (k.scroll) {
        ui_scroll_note(node, Clay_GetOpenElementId());
        d.clip = (Clay_ClipElementConfig){
            .horizontal = false, .vertical = true, .childOffset = Clay_GetScrollOffset()
        };
    }
    bool hovered = Clay_Hovered();
    ui_note_cursor(node, &k, &motion, hovered);
    if (motion.disabled) hovered = false;   // ni hover:, ni eventos, ni foco
    ui_apply_layer(node, &k, &d, &motion, hovered);
    float opacity = ui_apply_motion(node, &k, &st, &d, &motion, hovered);
    Clay__ConfigureOpenElement(d);
    ui_handle_element_click(&k, hovered);
    if (!(motion.disabled || ui_dispatch_element_events(node, motion.key, hovered, false, scope, error, error_size)) ||
        !ui_dispatch_focus_events(node, &k, &motion, scope, error, error_size) ||
        !ui_dispatch_drag_events(node, &motion, scope, error, error_size) ||
        !ui_dispatch_select_events(node, &motion, scope, error, error_size) ||
        (k.control && !motion.disabled &&
         !ui_use_control(node, &k, &st, &motion, scope, hovered, error, error_size))) {
        Clay__CloseElement();
        return false;
    }
    if (k.scroll && ui_scroll_ended(Clay_GetOpenElementId()) &&
        !ui_dispatch_markup_event(node, "onend", scope, error, error_size)) {
        Clay__CloseElement();
        return false;
    }
    if (k.video) ui_toggle_video_on_click(node, hovered);

    // El contenido se dibuja sobre el fondo del elemento (un contenedor lo
    // deja puesto hasta su CLOSE_ELEMENT).
    UiFree free_width = ui_free_axis(node, "width", &d), free_height = ui_free_axis(node, "height", &d);
    ui_backdrop_push(d.backgroundColor, opacity, motion.key, motion.replay);
    ui_layer_frame(&motion);
    if (ui_tree.depth <= BACKDROP_MAX) {
        if (k.scroll) ui_top_frame()->scroll = Clay_GetOpenElementId();
        if (k.selection) ui_top_frame()->area = motion.key;
        ui_top_frame()->free_width = free_width;
        ui_top_frame()->free_height = free_height;
        ui_frame_sizing(node, &d);
    }
    if (k.container && !ui_open_modal(node, &motion, scope, error, error_size)) {
        ui_backdrop_pop();
        Clay__CloseElement();
        return false;
    }
    if (k.container && ui_style_attribute(node, "justify")) {
        OpenFrame *frame = ui_top_frame();
        frame->between = true;
        frame->between_row = d.layout.layoutDirection == CLAY_LEFT_TO_RIGHT;
        frame->between_gap = st.gap;
    }
    bool ok = true;
    if (k.input) ok = ui_emit_input_content(node, scope, &st, hovered, error, error_size);
    else if (k.type == TRAMA_INPUT_TYPE_CHECKBOX) ok = ui_emit_check_mark(&st, error, error_size);
    else if (k.type == TRAMA_INPUT_TYPE_RANGE) ui_emit_range_content(node, scope, &st);
    else if (k.button) ok = ui_emit_button_content(node, st.text_color, error, error_size);
    else if (k.outlet) ok = emit_outlet_content(node, error, error_size);

    if (!ok || !k.container) {
        ui_backdrop_pop();
        ui_close_element(free_width, free_height);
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

static bool execute_layout_bytecode(
    const TramaBytecode *program,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    size_t open_elements = 0;
    for (size_t i = 0; i < program->length; i++) {
        TramaBytecodeOpcode opcode = program->code[i].opcode;
        const MarkupNode *node = program->code[i].node;
        if (opcode == TRAMA_BYTECODE_CLOSE_ELEMENT) {
            if (open_elements == 0) {
                snprintf(error, error_size, "unexpected close in the layout bytecode");
                return false;
            }
            bool kept = ui_tree.depth <= BACKDROP_MAX;   // si no, la de arriba es de otro
            ui_close_element(kept ? ui_top_frame()->free_width : UI_FREE_NO,
                             kept ? ui_top_frame()->free_height : UI_FREE_NO);
            ui_backdrop_pop();
            open_elements--;
            continue;
        }

        if (opcode == TRAMA_BYTECODE_OPEN_GRID_ROW) {
            if (strcmp(node->name, "grid") != 0 ||
                !open_grid_row(node, error, error_size)) {
                if (!error[0]) {
                    snprintf(error, error_size, "invalid grid row instruction");
                }
                return false;
            }
            // La fila no tiene fondo propio y deja pasar la opacidad de la rejilla.
            ui_backdrop_push((Clay_Color){ 0, 0, 0, 0 }, ui_inherited_opacity(), ui_next_element_key(NULL), ui_top_frame()->replay);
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
    ui_frame.hover_node = NULL;
    ui_frame.menu.found = false;
    ui_text.state_count = 0;
    ui_scroll.drawn = ui_scroll.count;
    ui_scroll.count = 0;
    ui_clear_frame_draws();
    ui_wrap_frame_start();
    ui_scroll_frame_start();
    ui_field.id_found = false;
    trama_animation_begin_frame();   // la hora de las transiciones de este fotograma
    ui_frame.cursor = TRAMA_CURSOR_DEFAULT;
    ui_frame.width = width > 0 ? (unsigned)width : 0;
    ui_frame.height = height > 0 ? (unsigned)height : 0;
    ui_style_set_width(ui_frame.width);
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
    ui_frame.events = events;
    ui_count_clicks(events);
    ui_mouse_frame_start(events);
    ui_selection_frame_start();
    ui_field.clicked_again = events->mouse_clicked && ui_field.bind[0] && Clay_PointerOver(ui_field.id);
    ui_field.anchor_before = ui_field.anchor;
    ui_drag_frame_start();
    ui_select_frame_start();
    TramaScope *input_scope = ui_field.scope
        ? ui_field.scope
        : scope;
    ui_field.changed = false;
    bool moved = ui_focus.moves;   // se abrió o se cerró un modal (ui_update_modals)
    if (moved) {
        ui_clear_input_focus();
        ui_focus.button = 0;
        ui_focus.moves = false;
    }
    // Documento nuevo: el campo con foco se busca por su id y se escribe en el
    // objeto que enlaza ahora, nunca en el de antes.
    if (ui_field.element[0] && !ui_field.node) {
        const MarkupNode *found = NULL;
        for (size_t i = 0; i < program->length && !found; i++) {
            const MarkupNode *n = program->code[i].node;
            const char *id = n ? markup_get_attribute(n, "id") : NULL;
            if (id && markup_get_attribute(n, "bind") && strcmp(id, ui_field.element) == 0) found = n;
        }
        if (found) snprintf(ui_field.bind, sizeof ui_field.bind, "%s", markup_get_attribute(found, "bind"));
        else ui_clear_input_focus();
    }
    bool typing_tab = ui_field.bind[0] && ui_field.multiline;
    if (!ui_process_input_events(events, input_scope, error, error_size)) {
        return false;
    }
    ui_focus_frame_start(events, moved, typing_tab);
    if (program->length == 0 || !program->code[0].node) {
        snprintf(error, error_size, "the layout program has no root");
        return false;
    }

    const MarkupNode *root = program->code[0].node;
    unsigned breakpoint = active_responsive_breakpoint(ui_frame.width);
    if (responsive.source != program ||
        responsive.root != root ||
        responsive.breakpoint != breakpoint) {
        if (!trama_bytecode_compile_at_width(
                root,
                &responsive.program,
                ui_frame.width,
                error,
                error_size)) {
            return false;
        }
        responsive.source = program;
        responsive.root = root;
        responsive.breakpoint = breakpoint;
    }
    ui_open_frames_reset();
    if (!execute_layout_bytecode(&responsive.program, scope, error, error_size)) return false;
    ui_update_modals();
    ui_select_draw();
    if (ui_selection.dragging) ui_frame.cursor = TRAMA_CURSOR_TEXT;
    return true;
}

bool trama_ui_copy_selection(const TramaScope *scope, char *text, size_t text_size) {
    if (!text || text_size == 0) {
        return false;
    }
    text[0] = '\0';
    return ui_field.bind[0] ? ui_field_copy(scope, text, text_size) : ui_selection_copy(text, text_size);
}

Clay_RenderCommandArray trama_ui_end_frame(float delta_time) {
    Clay_RenderCommandArray commands = Clay_EndLayout(delta_time);
    // Clay no da alto a un texto que solo son espacios: el suyo, para que se
    // pueda seleccionar y se vea su subrayado.
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || command->boundingBox.height > 0.0f) continue;
        ui_text.font_id = command->renderData.text.fontId;
        command->boundingBox.height = ui_measure_line_height(command->renderData.text.fontSize);
    }
    if (ui_frame.events) {
        ui_drag_frame_end();
        ui_select_frame_end();
    }
    ui_scroll_frame_end();
    ui_reveal_focus();
    ui_wrap_frame_end();
    ui_field_end_frame(commands);
    ui_selection_end_frame(commands);
    return commands;
}
