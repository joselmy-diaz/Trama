// Lo que comparten los archivos de ui*.c, que construyen la interfaz: los
// tipos, el estado y las funciones que se llaman de uno a otro. Interno de
// trama_ui (lo público, en ui.h).
#ifndef TRAMA_UI_INTERNAL_H
#define TRAMA_UI_INTERNAL_H

#include "input_type.h"
#include "ui.h"
#include "ui_style.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Nada de esto sale del plugin.
#pragma GCC visibility push(hidden)

// ============================================================================
// El estado. Hay una sola interfaz por proceso (como el contexto de Clay), así
// que cada asunto es una estructura con una sola instancia, definida en el
// archivo que la lleva (al lado de cada `extern`). Lo que solo usa un archivo
// (arrastrar, el programa de layout) está en él.
// ============================================================================

// El fotograma en curso (o el último): lo que entró y lo que se apunta de él.
typedef struct {
    const TramaEventState *events;
    unsigned width, height;             // la ventana
    const MarkupNode *hover_node;       // el último que recibió onhover
    TramaCursor cursor;                 // el cursor que pide
    int clicks;                         // el clic: 1, 2 (doble) o 3 (triple)
    // La etiqueta con `menu` más interior bajo el puntero (la del clic
    // derecho). Se copia: el documento puede rehacerse antes de que se abra
    // el menú.
    struct {
        bool found;
        char value[MARKUP_MAX_VALUE_LENGTH];
        char id[MARKUP_MAX_VALUE_LENGTH];
        TramaScope *scope;
    } menu;
} UiFrame;
extern UiFrame ui_frame;   // ui_frame.c

// Medir texto y los trozos dibujados en un fotograma (uno por texto o línea
// de <textarea>).
#define TRAMA_MAX_TEXT_RUNS 131072
// En bloques que se reservan al hacer falta (Clay guarda punteros a ellos
// durante el frame: no se pueden mover). Una ventana con poco texto usa uno.
#define TEXT_STATE_BLOCK 256
typedef struct {
    Clay_Dimensions (*measure)(Clay_StringSlice, Clay_TextElementConfig *, void *);
    void *measure_data;
    // La fuente de lo que se está emitiendo (font="mono": TRAMA_FONT_MONO, la
    // monoespaciada; el renderer la carga la primera vez que se usa). La ponen
    // emit_layout_element y quien mide fuera de él (cursor, selección).
    uint16_t font_id;
    size_t state_count;
    TramaTextRenderState *state_blocks[TRAMA_MAX_TEXT_RUNS / TEXT_STATE_BLOCK];
} UiText;
extern UiText ui_text;   // ui_text.c

// Un <text selectable> del fotograma.
typedef struct {
    uint64_t key, modal;                // su clave y el modal en el que está
    const MarkupNode *node;
    TramaScope *scope;
    uint32_t clay_id, scroll;           // scroll: el <scroll> en el que está (0: ninguno)
    bool hovered;
} SelectableText;
// Un sitio de un texto. Va por clave: vale aunque el documento se reconstruya,
// mientras lo que hay delante de él no cambie (`check`, su huella).
typedef struct { uint64_t key, check; size_t offset; } TextPoint;
// Lo seleccionado, que puede ir de un <text selectable> a otro.
typedef struct {
    bool active, was_active;            // was_active: al empezar el fotograma
    bool dragging;
    int clicks;                         // arrastrando: por letras, palabras o líneas
    TextPoint anchor, caret;
    TextPoint from, to;                 // lo que se cogió al pulsar
    SelectableText *texts;              // los del fotograma, en orden
    size_t count, capacity;
} UiSelection;
extern UiSelection ui_selection;   // ui_text_selection.c

