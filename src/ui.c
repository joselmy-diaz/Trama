#include "ui.h"

#include "ansi.h"
#include "image.h"
#include "input_type.h"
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
static const MarkupNode *selected_text_node;
static TramaScope *selected_text_scope;
static const TramaEventState *frame_events;
// Elementos de Clay en un fotograma (cada texto es uno más que su etiqueta).
#define TRAMA_MAX_LAYOUT_ELEMENTS 65536
static void *clay_memory;
static char focused_input[MARKUP_MAX_VALUE_LENGTH];
static bool edit_rejected;                    // lo último que se escribió en el campo con foco no cabía
static bool input_changed;                    // el campo con foco cambió en este fotograma (onChange)
static const char *field_value;               // lo que ve onChange u onSubmit mientras se atiende
// El foco con el tabulador: los campos y botones del último fotograma, en
// orden, por su clave (next_element_key). El de un campo es focused_input;
// el de un botón, su clave.
typedef struct {
    uint64_t key;
    uint64_t modal;   // el modal en el que está (0: ninguno)
    bool focused;
} Focusable;
static Focusable *focusables;
static size_t focusable_count, focusable_capacity;
static uint64_t focused_button;
static uint64_t focused_control;              // el último control (casilla o range) con el foco
static uint64_t focus_request;                // el que lo recibe al dibujarse (0: ninguno)
// El anillo de lo que tiene el foco (trama_ui_focus_ring), por su id de Clay.
static struct { uint32_t id; Clay_Color color, gap; float width; } focus_ring;
// Lo que acaba de recibir el foco con el tabulador y los <scroll> en los que
// está, de fuera adentro: tras el layout se desplazan hasta que se vea.
#define REVEAL_MAX_SCROLLS 16
static struct { uint32_t id; uint32_t scrolls[REVEAL_MAX_SCROLLS]; size_t count; } reveal;
// Los <column modal> que se dibujan, el de arriba el último: el tabulador no
// sale de él. `origin` tenía el foco al abrirse y lo recupera al cerrarse.
#define MODAL_MAX 8
static struct { uint64_t key, origin; bool drawn; } modals[MODAL_MAX];
static size_t modal_count;
static uint64_t frame_modal;                  // el de más arriba en este fotograma
static int16_t frame_modal_z;
static bool focus_moves;                      // al empezar el siguiente, el foco pasa a focus_next
static uint64_t focus_next;                   // (0: a nada)
static uint64_t keys_modal;                   // en qué modal está el onkey (keys_wanted)
static bool keys_wanted;                      // hay un onkey: el tabulador es suyo (una terminal)
static const MarkupNode *focused_input_node;
static TramaScope *focused_input_scope;
static Clay_ElementId focused_input_id;
// La etiqueta con `menu` más interior bajo el puntero en el último frame
// (la del clic derecho). Se copia: el documento puede rehacerse antes de que
// se abra el menú.
static struct {
    bool found;
    char value[MARKUP_MAX_VALUE_LENGTH];
    char id[MARKUP_MAX_VALUE_LENGTH];
    TramaScope *scope;
} menu_target;
static bool focused_input_id_found;
static bool focused_input_placeholder;
static float focused_input_viewport_width;
static float focused_input_viewport_height;
static bool focused_input_multiline;          // el campo con foco es un <textarea>
static TramaInputSpec focused_input_spec;     // su type (sin min_text ni max_text: son del nodo)
// Lo escrito en un campo numérico cuando no es lo que guarda la variable ("-",
// "3.", o fuera de min y max). Vale mientras la variable siga en `stored`.
static struct {
    bool active;
    char text[TRAMA_INPUT_NUMBER_LENGTH], stored[TRAMA_INPUT_NUMBER_LENGTH];
} number_draft;
static uint64_t dragged_range;                // el <input type="range"> que se arrastra (0: ninguno)
static uint16_t focused_input_font_size;
static uint16_t focused_input_font_id;
// La fuente de lo que se está emitiendo (font="mono": TRAMA_FONT_MONO, la
// monoespaciada; el renderer la carga la primera vez que se usa). La ponen
// emit_layout_element y quien mide fuera de él (cursor, selección).
static uint16_t text_font_id;
static unsigned responsive_viewport_width;
static size_t input_selection_anchor;
static size_t input_selection_caret;
static float input_horizontal_offset;
static float input_vertical_offset;            // <textarea>: desplazamiento vertical
static bool input_dragging;                    // se arrastra para seleccionar en el campo
static size_t selection_anchor;
static size_t selection_caret;
static bool selection_dragging;
// Trozos de texto dibujados en un frame: uno por texto o línea de <textarea>.
#define TRAMA_MAX_TEXT_RUNS 131072
// En bloques que se reservan al hacer falta (Clay guarda punteros a ellos
// durante el frame: no se pueden mover). Una ventana con poco texto usa uno.
#define TEXT_STATE_BLOCK 256
static size_t text_render_state_count;
static TramaTextRenderState *text_state_blocks[TRAMA_MAX_TEXT_RUNS / TEXT_STATE_BLOCK];

static TramaTextRenderState *text_state_at(size_t index) {
    return &text_state_blocks[index / TEXT_STATE_BLOCK][index % TEXT_STATE_BLOCK];
}

// El siguiente estado de texto del frame, o NULL (con el motivo) si no cabe.
static TramaTextRenderState *next_text_state(char *error, size_t error_size) {
    size_t block = text_render_state_count / TEXT_STATE_BLOCK;
    if (text_render_state_count >= TRAMA_MAX_TEXT_RUNS) {
        snprintf(error, error_size, "too many text fragments to render");
        return NULL;
    }
    if (!text_state_blocks[block]) {
        text_state_blocks[block] = malloc(TEXT_STATE_BLOCK * sizeof(TramaTextRenderState));
        if (!text_state_blocks[block]) {
            snprintf(error, error_size, "out of memory for the text");
            return NULL;
        }
    }
    return text_state_at(text_render_state_count++);
}

// Lo que se apunta de un fotograma para el renderer (sombras, lienzos,
// transformaciones y salidas), en bloques que se reservan al hacer falta y
// se quedan para el siguiente. No se mueven: Clay guarda punteros a ellos.
#define FRAME_DRAW_BLOCK 128
typedef struct {
    size_t item_size;
    size_t count;
    void **blocks;
    size_t block_count;
} FrameDraws;

static void *frame_draws_at(const FrameDraws *draws, size_t index) {
    return (char *)draws->blocks[index / FRAME_DRAW_BLOCK] + index % FRAME_DRAW_BLOCK * draws->item_size;
}

// Sitio para uno más, o NULL si no hay memoria.
static void *frame_draws_add(FrameDraws *draws) {
    size_t block = draws->count / FRAME_DRAW_BLOCK;
    if (block == draws->block_count) {
        void **grown = realloc(draws->blocks, (block + 1) * sizeof *grown);
        if (!grown) return NULL;
        draws->blocks = grown;
        if (!(grown[block] = malloc(FRAME_DRAW_BLOCK * draws->item_size))) return NULL;
        draws->block_count++;
    }
    return frame_draws_at(draws, draws->count++);
}

static void frame_draws_free(FrameDraws *draws) {
    for (size_t i = 0; i < draws->block_count; i++) free(draws->blocks[i]);
    free(draws->blocks);
    draws->blocks = NULL;
    draws->block_count = draws->count = 0;
}

static void free_frame_draws(void);

static void free_text_states(void) {
    for (size_t i = 0; i < sizeof text_state_blocks / sizeof text_state_blocks[0]; i++) {
        free(text_state_blocks[i]);
        text_state_blocks[i] = NULL;
    }
}
static Clay_ElementId scroll_container_ids[TRAMA_MAX_SCROLLS];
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
static float measure_text_prefix(const char *text, size_t length, uint16_t font_size);
static float measure_line_height(uint16_t font_size);
static bool input_has_focus(const MarkupNode *node, const TramaScope *scope);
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
    focused_input_viewport_height = 0.0f;
    focused_input_multiline = false;
    focused_input_spec = (TramaInputSpec){ 0 };
    number_draft.active = false;
    edit_rejected = false;
    input_selection_anchor = 0;
    input_selection_caret = 0;
    input_horizontal_offset = 0.0f;
    input_vertical_offset = 0.0f;
    input_dragging = false;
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
    trama_bytecode_free(&responsive_program);
    free_frame_draws();
    free_text_states();
    free(clay_memory);
    clay_memory = NULL;
    clear_input_focus();
    free(focusables);
    focusables = NULL;
    focusable_count = focusable_capacity = 0;
    modal_count = 0;
    focus_moves = false;
    focused_button = 0;
    selected_text_node = NULL;
    selected_text_scope = NULL;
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

static void drag_reset(void);

static void modals_reset(void) {
    modal_count = 0;
    frame_modal = 0;
    focus_moves = false;
}

void trama_ui_reset_page_state(void) {
    modals_reset();
    last_hover_node = NULL;
    menu_target.found = false;   // su documento ya no está
    selected_text_node = NULL;
    selected_text_scope = NULL;
    clear_input_focus();
    focusable_count = 0;
    focused_button = 0;
    selection_anchor = 0;
    selection_caret = 0;
    selection_dragging = false;
    scrollbar_dragging = false;
    dragged_scrollbar_id = (Clay_ElementId){ 0 };
    // El clic que provoco el cambio de pagina puede seguir pulsado: no debe
    // convertirse en un arrastre de scroll sobre la pagina nueva.
    pointer_held_from_previous_page = true;
    trama_animation_reset();   // otra página: sus elementos no vienen de los de antes
    drag_reset();              // ni lo que se movió en ella
    text_render_state_count = 0;
    scroll_container_count = 0;
    invalidate_responsive_program();
}

