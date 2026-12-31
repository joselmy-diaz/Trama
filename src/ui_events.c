// Los eventos del documento (onClick, onkey...), el foco con el tabulador y los
// modales (ui_focus), la etiqueta con `menu` y el cursor del ratón.
#include "ui_internal.h"

#include "image.h"
#include "video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

UiFocus ui_focus;

void ui_modals_reset(void) {
    ui_focus.modal_count = 0;
    ui_focus.frame_modal = 0;
    ui_focus.moves = false;
}

bool ui_dispatch_markup_event(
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
    ui_frame.menu.found = true;
    snprintf(ui_frame.menu.value, sizeof ui_frame.menu.value, "%s", menu);
    snprintf(ui_frame.menu.id, sizeof ui_frame.menu.id, "%s", id ? id : "");
    ui_frame.menu.scope = scope;
}

bool trama_ui_menu_target(const char **value, const char **element_id, TramaScope **scope) {
    if (!ui_frame.menu.found) return false;
    *value = ui_frame.menu.value;
    *element_id = ui_frame.menu.id[0] ? ui_frame.menu.id : NULL;
    *scope = ui_frame.menu.scope;
    return true;
}

// ---------------------------------------------------------------- el ratón

// Los elementos en los que se pulsó un botón: hasta que se suelta reciben
// también lo que pasa fuera de ellos (arrastrar).
#define MOUSE_HELD_MAX 32
static struct {
    uint64_t held[MOUSE_HELD_MAX];
    size_t count;
    TramaMouseInfo info;   // el del evento que se atiende
    bool busy;
} mouse;

enum { MOUSE_BUTTONS = 3 };
static const char *const button_names[MOUSE_BUTTONS] = { "left", "middle", "right" };

static bool button_pressed(int button) {
    return button == 0 ? ui_frame.events->mouse_pressed : ui_frame.events->buttons[button].pressed;
}

static bool button_released(int button) {
    return button == 0 ? ui_frame.events->mouse_released : ui_frame.events->buttons[button].released;
}

static bool button_down(int button) {
    return ui_frame.events->buttons[button].down || (button == 0 && ui_frame.events->mouse_down);
}

void ui_mouse_reset(void) {
    mouse.count = 0;
}

void ui_mouse_frame_start(const TramaEventState *events) {
    (void)events;
    for (int i = 0; i < MOUSE_BUTTONS; i++) {
        if (button_down(i) || button_released(i)) return;
    }
    mouse.count = 0;
}

static bool mouse_holds(uint64_t key) {
    for (size_t i = 0; i < mouse.count; i++) {
        if (mouse.held[i] == key) return true;
    }
    return false;
}

static void mouse_hold(const MarkupNode *node, uint64_t key) {
    if (mouse.count == MOUSE_HELD_MAX || mouse_holds(key) ||
        (!markup_get_attribute(node, "onmousemove") && !markup_get_attribute(node, "onmouseup"))) return;
    mouse.held[mouse.count++] = key;
}

static bool dispatch_mouse(const MarkupNode *node, const char *event_name, const char *button, Clay_Vector2 at,
                           TramaScope *scope, char *error, size_t error_size) {
    const TramaEventState *events = ui_frame.events;
    mouse.info = (TramaMouseInfo){ .x = at.x, .y = at.y, .button = button, .ctrl = events->mouse_ctrl,
                                   .shift = events->mouse_shift, .alt = events->mouse_alt };
    mouse.busy = true;
    bool ok = ui_dispatch_markup_event(node, event_name, scope, error, error_size);
    mouse.busy = false;
    return ok;
}

// onmousedown u onmouseup, de cada botón. El derecho y el central, solo a quien
// también tiene onmousemove (sigue el ratón entero, como una terminal): a los
// demás, que solo esperan el izquierdo, un clic derecho no les hace nada.
static bool dispatch_buttons(const MarkupNode *node, bool press, uint64_t key, bool hovered, TramaScope *scope,
                             char *error, size_t error_size) {
    int buttons = markup_get_attribute(node, "onmousemove") ? MOUSE_BUTTONS : 1;
    for (int i = 0; i < buttons; i++) {
        const TramaMouseButton *button = &ui_frame.events->buttons[i];
        bool fires = press ? hovered && button_pressed(i) : button_released(i) && (hovered || mouse_holds(key));
        if (!fires) continue;
        if (press) mouse_hold(node, key);
        Clay_Vector2 at = press && button->pressed ? button->pressed_at
                        : !press && button->released ? button->released_at : ui_frame.events->mouse_position;
        if (!dispatch_mouse(node, press ? "onmousedown" : "onmouseup", button_names[i], at, scope, error,
                            error_size)) return false;
    }
    return true;
}

