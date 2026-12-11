#include "renderer_blend2d.h"

#include "image.h"
#include "text_render.h"
#include "theme.h"
#include "ui.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t color_to_rgba32(Clay_Color color) {
    return ((uint32_t)color.a << 24) |
        ((uint32_t)color.r << 16) |
        ((uint32_t)color.g << 8) |
        (uint32_t)color.b;
}

bool trama_renderer_resize(TramaRenderer *renderer, int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return false;
    }

    intptr_t stride = (intptr_t)width * (intptr_t)sizeof(uint32_t);
    uint32_t *pixels = calloc((size_t)width * (size_t)height, sizeof(*pixels));
    SDL_Texture *texture = SDL_CreateTexture(
        renderer->sdl,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        width,
        height
    );
    BLImageCore image;
    bl_image_init(&image);

    if (!pixels || !texture ||
        bl_image_init_as_from_data(
            &image,
            width,
            height,
            BL_FORMAT_PRGB32,
            pixels,
            stride,
            BL_DATA_ACCESS_RW,
            NULL,
            NULL
        ) != BL_SUCCESS) {
        bl_image_reset(&image);
        free(pixels);
        if (texture) {
            SDL_DestroyTexture(texture);
        }
        return false;
    }

    bl_image_reset(&renderer->image);
    bl_image_init_move(&renderer->image, &image);
    free(renderer->pixels);
    if (renderer->texture) {
        SDL_DestroyTexture(renderer->texture);
    }
    renderer->pixels = pixels;
    renderer->texture = texture;
    renderer->width = width;
    renderer->height = height;
    renderer->stride = stride;
    return true;
}

bool trama_renderer_initialize(
    TramaRenderer *renderer,
    SDL_Renderer *sdl,
    const char *font_path,
    int width,
    int height
) {
    memset(renderer, 0, sizeof(*renderer));
    renderer->sdl = sdl;
    bl_image_init(&renderer->image);
    bl_font_face_init(&renderer->font_face);
    bl_font_init(&renderer->font);

    if (bl_font_face_create_from_file(&renderer->font_face, font_path, 0) != BL_SUCCESS) {
        fprintf(stderr, "No se pudo cargar la fuente configurada: %s\n", font_path);
        return false;
    }
    if (bl_font_create_from_face(&renderer->font, &renderer->font_face, 24.0f) != BL_SUCCESS) {
        fprintf(stderr, "No se pudo crear la fuente de renderizado: %s\n", font_path);
        return false;
    }
    if (!trama_renderer_resize(renderer, width, height)) {
        fprintf(stderr, "No se pudo crear el lienzo grafico de %dx%d: %s\n", width, height, SDL_GetError());
        return false;
    }
    return true;
}

Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
) {
    TramaRenderer *renderer = user_data;
    BLGlyphBufferCore glyph_buffer;
    BLTextMetrics metrics;
    BLFontMetrics font_metrics;
    Clay_Dimensions dimensions = { 0 };

    if (bl_font_set_size(&renderer->font, (float)config->fontSize) != BL_SUCCESS ||
        bl_glyph_buffer_init(&glyph_buffer) != BL_SUCCESS) {
        renderer->text_measure_failed = true;
        return dimensions;
    }

    BLResult result = bl_glyph_buffer_set_text(
        &glyph_buffer,
        text.chars,
        (size_t)text.length,
        BL_TEXT_ENCODING_UTF8
    );
    if (result == BL_SUCCESS) {
        result = bl_font_shape(&renderer->font, &glyph_buffer);
    }
    if (result == BL_SUCCESS) {
        result = bl_font_get_text_metrics(&renderer->font, &glyph_buffer, &metrics);
    }
    if (result == BL_SUCCESS) {
        result = bl_font_get_metrics(&renderer->font, &font_metrics);
    }
    if (result == BL_SUCCESS) {
        dimensions.width = (float)metrics.advance.x +
            (float)config->letterSpacing * (float)(text.length > 0 ? text.length - 1 : 0);
        dimensions.height = fmaxf(
            (float)config->fontSize,
            font_metrics.ascent + font_metrics.descent + font_metrics.line_gap
        );
    } else {
        renderer->text_measure_failed = true;
    }
    bl_glyph_buffer_destroy(&glyph_buffer);
    return dimensions;
}

