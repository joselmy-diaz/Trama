#ifndef TRAMA_RENDERER_BLEND2D_H
#define TRAMA_RENDERER_BLEND2D_H

#include "clay.h"

#include <SDL2/SDL.h>
#include <blend2d.h>
#include <stdbool.h>
#include <stdint.h>

enum {
    TRAMA_CONTEXT_MENU_WIDTH = 232,
    TRAMA_CONTEXT_MENU_HEIGHT = 154,
    TRAMA_CONTEXT_MENU_PADDING = 8,
    TRAMA_CONTEXT_MENU_HEADER_HEIGHT = 26,
    TRAMA_CONTEXT_MENU_ROW_HEIGHT = 28,
    TRAMA_CONTEXT_MENU_ROW_COUNT = 4,
    TRAMA_INSPECTOR_PANEL_WIDTH = 380,
    TRAMA_INSPECTOR_PANEL_MARGIN = 10,
    TRAMA_INSPECTOR_PANEL_ROW_HEIGHT = 18
};

typedef struct {
    bool visible;
    bool inspector_enabled;
    float opacity;
    int x;
    int y;
    int mouse_x;
    int mouse_y;
} TramaContextMenu;

typedef struct {
    bool visible;
    const char *text;
} TramaInspectorPanel;

typedef struct {
    SDL_Renderer *sdl;
    SDL_Texture *texture;
    BLImageCore image;
    BLFontFaceCore font_face;
    BLFontCore font;
    uint32_t *pixels;
    int width;
    int height;
    intptr_t stride;
    bool text_measure_failed;
} TramaRenderer;

bool trama_renderer_initialize(
    TramaRenderer *renderer,
    SDL_Renderer *sdl,
    const char *font_path,
    int width,
    int height
);
bool trama_renderer_resize(TramaRenderer *renderer, int width, int height);
Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
);
bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu,
    const TramaInspectorPanel *inspector_panel
);
void trama_renderer_destroy(TramaRenderer *renderer);

#endif