// El campo con foco (<input> o <textarea>): cuál es y cómo se edita.
typedef struct {
    char bind[MARKUP_MAX_VALUE_LENGTH]; // su variable ("": ninguno tiene el foco)
    char element[MARKUP_MAX_VALUE_LENGTH];  // el id de su etiqueta ("": el foco va por bind)
    TramaScope *scope;
    const MarkupNode *node;
    Clay_ElementId id;
    bool id_found;                      // se dibujó en este fotograma
    TramaInputSpec spec;                // su type (sin min_text ni max_text: son del nodo)
    bool multiline;                     // es un <textarea>
    bool placeholder;                   // se ve su placeholder
    uint16_t font_size, font_id;
    float viewport_width, viewport_height;   // su caja en el fotograma anterior
    float scroll_x, scroll_y;           // lo desplazado para que se vea el cursor
    float wrap_width;                   // <textarea>: el ancho de sus líneas (0: no se parten)
    size_t anchor, caret;               // la selección y el cursor (en bytes)
    bool selecting;                     // se arrastra para seleccionar
    int clicks;                         // y cómo: por letras, palabras o líneas
    size_t from, to;                    // lo que se cogió al pulsar
    bool clicked_again;                 // se pulsa en el que ya tenía el foco: lo conserva
    size_t anchor_before;               // dónde empezaba su selección (Mayúsculas y clic)
    bool rejected;                      // lo último que se escribió no cabía
    bool changed;                       // cambió en este fotograma (onChange)
    const char *event_value;            // lo que ve onChange u onSubmit mientras se atiende
    // Lo escrito en un campo numérico cuando no es lo que guarda la variable
    // ("-", "3.", o fuera de min y max). Vale mientras la variable siga en
    // `stored`.
    struct {
        bool active;
        char text[TRAMA_INPUT_NUMBER_LENGTH], stored[TRAMA_INPUT_NUMBER_LENGTH];
    } draft;
} UiField;
extern UiField ui_field;   // ui_field.c

// El foco con el tabulador y los modales.
typedef struct {
    uint64_t key;
    uint64_t modal;   // el modal en el que está (0: ninguno)
    bool focused;
} Focusable;
#define REVEAL_MAX_SCROLLS 16
#define MODAL_MAX 8
typedef struct {
    // Los campos y botones del último fotograma, en orden, por su clave
    // (ui_next_element_key). El campo con foco lo dice ui_field; el botón, `button`.
    Focusable *items;
    size_t count, capacity;
    uint64_t button;
    uint64_t control;                   // el último control (casilla o range) con el foco
    uint64_t request;                   // el que lo recibe al dibujarse (0: ninguno)
    bool moves;                         // al empezar el siguiente fotograma, el foco pasa a `next`
    uint64_t next;                      // (0: a nada)
    bool keys_wanted;                   // hay un onkey: el tabulador es suyo (una terminal)
    uint64_t keys_modal;                // en qué modal está ese onkey
    // El anillo de lo que tiene el foco (trama_ui_focus_ring), por su id de Clay.
    struct { uint32_t id; Clay_Color color, gap; float width; } ring;
    // Lo que acaba de recibir el foco con el tabulador y los <scroll> en los que
    // está, de fuera adentro: tras el layout se desplazan hasta que se vea.
    struct { uint32_t id; uint32_t scrolls[REVEAL_MAX_SCROLLS]; size_t count; } reveal;
    // Los <column modal> que se dibujan, el de arriba el último: el tabulador no
    // sale de él. `origin` tenía el foco al abrirse y lo recupera al cerrarse.
    struct { uint64_t key, origin; bool drawn; } modals[MODAL_MAX];
    size_t modal_count;
    uint64_t frame_modal;               // el de más arriba en este fotograma
    int16_t frame_modal_z;
} UiFocus;
extern UiFocus ui_focus;   // ui_events.c

// Los <scroll> del fotograma y la barra que se arrastra.
typedef struct {
    Clay_ElementId ids[TRAMA_MAX_SCROLLS];
    size_t count;
    size_t drawn;                       // los del fotograma anterior (hasta que se construye este)
    Clay_ElementId bar_id;
    float bar_offset;
    bool bar_dragging;
} UiScroll;
extern UiScroll ui_scroll;   // ui_scroll.c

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
// min-w-0 y min-h-0 en algo que crece (ui_close_element): puede medir menos que lo de
// dentro y, si quien lo contiene no se ajusta a él, tampoco cuenta al repartir el sitio.
typedef enum { UI_FREE_NO, UI_FREE_MINIMUM, UI_FREE_ALL } UiFree;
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
    uint32_t scroll;       // el <scroll> en el que está (0: ninguno)
    uint64_t area;         // el <selection> en el que está (0: ninguno)
    // Su ancho y su alto no dependen de lo que tiene dentro (un número, o fill dentro de otro así).
    bool sized_width, sized_height;
    UiFree free_width, free_height;
} OpenFrame;
// Los que están abiertos, de fuera adentro.
typedef struct {
    OpenFrame frames[BACKDROP_MAX];
    size_t depth;                       // puede pasar de BACKDROP_MAX: los de más no se guardan
    OpenFrame root;
} UiTree;
extern UiTree ui_tree;   // ui_frame.c

