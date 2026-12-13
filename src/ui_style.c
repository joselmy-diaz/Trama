#include "ui_style.h"

#include "theme.h"
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned style_width;

void ui_style_set_width(unsigned width) { style_width = width; }

unsigned ui_style_width(void) { return style_width; }

const char *ui_style_attribute(const MarkupNode *node, const char *name) {
    return markup_get_attribute_at_width(node, name, style_width);
}

bool ui_style_number(const MarkupNode *node, const char *name, float fallback, float *value) {
    const char *text = ui_style_attribute(node, name);
    if (!text) {
        *value = fallback;
        return true;
    }
    char *end = NULL;
    float parsed = strtof(text, &end);
    if (end == text || *end != '\0' || !isfinite(parsed) || parsed < 0.0f || parsed > 65535.0f) {
        return false;
    }
    *value = parsed;
    return true;
}

bool ui_style_color(const MarkupNode *node, const char *name, Clay_Color fallback, Clay_Color *color) {
    const char *value = ui_style_attribute(node, name);
    if (!value) {
        *color = fallback;
        return true;
    }
    return trama_parse_color(value, color);
}

bool ui_style_enabled(const MarkupNode *node, const char *name) {
    const char *value = ui_style_attribute(node, name);
    return value && strcmp(value, "true") == 0;
}

Clay_SizingAxis ui_style_sizing(const MarkupNode *node, const char *name, float fit_size) {
    const char *value = ui_style_attribute(node, name);
    if (!value || strcmp(value, "fill") == 0) {
        return CLAY_SIZING_GROW(0);
    }
    if (strcmp(value, "auto") == 0) {
        return CLAY_SIZING_FIT(0);
    }
    char *end = NULL;
    float size = strtof(value, &end);
    if (end == value || *end != '\0' || !isfinite(size) || size < 0.0f || size > 65535.0f) {
        return CLAY_SIZING_FIXED(fit_size);
    }
    return CLAY_SIZING_FIXED(size);
}

bool ui_style_alignment(const MarkupNode *node, Clay_ChildAlignment *alignment,
                        char *error, size_t error_size) {
    const char *x = ui_style_attribute(node, "align");
    const char *y = ui_style_attribute(node, "valign");
    if (x) {
        if (strcmp(x, "left") == 0) alignment->x = CLAY_ALIGN_X_LEFT;
        else if (strcmp(x, "center") == 0) alignment->x = CLAY_ALIGN_X_CENTER;
        else if (strcmp(x, "right") == 0) alignment->x = CLAY_ALIGN_X_RIGHT;
        else {
            snprintf(error, error_size, "align must be left, center or right (line %u)", node->line);
            return false;
        }
    }
    if (y) {
        if (strcmp(y, "top") == 0) alignment->y = CLAY_ALIGN_Y_TOP;
        else if (strcmp(y, "center") == 0) alignment->y = CLAY_ALIGN_Y_CENTER;
        else if (strcmp(y, "bottom") == 0) alignment->y = CLAY_ALIGN_Y_BOTTOM;
        else {
            snprintf(error, error_size, "valign must be top, center or bottom (line %u)", node->line);
            return false;
        }
    }
    return true;
}

Clay_Color ui_color_adjust(Clay_Color color, float amount) {
    float target = amount > 0.0f ? 255.0f : 0.0f;
    float strength = fabsf(amount);
    return (Clay_Color) {
        color.r + (target - color.r) * strength,
        color.g + (target - color.g) * strength,
        color.b + (target - color.b) * strength,
        color.a
    };
}

static float linearize_channel(float channel) {
    float normalized = channel / 255.0f;
    return normalized <= 0.04045f
        ? normalized / 12.92f
        : powf((normalized + 0.055f) / 1.055f, 2.4f);
}

static float color_luminance(Clay_Color color) {
    return 0.2126f * linearize_channel(color.r) +
        0.7152f * linearize_channel(color.g) +
        0.0722f * linearize_channel(color.b);
}

float ui_color_contrast(Clay_Color text, Clay_Color background) {
    float text_luminance = color_luminance(text);
    float background_luminance = color_luminance(background);
    float lighter = fmaxf(text_luminance, background_luminance);
    float darker = fminf(text_luminance, background_luminance);
    return (lighter + 0.05f) / (darker + 0.05f);
}

// ============================================================================
// Validación de los atributos de un documento (antes de dibujarlo)
// ============================================================================

