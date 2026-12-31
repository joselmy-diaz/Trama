// Los <scroll> (ui_scroll): la rueda, también el paso al de fuera, y sus barras.
#include "ui_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

UiScroll ui_scroll;

// Los <scroll> del fotograma, para buscarlos por su id y para stick="bottom".
static struct { const MarkupNode *node; uint32_t id; } drawn[TRAMA_MAX_SCROLLS];
static size_t drawn_count;

// stick="bottom": hasta dónde llegaba cada uno. Si estaba ahí, sigue al final.
typedef struct { uint32_t id; float limit; } Stuck;
static Stuck stuck[TRAMA_MAX_SCROLLS];
static size_t stuck_count;

// onend: a quién le toca, y con qué alto de lo de dentro se avisó ya. Se avisa a
// una ventana del final, para que lo siguiente llegue antes que la persona.
typedef struct { uint32_t id; float told; bool due; } End;
static End ends[TRAMA_MAX_SCROLLS];
static size_t end_count;

// Lo pedido con trama.scroll. Lo que pide un evento (se atienden mientras se
// construye) espera un fotograma más: el que ya tiene lo que ese evento cambió.
#define REQUESTS_MAX 64
typedef struct { char *id; TramaScrollTo to; float pixels; bool wait; } ScrollRequest;
static ScrollRequest requests[REQUESTS_MAX];
static size_t request_count;
static char *missing[REQUESTS_MAX];
static size_t missing_count;
static bool building;
static pthread_mutex_t requests_lock = PTHREAD_MUTEX_INITIALIZER;   // un script puede pedirlo desde otro hilo

void trama_ui_scroll_to(const char *id, TramaScrollTo to, float pixels) {
    char *copy = id && *id ? strdup(id) : NULL;
    if (!copy) return;
    pthread_mutex_lock(&requests_lock);
    if (request_count == REQUESTS_MAX) {   // la más vieja se pierde
        free(requests[0].id);
        memmove(requests, requests + 1, --request_count * sizeof requests[0]);
    }
    requests[request_count++] = (ScrollRequest){ copy, to, pixels, building };
    pthread_mutex_unlock(&requests_lock);
}

char *trama_ui_scroll_missing(void) {
    pthread_mutex_lock(&requests_lock);
    char *id = missing_count ? missing[0] : NULL;
    if (id) memmove(missing, missing + 1, --missing_count * sizeof missing[0]);
    pthread_mutex_unlock(&requests_lock);
    return id;
}

void ui_scroll_frame_start(void) {
    drawn_count = 0;
    pthread_mutex_lock(&requests_lock);
    building = true;
    pthread_mutex_unlock(&requests_lock);
}

// Al abrir un <scroll>.
void ui_scroll_note(const MarkupNode *node, uint32_t id) {
    if (drawn_count == TRAMA_MAX_SCROLLS) return;
    drawn[drawn_count].node = node;
    drawn[drawn_count++].id = id;
}

static float scroll_limit(const Clay_ScrollContainerData *scroll) {
    return fmaxf(0.0f, scroll->contentDimensions.height - scroll->scrollContainerDimensions.height);
}

// Clay ya colocó este fotograma: el sitio nuevo se ve en el siguiente.
static void scroll_move(Clay_ScrollContainerData *scroll, float y) {
    if (fabsf(scroll->scrollPosition->y + y) < 0.01f) return;
    scroll->scrollPosition->y = -y;
    trama_animation_keep_running();
}

static void follow_bottom(void) {
    Stuck now[TRAMA_MAX_SCROLLS];
    size_t count = 0;
    for (size_t i = 0; i < drawn_count; i++) {
        const char *stick = ui_style_attribute(drawn[i].node, "stick");
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData((Clay_ElementId){ .id = drawn[i].id });
        if (!stick || strcmp(stick, "bottom") != 0 || !scroll.found || !scroll.scrollPosition) continue;
        const Stuck *before = NULL;
        for (size_t j = 0; j < stuck_count && !before; j++) if (stuck[j].id == drawn[i].id) before = &stuck[j];
        float limit = scroll_limit(&scroll);
        if (!before || -scroll.scrollPosition->y >= before->limit - 1.5f) scroll_move(&scroll, limit);
        now[count++] = (Stuck){ drawn[i].id, limit };
    }
    memcpy(stuck, now, count * sizeof now[0]);
    stuck_count = count;
}

static void note_ends(void) {
    End now[TRAMA_MAX_SCROLLS];
    size_t count = 0;
    for (size_t i = 0; i < drawn_count; i++) {
        if (!markup_get_attribute(drawn[i].node, "onend")) continue;
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData((Clay_ElementId){ .id = drawn[i].id });
        if (!scroll.found || !scroll.scrollPosition) continue;
        End end = { drawn[i].id, -1.0f, false };
        for (size_t j = 0; j < end_count; j++) if (ends[j].id == end.id) end.told = ends[j].told;
        float height = scroll.contentDimensions.height, view = scroll.scrollContainerDimensions.height;
        if (scroll_limit(&scroll) + scroll.scrollPosition->y > view) end.told = -1.0f;   // se alejó: otra vez, al volver
        else if (view > 0.0f && fabsf(end.told - height) > 0.5f) {
            end.told = height;
            end.due = true;
            trama_animation_keep_running();
        }
        now[count++] = end;
    }
    memcpy(ends, now, count * sizeof now[0]);
    end_count = count;
}

// Al construir: si a este <scroll> le toca onend.
bool ui_scroll_ended(uint32_t id) {
    for (size_t i = 0; i < end_count; i++) {
        if (ends[i].id != id || !ends[i].due) continue;
        ends[i].due = false;
        return true;
    }
    return false;
}