// Lo que se apunta de un fotograma para el renderer, en bloques
// (ui_frame_draws_add): cada estructura, con su lista en UiDraws.
typedef struct {
    size_t item_size;
    size_t count;
    void **blocks;
    size_t block_count;
} FrameDraws;
// Las transformaciones de este fotograma (por id de Clay): el renderer las
// pide con trama_ui_transform al dibujar.
typedef struct {
    uint32_t id;
    TramaTransform transform;
} TransformDraw;
// Los que tienen exit= en este frame (el renderer guarda su dibujo).
typedef struct {
    uint32_t id;
    TramaPresence presence;
    TramaTransition transition;
} ExitDraw;
// La marca de una casilla: puntos seguidos, como un <canvas> (no depende de
// que la fuente tenga ✓). Se queda en su sitio hasta que se dibuja.
#define CHECK_POINTS 24
typedef struct { TramaCanvasDraw draw; TramaPoint points[CHECK_POINTS]; } CheckDraw;
typedef struct {
    FrameDraws canvas, checks, transforms, exits, shadows;
} UiDraws;
extern UiDraws ui_draws;   // ui_frame.c

// ============================================================================
// Un elemento del documento: tipo, estilo, declaración de Clay y contenido
// ============================================================================

typedef struct {
    bool text, button, input, textarea, grid, spacer, separator, row, rect;
    bool video, image, scroll, outlet, container, canvas, selection;
    bool pressable;   // se pulsa, también con el teclado (ui_is_pressable)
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

// hover:/active:, opacidad y transiciones de un elemento mientras se dibuja.
typedef struct {
    uint64_t key;
    bool replay;         // sus animate= y enter= empiezan de nuevo (y los de dentro)
    TramaTransition transition;
    MarkupState state;   // del puntero: NONE, HOVER o ACTIVE
    bool focused;        // un campo o un botón con el foco (focus:)
    bool disabled;       // no responde y se ve a media tinta (o como diga disabled:)
    bool has_states;     // ¿lleva algún hover:/active:/focus:?
    // Capa (ui_apply_layer): su zIndex, el drag que pasa a los hijos y lo que
    // se ha movido arrastrándolo (si no es flotante va como translate).
    int16_t z;
    uint64_t drag_owner;
    float drag_x, drag_y;
    // Arrastrar y soltar: levantado (dragging:, y dónde va su esquina),
    // zona con lo arrastrado encima (drop:).
    bool dragging, drop_over, lifted;
    float lift_x, lift_y;
    // En un <selection>: seleccionado (selected:), y si acaba de cambiar.
    bool selected, select_changed;
} Motion;

#define UI_CARET_ROOM 4.0f        // lo que se deja a la derecha de un campo para el cursor
#define COLOR_SWATCH 18.0f        // la muestra de <input type="color">
#define COLOR_SWATCH_GAP 8.0f
#define RANGE_THUMB 16.0f         // el mando de <input type="range">

// ============================================================================
// Las funciones, por archivo (qué hace cada una, donde está escrita)
// ============================================================================

// --- ui_frame.c: La pila de elementos abiertos, sus claves y lo que se apunta para el renderer.
void *ui_frame_draws_at(const FrameDraws *draws, size_t index);
void *ui_frame_draws_add(FrameDraws *draws);
OpenFrame *ui_top_frame(void);
Clay_Color ui_backdrop(void);
float ui_inherited_opacity(void);
void ui_backdrop_push(Clay_Color background, float opacity, uint64_t key, bool replay);
void ui_backdrop_pop(void);
UiFree ui_free_axis(const MarkupNode *node, const char *length, const Clay_ElementDeclaration *d);
void ui_frame_sizing(const MarkupNode *node, const Clay_ElementDeclaration *d);
void ui_open_frames_reset(void);
uint64_t ui_next_element_key(const MarkupNode *node);
bool ui_parent_box(uint32_t parent_id, Clay_BoundingBox *box);
void ui_layer_frame(const Motion *m);
void ui_clear_frame_draws(void);
void ui_free_frame_draws(void);

// --- ui_text.c: Medir texto, emitirlo, saber qué letra hay bajo el ratón y la selección.
TramaTextRenderState *ui_next_text_state(char *error, size_t error_size);
void ui_free_text_states(void);
TramaTextRenderState *ui_text_state_at(size_t index);
size_t ui_utf8_clamp_offset(const char *text, size_t length, size_t offset);
bool ui_emit_text_run(const char *text, const MarkupNode *node, size_t source_offset, Clay_Color color,
                      uint16_t font_size, bool underline, bool selectable, char *error, size_t error_size);
bool ui_emit_plain_text(const char *text, const MarkupNode *node, Clay_Color color, uint16_t font_size,
                        size_t selection_start, size_t selection_end, bool caret, size_t caret_offset, bool single_line,
                        char *error, size_t error_size);
size_t ui_copy_text_range(const MarkupNode *node, const TramaScope *scope, size_t start, size_t end, char *out,
                          size_t out_size);
size_t ui_utf8_next_offset(const char *text, size_t length, size_t offset);
size_t ui_utf8_previous_offset(const char *text, size_t offset);
float ui_measure_text_prefix(const char *text, size_t length, uint16_t font_size);
float ui_measure_line_height(uint16_t font_size);
size_t ui_text_cursor_index(const TramaTextRenderState *state, const Clay_RenderCommand *command, float pointer_x);
bool ui_point_in_box(Clay_BoundingBox box, Clay_Vector2 point);
float ui_distance_to_box(Clay_BoundingBox box, Clay_Vector2 point);
const Clay_RenderCommand *ui_find_text_command(Clay_RenderCommandArray commands, const MarkupNode *node,
                                               Clay_Vector2 point, bool require_hit);

// --- ui_text_selection.c: Lo que se selecciona con el ratón en los <text selectable>.
void ui_count_clicks(const TramaEventState *events);
void ui_text_span(const char *text, size_t length, size_t offset, int clicks, size_t *low, size_t *high);
void ui_selection_frame_start(void);
void ui_selection_note(const MarkupNode *node, TramaScope *scope, uint64_t key, bool hovered, size_t first_state);
void ui_selection_clear(void);
void ui_selection_free(void);
bool ui_selection_copy(char *text, size_t text_size);
void ui_selection_end_frame(Clay_RenderCommandArray commands);

// --- ui_colored.c: Texto con secuencias de la terminal (ansi.h).
void ui_measure_colored_field(const char *colors, const char *value, size_t caret, float wrap_width, ElementStyle *st);
const char *ui_textarea_colors(const MarkupNode *node, const TramaScope *scope);
bool ui_emit_ansi_text(const MarkupNode *node, const char *bound_value, Clay_Color color, uint16_t font_size,
                       bool selectable, char *error, size_t error_size);
bool ui_emit_colored_field(const MarkupNode *node, const char *colors, const char *value, Clay_Color color,
                           const ElementStyle *st, float wrap_width, bool focused, char *error, size_t error_size);

// --- ui_field.c: Editar el campo con foco: cursor, selección, lo que se escribe y se pega.
void ui_clear_input_focus(void);
size_t ui_selection_low(void);
size_t ui_selection_high(void);
const char *ui_focused_text(const TramaScope *scope);
bool ui_process_input_events(const TramaEventState *events, TramaScope *scope, char *error, size_t error_size);
const char *ui_input_text(const MarkupNode *node, const TramaScope *scope);
bool ui_input_has_focus(const MarkupNode *node, const TramaScope *scope);
void ui_focus_input(const MarkupNode *node, TramaScope *scope, const char *value, bool select_all);
void ui_clear_focus_and_selection(void);
void ui_keep_caret_visible(const ElementStyle *st, Clay_ElementDeclaration *d);
bool ui_field_copy(const TramaScope *scope, char *text, size_t text_size);
void ui_field_end_frame(Clay_RenderCommandArray commands);

// --- ui_wrap.c: Las líneas que se ven de un <textarea>.
typedef struct { const size_t *starts; size_t count; } UiLines;
bool ui_textarea_wraps(const MarkupNode *node);
UiLines ui_wrap_lines(const char *text, size_t length, float width, uint16_t font_size);
size_t ui_line_of(UiLines lines, size_t offset);
size_t ui_line_end(UiLines lines, const char *text, size_t length, size_t line);
size_t ui_line_last(UiLines lines, const char *text, size_t length, size_t line);
float ui_wrap_width(const MarkupNode *node, const ElementStyle *st);
void ui_wrap_frame_start(void);
void ui_wrap_frame_end(void);
void ui_wrap_free(void);

// --- clay_impl.c: Clay, y cerrar un elemento que puede medir menos que lo de dentro.
void ui_close_element(UiFree width, UiFree height);

// --- ui_input.c: <input> y <textarea>: su estilo, su contenido, y la casilla y el range.
bool ui_read_input_style(const MarkupNode *node, TramaScope *scope, ElementStyle *st, char *error, size_t error_size);
bool ui_read_control_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope, ElementStyle *st,
                           char *error, size_t error_size);
