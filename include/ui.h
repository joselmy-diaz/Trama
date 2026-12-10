#ifndef TRAMA_UI_H
#define TRAMA_UI_H

#include "clay.h"
#include "actions.h"
#include "layout_bytecode.h"
#include "markup.h"
#include "text_render.h"
#include "trama_scope.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool mouse_pressed;
    bool mouse_released;
    bool mouse_clicked;
    bool inspector_enabled;
    bool wheel_moved;
    bool key_pressed;
    bool key_released;
    bool window_resized;
    bool backspace;
    bool delete_forward;
    bool select_all;
    bool move_left;
    bool move_right;
    bool move_home;
    bool move_end;
    bool shift_down;
    bool copy;
    bool paste;
    bool mouse_down;
    Clay_Vector2 mouse_position;
    Clay_Vector2 wheel_delta;
    char key_name[32];
    char text_input[TRAMA_CONTEXT_VALUE_LENGTH];
    char paste_text[TRAMA_CONTEXT_VALUE_LENGTH];
    char input_error[128];
} TramaEventState;

typedef struct {
    Clay_ElementId id;
    Clay_BoundingBox bounds;
    Clay_BoundingBox track;
    Clay_BoundingBox thumb;
    float content_height;
    float viewport_height;
    float scroll_y;
} TramaScrollbarInfo;

bool trama_ui_initialize(
    int width,
    int height,
    Clay_Dimensions (*measure_text)(Clay_StringSlice, Clay_TextElementConfig *, void *),
    void *measure_text_data
);
void trama_ui_destroy(void);
void trama_ui_reset_page_state(void);
// El árbol del documento se reconstruyó: olvida los punteros a nodos viejos
// (selección de texto, inspector) pero conserva el foco del campo por bind.
void trama_ui_forget_nodes(void);
// Ignora el clic que sigue pulsado tras cambiar de pagina hasta que se suelte.
void trama_ui_filter_pointer_after_navigation(TramaEventState *events);
bool trama_ui_handle_scrollbar_input(const TramaEventState *events);
void trama_ui_update_scroll_containers(
    bool enable_drag_scrolling,
    Clay_Vector2 scroll_delta,
    float delta_time
);
bool trama_ui_validate_styles(const MarkupNode *root, char *error, size_t error_size);
void trama_ui_begin_frame(int width, int height);
bool trama_ui_build(
    const TramaBytecode *program,
    const TramaEventState *events,
    TramaScope *scope,
    char *error,
    size_t error_size
);
bool trama_ui_copy_selection(
    const TramaScope *scope,
    char *text,
    size_t text_size
);
bool trama_ui_get_inspection_info(char *text, size_t text_size);
Clay_RenderCommandArray trama_ui_end_frame(float delta_time);
size_t trama_ui_get_scrollbar_info(TramaScrollbarInfo *items, size_t capacity);

#endif