static bool scroll_request(const ScrollRequest *request) {
    for (size_t i = 0; i < drawn_count; i++) {
        const char *id = markup_get_attribute(drawn[i].node, "id");
        if (!id || strcmp(id, request->id) != 0) continue;
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData((Clay_ElementId){ .id = drawn[i].id });
        if (!scroll.found || !scroll.scrollPosition) return true;
        float limit = scroll_limit(&scroll);
        scroll_move(&scroll, request->to == TRAMA_SCROLL_TOP ? 0.0f :
                             request->to == TRAMA_SCROLL_BOTTOM ? limit : fminf(limit, fmaxf(0.0f, request->pixels)));
        return true;
    }
    return false;
}

// Con el layout hecho: los que siguen al final y lo pedido con trama.scroll.
void ui_scroll_frame_end(void) {
    follow_bottom();
    note_ends();
    pthread_mutex_lock(&requests_lock);
    building = false;
    size_t left = 0;
    for (size_t i = 0; i < request_count; i++) {
        if (requests[i].wait) {
            requests[i].wait = false;
            requests[left++] = requests[i];
            trama_animation_keep_running();
        } else if (scroll_request(&requests[i]) || missing_count == REQUESTS_MAX) {
            free(requests[i].id);
        } else {
            missing[missing_count++] = requests[i].id;
        }
    }
    request_count = left;
    pthread_mutex_unlock(&requests_lock);
}

void ui_scroll_reset(void) {
    pthread_mutex_lock(&requests_lock);
    for (size_t i = 0; i < request_count; i++) free(requests[i].id);
    for (size_t i = 0; i < missing_count; i++) free(missing[i]);
    request_count = missing_count = 0;
    building = false;
    pthread_mutex_unlock(&requests_lock);
    drawn_count = stuck_count = end_count = 0;
}

size_t trama_ui_get_scrollbar_info(TramaScrollbarInfo *items, size_t capacity) {
    if (!items) {
        return 0;
    }
    size_t count = 0;
    for (size_t i = 0; i < ui_scroll.count && count < capacity; i++) {
        Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(ui_scroll.ids[i]);
        Clay_ElementData element = Clay_GetElementData(ui_scroll.ids[i]);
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
            .id = ui_scroll.ids[i],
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
        for (size_t j = 0; j < ui_scroll.count; j++) {
            if (pointer_over_id->id == ui_scroll.ids[j].id) {
                hovered_scrolls[hovered_scroll_count++] = ui_scroll.ids[j];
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

    // Arrastrar para seleccionar texto no desplaza lo de debajo.
    if (ui_selection.dragging || ui_field.selecting) enable_drag_scrolling = false;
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

// El <scroll> más interior bajo el ratón, con el layout del fotograma anterior
// (0: ninguno). Al empezar a construir el fotograma.
uint32_t ui_scroll_at_pointer(void) {
    uint32_t found = 0;
    for (size_t i = 0; i < ui_scroll.drawn; i++) {
        if (Clay_PointerOver(ui_scroll.ids[i])) found = ui_scroll.ids[i].id;
    }
    return found;
}

// Al seleccionar con el ratón pegado a un borde del <scroll> (o fuera), se
// desplaza hacia ahí: más deprisa cuanto más lejos.
void ui_autoscroll(uint32_t scroll_id, float y) {
    const float edge = 12.0f, fastest = 1600.0f;   // px y px/s
    if (!scroll_id) return;
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData((Clay_ElementId){ .id = scroll_id });
    Clay_ElementData view = Clay_GetElementData((Clay_ElementId){ .id = scroll_id });
    if (!scroll.found || !scroll.scrollPosition || !view.found) return;
    float top = view.boundingBox.y + edge, bottom = view.boundingBox.y + view.boundingBox.height - edge;
    float beyond = y < top ? y - top : y > bottom ? y - bottom : 0.0f;
    float limit = fmaxf(0.0f, scroll.contentDimensions.height - scroll.scrollContainerDimensions.height);
    if (beyond == 0.0f || limit == 0.0f) return;
    float speed = fminf(fastest, fmaxf(-fastest, beyond * 10.0f));
    float next = scroll.scrollPosition->y - speed * trama_animation_frame_delta();
    scroll.scrollPosition->y = fminf(0.0f, fmaxf(-limit, next));
    trama_animation_keep_running();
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
                ui_point_in_box(scrollbars[i].track, events->mouse_position) &&
                Clay_PointerOver(scrollbars[i].id)) {
                hit = &scrollbars[i];
            }
        }
        if (hit) {
            ui_scroll.bar_id = hit->id;
            ui_scroll.bar_dragging = true;
            started_drag = true;
            ui_scroll.bar_offset = ui_point_in_box(hit->thumb, events->mouse_position)
                ? events->mouse_position.y - hit->thumb.y
                : hit->thumb.height / 2.0f;
        }
    }

    if (!ui_scroll.bar_dragging) {
        return false;
    }

    const TramaScrollbarInfo *dragged = NULL;
    for (size_t i = 0; i < count; i++) {
        if (scrollbars[i].id.id == ui_scroll.bar_id.id) {
            dragged = &scrollbars[i];
            break;
        }
    }
    if (!dragged || dragged->thumb.height <= 0.0f) {
        ui_scroll.bar_dragging = false;
        ui_scroll.bar_id = (Clay_ElementId){ 0 };
        return false;
    }

    if (events->mouse_down || events->mouse_released || started_drag) {
        float available_track = dragged->track.height - dragged->thumb.height;
        float max_scroll = dragged->content_height - dragged->viewport_height;
        float progress = available_track > 0.0f
            ? (events->mouse_position.y - ui_scroll.bar_offset -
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
        ui_scroll.bar_dragging = false;
        ui_scroll.bar_id = (Clay_ElementId){ 0 };
    }
    return captured;
}
