#include "renderer.h"

#include "image.h"
#include "media.h"
#include "text_render.h"
#include "theme.h"
#include "ui.h"
#include "video.h"

#include <thorvg_capi.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ThorVG mide las fuentes en puntos (96/72 px por punto); Clay, en píxeles.
#define TRAMA_POINTS_PER_PIXEL (72.0f / 96.0f)
#define TRAMA_MAX_CLIP_DEPTH 16

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------

static void set_fill(Tvg_Paint shape, Clay_Color color) {
    tvg_shape_set_fill_color(
        shape,
        (uint8_t)color.r,
        (uint8_t)color.g,
        (uint8_t)color.b,
        (uint8_t)color.a
    );
}

static Tvg_Paint add_rect(
    Tvg_Paint parent,
    float x,
    float y,
    float width,
    float height,
    float radius,
    Clay_Color color
) {
    if (width <= 0.0f || height <= 0.0f || color.a <= 0.0f) {
        return NULL;
    }
    Tvg_Paint shape = tvg_shape_new();
    if (!shape) {
        return NULL;
    }
    float limit = fminf(width, height) / 2.0f;
    float r = fminf(fmaxf(radius, 0.0f), limit);
    tvg_shape_append_rect(shape, x, y, width, height, r, r, true);
    set_fill(shape, color);
    tvg_scene_add(parent, shape);
    return shape;
}

// Texto terminado en '\0' a partir de un trozo de Clay (que no lo está).
typedef struct {
    char inline_buffer[1024];
    char *chars;
} TextCopy;

static const char *text_copy(TextCopy *copy, const char *chars, size_t length) {
    copy->chars = copy->inline_buffer;
    if (length >= sizeof(copy->inline_buffer)) {
        copy->chars = malloc(length + 1);
        if (!copy->chars) {
            return NULL;
        }
    }
    memcpy(copy->chars, chars, length);
    copy->chars[length] = '\0';
    return copy->chars;
}

static void text_copy_free(TextCopy *copy) {
    if (copy->chars && copy->chars != copy->inline_buffer) {
        free(copy->chars);
    }
    copy->chars = NULL;
}

// ---------------------------------------------------------------------------
// Texto
// ---------------------------------------------------------------------------

static const TramaFontMetrics *font_metrics_for(TramaRenderer *renderer, float font_size) {
    int index = (int)lroundf(font_size);
    if (index < 1) index = 1;
    if (index >= TRAMA_FONT_SIZE_CACHE) index = TRAMA_FONT_SIZE_CACHE - 1;
    TramaFontMetrics *metrics = &renderer->font_metrics[index];
    if (!metrics->known) {
        Tvg_Text_Metrics values = { 0 };
        tvg_text_set_size(renderer->measure_left, (float)index * TRAMA_POINTS_PER_PIXEL);
        if (tvg_text_get_text_metrics(renderer->measure_left, &values) != TVG_RESULT_SUCCESS) {
            renderer->text_measure_failed = true;
            values.ascent = (float)index;
        }
        metrics->ascent = values.ascent;
        metrics->descent = fabsf(values.descent);
        metrics->line_gap = values.linegap;
        metrics->known = true;
    }
    return metrics;
}

// Suma de los avances de los glifos (sin kerning). Solo para textos sin
// tinta, como los que son solo espacios.
static float glyph_advance_sum(Tvg_Paint text, const char *chars) {
    float width = 0.0f;
    const char *cursor = chars;
    while (*cursor) {
        Tvg_Glyph_Metrics glyph;
        const char *next = NULL;
        if (tvg_text_get_glyph_metrics(text, cursor, &glyph, &next) != TVG_RESULT_SUCCESS ||
            !next || next <= cursor) {
            // Carácter sin glifo: se salta un byte UTF-8 completo.
            cursor++;
            while ((*cursor & 0xC0) == 0x80) cursor++;
            continue;
        }
        width += glyph.advance;
        cursor = next;
    }
    return width;
}

