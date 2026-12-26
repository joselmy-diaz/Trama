// Los <scroll> (ui_scroll): la rueda, también el paso al de fuera, y sus barras.
#include "ui_internal.h"

#include <math.h>

UiScroll ui_scroll;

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