bool ui_emit_check_mark(const ElementStyle *st, char *error, size_t error_size);
void ui_emit_range_content(const MarkupNode *node, const TramaScope *scope, const ElementStyle *st);
bool ui_emit_input_content(const MarkupNode *node, TramaScope *scope, const ElementStyle *st, bool hovered, char *error,
                           size_t error_size);
bool ui_use_control(const MarkupNode *node, const ElementKind *k, const ElementStyle *st, const Motion *m,
                    TramaScope *scope, bool hovered, char *error, size_t error_size);

// --- ui_scroll.c: Los <scroll>.
uint32_t ui_scroll_at_pointer(void);
void ui_autoscroll(uint32_t scroll_id, float y);
void ui_scroll_note(const MarkupNode *node, uint32_t id);
bool ui_scroll_ended(uint32_t id);
void ui_scroll_frame_start(void);
void ui_scroll_frame_end(void);
void ui_scroll_reset(void);

// --- ui_select.c: <selection>: seleccionar elementos con un rectángulo.
void ui_select_reset(void);
void ui_select_free(void);
void ui_select_frame_start(void);
void ui_select_frame_end(void);
void ui_select_element(const MarkupNode *node, const ElementKind *k, Motion *m, bool hovered);
bool ui_dispatch_select_events(const MarkupNode *node, const Motion *m, TramaScope *scope, char *error,
                               size_t error_size);