// Ancho exacto (con kerning) del texto: ThorVG no lo expone, pero sí permite
// anclar el texto por la derecha. Un objeto ancla a la izquierda y otro a la
// derecha; sus cajas difieren justo en el avance de la línea.
static float measure_width(TramaRenderer *renderer, const char *chars, float font_size) {
    float points = font_size * TRAMA_POINTS_PER_PIXEL;
    tvg_text_set_size(renderer->measure_left, points);
    tvg_text_set_size(renderer->measure_right, points);
    tvg_text_set_text(renderer->measure_left, chars);
    tvg_text_set_text(renderer->measure_right, chars);
    float left = 0.0f;
    float right = 0.0f;
    float ink = 0.0f;
    if (tvg_paint_get_aabb(renderer->measure_left, &left, NULL, &ink, NULL) == TVG_RESULT_SUCCESS &&
        tvg_paint_get_aabb(renderer->measure_right, &right, NULL, NULL, NULL) == TVG_RESULT_SUCCESS &&
        isfinite(left) && isfinite(right) && isfinite(ink) && ink >= 0.0f &&
        left - right >= 0.0f) {
        return left - right;
    }
    return glyph_advance_sum(renderer->measure_left, chars);
}

Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
) {
    TramaRenderer *renderer = user_data;
    Clay_Dimensions dimensions = { 0 };
    const TramaFontMetrics *metrics = font_metrics_for(renderer, (float)config->fontSize);
    dimensions.height = fmaxf(
        (float)config->fontSize,
        metrics->ascent + metrics->descent + metrics->line_gap
    );
    if (text.length <= 0) {
        return dimensions;
    }
    TextCopy copy;
    const char *chars = text_copy(&copy, text.chars, (size_t)text.length);
    if (!chars) {
        renderer->text_measure_failed = true;
        return dimensions;
    }
    dimensions.width = measure_width(renderer, chars, (float)config->fontSize) +
        (float)config->letterSpacing * (float)(text.length - 1);
    text_copy_free(&copy);
    return dimensions;
}

static float measure_prefix(TramaRenderer *renderer, const char *chars, size_t length, float font_size) {
    if (length == 0) {
        return 0.0f;
    }
    Clay_TextElementConfig config = { .fontSize = (uint16_t)font_size };
    Clay_StringSlice slice = { .length = (int32_t)length, .chars = chars, .baseChars = chars };
    return trama_renderer_measure_text(slice, &config, renderer).width;
}

// Dibuja `chars` con la línea base en `baseline`.
static void add_text(
    TramaRenderer *renderer,
    Tvg_Paint parent,
    const char *chars,
    size_t length,
    float font_size,
    float x,
    float baseline,
    Clay_Color color
) {
    if (length == 0 || color.a <= 0.0f) {
        return;
    }
    TextCopy copy;
    const char *terminated = text_copy(&copy, chars, length);
    if (!terminated) {
        return;
    }
    const TramaFontMetrics *metrics = font_metrics_for(renderer, font_size);
    Tvg_Paint text = tvg_text_new();
    if (text) {
        tvg_text_set_font(text, NULL);
        tvg_text_set_size(text, font_size * TRAMA_POINTS_PER_PIXEL);
        tvg_text_set_text(text, terminated);
        tvg_text_set_color(text, (uint8_t)color.r, (uint8_t)color.g, (uint8_t)color.b);
        if (color.a < 255.0f) {
            tvg_paint_set_opacity(text, (uint8_t)color.a);
        }
        // El origen del texto en ThorVG es la parte de arriba de la línea.
        tvg_paint_translate(text, x, baseline - metrics->ascent);
        tvg_scene_add(parent, text);
    }
    text_copy_free(&copy);
}

// ---------------------------------------------------------------------------
// Comandos de Clay
// ---------------------------------------------------------------------------

static Tvg_Paint push_clip(Tvg_Paint parent, float x, float y, float width, float height) {
    Tvg_Paint scene = tvg_scene_new();
    Tvg_Paint clip = tvg_shape_new();
    if (!scene || !clip) {
        if (scene) tvg_paint_rel(scene);
        if (clip) tvg_paint_rel(clip);
        return NULL;
    }
    tvg_shape_append_rect(clip, x, y, fmaxf(0.0f, width), fmaxf(0.0f, height), 0.0f, 0.0f, true);
    tvg_paint_set_clip(scene, clip);
    tvg_scene_add(parent, scene);
    return scene;
}

static size_t text_line_offset(const Clay_TextRenderData *data, const TramaTextRenderState *state) {
    if (data->stringContents.baseChars == state->source_text &&
        data->stringContents.chars >= data->stringContents.baseChars) {
        return (size_t)(data->stringContents.chars - data->stringContents.baseChars);
    }
    return 0;
}

