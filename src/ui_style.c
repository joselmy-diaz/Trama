#include "ui_style.h"

#include "animation.h"
#include "input_type.h"
#include "theme.h"
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned style_width;

void ui_style_set_width(unsigned width) { style_width = width; }
                        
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

// min-width, max-width... (`length`: "width" o "height") sobre el tamaño que
// ya tiene: un máximo de 0 es sin tope.
void ui_style_limit(const MarkupNode *node, const char *length, Clay_SizingAxis *axis) {
    char name[16];
    float minimum = 0.0f, maximum = 0.0f;
    snprintf(name, sizeof name, "min-%s", length);
    (void)ui_style_number(node, name, 0.0f, &minimum);
    snprintf(name, sizeof name, "max-%s", length);
    (void)ui_style_number(node, name, 0.0f, &maximum);
    if (minimum <= 0.0f && maximum <= 0.0f) return;
    if (maximum > 0.0f && maximum < minimum) maximum = minimum;
    Clay_SizingMinMax *size = &axis->size.minMax;
    if (axis->type == CLAY__SIZING_TYPE_FIXED) {
        if (size->min < minimum) size->min = minimum;
        if (maximum > 0.0f && size->min > maximum) size->min = maximum;
        size->max = size->min;
        return;
    }
    if (size->min < minimum) size->min = minimum;
    if (maximum > 0.0f && size->min > maximum) size->min = maximum;
    if (maximum > 0.0f && (size->max <= 0.0f || size->max > maximum)) size->max = maximum;
}

bool ui_style_shrinks(const MarkupNode *node, const char *length, const Clay_SizingAxis *axis) {
    char name[16];
    float minimum = 1.0f;
    snprintf(name, sizeof name, "min-%s", length);
    return axis->type == CLAY__SIZING_TYPE_GROW && ui_style_number(node, name, 1.0f, &minimum) && minimum == 0.0f;
}

bool ui_style_cursor(const char *value, TramaCursor *cursor) {
    static const struct { const char *name; TramaCursor cursor; } cursors[] = {
        { "default", TRAMA_CURSOR_DEFAULT }, { "pointer", TRAMA_CURSOR_POINTER }, { "text", TRAMA_CURSOR_TEXT },
        { "move", TRAMA_CURSOR_MOVE }, { "wait", TRAMA_CURSOR_WAIT }, { "not-allowed", TRAMA_CURSOR_NOT_ALLOWED },
    };
    for (size_t i = 0; i < sizeof cursors / sizeof cursors[0]; i++) {
        if (strcmp(value, cursors[i].name) != 0) continue;
        *cursor = cursors[i].cursor;
        return true;
    }
    return false;
}

bool ui_style_layer_value(const char *name, const char *value) {
    static const char *const layouts[] = { "all", "position", "size", "true", "false", "none" };
    static const char *const positions[] = { "absolute", "fixed", "static" };
    static const char *const anchors[] = {
        "center", "top", "bottom", "left", "right", "top-left", "top-right", "bottom-left", "bottom-right"
    };
    static const char *const drags[] = { "true", "false", "x", "y" };
    static const char *const flags[] = { "true", "false" };
    const char *const *list = NULL;
    size_t count = 0;
#define LIST(a) (list = (a), count = sizeof(a) / sizeof((a)[0]))
    if (strcmp(name, "layout") == 0) LIST(layouts);
    else if (strcmp(name, "position") == 0) LIST(positions);
    else if (strcmp(name, "anchor") == 0) LIST(anchors);
    else if (strcmp(name, "drag") == 0 || strcmp(name, "resize") == 0) LIST(drags);
    else if (strcmp(name, "drag-handle") == 0 || strcmp(name, "clip") == 0 || strcmp(name, "lazy") == 0 || strcmp(name, "draggable") == 0 ||
             strcmp(name, "drop-zone") == 0) {
        LIST(flags);
    }
#undef LIST
    else if (strcmp(name, "enter") == 0 || strcmp(name, "exit") == 0) {
        TramaPresence presence;
        if (!trama_presence_parse(value, &presence)) return false;
        return strcmp(name, "enter") == 0 ||
               (presence != TRAMA_PRESENCE_EXPAND && presence != TRAMA_PRESENCE_EXPAND_X);
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(value, list[i]) == 0) return true;
    }
    return false;
}

