// Lo que se mueve con el ratón: drag, draggable (arrastrar y soltar) y resize.
// Todo su estado es de este archivo.
#include "ui_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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
// Lo movido de cada elemento con drag.
static struct {
    DragSlot slots[DRAG_SLOTS];
    unsigned long clock;
} drag_moved;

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
static DragState ui_drag;

// resize: lo que se está agrandando (ver «Cambiar el tamaño»).
typedef struct {
    uint64_t key;          // 0: libre
    float width, height;   // < 0: el suyo de siempre
    unsigned long used;
} ResizeSlot;
// El tamaño de cada elemento con resize.
static struct {
    ResizeSlot slots[DRAG_SLOTS];
    unsigned long clock;
} resized;
typedef struct {
    uint64_t key;          // el que se agranda (0: ninguno)
    char axis;             // 'b' (los dos), 'x' o 'y'
    Clay_Vector2 start;    // el ratón al pulsar
    float from_width, from_height;
    bool released;         // se soltó este fotograma: toca onresize
    uint64_t released_key; // el que se soltó
    float width, height;   // lo que mide al soltarlo (para el evento)
} ResizeState;
static ResizeState ui_resize;

// El drag con drag-handle bajo el último clic (lo que hace falta para
// empezarlo si el clic cae en uno de sus drag-handle).
typedef struct {
    uint64_t key;
    char axis;
    uint32_t clay_id, parent_id;
    Clay_FloatingAttachToElement attach;
    const MarkupNode *draggable;   // es un draggable (arrastrar y soltar), no un drag
} HandleOwner;
static HandleOwner ui_handle;

static void dnd_reset(void);

void ui_drag_reset(void) {
    dnd_reset();
    memset(drag_moved.slots, 0, sizeof drag_moved.slots);
    memset(&ui_drag, 0, sizeof ui_drag);
    memset(&ui_handle, 0, sizeof ui_handle);
    memset(resized.slots, 0, sizeof resized.slots);
    memset(&ui_resize, 0, sizeof ui_resize);
}

static DragSlot *drag_slot(uint64_t key) {
    DragSlot *oldest = &drag_moved.slots[0];
    for (int i = 0; i < DRAG_SLOTS; i++) {
        if (drag_moved.slots[i].key == key) {
            drag_moved.slots[i].used = ++drag_moved.clock;
            return &drag_moved.slots[i];
        }
        if (drag_moved.slots[i].used < oldest->used) oldest = &drag_moved.slots[i];
    }
    *oldest = (DragSlot){ .key = key, .used = ++drag_moved.clock };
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
    if (ui_drag.active || ui_resize.key) return;
    DragSlot *slot = drag_slot(key);
    ui_drag = (DragState){
        .key = key, .axis = axis, .clay_id = clay_id, .parent_id = parent_id, .attach = attach,
        .start = ui_frame.events->mouse_position, .from_x = slot->x, .from_y = slot->y,
    };
    slot->mx.moving = slot->my.moving = false;
}

// Dónde puede quedar: que se vea entero dentro de la ventana o del padre.
static void drag_bounds(void) {
    ui_drag.bounded = false;
    if (ui_drag.attach == CLAY_ATTACH_TO_NONE) return;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = ui_drag.clay_id });
    Clay_BoundingBox area = { 0, 0, (float)ui_frame.width, (float)ui_frame.height };
    if (!element.found || (ui_drag.attach == CLAY_ATTACH_TO_PARENT && !ui_parent_box(ui_drag.parent_id, &area))) return;
    Clay_BoundingBox e = element.boundingBox;
    float left = ui_drag.from_x - (e.x - area.x), right = ui_drag.from_x + (area.x + area.width - e.x - e.width);
    float up = ui_drag.from_y - (e.y - area.y), down = ui_drag.from_y + (area.y + area.height - e.y - e.height);
    ui_drag.min_x = fminf(left, right);
    ui_drag.max_x = fmaxf(left, right);
    ui_drag.min_y = fminf(up, down);
    ui_drag.max_y = fmaxf(up, down);
    ui_drag.bounded = true;
}

