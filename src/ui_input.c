// Los <input> (también casilla y range) y <textarea>: su estilo, su contenido y
// usar los controles. Lee ui_field (el que tiene el foco); editarlo, en ui_field.c.
#include "ui_internal.h"

#include "theme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------- estilos

#define CHECKBOX_SIZE 20.0f
#define RANGE_HEIGHT 20.0f
#define RANGE_TRACK 6.0f

bool ui_read_input_style(const MarkupNode *node, TramaScope *scope, ElementStyle *st,
                         char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = binding ? ui_input_text(node, scope) : NULL;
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
    bool focused = ui_input_has_focus(node, scope);
    size_t caret = ui_field.caret < length ? ui_field.caret : length;
    if (multiline) {
        // Solo el que tiene el foco necesita medidas (para seguir al cursor).
        st->line_height = ui_measure_line_height(size);
        const char *colors = focused ? ui_textarea_colors(node, scope) : NULL;
        if (colors) {
            // Con colores, las líneas y anchos incluyen el texto virtual.
            ui_measure_colored_field(colors, value, caret, ui_field.wrap_width, st);
        } else if (focused) {
            UiLines lines = ui_wrap_lines(value, length, ui_field.wrap_width, size);
            size_t line = ui_line_of(lines, caret), start = lines.starts[line];
            st->input_caret_y = (float)line * st->line_height;
            st->input_caret_width = ui_measure_text_prefix(value + start, caret - start, size);
            float widest = 0.0f;
            for (size_t i = 0; i < lines.count && ui_field.wrap_width <= 0.0f; i++) {
                size_t end = ui_line_end(lines, value, length, i);
                widest = fmaxf(widest, ui_measure_text_prefix(value + lines.starts[i], end - lines.starts[i], size));
            }
            st->input_text_width = widest;
        }
        if (ui_field.wrap_width > 0.0f && focused) st->input_caret_width = st->input_text_width = 0.0f;   // cabe a lo ancho
    } else if (trama_input_spec(node).type == TRAMA_INPUT_TYPE_PASSWORD) {
        const char *mask = trama_input_mask(value);
        st->input_text_width = ui_measure_text_prefix(mask, strlen(mask), size);
        st->input_caret_width = ui_measure_text_prefix(mask, trama_input_mask_offset(value, caret), size);
    } else {
        if (trama_input_spec(node).type == TRAMA_INPUT_TYPE_COLOR) st->lead = COLOR_SWATCH + COLOR_SWATCH_GAP;
        st->input_text_width = ui_measure_text_prefix(value, length, size);
        st->input_caret_width = ui_measure_text_prefix(value, caret, size);
    }
    bool is_placeholder = value[0] == '\0' && markup_get_attribute(node, "placeholder") != NULL;
    if (focused) ui_field.placeholder = is_placeholder;
    if (is_placeholder) {
        st->input_text_width = 0.0f;
        st->input_caret_width = 0.0f;
    }
    return true;
}

// <input type="checkbox"> y <input type="range">: `color` es el de lo marcado.
bool ui_read_control_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope, ElementStyle *st,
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

// Una línea de un <textarea>: su propio texto, con la parte de la selección
// y el cursor que le toca. Las posiciones son del texto entero.
// `soft`: se partió sin '\n', y el cursor en su final es de la línea de abajo.
static bool emit_textarea_line(const MarkupNode *node, const char *line, size_t length, size_t offset, bool soft,
                               Clay_Color color, uint16_t font_size, bool focused,
                               char *error, size_t error_size) {
    static const char blank[] = " ";   // una línea vacía también ocupa su alto
    TramaTextRenderState *state = ui_next_text_state(error, error_size);
    if (!state) return false;
    bool caret = focused && ui_field.caret >= offset && ui_field.caret + soft <= offset + length;
    const char *chars = length ? line : blank;
    *state = (TramaTextRenderState){
        .node = node,
        .source_text = chars,
        .source_length = length,
        .source_offset = offset,
        .selection_start = focused ? ui_selection_low() : 0,
        .selection_end = focused ? ui_selection_high() : 0,
        .font_size = font_size,
        .font_id = ui_text.font_id,
        .selectable = true,
        .input = true,
        .caret = caret,
        .caret_offset = caret ? ui_field.caret - offset : 0,
    };
    Clay_String text = { .isStaticallyAllocated = false, .length = (int32_t)(length ? length : 1), .chars = chars };
    Clay__OpenTextElement(text, (Clay_TextElementConfig){
        .userData = state,
        .textColor = color,
        .fontSize = font_size,
        .fontId = ui_text.font_id,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
        .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    });
    return true;
}

static bool emit_textarea_lines(const MarkupNode *node, const char *value, Clay_Color color,
                                uint16_t font_size, float wrap_width, bool focused,
                                char *error, size_t error_size) {
    size_t length = strlen(value);
    UiLines lines = ui_wrap_lines(value, length, wrap_width, font_size);
    for (size_t i = 0; i < lines.count; i++) {
        size_t start = lines.starts[i], end = ui_line_end(lines, value, length, i);
        bool soft = i + 1 < lines.count && lines.starts[i + 1] == end;
        if (!emit_textarea_line(node, value + start, end - start, start, soft, color, font_size, focused,
                                error, error_size)) {
            return false;
        }
    }
    return true;
}

// Una pieza de un control: sin contenido ni eventos propios.
static void emit_piece(Clay_SizingAxis width, float height, Clay_Color color, Clay_Color border, float radius) {
    Clay_ElementDeclaration d = { 0 };
    d.layout.sizing = (Clay_Sizing){ width, CLAY_SIZING_FIXED(height) };
    d.backgroundColor = ui_faded(color, ui_inherited_opacity());
    d.cornerRadius = ui_uniform_radius(radius);
    if (border.a > 0.0f) {
        d.border.color = ui_faded(border, ui_inherited_opacity());
        d.border.width = (Clay_BorderWidth){ 1, 1, 1, 1, 0 };
    }
    Clay__OpenElement();
    Clay__ConfigureOpenElement(d);
    Clay__CloseElement();
}