static void render_commands(TramaRenderer *renderer, BLContextCore *context, Clay_RenderCommandArray commands) {
    BLContextCookie clip_cookies[16];
    int clip_depth = 0;
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox box = command->boundingBox;
        switch (command->commandType) {
            case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
                Clay_RectangleRenderData data = command->renderData.rectangle;
                bl_context_set_fill_style_rgba32(context, color_to_rgba32(data.backgroundColor));
                float radius = data.cornerRadius.topLeft;
                if (radius > 0.0f) {
                    BLRoundRect rectangle = {
                        box.x, box.y, box.width, box.height, radius, radius
                    };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &rectangle);
                } else {
                    BLRect rectangle = { box.x, box.y, box.width, box.height };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &rectangle);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_TEXT: {
                Clay_TextRenderData data = command->renderData.text;
                const TramaTextRenderState *state = command->userData;
                if (state && state->selectable && state->selection_end > state->selection_start) {
                    size_t line_offset = 0;
                    if (data.stringContents.baseChars == state->source_text &&
                        data.stringContents.chars >= data.stringContents.baseChars) {
                        line_offset = (size_t)(
                            data.stringContents.chars - data.stringContents.baseChars
                        );
                    }
                    size_t line_start = state->source_offset + line_offset;
                    size_t line_end = line_start + (size_t)data.stringContents.length;
                    size_t selected_start = state->selection_start > line_start
                        ? state->selection_start
                        : line_start;
                    size_t selected_end = state->selection_end < line_end
                        ? state->selection_end
                        : line_end;
                    if (selected_end > selected_start) {
                        size_t prefix_start = selected_start - line_start;
                        size_t prefix_end = selected_end - line_start;
                        Clay_StringSlice prefix_slice = {
                            .length = (int32_t)prefix_start,
                            .chars = data.stringContents.chars,
                            .baseChars = data.stringContents.baseChars
                        };
                        Clay_StringSlice end_slice = {
                            .length = (int32_t)prefix_end,
                            .chars = data.stringContents.chars,
                            .baseChars = data.stringContents.baseChars
                        };
                        Clay_TextElementConfig measure_config = {
                            .fontSize = data.fontSize
                        };
                        float x_start = prefix_start > 0
                            ? trama_renderer_measure_text(
                                prefix_slice,
                                &measure_config,
                                renderer
                            ).width
                            : 0.0f;
                        float x_end = prefix_end > 0
                            ? trama_renderer_measure_text(
                                end_slice,
                                &measure_config,
                                renderer
                            ).width
                            : 0.0f;
                        bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->selection));
                        BLRect selection = {
                            box.x + x_start,
                            box.y,
                            fmaxf(0.0f, x_end - x_start),
                            box.height
                        };
                        bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &selection);
                    }
                }
                BLFontMetrics font_metrics = { 0 };
                if (bl_font_set_size(&renderer->font, (float)data.fontSize) != BL_SUCCESS ||
                    bl_font_get_metrics(&renderer->font, &font_metrics) != BL_SUCCESS) {
                    renderer->text_measure_failed = true;
                    font_metrics.ascent = (float)data.fontSize;
                }
                float glyph_height = font_metrics.ascent + font_metrics.descent;
                float line_gap = fmaxf(0.0f, box.height - glyph_height);
                float baseline_y = box.y + line_gap * 0.5f + font_metrics.ascent;
                BLPoint position = { box.x, baseline_y };
                bl_context_set_fill_style_rgba32(context, color_to_rgba32(data.textColor));
                bl_context_fill_utf8_text_d(
                    context,
                    &position,
                    &renderer->font,
                    data.stringContents.chars,
                    (size_t)data.stringContents.length
                );
                if (state && state->underline) {
                    bl_context_set_fill_style_rgba32(context, color_to_rgba32(data.textColor));
                    BLRect underline = {
                        box.x,
                        baseline_y + fmaxf(1.0f, font_metrics.descent * 0.35f),
                        box.width,
                        1.5
                    };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &underline);
                }
                if (state && state->caret) {
                    float caret_x = box.x;
                    if (data.stringContents.length > 0) {
                        size_t line_offset = 0;
                        if (data.stringContents.baseChars == state->source_text &&
                            data.stringContents.chars >= data.stringContents.baseChars) {
                            line_offset = (size_t)(
                                data.stringContents.chars - data.stringContents.baseChars
                            );
                        }
                        size_t prefix_length = state->caret_offset > line_offset
                            ? state->caret_offset - line_offset
                            : 0;
                        if (prefix_length > (size_t)data.stringContents.length) {
                            prefix_length = (size_t)data.stringContents.length;
                        }
                        Clay_StringSlice text_slice = {
                            .length = (int32_t)prefix_length,
                            .chars = data.stringContents.chars,
                            .baseChars = data.stringContents.baseChars
                        };
                        if (prefix_length > 0) {
                            Clay_TextElementConfig measure_config = {
                                .fontSize = data.fontSize
                            };
                            caret_x += trama_renderer_measure_text(
                                text_slice,
                                &measure_config,
                                renderer
                            ).width;
                        }
                    }
                    bl_context_set_fill_style_rgba32(context, color_to_rgba32(data.textColor));
                    BLRect caret = {
                        caret_x,
                        baseline_y - font_metrics.ascent,
                        1.0f,
                        fmaxf(1.0f, glyph_height)
                    };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &caret);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
                Clay_ImageRenderData data = command->renderData.image;
                const TramaImageResource *image = data.imageData;
                if (!image || box.width <= 0.0f || box.height <= 0.0f) {
                    break;
                }

                BLRect destination = { box.x, box.y, box.width, box.height };
                BLRectI source = { 0, 0, image->width, image->height };
                if (image->fit == TRAMA_IMAGE_FIT_CONTAIN) {
                    float scale = fminf(
                        box.width / (float)image->width,
                        box.height / (float)image->height
                    );
                    destination.w = (float)image->width * scale;
                    destination.h = (float)image->height * scale;
                    destination.x += (box.width - destination.w) / 2.0f;
                    destination.y += (box.height - destination.h) / 2.0f;
                } else if (image->fit == TRAMA_IMAGE_FIT_COVER) {
                    float box_ratio = box.width / box.height;
                    float image_ratio = (float)image->width / (float)image->height;
                    if (image_ratio > box_ratio) {
                        source.w = (int)lroundf((float)image->height * box_ratio);
                        if (source.w < 1) {
                            source.w = 1;
                        }
                        source.x = (image->width - source.w) / 2;
                    } else if (image_ratio < box_ratio) {
                        source.h = (int)lroundf((float)image->width / box_ratio);
                        if (source.h < 1) {
                            source.h = 1;
                        }
                        source.y = (image->height - source.h) / 2;
                    }
                }
                bl_context_blit_scaled_image_d(context, &destination, &image->bitmap, &source);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_BORDER: {
                Clay_BorderRenderData data = command->renderData.border;
                bl_context_set_fill_style_rgba32(context, color_to_rgba32(data.color));
                float left = (float)data.width.left;
                float right = (float)data.width.right;
                float top = (float)data.width.top;
                float bottom = (float)data.width.bottom;
                float radius = data.cornerRadius.topLeft;
                if (radius > 0.0f && left > 0.0f && left == right && left == top && left == bottom) {
                    // Borde uniforme con esquinas redondeadas: un trazo que sigue
                    // la misma forma que el fondo (centrado dentro de la caja).
                    double half = left / 2.0;
                    BLRoundRect outline = {
                        box.x + half, box.y + half,
                        fmax(0.0, box.width - left), fmax(0.0, box.height - left),
                        fmax(0.0, radius - half), fmax(0.0, radius - half)
                    };
                    bl_context_set_stroke_width(context, left);
                    bl_context_stroke_geometry_rgba32(context, BL_GEOMETRY_TYPE_ROUND_RECT, &outline,
                                                      color_to_rgba32(data.color));
                    break;
                }
                if (top > 0.0f) {
                    BLRect border = { box.x, box.y, box.width, top };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &border);
                }
                if (bottom > 0.0f) {
                    BLRect border = { box.x, box.y + box.height - bottom, box.width, bottom };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &border);
                }
                if (left > 0.0f) {
                    BLRect border = {
                        box.x,
                        box.y + top,
                        left,
                        fmaxf(0.0f, box.height - top - bottom)
                    };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &border);
                }
                if (right > 0.0f) {
                    BLRect border = {
                        box.x + box.width - right,
                        box.y + top,
                        right,
                        fmaxf(0.0f, box.height - top - bottom)
                    };
                    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_RECTD, &border);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START:
                if (clip_depth < 16) {
                    bl_context_save(context, &clip_cookies[clip_depth]);
                    BLRect clip = { box.x, box.y, box.width, box.height };
                    bl_context_clip_to_rect_d(context, &clip);
                    clip_depth++;
                }
                break;
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
                if (clip_depth > 0) {
                    clip_depth--;
                    bl_context_restore(context, &clip_cookies[clip_depth]);
                }
                break;
            default:
                break;
        }
    }
}