// Lo movido de un elemento con drag este fotograma.
static void drag_update(uint64_t key, DragSlot *slot) {
    double now = trama_animation_frame_time();
    if (ui_drag.key == key && ui_frame.events->mouse_down) {
        float dx = ui_frame.events->mouse_position.x - ui_drag.start.x;
        float dy = ui_frame.events->mouse_position.y - ui_drag.start.y;
        if (!ui_drag.active && !ui_drag.blocked && dx * dx + dy * dy > GESTURE_SLOP * GESTURE_SLOP) {
            ui_drag.active = true;
            drag_bounds();
        }
        if (ui_drag.active) {
            float x = ui_drag.axis == 'y' ? ui_drag.from_x : ui_drag.from_x + dx;
            float y = ui_drag.axis == 'x' ? ui_drag.from_y : ui_drag.from_y + dy;
            if (ui_drag.bounded) {
                x = rubber_band(x, ui_drag.min_x, ui_drag.max_x);
                y = rubber_band(y, ui_drag.min_y, ui_drag.max_y);
            }
            gesture_track(&ui_drag.speed, slot->x, slot->y, x, y, now);
            slot->x = x;
            slot->y = y;
        }
        return;
    }
    if (ui_drag.key == key) {   // soltado
        if (ui_drag.active) {
            gesture_release(&ui_drag.speed, now);
            // Sigue con su impulso (lo que recorrería en ~0,15 s) y se queda dentro.
            float x = slot->x + ui_drag.speed.vx * 0.15f, y = slot->y + ui_drag.speed.vy * 0.15f;
            if (ui_drag.bounded) {
                x = clamp_range(x, ui_drag.min_x, ui_drag.max_x);
                y = clamp_range(y, ui_drag.min_y, ui_drag.max_y);
            }
            gesture_throw(&ui_drag.speed, &slot->mx, &slot->my, slot->x, slot->y, x, y, now);
        }
        memset(&ui_drag, 0, sizeof ui_drag);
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
static DndState ui_dnd;

// Lo soltado vuelve a su sitio (varios a la vez si se sueltan deprisa).
#define DND_RETURNS 8
typedef struct {
    uint64_t key;              // 0: libre
    TramaMotion mx, my;
    bool seen;                 // se dibujó en este fotograma
} DndReturn;

// Lo levantado en este fotograma, por id de Clay (para el renderer).
#define LIFT_DRAWS (DND_RETURNS + 1)
typedef struct {
    uint32_t id;
    float x, y;
} LiftDraw;
static struct {
    DndReturn returns[DND_RETURNS];
    LiftDraw draws[LIFT_DRAWS];
    size_t draw_count;
} dnd_lifted;

static const TramaTransition dnd_return = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_SNAPPY,
                                            .duration = 0.4f };

static void dnd_reset(void) {
    memset(&ui_dnd, 0, sizeof ui_dnd);
    memset(dnd_lifted.returns, 0, sizeof dnd_lifted.returns);
    dnd_lifted.draw_count = 0;
}

static void copy_text(char *out, size_t size, const char *text) {
    snprintf(out, size, "%s", text ? text : "");
}

// Pulsado sobre un draggable: el arrastre empieza a contar (el más interior gana).
static void dnd_press(const MarkupNode *node, uint64_t key, uint32_t clay_id) {
    if (ui_dnd.active || ui_resize.key) return;
    Clay_ElementData element = Clay_GetElementData((Clay_ElementId){ .id = clay_id });
    Clay_Vector2 mouse = ui_frame.events->mouse_position;
    DndState fresh = { .key = key, .start = mouse, .over = 0 };
    if (element.found) {
        fresh.grab = (Clay_Vector2){ mouse.x - element.boundingBox.x, mouse.y - element.boundingBox.y };
    }
    const char *id = markup_get_attribute(node, "id");
    const char *data = markup_get_attribute(node, "drag-data");
    copy_text(fresh.source, sizeof fresh.source, id);
    copy_text(fresh.data, sizeof fresh.data, data ? data : id);
    copy_text(fresh.type, sizeof fresh.type, markup_get_attribute(node, "drag-type"));
    ui_dnd = fresh;
    ui_drag.blocked = true;   // un drag de fuera (la ventana) no se mueve
}

// ¿La zona acepta lo que se arrastra? drop-accept: tipos separados por espacios.
static bool dnd_accepts(const MarkupNode *node) {
    const char *accept = markup_get_attribute(node, "drop-accept");
    if (!accept || !accept[0]) return true;
    size_t length = strlen(ui_dnd.type);
    for (const char *p = accept; *p;) {
        while (*p == ' ') p++;
        const char *end = p;
        while (*end && *end != ' ') end++;
        if ((size_t)(end - p) == length && length && memcmp(p, ui_dnd.type, length) == 0) return true;
        p = end;
    }
    return false;
}

static void lift_draw(uint32_t clay_id, float x, float y) {
    if (dnd_lifted.draw_count < LIFT_DRAWS) dnd_lifted.draws[dnd_lifted.draw_count++] = (LiftDraw){ clay_id, x, y };
}

// Un draggable este fotograma: se levanta, sigue al ratón o vuelve a su sitio.
static void dnd_update(const MarkupNode *node, uint64_t key, uint32_t clay_id, Motion *m) {
    double now = trama_animation_frame_time();
    if (ui_dnd.key == key && ui_dnd.dropping) {
        // Se suelta en este fotograma: sigue donde está (si el script lo
        // quita, su salida empieza aquí; si no, vuelve desde aquí).
        m->lifted = true;
        m->lift_x = ui_dnd.x;
        m->lift_y = ui_dnd.y;
        lift_draw(clay_id, ui_dnd.x, ui_dnd.y);
        return;
    }
    if (ui_dnd.key == key) {
        Clay_Vector2 mouse = ui_frame.events->mouse_position;
        float dx = mouse.x - ui_dnd.start.x, dy = mouse.y - ui_dnd.start.y;
        if (!ui_dnd.active && !ui_dnd.blocked && ui_frame.events->mouse_down && dx * dx + dy * dy > GESTURE_SLOP * GESTURE_SLOP) {
            ui_dnd.active = true;
            ui_dnd.started = true;
            ui_dnd.x = ui_dnd.start.x - ui_dnd.grab.x;
            ui_dnd.y = ui_dnd.start.y - ui_dnd.grab.y;
            ui_dnd.speed.moved_at = now;
            // Lo que se estaba devolviendo (el mismo) ya no vuelve solo.
            for (int i = 0; i < DND_RETURNS; i++) {
                if (dnd_lifted.returns[i].key == key) dnd_lifted.returns[i].key = 0;
            }
        }
        if (ui_dnd.active) {
            // drag-data puede cambiar mientras tanto (el script).
            const char *data = markup_get_attribute(node, "drag-data");
            if (data) copy_text(ui_dnd.data, sizeof ui_dnd.data, data);
            float x = mouse.x - ui_dnd.grab.x, y = mouse.y - ui_dnd.grab.y;
            gesture_track(&ui_dnd.speed, ui_dnd.x, ui_dnd.y, x, y, now);
            ui_dnd.x = x;
            ui_dnd.y = y;
            m->dragging = m->lifted = true;
            m->lift_x = x;
            m->lift_y = y;
            lift_draw(clay_id, x, y);
            trama_animation_keep_running();
        }
        return;
    }
    for (int i = 0; i < DND_RETURNS; i++) {
        DndReturn *r = &dnd_lifted.returns[i];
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
    if (!ui_dnd.active || key == ui_dnd.key || ui_top_frame()->lifted || !dnd_accepts(node) ||
        (!markup_get_attribute(node, "ondrop") && !markup_get_attribute(node, "ondragenter") &&
         !markup_get_attribute(node, "ondragleave") && !ui_style_enabled(node, "drop-zone"))) {
        return;
    }
    if (!hovered || ui_dnd.dropping) return;
    ui_dnd.over_next = key;   // el más interior gana (se ven de fuera adentro)
    copy_text(ui_dnd.next_target, sizeof ui_dnd.next_target, markup_get_attribute(node, "id"));
    m->drop_over = true;
}

// Al empezar a construir el fotograma.
void ui_drag_frame_start(void) {
    ui_resize.released = false;
    dnd_lifted.draw_count = 0;
    for (int i = 0; i < DND_RETURNS; i++) dnd_lifted.returns[i].seen = false;
    if (ui_dnd.key && !ui_dnd.active && !ui_frame.events->mouse_down && !ui_frame.events->mouse_pressed) {
        memset(&ui_dnd, 0, sizeof ui_dnd);   // pulsado y soltado sin moverse: un clic
        return;
    }
    if (!ui_dnd.active) return;
    ui_dnd.over_before = ui_dnd.over;
    ui_dnd.over = ui_dnd.over_next;
    memcpy(ui_dnd.target, ui_dnd.next_target, sizeof ui_dnd.target);
    ui_dnd.over_next = 0;
    ui_dnd.next_target[0] = '\0';
    if (!ui_frame.events->mouse_down) ui_dnd.dropping = true;
}

// Al terminar: lo soltado empieza a volver a su sitio.
void ui_drag_frame_end(void) {
    // Los que vuelven y ya no están (el script los quitó): se olvidan.
    for (int i = 0; i < DND_RETURNS; i++) {
        if (dnd_lifted.returns[i].key && !dnd_lifted.returns[i].seen) dnd_lifted.returns[i].key = 0;
    }
    if (!ui_dnd.dropping) return;
    double now = trama_animation_frame_time();
    DndReturn *slot = &dnd_lifted.returns[0];
    for (int i = 0; i < DND_RETURNS; i++) {
        if (!dnd_lifted.returns[i].key) { slot = &dnd_lifted.returns[i]; break; }
    }
    *slot = (DndReturn){ .key = ui_dnd.key, .seen = true };
    gesture_release(&ui_dnd.speed, now);
    gesture_throw(&ui_dnd.speed, &slot->mx, &slot->my, ui_dnd.x, ui_dnd.y, ui_dnd.x, ui_dnd.y, now);
    memset(&ui_dnd, 0, sizeof ui_dnd);
    trama_animation_keep_running();
}

bool trama_ui_lifted(uint32_t element_id, float *x, float *y) {
    for (size_t i = 0; i < dnd_lifted.draw_count; i++) {
        if (dnd_lifted.draws[i].id == element_id) {
            *x = dnd_lifted.draws[i].x;
            *y = dnd_lifted.draws[i].y;
            return true;
        }
    }
    return false;
}

bool trama_ui_drag_info(TramaDragInfo *info) {
    if (!ui_dnd.active) return false;
    *info = (TramaDragInfo){
        .data = ui_dnd.data, .source = ui_dnd.source, .type = ui_dnd.type, .target = ui_dnd.over ? ui_dnd.target : "",
        .dropped = ui_dnd.dropping && ui_dnd.over != 0,
        .x = ui_frame.events ? ui_frame.events->mouse_position.x : 0.0f,
        .y = ui_frame.events ? ui_frame.events->mouse_position.y : 0.0f,
    };
    return true;
}

// Los eventos de arrastrar y soltar del elemento (tras los del ratón).
bool ui_dispatch_drag_events(const MarkupNode *node, const Motion *m, TramaScope *scope,
                                 char *error, size_t error_size) {
    // resize: soltado este fotograma.
    if (ui_resize.released && m->key && m->key == ui_resize.released_key &&
        !ui_dispatch_markup_event(node, "onresize", scope, error, error_size)) {
        return false;
    }
    if (!ui_dnd.active) return true;
    if (m->key == ui_dnd.key && ui_dnd.started) {
        ui_dnd.started = false;
        if (!ui_dispatch_markup_event(node, "ondragstart", scope, error, error_size)) return false;
    }
    if (m->key == ui_dnd.key && ui_dnd.dropping &&
        !ui_dispatch_markup_event(node, "ondragend", scope, error, error_size)) {
        return false;
    }
    if (!m->key || m->key == ui_dnd.key) return true;
    bool over = m->key == ui_dnd.over, before = m->key == ui_dnd.over_before;
    if (over && !before && !ui_dnd.dropping &&
        !ui_dispatch_markup_event(node, "ondragenter", scope, error, error_size)) {
        return false;
    }
    if (before && !over && !ui_dispatch_markup_event(node, "ondragleave", scope, error, error_size)) return false;
    if (over && ui_dnd.dropping && !ui_dispatch_markup_event(node, "ondrop", scope, error, error_size)) return false;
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

static ResizeSlot *resize_slot(uint64_t key, bool create) {
    ResizeSlot *oldest = &resized.slots[0];
    for (int i = 0; i < DRAG_SLOTS; i++) {
        if (resized.slots[i].key == key) {
            resized.slots[i].used = ++resized.clock;
            return &resized.slots[i];
        }
        if (resized.slots[i].used < oldest->used) oldest = &resized.slots[i];
    }
    if (!create) return NULL;
    *oldest = (ResizeSlot){ .key = key, .width = -1.0f, .height = -1.0f, .used = ++resized.clock };
    return oldest;
}

// Hasta dónde puede crecer un lado: de RESIZE_MIN al borde de la ventana.
static float resize_limit(float start, float viewport) {
    return fmaxf(RESIZE_MIN, viewport - start);
}

// ¿En qué zona de agarre está el ratón? 0 si en ninguna.
static char resize_zone(Clay_BoundingBox box, char mode) {
    Clay_Vector2 at = ui_frame.events->mouse_position;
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
    if (zone && !ui_resize.key && !ui_drag.active && !ui_dnd.active) ui_frame.cursor = resize_cursor(zone);
    if (zone && ui_frame.events->mouse_pressed && !ui_drag.active && !ui_dnd.active) {
        ui_resize = (ResizeState){
            .key = m->key, .axis = zone, .start = ui_frame.events->mouse_position,
            .from_width = element.boundingBox.width, .from_height = element.boundingBox.height,
        };
        ui_drag.blocked = true;   // no lo mueve ni lo coge (drag, draggable)
        ui_dnd.blocked = true;
    }
    Clay_BoundingBox box = element.found ? element.boundingBox : (Clay_BoundingBox){ 0 };
    float low_w = RESIZE_MIN, high_w = resize_limit(box.x, (float)ui_frame.width);
    float low_h = RESIZE_MIN, high_h = resize_limit(box.y, (float)ui_frame.height);
    ResizeSlot *slot = resize_slot(m->key, ui_resize.key == m->key);
    if (ui_resize.key == m->key && slot) {
        ui_frame.cursor = resize_cursor(ui_resize.axis);
        if (ui_frame.events->mouse_down) {
            float dx = ui_frame.events->mouse_position.x - ui_resize.start.x;
            float dy = ui_frame.events->mouse_position.y - ui_resize.start.y;
            if (ui_resize.axis != 'y') slot->width = clamp_range(ui_resize.from_width + dx, low_w, high_w);
            if (ui_resize.axis != 'x') slot->height = clamp_range(ui_resize.from_height + dy, low_h, high_h);
        } else {
            ui_resize.key = 0;
            ui_resize.released = true;
            ui_resize.released_key = m->key;
            ui_resize.width = slot->width >= 0.0f ? slot->width : element.boundingBox.width;
            ui_resize.height = slot->height >= 0.0f ? slot->height : element.boundingBox.height;
        }
    }
    if (!slot) return;
    if (slot->width >= 0.0f) d->layout.sizing.width = CLAY_SIZING_FIXED(clamp_range(slot->width, low_w, high_w));
    if (slot->height >= 0.0f) d->layout.sizing.height = CLAY_SIZING_FIXED(clamp_range(slot->height, low_h, high_h));
}

bool trama_ui_resize_info(float *width, float *height) {
    if (!ui_resize.released) return false;
    *width = ui_resize.width;
    *height = ui_resize.height;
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

// Un elemento recién abierto: lo que hace el ratón con él (resize, draggable,
// las zonas donde se suelta y drag).
void ui_apply_drag(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d, Motion *m,
                       bool hovered) {
    uint32_t parent_id = ui_top_frame()->clay_id;
    bool pressed = hovered && ui_frame.events->mouse_pressed;
    // Un control dentro de lo que se arrastra no lo mueve.
    if (pressed && (k->button || k->input || k->control || ui_style_enabled(node, "selectable"))) {
        ui_drag.blocked = true;
        ui_dnd.blocked = true;
    }
    if (pressed && m->drag_owner && m->drag_owner == ui_handle.key && ui_style_enabled(node, "drag-handle")) {
        if (ui_handle.draggable) {
            dnd_press(ui_handle.draggable, ui_handle.key, ui_handle.clay_id);
        } else {
            drag_begin(ui_handle.key, ui_handle.axis, ui_handle.clay_id, ui_handle.parent_id,
                       ui_handle.attach);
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
            if (pressed) ui_handle = (HandleOwner){ .key = m->key, .clay_id = clay_id, .draggable = node };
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
                ui_handle = (HandleOwner){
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
}

// Lo que mueve el ratón va con él, sin transición de layout por detrás.
Clay_TransitionProperty ui_drag_properties(const MarkupNode *node, const Motion *m) {
    Clay_TransitionProperty properties = CLAY_TRANSITION_PROPERTY_NONE;
    const char *mode = ui_style_attribute(node, "drag");
    if (ui_drag.key == m->key || (mode && strcmp(mode, "false") != 0)) properties |= CLAY_TRANSITION_PROPERTY_POSITION;
    if (ui_resize.key == m->key) properties |= CLAY_TRANSITION_PROPERTY_DIMENSIONS;
    return properties;
}
