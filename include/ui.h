#ifndef TRAMA_UI_H
#define TRAMA_UI_H

#include "clay.h"
#include "actions.h"
#include "animation.h"
#include "layout_bytecode.h"
#include "markup.h"
#include "text_render.h"
#include "trama_scope.h"

#include <stdbool.h>
#include <stddef.h>

// Lo más que se pega de una vez (Ctrl+V): un programa entero en un <textarea>.
#define TRAMA_PASTE_MAX_LENGTH 65536
// Zonas con desplazamiento a la vez en la ventana.
#define TRAMA_MAX_SCROLLS 512

// Un botón del ratón: si está pulsado, y dónde se pulsó y se soltó en este fotograma.
typedef struct {
    bool down, pressed, released;
    Clay_Vector2 pressed_at, released_at;
} TramaMouseButton;

typedef struct {
    bool mouse_pressed;
    bool mouse_released;
    bool mouse_clicked;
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
    bool move_up;
    bool move_down;
    bool newline;         // Enter (solo <textarea>)
    bool tab;             // Tab (solo <textarea>)
    bool shift_down;
    bool ctrl_down;
    bool alt_down;
    bool key_typed;       // una tecla bajó (también al mantenerla): onkey
    bool copy;
    bool cut;
    bool paste;
    bool mouse_down;
    bool mouse_shift;     // Mayúsculas, pulsada ahora (shift_down es la de la última tecla)
    bool right_pressed;   // el botón derecho: <selection>
    bool right_down;
    Clay_Vector2 mouse_position;
    Clay_Vector2 wheel_delta;
    char key_name[32];
    char text_input[TRAMA_CONTEXT_VALUE_LENGTH];
    char paste_text[TRAMA_PASTE_MAX_LENGTH];
    char input_error[128];
    // Para onmousedown, onmouseup y onmousemove: el izquierdo, el central y el
    // derecho. Del izquierdo mandan mouse_pressed, mouse_released y mouse_down;
    // aquí, el sitio exacto.
    TramaMouseButton buttons[3];
    bool mouse_moved;     // cambió de sitio desde el fotograma anterior
    bool mouse_ctrl;      // como mouse_shift
    bool mouse_alt;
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
// (selección de texto) pero conserva el foco del campo por bind.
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
// La etiqueta con `menu` más interior bajo el puntero en el último frame:
// el valor del atributo, su id (NULL si no tiene) y el documento al que
// pertenece. false si no hay ninguna (se usa el menú de la ventana).
bool trama_ui_menu_target(const char **value, const char **element_id, TramaScope **scope);
/** El cursor que pide la interfaz (resize: el de cambiar el tamaño). */
typedef enum {
    TRAMA_CURSOR_DEFAULT,
    TRAMA_CURSOR_RESIZE_NWSE,   // esquina: ancho y alto
    TRAMA_CURSOR_RESIZE_EW,     // borde derecho: ancho
    TRAMA_CURSOR_RESIZE_NS,     // borde de abajo: alto
    TRAMA_CURSOR_POINTER,       // la mano: botones y lo que tiene onClick
    TRAMA_CURSOR_TEXT,
    TRAMA_CURSOR_MOVE,
    TRAMA_CURSOR_WAIT,
    TRAMA_CURSOR_NOT_ALLOWED,   // disabled
    TRAMA_CURSOR_COUNT
} TramaCursor;
/** El del último fotograma (lo pone trama_ui_build). */
TramaCursor trama_ui_cursor(void);
/** Un elemento con resize se soltó en este fotograma: lo que mide (para
 *  el evento onresize). false si no. */
bool trama_ui_resize_info(float *width, float *height);
/** La tecla del fotograma (para onkey, onkeydown y onkeyup): su nombre de SDL
 *  ("Return", "A", "Up"), el texto escrito, los modificadores y si un campo
 *  (<input>, <textarea>) tiene el foco. false fuera de trama_ui_build. */
typedef struct {
    const char *key;
    const char *text;
    bool ctrl, shift, alt, field;
    const char *paste;   // con Ctrl+V, el texto del portapapeles; si no, NULL
} TramaKeyInfo;
bool trama_ui_key_info(TramaKeyInfo *info);
/** Cuánto giró la rueda en este fotograma (para onwheel). false si no giró. */
bool trama_ui_wheel_info(float *dx, float *dy);
/** El ratón del evento que se atiende (onmousedown, onmouseup, onmousemove y
 *  onwheel): dónde, en unidades de la ventana, y qué botón ("left", "middle",
 *  "right"; en onmousemove, el que está pulsado, o "" si ninguno; en onwheel,
 *  ""). false fuera de ellos. */
typedef struct {
    float x, y;
    const char *button;
    bool ctrl, shift, alt;
} TramaMouseInfo;
bool trama_ui_mouse_info(TramaMouseInfo *info);
/** Lo que ocupa una línea de texto con ese tamaño de letra (`mono`: con la
 *  monoespaciada). false si no hay ventana abierta. */
bool trama_ui_measure_text(const char *text, size_t length, uint16_t font_size, bool mono,
                           float *width, float *height);
/** Lo que tiene el campo de onChange u onSubmit mientras se atiende; si no, NULL. */
const char *trama_ui_field_value(void);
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
Clay_RenderCommandArray trama_ui_end_frame(float delta_time);
// trama.scroll: adónde va un <scroll>.
typedef enum { TRAMA_SCROLL_TOP, TRAMA_SCROLL_BOTTOM, TRAMA_SCROLL_PIXELS } TramaScrollTo;
// Mueve el <scroll> con ese id (`pixels`: desde arriba, solo con TRAMA_SCROLL_PIXELS).
// Vale tras el siguiente dibujo: con lo que añada el mismo evento que lo pide, y
// también si se pide antes de abrir la ventana. Desde cualquier hilo.
void trama_ui_scroll_to(const char *id, TramaScrollTo to, float pixels);
// Un id pedido que no era de ningún <scroll> (hay que liberarlo), o NULL si no quedan.
char *trama_ui_scroll_missing(void);
size_t trama_ui_get_scrollbar_info(TramaScrollbarInfo *items, size_t capacity);
// La transformación (translate, scale, rotate, animate) del elemento con ese
// id de Clay en el último fotograma. Los elementos que tienen una la
// envuelven en OVERLAY_COLOR_START/END: el renderer la aplica a todo lo de
// en medio. false si no tiene.
bool trama_ui_transform(uint32_t element_id, TramaTransform *transform);
/** El anillo de lo que tiene el foco: va por fuera de su caja, separado 2 px. */
typedef struct {
    uint32_t id;              // el elemento, y su caja
    Clay_BoundingBox box;
    Clay_Color color;
    Clay_Color gap;           // la separación: lo que tiene detrás
    float width;
} TramaFocusRing;
/** false si nada tiene el foco o no lleva anillo. */
bool trama_ui_focus_ring(TramaFocusRing *ring);
/** ¿El elemento tiene exit= este frame? Su salida y la curva con la que se va. */
bool trama_ui_exit(uint32_t element_id, TramaPresence *presence, TramaTransition *transition);
/** ¿El elemento está levantado (se arrastra con draggable, o vuelve a su
 *  sitio tras soltarlo)? Dónde va su esquina de arriba a la izquierda, en
 *  pantalla: el renderer lo dibuja ahí, encima de todo y sin recortes. */
bool trama_ui_lifted(uint32_t element_id, float *x, float *y);

/** El rectángulo de un <selection>, con el botón derecho: pulsado sin moverse
 *  (PENDING: aún puede ser un clic que abre el menú) o dibujándose (DRAGGING:
 *  también en el fotograma en que se suelta). */
typedef enum {
    TRAMA_SELECTING_NONE,
    TRAMA_SELECTING_PENDING,
    TRAMA_SELECTING_DRAGGING
} TramaSelecting;
TramaSelecting trama_ui_selecting(void);
/** Mientras se atiende onselection: lo seleccionado, en orden, cada vez uno
 *  (`cursor` empieza en 0): su select-data, o su id. false: no hay más. */
bool trama_ui_selected_next(size_t *cursor, const char **data);

/** Lo que se arrastra (para los eventos ondragstart, ondragend, ondragenter,
 *  ondragleave y ondrop). Los textos valen hasta el siguiente frame. */
typedef struct {
    const char *data;     // drag-data de lo arrastrado (o su id)
    const char *source;   // id de lo arrastrado ("" si no tiene)
    const char *type;     // su drag-type ("" si no tiene)
    const char *target;   // id de la zona bajo el ratón ("" si no hay o no tiene)
    bool dropped;         // se soltó sobre una zona (ondragend, ondrop)
    float x, y;           // el ratón
} TramaDragInfo;
/** false si no se arrastra nada. */
bool trama_ui_drag_info(TramaDragInfo *info);

#endif
