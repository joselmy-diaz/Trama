// <selection>: seleccionar elementos con el botón derecho. Pulsado y pasados
// 3 px, un rectángulo sigue al ratón y lo que toca queda seleccionado: lo que
// lleva select-data dentro del <selection>. Se ve con selected: (o, sin él, con
// el color de selección del tema); onselect y onunselect van a cada elemento en
// cuanto cambia, y onselection al <selection>, al soltar, si algo cambió.
//
// Con Mayúsculas se añade a lo que había; un clic en un hueco lo quita todo. Un
// clic derecho sin moverse sigue abriendo el menú (app.c, trama_ui_selecting).
//
// Lo que se toca se sabe al empezar a construir, con el layout del fotograma
// anterior: por eso hay dos listas, la de antes y la que se llena.
#include "ui_internal.h"

#include "theme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SELECT_SLOP 3.0f
#define SELECT_Z 31000   // encima de cualquier capa (ui_layer.c llega a 30000)

typedef struct {
    uint64_t key, area;
    uint32_t clay_id, scroll;
    size_t data;           // su select-data, en SelectList.text
    bool selected;
    bool drawn;            // cómo se dibujó: si no es lo mismo, toca onselect u onunselect
    bool base;             // con Mayúsculas: ya lo estaba
    bool before;           // cómo estaba al empezar el rectángulo
} SelectItem;

typedef struct { uint64_t key; uint32_t clay_id; } SelectArea;

typedef struct {
    SelectItem *items;
    size_t count, capacity;
    SelectArea *areas;
    size_t area_count, area_capacity;
    char *text;            // los select-data, uno detrás de otro
    size_t text_used, text_capacity;
} SelectList;

static struct {
    SelectList lists[2];
    int building;          // la que se llena; la otra es la del fotograma anterior
    size_t cursor;         // por dónde se busca en la anterior (suelen ir en el mismo orden)
    uint64_t changed_area; // le toca onselection (0: a ninguno)
    bool control_clicked;  // el clic de este fotograma cayó en algo que se pulsa
} select_state;

// El rectángulo.
static struct {
    TramaSelecting state;
    bool finished;         // se soltó en este fotograma
    uint64_t area;
    uint32_t area_id;
    uint32_t scroll;       // el <scroll> en el que se pulsó: el rectángulo se mueve con lo suyo
    float scroll_start, scroll_now;
    Clay_Vector2 start;
    Clay_BoundingBox box;  // el que se ve
} gesture;

static SelectList *now_list(void) { return &select_state.lists[select_state.building]; }
static SelectList *last_list(void) { return &select_state.lists[!select_state.building]; }

static void list_clear(SelectList *list) { list->count = list->area_count = list->text_used = 0; }

// Sitio para `needed` elementos de `size` bytes. false sin memoria.
static bool reserve(void **items, size_t *capacity, size_t needed, size_t size) {
    if (needed <= *capacity) return true;
    size_t grown_capacity = *capacity ? *capacity * 2 : 32;
    while (grown_capacity < needed) grown_capacity *= 2;
    void *grown = realloc(*items, grown_capacity * size);
    if (!grown) return false;
    *items = grown;
    *capacity = grown_capacity;
    return true;
}

void ui_select_reset(void) {
    list_clear(&select_state.lists[0]);
    list_clear(&select_state.lists[1]);
    select_state.changed_area = 0;
    memset(&gesture, 0, sizeof gesture);
}

void ui_select_free(void) {
    ui_select_reset();
    for (int i = 0; i < 2; i++) {
        free(select_state.lists[i].items);
        free(select_state.lists[i].areas);
        free(select_state.lists[i].text);
        select_state.lists[i] = (SelectList){ 0 };
    }
}

// ---------------------------------------------------------------- geometría

static bool box_of(uint32_t id, Clay_BoundingBox *box) {
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = id });
    *box = element.boundingBox;
    return element.found;
}

// Lo que tienen en común (ancho o alto negativos: nada).
static Clay_BoundingBox common_box(Clay_BoundingBox a, Clay_BoundingBox b) {
    float x = fmaxf(a.x, b.x), y = fmaxf(a.y, b.y);
    return (Clay_BoundingBox){ x, y, fminf(a.x + a.width, b.x + b.width) - x, fminf(a.y + a.height, b.y + b.height) - y };
}

static float scroll_offset(uint32_t id) {
    if (!id) return 0.0f;
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData((Clay_ElementId){ .id = id });
    return scroll.found && scroll.scrollPosition ? scroll.scrollPosition->y : 0.0f;
}

static float between(float value, float start, float length) {
    return fminf(start + fmaxf(0.0f, length), fmaxf(start, value));
}

// ---------------------------------------------------------------- el gesto