static void render_scrollbars(BLContextCore *context) {
    TramaScrollbarInfo scrollbars[MARKUP_MAX_NODES];
    size_t count = trama_ui_get_scrollbar_info(
        scrollbars,
        sizeof(scrollbars) / sizeof(scrollbars[0])
    );
    for (size_t i = 0; i < count; i++) {
        TramaScrollbarInfo scroll = scrollbars[i];
        if (scroll.thumb.height <= 0.0f) {
            continue;
        }
        bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->scroll_track));
        BLRoundRect track = {
            scroll.track.x,
            scroll.track.y,
            scroll.track.width,
            scroll.track.height,
            3.0f,
            3.0f
        };
        bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &track);

        bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->scroll_thumb));
        BLRoundRect thumb = {
            scroll.thumb.x,
            scroll.thumb.y,
            scroll.thumb.width,
            scroll.thumb.height,
            3.0f,
            3.0f
        };
        bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &thumb);
    }
}

static void render_context_menu(
    TramaRenderer *renderer,
    BLContextCore *context,
    const TramaContextMenu *menu
) {
    if (!menu || !menu->visible) {
        return;
    }

    const float x = (float)menu->x;
    const float y = (float)menu->y;
    const BLRoundRect panel = {
        x, y,
        TRAMA_CONTEXT_MENU_WIDTH,
        TRAMA_CONTEXT_MENU_HEIGHT,
        7.0,
        7.0
    };
    bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->context_background));
    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &panel);

    const char *items[] = {
        menu->inspector_enabled ? "Inspector: activado" : "Inspector: desactivado",
        "Reducir opacidad (-10%)",
        "Aumentar opacidad (+10%)",
        "Restablecer opacidad"
    };
    const int items_y = menu->y + TRAMA_CONTEXT_MENU_PADDING +
        TRAMA_CONTEXT_MENU_HEADER_HEIGHT;
    int hovered_row = -1;
    if (menu->mouse_x >= menu->x &&
        menu->mouse_x < menu->x + TRAMA_CONTEXT_MENU_WIDTH &&
        menu->mouse_y >= items_y) {
        hovered_row = (menu->mouse_y - items_y) / TRAMA_CONTEXT_MENU_ROW_HEIGHT;
        if (hovered_row >= TRAMA_CONTEXT_MENU_ROW_COUNT) {
            hovered_row = -1;
        }
    }

    bl_font_set_size(&renderer->font, trama_theme_get()->context_header_size);
    char opacity_label[40];
    snprintf(
        opacity_label,
        sizeof(opacity_label),
        "Opacidad de ventana: %d%%",
        (int)(menu->opacity * 100.0f + 0.5f)
    );
    BLPoint header_position = {
        x + TRAMA_CONTEXT_MENU_PADDING,
        y + TRAMA_CONTEXT_MENU_PADDING + 17.0f
    };
    bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->context_header));
    bl_context_fill_utf8_text_d(
        context,
        &header_position,
        &renderer->font,
        opacity_label,
        strlen(opacity_label)
    );

    for (int i = 0; i < TRAMA_CONTEXT_MENU_ROW_COUNT; i++) {
        bl_font_set_size(&renderer->font, trama_theme_get()->context_item_size);
        float row_y = (float)(items_y + i * TRAMA_CONTEXT_MENU_ROW_HEIGHT);
        if (i == hovered_row) {
            BLRoundRect highlight = {
                x + 4.0f,
                row_y,
                TRAMA_CONTEXT_MENU_WIDTH - 8.0f,
                TRAMA_CONTEXT_MENU_ROW_HEIGHT,
                4.0,
                4.0
            };
            bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->context_highlight));
            bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &highlight);
        }

        BLPoint item_position = {
            x + TRAMA_CONTEXT_MENU_PADDING,
            row_y + 19.0f
        };
        bl_context_set_fill_style_rgba32(
            context,
            color_to_rgba32(
                i == hovered_row
                    ? trama_theme_get()->context_text_hover
                    : trama_theme_get()->context_text
            )
        );
        bl_context_fill_utf8_text_d(
            context,
            &item_position,
            &renderer->font,
            items[i],
            strlen(items[i])
        );
    }
}