void ui_select_draw(void);

// --- ui_events.c: Eventos del documento, foco, modales, menú y cursor del ratón.
void ui_modals_reset(void);
bool ui_dispatch_markup_event(const MarkupNode *node, const char *event_name, TramaScope *scope, char *error,
                              size_t error_size);
bool ui_dispatch_element_events(const MarkupNode *node, uint64_t key, bool hovered, bool text_event_order,
                                TramaScope *scope, char *error, size_t error_size);
void ui_mouse_frame_start(const TramaEventState *events);
void ui_mouse_reset(void);
bool ui_is_pressable(const MarkupNode *node, const ElementKind *k);
void ui_handle_element_click(const ElementKind *k, bool hovered);
void ui_toggle_video_on_click(const MarkupNode *node, bool hovered);
void ui_note_cursor(const MarkupNode *node, const ElementKind *k, const Motion *m, bool hovered);
bool ui_open_modal(const MarkupNode *node, const Motion *m, TramaScope *scope, char *error, size_t error_size);
void ui_note_onkey(const MarkupNode *node);
void ui_focus_frame_start(const TramaEventState *events, bool moved, bool typing_tab);
void ui_update_modals(void);
void ui_reveal_focus(void);
void ui_update_focus(const MarkupNode *node, const ElementKind *k, TramaScope *scope, Motion *m);
bool ui_dispatch_focus_events(const MarkupNode *node, const ElementKind *k, const Motion *m, TramaScope *scope,
                              char *error, size_t error_size);

// --- ui_motion.c: Estados (hover:...), transiciones, borde, transformaciones, sombra y opacidad.
bool ui_motion_begin(const MarkupNode *node, Motion *m, char *error, size_t error_size);
Clay_Color ui_faded(Clay_Color color, float opacity);
float ui_apply_motion(const MarkupNode *node, const ElementKind *k, ElementStyle *st, Clay_ElementDeclaration *d,
                      Motion *m, bool hovered);

// --- ui_layer.c: Encima de lo demás (position), movimiento del layout y recortar.
void ui_apply_layer(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d, Motion *m, bool hovered);

// --- ui_drag.c: Arrastrar (drag), arrastrar y soltar (draggable) y cambiar el tamaño (resize).
void ui_drag_reset(void);
void ui_drag_frame_start(void);
void ui_drag_frame_end(void);
bool ui_dispatch_drag_events(const MarkupNode *node, const Motion *m, TramaScope *scope, char *error,
                             size_t error_size);
void ui_apply_drag(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d, Motion *m, bool hovered);
Clay_TransitionProperty ui_drag_properties(const MarkupNode *node, const Motion *m);

// --- ui_element.c: Un elemento: tipo, estilo, tamaño y declaración de Clay; <text> y <button>.
ElementKind ui_element_kind(const char *name);
ElementStyle ui_default_style(const ElementKind *k);
bool ui_emit_text_element(const MarkupNode *node, TramaScope *scope, char *error, size_t error_size);
bool ui_read_element_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope, ElementStyle *st,
                           char *error, size_t error_size);
void ui_place_between(const MarkupNode *node);
Clay_CornerRadius ui_uniform_radius(float radius);
bool ui_build_declaration(const MarkupNode *node, const ElementKind *k, const ElementStyle *st, TramaScope *scope,
                          Clay_ElementDeclaration *d, char *error, size_t error_size);
void ui_open_element(const MarkupNode *node, const ElementKind *k);
bool ui_emit_button_content(const MarkupNode *node, Clay_Color text_color, char *error, size_t error_size);

#pragma GCC visibility pop

#endif
