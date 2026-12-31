// Lo que cambia en un elemento con el puntero, el foco y el tiempo: estados
// (hover:, active:, focus:...), transiciones, borde y anillo, transformaciones,
// animate, enter, exit, sombra y opacidad. Apunta en ui_draws.
#include "ui_internal.h"

#include "theme.h"

#include <stdio.h>
#include <stdlib.h>

bool ui_motion_begin(const MarkupNode *node, Motion *m, char *error, size_t error_size) {
    *m = (Motion){ .key = ui_next_element_key(node) };
    m->replay = ui_top_frame()->replay || trama_animation_replay_wanted(m->key);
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
        : ui_frame.events->mouse_down ? MARKUP_STATE_ACTIVE : MARKUP_STATE_HOVER;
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
    if (m->selected) {
        const char *value = markup_get_state_attribute(node, MARKUP_STATE_SELECTED, name);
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
    return own * animated * ui_inherited_opacity();
}

Clay_Color ui_faded(Clay_Color color, float opacity) {
    color.a *= opacity;
    return color;
}

// ¿Cambia `name` en algún estado (hover:, active:, focus:, dragging:, drop: o selected:)?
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
        ui_focus.ring.width = ring_width ? strtof(ring_width, NULL) : 2.0f;
        ui_focus.ring.gap = ui_backdrop();
        ui_focus.ring.color = trama_color_readable(theme->input_border_focused, ui_backdrop());
        if (ring_color) (void)trama_parse_color(ring_color, &ui_focus.ring.color);
        ui_focus.ring.id = ui_focus.ring.width >= 1.0f ? Clay_GetOpenElementId() : 0;
    }
    if (field_focus && k->pressable && !own_border) {
        field_focus = false;
        if (!bordered) {
            base = target = (Clay_Color){ 0, 0, 0, 0 };
            width = 1.0f;
        }
    }
    if (field_focus) {
        if (!color_text) target = k->input && ui_field.rejected ? theme->danger : theme->input_border_focused;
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
    if (ui_focus.ring.id && ui_focus.ring.id == Clay_GetOpenElementId() && w == 0) {   // border-0
        w = 1;
        d->border.color = (Clay_Color){ 0, 0, 0, 0 };
    }
    d->border.width = (Clay_BorderWidth){ w, w, w, w, 0 };
}

bool trama_ui_transform(uint32_t element_id, TramaTransform *transform) {
    for (size_t i = 0; i < ui_draws.transforms.count; i++) {
        const TransformDraw *draw = ui_frame_draws_at(&ui_draws.transforms, i);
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
// queda algo, el elemento abierto se apunta en ui_draws.transforms y lleva un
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
                      presence != TRAMA_PRESENCE_NONE ? ui_frame_draws_add(&ui_draws.exits) : NULL;
    if (exits) {
        *exits = (ExitDraw){
            .id = Clay_GetOpenElementId(), .presence = presence,
            .transition = trama_presence_transition(&m->transition, true),
        };
    }
    TransformDraw *moved = transform_is_identity(&transform) ? NULL : ui_frame_draws_add(&ui_draws.transforms);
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
    for (size_t i = 0; i < ui_draws.exits.count; i++) {
        const ExitDraw *draw = ui_frame_draws_at(&ui_draws.exits, i);
        if (draw->id == element_id) {
            *presence = draw->presence;
            *transition = draw->transition;
            return true;
        }
    }
    return false;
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
    TramaShadowDraw *draw = ui_frame_draws_add(&ui_draws.shadows);
    if (!draw) return;
    *draw = (TramaShadowDraw){
        .offset_y = shadow.offset_y, .blur = shadow.blur, .spread = shadow.spread,
        .color = ui_faded(trama_shadow_color(&shadow, color), opacity),
    };
    d->userData = draw;
    // Clay solo da el fondo (y con él el userData) si tiene algo de color;
    // el renderer no pinta un alfa tan pequeño.
    if (d->backgroundColor.a <= 0.0f) d->backgroundColor.a = 0.01f;
}

// Seleccionado en un <selection> y sin ningún selected: que diga cómo se ve.
static bool plain_selected(const MarkupNode *node, const Motion *m) {
    if (!m->selected) return false;
    for (size_t i = 0; i < node->attribute_count; i++) {
        if (markup_attribute_state(node->attributes[i].name) == MARKUP_STATE_SELECTED) return false;
    }
    return true;
}

// Ya se sabe si el puntero está encima: colores del estado (hover:/active:/
// focus:, o los del tema en un botón), borde, sombra, opacidad y
// transiciones. Cambia la declaración; quien llama configura el elemento
// después, una sola vez (configurar dos veces un elemento que recorta apila
// su recorte dos veces en Clay, y lo que viene detrás deja de recibir el
// puntero). Devuelve la opacidad efectiva.
float ui_apply_motion(const MarkupNode *node, const ElementKind *k, ElementStyle *st,
                      Clay_ElementDeclaration *d, Motion *m, bool hovered) {
    motion_set_pointer(m, hovered);
    const char *fill = k->rect || k->separator ? "color" : "background";
    Clay_Color background = d->backgroundColor;
    if (k->button && hovered && !motion_state_value(node, m, "background")) {
        const TramaTheme *theme = trama_theme_get();
        bool custom_background = ui_style_attribute(node, "background") != NULL;
        background = custom_background
            ? trama_color_adjust(st->background, ui_frame.events->mouse_down ? -0.16f : 0.12f)
            : (ui_frame.events->mouse_down ? theme->button_pressed : theme->button_hover);
    }
    bool marked = plain_selected(node, m);
    if (marked) {   // el color de selección encima del suyo
        Clay_Color mark = trama_theme_get()->selection;
        background = background.a > 0.0f ? trama_color_over(mark, background) : mark;
    }
    background = motion_color(node, m, fill, TRAMA_ANIMATED_BACKGROUND, background);
    if (k->button || k->input || k->control || k->text) {
        st->text_color = motion_color(node, m, "color", TRAMA_ANIMATED_COLOR, st->text_color);
    }
    apply_border(node, k, d, m);
    if (marked && k->image) {   // una imagen tapa su fondo: se marca con el borde
        d->border.color = trama_theme_get()->primary;
        d->border.width = (Clay_BorderWidth){ 3, 3, 3, 3, 0 };
    }
    float opacity = motion_opacity(node, m, apply_transform(node, d, m));
    d->backgroundColor = ui_faded(background, opacity);
    d->border.color = ui_faded(d->border.color, opacity);
    if (m->focused) ui_focus.ring.color = ui_faded(ui_focus.ring.color, opacity);
    if (!k->image && !k->spacer && !k->separator) apply_shadow(node, d, m, opacity);
    if (k->image && opacity < 1.0f) {
        // En <image> y <video> el fondo es el tinte: blanco con alfa = opacidad (render_image_command).
        d->backgroundColor = (Clay_Color){ 255, 255, 255, 255.0f * opacity };
    }
    if (k->canvas && d->custom.customData) ((TramaCanvasDraw *)d->custom.customData)->opacity = opacity;
    return opacity;
}