static void render_text_command(
    TramaRenderer *renderer,
    Tvg_Paint parent,
    const Clay_RenderCommand *command
) {
    Clay_TextRenderData data = command->renderData.text;
    Clay_BoundingBox box = command->boundingBox;
    const TramaTextRenderState *state = command->userData;
    const char *chars = data.stringContents.chars;
    size_t length = (size_t)data.stringContents.length;
    float font_size = (float)data.fontSize;

    if (state && state->selectable && state->selection_end > state->selection_start) {
        size_t line_start = state->source_offset + text_line_offset(&data, state);
        size_t line_end = line_start + length;
        size_t selected_start = state->selection_start > line_start ? state->selection_start : line_start;
        size_t selected_end = state->selection_end < line_end ? state->selection_end : line_end;
        if (selected_end > selected_start) {
            float x_start = measure_prefix(renderer, chars, selected_start - line_start, font_size);
            float x_end = measure_prefix(renderer, chars, selected_end - line_start, font_size);
            add_rect(
                parent,
                box.x + x_start,
                box.y,
                fmaxf(0.0f, x_end - x_start),
                box.height,
                0.0f,
                trama_theme_get()->selection
            );
        }
    }

    const TramaFontMetrics *metrics = font_metrics_for(renderer, font_size);
    float glyph_height = metrics->ascent + metrics->descent;
    float line_gap = fmaxf(0.0f, box.height - glyph_height);
    float baseline = box.y + line_gap * 0.5f + metrics->ascent;
    add_text(renderer, parent, chars, length, font_size, box.x, baseline, data.textColor);

    if (state && state->underline) {
        add_rect(
            parent,
            box.x,
            baseline + fmaxf(1.0f, metrics->descent * 0.35f),
            box.width,
            1.5f,
            0.0f,
            data.textColor
        );
    }
    if (state && state->caret) {
        float caret_x = box.x;
        if (length > 0) {
            size_t line_offset = text_line_offset(&data, state);
            size_t prefix = state->caret_offset > line_offset ? state->caret_offset - line_offset : 0;
            if (prefix > length) {
                prefix = length;
            }
            caret_x += measure_prefix(renderer, chars, prefix, font_size);
        }
        add_rect(
            parent,
            caret_x,
            baseline - metrics->ascent,
            1.0f,
            fmaxf(1.0f, glyph_height),
            0.0f,
            data.textColor
        );
    }
}

// Botón de play sobre un video en pausa.
static void render_play_badge(Tvg_Paint parent, Clay_BoundingBox box) {
    float diameter = fminf(64.0f, fminf(box.width, box.height) * 0.4f);
    if (diameter < 12.0f) {
        return;
    }
    float cx = box.x + box.width / 2.0f;
    float cy = box.y + box.height / 2.0f;
    Tvg_Paint circle = tvg_shape_new();
    tvg_shape_append_circle(circle, cx, cy, diameter / 2.0f, diameter / 2.0f, true);
    tvg_shape_set_fill_color(circle, 0, 0, 0, 150);
    tvg_scene_add(parent, circle);

    float side = diameter * 0.36f;
    Tvg_Paint triangle = tvg_shape_new();
    tvg_shape_move_to(triangle, cx - side * 0.4f, cy - side * 0.6f);
    tvg_shape_line_to(triangle, cx + side * 0.65f, cy);
    tvg_shape_line_to(triangle, cx - side * 0.4f, cy + side * 0.6f);
    tvg_shape_close(triangle);
    tvg_shape_set_fill_color(triangle, 255, 255, 255, 235);
    tvg_scene_add(parent, triangle);
}