bool ui_style_transition(const MarkupNode *node, TramaTransition *transition) {
    *transition = (TramaTransition){ .ease = TRAMA_EASE_IN_OUT };
    const char *properties = ui_style_attribute(node, "transition");
    if (!properties) return true;
    float duration = TRAMA_TRANSITION_DEFAULT_MS, delay = 0.0f;
    const char *ease = ui_style_attribute(node, "ease");
    if (!trama_transition_parse_properties(properties, &transition->properties) ||
        (ease && !trama_ease_parse(ease, &transition->ease)) ||
        !ui_style_number(node, "duration", TRAMA_TRANSITION_DEFAULT_MS, &duration) ||
        !ui_style_number(node, "delay", 0.0f, &delay) ||
        duration > TRAMA_TRANSITION_MAX_MS || delay > TRAMA_TRANSITION_MAX_MS) {
        return false;
    }
    transition->duration = duration / 1000.0f;
    transition->delay = delay / 1000.0f;
    return true;
}

// Un número con signo (translate-x, rotate...): false si no es válido.
static bool signed_number(const char *text, float minimum, float maximum, float *value) {
    char *end = NULL;
    float parsed = strtof(text, &end);
    if (end == text || *end != '\0' || !isfinite(parsed) || parsed < minimum || parsed > maximum) return false;
    *value = parsed;
    return true;
}

bool ui_style_transform_value(const char *name, const char *text, TramaTransform *transform) {
    if (!text) return false;
    if (strcmp(name, "translate-x") == 0) return signed_number(text, -65535.0f, 65535.0f, &transform->x);
    if (strcmp(name, "translate-y") == 0) return signed_number(text, -65535.0f, 65535.0f, &transform->y);
    if (strcmp(name, "scale") == 0) return signed_number(text, 0.0f, 64.0f, &transform->scale);
    if (strcmp(name, "rotate") == 0) return signed_number(text, -36000.0f, 36000.0f, &transform->rotate);
    return false;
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

// ============================================================================
// Validación de los atributos de un documento (antes de dibujarlo)
// ============================================================================

static bool one_of(const char *value, const char *const *names, size_t count) {
    for (size_t i = 0; i < count; i++) if (strcmp(value, names[i]) == 0) return true;
    return false;
}

// Una ruta, #algo o una dirección http, https, mailto o tel; nunca javascript:.
static bool href_valid(const char *value) {
    if (!*value) return false;
    for (const char *c = value; *c; c++) if ((unsigned char)*c <= ' ' || *c == 127 || *c == '\\') return false;
    size_t scheme = strcspn(value, "/?#:");
    if (value[scheme] != ':') return true;
    static const char *const known[] = { "http", "https", "mailto", "tel" };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (strlen(known[i]) == scheme && strncasecmp(value, known[i], scheme) == 0) return true;
    }
    return false;
}

static bool validate_web(const MarkupNode *node, const char *name, const char *value, char *error, size_t error_size) {
    static const char *const texts[] = { "h1", "h2", "h3", "h4", "h5", "h6", "p", "strong", "em", "li" };
    static const char *const boxes[] = { "header", "nav", "main", "section", "article", "aside", "footer", "ul", "ol", "li", "label" };
    if (strcmp(name, "as") == 0) {
        bool text = strcmp(node->name, "text") == 0;
        if (text ? one_of(value, texts, sizeof texts / sizeof texts[0]) : one_of(value, boxes, sizeof boxes / sizeof boxes[0])) return true;
        snprintf(error, error_size, text
            ? "'as' must be h1, h2, h3, h4, h5, h6, p, strong, em, li (line %u)"
            : "'as' must be header, nav, main, section, article, aside, footer, ul, ol, li, label (line %u)", node->line);
    } else if (strcmp(name, "href") == 0) {
        if (href_valid(value)) return true;
        snprintf(error, error_size, "'href' must be a path or an http, https, mailto or tel address (line %u)", node->line);
    } else if (strcmp(name, "action") == 0) {
        if (value[0] == '/' && value[1] != '/' && href_valid(value)) return true;
        snprintf(error, error_size, "'action' must be a path of the site, like /api/notes (line %u)", node->line);
    } else {
        if (strcmp(value, "button") == 0 || strcmp(value, "submit") == 0) return true;
        snprintf(error, error_size, "'type' of a <button> must be button or submit (line %u)", node->line);
    }
    return false;
}