static size_t inspector_line_count(const char *text) {
    size_t lines = 1;
    for (const char *cursor = text; *cursor; cursor++) {
        if (*cursor == '\n') {
            lines++;
        }
    }
    return lines;
}

static void render_inspector_panel(
    TramaRenderer *renderer,
    BLContextCore *context,
    const TramaInspectorPanel *panel
) {
    if (!panel || !panel->visible || !panel->text || !panel->text[0]) {
        return;
    }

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
    size_t line_count = inspector_line_count(panel->text);
    int desired_height = 42 + (int)line_count * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT;
    int height = desired_height < available_height ? desired_height : available_height;
    BLRoundRect background = {
        (double)x,
        (double)margin,
        (double)width,
        (double)height,
        7.0,
        7.0
    };
    bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->inspector_background));
    bl_context_fill_geometry(context, BL_GEOMETRY_TYPE_ROUND_RECT, &background);

    bl_font_set_size(&renderer->font, trama_theme_get()->inspector_title_size);
    const char *title = "Inspector";
    BLPoint title_position = { (double)(x + 12), (double)(margin + 22) };
    bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->inspector_title));
    bl_context_fill_utf8_text_d(
        context,
        &title_position,
        &renderer->font,
        title,
        strlen(title)
    );

    BLContextCookie clip_cookie;
    bl_context_save(context, &clip_cookie);
    BLRect clip = {
        (double)(x + 8),
        (double)(margin + 30),
        (double)(width - 16),
        (double)(height - 34)
    };
    bl_context_clip_to_rect_d(context, &clip);
    bl_font_set_size(&renderer->font, trama_theme_get()->inspector_line_size);
    int row = 0;
    const char *line = panel->text;
    while (*line && margin + 43 + row * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT <
        margin + height) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        BLPoint line_position = {
            (double)(x + 12),
            (double)(margin + 45 + row * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT)
        };
        bl_context_set_fill_style_rgba32(context, color_to_rgba32(trama_theme_get()->inspector_line));
        bl_context_fill_utf8_text_d(
            context,
            &line_position,
            &renderer->font,
            line,
            length
        );
        row++;
        if (!end) {
            break;
        }
        line = end + 1;
    }
    bl_context_restore(context, &clip_cookie);
}

bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu,
    const TramaInspectorPanel *inspector_panel
) {
    BLContextCore context;
    bl_context_init(&context);
    if (bl_context_begin(&context, &renderer->image, NULL) != BL_SUCCESS) {
        bl_context_reset(&context);
        return false;
    }
    bl_context_set_comp_op(&context, BL_COMP_OP_SRC_COPY);
    bl_context_set_fill_style_rgba32(&context, color_to_rgba32(trama_theme_get()->canvas));
    bl_context_fill_all(&context);
    bl_context_set_comp_op(&context, BL_COMP_OP_SRC_OVER);
    render_commands(renderer, &context, commands);
    render_scrollbars(&context);
    render_inspector_panel(renderer, &context, inspector_panel);
    render_context_menu(renderer, &context, context_menu);
    BLResult result = bl_context_end(&context);
    bl_context_reset(&context);
    if (result != BL_SUCCESS ||
        SDL_UpdateTexture(renderer->texture, NULL, renderer->pixels, (int)renderer->stride) != 0 ||
        SDL_RenderClear(renderer->sdl) != 0 ||
        SDL_RenderCopy(renderer->sdl, renderer->texture, NULL, NULL) != 0) {
        return false;
    }
    SDL_RenderPresent(renderer->sdl);
    return true;
}

void trama_renderer_destroy(TramaRenderer *renderer) {
    if (renderer->sdl) {
        bl_font_reset(&renderer->font);
        bl_font_face_reset(&renderer->font_face);
        bl_image_reset(&renderer->image);
    }
    free(renderer->pixels);
    if (renderer->texture) {
        SDL_DestroyTexture(renderer->texture);
    }
    memset(renderer, 0, sizeof(*renderer));
}