static void render_image_command(Tvg_Paint parent, const Clay_RenderCommand *command) {
    const TramaImageResource *image = command->renderData.image.imageData;
    Clay_BoundingBox box = command->boundingBox;
    if (!image || box.width <= 0.0f || box.height <= 0.0f) {
        return;
    }
    if (!image->picture) {
        // Video sin su primer cuadro todavía.
        add_rect(parent, box.x, box.y, box.width, box.height, 0.0f, (Clay_Color){ 0, 0, 0, 255 });
        return;
    }
    float image_width = (float)image->width;
    float image_height = (float)image->height;
    float x = box.x;
    float y = box.y;
    float width = box.width;
    float height = box.height;
    Tvg_Paint target = parent;
    if (image->fit == TRAMA_IMAGE_FIT_CONTAIN) {
        float scale = fminf(box.width / image_width, box.height / image_height);
        width = image_width * scale;
        height = image_height * scale;
        x += (box.width - width) / 2.0f;
        y += (box.height - height) / 2.0f;
    } else if (image->fit == TRAMA_IMAGE_FIT_COVER) {
        float scale = fmaxf(box.width / image_width, box.height / image_height);
        width = image_width * scale;
        height = image_height * scale;
        x += (box.width - width) / 2.0f;
        y += (box.height - height) / 2.0f;
        Tvg_Paint clipped = push_clip(parent, box.x, box.y, box.width, box.height);
        if (clipped) {
            target = clipped;
        }
    }
    // La copia comparte los píxeles con la original (no se vuelve a decodificar).
    Tvg_Paint picture = tvg_paint_duplicate(image->picture);
    if (!picture) {
        return;
    }
    tvg_picture_set_size(picture, width, height);
    tvg_paint_translate(picture, x, y);
    tvg_scene_add(target, picture);

    if (image->video && trama_video_has_controls(image->video) &&
        !trama_video_playing(image->video)) {
        render_play_badge(parent, box);
    }
}

static void render_border_command(Tvg_Paint parent, const Clay_RenderCommand *command) {
    Clay_BorderRenderData data = command->renderData.border;
    Clay_BoundingBox box = command->boundingBox;
    float left = (float)data.width.left;
    float right = (float)data.width.right;
    float top = (float)data.width.top;
    float bottom = (float)data.width.bottom;
    float radius = data.cornerRadius.topLeft;
    if (left > 0.0f && left == right && left == top && left == bottom) {
        // Borde uniforme: un trazo centrado dentro de la caja que sigue la
        // misma forma que el fondo (redondeada o no).
        float half = left / 2.0f;
        float width = fmaxf(0.0f, box.width - left);
        float height = fmaxf(0.0f, box.height - left);
        float r = fminf(fmaxf(0.0f, radius - half), fminf(width, height) / 2.0f);
        Tvg_Paint outline = tvg_shape_new();
        tvg_shape_append_rect(outline, box.x + half, box.y + half, width, height, r, r, true);
        tvg_shape_set_stroke_width(outline, left);
        tvg_shape_set_stroke_color(
            outline,
            (uint8_t)data.color.r,
            (uint8_t)data.color.g,
            (uint8_t)data.color.b,
            (uint8_t)data.color.a
        );
        tvg_scene_add(parent, outline);
        return;
    }
    add_rect(parent, box.x, box.y, box.width, top, 0.0f, data.color);
    add_rect(parent, box.x, box.y + box.height - bottom, box.width, bottom, 0.0f, data.color);
    add_rect(parent, box.x, box.y + top, left, fmaxf(0.0f, box.height - top - bottom), 0.0f, data.color);
    add_rect(
        parent,
        box.x + box.width - right,
        box.y + top,
        right,
        fmaxf(0.0f, box.height - top - bottom),
        0.0f,
        data.color
    );
}

static void render_commands(TramaRenderer *renderer, Tvg_Paint root, Clay_RenderCommandArray commands) {
    Tvg_Paint stack[TRAMA_MAX_CLIP_DEPTH + 1] = { root };
    int depth = 0;
    int ignored_clips = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox box = command->boundingBox;
        Tvg_Paint parent = stack[depth];
        switch (command->commandType) {
            case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
                Clay_RectangleRenderData data = command->renderData.rectangle;
                add_rect(
                    parent,
                    box.x,
                    box.y,
                    box.width,
                    box.height,
                    data.cornerRadius.topLeft,
                    data.backgroundColor
                );
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_TEXT:
                render_text_command(renderer, parent, command);
                break;
            case CLAY_RENDER_COMMAND_TYPE_IMAGE:
                render_image_command(parent, command);
                break;
            case CLAY_RENDER_COMMAND_TYPE_BORDER:
                render_border_command(parent, command);
                break;
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
                Tvg_Paint clipped = depth < TRAMA_MAX_CLIP_DEPTH
                    ? push_clip(parent, box.x, box.y, box.width, box.height)
                    : NULL;
                if (clipped) {
                    stack[++depth] = clipped;
                } else {
                    ignored_clips++;
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
                if (ignored_clips > 0) {
                    ignored_clips--;
                } else if (depth > 0) {
                    depth--;
                }
                break;
            default:
                break;
        }
    }
}