// onmousemove: antes que los botones de este fotograma (primero se llega y
// luego se pulsa o se suelta), con el que ya estaba pulsado.
static bool dispatch_move(const MarkupNode *node, uint64_t key, bool hovered, TramaScope *scope, char *error,
                          size_t error_size) {
    if (!ui_frame.events->mouse_moved || (!hovered && !mouse_holds(key))) return true;
    const char *button = "";
    for (int i = MOUSE_BUTTONS; i-- > 0;) {
        if ((button_down(i) || button_released(i)) && !button_pressed(i)) button = button_names[i];
    }
    return dispatch_mouse(node, "onmousemove", button, ui_frame.events->mouse_position, scope, error, error_size);
}

bool trama_ui_mouse_info(TramaMouseInfo *info) {
    if (mouse.busy) *info = mouse.info;
    return mouse.busy;
}

bool ui_dispatch_element_events(
    const MarkupNode *node,
    uint64_t key,
    bool hovered,
    bool text_event_order,
    TramaScope *scope,
    char *error,
    size_t error_size
) {
    if (hovered) note_menu_target(node, scope);
    const char *event_names[5];
    bool hover_started = hovered && ui_frame.hover_node != node;
    bool clicked = hovered && ui_frame.events->mouse_clicked;
    bool wheeled = hovered && ui_frame.events->wheel_moved;
    bool event_active[5];
    if (text_event_order) {
        const char *text_names[] = {
            "onClick", "onhover", "onmousedown", "onmouseup", "onwheel"
        };
        memcpy(event_names, text_names, sizeof(text_names));
        bool text_active[] = { clicked, hover_started, true, true, wheeled };
        memcpy(event_active, text_active, sizeof(text_active));
    } else {
        const char *element_names[] = {
            "onClick", "onmousedown", "onmouseup", "onwheel", "onhover"
        };
        memcpy(event_names, element_names, sizeof(element_names));
        bool element_active[] = { clicked, true, true, wheeled, hover_started };
        memcpy(event_active, element_active, sizeof(element_active));
    }
    if (hover_started) {
        ui_frame.hover_node = node;
    }
    if (!dispatch_move(node, key, hovered, scope, error, error_size)) return false;
    for (size_t i = 0; i < 5; i++) {
        if (!event_active[i]) continue;
        const char *name = event_names[i];
        bool press = strcmp(name, "onmousedown") == 0;
        bool ok = press || strcmp(name, "onmouseup") == 0
            ? dispatch_buttons(node, press, key, hovered, scope, error, error_size)
            : strcmp(name, "onwheel") == 0
            ? dispatch_mouse(node, name, "", ui_frame.events->mouse_position, scope, error, error_size)
            : ui_dispatch_markup_event(node, name, scope, error, error_size);
        if (!ok) return false;
    }
    if (ui_frame.events->key_pressed &&
        !ui_dispatch_markup_event(node, "onkeydown", scope, error, error_size)) {
        return false;
    }
    if (ui_frame.events->key_released &&
        !ui_dispatch_markup_event(node, "onkeyup", scope, error, error_size)) {
        return false;
    }
    // onkey: cada tecla (también al mantenerla) y lo que se escribe.
    if ((ui_frame.events->key_typed || ui_frame.events->text_input[0]) &&
        !ui_dispatch_markup_event(node, "onkey", scope, error, error_size)) {
        return false;
    }
    return strcmp(node->name, "ui") != 0 ||
        !ui_frame.events->window_resized ||
        ui_dispatch_markup_event(node, "onresize", scope, error, error_size);
}

// Un botón, o lo que tiene onClick. Un contenedor vacío no: es un fondo que
// se pulsa para cerrar lo que va encima, no algo a lo que ir con el tabulador.
bool ui_is_pressable(const MarkupNode *node, const ElementKind *k) {
    if (k->button || k->control) return true;
    const char *action = markup_get_attribute(node, "onClick");
    return action && action[0] && !k->input && !k->spacer && !k->separator &&
           markup_can_focus(node->name) && !(k->container && !node->children);
}

