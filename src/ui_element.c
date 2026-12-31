// Un elemento del documento: su tipo, su estilo, su tamaño y su declaración de
// Clay, y el contenido de <text> y <button>. Los <input>, en ui_input.c.
#include "ui_internal.h"

#include "image.h"
#include "theme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

ElementKind ui_element_kind(const char *name) {
    ElementKind k = { 0 };
    k.text = strcmp(name, "text") == 0;
    k.button = strcmp(name, "button") == 0;
    k.textarea = strcmp(name, "textarea") == 0;
    k.input = strcmp(name, "input") == 0 || k.textarea;   // <textarea> es un campo de varias líneas
    k.grid = strcmp(name, "grid") == 0;
    k.spacer = strcmp(name, "spacer") == 0;
    k.separator = strcmp(name, "separator") == 0;
    k.row = strcmp(name, "row") == 0;
    k.rect = strcmp(name, "rect") == 0;
    k.video = strcmp(name, "video") == 0;
    k.image = strcmp(name, "image") == 0 || k.video;
    k.scroll = strcmp(name, "scroll") == 0;
    k.outlet = strcmp(name, "outlet") == 0;
    k.canvas = strcmp(name, "canvas") == 0;
    k.selection = strcmp(name, "selection") == 0;
    k.container = strcmp(name, "ui") == 0 || strcmp(name, "column") == 0 ||
        k.row || k.scroll || k.grid || k.outlet || k.selection;
    return k;
}

ElementStyle ui_default_style(const ElementKind *k) {
    const TramaTheme *theme = trama_theme_get();
    return (ElementStyle) {
        .background = { 0, 0, 0, 0 },
        .text_color = theme->text,
        .padding = k->input ? 8.0f : (k->button ? 10.0f : 0.0f),
        .height = k->input && !k->textarea ? 40.0f : 0.0f,
        .radius = (k->input || k->button) ? 8.0f : 0.0f,
        .thickness = 1.0f,
    };
}

static bool open_element_with_attribute_id(const MarkupNode *node) {
    const char *id = markup_get_attribute(node, "id");
    if (!id) return false;
    Clay_String id_string = { .isStaticallyAllocated = false, .length = (int32_t)strlen(id), .chars = id };
    Clay_ElementId element_id = Clay_GetElementId(id_string);
    Clay__OpenElementWithId(element_id);
    return true;
}

// Un campo o un botón con solo texto y poco alto (h-7): si la línea no cabe con
// su relleno, el de arriba y el de abajo ceden por igual. Si no, el texto
// quedaría abajo y cortado.
static void fit_vertical_padding(const MarkupNode *node, const ElementKind *k, ElementStyle *st) {
    float size = trama_theme_get()->button_text_size;
    if (k->input && !k->textarea) {
        size = st->font_size;
    } else if (k->button) {
        for (const MarkupNode *child = node->children; child; child = child->next) {
            if (child->type != MARKUP_NODE_TEXT) return;
        }
        (void)ui_style_number(node, "size", size, &size);
    } else {
        return;
    }
    float sides = st->pad_top + st->pad_bottom;
    if (st->height <= 0.0f || sides <= 0.0f || size < 1.0f || size > 256.0f) return;
    float room = fmaxf(0.0f, st->height - ui_measure_line_height((uint16_t)size));
    if (room >= sides) return;
    st->pad_top = floorf(st->pad_top * room / sides);
    st->pad_bottom = room - st->pad_top;
}