// ---------------------------------------------------------------------------
// Barras de desplazamiento, menú contextual e inspector
// ---------------------------------------------------------------------------

static void render_scrollbars(Tvg_Paint root) {
    TramaScrollbarInfo scrollbars[MARKUP_MAX_NODES];
    size_t count = trama_ui_get_scrollbar_info(scrollbars, sizeof(scrollbars) / sizeof(scrollbars[0]));
    const TramaTheme *theme = trama_theme_get();
    for (size_t i = 0; i < count; i++) {
        TramaScrollbarInfo scroll = scrollbars[i];
        if (scroll.thumb.height <= 0.0f) {
            continue;
        }
        add_rect(root, scroll.track.x, scroll.track.y, scroll.track.width, scroll.track.height,
                 3.0f, theme->scroll_track);
        add_rect(root, scroll.thumb.x, scroll.thumb.y, scroll.thumb.width, scroll.thumb.height,
                 3.0f, theme->scroll_thumb);
    }
}

static void render_context_menu(TramaRenderer *renderer, Tvg_Paint root, const TramaContextMenu *menu) {
    if (!menu || !menu->visible) {
        return;
    }
    const TramaTheme *theme = trama_theme_get();
    const float x = (float)menu->x;
    const float y = (float)menu->y;
    add_rect(root, x, y, TRAMA_CONTEXT_MENU_WIDTH, TRAMA_CONTEXT_MENU_HEIGHT, 7.0f,
             theme->context_background);

    const char *items[] = {
        menu->inspector_enabled ? "Inspector: on" : "Inspector: off",
        "Lower opacity (-10%)",
        "Raise opacity (+10%)",
        "Reset opacity"
    };
    const int items_y = menu->y + TRAMA_CONTEXT_MENU_PADDING + TRAMA_CONTEXT_MENU_HEADER_HEIGHT;
    int hovered_row = -1;
    if (menu->mouse_x >= menu->x && menu->mouse_x < menu->x + TRAMA_CONTEXT_MENU_WIDTH &&
        menu->mouse_y >= items_y) {
        hovered_row = (menu->mouse_y - items_y) / TRAMA_CONTEXT_MENU_ROW_HEIGHT;
        if (hovered_row >= TRAMA_CONTEXT_MENU_ROW_COUNT) {
            hovered_row = -1;
        }
    }

    char opacity_label[40];
    snprintf(opacity_label, sizeof(opacity_label), "Window opacity: %d%%",
             (int)(menu->opacity * 100.0f + 0.5f));
    add_text(renderer, root, opacity_label, strlen(opacity_label), theme->context_header_size,
             x + TRAMA_CONTEXT_MENU_PADDING, y + TRAMA_CONTEXT_MENU_PADDING + 17.0f,
             theme->context_header);

    for (int i = 0; i < TRAMA_CONTEXT_MENU_ROW_COUNT; i++) {
        float row_y = (float)(items_y + i * TRAMA_CONTEXT_MENU_ROW_HEIGHT);
        if (i == hovered_row) {
            add_rect(root, x + 4.0f, row_y, TRAMA_CONTEXT_MENU_WIDTH - 8.0f,
                     TRAMA_CONTEXT_MENU_ROW_HEIGHT, 4.0f, theme->context_highlight);
        }
        add_text(renderer, root, items[i], strlen(items[i]), theme->context_item_size,
                 x + TRAMA_CONTEXT_MENU_PADDING, row_y + 19.0f,
                 i == hovered_row ? theme->context_text_hover : theme->context_text);
    }
}

static void render_inspector_panel(
    TramaRenderer *renderer,
    Tvg_Paint root,
    const TramaInspectorPanel *panel
) {
    if (!panel || !panel->visible || !panel->text || !panel->text[0]) {
        return;
    }
    const TramaTheme *theme = trama_theme_get();
    const int margin = TRAMA_INSPECTOR_PANEL_MARGIN;
    int x = renderer->width - TRAMA_INSPECTOR_PANEL_WIDTH - margin;
    if (x < margin) {
        x = margin;
    }
    int width = renderer->width - x - margin;
    int available_height = renderer->height - 2 * margin;
    if (width <= 0 || available_height <= 44) {
        return;
    }
    size_t line_count = 1;
    for (const char *cursor = panel->text; *cursor; cursor++) {
        line_count += *cursor == '\n';
    }
    int desired_height = 42 + (int)line_count * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT;
    int height = desired_height < available_height ? desired_height : available_height;
    add_rect(root, (float)x, (float)margin, (float)width, (float)height, 7.0f,
             theme->inspector_background);
    const char *title = "Inspector";
    add_text(renderer, root, title, strlen(title), theme->inspector_title_size,
             (float)(x + 12), (float)(margin + 22), theme->inspector_title);

    Tvg_Paint lines = push_clip(root, (float)(x + 8), (float)(margin + 30),
                                (float)(width - 16), (float)(height - 34));
    if (!lines) {
        return;
    }
    int row = 0;
    const char *line = panel->text;
    while (*line && margin + 43 + row * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT < margin + height) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        add_text(renderer, lines, line, length, theme->inspector_line_size, (float)(x + 12),
                 (float)(margin + 45 + row * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT),
                 theme->inspector_line);
        row++;
        if (!end) {
            break;
        }
        line = end + 1;
    }
}

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------