// El que sigue al del foco (o el anterior, con mayúsculas); 0 si no hay. Con
// un modal abierto, solo entre los suyos.
static uint64_t next_focusable(bool backwards) {
    uint64_t modal = ui_focus.modal_count ? ui_focus.modals[ui_focus.modal_count - 1].key : 0;
    size_t at = 0;
    while (at < ui_focus.count && !(ui_focus.items[at].focused && ui_focus.items[at].modal == modal)) at++;
    if (at == ui_focus.count) at = backwards ? 0 : ui_focus.count - 1;   // sin foco: el primero (o el último)
    for (size_t i = 0; i < ui_focus.count; i++) {
        at = (at + (backwards ? ui_focus.count - 1 : 1)) % ui_focus.count;
        if (ui_focus.items[at].modal == modal) return ui_focus.items[at].key;
    }
    return 0;
}

static void note_focusable(uint64_t key, uint64_t modal, bool focused) {
    if (ui_focus.count == ui_focus.capacity) {
        size_t capacity = ui_focus.capacity ? ui_focus.capacity * 2 : 32;
        Focusable *grown = realloc(ui_focus.items, capacity * sizeof *grown);
        if (!grown) return;   // sin memoria: el tabulador no llega a este
        ui_focus.items = grown;
        ui_focus.capacity = capacity;
    }
    ui_focus.items[ui_focus.count++] = (Focusable){ key, modal, focused };
}

TramaCursor trama_ui_cursor(void) { return ui_frame.cursor; }

bool trama_ui_key_info(TramaKeyInfo *info) {
    if (!ui_frame.events) return false;
    *info = (TramaKeyInfo){
        .key = ui_frame.events->key_name,
        .text = ui_frame.events->text_input,
        .ctrl = ui_frame.events->ctrl_down,
        .shift = ui_frame.events->shift_down,
        .alt = ui_frame.events->alt_down,
        .field = ui_field.bind[0] != '\0' || (ui_focus.button && ui_focus.button == ui_focus.control),
        .paste = ui_frame.events->paste ? ui_frame.events->paste_text : NULL,
    };
    return true;
}

bool trama_ui_wheel_info(float *dx, float *dy) {
    if (!ui_frame.events || !ui_frame.events->wheel_moved) return false;
    *dx = ui_frame.events->wheel_delta.x;
    *dy = ui_frame.events->wheel_delta.y;
    return true;
}

// Clics sobre el elemento: foco y el video (pausa/reanuda).
void ui_handle_element_click(const ElementKind *k, bool hovered) {
    if (!hovered || !ui_frame.events->mouse_clicked) return;
    if (!k->input) ui_clear_focus_and_selection();
}

void ui_toggle_video_on_click(const MarkupNode *node, bool hovered) {
    if (!hovered || !ui_frame.events->mouse_clicked) return;
    // Con controls (por defecto) un clic pausa o reanuda el video.
    const TramaImageResource *video = node->render_data;
    if (video && trama_video_has_controls(video->video)) trama_video_toggle(video->video);
}

// El cursor del ratón: el de cursor=, o el de lo que hay debajo (la mano en
// lo que se pulsa). Se construye de fuera adentro: gana lo más interior.
void ui_note_cursor(const MarkupNode *node, const ElementKind *k, const Motion *m, bool hovered) {
    if (!hovered || (ui_frame.cursor >= TRAMA_CURSOR_RESIZE_NWSE && ui_frame.cursor <= TRAMA_CURSOR_RESIZE_NS)) return;
    const char *value = ui_style_attribute(node, "cursor");
    if (value && ui_style_cursor(value, &ui_frame.cursor)) return;
    if (m->disabled) ui_frame.cursor = TRAMA_CURSOR_NOT_ALLOWED;
    else if (k->input || (k->text && ui_style_enabled(node, "selectable"))) ui_frame.cursor = TRAMA_CURSOR_TEXT;
    else if (k->button || k->control || markup_get_attribute(node, "onClick")) ui_frame.cursor = TRAMA_CURSOR_POINTER;
}

