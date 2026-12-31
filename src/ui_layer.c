// Encima de lo demás (position="absolute|fixed", top/right/bottom/left, z,
// anchor), movimiento del layout (layout, enter="expand" con las
// transiciones de Clay) y recortar (clip). Arrastrar, en ui_drag.c.
#include "ui_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static float side_value(const MarkupNode *node, const char *name, bool *found) {
    const char *text = ui_style_attribute(node, name);
    *found = false;
    if (!text) return 0.0f;
    char *end = NULL;
    float value = strtof(text, &end);
    *found = end != text && !*end && isfinite(value);
    return *found ? value : 0.0f;
}

static void apply_position(const MarkupNode *node, Clay_ElementDeclaration *d, Motion *m) {
    const OpenFrame *parent = ui_top_frame();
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
    Clay_BoundingBox box = { 0, 0, (float)ui_frame.width, (float)ui_frame.height };
    bool box_known = fixed || ui_parent_box(parent->clay_id, &box);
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

// Recién abierto (ya se sabe si el puntero está encima), antes de
// ui_apply_motion: capa, layout, recorte y arrastre.
void ui_apply_layer(const MarkupNode *node, const ElementKind *k, Clay_ElementDeclaration *d, Motion *m,
                    bool hovered) {
    apply_position(node, d, m);
    ui_apply_drag(node, k, d, m, hovered);
    ui_select_element(node, k, m, hovered);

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
    properties &= ~ui_drag_properties(node, m);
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