bool trama_renderer_resize(TramaRenderer *renderer, int width, int height, float scale) {
    if (width <= 0 || height <= 0 || !(scale > 0.0f) || scale > 8.0f) {
        return false;
    }
    int pixel_width = (int)lroundf((float)width * scale);
    int pixel_height = (int)lroundf((float)height * scale);
    if (pixel_width <= 0 || pixel_height <= 0 || pixel_width > 16384 || pixel_height > 16384) {
        return false;
    }
    uint32_t *pixels = calloc((size_t)pixel_width * (size_t)pixel_height, sizeof(*pixels));
    if (!pixels) {
        return false;
    }
    SDL_Texture *texture = NULL;
    if (renderer->sdl) {
        texture = SDL_CreateTexture(
            renderer->sdl,
            SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STREAMING,
            pixel_width,
            pixel_height
        );
        if (!texture) {
            free(pixels);
            return false;
        }
    }
    if (tvg_swcanvas_set_target(
            renderer->canvas,
            pixels,
            (uint32_t)pixel_width,
            (uint32_t)pixel_width,
            (uint32_t)pixel_height,
            TVG_COLORSPACE_ARGB8888
        ) != TVG_RESULT_SUCCESS) {
        free(pixels);
        if (texture) {
            SDL_DestroyTexture(texture);
        }
        return false;
    }
    free(renderer->pixels);
    if (renderer->texture) {
        SDL_DestroyTexture(renderer->texture);
    }
    renderer->pixels = pixels;
    renderer->texture = texture;
    renderer->width = width;
    renderer->height = height;
    renderer->pixel_width = pixel_width;
    renderer->pixel_height = pixel_height;
    renderer->scale = scale;
    return true;
}

bool trama_renderer_initialize(
    TramaRenderer *renderer,
    SDL_Renderer *sdl,
    const char *font_path,
    int width,
    int height,
    float scale
) {
    memset(renderer, 0, sizeof(*renderer));
    renderer->sdl = sdl;
    if (!trama_graphics_acquire()) {
        fprintf(stderr, "Could not start the ThorVG engine\n");
        return false;
    }
    renderer->graphics_acquired = true;
    renderer->canvas = tvg_swcanvas_create(TVG_ENGINE_OPTION_DEFAULT);
    if (!renderer->canvas) {
        fprintf(stderr, "Could not create the ThorVG canvas\n");
        return false;
    }
    if (!font_path || tvg_font_load(font_path) != TVG_RESULT_SUCCESS) {
        fprintf(stderr, "Could not load the configured font: %s\n", font_path ? font_path : "(none)");
        return false;
    }
    renderer->measure_left = tvg_text_new();
    renderer->measure_right = tvg_text_new();
    if (!renderer->measure_left || !renderer->measure_right ||
        tvg_text_set_font(renderer->measure_left, NULL) != TVG_RESULT_SUCCESS ||
        tvg_text_set_font(renderer->measure_right, NULL) != TVG_RESULT_SUCCESS) {
        fprintf(stderr, "Could not create the rendering font: %s\n", font_path);
        return false;
    }
    // Ancla a la derecha (ver measure_width). Antes de poner texto: ThorVG
    // solo recalcula la línea cuando cambia el texto o el tamaño.
    tvg_text_align(renderer->measure_right, 1.0f, 0.0f);
    if (!trama_renderer_resize(renderer, width, height, scale)) {
        fprintf(stderr, "Could not create the %dx%d canvas: %s\n", width, height, SDL_GetError());
        return false;
    }
    return true;
}