bool trama_ui_focus_ring(TramaFocusRing *ring) {
    if (!ui_focus.ring.id) return false;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = ui_focus.ring.id });
    if (!element.found) return false;
    *ring = (TramaFocusRing){ ui_focus.ring.id, element.boundingBox, ui_focus.ring.color, ui_focus.ring.gap, ui_focus.ring.width };
    return true;
}

// ---------------------------------------------------------------- modal

// Un contenedor modal ya abierto (con su OpenFrame): lo de dentro es suyo. Si
// se dibujan varios, manda el de más arriba. Escape, en ese: onClose.
bool ui_open_modal(const MarkupNode *node, const Motion *m, TramaScope *scope, char *error, size_t error_size) {
    if (!ui_style_enabled(node, "modal")) return true;
    if (ui_tree.depth <= BACKDROP_MAX) ui_top_frame()->modal = m->key;
    if (!ui_focus.frame_modal || m->z >= ui_focus.frame_modal_z) {
        ui_focus.frame_modal = m->key;
        ui_focus.frame_modal_z = m->z;
    }
    for (size_t i = 0; i < ui_focus.modal_count; i++) {
        if (ui_focus.modals[i].key == m->key) ui_focus.modals[i].drawn = true;
    }
    bool active = ui_focus.modal_count && ui_focus.modals[ui_focus.modal_count - 1].key == m->key;
    return !active || !ui_frame.events->key_typed || strcmp(ui_frame.events->key_name, "Escape") != 0 ||
           ui_dispatch_markup_event(node, "onClose", scope, error, error_size);
}

// Un onkey se queda con el tabulador (salvo que lo tape un modal).
void ui_note_onkey(const MarkupNode *node) {
    if (!markup_get_attribute(node, "onkey")) return;
    ui_focus.keys_wanted = true;
    if (ui_top_frame()->modal) ui_focus.keys_modal = ui_top_frame()->modal;
}

// Al empezar a construir: quién recibe el foco (el que pide un modal que se
// abrió o se cerró, `moved`, o el tabulador) y a cero lo que se apunta después.
void ui_focus_frame_start(const TramaEventState *events, bool moved, bool typing_tab) {
    ui_focus.request = moved ? ui_focus.next : 0;
    // El onkey de algo tapado por un modal no se queda con el tabulador.
    bool tab_free = !ui_focus.keys_wanted || (ui_focus.modal_count && ui_focus.keys_modal != ui_focus.modals[ui_focus.modal_count - 1].key);
    if (events->tab && !typing_tab && tab_free && !events->ctrl_down && !events->alt_down) {
        ui_focus.request = next_focusable(events->shift_down);
        if (ui_focus.request) {
            ui_clear_input_focus();
            ui_focus.button = 0;
        }
    }
    ui_focus.count = 0;
    ui_focus.ring.id = 0;
    ui_focus.reveal.id = 0;
    ui_focus.keys_wanted = false;
    ui_focus.keys_modal = 0;
    ui_focus.frame_modal = 0;
    for (size_t i = 0; i < ui_focus.modal_count; i++) ui_focus.modals[i].drawn = false;
}

// Con el fotograma construido: los modales que se abrieron y se cerraron, y a
// dónde va el foco en el siguiente. Al abrir uno con el ratón (sin foco) no
// se le da a nada: el tabulador empezará por el primero de dentro.
void ui_update_modals(void) {
    uint64_t origin = 0;
    bool closed = false;
    for (size_t i = ui_focus.modal_count; i-- > 0;) {
        if (ui_focus.modals[i].drawn) continue;
        if (i + 1 == ui_focus.modal_count) {
            origin = ui_focus.modals[i].origin;
            closed = true;
        } else {
            ui_focus.modals[i + 1].origin = ui_focus.modals[i].origin;   // el de encima vuelve a donde volvería este
        }
        memmove(ui_focus.modals + i, ui_focus.modals + i + 1, (--ui_focus.modal_count - i) * sizeof *ui_focus.modals);
    }
    bool known = !ui_focus.frame_modal;
    for (size_t i = 0; i < ui_focus.modal_count && !known; i++) known = ui_focus.modals[i].key == ui_focus.frame_modal;
    if (!known && ui_focus.modal_count < MODAL_MAX) {
        for (size_t i = 0; i < ui_focus.count && !closed; i++) {
            if (ui_focus.items[i].focused) origin = ui_focus.items[i].key;
        }
        ui_focus.modals[ui_focus.modal_count].key = ui_focus.frame_modal;
        ui_focus.modals[ui_focus.modal_count++].origin = origin;
        ui_focus.next = origin ? next_focusable(false) : 0;
        ui_focus.moves = true;
    } else if (closed) {
        ui_focus.next = origin;
        ui_focus.moves = true;
    }
    if (ui_focus.moves) trama_animation_keep_running();   // que haya un fotograma más
}