// <text>: una caja (fondo, relleno, borde, sombra... como las demás) con el
// texto dentro.
bool ui_emit_text_element(const MarkupNode *node, TramaScope *scope, char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    float font_size = theme->default_text_size;
    Clay_Color text_color = theme->text;
    if (!ui_style_number(node, "size", theme->default_text_size, &font_size) ||
        font_size < 1.0f || font_size > 256.0f ||
        !ui_style_color(node, "color", text_color, &text_color)) {
        snprintf(error, error_size, "invalid text style (line %u)", node->line);
        return false;
    }
    const char *binding = markup_get_attribute(node, "bind");
    const char *bound_value = binding ? trama_scope_get(scope, binding) : NULL;
    if (binding && !bound_value) {
        snprintf(error, error_size, "variable not declared in bind: '%s'", binding);
        return false;
    }
    ElementKind k = { .text = true };
    k.pressable = ui_is_pressable(node, &k);
    ElementStyle st = ui_default_style(&k);
    Clay_ElementDeclaration declaration;
    Motion motion;
    if (!ui_read_element_style(node, &k, scope, &st, error, error_size) ||
        !ui_build_declaration(node, &k, &st, scope, &declaration, error, error_size) ||
        !ui_motion_begin(node, &motion, error, error_size)) {
        return false;
    }
    if (!open_element_with_attribute_id(node)) Clay__OpenElement();
    if (k.pressable) ui_update_focus(node, &k, scope, &motion);
    bool hovered = Clay_Hovered();
    ui_note_cursor(node, &k, &motion, hovered);
    st.text_color = text_color;
    ui_apply_layer(node, &k, &declaration, &motion, hovered);
    float opacity = ui_apply_motion(node, &k, &st, &declaration, &motion, hovered);
    Clay__ConfigureOpenElement(declaration);
    ui_backdrop_push(declaration.backgroundColor, opacity, motion.key, motion.replay);
    ui_layer_frame(&motion);
    text_color = ui_faded(trama_color_readable(st.text_color, ui_backdrop()), opacity);
    bool selectable = ui_style_enabled(node, "selectable");
    bool clicked = hovered && ui_frame.events->mouse_clicked;
    // Dónde empieza la selección lo pone ui_selection_end_frame.
    if (clicked) ui_clear_focus_and_selection();
    size_t first_state = ui_text.state_count;
    if (!ui_dispatch_element_events(node, motion.key, hovered, true, scope, error, error_size) ||
        !ui_dispatch_focus_events(node, &k, &motion, scope, error, error_size) ||
        !ui_dispatch_select_events(node, &motion, scope, error, error_size)) {
        ui_backdrop_pop();
        Clay__CloseElement();
        return false;
    }
    bool underline = ui_style_enabled(node, "underline");
    bool ok = true;
    if (ui_style_enabled(node, "ansi")) {
        ok = ui_emit_ansi_text(node, bound_value, text_color, (uint16_t)font_size, selectable, error, error_size);
    } else if (bound_value) {
        ok = ui_emit_text_run(bound_value, node, 0, text_color, (uint16_t)font_size,
                           underline, selectable, error, error_size);
    } else {
        size_t source_offset = 0;
        for (const MarkupNode *child = node->children; child && ok; child = child->next) {
            ok = ui_emit_text_run(child->text, node, source_offset, text_color, (uint16_t)font_size,
                               underline, selectable, error, error_size);
            source_offset += strlen(child->text);
        }
    }
    ui_backdrop_pop();
    if (ok && selectable) ui_selection_note(node, scope, motion.key, hovered, first_state);
    ui_close_element(ui_free_axis(node, "width", &declaration), ui_free_axis(node, "height", &declaration));
    return ok;
}

// <image> y <video>: el tamaño del recurso, o el pedido manteniendo la proporción.
static bool read_media_size(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    const TramaImageResource *image = node->render_data;
    if (!image) {
        snprintf(error, error_size, "<%s> resource not loaded (line %u)", node->name, node->line);
        return false;
    }
    float original_width = (float)image->width;
    float original_height = (float)image->height;
    const char *width_attribute = ui_style_attribute(node, "width");
    const char *height_attribute = ui_style_attribute(node, "height");
    if (width_attribute && !ui_style_number(node, "width", original_width, &st->width)) {
        snprintf(error, error_size, "invalid <%s> width (line %u)", node->name, node->line);
        return false;
    }
    if (height_attribute && !ui_style_number(node, "height", original_height, &st->height)) {
        snprintf(error, error_size, "invalid <%s> height (line %u)", node->name, node->line);
        return false;
    }
    if (!width_attribute && !height_attribute) {
        st->width = original_width;
        st->height = original_height;
    } else if (width_attribute && !height_attribute) {
        st->height = st->width * original_height / original_width;
    } else if (!width_attribute && height_attribute) {
        st->width = st->height * original_width / original_height;
    }
    if (st->width <= 0.0f || st->height <= 0.0f || st->width > 65535.0f || st->height > 65535.0f) {
        snprintf(error, error_size, "invalid resulting <%s> size (line %u)", node->name, node->line);
        return false;
    }
    return true;
}

static bool read_separator_style(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    const char *orientation = ui_style_attribute(node, "orientation");
    st->separator_vertical = orientation && strcmp(orientation, "vertical") == 0;
    if (!ui_style_color(node, "color", trama_theme_get()->separator, &st->background) ||
        !ui_style_number(node, "thickness", 1.0f, &st->thickness)) {
        snprintf(error, error_size, "invalid <separator> style (line %u)", node->line);
        return false;
    }
    return true;
}