static void gesture_begin(void) {
    const SelectList *list = last_list();
    const SelectArea *area = NULL;   // la más interior bajo el ratón
    for (size_t i = 0; i < list->area_count; i++) {
        if (Clay_PointerOver((Clay_ElementId){ .id = list->areas[i].clay_id })) area = &list->areas[i];
    }
    if (!area) return;
    gesture.state = TRAMA_SELECTING_PENDING;
    gesture.finished = false;
    gesture.area = area->key;
    gesture.area_id = area->clay_id;
    gesture.scroll = ui_scroll_at_pointer();
    gesture.scroll_start = gesture.scroll_now = scroll_offset(gesture.scroll);
    gesture.start = ui_frame.events->mouse_position;
    for (size_t i = 0; i < list->count; i++) {
        SelectItem *item = &list->items[i];
        item->before = item->selected;
        item->base = item->selected && ui_frame.events->mouse_shift;
    }
}

// El rectángulo hasta el ratón, y lo que toca.
static void gesture_update(void) {
    SelectList *list = last_list();
    Clay_BoundingBox limits, view;
    if (!box_of(gesture.area_id, &limits)) return;
    bool scrolls = gesture.scroll && box_of(gesture.scroll, &view);
    if (scrolls) limits = common_box(limits, view);
    float x = between(ui_frame.events->mouse_position.x, limits.x, limits.width);
    float y = between(ui_frame.events->mouse_position.y, limits.y, limits.height);
    // Donde se pulsó va con el contenido, si se desplaza mientras tanto.
    float from_x = gesture.start.x, from_y = gesture.start.y + gesture.scroll_now - gesture.scroll_start;
    Clay_BoundingBox area = { fminf(x, from_x), fminf(y, from_y), fabsf(x - from_x), fabsf(y - from_y) };
    gesture.box = common_box(area, limits);
    for (size_t i = 0; i < list->count; i++) {
        SelectItem *item = &list->items[i];
        Clay_BoundingBox box;
        if (item->area != gesture.area) continue;
        bool visible = box_of(item->clay_id, &box);
        // Lo que recorta otro <scroll> no se coge donde no se ve.
        if (visible && item->scroll && item->scroll != gesture.scroll && box_of(item->scroll, &view)) {
            box = common_box(box, view);
            visible = box.width > 0.0f && box.height > 0.0f;
        }
        Clay_BoundingBox touched = common_box(area, box);
        item->selected = item->base || (visible && touched.width >= 0.0f && touched.height >= 0.0f);
    }
}

static void gesture_end(void) {
    const SelectList *list = last_list();
    gesture.finished = true;
    for (size_t i = 0; i < list->count; i++) {
        const SelectItem *item = &list->items[i];
        if (item->area == gesture.area && item->selected != item->before) select_state.changed_area = gesture.area;
    }
}

TramaSelecting trama_ui_selecting(void) { return gesture.state; }

// Al empezar a construir el fotograma.
void ui_select_frame_start(void) {
    const TramaEventState *events = ui_frame.events;
    select_state.building = !select_state.building;
    list_clear(now_list());
    select_state.cursor = 0;
    select_state.control_clicked = false;
    if (gesture.finished) memset(&gesture, 0, sizeof gesture);
    if (events->right_pressed) gesture_begin();
    if (gesture.state == TRAMA_SELECTING_NONE) return;
    float dx = events->mouse_position.x - gesture.start.x, dy = events->mouse_position.y - gesture.start.y;
    if (gesture.state == TRAMA_SELECTING_PENDING && dx * dx + dy * dy > SELECT_SLOP * SELECT_SLOP) {
        gesture.state = TRAMA_SELECTING_DRAGGING;
    }
    if (gesture.state == TRAMA_SELECTING_DRAGGING) {
        gesture_update();
        if (!events->right_down) gesture_end();
        trama_animation_keep_running();
    } else if (!events->right_down) {
        gesture.state = TRAMA_SELECTING_NONE;   // un clic: abre el menú
    }
}

// Un clic (izquierdo) en un hueco del <selection>: nada queda seleccionado.
static void clear_on_click(void) {
    SelectList *list = now_list();
    uint64_t area = 0;
    for (size_t i = 0; i < list->area_count; i++) {
        if (Clay_PointerOver((Clay_ElementId){ .id = list->areas[i].clay_id })) area = list->areas[i].key;
    }
    if (!area) return;
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i].area == area && Clay_PointerOver((Clay_ElementId){ .id = list->items[i].clay_id })) return;
    }
    for (size_t i = 0; i < list->count; i++) {
        SelectItem *item = &list->items[i];
        if (item->area != area || !item->selected) continue;
        item->selected = false;   // onunselect, al construir el siguiente
        select_state.changed_area = area;
        trama_animation_keep_running();
    }
}