// El elemento abierto recibe el foco: se apunta en qué <scroll> está.
static void note_reveal(void) {
    ui_focus.reveal.id = Clay_GetOpenElementId();
    ui_focus.reveal.count = 0;
    size_t depth = ui_tree.depth < BACKDROP_MAX ? ui_tree.depth : BACKDROP_MAX;
    for (size_t i = 0; i < depth; i++) {
        for (size_t j = 0; j < ui_scroll.count; j++) {
            if (ui_scroll.ids[j].id != ui_tree.frames[i].clay_id) continue;
            if (ui_focus.reveal.count == REVEAL_MAX_SCROLLS) {   // muchos: los más interiores
                memmove(ui_focus.reveal.scrolls, ui_focus.reveal.scrolls + 1, --ui_focus.reveal.count * sizeof *ui_focus.reveal.scrolls);
            }
            ui_focus.reveal.scrolls[ui_focus.reveal.count++] = ui_tree.frames[i].clay_id;
            break;
        }
    }
}

// Tras el layout: mueve cada <scroll> lo justo, de dentro afuera. Se ve en el
// fotograma siguiente (el desplazamiento se lee al construirlo).
void ui_reveal_focus(void) {
    if (!ui_focus.reveal.id) return;
    const float margin = 8.0f;   // que se vea también el anillo
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = ui_focus.reveal.id });
    ui_focus.reveal.id = 0;
    if (!element.found) return;
    float top = element.boundingBox.y - margin;
    float bottom = element.boundingBox.y + element.boundingBox.height + margin;
    for (size_t i = ui_focus.reveal.count; i-- > 0;) {
        Clay_ElementId id = { .id = ui_focus.reveal.scrolls[i] };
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
void ui_update_focus(const MarkupNode *node, const ElementKind *k, TramaScope *scope, Motion *m) {
    if (m->disabled) {
        if (k->input && ui_input_has_focus(node, scope)) ui_clear_input_focus();
        if (ui_focus.button == m->key) ui_focus.button = 0;
        return;
    }
    if (ui_focus.request == m->key) {
        ui_focus.request = 0;
        note_reveal();
        if (k->pressable) ui_focus.button = m->key;
        else ui_focus_input(node, scope, trama_scope_get(scope, markup_get_attribute(node, "bind")), true);
    }
    m->focused = k->pressable ? ui_focus.button == m->key : ui_input_has_focus(node, scope);
    if (k->control && m->focused) ui_focus.control = m->key;
    note_focusable(m->key, ui_top_frame()->modal, m->focused);
}

// onChange (el campo cambió), onSubmit (Intro en un <input>) y el botón (o
// lo que tenga onClick) con el foco, que se pulsa con Intro o el espacio.
bool ui_dispatch_focus_events(const MarkupNode *node, const ElementKind *k, const Motion *m, TramaScope *scope,
                              char *error, size_t error_size) {
    if (!m->focused) return true;
    if (k->pressable) {
        bool pressed = ui_frame.events->key_pressed &&
            (ui_frame.events->newline || strcmp(ui_frame.events->text_input, " ") == 0);
        return !pressed || ui_dispatch_markup_event(node, "onClick", scope, error, error_size);
    }
    bool submitted = !k->textarea && ui_frame.events->newline && ui_frame.events->key_pressed;
    if (!ui_field.changed && !submitted) return true;
    bool ok = true;
    if (ui_field.changed) {
        ui_field.changed = false;
        ui_field.event_value = trama_scope_get(scope, ui_field.bind);
        ok = ui_dispatch_markup_event(node, "onChange", scope, error, error_size);
    }
    if (ok && submitted) {
        ui_field.event_value = trama_scope_get(scope, ui_field.bind);
        ok = ui_dispatch_markup_event(node, "onSubmit", scope, error, error_size);
    }
    ui_field.event_value = NULL;
    return ok;
}