// "a-320.webp 320w, a-640.webp 640w": copias de una imagen y su ancho; la web elige.
static bool srcset_valid(const char *text) {
    char url[MARKUP_MAX_VALUE_LENGTH];
    while (true) {
        text += strspn(text, " ");
        size_t n = strcspn(text, " ,");
        if (!n || n >= sizeof url || text[n] != ' ') return false;
        memcpy(url, text, n);
        url[n] = '\0';
        if (!href_valid(url)) return false;
        text += n + strspn(text + n, " ");
        size_t digits = strspn(text, "0123456789");
        if (!digits || digits > 5 || text[0] == '0' || text[digits] != 'w') return false;
        text += digits + 1;
        text += strspn(text, " ");
        if (!*text) return true;
        if (*text++ != ',') return false;
    }
}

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
        // Textos libres: id, eventos y lo que lleva lo que se arrastra o se selecciona.
        if (strcmp(name, "id") == 0 || strncmp(name, "on", 2) == 0 || strcmp(name, "drag-data") == 0 ||
            strcmp(name, "drag-type") == 0 || strcmp(name, "drop-accept") == 0 ||
            strcmp(name, "select-data") == 0) {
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
        // Los que son para la web (KintsugiWed): aquí solo se comprueban.
        if (strcmp(name, "as") == 0 || strcmp(name, "href") == 0 || strcmp(name, "action") == 0 ||
            (strcmp(name, "type") == 0 && strcmp(root->name, "button") == 0)) {
            if (!validate_web(root, name, value, error, error_size)) return false;
            continue;
        }
        if (strcmp(name, "srcset") == 0) {
            if (srcset_valid(value)) continue;
            snprintf(error, error_size, "'srcset' must be pictures and their widths, like a-320.webp 320w, a-640.webp 640w (line %u)", root->line);
            return false;
        }
        if (strcmp(name, "alt") == 0) continue;   // lo que dice de ella un lector de pantalla
        // Los de los tipos de <input>: trama_input_validate, al acabar el bucle.
        if (strcmp(name, "type") == 0 || strcmp(name, "min") == 0 || strcmp(name, "max") == 0 ||
            strcmp(name, "step") == 0) {
            continue;
        }
        // points y menu: los interpreta quien aloja el documento
        // (TramaCanvasSource, TramaMenuSource).
        if (strcmp(name, "bind") == 0 || strcmp(name, "placeholder") == 0 || strcmp(name, "points") == 0 ||
            strcmp(name, "lines") == 0 ||
            strcmp(name, "menu") == 0 || strcmp(name, "colors") == 0) {
            continue;
        }
        if (strcmp(name, "underline") == 0 || strcmp(name, "selectable") == 0 || strcmp(name, "ansi") == 0 ||
            strcmp(name, "autoplay") == 0 || strcmp(name, "loop") == 0 ||
            strcmp(name, "muted") == 0 || strcmp(name, "controls") == 0 ||
            strcmp(name, "bold") == 0 || strcmp(name, "disabled") == 0 || strcmp(name, "modal") == 0 ||
            strcmp(name, "wrap") == 0) {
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
        if (strcmp(name, "stick") == 0) {
            if (strcmp(value, "bottom") != 0 && strcmp(value, "none") != 0) {
                snprintf(error, error_size, "'stick' must be bottom or none (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "justify") == 0) {
            if (strcmp(value, "between") != 0) {
                snprintf(error, error_size, "'justify' must be between (to center, use align and valign) (line %u)",
                         root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "cursor") == 0) {
            TramaCursor cursor;
            if (!ui_style_cursor(value, &cursor)) {
                snprintf(error, error_size, "'cursor' must be default, pointer, text, move, wait or not-allowed "
                                            "(line %u)", root->line);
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
        if (strcmp(name, "shadow") == 0) {
            TramaShadow shadow;
            if (!trama_shadow_preset(value, &shadow)) {
                snprintf(error, error_size, "'shadow' must be none, sm, base, md, lg, xl or 2xl (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "background") == 0 || strcmp(name, "color") == 0 || strcmp(name, "ring") == 0 ||
            strcmp(name, "border") == 0 || strcmp(name, "shadow-color") == 0 ||
            strcmp(name, "placeholder-color") == 0) {
            Clay_Color color;
            if (!trama_parse_color(value, &color)) {
                snprintf(error, error_size, "invalid color on line %u", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "transition") == 0) {
            unsigned properties;
            if (!trama_transition_parse_properties(value, &properties)) {
                snprintf(error, error_size, "'transition' must be all, colors, opacity, transform or none (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "animate") == 0) {
            TramaKeyframes keyframes;
            if (!trama_keyframes_parse(value, &keyframes)) {
                snprintf(error, error_size, "unknown animation '%s' (line %u)", value, root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "translate-x") == 0 || strcmp(name, "translate-y") == 0 ||
            strcmp(name, "rotate") == 0 || strcmp(name, "scale") == 0) {
            char *end = NULL;
            float number = strtof(value, &end);
            float limit = strcmp(name, "scale") == 0 ? 64.0f : strcmp(name, "rotate") == 0 ? 36000.0f : 65535.0f;
            float minimum = strcmp(name, "scale") == 0 ? 0.0f : -limit;
            if (end == value || *end != '\0' || !isfinite(number) || number < minimum || number > limit) {
                snprintf(error, error_size, "invalid numeric value for '%s' (line %u)", name, root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "font") == 0) {
            if (strcmp(value, "mono") != 0 && strcmp(value, "sans") != 0) {
                snprintf(error, error_size, "'font' must be mono or sans (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "ease") == 0) {
            TramaEase ease;
            if (!trama_ease_parse(value, &ease)) {
                snprintf(error, error_size, "'ease' must be linear, in, out, in-out, emphasized, spring, "
                                            "snappy or bouncy (line %u)", root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "layout") == 0 || strcmp(name, "enter") == 0 || strcmp(name, "exit") == 0 ||
            strcmp(name, "position") == 0 || strcmp(name, "anchor") == 0 || strcmp(name, "drag") == 0 ||
            strcmp(name, "resize") == 0 || strcmp(name, "drag-handle") == 0 || strcmp(name, "clip") == 0 || strcmp(name, "lazy") == 0 || strcmp(name, "draggable") == 0 ||
            strcmp(name, "drop-zone") == 0) {
            if (!ui_style_layer_value(name, value)) {
                snprintf(error, error_size, "invalid value for '%s': '%s' (line %u)", name, value, root->line);
                return false;
            }
            continue;
        }
        if (strcmp(name, "top") == 0 || strcmp(name, "right") == 0 || strcmp(name, "bottom") == 0 ||
            strcmp(name, "left") == 0) {
            char *end = NULL;
            float number = strtof(value, &end);
            if (end == value || *end != '\0' || !isfinite(number) || fabsf(number) > 65535.0f) {
                snprintf(error, error_size, "invalid numeric value for '%s' (line %u)", name, root->line);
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
        float maximum = strcmp(name, "size") == 0 ? 256.0f
            : strcmp(name, "opacity") == 0 ? 1.0f
            : strcmp(name, "ring-width") == 0 ? 64.0f
            : (strcmp(name, "duration") == 0 || strcmp(name, "delay") == 0) ? TRAMA_TRANSITION_MAX_MS
            : 65535.0f;
        char *end = NULL;
        float number = strtof(value, &end);
        if (end == value || *end != '\0' || !isfinite(number) ||
            number < minimum || number > maximum) {
            snprintf(error, error_size, "invalid numeric value for '%s' (line %u)", name, root->line);
            return false;
        }
    }

    if (strcmp(root->name, "input") == 0 && !trama_input_validate(root, error, error_size)) return false;

    for (const MarkupNode *child = root->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_ELEMENT &&
            !trama_ui_validate_styles(child, error, error_size)) {
            return false;
        }
    }
    return true;
}