void trama_ui_forget_nodes(void) {
    last_hover_node = NULL;
    selected_text_node = NULL;
    selected_text_scope = NULL;
    selection_anchor = 0;
    selection_caret = 0;
    selection_dragging = false;
    focused_input_node = NULL;
    text_render_state_count = 0;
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


static void note_menu_target(const MarkupNode *node, TramaScope *scope) {
    const char *menu = markup_get_attribute(node, "menu");
    if (!menu) return;
    // Se construye de fuera adentro: la última que se anota es la más interior.
    const char *id = markup_get_attribute(node, "id");
    menu_target.found = true;
    snprintf(menu_target.value, sizeof menu_target.value, "%s", menu);
    snprintf(menu_target.id, sizeof menu_target.id, "%s", id ? id : "");
    menu_target.scope = scope;
}

bool trama_ui_menu_target(const char **value, const char **element_id, TramaScope **scope) {
    if (!menu_target.found) return false;
    *value = menu_target.value;
    *element_id = menu_target.id[0] ? menu_target.id : NULL;
    *scope = menu_target.scope;
    return true;
}

static bool dispatch_element_events(
    const MarkupNode *node,
    bool hovered,
    bool text_event_order,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    if (hovered) note_menu_target(node, scope);
    const char *event_names[5];
    bool hover_started = hovered && last_hover_node != node;
    bool clicked = hovered && frame_events->mouse_clicked;
    bool pressed = hovered && frame_events->mouse_pressed;
    bool released = hovered && frame_events->mouse_released;
    bool wheeled = hovered && frame_events->wheel_moved;
    bool event_active[5];
    if (text_event_order) {
        const char *text_names[] = {
            "onClick", "onhover", "onmousedown", "onmouseup", "onwheel"
        };
        memcpy(event_names, text_names, sizeof(text_names));
        bool text_active[] = { clicked, hover_started, pressed, released, wheeled };
        memcpy(event_active, text_active, sizeof(text_active));
    } else {
        const char *element_names[] = {
            "onClick", "onmousedown", "onmouseup", "onwheel", "onhover"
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
    // onkey: cada tecla (también al mantenerla) y lo que se escribe.
    if ((frame_events->key_typed || frame_events->text_input[0]) &&
        !dispatch_markup_event(node, "onkey", scope, error, error_size)) {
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

// Lo que se ve en el campo con foco: su variable o, en uno numérico, lo que
// está a medio escribir. NULL si la variable no existe.
static const char *focused_text(const TramaScope *scope) {
    const char *stored = trama_scope_get(scope, focused_input);
    if (!number_draft.active || !stored) return stored;
    if (trama_input_is_numeric(focused_input_spec.type) && strcmp(stored, number_draft.stored) == 0) {
        return number_draft.text;
    }
    number_draft.active = false;   // la cambió el programa
    return stored;
}

// Guarda el texto del campo con foco. En uno numérico, la variable solo toma
// números dentro de min y max; lo demás se queda en number_draft.
static bool store_focused_text(TramaScope *scope, const char *text, char *error, size_t error_size) {
    if (!trama_input_is_numeric(focused_input_spec.type)) {
        if (!trama_scope_set(scope, focused_input, text, error, error_size)) return false;
        input_changed = true;
        return true;
    }
    const char *stored = trama_scope_get(scope, focused_input);
    char before[TRAMA_INPUT_NUMBER_LENGTH];
    snprintf(before, sizeof before, "%s", stored ? stored : "");
    char number_text[TRAMA_INPUT_NUMBER_LENGTH];
    snprintf(number_text, sizeof number_text, "%s", text);
    double number;
    bool complete = trama_input_number(text, &number);
    if (complete) {
        double inside = trama_input_clamp(&focused_input_spec, number);
        size_t length = strlen(number_text);
        if (inside != number) trama_input_format(inside, number_text, sizeof number_text);
        else if (number_text[length - 1] == '.') number_text[length - 1] = '\0';
    }
    if ((complete || !text[0]) &&
        !trama_scope_set_as(scope, focused_input, number_text, TRAMA_VALUE_NUMBER, error, error_size)) {
        return false;
    }
    stored = trama_scope_get(scope, focused_input);
    if (!stored) stored = "";
    if (strcmp(stored, before) != 0) input_changed = true;
    snprintf(number_draft.stored, sizeof number_draft.stored, "%s", stored);
    snprintf(number_draft.text, sizeof number_draft.text, "%s", text);
    number_draft.active = strcmp(number_draft.stored, number_draft.text) != 0;
    return true;
}

// Lo que no cabe no entra, ni un trozo: el campo sigue como estaba, con el borde
// de error hasta el siguiente cambio, y el motivo sale una vez por stderr.
static void reject_edit(const char *reason) {
    if (!edit_rejected) fprintf(stderr, "Not entered: %s\n", reason);
    edit_rejected = focused_input[0] != '\0';
}

// Texto de la variable del campo con foco, o NULL (con el error) si no existe.
static const char *focused_value(TramaScope *scope, char *error, size_t error_size) {
    const char *value = focused_text(scope);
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
    if (text_length > 0 && !trama_input_accept(&focused_input_spec, updated, &caret)) {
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
    edit_rejected = false;
    input_selection_anchor = caret;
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

// <textarea>: dónde empieza y acaba la línea que contiene `offset`.
static size_t line_start_at(const char *text, size_t offset) {
    while (offset > 0 && text[offset - 1] != '\n') offset--;
    return offset;
}

static size_t line_end_at(const char *text, size_t length, size_t offset) {
    while (offset < length && text[offset] != '\n') offset++;
    return offset;
}

// La posición de la línea [start, end) más cerca de `x` píxeles desde su inicio.
static size_t offset_near_x(const char *text, size_t start, size_t end, float x) {
    size_t best = start;
    float best_distance = INFINITY;
    for (size_t offset = start;; offset = utf8_next_offset(text, end, offset)) {
        text_font_id = focused_input_font_id;
        float width = measure_text_prefix(text + start, offset - start, focused_input_font_size);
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
    size_t start = line_start_at(text, cursor);
    text_font_id = focused_input_font_id;
    float x = measure_text_prefix(text + start, cursor - start, focused_input_font_size);
    if (up) {
        if (start == 0) return 0;
        size_t previous_start = line_start_at(text, start - 1);
        return offset_near_x(text, previous_start, start - 1, x);
    }
    size_t end = line_end_at(text, length, cursor);
    if (end >= length) return length;
    return offset_near_x(text, end + 1, line_end_at(text, length, end + 1), x);
}

static void move_input_cursor(const TramaEventState *events, const char *current) {
    size_t length = strlen(current);
    size_t start = selection_low();
    size_t end = selection_high();
    size_t cursor = input_selection_caret;
    bool multiline = focused_input_multiline;
    // Inicio/fin: de la línea en un <textarea> (con Ctrl, del texto).
    bool whole_text = !multiline || events->ctrl_down;
    size_t home = whole_text ? 0 : line_start_at(current, cursor);
    size_t finish = whole_text ? length : line_end_at(current, length, cursor);
    if (multiline && (events->move_up || events->move_down)) {
        cursor = vertical_cursor(current, length, cursor, events->move_up);
    } else if (!events->shift_down && start != end) {
        if (events->move_left) cursor = start;
        else if (events->move_right) cursor = end;
        else if (events->move_home) cursor = home;
        else cursor = finish;
    } else if (events->move_left) {
        cursor = utf8_previous_offset(current, cursor);
    } else if (events->move_right) {
        cursor = utf8_next_offset(current, length, cursor);
    } else if (events->move_home) {
        cursor = home;
    } else if (events->move_end) {
        cursor = finish;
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
    if (events->input_error[0]) reject_edit(events->input_error);
    if (focused_input[0] == '\0') {
        return true;
    }
    const char *stored = focused_text(scope);
    if (!stored) {   // ya no está (el objeto de una lista que se quitó)
        clear_input_focus();
        return true;
    }
    size_t stored_length = strlen(stored);
    input_selection_anchor = utf8_clamp_offset(stored, stored_length, input_selection_anchor);
    input_selection_caret = utf8_clamp_offset(stored, stored_length, input_selection_caret);
    if (events->select_all) {
        input_selection_anchor = 0;
        input_selection_caret = strlen(stored);
    }
    bool vertical = focused_input_multiline && (events->move_up || events->move_down);
    if (events->move_left || events->move_right || events->move_home || events->move_end || vertical) {
        move_input_cursor(events, stored);
    }
    if (trama_input_is_numeric(focused_input_spec.type) && events->move_up != events->move_down) {
        char stepped[TRAMA_INPUT_NUMBER_LENGTH];
        trama_input_format(trama_input_step(&focused_input_spec, stored, events->move_up), stepped, sizeof stepped);
        if (!store_focused_text(scope, stepped, error, error_size)) return false;
        input_selection_anchor = input_selection_caret = strlen(stepped);
    }
    if ((events->backspace || events->delete_forward) &&
        !delete_input_selection(scope, events->backspace, error, error_size)) {
        return false;
    }
    // Una contraseña no se copia: cortarla sería perderla.
    if (events->cut && focused_input_spec.type != TRAMA_INPUT_TYPE_PASSWORD && selection_low() != selection_high() &&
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
            pasted[used++] = !focused_input_multiline && (*c == '\n' || *c == '\t') ? ' ' : *c;
        }
        pasted[used] = '\0';
        bool pasted_ok = replace_input_selection(scope, pasted, error, error_size);
        free(pasted);
        if (!pasted_ok) return false;
    }
    if (focused_input_multiline && (events->newline || events->tab)) {
        // Enter mantiene la sangría de la línea; Tab escribe cuatro espacios.
        char inserted[132] = "    ";
        if (events->newline) {
            const char *current = trama_scope_get(scope, focused_input);
            size_t start = line_start_at(current, selection_low());
            size_t indent = 0;
            while (indent < 128 && (current[start + indent] == ' ' || current[start + indent] == '\t') &&
                   start + indent < selection_low()) {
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
    // El texto partido en varias líneas ocupa el ancho entero: dentro de él,
    // cada línea va también a su lado.
    const char *align = ui_style_attribute(node, "align");
    TramaTextRenderState *state = next_text_state(error, error_size);
    if (!state) return false;
    *state = (TramaTextRenderState) {
        .node = node,
        .source_text = text,
        .source_length = strlen(text),
        .source_offset = source_offset,
        .font_size = font_size,
        .font_id = text_font_id,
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
        .fontId = text_font_id,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
        .textAlignment = !align ? CLAY_TEXT_ALIGN_LEFT
            : strcmp(align, "center") == 0 ? CLAY_TEXT_ALIGN_CENTER
            : strcmp(align, "right") == 0 ? CLAY_TEXT_ALIGN_RIGHT : CLAY_TEXT_ALIGN_LEFT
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
        state = next_text_state(error, error_size);
        if (!state) return false;
        *state = (TramaTextRenderState) {
            .node = node,
            .source_text = text,
            .source_length = length,
            .selection_start = selection_start,
            .selection_end = selection_end,
            .font_size = font_size,
            .font_id = text_font_id,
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
        .fontId = text_font_id,
        .wrapMode = single_line ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT
    });
    return true;
}

// El texto de un <text>, a trozos (el de bind o el de sus hijos): copia en
// `out` lo que hay entre start y end, sin pasar de out_size, y devuelve cuánto
// mide todo. Con out NULL solo mide. SIZE_MAX: bind sin valor.
static size_t copy_text_range(const MarkupNode *node, const TramaScope *scope,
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
    Clay_TextElementConfig config = { .fontSize = font_size, .fontId = text_font_id };
    Clay_Dimensions dimensions = measure_text_function(
        slice,
        &config,
        measure_text_user_data
    );
    return dimensions.width;
}

// Alto de una línea de texto de ese tamaño (para <textarea>).
static float measure_line_height(uint16_t font_size) {
    Clay_StringSlice slice = { .length = 2, .chars = "Ay", .baseChars = "Ay" };
    Clay_TextElementConfig config = { .fontSize = font_size, .fontId = text_font_id };
    return measure_text_function(slice, &config, measure_text_user_data).height;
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
    // Una línea vacía de <textarea> se dibuja como " ", pero no tiene nada.
    if (state->input && state->source_length == 0) {
        return state->source_offset;
    }
    text_font_id = state->font_id;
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
    bool text, button, input, textarea, grid, spacer, separator, row, rect;
    bool video, image, scroll, outlet, container, canvas;
    bool pressable;   // se pulsa, también con el teclado (is_pressable)
    TramaInputType type;   // el de un <input>
    bool control;     // casilla o range: un <input> en el que no se escribe (input es false)
} ElementKind;

typedef struct {
    Clay_Color background;
    Clay_Color text_color;
    float padding, gap, width, height, radius, thickness;
    float pad_top, pad_right, pad_bottom, pad_left;   // padding-* (si no, padding)
    bool separator_vertical;
    float lead;                // <input type="color">: lo que ocupa la muestra, delante del texto
    float input_text_width;    // ancho del texto del <input> (para desplazarlo)
    float input_caret_width;   // ancho hasta el cursor del <input>
    float input_caret_y;       // <textarea>: arriba de la línea del cursor
    float line_height;         // <textarea>: alto de una línea
    uint16_t font_size;        // <input> y <textarea>
    bool checked;              // <input type="checkbox">
} ElementStyle;

static ElementKind element_kind(const char *name) {
    ElementKind k = { 0 };
    k.text = strcmp(name, "text") == 0;
    k.button = strcmp(name, "button") == 0;
    k.textarea = strcmp(name, "textarea") == 0;
    k.input = strcmp(name, "input") == 0 || k.textarea;   // <textarea> es un campo de varias líneas
    k.grid = strcmp(name, "grid") == 0;
    k.spacer = strcmp(name, "spacer") == 0;
    k.separator = strcmp(name, "separator") == 0;
    k.row = strcmp(name, "row") == 0;
    k.rect = strcmp(name, "rect") == 0;
    k.video = strcmp(name, "video") == 0;
    k.image = strcmp(name, "image") == 0 || k.video;
    k.scroll = strcmp(name, "scroll") == 0;
    k.outlet = strcmp(name, "outlet") == 0;
    k.canvas = strcmp(name, "canvas") == 0;
    k.container = strcmp(name, "ui") == 0 || strcmp(name, "column") == 0 ||
        k.row || k.scroll || k.grid || k.outlet;
    return k;
}

// Un botón, o lo que tiene onClick. Un contenedor vacío no: es un fondo que
// se pulsa para cerrar lo que va encima, no algo a lo que ir con el tabulador.
static bool is_pressable(const MarkupNode *node, const ElementKind *k) {
    if (k->button || k->control) return true;
    const char *action = markup_get_attribute(node, "onClick");
    return action && action[0] && !k->input && !k->spacer && !k->separator &&
           markup_can_focus(node->name) && !(k->container && !node->children);
}

static ElementStyle default_style(const ElementKind *k) {
    const TramaTheme *theme = trama_theme_get();
    return (ElementStyle) {
        .background = { 0, 0, 0, 0 },
        .text_color = theme->text,
        .padding = k->input ? 8.0f : (k->button ? 10.0f : 0.0f),
        .height = k->input && !k->textarea ? 40.0f : 0.0f,
        .radius = (k->input || k->button) ? 8.0f : 0.0f,
        .thickness = 1.0f,
    };
}

// Lo que se ve en el campo: la variable, o lo que se está escribiendo en él.
static const char *input_text(const MarkupNode *node, const TramaScope *scope) {
    return input_has_focus(node, scope) ? focused_text(scope)
                                        : trama_scope_get(scope, markup_get_attribute(node, "bind"));
}

// ¿Es este <input> el que tiene el foco?
static bool input_has_focus(const MarkupNode *node, const TramaScope *scope) {
    const char *binding = markup_get_attribute(node, "bind");
    return focused_input_scope == scope && binding && strcmp(focused_input, binding) == 0;
}

// Pone el foco en un campo, con todo su texto seleccionado (`select_all`, el
// tabulador) o el cursor al final.
static void focus_input(const MarkupNode *node, TramaScope *scope, const char *value, bool select_all) {
    if (!input_has_focus(node, scope)) {
        input_horizontal_offset = 0.0f;
        input_vertical_offset = 0.0f;
        number_draft.active = false;
        edit_rejected = false;
    }
    snprintf(focused_input, sizeof(focused_input), "%s", markup_get_attribute(node, "bind"));
    focused_input_scope = scope;
    input_selection_caret = strlen(value);
    input_selection_anchor = select_all ? 0 : input_selection_caret;
    focused_input_viewport_width = 0.0f;
    focused_input_viewport_height = 0.0f;
    focused_button = 0;
    selected_text_node = NULL;
    selected_text_scope = NULL;
    selection_dragging = false;
}

// El que sigue al del foco (o el anterior, con mayúsculas); 0 si no hay. Con
// un modal abierto, solo entre los suyos.
static uint64_t next_focusable(bool backwards) {
    uint64_t modal = modal_count ? modals[modal_count - 1].key : 0;
    size_t at = 0;
    while (at < focusable_count && !(focusables[at].focused && focusables[at].modal == modal)) at++;
    if (at == focusable_count) at = backwards ? 0 : focusable_count - 1;   // sin foco: el primero (o el último)
    for (size_t i = 0; i < focusable_count; i++) {
        at = (at + (backwards ? focusable_count - 1 : 1)) % focusable_count;
        if (focusables[at].modal == modal) return focusables[at].key;
    }
    return 0;
}

static void note_focusable(uint64_t key, uint64_t modal, bool focused) {
    if (focusable_count == focusable_capacity) {
        size_t capacity = focusable_capacity ? focusable_capacity * 2 : 32;
        Focusable *grown = realloc(focusables, capacity * sizeof *grown);
        if (!grown) return;   // sin memoria: el tabulador no llega a este
        focusables = grown;
        focusable_capacity = capacity;
    }
    focusables[focusable_count++] = (Focusable){ key, modal, focused };
}

// Un clic fuera de un <input> o texto seleccionable quita el foco y la selección.
static void clear_focus_and_selection(void) {
    clear_input_focus();
    focused_button = 0;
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

// Pila de los elementos abiertos. Cada uno guarda:
// - su fondo efectivo (ya mezclado con los de debajo): el texto se compara
//   con él para que siempre se lea (trama_color_readable);
// - su opacidad efectiva (la suya por la de los de fuera): se aplica a los
//   colores de todo lo que tiene dentro;
// - su clave y cuántos hijos lleva: la clave de un hijo es la de su padre
//   más su posición y su etiqueta (o su id), así que se mantiene aunque el
//   documento se vuelva a construir (un script que cambia su estado). Con
//   ella el motor de animaciones (animation.c) sigue cada transición.
#define BACKDROP_MAX 128
typedef struct {
    Clay_Color backdrop;
    float opacity;
    uint64_t key;
    uint32_t children;
    uint32_t clay_id;      // su id en Clay (el padre de un absolute)
    int16_t z;             // zIndex de su capa (lo de dentro sube desde aquí)
    uint64_t drag_owner;   // el drag de fuera que se coge por un drag-handle (0: ninguno)
    bool lifted;           // dentro de lo que se arrastra (draggable): no es una zona
    bool replay;           // dentro de algo que se reinicia (trama_animation_replay)
    // justify="between": entre cada dos hijos, un hueco que crece (al menos `gap`).
    bool between, between_row;
    float between_gap;
    uint32_t placed;       // hijos ya puestos (sin los flotantes)
    uint64_t modal;        // el modal en el que está (0: ninguno)
} OpenFrame;
static OpenFrame open_frames[BACKDROP_MAX];
static size_t backdrop_depth;
static OpenFrame root_frame;

static OpenFrame *top_frame(void) {
    if (!backdrop_depth) return &root_frame;
    return &open_frames[(backdrop_depth < BACKDROP_MAX ? backdrop_depth : BACKDROP_MAX) - 1];
}

static Clay_Color backdrop(void) { return top_frame()->backdrop; }
static float inherited_opacity(void) { return top_frame()->opacity; }

static void backdrop_push(Clay_Color background, float opacity, uint64_t key, bool replay) {
    Clay_Color effective = trama_color_over(background, backdrop());
    const OpenFrame *outer = top_frame();
    if (backdrop_depth < BACKDROP_MAX) {
        open_frames[backdrop_depth] = (OpenFrame){
            effective, opacity, key, 0, Clay_GetOpenElementId(), outer->z, outer->drag_owner, outer->lifted,
            replay, false, false, 0.0f, 0, outer->modal,
        };
    }
    backdrop_depth++;
}

static void backdrop_pop(void) {
    if (backdrop_depth) backdrop_depth--;
}

static void open_frames_reset(void) {
    backdrop_depth = 0;
    root_frame = (OpenFrame){ .backdrop = trama_theme_get()->canvas, .opacity = 1.0f, .key = 0x7472616D61ull };
}

static uint64_t key_mix(uint64_t x) {   // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static uint64_t key_text(const char *text) {   // FNV-1a
    uint64_t hash = 0xCBF29CE484222325ull;
    for (; *text; text++) hash = (hash ^ (unsigned char)*text) * 0x100000001B3ull;
    return hash;
}

// La clave del siguiente hijo del elemento abierto (node NULL: una fila de <grid>).
static uint64_t next_element_key(const MarkupNode *node) {
    OpenFrame *parent = top_frame();
    uint32_t index = parent->children++;
    const char *id = node ? markup_get_attribute(node, "id") : NULL;
    if (id) return trama_animation_id_key(id);
    return key_mix(parent->key ^ key_mix(((uint64_t)index << 8) ^ key_text(node ? node->name : "grid-row")));
}

// ---------------------------------------------------------------- movimiento

// hover:/active:, opacidad y transiciones de un elemento mientras se dibuja.
typedef struct {
    uint64_t key;
    bool replay;         // sus animate= y enter= empiezan de nuevo (y los de dentro)
    TramaTransition transition;
    MarkupState state;   // del puntero: NONE, HOVER o ACTIVE
    bool focused;        // un campo o un botón con el foco (focus:)
    bool disabled;       // no responde y se ve a media tinta (o como diga disabled:)
    bool has_states;     // ¿lleva algún hover:/active:/focus:?
    // Capa (apply_layer): su zIndex, el drag que pasa a los hijos y lo que
    // se ha movido arrastrándolo (si no es flotante va como translate).
    int16_t z;
    uint64_t drag_owner;
    float drag_x, drag_y;
    // Arrastrar y soltar: levantado (dragging:, y dónde va su esquina),
    // zona con lo arrastrado encima (drop:).
    bool dragging, drop_over, lifted;
    float lift_x, lift_y;
} Motion;

static bool motion_begin(const MarkupNode *node, Motion *m, char *error, size_t error_size) {
    *m = (Motion){ .key = next_element_key(node) };
    m->replay = top_frame()->replay || trama_animation_replay_wanted(m->key);
    for (size_t i = 0; i < node->attribute_count && !m->has_states; i++) {
        m->has_states = markup_attribute_state(node->attributes[i].name) != MARKUP_STATE_NONE;
    }
    if (!ui_style_transition(node, &m->transition)) {
        snprintf(error, error_size, "invalid transition (line %u)", node->line);
        return false;
    }
    return true;
}

static void motion_set_pointer(Motion *m, bool hovered) {
    m->state = !hovered ? MARKUP_STATE_NONE
        : frame_events->mouse_down ? MARKUP_STATE_ACTIVE : MARKUP_STATE_HOVER;
}

// Valor del estado (dragging:, drop:, hover:/active:...) si lo hay; si no, NULL.
static const char *motion_state_value(const MarkupNode *node, const Motion *m, const char *name) {
    if (!m->has_states) return NULL;
    if (m->disabled) return markup_get_state_attribute(node, MARKUP_STATE_DISABLED, name);
    if (m->dragging || m->drop_over) {
        const char *value =
            markup_get_state_attribute(node, m->dragging ? MARKUP_STATE_DRAGGING : MARKUP_STATE_DROP, name);
        if (value) return value;
    }
    return markup_get_attribute_in_state(node, name, m->state, m->focused);
}

// Un color del elemento: el del estado del puntero (o `base`), en transición.
static Clay_Color motion_color(const MarkupNode *node, const Motion *m, const char *name,
                               TramaAnimatedProperty property, Clay_Color base) {
    Clay_Color target = base;
    const char *value = motion_state_value(node, m, name);
    if (value && !trama_parse_color(value, &target)) target = base;
    if (!m->transition.properties) return target;
    return trama_animation_color(m->key, property, &m->transition, target);
}

// Opacidad efectiva: la del elemento (o la de su estado) por la de su
// animate= (`animated`) y por la de fuera.
static float motion_opacity(const MarkupNode *node, const Motion *m, float animated) {
    float own = 1.0f;
    (void)ui_style_number(node, "opacity", 1.0f, &own);
    const char *value = motion_state_value(node, m, "opacity");
    if (value) {
        char *end = NULL;
        float parsed = strtof(value, &end);
        if (end != value && !*end && parsed >= 0.0f && parsed <= 1.0f) own = parsed;
    }
    if (m->transition.properties) {
        own = trama_animation_number(m->key, TRAMA_ANIMATED_OPACITY, &m->transition, own);
    }
    own = own < 0.0f ? 0.0f : (own > 1.0f ? 1.0f : own);
    if (m->disabled && !value) own *= 0.5f;
    return own * animated * inherited_opacity();
}

static Clay_Color faded(Clay_Color color, float opacity) {
    color.a *= opacity;
    return color;
}

// ---------------------------------------------------------------- capas
//
// Encima de lo demás (position="absolute|fixed", top/right/bottom/left, z,
// anchor), movimiento del layout (layout, enter="expand" con las
// transiciones de Clay), arrastrar (drag, drag-handle) y recortar (clip).

// Las del frame en curso: tras abrir el elemento, la capa de quien lo
// contiene es la de arriba de la pila hasta su backdrop_push.
static unsigned responsive_viewport_height;

static float side_value(const MarkupNode *node, const char *name, bool *found) {
    const char *text = ui_style_attribute(node, name);
    *found = false;
    if (!text) return 0.0f;
    char *end = NULL;
    float value = strtof(text, &end);
    *found = end != text && !*end && isfinite(value);
    return *found ? value : 0.0f;
}

// Lo que ocupa su padre en el fotograma anterior (para left + right).
static bool parent_box(uint32_t parent_id, Clay_BoundingBox *box) {
    if (!parent_id) return false;
    Clay_ElementData data = Clay_GetElementData((Clay_ElementId){ .id = parent_id });
    if (!data.found) return false;
    *box = data.boundingBox;
    return true;
}

static void apply_position(const MarkupNode *node, Clay_ElementDeclaration *d, Motion *m) {
    const OpenFrame *parent = top_frame();
    m->z = parent->z;
    m->drag_owner = parent->drag_owner;
    const char *position = ui_style_attribute(node, "position");
    if (!position || strcmp(position, "static") == 0) return;
    bool fixed = strcmp(position, "fixed") == 0;
    bool has_top, has_right, has_bottom, has_left;
    float top = side_value(node, "top", &has_top), right = side_value(node, "right", &has_right);
    float bottom = side_value(node, "bottom", &has_bottom), left = side_value(node, "left", &has_left);
    // -1: al principio, 0: al centro, 1: al final (de cada eje).
    int h = has_left ? -1 : has_right ? 1 : -1;
    int v = has_top ? -1 : has_bottom ? 1 : -1;
    const char *anchor = ui_style_attribute(node, "anchor");
    if (anchor) {
        bool center = strcmp(anchor, "center") == 0;
        bool horizontal_only = strcmp(anchor, "left") == 0 || strcmp(anchor, "right") == 0;
        bool vertical_only = strcmp(anchor, "top") == 0 || strcmp(anchor, "bottom") == 0;
        h = strstr(anchor, "left") ? -1 : strstr(anchor, "right") ? 1 : (center || vertical_only) ? 0 : h;
        v = strstr(anchor, "top") ? -1 : strstr(anchor, "bottom") ? 1 : (center || horizontal_only) ? 0 : v;
    }
    static const Clay_FloatingAttachPointType points[3][3] = {   // [h][v]
        { CLAY_ATTACH_POINT_LEFT_TOP, CLAY_ATTACH_POINT_LEFT_CENTER, CLAY_ATTACH_POINT_LEFT_BOTTOM },
        { CLAY_ATTACH_POINT_CENTER_TOP, CLAY_ATTACH_POINT_CENTER_CENTER, CLAY_ATTACH_POINT_CENTER_BOTTOM },
        { CLAY_ATTACH_POINT_RIGHT_TOP, CLAY_ATTACH_POINT_RIGHT_CENTER, CLAY_ATTACH_POINT_RIGHT_BOTTOM },
    };
    Clay_FloatingAttachPointType point = points[h + 1][v + 1];
    d->floating.attachTo = fixed ? CLAY_ATTACH_TO_ROOT : CLAY_ATTACH_TO_PARENT;
    // absolute recorta como su padre (dentro de un <scroll> no se sale al
    // desplazarlo); fixed está encima de todo.
    d->floating.clipTo = fixed ? CLAY_CLIP_TO_NONE : CLAY_CLIP_TO_ATTACHED_PARENT;
    d->floating.attachPoints = (Clay_FloatingAttachPoints){ .element = point, .parent = point };
    d->floating.offset = (Clay_Vector2){
        h < 0 ? left : h > 0 ? -right : left - right,
        v < 0 ? top : v > 0 ? -bottom : top - bottom,
    };
    // Sin tamaño: se ajusta a lo suyo, salvo con los dos lados (left y
    // right): entonces ocupa lo que queda entre ellos.
    Clay_BoundingBox box = { 0, 0, (float)responsive_viewport_width, (float)responsive_viewport_height };
    bool box_known = fixed || parent_box(parent->clay_id, &box);
    if (!ui_style_attribute(node, "width")) {
        if (has_left && has_right && left == 0.0f && right == 0.0f) d->layout.sizing.width = CLAY_SIZING_GROW(0);
        else if (has_left && has_right && box_known) d->layout.sizing.width = CLAY_SIZING_FIXED(fmaxf(0.0f, box.width - left - right));
        else if (has_left && has_right) d->layout.sizing.width = CLAY_SIZING_GROW(0);
        else d->layout.sizing.width = CLAY_SIZING_FIT(0);
    }
    if (!ui_style_attribute(node, "height")) {
        if (has_top && has_bottom && top == 0.0f && bottom == 0.0f) d->layout.sizing.height = CLAY_SIZING_GROW(0);
        else if (has_top && has_bottom && box_known) d->layout.sizing.height = CLAY_SIZING_FIXED(fmaxf(0.0f, box.height - top - bottom));
        else if (has_top && has_bottom) d->layout.sizing.height = CLAY_SIZING_GROW(0);
        else d->layout.sizing.height = CLAY_SIZING_FIT(0);
    }
    float z = 0.0f;
    bool has_z = ui_style_number(node, "z", 0.0f, &z) && ui_style_attribute(node, "z");
    int zi = has_z ? (int)z : parent->z + 1;
    if (zi < parent->z + 1) zi = parent->z + 1;   // nunca debajo de quien lo contiene
    m->z = (int16_t)(zi > 30000 ? 30000 : zi);
    d->floating.zIndex = m->z;
}

// --- Movimiento del layout (transiciones de Clay) ---------------------------
//
// Clay recuerda dónde estaba cada elemento con transición y, si cambia su
// caja (sitio o tamaño), llama al handler cada fotograma con lo que se ve
// (current) y adónde va (target). El tamaño es de verdad: lo de dentro se
// vuelve a colocar y lo de al lado se aparta. Con un muelle, la velocidad
// de x, y, ancho y alto va en current->overlayColor (Clay no lo aplica si la
// propiedad OVERLAY no está, y lo conserva entre fotogramas y al cambiar de
// destino); el paso es el del fotograma (trama_animation_frame_delta), no
// el elapsedTime de Clay, que vuelve a 0 si el destino cambia.

static bool layout_step(Clay_TransitionCallbackArguments a, TramaEase ease) {
    float *values[4] = { &a.current->boundingBox.x, &a.current->boundingBox.y,
                         &a.current->boundingBox.width, &a.current->boundingBox.height };
    float *speeds[4] = { &a.current->overlayColor.r, &a.current->overlayColor.g,
                         &a.current->overlayColor.b, &a.current->overlayColor.a };
    const float initial[4] = { a.initial.boundingBox.x, a.initial.boundingBox.y,
                               a.initial.boundingBox.width, a.initial.boundingBox.height };
    const float target[4] = { a.target.boundingBox.x, a.target.boundingBox.y,
                              a.target.boundingBox.width, a.target.boundingBox.height };
    const Clay_TransitionProperty flags[4] = { CLAY_TRANSITION_PROPERTY_X, CLAY_TRANSITION_PROPERTY_Y,
                                               CLAY_TRANSITION_PROPERTY_WIDTH, CLAY_TRANSITION_PROPERTY_HEIGHT };
    bool done = true;
    if (trama_ease_is_spring(ease)) {
        float dt = trama_animation_frame_delta();
        for (int i = 0; i < 4; i++) {
            if (!(a.properties & flags[i])) continue;
            float x = *values[i], speed = *speeds[i];
            trama_spring_step(&x, &speed, target[i], dt, a.duration, trama_ease_bounce(ease));
            if (i >= 2 && x < 0.0f) x = 0.0f;
            if (fabsf(x - target[i]) < 0.25f && fabsf(speed) < 2.0f) {
                x = target[i];
                speed = 0.0f;
            } else {
                done = false;
            }
            *values[i] = x;
            *speeds[i] = speed;
        }
    } else {
        float t = a.duration > 0.0f ? a.elapsedTime / a.duration : 1.0f;
        float k = trama_ease_apply(ease, t);
        for (int i = 0; i < 4; i++) {
            if (a.properties & flags[i]) *values[i] = initial[i] + (target[i] - initial[i]) * k;
        }
        done = t >= 1.0f;
    }
    if (!done) trama_animation_keep_running();
    return done;
}

#define LAYOUT_HANDLER(name, ease) \
    static bool name(Clay_TransitionCallbackArguments a) { return layout_step(a, ease); }
LAYOUT_HANDLER(layout_linear, TRAMA_EASE_LINEAR)
LAYOUT_HANDLER(layout_in, TRAMA_EASE_IN)
LAYOUT_HANDLER(layout_out, TRAMA_EASE_OUT)
LAYOUT_HANDLER(layout_in_out, TRAMA_EASE_IN_OUT)
LAYOUT_HANDLER(layout_emphasized, TRAMA_EASE_EMPHASIZED)
LAYOUT_HANDLER(layout_spring, TRAMA_EASE_SPRING)
LAYOUT_HANDLER(layout_snappy, TRAMA_EASE_SNAPPY)
LAYOUT_HANDLER(layout_bouncy, TRAMA_EASE_BOUNCY)
#undef LAYOUT_HANDLER

static bool (*const layout_handlers[])(Clay_TransitionCallbackArguments) = {
    [TRAMA_EASE_LINEAR] = layout_linear, [TRAMA_EASE_IN] = layout_in, [TRAMA_EASE_OUT] = layout_out,
    [TRAMA_EASE_IN_OUT] = layout_in_out, [TRAMA_EASE_EMPHASIZED] = layout_emphasized,
    [TRAMA_EASE_SPRING] = layout_spring, [TRAMA_EASE_SNAPPY] = layout_snappy, [TRAMA_EASE_BOUNCY] = layout_bouncy,
};

// enter="expand": empieza con alto 0 (o ancho 0) y crece hasta el suyo.
static Clay_TransitionData expand_from_height(Clay_TransitionData target, Clay_TransitionProperty properties) {
    (void)properties;
    target.boundingBox.height = 0.0f;
    target.overlayColor = (Clay_Color){ 0, 0, 0, 0 };   // sin velocidad
    return target;
}

static Clay_TransitionData expand_from_width(Clay_TransitionData target, Clay_TransitionProperty properties) {
    (void)properties;
    target.boundingBox.width = 0.0f;
    target.overlayColor = (Clay_Color){ 0, 0, 0, 0 };
    return target;
}

// --- Arrastrar ---------------------------------------------------------------
//
// drag="true|x|y": se mueve con el ratón, 1 a 1, desde que se ha movido 3 px
// con el botón pulsado. Al soltarlo sigue con su impulso y se queda dentro
// de su sitio (la ventana para fixed, el padre para absolute) con un muelle.
// Un flotante cambia su offset (y con él dónde recibe el ratón); los demás,
// su translate. Con drag-handle dentro, solo se coge por ahí. Lo movido se
// guarda por elemento (su clave) hasta cambiar de página: al cerrarse y
// volver a abrirse, la ventana sigue donde la dejaron.

// Velocidad del gesto (drag y drag-and-drop): suavizada en el tiempo, la de
// los últimos ~50 ms, igual a 60 que a 144 Hz.
// Lo que se mueve el ratón con el botón pulsado antes de empezar un gesto.
#define GESTURE_SLOP 3.0f

typedef struct {
    float vx, vy;          // px/s
    double moved_at;       // cuándo se movió por última vez
} GestureSpeed;

static void gesture_track(GestureSpeed *g, float from_x, float from_y, float x, float y, double now) {
    float dt = trama_animation_frame_delta();
    if (!(dt > 0.0f) || (x == from_x && y == from_y)) return;
    float mix = 1.0f - expf(-dt / 0.05f);
    g->vx += ((x - from_x) / dt - g->vx) * mix;
    g->vy += ((y - from_y) / dt - g->vy) * mix;
    g->moved_at = now;
}

// Al soltar: quieto antes de soltar, sin impulso.
static void gesture_release(GestureSpeed *g, double now) {
    if (now - g->moved_at > 0.08) g->vx = g->vy = 0.0f;
}

// Desde (x, y) hacia (to_x, to_y) con el impulso del gesto.
static void gesture_throw(const GestureSpeed *g, TramaMotion *mx, TramaMotion *my, float x, float y,
                          float to_x, float to_y, double now) {
    *mx = (TramaMotion){ .value = x, .velocity = g->vx, .moving = true };
    *my = (TramaMotion){ .value = y, .velocity = g->vy, .moving = true };
    trama_motion_to(mx, to_x, now);
    trama_motion_to(my, to_y, now);
}

#define DRAG_SLOTS 64
typedef struct {
    uint64_t key;          // 0: libre
    float x, y;
    TramaMotion mx, my;    // al soltar
    unsigned long used;    // para reutilizar el más viejo
} DragSlot;
static DragSlot drag_slots[DRAG_SLOTS];
static unsigned long drag_clock;

typedef struct {
    uint64_t key;          // el que se coge (0: ninguno)
    bool active;           // ya pasó del umbral
    bool blocked;          // se pulsó sobre un control (botón, campo, texto seleccionable)
    char axis;             // 0: libre, 'x' o 'y'
    uint32_t clay_id, parent_id;
    Clay_FloatingAttachToElement attach;
    Clay_Vector2 start;    // el ratón al pulsar
    float from_x, from_y;  // lo movido al pulsar
    float min_x, max_x, min_y, max_y;
    bool bounded;
    GestureSpeed speed;
} DragState;
static DragState drag;

// resize: lo que se está agrandando (ver «Cambiar el tamaño»).
typedef struct {
    uint64_t key;          // 0: libre
    float width, height;   // < 0: el suyo de siempre
    unsigned long used;
} ResizeSlot;
static ResizeSlot resize_slots[DRAG_SLOTS];
static unsigned long resize_clock;
typedef struct {
    uint64_t key;          // el que se agranda (0: ninguno)
    char axis;             // 'b' (los dos), 'x' o 'y'
    Clay_Vector2 start;    // el ratón al pulsar
    float from_width, from_height;
    bool released;         // se soltó este fotograma: toca onresize
    uint64_t released_key; // el que se soltó
    float width, height;   // lo que mide al soltarlo (para el evento)
} ResizeState;
static ResizeState resizing;

// El drag con drag-handle bajo el último clic (lo que hace falta para
// empezarlo si el clic cae en uno de sus drag-handle).
typedef struct {
    uint64_t key;
    char axis;
    uint32_t clay_id, parent_id;
    Clay_FloatingAttachToElement attach;
    const MarkupNode *draggable;   // es un draggable (arrastrar y soltar), no un drag
} HandleOwner;
static HandleOwner handle_owner;

static void dnd_reset(void);

static void drag_reset(void) {
    dnd_reset();
    memset(drag_slots, 0, sizeof drag_slots);
    memset(&drag, 0, sizeof drag);
    memset(&handle_owner, 0, sizeof handle_owner);
    memset(resize_slots, 0, sizeof resize_slots);
    memset(&resizing, 0, sizeof resizing);
}

static DragSlot *drag_slot(uint64_t key) {
    DragSlot *oldest = &drag_slots[0];
    for (int i = 0; i < DRAG_SLOTS; i++) {
        if (drag_slots[i].key == key) {
            drag_slots[i].used = ++drag_clock;
            return &drag_slots[i];
        }
        if (drag_slots[i].used < oldest->used) oldest = &drag_slots[i];
    }
    *oldest = (DragSlot){ .key = key, .used = ++drag_clock };
    return oldest;
}

static const TramaTransition drag_release = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_SNAPPY,
                                              .duration = 0.45f };

static float rubber_band(float value, float low, float high) {
    if (value < low) return low - (low - value) * 0.3f;
    if (value > high) return high + (value - high) * 0.3f;
    return value;
}

static float clamp_range(float value, float low, float high) {
    return value < low ? low : value > high ? high : value;
}

// Pulsado: el arrastre empieza a contar (el más interior gana).
static void drag_begin(uint64_t key, char axis, uint32_t clay_id, uint32_t parent_id,
                       Clay_FloatingAttachToElement attach) {
    if (drag.active || resizing.key) return;
    DragSlot *slot = drag_slot(key);
    drag = (DragState){
        .key = key, .axis = axis, .clay_id = clay_id, .parent_id = parent_id, .attach = attach,
        .start = frame_events->mouse_position, .from_x = slot->x, .from_y = slot->y,
    };
    slot->mx.moving = slot->my.moving = false;
}

// Dónde puede quedar: que se vea entero dentro de la ventana o del padre.
static void drag_bounds(void) {
    drag.bounded = false;
    if (drag.attach == CLAY_ATTACH_TO_NONE) return;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = drag.clay_id });
    Clay_BoundingBox area = { 0, 0, (float)responsive_viewport_width, (float)responsive_viewport_height };
    if (!element.found || (drag.attach == CLAY_ATTACH_TO_PARENT && !parent_box(drag.parent_id, &area))) return;
    Clay_BoundingBox e = element.boundingBox;
    float left = drag.from_x - (e.x - area.x), right = drag.from_x + (area.x + area.width - e.x - e.width);
    float up = drag.from_y - (e.y - area.y), down = drag.from_y + (area.y + area.height - e.y - e.height);
    drag.min_x = fminf(left, right);
    drag.max_x = fmaxf(left, right);
    drag.min_y = fminf(up, down);
    drag.max_y = fmaxf(up, down);
    drag.bounded = true;
}

// Lo movido de un elemento con drag este fotograma.
static void drag_update(uint64_t key, DragSlot *slot) {
    double now = trama_animation_frame_time();
    if (drag.key == key && frame_events->mouse_down) {
        float dx = frame_events->mouse_position.x - drag.start.x;
        float dy = frame_events->mouse_position.y - drag.start.y;
        if (!drag.active && !drag.blocked && dx * dx + dy * dy > GESTURE_SLOP * GESTURE_SLOP) {
            drag.active = true;
            drag_bounds();
        }
        if (drag.active) {
            float x = drag.axis == 'y' ? drag.from_x : drag.from_x + dx;
            float y = drag.axis == 'x' ? drag.from_y : drag.from_y + dy;
            if (drag.bounded) {
                x = rubber_band(x, drag.min_x, drag.max_x);
                y = rubber_band(y, drag.min_y, drag.max_y);
            }
            gesture_track(&drag.speed, slot->x, slot->y, x, y, now);
            slot->x = x;
            slot->y = y;
        }
        return;
    }
    if (drag.key == key) {   // soltado
        if (drag.active) {
            gesture_release(&drag.speed, now);
            // Sigue con su impulso (lo que recorrería en ~0,15 s) y se queda dentro.
            float x = slot->x + drag.speed.vx * 0.15f, y = slot->y + drag.speed.vy * 0.15f;
            if (drag.bounded) {
                x = clamp_range(x, drag.min_x, drag.max_x);
                y = clamp_range(y, drag.min_y, drag.max_y);
            }
            gesture_throw(&drag.speed, &slot->mx, &slot->my, slot->x, slot->y, x, y, now);
        }
        memset(&drag, 0, sizeof drag);
    }
    // Soltado: sigue su impulso hasta quedarse quieto.
    if (slot->mx.moving || slot->my.moving) {
        bool moving_x = trama_motion_step(&slot->mx, &drag_release, now);
        bool moving_y = trama_motion_step(&slot->my, &drag_release, now);
        slot->x = slot->mx.value;
        slot->y = slot->my.value;
        if (moving_x || moving_y) trama_animation_keep_running();
    }
}

// --- Arrastrar y soltar --------------------------------------------------------
//
// draggable: se coge (pasados 3 px con el botón pulsado) y se lleva pegado
// al ratón, encima de todo; su sitio en el layout se queda vacío (el hueco
// sigue al layout si el script lo mueve mientras tanto). Al soltarlo vuelve
// a su sitio con un muelle (el nuevo, si el script lo cambió: con el mismo
// id, también en otra lista). La zona es lo que tiene ondrop (y acepta su
// drag-type, si lleva drop-accept): la más interior bajo el ratón. El
// elemento lo dibuja el renderer donde diga trama_ui_lifted.
//
// La zona de debajo se sabe al construir el fotograma (con el layout del
// anterior, como el hover); sus eventos y drop: van un fotograma después.

typedef struct {
    uint64_t key;              // el que se coge (0: ninguno)
    bool active;               // ya pasó del umbral: levantado
    bool blocked;              // se pulsó un control de dentro
    bool started;              // ondragstart pendiente
    bool dropping;             // se soltó en este fotograma
    Clay_Vector2 start;        // el ratón al pulsar
    Clay_Vector2 grab;         // el ratón dentro del elemento
    float x, y;                // su esquina, en pantalla
    GestureSpeed speed;        // para la vuelta
    char data[256], source[128], type[64];
    uint64_t over, over_before, over_next;   // zonas (por clave)
    char target[128], next_target[128];
} DndState;
static DndState dnd;

// Lo soltado vuelve a su sitio (varios a la vez si se sueltan deprisa).
#define DND_RETURNS 8
typedef struct {
    uint64_t key;              // 0: libre
    TramaMotion mx, my;
    bool seen;                 // se dibujó en este fotograma
} DndReturn;
static DndReturn dnd_returns[DND_RETURNS];

// Lo levantado en este fotograma, por id de Clay (para el renderer).
#define LIFT_DRAWS (DND_RETURNS + 1)
typedef struct {
    uint32_t id;
    float x, y;
} LiftDraw;
static LiftDraw lift_draws[LIFT_DRAWS];
static size_t lift_draw_count;

static const TramaTransition dnd_return = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_SNAPPY,
                                            .duration = 0.4f };

static void dnd_reset(void) {
    memset(&dnd, 0, sizeof dnd);
    memset(dnd_returns, 0, sizeof dnd_returns);
    lift_draw_count = 0;
}

static void copy_text(char *out, size_t size, const char *text) {
    snprintf(out, size, "%s", text ? text : "");
}

// Pulsado sobre un draggable: el arrastre empieza a contar (el más interior gana).
static void dnd_press(const MarkupNode *node, uint64_t key, uint32_t clay_id) {
    if (dnd.active || resizing.key) return;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = clay_id });
    Clay_Vector2 mouse = frame_events->mouse_position;
    DndState fresh = { .key = key, .start = mouse, .over = 0 };
    if (element.found) {
        fresh.grab = (Clay_Vector2){ mouse.x - element.boundingBox.x, mouse.y - element.boundingBox.y };
    }
    const char *id = markup_get_attribute(node, "id");
    const char *data = markup_get_attribute(node, "drag-data");
    copy_text(fresh.source, sizeof fresh.source, id);
    copy_text(fresh.data, sizeof fresh.data, data ? data : id);
    copy_text(fresh.type, sizeof fresh.type, markup_get_attribute(node, "drag-type"));
    dnd = fresh;
    drag.blocked = true;   // un drag de fuera (la ventana) no se mueve
}

// ¿La zona acepta lo que se arrastra? drop-accept: tipos separados por espacios.
static bool dnd_accepts(const MarkupNode *node) {
    const char *accept = markup_get_attribute(node, "drop-accept");
    if (!accept || !accept[0]) return true;
    size_t length = strlen(dnd.type);
    for (const char *p = accept; *p;) {
        while (*p == ' ') p++;
        const char *end = p;
        while (*end && *end != ' ') end++;
        if ((size_t)(end - p) == length && length && memcmp(p, dnd.type, length) == 0) return true;
        p = end;
    }
    return false;
}

static void lift_draw(uint32_t clay_id, float x, float y) {
    if (lift_draw_count < LIFT_DRAWS) lift_draws[lift_draw_count++] = (LiftDraw){ clay_id, x, y };
}

// Un draggable este fotograma: se levanta, sigue al ratón o vuelve a su sitio.
static void dnd_update(const MarkupNode *node, uint64_t key, uint32_t clay_id, Motion *m) {
    double now = trama_animation_frame_time();
    if (dnd.key == key && dnd.dropping) {
        // Se suelta en este fotograma: sigue donde está (si el script lo
        // quita, su salida empieza aquí; si no, vuelve desde aquí).
        m->lifted = true;
        m->lift_x = dnd.x;
        m->lift_y = dnd.y;
        lift_draw(clay_id, dnd.x, dnd.y);
        return;
    }
    if (dnd.key == key) {
        Clay_Vector2 mouse = frame_events->mouse_position;
        float dx = mouse.x - dnd.start.x, dy = mouse.y - dnd.start.y;
        if (!dnd.active && !dnd.blocked && frame_events->mouse_down && dx * dx + dy * dy > GESTURE_SLOP * GESTURE_SLOP) {
            dnd.active = true;
            dnd.started = true;
            dnd.x = dnd.start.x - dnd.grab.x;
            dnd.y = dnd.start.y - dnd.grab.y;
            dnd.speed.moved_at = now;
            // Lo que se estaba devolviendo (el mismo) ya no vuelve solo.
            for (int i = 0; i < DND_RETURNS; i++) {
                if (dnd_returns[i].key == key) dnd_returns[i].key = 0;
            }
        }
        if (dnd.active) {
            // drag-data puede cambiar mientras tanto (el script).
            const char *data = markup_get_attribute(node, "drag-data");
            if (data) copy_text(dnd.data, sizeof dnd.data, data);
            float x = mouse.x - dnd.grab.x, y = mouse.y - dnd.grab.y;
            gesture_track(&dnd.speed, dnd.x, dnd.y, x, y, now);
            dnd.x = x;
            dnd.y = y;
            m->dragging = m->lifted = true;
            m->lift_x = x;
            m->lift_y = y;
            lift_draw(clay_id, x, y);
            trama_animation_keep_running();
        }
        return;
    }
    for (int i = 0; i < DND_RETURNS; i++) {
        DndReturn *r = &dnd_returns[i];
        if (r->key != key || r->seen) continue;
        r->seen = true;
        // Su sitio (el del fotograma anterior: si el layout lo mueve, lo sigue).
        Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = clay_id });
        if (element.found) {
            r->mx.target = element.boundingBox.x;
            r->my.target = element.boundingBox.y;
        }
        bool moving_x = trama_motion_step(&r->mx, &dnd_return, now);
        bool moving_y = trama_motion_step(&r->my, &dnd_return, now);
        if (!moving_x && !moving_y && element.found) {
            r->key = 0;   // en su sitio: se dibuja como siempre
            return;
        }
        m->lifted = true;
        m->lift_x = r->mx.value;
        m->lift_y = r->my.value;
        lift_draw(clay_id, r->mx.value, r->my.value);
        trama_animation_keep_running();
        return;
    }
}

// Una zona (ondrop, ondragenter, ondragleave o drop-zone) este fotograma: ¿está
// debajo lo arrastrado? Los eventos van a la más interior; drop: se ve en
// todas las que lo aceptan bajo el ratón (la columna de la tarjeta también).
static void dnd_zone(const MarkupNode *node, uint64_t key, bool hovered, Motion *m) {
    if (!dnd.active || key == dnd.key || top_frame()->lifted || !dnd_accepts(node) ||
        (!markup_get_attribute(node, "ondrop") && !markup_get_attribute(node, "ondragenter") &&
         !markup_get_attribute(node, "ondragleave") && !ui_style_enabled(node, "drop-zone"))) {
        return;
    }
    if (!hovered || dnd.dropping) return;
    dnd.over_next = key;   // el más interior gana (se ven de fuera adentro)
    copy_text(dnd.next_target, sizeof dnd.next_target, markup_get_attribute(node, "id"));
    m->drop_over = true;
}

// Al empezar a construir el fotograma.
static void dnd_frame_start(void) {
    lift_draw_count = 0;
    for (int i = 0; i < DND_RETURNS; i++) dnd_returns[i].seen = false;
    if (dnd.key && !dnd.active && !frame_events->mouse_down && !frame_events->mouse_pressed) {
        memset(&dnd, 0, sizeof dnd);   // pulsado y soltado sin moverse: un clic
        return;
    }
    if (!dnd.active) return;
    dnd.over_before = dnd.over;
    dnd.over = dnd.over_next;
    memcpy(dnd.target, dnd.next_target, sizeof dnd.target);
    dnd.over_next = 0;
    dnd.next_target[0] = '\0';
    if (!frame_events->mouse_down) dnd.dropping = true;
}

// Al terminar: lo soltado empieza a volver a su sitio.
static void dnd_frame_end(void) {
    // Los que vuelven y ya no están (el script los quitó): se olvidan.
    for (int i = 0; i < DND_RETURNS; i++) {
        if (dnd_returns[i].key && !dnd_returns[i].seen) dnd_returns[i].key = 0;
    }
    if (!dnd.dropping) return;
    double now = trama_animation_frame_time();
    DndReturn *slot = &dnd_returns[0];
    for (int i = 0; i < DND_RETURNS; i++) {
        if (!dnd_returns[i].key) { slot = &dnd_returns[i]; break; }
    }
    *slot = (DndReturn){ .key = dnd.key, .seen = true };
    gesture_release(&dnd.speed, now);
    gesture_throw(&dnd.speed, &slot->mx, &slot->my, dnd.x, dnd.y, dnd.x, dnd.y, now);
    memset(&dnd, 0, sizeof dnd);
    trama_animation_keep_running();
}

bool trama_ui_lifted(uint32_t element_id, float *x, float *y) {
    for (size_t i = 0; i < lift_draw_count; i++) {
        if (lift_draws[i].id == element_id) {
            *x = lift_draws[i].x;
            *y = lift_draws[i].y;
            return true;
        }
    }
    return false;
}

bool trama_ui_drag_info(TramaDragInfo *info) {
    if (!dnd.active) return false;
    *info = (TramaDragInfo){
        .data = dnd.data, .source = dnd.source, .type = dnd.type, .target = dnd.over ? dnd.target : "",
        .dropped = dnd.dropping && dnd.over != 0,
        .x = frame_events ? frame_events->mouse_position.x : 0.0f,
        .y = frame_events ? frame_events->mouse_position.y : 0.0f,
    };
    return true;
}

// Los eventos de arrastrar y soltar del elemento (tras los del ratón).
static bool dispatch_drag_events(const MarkupNode *node, const Motion *m, TramaScope *scope,
                                 char *error, size_t error_size) {
    // resize: soltado este fotograma.
    if (resizing.released && m->key && m->key == resizing.released_key &&
        !dispatch_markup_event(node, "onresize", scope, error, error_size)) {
        return false;
    }
    if (!dnd.active) return true;
    if (m->key == dnd.key && dnd.started) {
        dnd.started = false;
        if (!dispatch_markup_event(node, "ondragstart", scope, error, error_size)) return false;
    }
    if (m->key == dnd.key && dnd.dropping &&
        !dispatch_markup_event(node, "ondragend", scope, error, error_size)) {
        return false;
    }
    if (!m->key || m->key == dnd.key) return true;
    bool over = m->key == dnd.over, before = m->key == dnd.over_before;
    if (over && !before && !dnd.dropping &&
        !dispatch_markup_event(node, "ondragenter", scope, error, error_size)) {
        return false;
    }
    if (before && !over && !dispatch_markup_event(node, "ondragleave", scope, error, error_size)) return false;
    if (over && dnd.dropping && !dispatch_markup_event(node, "ondrop", scope, error, error_size)) return false;
    return true;
}

// --- Cambiar el tamaño (resize) -----------------------------------------------
//
// resize: con el ratón en la esquina de abajo a la derecha (o en el borde
// derecho o el de abajo) el cursor cambia; arrastrando, el elemento crece o
// encoge 1 a 1 con el ratón. resize-x: solo el ancho (borde derecho);
// resize-y: solo el alto (borde de abajo). El tamaño se recuerda por
// elemento (su id, o su sitio en el árbol) hasta cambiar de página; no baja
// de RESIZE_MIN ni pasa del borde de la ventana. Al soltar, onresize.
#define RESIZE_GRIP 10.0f   // cuánto mide la zona de la esquina y de los bordes
#define RESIZE_MIN 24.0f    // lo más pequeño


static TramaCursor frame_cursor;   // el cursor que pide este fotograma

static ResizeSlot *resize_slot(uint64_t key, bool create) {
    ResizeSlot *oldest = &resize_slots[0];
    for (int i = 0; i < DRAG_SLOTS; i++) {
        if (resize_slots[i].key == key) {
            resize_slots[i].used = ++resize_clock;
            return &resize_slots[i];
        }
        if (resize_slots[i].used < oldest->used) oldest = &resize_slots[i];
    }
    if (!create) return NULL;
    *oldest = (ResizeSlot){ .key = key, .width = -1.0f, .height = -1.0f, .used = ++resize_clock };
    return oldest;
}

// Hasta dónde puede crecer un lado: de RESIZE_MIN al borde de la ventana.
static float resize_limit(float start, float viewport) {
    return fmaxf(RESIZE_MIN, viewport - start);
}

// ¿En qué zona de agarre está el ratón? 0 si en ninguna.
static char resize_zone(Clay_BoundingBox box, char mode) {
    Clay_Vector2 at = frame_events->mouse_position;
    if (at.x < box.x || at.y < box.y || at.x > box.x + box.width || at.y > box.y + box.height) return 0;
    bool right = at.x >= box.x + box.width - RESIZE_GRIP;
    bool bottom = at.y >= box.y + box.height - RESIZE_GRIP;
    if (mode == 'x') return right ? 'x' : 0;
    if (mode == 'y') return bottom ? 'y' : 0;
    return right && bottom ? 'b' : right ? 'x' : bottom ? 'y' : 0;
}

static TramaCursor resize_cursor(char axis) {
    return axis == 'x' ? TRAMA_CURSOR_RESIZE_EW : axis == 'y' ? TRAMA_CURSOR_RESIZE_NS : TRAMA_CURSOR_RESIZE_NWSE;
}

// Un elemento con resize, recién abierto: agarre, cursor y su tamaño.
static void apply_resize(const char *mode_text, Clay_ElementDeclaration *d, const Motion *m, bool hovered) {
    char mode = strcmp(mode_text, "x") == 0 ? 'x' : strcmp(mode_text, "y") == 0 ? 'y' : 'b';
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = Clay_GetOpenElementId() });
    // El de dentro gana: lo que se dibuja después pisa el cursor y el agarre.
    char zone = hovered && element.found ? resize_zone(element.boundingBox, mode) : 0;
    if (zone && !resizing.key && !drag.active && !dnd.active) frame_cursor = resize_cursor(zone);
    if (zone && frame_events->mouse_pressed && !drag.active && !dnd.active) {
        resizing = (ResizeState){
            .key = m->key, .axis = zone, .start = frame_events->mouse_position,
            .from_width = element.boundingBox.width, .from_height = element.boundingBox.height,
        };
        drag.blocked = true;   // no lo mueve ni lo coge (drag, draggable)
        dnd.blocked = true;
    }
    Clay_BoundingBox box = element.found ? element.boundingBox : (Clay_BoundingBox){ 0 };
    float low_w = RESIZE_MIN, high_w = resize_limit(box.x, (float)responsive_viewport_width);
    float low_h = RESIZE_MIN, high_h = resize_limit(box.y, (float)responsive_viewport_height);
    ResizeSlot *slot = resize_slot(m->key, resizing.key == m->key);
    if (resizing.key == m->key && slot) {
        frame_cursor = resize_cursor(resizing.axis);
        if (frame_events->mouse_down) {
            float dx = frame_events->mouse_position.x - resizing.start.x;
            float dy = frame_events->mouse_position.y - resizing.start.y;
            if (resizing.axis != 'y') slot->width = clamp_range(resizing.from_width + dx, low_w, high_w);
            if (resizing.axis != 'x') slot->height = clamp_range(resizing.from_height + dy, low_h, high_h);
        } else {
            resizing.key = 0;
            resizing.released = true;
            resizing.released_key = m->key;
            resizing.width = slot->width >= 0.0f ? slot->width : element.boundingBox.width;
            resizing.height = slot->height >= 0.0f ? slot->height : element.boundingBox.height;
        }
    }
    if (!slot) return;
    if (slot->width >= 0.0f) d->layout.sizing.width = CLAY_SIZING_FIXED(clamp_range(slot->width, low_w, high_w));
    if (slot->height >= 0.0f) d->layout.sizing.height = CLAY_SIZING_FIXED(clamp_range(slot->height, low_h, high_h));
}

TramaCursor trama_ui_cursor(void) { return frame_cursor; }

bool trama_ui_key_info(TramaKeyInfo *info) {
    if (!frame_events) return false;
    *info = (TramaKeyInfo){
        .key = frame_events->key_name,
        .text = frame_events->text_input,
        .ctrl = frame_events->ctrl_down,
        .shift = frame_events->shift_down,
        .alt = frame_events->alt_down,
        .field = focused_input[0] != '\0' || (focused_button && focused_button == focused_control),
        .paste = frame_events->paste ? frame_events->paste_text : NULL,
    };
    return true;
}

bool trama_ui_wheel_info(float *dx, float *dy) {
    if (!frame_events || !frame_events->wheel_moved) return false;
    *dx = frame_events->wheel_delta.x;
    *dy = frame_events->wheel_delta.y;
    return true;
}

bool trama_ui_measure_text(const char *text, size_t length, uint16_t font_size, bool mono,
                           float *width, float *height) {
    if (!clay_memory || !measure_text_function || length > INT32_MAX) return false;
    uint16_t previous = text_font_id;   // puede llamarse a mitad de un fotograma
    text_font_id = mono ? TRAMA_FONT_MONO : 0;
    *width = measure_text_prefix(text, length, font_size);
    *height = measure_line_height(font_size);
    text_font_id = previous;
    return true;
}

bool trama_ui_resize_info(float *width, float *height) {
    if (!resizing.released) return false;
    *width = resizing.width;
    *height = resizing.height;
    return true;
}

// ¿Tiene algún drag-handle dentro (sin contar otro drag)?
static bool has_drag_handle(const MarkupNode *node) {
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (child->type != MARKUP_NODE_ELEMENT) continue;
        if (ui_style_enabled(child, "drag-handle")) return true;
        const char *inner = ui_style_attribute(child, "drag");
        if ((!inner || strcmp(inner, "false") == 0) && !ui_style_enabled(child, "draggable") &&
            has_drag_handle(child)) {
            return true;
        }
    }
    return false;
}

// Recién abierto (ya se sabe si el puntero está encima), antes de
// apply_motion: capa, layout, recorte y arrastre.
static void apply_layer(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d, Motion *m,
                        bool hovered) {
    apply_position(node, d, m);
    uint32_t parent_id = top_frame()->clay_id;
    bool pressed = hovered && frame_events->mouse_pressed;
    // Un control dentro de lo que se arrastra no lo mueve.
    if (pressed && (k->button || k->input || k->control || ui_style_enabled(node, "selectable"))) {
        drag.blocked = true;
        dnd.blocked = true;
    }
    if (pressed && m->drag_owner && m->drag_owner == handle_owner.key && ui_style_enabled(node, "drag-handle")) {
        if (handle_owner.draggable) {
            dnd_press(handle_owner.draggable, handle_owner.key, handle_owner.clay_id);
        } else {
            drag_begin(handle_owner.key, handle_owner.axis, handle_owner.clay_id, handle_owner.parent_id,
                       handle_owner.attach);
        }
    }

    // resize: la esquina (o el borde) agranda el elemento.
    const char *resize_mode = ui_style_attribute(node, "resize");
    if (resize_mode && strcmp(resize_mode, "false") != 0 && !k->text) apply_resize(resize_mode, d, m, hovered);

    // Arrastrar y soltar: lo que se coge y las zonas donde se suelta.
    if (!k->text && ui_style_enabled(node, "draggable")) {
        uint32_t clay_id = Clay_GetOpenElementId();
        if (has_drag_handle(node)) {
            m->drag_owner = m->key;
            if (pressed) handle_owner = (HandleOwner){ .key = m->key, .clay_id = clay_id, .draggable = node };
        } else if (pressed) {
            dnd_press(node, m->key, clay_id);
        }
        dnd_update(node, m->key, clay_id, m);
    }
    if (!k->text) dnd_zone(node, m->key, hovered, m);

    const char *drag_mode = ui_style_attribute(node, "drag");
    if (drag_mode && strcmp(drag_mode, "false") != 0 && !k->text) {
        char axis = strcmp(drag_mode, "x") == 0 ? 'x' : strcmp(drag_mode, "y") == 0 ? 'y' : 0;
        DragSlot *slot = drag_slot(m->key);
        uint32_t clay_id = Clay_GetOpenElementId();
        if (has_drag_handle(node)) {
            // Solo se coge por un drag-handle de dentro: se apunta lo que
            // necesitará para empezar (el más interior gana).
            m->drag_owner = m->key;
            if (pressed) {
                handle_owner = (HandleOwner){
                    m->key, axis, clay_id, parent_id, d->floating.attachTo, NULL,
                };
            }
        } else if (pressed) {
            drag_begin(m->key, axis, clay_id, parent_id, d->floating.attachTo);
        }
        drag_update(m->key, slot);
        if (d->floating.attachTo != CLAY_ATTACH_TO_NONE) {
            d->floating.offset.x += slot->x;
            d->floating.offset.y += slot->y;
        } else {
            m->drag_x = slot->x;
            m->drag_y = slot->y;
        }
    }

    // Movimiento del layout y enter="expand".
    const char *layout = ui_style_attribute(node, "layout");
    TramaPresence enter = TRAMA_PRESENCE_NONE;
    (void)trama_presence_parse(ui_style_attribute(node, "enter"), &enter);
    Clay_TransitionProperty properties = CLAY_TRANSITION_PROPERTY_NONE;
    if (layout && (strcmp(layout, "all") == 0 || strcmp(layout, "true") == 0)) {
        properties = CLAY_TRANSITION_PROPERTY_BOUNDING_BOX;
    } else if (layout && strcmp(layout, "position") == 0) {
        properties = CLAY_TRANSITION_PROPERTY_POSITION;
    } else if (layout && strcmp(layout, "size") == 0) {
        properties = CLAY_TRANSITION_PROPERTY_DIMENSIONS;
    }
    if (enter == TRAMA_PRESENCE_EXPAND) properties |= CLAY_TRANSITION_PROPERTY_HEIGHT;
    if (enter == TRAMA_PRESENCE_EXPAND_X) properties |= CLAY_TRANSITION_PROPERTY_WIDTH;
    // Lo que se arrastra ya se mueve solo (sin ir detrás del ratón).
    if (drag.key == m->key || (drag_mode && strcmp(drag_mode, "false") != 0)) {
        properties &= ~CLAY_TRANSITION_PROPERTY_POSITION;
    }
    if (resizing.key == m->key) properties &= ~CLAY_TRANSITION_PROPERTY_DIMENSIONS;   // va con el ratón
    if (properties) {
        TramaEase ease = TRAMA_EASE_SPRING;
        const char *ease_name = ui_style_attribute(node, "ease");
        if (ease_name) (void)trama_ease_parse(ease_name, &ease);
        float duration = 0.0f;
        if (!ui_style_attribute(node, "duration") || !ui_style_number(node, "duration", 0.0f, &duration)) {
            duration = trama_ease_is_spring(ease) ? TRAMA_SPRING_DEFAULT_MS : 300.0f;
        }
        d->transition = (Clay_TransitionElementConfig){
            .handler = layout_handlers[ease],
            .duration = duration / 1000.0f,
            .properties = properties,
            .interactionHandling = CLAY_TRANSITION_ALLOW_INTERACTIONS_WHILE_TRANSITIONING_POSITION,
        };
        if (enter == TRAMA_PRESENCE_EXPAND) d->transition.enter.setInitialState = expand_from_height;
        if (enter == TRAMA_PRESENCE_EXPAND_X) d->transition.enter.setInitialState = expand_from_width;
    }
    // Recortar lo de dentro (clip, o mientras crece con expand).
    bool clip = ui_style_enabled(node, "clip") || enter == TRAMA_PRESENCE_EXPAND || enter == TRAMA_PRESENCE_EXPAND_X;
    if (clip && !k->scroll && !k->input && !k->text) {
        d->clip.horizontal = true;
        d->clip.vertical = true;
        d->clip.fixedView = enter != TRAMA_PRESENCE_EXPAND && enter != TRAMA_PRESENCE_EXPAND_X;
    }
}

// Lo que pasa a los hijos (su capa y el drag que se coge por un drag-handle).
static void layer_frame(const Motion *m) {
    if (!backdrop_depth || backdrop_depth > BACKDROP_MAX) return;
    OpenFrame *frame = &open_frames[backdrop_depth - 1];
    frame->z = m->z;
    frame->drag_owner = m->drag_owner;
    if (m->dragging) frame->lifted = true;
}

static void note_cursor(const MarkupNode *node, const ElementKind *k, const Motion *m, bool hovered);
static void update_focus(const MarkupNode *node, const ElementKind *k, TramaScope *scope, Motion *m);
static bool dispatch_focus_events(const MarkupNode *node, const ElementKind *k, const Motion *m, TramaScope *scope,
                                  char *error, size_t error_size);
// Un campo o un botón con solo texto y poco alto (h-7): si la línea no cabe con
// su relleno, el de arriba y el de abajo ceden por igual. Si no, el texto
// quedaría abajo y cortado.
static void fit_vertical_padding(const MarkupNode *node, const ElementKind *k, ElementStyle *st) {
    float size = trama_theme_get()->button_text_size;
    if (k->input && !k->textarea) {
        size = st->font_size;
    } else if (k->button) {
        for (const MarkupNode *child = node->children; child; child = child->next) {
            if (child->type != MARKUP_NODE_TEXT) return;
        }
        (void)ui_style_number(node, "size", size, &size);
    } else {
        return;
    }
    float sides = st->pad_top + st->pad_bottom;
    if (st->height <= 0.0f || sides <= 0.0f || size < 1.0f || size > 256.0f) return;
    float room = fmaxf(0.0f, st->height - measure_line_height((uint16_t)size));
    if (room >= sides) return;
    st->pad_top = floorf(st->pad_top * room / sides);
    st->pad_bottom = room - st->pad_top;
}

static bool read_element_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope,
                               ElementStyle *st, char *error, size_t error_size);