bool ui_emit_check_mark(const ElementStyle *st, char *error, size_t error_size) {
    if (!st->checked) return true;
    CheckDraw *check = ui_frame_draws_add(&ui_draws.checks);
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
    check->draw = (TramaCanvasDraw){ check->points, CHECK_POINTS, ui_inherited_opacity(), NULL, 0 };
    Clay_ElementDeclaration d = { 0 };
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_FIXED(st->width), CLAY_SIZING_FIXED(st->height) };
    d.custom.customData = &check->draw;
    Clay__OpenElement();
    Clay__ConfigureOpenElement(d);
    Clay__CloseElement();
    return true;
}

// La pista (lo recorrido y lo que falta) con el mando entre las dos. Los dos
// trozos suman el ancho sin el mando: ui_build_declaration se lo quita por la
// derecha, y el mando lo vuelve a ocupar.
void ui_emit_range_content(const MarkupNode *node, const TramaScope *scope, const ElementStyle *st) {
    TramaInputSpec spec = trama_input_spec(node);
    const char *value = trama_scope_get(scope, markup_get_attribute(node, "bind"));
    float fraction = (float)trama_input_fraction(&spec, value ? value : "");
    Clay_Color none = { 0, 0, 0, 0 };
    float thumb = fminf(RANGE_THUMB, st->height), track = fminf(RANGE_TRACK, st->height);
    emit_piece(CLAY_SIZING_PERCENT(fraction), track, st->text_color, none, track / 2.0f);
    emit_piece(CLAY_SIZING_FIXED(RANGE_THUMB), thumb, st->text_color, none, thumb / 2.0f);
    emit_piece(CLAY_SIZING_PERCENT(1.0f - fraction), track, trama_theme_get()->input_border, none, track / 2.0f);
}

bool ui_emit_input_content(const MarkupNode *node, TramaScope *scope, const ElementStyle *st,
                           bool hovered, char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    Clay_Color text_color = st->text_color;
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = trama_scope_get(scope, binding);
    bool multiline = strcmp(node->name, "textarea") == 0;
    TramaInputSpec spec = multiline ? (TramaInputSpec){ 0 } : trama_input_spec(node);
    if (hovered && ui_frame.events->mouse_clicked) {
        // El sitio exacto del clic lo pone trama_ui_end_frame (ya con el texto colocado).
        ui_focus_input(node, scope, value, false);
        ui_field.selecting = true;
    }
    bool focused = ui_input_has_focus(node, scope);
    float wrap_width = multiline ? ui_wrap_width(node, st) : 0.0f;
    if (focused) {
        ui_field.wrap_width = wrap_width;
        // El nodo cambia si el documento se reconstruye: el foco va por id o, sin él, por bind.
        ui_field.node = node;
        ui_field.multiline = multiline;
        ui_field.font_size = st->font_size;
        ui_field.font_id = ui_text.font_id;
        ui_field.spec = spec;
        ui_field.spec.min_text = ui_field.spec.max_text = NULL;
        value = ui_focused_text(scope);
    }
    if (spec.type == TRAMA_INPUT_TYPE_COLOR) {
        Clay_Color sample = { 0, 0, 0, 0 };
        if (value[0] && trama_input_valid(&spec, value)) (void)trama_parse_color(value, &sample);
        emit_piece(CLAY_SIZING_FIXED(COLOR_SWATCH), COLOR_SWATCH, sample, theme->input_border, 4.0f);
    }
    const char *colors = multiline && value[0] ? ui_textarea_colors(node, scope) : NULL;
    if (colors) {
        text_color = ui_faded(trama_color_readable(text_color, ui_backdrop()), ui_inherited_opacity());
        return ui_emit_colored_field(node, colors, value, text_color, st, wrap_width, focused, error, error_size);
    }
    if (multiline && value[0]) {
        text_color = ui_faded(trama_color_readable(text_color, ui_backdrop()), ui_inherited_opacity());
        return emit_textarea_lines(node, value, text_color, st->font_size, wrap_width, focused, error, error_size);
    }
    bool has_value = value[0] != '\0';
    size_t lo = ui_selection_low();
    size_t hi = ui_selection_high();
    size_t selection_start = focused && has_value ? lo : 0;
    size_t selection_end = focused && has_value ? hi : 0;
    size_t caret = has_value ? ui_field.caret : 0;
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
    text_color = ui_faded(trama_color_readable(text_color, ui_backdrop()), ui_inherited_opacity());
    return ui_emit_plain_text(value, node, text_color, st->font_size,
                           selection_start, selection_end, focused, caret, true, error, error_size);
}

static uint64_t dragged_range;   // el <input type="range"> que se arrastra (0: ninguno)

// <input type="checkbox"> y <input type="range">: un clic, arrastrar o el
// teclado con el foco cambian la variable (y avisan con onChange).
bool ui_use_control(const MarkupNode *node, const ElementKind *k, const ElementStyle *st, const Motion *m,
                    TramaScope *scope, bool hovered, char *error, size_t error_size) {
    const TramaEventState *events = ui_frame.events;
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
            ui_focus.button = m->key;   // las flechas siguen donde lo dejó el ratón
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
    ui_field.event_value = text;
    bool ok = ui_dispatch_markup_event(node, "onChange", scope, error, error_size);
    ui_field.event_value = NULL;
    return ok;
}