static bool read_rect_style(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    if (!ui_style_color(node, "color", trama_theme_get()->rect, &st->background) ||
        !ui_style_number(node, "width", 120.0f, &st->width) ||
        !ui_style_number(node, "height", 48.0f, &st->height) ||
        !ui_style_number(node, "radius", 0.0f, &st->radius)) {
        snprintf(error, error_size, "invalid <rect> style (line %u)", node->line);
        return false;
    }
    return true;
}

// Contenedores y botones: fondo, relleno, separación, radio y tamaño.
static bool read_box_style(const MarkupNode *node, const ElementKind *k, ElementStyle *st,
                           char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    Clay_Color fallback = k->button ? theme->button : (k->outlet ? theme->surface : st->background);
    if (!ui_style_color(node, "background", fallback, &st->background) ||
        !ui_style_number(node, "padding", st->padding, &st->padding) ||
        !ui_style_number(node, "gap", st->gap, &st->gap) ||
        (k->button && !ui_style_color(node, "color", theme->button_text, &st->text_color)) ||
        !ui_style_number(node, "radius", st->radius, &st->radius)) {
        snprintf(error, error_size, "invalid container style (line %u)", node->line);
        return false;
    }
    // Un botón sin color propio usa el color de texto que más contraste.
    if (k->button && !ui_style_attribute(node, "color") &&
        trama_color_contrast(theme->text, st->background) > trama_color_contrast(st->text_color, st->background)) {
        st->text_color = theme->text;
    }
    (void)ui_style_number(node, "width", 0.0f, &st->width);
    (void)ui_style_number(node, "height", 0.0f, &st->height);
    return true;
}

// Relleno por lados: padding-top... y si no, padding.
static bool read_padding_sides(const MarkupNode *node, ElementStyle *st, char *error, size_t error_size) {
    if (!ui_style_number(node, "padding-top", st->padding, &st->pad_top) ||
        !ui_style_number(node, "padding-right", st->padding, &st->pad_right) ||
        !ui_style_number(node, "padding-bottom", st->padding, &st->pad_bottom) ||
        !ui_style_number(node, "padding-left", st->padding, &st->pad_left)) {
        snprintf(error, error_size, "invalid padding (line %u)", node->line);
        return false;
    }
    return true;
}

bool ui_read_element_style(const MarkupNode *node, const ElementKind *k, TramaScope *scope,
                           ElementStyle *st, char *error, size_t error_size) {
    bool ok;
    if (k->input) ok = ui_read_input_style(node, scope, st, error, error_size);
    else if (k->control) ok = ui_read_control_style(node, k, scope, st, error, error_size);
    else if (k->spacer) return true;
    else if (k->image) return read_media_size(node, st, error, error_size);
    else if (k->separator) return read_separator_style(node, st, error, error_size);
    else if (k->rect) return read_rect_style(node, st, error, error_size);
    else ok = read_box_style(node, k, st, error, error_size);
    if (!ok || !read_padding_sides(node, st, error, error_size)) return false;
    fit_vertical_padding(node, k, st);
    return true;
}

// ---------------------------------------------------------------- declaración

static Clay_Sizing base_sizing(const MarkupNode *node, const ElementKind *k, const ElementStyle *st) {
    bool has_width = ui_style_attribute(node, "width") != NULL;
    bool has_height = ui_style_attribute(node, "height") != NULL;
    if (k->rect || k->image) {
        return (Clay_Sizing){ CLAY_SIZING_FIXED(st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->text) {   // sin decirlo, lo que mide el texto
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width) : CLAY_SIZING_FIT(0),
            has_height ? ui_style_sizing(node, "height", st->height) : CLAY_SIZING_FIT(0),
        };
    }
    if (k->textarea) {
        // Sin alto: crece con el texto (al menos tres líneas).
        float minimum = 3.0f * st->line_height + st->pad_top + st->pad_bottom;
        Clay_SizingAxis height = has_height ? ui_style_sizing(node, "height", st->height)
                                            : CLAY_SIZING_FIT(minimum, 0.0f);
        if (height.type == CLAY__SIZING_TYPE_FIT && height.size.minMax.min < minimum) {
            height.size.minMax.min = minimum;
        }
        return (Clay_Sizing){ ui_style_sizing(node, "width", st->width), height };
    }
    if (k->input) {
        return (Clay_Sizing){ ui_style_sizing(node, "width", st->width), CLAY_SIZING_FIXED(st->height) };
    }
    if (k->control) {
        return (Clay_Sizing){
            k->type == TRAMA_INPUT_TYPE_CHECKBOX ? CLAY_SIZING_FIXED(st->width)
                                                 : ui_style_sizing(node, "width", st->width),
            CLAY_SIZING_FIXED(st->height),
        };
    }
    if (k->spacer) {
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width) : CLAY_SIZING_FIXED(0),
            has_height ? ui_style_sizing(node, "height", st->height) : CLAY_SIZING_FIXED(0),
        };
    }
    if (k->separator) {
        bool v = st->separator_vertical;
        return (Clay_Sizing){
            has_width ? ui_style_sizing(node, "width", st->width)
                      : (v ? CLAY_SIZING_FIXED(st->thickness) : CLAY_SIZING_GROW(0)),
            has_height ? ui_style_sizing(node, "height", st->height)
                       : (v ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(st->thickness)),
        };
    }
    return (Clay_Sizing){
        ui_style_sizing(node, "width", st->width),
        k->button && !has_height ? CLAY_SIZING_FIT(0) : ui_style_sizing(node, "height", st->height),
    };
}