static bool build_declaration(const MarkupNode *node, const ElementKind *k, const ElementStyle *st,
                              TramaScope *scope, Clay_ElementDeclaration *d,
                              char *error, size_t error_size);
static float apply_motion(const MarkupNode *node, const ElementKind *k, ElementStyle *st,
                          Clay_ElementDeclaration *d, Motion *m, bool hovered);

// ---------------------------------------------------------------- texto con colores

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
};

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
            if (!walk->run(walk, &piece)) return false;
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

// Una flecha de powerline (U+E0B0 a U+E0BF) sigue el fondo de al lado: es una
// forma, no una letra, y con otro color no se uniría con él.
static bool is_powerline(const TramaAnsiPiece *piece) {
    return piece->length == 3 && memcmp(piece->chars, "\xEE\x82", 2) == 0 && (unsigned char)piece->chars[2] >= 0xB0;
}

static bool colored_emit_run(ColoredWalk *walk, const TramaAnsiPiece *piece) {
    static const char blank[] = " ";   // un trozo vacío también ocupa su alto
    ColoredEmit *e = (ColoredEmit *)walk;
    bool real = !piece->is_virtual;
    // En un campo, las posiciones son del texto sin secuencias (el de bind);
    // en un <text>, del texto con ellas (lo que se copia se limpia después).
    size_t offset = walk->input ? piece->visible_offset : e->raw_base + piece->raw_offset;
    bool caret = e->focused && real && !e->caret_done &&
        input_selection_caret >= offset && input_selection_caret <= offset + piece->length;
    if (caret) e->caret_done = true;
    if (!colored_row_visible(e)) return true;
    TramaTextRenderState *state = next_text_state(e->error, e->error_size);
    if (!state) return false;
    const char *chars = piece->length ? piece->chars : blank;
    *state = (TramaTextRenderState){
        .node = e->node,
        .source_text = chars,
        .source_length = piece->length,
        .source_offset = offset,
        .selection_start = e->focused && real ? selection_low() : 0,
        .selection_end = e->focused && real ? selection_high() : 0,
        .font_size = e->font_size,
        .font_id = text_font_id,
        // Lo virtual no se selecciona ni recibe el cursor: no es del texto.
        .selectable = real && (walk->input || (e->selectable && piece->length > 0)),
        .input = walk->input,
        .caret = caret,
        .caret_offset = caret ? input_selection_caret - offset : 0,
    };
    Clay_String text = {
        .isStaticallyAllocated = false,
        .length = (int32_t)(piece->length ? piece->length : 1),
        .chars = chars,
    };
    // Un color del tema puede ser de fondo (secondary en algunos): se aclara
    // u oscurece hasta que se lea, como el resto del texto.
    Clay_Color color = e->color;
    bool boxed = piece->background.kind != TRAMA_ANSI_COLOR_DEFAULT || piece->inverse;
    if (boxed) {
        // Con fondo (o en inverso, como el cursor de una terminal): el trozo
        // va en una caja de ese color.
        Clay_Color under = backdrop();
        under.a = 255.0f;
        Clay_Color ink = piece->color.kind != TRAMA_ANSI_COLOR_DEFAULT
            ? trama_ansi_resolve(piece->color, e->color) : e->color;
        Clay_Color paper = piece->background.kind != TRAMA_ANSI_COLOR_DEFAULT
            ? trama_ansi_resolve(piece->background, under) : under;
        if (piece->inverse) {
            Clay_Color swap = ink;
            ink = paper;
            paper = swap;
        }
        paper.a = e->color.a;
        color = is_powerline(piece) ? ink : trama_color_readable(ink, paper);
        // Clay no da tamaño a un texto que solo son espacios (el cursor
        // sobre una celda vacía): la caja mide al menos el texto y una línea.
        float width = measure_text_prefix(chars, piece->length ? piece->length : 1, e->font_size);
        Clay__OpenElement();
        Clay__ConfigureOpenElement((Clay_ElementDeclaration){
            .layout = { .sizing = { CLAY_SIZING_FIT(width, 0), CLAY_SIZING_FIT(e->row_height, 0) } },
            .backgroundColor = paper,
        });
    } else if (piece->color.kind != TRAMA_ANSI_COLOR_DEFAULT) {
        color = trama_ansi_resolve(piece->color, e->color);
        if (!is_powerline(piece)) color = trama_color_readable(color, backdrop());
    }
    Clay__OpenTextElement(text, (Clay_TextElementConfig){
        .userData = state,
        .textColor = color,
        .fontSize = e->font_size,
        .fontId = text_font_id,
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
        .row_height = measure_line_height(font_size),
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
        m->caret <= piece->visible_offset + piece->length) {
        m->caret_done = true;
        m->caret_row = m->row;
        m->caret_x = m->x + measure_text_prefix(piece->chars, m->caret - piece->visible_offset, m->font_size);
    }
    m->x += measure_text_prefix(piece->chars, piece->length, m->font_size);
    return true;
}

static bool colored_measure_row_close(ColoredWalk *walk) {
    ColoredMeasure *m = (ColoredMeasure *)walk;
    m->widest = fmaxf(m->widest, m->x);
    m->row++;
    return true;
}

// El texto con colores de un <textarea>, si lo tiene. Puede ir un fotograma
// por detrás del campo (el programa lo recalcula después de cada tecla): el
// recorrido pone sus colores sobre lo que no cambió (TramaAnsiMerge).
static const char *textarea_colors(const MarkupNode *node, const TramaScope *scope) {
    if (strcmp(node->name, "textarea") != 0) return NULL;
    const char *name = markup_get_attribute(node, "colors");
    const char *colors = name ? trama_scope_get(scope, name) : NULL;
    return colors && colors[0] ? colors : NULL;
}

// <text ansi>: el texto de bind o de sus hijos, con colores.
static bool emit_ansi_text(const MarkupNode *node, const char *bound_value, Clay_Color color,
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

// <text>: una caja (fondo, relleno, borde, sombra... como las demás) con el
// texto dentro.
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
    const char *binding = markup_get_attribute(node, "bind");
    const char *bound_value = binding ? trama_scope_get(scope, binding) : NULL;
    if (binding && !bound_value) {
        snprintf(error, error_size, "variable not declared in bind: '%s'", binding);
        return false;
    }
    ElementKind k = { .text = true };
    k.pressable = is_pressable(node, &k);
    ElementStyle st = default_style(&k);
    Clay_ElementDeclaration declaration;
    Motion motion;
    if (!read_element_style(node, &k, scope, &st, error, error_size) ||
        !build_declaration(node, &k, &st, scope, &declaration, error, error_size) ||
        !motion_begin(node, &motion, error, error_size)) {
        return false;
    }
    if (!open_element_with_attribute_id(node)) Clay__OpenElement();
    if (k.pressable) update_focus(node, &k, scope, &motion);
    bool hovered = Clay_Hovered();
    note_cursor(node, &k, &motion, hovered);
    st.text_color = text_color;
    apply_layer(node, &k, &declaration, &motion, hovered);
    float opacity = apply_motion(node, &k, &st, &declaration, &motion, hovered);
    Clay__ConfigureOpenElement(declaration);
    backdrop_push(declaration.backgroundColor, opacity, motion.key, motion.replay);
    layer_frame(&motion);
    text_color = faded(trama_color_readable(st.text_color, backdrop()), opacity);
    bool selectable = ui_style_enabled(node, "selectable");
    bool clicked = hovered && frame_events->mouse_clicked;
    if (clicked && selectable) {
        selected_text_node = node;
        selected_text_scope = scope;
        clear_input_focus();
        selection_dragging = true;
    } else if (clicked) {
        clear_focus_and_selection();
    }
    if (!dispatch_element_events(node, hovered, true, scope, error, error_size) ||
        !dispatch_focus_events(node, &k, &motion, scope, error, error_size)) {
        backdrop_pop();
        Clay__CloseElement();
        return false;
    }
    bool underline = ui_style_enabled(node, "underline");
    bool ok = true;
    if (ui_style_enabled(node, "ansi")) {
        ok = emit_ansi_text(node, bound_value, text_color, (uint16_t)font_size, selectable, error, error_size);
    } else if (bound_value) {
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
    backdrop_pop();
    Clay__CloseElement();
    return ok;
}

// ---------------------------------------------------------------- estilos

#define COLOR_SWATCH 18.0f        // la muestra de <input type="color">
#define COLOR_SWATCH_GAP 8.0f
#define CHECKBOX_SIZE 20.0f
#define RANGE_HEIGHT 20.0f
#define RANGE_TRACK 6.0f
#define RANGE_THUMB 16.0f

static bool read_input_style(const MarkupNode *node, TramaScope *scope, ElementStyle *st,
                             char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = binding ? input_text(node, scope) : NULL;
    bool multiline = strcmp(node->name, "textarea") == 0;
    if (!binding || !value) {
        snprintf(error, error_size, "<%s> needs a bind to a declared variable (line %u)", node->name, node->line);
        return false;
    }
    float size_value = theme->input_text_size;
    const char *height = ui_style_attribute(node, "height");
    bool numeric_height = !multiline || (height && strcmp(height, "fill") != 0 && strcmp(height, "auto") != 0);
    if (!ui_style_color(node, "background", theme->input_background, &st->background) ||
        !ui_style_color(node, "color", theme->input_text, &st->text_color) ||
        (numeric_height && !ui_style_number(node, "height", 40.0f, &st->height)) ||
        !ui_style_number(node, "padding", 8.0f, &st->padding) ||
        !ui_style_number(node, "radius", 8.0f, &st->radius) ||
        !ui_style_number(node, "size", size_value, &size_value) || size_value < 1.0f || size_value > 256.0f) {
        snprintf(error, error_size, "invalid <%s> style (line %u)", node->name, node->line);
        return false;
    }
    size_t length = strlen(value);
    uint16_t size = (uint16_t)size_value;
    st->font_size = size;
    bool focused = input_has_focus(node, scope);
    size_t caret = input_selection_caret < length ? input_selection_caret : length;
    if (multiline) {
        // Solo el que tiene el foco necesita medidas (para seguir al cursor).
        st->line_height = measure_line_height(size);
        const char *colors = focused ? textarea_colors(node, scope) : NULL;
        if (colors) {
            // Con colores, las líneas y anchos incluyen el texto virtual.
            ColoredMeasure m = {
                .walk = { .input = true, .row_open = colored_measure_row_open, .run = colored_measure_run,
                          .row_close = colored_measure_row_close },
                .font_size = size,
                .caret = caret,
            };
            walk_colored(&m.walk, colors, value);
            st->input_caret_y = (float)m.caret_row * st->line_height;
            st->input_caret_width = m.caret_x;
            st->input_text_width = m.widest;
        } else if (focused) {
            size_t line_start = 0, line = 0;
            for (size_t i = 0; i < caret; i++) {
                if (value[i] == '\n') {
                    line_start = i + 1;
                    line++;
                }
            }
            st->input_caret_y = (float)line * st->line_height;
            st->input_caret_width = measure_text_prefix(value + line_start, caret - line_start, size);
            float widest = 0.0f;
            for (size_t start = 0; start <= length;) {
                const char *newline = memchr(value + start, '\n', length - start);
                size_t end = newline ? (size_t)(newline - value) : length;
                widest = fmaxf(widest, measure_text_prefix(value + start, end - start, size));
                start = end + 1;
            }
            st->input_text_width = widest;
        }
    } else if (trama_input_spec(node).type == TRAMA_INPUT_TYPE_PASSWORD) {
        const char *mask = trama_input_mask(value);
        st->input_text_width = measure_text_prefix(mask, strlen(mask), size);
        st->input_caret_width = measure_text_prefix(mask, trama_input_mask_offset(value, caret), size);
    } else {
        if (trama_input_spec(node).type == TRAMA_INPUT_TYPE_COLOR) st->lead = COLOR_SWATCH + COLOR_SWATCH_GAP;
        st->input_text_width = measure_text_prefix(value, length, size);
        st->input_caret_width = measure_text_prefix(value, caret, size);
    }
    bool is_placeholder = value[0] == '\0' && markup_get_attribute(node, "placeholder") != NULL;
    if (focused) focused_input_placeholder = is_placeholder;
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
        !ui_style_number(node, "radius", st->radius, &st->radius)) {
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

// Relleno por lados: padding-top... y si no, padding.
static bool read_padding_sides(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    if (!ui_style_number(node, "padding-top", st->padding, &st->pad_top) ||
        !ui_style_number(node, "padding-right", st->padding, &st->pad_right) ||
        !ui_style_number(node, "padding-bottom", st->padding, &st->pad_bottom) ||
        !ui_style_number(node, "padding-left", st->padding, &st->pad_left)) {
        snprintf(error, error_size, "invalid padding (line %u)", node->line);
        return false;
    }
    return true;
}

// <input type="checkbox"> y <input type="range">: `color` es el de lo marcado.
static bool read_control_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope, ElementStyle *st,
                               char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = binding ? trama_scope_get(scope, binding) : NULL;
    if (!value) {
        snprintf(error, error_size, "<%s> needs a bind to a declared variable (line %u)", node->name, node->line);
        return false;
    }
    bool check = k->type == TRAMA_INPUT_TYPE_CHECKBOX;
    Clay_Color empty = check ? theme->input_background : (Clay_Color){ 0, 0, 0, 0 };
    if (!ui_style_color(node, "color", theme->primary, &st->text_color) ||
        !ui_style_color(node, "background", empty, &st->background) ||
        !ui_style_number(node, "padding", 0.0f, &st->padding) ||
        !ui_style_number(node, "radius", check ? 5.0f : 8.0f, &st->radius)) {
        snprintf(error, error_size, "invalid <input> style (line %u)", node->line);
        return false;
    }
    st->checked = check && strcmp(value, "true") == 0;
    if (st->checked) st->background = st->text_color;
    // Con fill o auto (ui_style_number no los lee) se quedan estos.
    st->width = CHECKBOX_SIZE;
    st->height = check ? CHECKBOX_SIZE : RANGE_HEIGHT;
    (void)ui_style_number(node, "width", st->width, &st->width);
    (void)ui_style_number(node, "height", st->height, &st->height);
    return true;
}

static bool read_element_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope,
                               ElementStyle *st, char *error, size_t error_size) {
    bool ok;
    if (k->input) ok = read_input_style(node, scope, st, error, error_size);
    else if (k->control) ok = read_control_style(node, k, scope, st, error, error_size);
    else if (k->spacer) return true;
    else if (k->image) return read_media_size(node, st, error, error_size);
    else if (k->separator) return read_separator_style(node, st, error, error_size);
    else if (k->rect) return read_rect_style(node, st, error, error_size);
    else ok = read_box_style(node, k, st, error, error_size);
    if (!ok || !read_padding_sides(node, st, error, error_size)) return false;
    fit_vertical_padding(node, k, st);
    return true;
}

// ---------------------------------------------------------------- declaración

static Clay_Sizing base_sizing(const MarkupNode *node, const ElementKind *k, const ElementStyle *st) {
    bool has_width = ui_style_attribute(node, "width") != NULL;
    bool has_height = ui_style_attribute(node, "height") != NULL;
    if (k->rect || k->image) {
        return (Clay_Sizing){ CLAY_SIZING_FIXED(st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->text) {   // sin decirlo, lo que mide el texto
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width) : CLAY_SIZING_FIT(0),
            has_height ? ui_style_sizing(node, "height", st->height) : CLAY_SIZING_FIT(0),
        };
    }
    if (k->textarea) {
        // Sin alto: crece con el texto (al menos tres líneas).
        float minimum = 3.0f * st->line_height + st->pad_top + st->pad_bottom;
        Clay_SizingAxis height = has_height ? ui_style_sizing(node, "height", st->height)
                                            : CLAY_SIZING_FIT(minimum, 0.0f);
        if (height.type == CLAY__SIZING_TYPE_FIT && height.size.minMax.min < minimum) {
            height.size.minMax.min = minimum;
        }
        return (Clay_Sizing){ ui_style_sizing(node, "width", st->width), height };
    }
    if (k->input) {
        return (Clay_Sizing){ ui_style_sizing(node, "width", st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->control) {
        return (Clay_Sizing){
            k->type == TRAMA_INPUT_TYPE_CHECKBOX ? CLAY_SIZING_FIXED(st->width)
                                                 : ui_style_sizing(node, "width", st->width),
            CLAY_SIZING_FIXED(st->height),
        };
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

static Clay_Sizing element_sizing(const MarkupNode *node, const ElementKind *k, const ElementStyle *st) {
    Clay_Sizing sizing = base_sizing(node, k, st);
    // Entre los que se reparten (justify="between"), quien no dice su tamaño
    // mide lo que ocupa: si no, crecería y no quedaría hueco que repartir.
    const OpenFrame *parent = top_frame();
    if (parent->between && !k->input && !k->control && !k->separator && !k->spacer) {
        Clay_SizingAxis *axis = parent->between_row ? &sizing.width : &sizing.height;
        if (axis->type == CLAY__SIZING_TYPE_GROW && !ui_style_attribute(node, parent->between_row ? "width" : "height")) {
            *axis = CLAY_SIZING_FIT(0);
        }
    }
    if (!k->rect && !k->image) {
        ui_style_limit(node, "width", &sizing.width);
        ui_style_limit(node, "height", &sizing.height);
    }
    return sizing;
}

// Antes de cada hijo de un justify="between" menos el primero: el hueco.
static void place_between(const MarkupNode *node) {
    OpenFrame *parent = top_frame();
    if (!parent->between || strcmp(node->name, "context") == 0) return;
    const char *position = ui_style_attribute(node, "position");
    if (position && strcmp(position, "static") != 0) return;   // encima de lo demás: no ocupa sitio
    if (parent->placed++ == 0) return;
    Clay_ElementDeclaration gap = { 0 };
    gap.layout.sizing = parent->between_row
        ? (Clay_Sizing){ CLAY_SIZING_GROW(parent->between_gap, 0.0f), CLAY_SIZING_FIXED(0) }
        : (Clay_Sizing){ CLAY_SIZING_FIXED(0), CLAY_SIZING_GROW(parent->between_gap, 0.0f) };
    Clay__OpenElement();
    Clay__ConfigureOpenElement(gap);
    Clay__CloseElement();
}

static Clay_CornerRadius uniform_radius(float radius) {
    uint16_t r = (uint16_t)radius;
    return (Clay_CornerRadius){ r, r, r, r };
}

// <canvas>: los puntos se piden al documento (scope->canvas) y se guardan
// hasta que el renderer dibuje este frame.
static FrameDraws canvas_draws = { .item_size = sizeof(TramaCanvasDraw) };

static TramaCanvasDraw *canvas_draw(const MarkupNode *node, TramaScope *scope) {
    TramaCanvasDraw *draw = frame_draws_add(&canvas_draws);
    if (!draw) return NULL;
    *draw = (TramaCanvasDraw){ .opacity = 1.0f };
    const char *value = markup_get_attribute(node, "points");
    if (value && scope && scope->canvas.points) {
        draw->points = scope->canvas.points(scope->canvas.self, value, &draw->count);
        if (!draw->points) draw->count = 0;
    }
    return draw;
}

static bool build_declaration(const MarkupNode *node, const ElementKind *k, const ElementStyle *st,
                              TramaScope *scope, Clay_ElementDeclaration *d,
                              char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    *d = (Clay_ElementDeclaration){ 0 };
    d->layout.sizing = element_sizing(node, k, st);
    if (k->image) d->image.imageData = node->render_data;
    if (k->canvas) d->custom.customData = canvas_draw(node, scope);
    const char *direction = ui_style_attribute(node, "direction");
    bool horizontal = direction ? strcmp(direction, "row") == 0 : k->row;
    d->layout.layoutDirection = horizontal ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;
    bool boxed = !k->rect && !k->spacer && !k->separator && !k->image;   // con relleno y alineación
    if (boxed) {
        d->layout.padding = (Clay_Padding){
            .left = (uint16_t)st->pad_left, .right = (uint16_t)st->pad_right,
            .top = (uint16_t)st->pad_top, .bottom = (uint16_t)st->pad_bottom,
        };
        // Con justify="between" el hueco lo ponen los separadores (place_between).
        d->layout.childGap = ui_style_attribute(node, "justify") ? 0 : (uint16_t)st->gap;
    }
    d->backgroundColor = st->background;
    if (boxed && !ui_style_alignment(node, &d->layout.childAlignment, error, error_size)) {
        return false;
    }
    if ((k->input && !k->textarea) || k->control) d->layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    if (k->type == TRAMA_INPUT_TYPE_COLOR || k->type == TRAMA_INPUT_TYPE_RANGE) {   // muestra y texto; pista y mando
        d->layout.layoutDirection = CLAY_LEFT_TO_RIGHT;
        if (k->type == TRAMA_INPUT_TYPE_COLOR) d->layout.childGap = (uint16_t)COLOR_SWATCH_GAP;
        else d->layout.padding.right = (uint16_t)(st->pad_right + RANGE_THUMB);   // emit_range_content
    }
    if (!k->spacer && !k->separator && !k->image) {
        d->cornerRadius = uniform_radius(st->radius);
    }
    // Borde: border="color" y border-width (1 px si solo hay color; con solo
    // el grosor, el color del tema). Un campo siempre lleva el suyo, del
    // tema, salvo border-0. Lo que cambia con hover:/focus: lo pone apply_motion.
    const char *border = ui_style_attribute(node, "border");
    bool has_width = ui_style_attribute(node, "border-width") != NULL;
    bool check = k->type == TRAMA_INPUT_TYPE_CHECKBOX;
    Clay_Color border_color = k->input || check ? theme->input_border : theme->border;
    if (st->checked) border_color = st->background;
    // Lo que no vale para su type se ve al salir del campo, no mientras se escribe.
    if (k->input && !k->textarea) {
        TramaInputSpec spec = trama_input_spec(node);
        const char *text = input_text(node, scope);
        if (text && !trama_input_valid(&spec, text)) border_color = theme->danger;
    }
    float border_width = border || k->input || check ? 1.0f : 0.0f;
    if ((border && !trama_parse_color(border, &border_color)) ||
        (has_width && !ui_style_number(node, "border-width", border_width, &border_width))) {
        snprintf(error, error_size, "invalid border (line %u)", node->line);
        return false;
    }
    if (border_width > 0.0f && !k->spacer && !k->separator) {
        uint16_t w = (uint16_t)fminf(border_width, 1024.0f);
        d->border.color = border_color;
        d->border.width = (Clay_BorderWidth){ w, w, w, w, 0 };
    }
    if (k->input) {
        // El desplazamiento (para ver el cursor) lo pone keep_caret_visible.
        d->clip = (Clay_ClipElementConfig){ .horizontal = true, .vertical = true };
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
    if (k->scroll && scroll_container_count < TRAMA_MAX_SCROLLS) {
        scroll_container_ids[scroll_container_count++] = id;
    }
}

// Desplaza el texto del campo con foco para que el cursor siempre se vea
// (en un <textarea>, también hacia arriba y abajo).
static void keep_caret_visible(const ElementStyle *st, Clay_ElementDeclaration *d) {
    focused_input_id = (Clay_ElementId){ .id = Clay_GetOpenElementId() };
    focused_input_id_found = true;
    float available_height = focused_input_viewport_height - st->pad_top - st->pad_bottom;
    if (st->line_height > 0.0f && available_height > 0.0f) {
        if (st->input_caret_y < input_vertical_offset) {
            input_vertical_offset = st->input_caret_y;
        } else if (st->input_caret_y + st->line_height > input_vertical_offset + available_height) {
            input_vertical_offset = st->input_caret_y + st->line_height - available_height;
        }
        if (input_vertical_offset < 0.0f) input_vertical_offset = 0.0f;
        d->clip.childOffset.y = -input_vertical_offset;
    }
    float available_width = focused_input_viewport_width - st->pad_left - st->pad_right - st->lead - 4.0f;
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

// Una línea de un <textarea>: su propio texto, con la parte de la selección
// y el cursor que le toca. Las posiciones son del texto entero.
static bool emit_textarea_line(const MarkupNode *node, const char *line, size_t length, size_t offset,
                               Clay_Color color, uint16_t font_size, bool focused,
                               char *error, size_t error_size) {
    static const char blank[] = " ";   // una línea vacía también ocupa su alto
    TramaTextRenderState *state = next_text_state(error, error_size);
    if (!state) return false;
    bool caret = focused && input_selection_caret >= offset && input_selection_caret <= offset + length;
    const char *chars = length ? line : blank;
    *state = (TramaTextRenderState){
        .node = node,
        .source_text = chars,
        .source_length = length,
        .source_offset = offset,
        .selection_start = focused ? selection_low() : 0,
        .selection_end = focused ? selection_high() : 0,
        .font_size = font_size,
        .font_id = text_font_id,
        .selectable = true,
        .input = true,
        .caret = caret,
        .caret_offset = caret ? input_selection_caret - offset : 0,
    };
    Clay_String text = { .isStaticallyAllocated = false, .length = (int32_t)(length ? length : 1), .chars = chars };
    Clay__OpenTextElement(text, (Clay_TextElementConfig){
        .userData = state,
        .textColor = color,
        .fontSize = font_size,
        .fontId = text_font_id,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    });
    return true;
}

static bool emit_textarea_lines(const MarkupNode *node, const char *value, Clay_Color color,
                                uint16_t font_size, bool focused, char *error, size_t error_size) {
    size_t length = strlen(value);
    for (size_t start = 0; start <= length;) {
        const char *newline = memchr(value + start, '\n', length - start);
        size_t end = newline ? (size_t)(newline - value) : length;
        if (!emit_textarea_line(node, value + start, end - start, start, color, font_size, focused,
                                error, error_size)) {
            return false;
        }
        start = end + 1;
    }
    return true;
}

// Una pieza de un control: sin contenido ni eventos propios.
static void emit_piece(Clay_SizingAxis width, float height, Clay_Color color, Clay_Color border, float radius) {
    Clay_ElementDeclaration d = { 0 };
    d.layout.sizing = (Clay_Sizing){ width, CLAY_SIZING_FIXED(height) };
    d.backgroundColor = faded(color, inherited_opacity());
    d.cornerRadius = uniform_radius(radius);
    if (border.a > 0.0f) {
        d.border.color = faded(border, inherited_opacity());
        d.border.width = (Clay_BorderWidth){ 1, 1, 1, 1, 0 };
    }
    Clay__OpenElement();
    Clay__ConfigureOpenElement(d);
    Clay__CloseElement();
}

// La marca de una casilla: puntos seguidos, como un <canvas> (no depende de
// que la fuente tenga ✓). Se queda en su sitio hasta que se dibuja.
#define CHECK_POINTS 24
typedef struct { TramaCanvasDraw draw; TramaPoint points[CHECK_POINTS]; } CheckDraw;
static FrameDraws check_draws = { .item_size = sizeof(CheckDraw) };

static bool emit_check_mark(const ElementStyle *st, char *error, size_t error_size) {
    if (!st->checked) return true;
    CheckDraw *check = frame_draws_add(&check_draws);
    if (!check) {
        snprintf(error, error_size, "out of memory for the checkbox");
        return false;
    }
    const TramaTheme *theme = trama_theme_get();
    Clay_Color color = theme->button_text;   // la que más contraste, como en un botón
    if (trama_color_contrast(theme->text, st->background) > trama_color_contrast(color, st->background)) {
        color = theme->text;
    }
    uint32_t rgba = (uint32_t)color.r << 24 | (uint32_t)color.g << 16 | (uint32_t)color.b << 8 | 0xFFu;
    static const float corners[3][2] = { { 0.26f, 0.53f }, { 0.43f, 0.70f }, { 0.75f, 0.33f } };
    float side = fminf(st->width, st->height);
    float left = (st->width - side) / 2.0f, top = (st->height - side) / 2.0f;
    for (size_t i = 0; i < CHECK_POINTS; i++) {
        size_t leg = i < CHECK_POINTS / 3 ? 0 : 1;   // el trazo largo lleva el doble
        float t = leg == 0 ? (float)i / (CHECK_POINTS / 3)
                           : (float)(i - CHECK_POINTS / 3) / (CHECK_POINTS - CHECK_POINTS / 3 - 1);
        const float *a = corners[leg], *b = corners[leg + 1];
        check->points[i] = (TramaPoint){
            left + (a[0] + (b[0] - a[0]) * t) * side, top + (a[1] + (b[1] - a[1]) * t) * side, side * 0.06f, rgba
        };
    }
    check->draw = (TramaCanvasDraw){ check->points, CHECK_POINTS, inherited_opacity() };
    Clay_ElementDeclaration d = { 0 };
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_FIXED(st->width), CLAY_SIZING_FIXED(st->height) };
    d.custom.customData = &check->draw;
    Clay__OpenElement();
    Clay__ConfigureOpenElement(d);
    Clay__CloseElement();
    return true;
}

// La pista (lo recorrido y lo que falta) con el mando entre las dos. Los dos
// trozos suman el ancho sin el mando: build_declaration se lo quita por la
// derecha, y el mando lo vuelve a ocupar.
static void emit_range_content(const MarkupNode *node, const TramaScope *scope, const ElementStyle *st) {
    TramaInputSpec spec = trama_input_spec(node);
    const char *value = trama_scope_get(scope, markup_get_attribute(node, "bind"));
    float fraction = (float)trama_input_fraction(&spec, value ? value : "");
    Clay_Color none = { 0, 0, 0, 0 };
    float thumb = fminf(RANGE_THUMB, st->height), track = fminf(RANGE_TRACK, st->height);
    emit_piece(CLAY_SIZING_PERCENT(fraction), track, st->text_color, none, track / 2.0f);
    emit_piece(CLAY_SIZING_FIXED(RANGE_THUMB), thumb, st->text_color, none, thumb / 2.0f);
    emit_piece(CLAY_SIZING_PERCENT(1.0f - fraction), track, trama_theme_get()->input_border, none, track / 2.0f);
}

static bool emit_input_content(const MarkupNode *node, TramaScope *scope, const ElementStyle *st,
                               bool hovered, char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    Clay_Color text_color = st->text_color;
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = trama_scope_get(scope, binding);
    bool multiline = strcmp(node->name, "textarea") == 0;
    TramaInputSpec spec = multiline ? (TramaInputSpec){ 0 } : trama_input_spec(node);
    if (hovered && frame_events->mouse_clicked) {
        // El sitio exacto del clic lo pone trama_ui_end_frame (ya con el texto colocado).
        focus_input(node, scope, value, false);
        input_dragging = true;
    }
    bool focused = input_has_focus(node, scope);
    if (focused) {
        // El nodo cambia si el documento se reconstruye: el foco va por bind.
        focused_input_node = node;
        focused_input_multiline = multiline;
        focused_input_font_size = st->font_size;
        focused_input_font_id = text_font_id;
        focused_input_spec = spec;
        focused_input_spec.min_text = focused_input_spec.max_text = NULL;
        value = focused_text(scope);
    }
    if (spec.type == TRAMA_INPUT_TYPE_COLOR) {
        Clay_Color sample = { 0, 0, 0, 0 };
        if (value[0] && trama_input_valid(&spec, value)) (void)trama_parse_color(value, &sample);
        emit_piece(CLAY_SIZING_FIXED(COLOR_SWATCH), COLOR_SWATCH, sample, theme->input_border, 4.0f);
    }
    const char *colors = multiline && value[0] ? textarea_colors(node, scope) : NULL;
    if (colors) {
        text_color = faded(trama_color_readable(text_color, backdrop()), inherited_opacity());
        ColoredEmit e = colored_emit_new(node, text_color, st->font_size, true, error, error_size);
        e.focused = focused;
        // Las líneas que se ven (y dos más por cada lado): el alto del campo
        // es el del frame anterior (el primero, uno grande).
        float top = focused ? input_vertical_offset : 0.0f;
        float height = focused ? focused_input_viewport_height : 0.0f;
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
    if (multiline && value[0]) {
        text_color = faded(trama_color_readable(text_color, backdrop()), inherited_opacity());
        return emit_textarea_lines(node, value, text_color, st->font_size, focused, error, error_size);
    }
    bool has_value = value[0] != '\0';
    size_t lo = selection_low();
    size_t hi = selection_high();
    size_t selection_start = focused && has_value ? lo : 0;
    size_t selection_end = focused && has_value ? hi : 0;
    size_t caret = has_value ? input_selection_caret : 0;
    if (has_value && spec.type == TRAMA_INPUT_TYPE_PASSWORD) {
        selection_start = trama_input_mask_offset(value, selection_start);
        selection_end = trama_input_mask_offset(value, selection_end);
        caret = trama_input_mask_offset(value, caret);
        value = trama_input_mask(value);
    }
    if (!has_value && markup_get_attribute(node, "placeholder")) {
        value = markup_get_attribute(node, "placeholder");
        if (!ui_style_color(node, "placeholder-color", theme->input_placeholder, &text_color)) {
            text_color = theme->input_placeholder;
        }
    }
    text_color = faded(trama_color_readable(text_color, backdrop()), inherited_opacity());
    return emit_plain_text(value, node, text_color, st->font_size,
                           selection_start, selection_end, focused, caret, true, error, error_size);
}

static bool emit_button_content(const MarkupNode *node, Clay_Color text_color, char *error, size_t error_size) {
    float size_value;
    if (!ui_style_number(node, "size", trama_theme_get()->button_text_size, &size_value) || size_value < 1.0f) {
        snprintf(error, error_size, "invalid <button> size (line %u)", node->line);
        return false;
    }
    uint16_t size = (uint16_t)size_value;
    text_color = faded(trama_color_readable(text_color, backdrop()), inherited_opacity());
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
    TramaBytecode program = { 0 };
    bool ok = trama_bytecode_compile_at_width(view->active_page->document.root, &program,
                                              responsive_viewport_width, error, error_size) &&
              execute_layout_bytecode(&program, trama_page_scope(view->active_page), error, error_size);
    trama_bytecode_free(&program);
    return ok;
}

// Clics sobre el elemento: foco y el video (pausa/reanuda).
static void handle_element_click(const MarkupNode *node, const ElementKind *k, bool hovered) {
    (void)node;
    if (!hovered || !frame_events->mouse_clicked) return;
    if (!k->input) clear_focus_and_selection();
}

static void toggle_video_on_click(const MarkupNode *node, bool hovered) {
    if (!hovered || !frame_events->mouse_clicked) return;
    // Con controls (por defecto) un clic pausa o reanuda el video.
    const TramaImageResource *video = node->render_data;
    if (video && trama_video_has_controls(video->video)) trama_video_toggle(video->video);
}

// ¿Cambia `name` en algún estado (hover:, active:, focus:, dragging: o drop:)?
static bool has_state_value(const MarkupNode *node, const Motion *m, const char *name) {
    if (!m->has_states) return false;
    for (int s = MARKUP_STATE_HOVER; s <= MARKUP_STATE_LAST; s++) {
        if (markup_get_state_attribute(node, (MarkupState)s, name)) return true;
    }
    return false;
}

// Borde con el estado: el de hover:/active:/focus: si lo hay. Un campo con
// el foco usa el suyo (focus:, o active: si se pulsa) y si no el del tema,
// input_border_focused y 2 px (salvo que border-width diga otro: border-0
// lo quita también con el foco). Un borde que solo aparece en un estado
// parte de transparente (así se ve la transición).
static void apply_border(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d,
                         const Motion *m) {
    const TramaTheme *theme = trama_theme_get();
    bool bordered = d->border.width.left > 0;
    bool color_changes = has_state_value(node, m, "border");
    bool width_changes = has_state_value(node, m, "border-width");
    bool field_focus = (k->input || k->pressable) && m->focused;
    if (!bordered && !color_changes && !width_changes && !field_focus) return;

    Clay_Color base = bordered ? d->border.color
        : color_changes ? (Clay_Color){ 0, 0, 0, 0 }
        : (k->input ? theme->input_border : theme->border);
    // Sin borde y con un color solo en un estado: 1 px (transparente fuera
    // de él), salvo que border-width diga otro grosor (border-0).
    float width = bordered ? d->border.width.left
        : (color_changes && !ui_style_attribute(node, "border-width") ? 1.0f : 0.0f);
    const char *color_text, *width_text;
    Clay_Color target = base;
    if (field_focus) {
        MarkupState pointer = m->state == MARKUP_STATE_ACTIVE ? MARKUP_STATE_ACTIVE : MARKUP_STATE_NONE;
        color_text = markup_get_attribute_in_state(node, "border", pointer, true);
        width_text = markup_get_attribute_in_state(node, "border-width", pointer, true);
    }
    // Un botón es del color del foco (primary): un borde dentro no se vería.
    // Lo que se pulsa lleva un anillo por fuera, que se lee sobre lo que
    // tiene detrás, salvo que focus:border-* diga otra cosa; focus:ring-* lo
    // cambia (y se lo pone a un campo). Va con la orden del borde: si el
    // elemento no tiene, uno transparente.
    const char *ring_color = m->focused ? markup_get_state_attribute(node, MARKUP_STATE_FOCUS, "ring") : NULL;
    const char *ring_width = m->focused ? markup_get_state_attribute(node, MARKUP_STATE_FOCUS, "ring-width") : NULL;
    bool own_border = markup_get_state_attribute(node, MARKUP_STATE_FOCUS, "border") ||
        markup_get_state_attribute(node, MARKUP_STATE_FOCUS, "border-width");
    if (field_focus && (ring_color || ring_width || (k->pressable && !own_border))) {
        focus_ring.width = ring_width ? strtof(ring_width, NULL) : 2.0f;
        focus_ring.gap = backdrop();
        focus_ring.color = trama_color_readable(theme->input_border_focused, backdrop());
        if (ring_color) (void)trama_parse_color(ring_color, &focus_ring.color);
        focus_ring.id = focus_ring.width >= 1.0f ? Clay_GetOpenElementId() : 0;
    }
    if (field_focus && k->pressable && !own_border) {
        field_focus = false;
        if (!bordered) {
            base = target = (Clay_Color){ 0, 0, 0, 0 };
            width = 1.0f;
        }
    }
    if (field_focus) {
        if (!color_text) target = k->input && edit_rejected ? theme->danger : theme->input_border_focused;
        if (!width_text && !ui_style_attribute(node, "border-width")) width = 2.0f;
    } else {
        color_text = motion_state_value(node, m, "border");
        width_text = motion_state_value(node, m, "border-width");
    }
    if (color_text && !trama_parse_color(color_text, &target)) target = base;
    if (width_text) {
        char *end = NULL;
        float parsed = strtof(width_text, &end);
        if (end != width_text && !*end && parsed >= 0.0f && parsed <= 1024.0f) width = parsed;
    }
    if (m->transition.properties) {
        target = trama_animation_color(m->key, TRAMA_ANIMATED_BORDER, &m->transition, target);
    }
    uint16_t w = (uint16_t)width;
    d->border.color = target;
    if (focus_ring.id && focus_ring.id == Clay_GetOpenElementId() && w == 0) {   // border-0
        w = 1;
        d->border.color = (Clay_Color){ 0, 0, 0, 0 };
    }
    d->border.width = (Clay_BorderWidth){ w, w, w, w, 0 };
}

// Las transformaciones de este fotograma (por id de Clay): el renderer las
// pide con trama_ui_transform al dibujar.
typedef struct {
    uint32_t id;
    TramaTransform transform;
} TransformDraw;
static FrameDraws transform_draws = { .item_size = sizeof(TransformDraw) };
// Los que tienen exit= en este frame (el renderer guarda su dibujo).
typedef struct {
    uint32_t id;
    TramaPresence presence;
    TramaTransition transition;
} ExitDraw;
static FrameDraws exit_draws = { .item_size = sizeof(ExitDraw) };

bool trama_ui_transform(uint32_t element_id, TramaTransform *transform) {
    for (size_t i = 0; i < transform_draws.count; i++) {
        const TransformDraw *draw = frame_draws_at(&transform_draws, i);
        if (draw->id == element_id) {
            *transform = draw->transform;
            return true;
        }
    }
    return false;
}

static bool transform_is_identity(const TramaTransform *t) {
    return t->x == 0.0f && t->y == 0.0f && t->scale == 1.0f && t->rotate == 0.0f &&
           t->rel_x == 0.0f && t->rel_y == 0.0f;
}

// translate-x/y, scale y rotate (o los de su estado), en transición, con
// la animación animate= encima. Devuelve la opacidad de la animación. Si
// queda algo, el elemento abierto se apunta en transform_draws y lleva un
// overlayColor casi transparente: así Clay rodea todo lo suyo con
// OVERLAY_COLOR_START/END (el renderer no pinta el color).
static float apply_transform(const MarkupNode *node, Clay_ElementDeclaration *d, const Motion *m) {
    static const char *const names[] = { "translate-x", "translate-y", "scale", "rotate" };
    TramaTransform transform = TRAMA_TRANSFORM_IDENTITY;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *value = motion_state_value(node, m, names[i]);
        if (!value || !ui_style_transform_value(names[i], value, &transform)) {
            (void)ui_style_transform_value(names[i], ui_style_attribute(node, names[i]), &transform);
        }
    }
    if (m->transition.properties & TRAMA_TRANSITION_TRANSFORM) {
        transform = trama_animation_transform(m->key, &m->transition, transform);
    }
    float opacity = 1.0f;
    TramaKeyframes keyframes = TRAMA_KEYFRAMES_NONE;
    if (trama_keyframes_parse(ui_style_attribute(node, "animate"), &keyframes) &&
        keyframes != TRAMA_KEYFRAMES_NONE) {
        // duration-* y delay-* también valen para la animación.
        float duration = 0.0f, delay = 0.0f;
        if (!ui_style_number(node, "duration", 0.0f, &duration)) duration = 0.0f;
        if (!ui_style_number(node, "delay", 0.0f, &delay)) delay = 0.0f;
        trama_animation_set_replaying(m->replay);
        trama_animation_keyframes(m->key, keyframes, duration / 1000.0f, delay / 1000.0f, &transform, &opacity);
        trama_animation_set_replaying(false);
    }
    // enter=: llega desde oculto la primera vez que se dibuja.
    TramaPresence presence = TRAMA_PRESENCE_NONE;
    if (trama_presence_parse(ui_style_attribute(node, "enter"), &presence) && presence != TRAMA_PRESENCE_NONE) {
        TramaTransition timing = trama_presence_transition(&m->transition, false);
        trama_animation_set_replaying(m->replay);
        trama_animation_enter(m->key, presence, &timing, &transform, &opacity);
        trama_animation_set_replaying(false);
    }
    transform.x += m->drag_x;   // arrastrado (lo que no es flotante)
    transform.y += m->drag_y;
    // exit=: el renderer guarda lo que se dibuja de él para la salida.
    ExitDraw *exits = trama_presence_parse(ui_style_attribute(node, "exit"), &presence) &&
                      presence != TRAMA_PRESENCE_NONE ? frame_draws_add(&exit_draws) : NULL;
    if (exits) {
        *exits = (ExitDraw){
            .id = Clay_GetOpenElementId(), .presence = presence,
            .transition = trama_presence_transition(&m->transition, true),
        };
    }
    TransformDraw *moved = transform_is_identity(&transform) ? NULL : frame_draws_add(&transform_draws);
    if (moved) {
        *moved = (TransformDraw){
            .id = Clay_GetOpenElementId(), .transform = transform,
        };
        d->overlayColor = (Clay_Color){ 0, 0, 0, 0.001f };
    } else if (exits || m->lifted) {
        // Una capa: para guardarlo (exit=) o para dibujarlo levantado.
        d->overlayColor = (Clay_Color){ 0, 0, 0, 0.001f };
    }
    return opacity;
}

bool trama_ui_exit(uint32_t element_id, TramaPresence *presence, TramaTransition *transition) {
    for (size_t i = 0; i < exit_draws.count; i++) {
        const ExitDraw *draw = frame_draws_at(&exit_draws, i);
        if (draw->id == element_id) {
            *presence = draw->presence;
            *transition = draw->transition;
            return true;
        }
    }
    return false;
}

// Las sombras de este frame: el renderer las lee hasta que se dibuja.
static FrameDraws shadow_draws = { .item_size = sizeof(TramaShadowDraw) };

static void free_frame_draws(void) {
    frame_draws_free(&canvas_draws);
    frame_draws_free(&check_draws);
    frame_draws_free(&transform_draws);
    frame_draws_free(&exit_draws);
    frame_draws_free(&shadow_draws);
}

// shadow="md" (o la de su estado) con su color: va en el userData del fondo.
static void apply_shadow(const MarkupNode *node, Clay_ElementDeclaration *d, const Motion *m, float opacity) {
    const char *name = motion_state_value(node, m, "shadow");
    if (!name) name = ui_style_attribute(node, "shadow");
    TramaShadow shadow;
    if (!name || !trama_shadow_preset(name, &shadow) || shadow.alpha <= 0.0f) {
        return;
    }
    const char *color = motion_state_value(node, m, "shadow-color");
    if (!color) color = ui_style_attribute(node, "shadow-color");
    TramaShadowDraw *draw = frame_draws_add(&shadow_draws);
    if (!draw) return;
    *draw = (TramaShadowDraw){
        .offset_y = shadow.offset_y, .blur = shadow.blur, .spread = shadow.spread,
        .color = faded(trama_shadow_color(&shadow, color), opacity),
    };
    d->userData = draw;
    // Clay solo da el fondo (y con él el userData) si tiene algo de color;
    // el renderer no pinta un alfa tan pequeño.
    if (d->backgroundColor.a <= 0.0f) d->backgroundColor.a = 0.01f;
}

// Ya se sabe si el puntero está encima: colores del estado (hover:/active:/
// focus:, o los del tema en un botón), borde, sombra, opacidad y
// transiciones. Cambia la declaración; quien llama configura el elemento
// después, una sola vez (configurar dos veces un elemento que recorta apila
// su recorte dos veces en Clay, y lo que viene detrás deja de recibir el
// puntero). Devuelve la opacidad efectiva.
static float apply_motion(const MarkupNode *node, const ElementKind *k, ElementStyle *st,
                          Clay_ElementDeclaration *d, Motion *m, bool hovered) {
    motion_set_pointer(m, hovered);
    const char *fill = k->rect || k->separator ? "color" : "background";
    Clay_Color background = d->backgroundColor;
    if (k->button && hovered && !motion_state_value(node, m, "background")) {
        const TramaTheme *theme = trama_theme_get();
        bool custom_background = ui_style_attribute(node, "background") != NULL;
        background = custom_background
            ? trama_color_adjust(st->background, frame_events->mouse_down ? -0.16f : 0.12f)
            : (frame_events->mouse_down ? theme->button_pressed : theme->button_hover);
    }
    background = motion_color(node, m, fill, TRAMA_ANIMATED_BACKGROUND, background);
    if (k->button || k->input || k->control || k->text) {
        st->text_color = motion_color(node, m, "color", TRAMA_ANIMATED_COLOR, st->text_color);
    }
    apply_border(node, k, d, m);
    float opacity = motion_opacity(node, m, apply_transform(node, d, m));
    d->backgroundColor = faded(background, opacity);
    d->border.color = faded(d->border.color, opacity);
    if (m->focused) focus_ring.color = faded(focus_ring.color, opacity);
    if (!k->image && !k->spacer && !k->separator) apply_shadow(node, d, m, opacity);
    if (k->image && opacity < 1.0f) {
        // En <image> y <video> el fondo es el tinte: blanco con alfa = opacidad (render_image_command).
        d->backgroundColor = (Clay_Color){ 255, 255, 255, 255.0f * opacity };
    }
    if (k->canvas && d->custom.customData) ((TramaCanvasDraw *)d->custom.customData)->opacity = opacity;
    return opacity;
}

// El cursor del ratón: el de cursor=, o el de lo que hay debajo (la mano en
// lo que se pulsa). Se construye de fuera adentro: gana lo más interior.
static void note_cursor(const MarkupNode *node, const ElementKind *k, const Motion *m, bool hovered) {
    if (!hovered || (frame_cursor >= TRAMA_CURSOR_RESIZE_NWSE && frame_cursor <= TRAMA_CURSOR_RESIZE_NS)) return;
    const char *value = ui_style_attribute(node, "cursor");
    if (value && ui_style_cursor(value, &frame_cursor)) return;
    if (m->disabled) frame_cursor = TRAMA_CURSOR_NOT_ALLOWED;
    else if (k->input || (k->text && ui_style_enabled(node, "selectable"))) frame_cursor = TRAMA_CURSOR_TEXT;
    else if (k->button || k->control || markup_get_attribute(node, "onClick")) frame_cursor = TRAMA_CURSOR_POINTER;
}

bool trama_ui_focus_ring(TramaFocusRing *ring) {
    if (!focus_ring.id) return false;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = focus_ring.id });
    if (!element.found) return false;
    *ring = (TramaFocusRing){ focus_ring.id, element.boundingBox, focus_ring.color, focus_ring.gap, focus_ring.width };
    return true;
}

// ---------------------------------------------------------------- modal

// Un contenedor modal ya abierto (con su OpenFrame): lo de dentro es suyo. Si
// se dibujan varios, manda el de más arriba. Escape, en ese: onClose.
static bool open_modal(const MarkupNode *node, const Motion *m, TramaScope *scope, char *error, size_t error_size) {
    if (!ui_style_enabled(node, "modal")) return true;
    if (backdrop_depth <= BACKDROP_MAX) top_frame()->modal = m->key;
    if (!frame_modal || m->z >= frame_modal_z) {
        frame_modal = m->key;
        frame_modal_z = m->z;
    }
    for (size_t i = 0; i < modal_count; i++) {
        if (modals[i].key == m->key) modals[i].drawn = true;
    }
    bool active = modal_count && modals[modal_count - 1].key == m->key;
    return !active || !frame_events->key_typed || strcmp(frame_events->key_name, "Escape") != 0 ||
           dispatch_markup_event(node, "onClose", scope, error, error_size);
}

// Con el fotograma construido: los modales que se abrieron y se cerraron, y a
// dónde va el foco en el siguiente. Al abrir uno con el ratón (sin foco) no
// se le da a nada: el tabulador empezará por el primero de dentro.
static void update_modals(void) {
    uint64_t origin = 0;
    bool closed = false;
    for (size_t i = modal_count; i-- > 0;) {
        if (modals[i].drawn) continue;
        if (i + 1 == modal_count) {
            origin = modals[i].origin;
            closed = true;
        } else {
            modals[i + 1].origin = modals[i].origin;   // el de encima vuelve a donde volvería este
        }
        memmove(modals + i, modals + i + 1, (--modal_count - i) * sizeof *modals);
    }
    bool known = !frame_modal;
    for (size_t i = 0; i < modal_count && !known; i++) known = modals[i].key == frame_modal;
    if (!known && modal_count < MODAL_MAX) {
        for (size_t i = 0; i < focusable_count && !closed; i++) {
            if (focusables[i].focused) origin = focusables[i].key;
        }
        modals[modal_count].key = frame_modal;
        modals[modal_count++].origin = origin;
        focus_next = origin ? next_focusable(false) : 0;
        focus_moves = true;
    } else if (closed) {
        focus_next = origin;
        focus_moves = true;
    }
    if (focus_moves) trama_animation_keep_running();   // que haya un fotograma más
}

// El elemento abierto recibe el foco: se apunta en qué <scroll> está.
static void note_reveal(void) {
    reveal.id = Clay_GetOpenElementId();
    reveal.count = 0;
    size_t depth = backdrop_depth < BACKDROP_MAX ? backdrop_depth : BACKDROP_MAX;
    for (size_t i = 0; i < depth; i++) {
        for (size_t j = 0; j < scroll_container_count; j++) {
            if (scroll_container_ids[j].id != open_frames[i].clay_id) continue;
            if (reveal.count == REVEAL_MAX_SCROLLS) {   // muchos: los más interiores
                memmove(reveal.scrolls, reveal.scrolls + 1, --reveal.count * sizeof *reveal.scrolls);
            }
            reveal.scrolls[reveal.count++] = open_frames[i].clay_id;
            break;
        }
    }
}

// Tras el layout: mueve cada <scroll> lo justo, de dentro afuera. Se ve en el
// fotograma siguiente (el desplazamiento se lee al construirlo).
static void reveal_focus(void) {
    if (!reveal.id) return;
    const float margin = 8.0f;   // que se vea también el anillo
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = reveal.id });
    reveal.id = 0;
    if (!element.found) return;
    float top = element.boundingBox.y - margin;
    float bottom = element.boundingBox.y + element.boundingBox.height + margin;
    for (size_t i = reveal.count; i-- > 0;) {
        Clay_ElementId id = { .id = reveal.scrolls[i] };
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(id);
        Clay_ElementData view = Clay_GetElementData(id);
        if (!scroll.found || !scroll.scrollPosition || !view.found) continue;
        float view_top = view.boundingBox.y, view_bottom = view_top + view.boundingBox.height;
        float shift = 0.0f;
        if (bottom > view_bottom) shift = view_bottom - bottom;
        if (top + shift < view_top) shift = view_top - top;   // no cabe: se ve el principio
        float limit = fmaxf(0.0f, scroll.contentDimensions.height - scroll.scrollContainerDimensions.height);
        float before = scroll.scrollPosition->y;
        scroll.scrollPosition->y = fminf(0.0f, fmaxf(-limit, before + shift));
        shift = scroll.scrollPosition->y - before;
        if (shift != 0.0f) trama_animation_keep_running();
        top += shift;
        bottom += shift;
    }
}

// El foco de un campo o un botón: el que pide el tabulador y el que tiene.
static void update_focus(const MarkupNode *node, const ElementKind *k, TramaScope *scope, Motion *m) {
    if (m->disabled) {
        if (k->input && input_has_focus(node, scope)) clear_input_focus();
        if (focused_button == m->key) focused_button = 0;
        return;
    }
    if (focus_request == m->key) {
        focus_request = 0;
        note_reveal();
        if (k->pressable) focused_button = m->key;
        else focus_input(node, scope, trama_scope_get(scope, markup_get_attribute(node, "bind")), true);
    }
    m->focused = k->pressable ? focused_button == m->key : input_has_focus(node, scope);
    if (k->control && m->focused) focused_control = m->key;
    note_focusable(m->key, top_frame()->modal, m->focused);
}

// onChange (el campo cambió), onSubmit (Intro en un <input>) y el botón (o
// lo que tenga onClick) con el foco, que se pulsa con Intro o el espacio.
static bool dispatch_focus_events(const MarkupNode *node, const ElementKind *k, const Motion *m, TramaScope *scope,
                                  char *error, size_t error_size) {
    if (!m->focused) return true;
    if (k->pressable) {
        bool pressed = frame_events->key_pressed &&
            (frame_events->newline || strcmp(frame_events->text_input, " ") == 0);
        return !pressed || dispatch_markup_event(node, "onClick", scope, error, error_size);
    }
    bool submitted = !k->textarea && frame_events->newline && frame_events->key_pressed;
    if (!input_changed && !submitted) return true;
    bool ok = true;
    if (input_changed) {
        input_changed = false;
        field_value = trama_scope_get(scope, focused_input);
        ok = dispatch_markup_event(node, "onChange", scope, error, error_size);
    }
    if (ok && submitted) {
        field_value = trama_scope_get(scope, focused_input);
        ok = dispatch_markup_event(node, "onSubmit", scope, error, error_size);
    }
    field_value = NULL;
    return ok;
}

// <input type="checkbox"> y <input type="range">: un clic, arrastrar o el
// teclado con el foco cambian la variable (y avisan con onChange).
static bool use_control(const MarkupNode *node, const ElementKind *k, const ElementStyle *st, const Motion *m,
                        TramaScope *scope, bool hovered, char *error, size_t error_size) {
    const TramaEventState *events = frame_events;
    const char *binding = markup_get_attribute(node, "bind");
    const char *stored = trama_scope_get(scope, binding);
    bool clicked = hovered && events->mouse_clicked;
    char text[TRAMA_INPUT_NUMBER_LENGTH];
    TramaValueKind kind = TRAMA_VALUE_NUMBER;
    if (!stored) return true;
    if (k->type == TRAMA_INPUT_TYPE_CHECKBOX) {
        bool pressed = m->focused && events->key_pressed &&
            (events->newline || strcmp(events->text_input, " ") == 0);
        if (!clicked && !pressed) return true;
        kind = TRAMA_VALUE_BOOL;
        snprintf(text, sizeof text, "%s", strcmp(stored, "true") == 0 ? "false" : "true");
    } else {
        TramaInputSpec spec = trama_input_spec(node);
        if (clicked) {
            dragged_range = m->key;
            focused_button = m->key;   // las flechas siguen donde lo dejó el ratón
        }
        double number;
        if (dragged_range == m->key) {
            // La caja del fotograma anterior: la de este aún no está colocada.
            Clay_ElementData box = Clay_GetElementData((Clay_ElementId){ .id = Clay_GetOpenElementId() });
            float length = box.boundingBox.width - st->pad_left - st->pad_right - RANGE_THUMB;
            float x = events->mouse_position.x - box.boundingBox.x - st->pad_left - RANGE_THUMB / 2.0f;
            if (!events->mouse_down) dragged_range = 0;
            if (!box.found || length <= 0.0f || !(clicked || events->mouse_down)) return true;
            number = trama_input_at_fraction(&spec, x / length);
        } else if (!m->focused) {
            return true;
        } else if (events->move_home || events->move_end) {
            number = events->move_home ? spec.min : spec.max;
        } else {
            bool up = events->move_right || events->move_up, down = events->move_left || events->move_down;
            if (up == down) return true;
            number = trama_input_step(&spec, stored, up);
        }
        trama_input_format(number, text, sizeof text);
    }
    if (strcmp(stored, text) == 0) return true;
    if (!trama_scope_set_as(scope, binding, text, kind, error, error_size)) return false;
    field_value = text;
    bool ok = dispatch_markup_event(node, "onChange", scope, error, error_size);
    field_value = NULL;
    return ok;
}

const char *trama_ui_field_value(void) { return field_value; }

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
    text_font_id = (uint16_t)((font && strcmp(font, "mono") == 0 ? TRAMA_FONT_MONO : 0) |
                              (ui_style_enabled(node, "bold") ? TRAMA_FONT_BOLD : 0));
    if (markup_get_attribute(node, "onkey")) {
        keys_wanted = true;
        if (top_frame()->modal) keys_modal = top_frame()->modal;
    }
    place_between(node);

    ElementKind k = element_kind(node->name);
    if (k.container != keep_open) {
        snprintf(error, error_size, "bytecode instruction not valid for <%s>", node->name);
        return false;
    }
    if (k.input && !k.textarea) {
        k.type = trama_input_spec(node).type;
        k.control = trama_input_is_control(k.type);
        k.input = !k.control;
    }
    k.pressable = is_pressable(node, &k);
    if (k.text) return emit_text_element(node, scope, error, error_size);

    ElementStyle st = default_style(&k);
    Clay_ElementDeclaration d;
    Motion motion;
    if (!read_element_style(node, &k, scope, &st, error, error_size) ||
        !build_declaration(node, &k, &st, scope, &d, error, error_size) ||
        !motion_begin(node, &motion, error, error_size)) {
        return false;
    }
    open_element(node, &k);
    motion.disabled = (k.input || k.button || k.control) && ui_style_enabled(node, "disabled");
    if (k.input || k.pressable) update_focus(node, &k, scope, &motion);
    if (k.input && motion.focused) keep_caret_visible(&st, &d);
    if (k.scroll) {
        d.clip = (Clay_ClipElementConfig){
            .horizontal = false, .vertical = true, .childOffset = Clay_GetScrollOffset()
        };
    }
    bool hovered = Clay_Hovered();
    note_cursor(node, &k, &motion, hovered);
    if (motion.disabled) hovered = false;   // ni hover:, ni eventos, ni foco
    apply_layer(node, &k, &d, &motion, hovered);
    float opacity = apply_motion(node, &k, &st, &d, &motion, hovered);
    Clay__ConfigureOpenElement(d);
    handle_element_click(node, &k, hovered);
    if (!(motion.disabled || dispatch_element_events(node, hovered, false, scope, error, error_size)) ||
        !dispatch_focus_events(node, &k, &motion, scope, error, error_size) ||
        !dispatch_drag_events(node, &motion, scope, error, error_size) ||
        (k.control && !motion.disabled &&
         !use_control(node, &k, &st, &motion, scope, hovered, error, error_size))) {
        Clay__CloseElement();
        return false;
    }
    if (k.video) toggle_video_on_click(node, hovered);

    // El contenido se dibuja sobre el fondo del elemento (un contenedor lo
    // deja puesto hasta su CLOSE_ELEMENT).
    backdrop_push(d.backgroundColor, opacity, motion.key, motion.replay);
    layer_frame(&motion);
    if (k.container && !open_modal(node, &motion, scope, error, error_size)) {
        backdrop_pop();
        Clay__CloseElement();
        return false;
    }
    if (k.container && ui_style_attribute(node, "justify")) {
        OpenFrame *frame = top_frame();
        frame->between = true;
        frame->between_row = d.layout.layoutDirection == CLAY_LEFT_TO_RIGHT;
        frame->between_gap = st.gap;
    }
    bool ok = true;
    if (k.input) ok = emit_input_content(node, scope, &st, hovered, error, error_size);
    else if (k.type == TRAMA_INPUT_TYPE_CHECKBOX) ok = emit_check_mark(&st, error, error_size);
    else if (k.type == TRAMA_INPUT_TYPE_RANGE) emit_range_content(node, scope, &st);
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
            Clay__CloseElement();
            backdrop_pop();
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
            backdrop_push((Clay_Color){ 0, 0, 0, 0 }, inherited_opacity(), next_element_key(NULL), top_frame()->replay);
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
    menu_target.found = false;
    text_render_state_count = 0;
    scroll_container_count = 0;
    canvas_draws.count = 0;
    check_draws.count = 0;
    shadow_draws.count = 0;
    transform_draws.count = 0;
    exit_draws.count = 0;
    focused_input_id_found = false;
    trama_animation_begin_frame();   // la hora de las transiciones de este fotograma
    frame_cursor = TRAMA_CURSOR_DEFAULT;
    resizing.released = false;
    responsive_viewport_width = width > 0 ? (unsigned)width : 0;
    responsive_viewport_height = height > 0 ? (unsigned)height : 0;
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
    dnd_frame_start();
    TramaScope *input_scope = focused_input_scope
        ? focused_input_scope
        : scope;
    input_changed = false;
    bool moved = focus_moves;   // se abrió o se cerró un modal (update_modals)
    if (moved) {
        clear_input_focus();
        focused_button = 0;
        focus_moves = false;
    }
    bool typing_tab = focused_input[0] && focused_input_multiline;
    if (!process_input_events(events, input_scope, error, error_size)) {
        return false;
    }
    focus_request = moved ? focus_next : 0;
    // El onkey de algo tapado por un modal no se queda con el tabulador.
    bool tab_free = !keys_wanted || (modal_count && keys_modal != modals[modal_count - 1].key);
    if (events->tab && !typing_tab && tab_free && !events->ctrl_down && !events->alt_down) {
        focus_request = next_focusable(events->shift_down);
        if (focus_request) {
            clear_input_focus();
            focused_button = 0;
        }
    }
    focusable_count = 0;
    focus_ring.id = 0;
    reveal.id = 0;
    keys_wanted = false;
    keys_modal = 0;
    frame_modal = 0;
    for (size_t i = 0; i < modal_count; i++) modals[i].drawn = false;
    if (events->select_all && selected_text_node && !focused_input[0]) {
        size_t content_length = copy_text_range(selected_text_node,
            selected_text_scope ? selected_text_scope : scope, 0, 0, NULL, 0);
        if (content_length == SIZE_MAX) {
            snprintf(error, error_size, "could not select the whole text");
            return false;
        }
        selection_anchor = 0;
        selection_caret = content_length;
        selection_dragging = false;
    }
    if (program->length == 0 || !program->code[0].node) {
        snprintf(error, error_size, "the layout program has no root");
        return false;
    }

    const MarkupNode *root = program->code[0].node;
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
    open_frames_reset();
    if (!execute_layout_bytecode(&responsive_program, scope, error, error_size)) return false;
    update_modals();
    return true;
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
        if (focused_input_spec.type == TRAMA_INPUT_TYPE_PASSWORD) return false;
        const char *value = focused_text(input_scope);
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
    const TramaScope *selection_scope = selected_text_scope
        ? selected_text_scope
        : scope;
    size_t start = selection_anchor < selection_caret ? selection_anchor : selection_caret;
    size_t end = selection_anchor > selection_caret ? selection_anchor : selection_caret;
    size_t content_length = copy_text_range(selected_text_node, selection_scope, 0, 0, NULL, 0);
    if (content_length == SIZE_MAX) {
        return false;
    }
    if (end > content_length) {
        end = content_length;
    }
    if (end <= start || end - start >= text_size) {
        return false;
    }
    copy_text_range(selected_text_node, selection_scope, start, end, text, text_size);
    // <text ansi>: la selección empieza en texto real; se copia sin
    // secuencias ni texto virtual.
    if (ui_style_enabled(selected_text_node, "ansi")) trama_ansi_strip(text);
    return true;
}

// Dónde queda el cursor del campo con foco: en una contraseña, los puntos no
// ocupan lo mismo que su texto.
static size_t field_cursor_index(const Clay_RenderCommand *hit) {
    size_t index = text_cursor_index(hit->userData, hit, frame_events->mouse_position.x);
    if (focused_input_spec.type != TRAMA_INPUT_TYPE_PASSWORD) return index;
    const char *value = trama_scope_get(focused_input_scope, focused_input);
    return value ? trama_input_unmask_offset(value, index) : 0;
}

Clay_RenderCommandArray trama_ui_end_frame(float delta_time) {
    Clay_RenderCommandArray commands = Clay_EndLayout(delta_time);
    if (frame_events) dnd_frame_end();
    reveal_focus();
    if (focused_input_id_found) {
        Clay_ElementData input = Clay_GetElementData(focused_input_id);
        if (input.found) {
            focused_input_viewport_width = input.boundingBox.width;
            focused_input_viewport_height = input.boundingBox.height;
        }
    }
    // Clic en el campo: el cursor va ahí. Arrastrar con el botón pulsado selecciona.
    bool dragging_input = input_dragging && !frame_events->mouse_clicked &&
        (frame_events->mouse_down || frame_events->mouse_released);
    if (dragging_input && focused_input_node && !focused_input_placeholder) {
        const Clay_RenderCommand *hit = find_text_command(
            commands,
            focused_input_node,
            frame_events->mouse_position,
            false
        );
        if (hit) {
            input_selection_caret = field_cursor_index(hit);
        }
    }
    if (frame_events->mouse_released || !frame_events->mouse_down) {
        input_dragging = frame_events->mouse_clicked && frame_events->mouse_down && input_dragging;
    }
    if (frame_events->mouse_clicked && focused_input_node) {
        const Clay_RenderCommand *hit = find_text_command(
            commands,
            focused_input_node,
            frame_events->mouse_position,
            false
        );
        if (hit) {
            input_selection_anchor = focused_input_placeholder
                ? 0
                : field_cursor_index(hit);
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
        TramaTextRenderState *state = text_state_at(i);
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
    Clay_ElementId hovered_scrolls[TRAMA_MAX_SCROLLS];
    size_t hovered_scroll_count = 0;
    Clay_ElementIdArray pointer_over_ids = Clay_GetPointerOverIds();
    for (int32_t i = 0; i < pointer_over_ids.length &&
         hovered_scroll_count < TRAMA_MAX_SCROLLS; i++) {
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

    TramaScrollbarInfo scrollbars[TRAMA_MAX_SCROLLS];
    size_t count = trama_ui_get_scrollbar_info(
        scrollbars,
        sizeof(scrollbars) / sizeof(scrollbars[0])
    );

    bool started_drag = false;
    if (events->mouse_clicked) {
        const TramaScrollbarInfo *hit = NULL;
        for (size_t i = 0; i < count; i++) {
            // Clay_PointerOver: la barra de algo tapado (un modal) o recortado no se coge.
            if (scrollbars[i].thumb.height > 0.0f &&
                point_inside_box(events->mouse_position, scrollbars[i].track) &&
                Clay_PointerOver(scrollbars[i].id)) {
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