// Con el layout hecho.
void ui_select_frame_end(void) {
    const TramaEventState *events = ui_frame.events;
    if (events->mouse_clicked && !events->mouse_shift && !select_state.control_clicked) clear_on_click();
    if (gesture.state == TRAMA_SELECTING_NONE) return;
    gesture.scroll_now = scroll_offset(gesture.scroll);   // el de este layout, que se mira en el siguiente
    if (gesture.state == TRAMA_SELECTING_DRAGGING && !gesture.finished) {
        ui_autoscroll(gesture.scroll, events->mouse_position.y);
    }
}

// ---------------------------------------------------------------- los elementos

static const SelectItem *find_last(uint64_t key) {
    const SelectList *list = last_list();
    for (size_t i = 0; i < list->count; i++) {
        size_t at = (select_state.cursor + i) % list->count;
        if (list->items[at].key != key) continue;
        select_state.cursor = at + 1;
        return &list->items[at];
    }
    return NULL;
}

static void note_area(uint64_t key) {
    SelectList *list = now_list();
    if (!reserve((void **)&list->areas, &list->area_capacity, list->area_count + 1, sizeof *list->areas)) return;
    list->areas[list->area_count++] = (SelectArea){ key, Clay_GetOpenElementId() };
}

// Un elemento recién abierto (antes de sus estados): ¿está seleccionado?
void ui_select_element(const MarkupNode *node, const ElementKind *k, Motion *m, bool hovered) {
    if (hovered && ui_frame.events->mouse_clicked && (k->pressable || k->input || k->control)) {
        select_state.control_clicked = true;
    }
    const OpenFrame *parent = ui_top_frame();
    const char *data = parent->area ? markup_get_attribute(node, "select-data") : NULL;
    if (data) {
        if (!data[0]) data = markup_get_attribute(node, "id");
        if (!data) data = "";
        SelectList *list = now_list();
        size_t size = strlen(data) + 1;
        // Sin memoria: este no se selecciona.
        if (reserve((void **)&list->items, &list->capacity, list->count + 1, sizeof *list->items) &&
            reserve((void **)&list->text, &list->text_capacity, list->text_used + size, 1)) {
            const SelectItem *last = find_last(m->key);
            SelectItem item = last ? *last : (SelectItem){ .key = m->key };
            item.area = parent->area;
            item.clay_id = Clay_GetOpenElementId();
            item.scroll = parent->scroll;
            item.data = list->text_used;
            memcpy(list->text + list->text_used, data, size);
            list->text_used += size;
            m->selected = item.selected;
            m->select_changed = item.selected != item.drawn;
            item.drawn = item.selected;
            list->items[list->count++] = item;
        }
    }
    if (k->selection) note_area(m->key);
}

bool ui_dispatch_select_events(const MarkupNode *node, const Motion *m, TramaScope *scope,
                               char *error, size_t error_size) {
    if (m->select_changed &&
        !ui_dispatch_markup_event(node, m->selected ? "onselect" : "onunselect", scope, error, error_size)) {
        return false;
    }
    if (!select_state.changed_area || m->key != select_state.changed_area) return true;
    bool ok = ui_dispatch_markup_event(node, "onselection", scope, error, error_size);
    select_state.changed_area = 0;
    return ok;
}

// El <selection> se construye antes que lo de dentro: se mira la lista del
// fotograma anterior, que ya tiene lo que tocó el rectángulo.
bool trama_ui_selected_next(size_t *cursor, const char **data) {
    const SelectList *list = last_list();
    while (select_state.changed_area && *cursor < list->count) {
        const SelectItem *item = &list->items[(*cursor)++];
        if (item->area != select_state.changed_area || !item->selected) continue;
        *data = list->text + item->data;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- dibujarlo

// Con el documento construido: el rectángulo, encima de todo y sin recibir el ratón.
void ui_select_draw(void) {
    if (gesture.state != TRAMA_SELECTING_DRAGGING || gesture.finished) return;
    if (gesture.box.width < 0.0f || gesture.box.height < 0.0f) return;
    Clay_Color fill = trama_theme_get()->primary, edge = fill;
    fill.a = 45.0f;
    edge.a = 220.0f;
    Clay__OpenElement();
    Clay__ConfigureOpenElement((Clay_ElementDeclaration){
        .layout.sizing = { CLAY_SIZING_FIXED(gesture.box.width), CLAY_SIZING_FIXED(gesture.box.height) },
        .backgroundColor = fill,
        .cornerRadius = ui_uniform_radius(2.0f),
        .border = { .color = edge, .width = { 1, 1, 1, 1, 0 } },
        .floating = {
            .attachTo = CLAY_ATTACH_TO_ROOT,
            .offset = { gesture.box.x, gesture.box.y },
            .zIndex = SELECT_Z,
            .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH,
        },
    });
    Clay__CloseElement();
}