// Flecha del cursor propio: borde negro y relleno blanco, con la punta en
// (cursor_x, cursor_y). La flecha (cóncava) son dos triángulos: la cabeza y
// el rabo.
static void render_cursor(TramaRenderer *renderer) {
    int out_w = 0, out_h = 0;
    if (SDL_GetRendererOutputSize(renderer->sdl, &out_w, &out_h) != 0 || renderer->width <= 0 ||
        renderer->height <= 0) return;
    float sx = (float)out_w / (float)renderer->width, sy = (float)out_h / (float)renderer->height;
    float px = renderer->cursor_x * sx, py = renderer->cursor_y * sy;
    float u = sx > 1.0f ? sx : 1.0f;   // tamaño en píxeles reales (más grande en HiDPI)
    // cabeza: punta, abajo, derecha; rabo: un cuadrilátero en dos triángulos
    static const float shape[] = {
        0, 0,  0, 17,  12, 12,
        4, 12,  7, 20,  10, 19,
        4, 12,  10, 19,  7, 11,
    };
    // Borde: la silueta en negro, desplazada un poco en cuatro direcciones;
    // encima, el relleno blanco.
    static const float offsets[5][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { 0, 0 } };
    SDL_Vertex v[9];
    for (int pass = 0; pass < 5; pass++) {
        SDL_Color color = pass < 4 ? (SDL_Color){ 0, 0, 0, 255 } : (SDL_Color){ 255, 255, 255, 255 };
        for (int i = 0; i < 9; i++) {
            v[i].position = (SDL_FPoint){ px + (shape[i * 2] + offsets[pass][0]) * u,
                                          py + (shape[i * 2 + 1] + offsets[pass][1]) * u };
            v[i].color = color;
            v[i].tex_coord = (SDL_FPoint){ 0, 0 };
        }
        SDL_RenderGeometry(renderer->sdl, NULL, v, 9, NULL, 0);
    }
}

bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu,
    const TramaInspectorPanel *inspector_panel
) {
    // La escena del frame anterior se suelta entera (sus copias de imágenes
    // y textos se liberan con ella).
    if (renderer->frame) {
        tvg_canvas_remove(renderer->canvas, renderer->frame);
        renderer->frame = NULL;
    }
    Tvg_Paint frame = tvg_scene_new();
    if (!frame) {
        return false;
    }
    tvg_paint_scale(frame, renderer->scale);
    if (tvg_canvas_add(renderer->canvas, frame) != TVG_RESULT_SUCCESS) {
        tvg_paint_rel(frame);
        return false;
    }
    renderer->frame = frame;

    add_rect(frame, 0.0f, 0.0f, (float)renderer->width, (float)renderer->height, 0.0f,
             trama_theme_get()->canvas);
    render_commands(renderer, frame, commands);
    render_scrollbars(frame);
    render_inspector_panel(renderer, frame, inspector_panel);
    render_context_menu(renderer, frame, context_menu);

    if (tvg_canvas_draw(renderer->canvas, true) != TVG_RESULT_SUCCESS ||
        tvg_canvas_sync(renderer->canvas) != TVG_RESULT_SUCCESS) {
        return false;
    }
    if (!renderer->sdl) {
        return true;
    }
    if (SDL_UpdateTexture(
            renderer->texture,
            NULL,
            renderer->pixels,
            renderer->pixel_width * (int)sizeof(uint32_t)
        ) != 0 ||
        SDL_RenderClear(renderer->sdl) != 0 ||
        SDL_RenderCopy(renderer->sdl, renderer->texture, NULL, NULL) != 0) {
        return false;
    }
    if (renderer->cursor_visible) render_cursor(renderer);
    SDL_RenderPresent(renderer->sdl);
    return true;
}

void trama_renderer_destroy(TramaRenderer *renderer) {
    if (renderer->canvas) {
        tvg_canvas_destroy(renderer->canvas); // libera también la escena del frame
    }
    if (renderer->measure_left) {
        tvg_paint_rel(renderer->measure_left);
    }
    if (renderer->measure_right) {
        tvg_paint_rel(renderer->measure_right);
    }
    if (renderer->graphics_acquired) {
        trama_graphics_release();
    }
    free(renderer->pixels);
    if (renderer->texture) {
        SDL_DestroyTexture(renderer->texture);
    }
    memset(renderer, 0, sizeof(*renderer));
}