static Clay_Sizing element_sizing(const MarkupNode *node, const ElementKind *k, const ElementStyle *st) {
    Clay_Sizing sizing = base_sizing(node, k, st);
    // Entre los que se reparten (justify="between"), quien no dice su tamaño
    // mide lo que ocupa: si no, crecería y no quedaría hueco que repartir.
    const OpenFrame *parent = ui_top_frame();
    if (parent->between && !k->input && !k->control && !k->separator && !k->spacer) {
        Clay_SizingAxis *axis = parent->between_row ? &sizing.width : &sizing.height;
        if (axis->type == CLAY__SIZING_TYPE_GROW && !ui_style_attribute(node, parent->between_row ? "width" : "height")) {
            *axis = CLAY_SIZING_FIT(0);
        }
    }
    if (!k->rect && !k->image) {
        ui_style_limit(node, "width", &sizing.width);
        ui_style_limit(node, "height", &sizing.height);
    }
    return sizing;
}

// Antes de cada hijo de un justify="between" menos el primero: el hueco.
void ui_place_between(const MarkupNode *node) {
    OpenFrame *parent = ui_top_frame();
    if (!parent->between || strcmp(node->name, "context") == 0) return;
    const char *position = ui_style_attribute(node, "position");
    if (position && strcmp(position, "static") != 0) return;   // encima de lo demás: no ocupa sitio
    if (parent->placed++ == 0) return;
    Clay_ElementDeclaration gap = { 0 };
    gap.layout.sizing = parent->between_row
        ? (Clay_Sizing){ CLAY_SIZING_GROW(parent->between_gap, 0.0f), CLAY_SIZING_FIXED(0) }
        : (Clay_Sizing){ CLAY_SIZING_FIXED(0), CLAY_SIZING_GROW(parent->between_gap, 0.0f) };
    Clay__OpenElement();
    Clay__ConfigureOpenElement(gap);
    Clay__CloseElement();
}

Clay_CornerRadius ui_uniform_radius(float radius) {
    uint16_t r = (uint16_t)radius;
    return (Clay_CornerRadius){ r, r, r, r };
}

// <canvas>: los puntos y las líneas se piden al documento (scope->canvas) y se guardan
// hasta que el renderer dibuje este frame.
static TramaCanvasDraw *canvas_draw(const MarkupNode *node, TramaScope *scope) {
    TramaCanvasDraw *draw = ui_frame_draws_add(&ui_draws.canvas);
    if (!draw) return NULL;
    *draw = (TramaCanvasDraw){ .opacity = 1.0f };
    const char *value = markup_get_attribute(node, "points");
    if (value && scope && scope->canvas.points) {
        draw->points = scope->canvas.points(scope->canvas.self, value, &draw->count);
        if (!draw->points) draw->count = 0;
    }
    value = markup_get_attribute(node, "lines");
    if (value && scope && scope->canvas.points) {
        draw->lines = scope->canvas.points(scope->canvas.self, value, &draw->line_count);
        draw->line_count = draw->lines ? draw->line_count / 2 : 0;
    }
    return draw;
}