bool trama_ui_validate_styles(const MarkupNode *root, char *error, size_t error_size) {
    if (strcmp(root->name, "context") == 0) {
        return true;
    }

    for (size_t i = 0; i < root->attribute_count; i++) {
        char normalized_name[MARKUP_MAX_NAME_LENGTH];
        const char *attribute = root->attributes[i].name;
        const char *value = root->attributes[i].value;
        if (!markup_parse_attribute_variant(
                attribute,
                normalized_name,
                sizeof(normalized_name),
                NULL)) {
            snprintf(error, error_size, "unknown responsive prefix on line %u", root->line);
            return false;
        }
        const char *name = normalized_name;
        if (strcmp(name, "id") == 0 || strncmp(name, "on", 2) == 0) {
            continue;
        }
        if (strcmp(name, "src") == 0) {
            if (!value[0]) {
                snprintf(error, error_size, "'src' cannot be empty (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "fit") == 0) {
            if ((strcmp(root->name, "image") != 0 && strcmp(root->name, "video") != 0) ||
                (strcmp(value, "contain") != 0 &&
                 strcmp(value, "cover") != 0 &&
                 strcmp(value, "fill") != 0)) {
                snprintf(error, error_size, "'fit' must be contain, cover or fill (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "bind") == 0 || strcmp(name, "placeholder") == 0) {
            continue;
        }
        if (strcmp(name, "underline") == 0 || strcmp(name, "selectable") == 0 ||
            strcmp(name, "autoplay") == 0 || strcmp(name, "loop") == 0 ||
            strcmp(name, "muted") == 0 || strcmp(name, "controls") == 0) {
            if (strcmp(value, "true") != 0 && strcmp(value, "false") != 0) {
                snprintf(error, error_size, "'%s' must be true or false (line %u)", name, root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "orientation") == 0) {
            if (strcmp(value, "horizontal") != 0 && strcmp(value, "vertical") != 0) {
                snprintf(error, error_size, "'orientation' must be horizontal or vertical (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "direction") == 0) {
            if (strcmp(value, "row") != 0 && strcmp(value, "column") != 0) {
                snprintf(error, error_size, "'direction' must be row or column (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "columns") == 0) {
            char *end = NULL;
            unsigned long columns = strtoul(value, &end, 10);
            if (end == value || *end != '\0' || columns == 0 || columns > 64) {
                snprintf(error, error_size, "'columns' must be between 1 and 64 (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "align") == 0 || strcmp(name, "valign") == 0) {
            bool horizontal = strcmp(name, "align") == 0;
            bool ok = strcmp(value, "center") == 0 ||
                (horizontal ? strcmp(value, "left") == 0 || strcmp(value, "right") == 0
                            : strcmp(value, "top") == 0 || strcmp(value, "bottom") == 0);
            if (!ok) {
                snprintf(error, error_size, horizontal
                    ? "'align' must be left, center or right (line %u)"
                    : "'valign' must be top, center or bottom (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "background") == 0 || strcmp(name, "color") == 0 ||
            strcmp(name, "border") == 0) {
            Clay_Color color;
            if (!trama_parse_color(value, &color)) {
                snprintf(error, error_size, "invalid color on line %u", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "width") == 0 || strcmp(name, "height") == 0) {
            if (strcmp(value, "fill") == 0 || strcmp(value, "auto") == 0) {
                if (strcmp(root->name, "rect") == 0 ||
                    strcmp(root->name, "image") == 0 ||
                    strcmp(root->name, "video") == 0 ||
                    (strcmp(root->name, "input") == 0 && strcmp(name, "height") == 0)) {
                    snprintf(
                        error,
                        error_size,
                        "this tag needs a numeric size (line %u)",
                        root->line
                    );
                    return false;
                }
                continue;
            }
        }
        float minimum = strcmp(name, "size") == 0 || strcmp(name, "thickness") == 0 ||
            ((strcmp(root->name, "image") == 0 || strcmp(root->name, "video") == 0) &&
             (strcmp(name, "width") == 0 || strcmp(name, "height") == 0))
            ? 1.0f
            : 0.0f;
        float maximum = strcmp(name, "size") == 0 ? 256.0f : 65535.0f;
        char *end = NULL;
        float number = strtof(value, &end);
        if (end == value || *end != '\0' || !isfinite(number) ||
            number < minimum || number > maximum) {
            snprintf(error, error_size, "invalid numeric value for '%s' (line %u)", name, root->line);
            return false;
        }
    }

    for (const MarkupNode *child = root->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_ELEMENT &&
            !trama_ui_validate_styles(child, error, error_size)) {
            return false;
        }
    }
    return true;
}