bool ui_build_declaration(const MarkupNode *node, const ElementKind *k, const ElementStyle *st,
                          TramaScope *scope, Clay_ElementDeclaration *d,
                          char *error, size_t error_size) {
    const TramaTheme *theme = trama_theme_get();
    *d = (Clay_ElementDeclaration){ 0 };
    d->layout.sizing = element_sizing(node, k, st);
    if (k->image) d->image.imageData = node->render_data;
    if (k->canvas) d->custom.customData = canvas_draw(node, scope);
    const char *direction = ui_style_attribute(node, "direction");
    bool horizontal = direction ? strcmp(direction, "row") == 0 : k->row;
    d->layout.layoutDirection = horizontal ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;
    bool boxed = !k->rect && !k->spacer && !k->separator && !k->image;   // con relleno y alineación
    if (boxed) {
        d->layout.padding = (Clay_Padding){
            .left = (uint16_t)st->pad_left, .right = (uint16_t)st->pad_right,
            .top = (uint16_t)st->pad_top, .bottom = (uint16_t)st->pad_bottom,
        };
        // Con justify="between" el hueco lo ponen los separadores (ui_place_between).
        d->layout.childGap = ui_style_attribute(node, "justify") ? 0 : (uint16_t)st->gap;
    }
    d->backgroundColor = st->background;
    if (boxed && !ui_style_alignment(node, &d->layout.childAlignment, error, error_size)) {
        return false;
    }
    if ((k->input && !k->textarea) || k->control) d->layout.childAlignment.y = CLAY_ALIGN_Y_CENTER;
    if (k->type == TRAMA_INPUT_TYPE_COLOR || k->type == TRAMA_INPUT_TYPE_RANGE) {   // muestra y texto; pista y mando
        d->layout.layoutDirection = CLAY_LEFT_TO_RIGHT;
        if (k->type == TRAMA_INPUT_TYPE_COLOR) d->layout.childGap = (uint16_t)COLOR_SWATCH_GAP;
        else d->layout.padding.right = (uint16_t)(st->pad_right + RANGE_THUMB);   // ui_emit_range_content
    }
    if (!k->spacer && !k->separator && !k->image) {
        d->cornerRadius = ui_uniform_radius(st->radius);
    }
    // Borde: border="color" y border-width (1 px si solo hay color; con solo
    // el grosor, el color del tema). Un campo siempre lleva el suyo, del
    // tema, salvo border-0. Lo que cambia con hover:/focus: lo pone ui_apply_motion.
    const char *border = ui_style_attribute(node, "border");
    bool has_width = ui_style_attribute(node, "border-width") != NULL;
    bool check = k->type == TRAMA_INPUT_TYPE_CHECKBOX;
    Clay_Color border_color = k->input || check ? theme->input_border : theme->border;
    if (st->checked) border_color = st->background;
    // Lo que no vale para su type se ve al salir del campo, no mientras se escribe.
    if (k->input && !k->textarea) {
        TramaInputSpec spec = trama_input_spec(node);
        const char *text = ui_input_text(node, scope);
        if (text && !trama_input_valid(&spec, text)) border_color = theme->danger;
    }
    float border_width = border || k->input || check ? 1.0f : 0.0f;
    if ((border && !trama_parse_color(border, &border_color)) ||
        (has_width && !ui_style_number(node, "border-width", border_width, &border_width))) {
        snprintf(error, error_size, "invalid border (line %u)", node->line);
        return false;
    }
    if (border_width > 0.0f && !k->spacer && !k->separator) {
        uint16_t w = (uint16_t)fminf(border_width, 1024.0f);
        d->border.color = border_color;
        d->border.width = (Clay_BorderWidth){ w, w, w, w, 0 };
    }
    if (k->input) {
        // El desplazamiento (para ver el cursor) lo pone ui_keep_caret_visible.
        d->clip = (Clay_ClipElementConfig){ .horizontal = true, .vertical = true };
    }
    return true;
}

// Abre el elemento en Clay (con su id) y apunta los <scroll>.
void ui_open_element(const MarkupNode *node, const ElementKind *k) {
    const char *element_id = markup_get_attribute(node, "id");
    Clay_ElementId id;
    if (element_id) {
        Clay_String id_string = {
            .isStaticallyAllocated = false, .length = (int32_t)strlen(element_id), .chars = element_id
        };
        id = Clay_GetElementId(id_string);
    } else if (k->scroll) {
        id = Clay_GetElementIdWithIndex(CLAY_STRING("scroll"), (uint32_t)node->line);
    } else {
        Clay__OpenElement();
        return;
    }
    Clay__OpenElementWithId(id);
    if (k->scroll && ui_scroll.count < TRAMA_MAX_SCROLLS) {
        ui_scroll.ids[ui_scroll.count++] = id;
    }
}

bool ui_emit_button_content(const MarkupNode *node, Clay_Color text_color, char *error, size_t error_size) {
    float size_value;
    if (!ui_style_number(node, "size", trama_theme_get()->button_text_size, &size_value) || size_value < 1.0f) {
        snprintf(error, error_size, "invalid <button> size (line %u)", node->line);
        return false;
    }
    uint16_t size = (uint16_t)size_value;
    text_color = ui_faded(trama_color_readable(text_color, ui_backdrop()), ui_inherited_opacity());
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (!ui_emit_plain_text(child->text, NULL, text_color, size, 0, 0, false, 0, false, error, error_size)) {
            return false;
        }
    }
    return true;
}
