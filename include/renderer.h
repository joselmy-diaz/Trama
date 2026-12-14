#ifndef TRAMA_RENDERER_H
#define TRAMA_RENDERER_H

// Dibuja los comandos de Clay con ThorVG en un canvas de CPU y lo pasa a una
// textura de SDL. El layout trabaja en unidades lógicas; el canvas tiene los
// píxeles reales de la pantalla (`scale` en pantallas HiDPI), así que el texto
// y los bordes se ven nítidos en cualquier densidad.

#include "clay.h"

#include <SDL2/SDL.h>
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
    TRAMA_INSPECTOR_PANEL_ROW_HEIGHT = 18,
    TRAMA_FONT_SIZE_CACHE = 257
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
    bool known;
    float ascent;   // positivo, sobre la línea base
    float descent;  // positivo, bajo la línea base
    float line_gap;
} TramaFontMetrics;

typedef struct {
    SDL_Renderer *sdl;        // NULL: sin ventana (solo medir y dibujar en memoria)
    SDL_Texture *texture;
    void *canvas;             // Tvg_Canvas
    void *frame;              // Tvg_Paint: escena del frame en el canvas
    void *measure_left;       // Tvg_Paint: textos para medir (ver measure_text)
    void *measure_right;
    uint32_t *pixels;         // ARGB8888 premultiplicado, pixel_width x pixel_height
    int width;                // tamaño lógico (el del layout)
    int height;
    int pixel_width;          // tamaño real del canvas
    int pixel_height;
    float scale;              // pixel_width / width
    bool graphics_acquired;
    bool text_measure_failed;
    // Cursor propio (KMS/DRM): se dibuja con SDL encima del frame, en
    // coordenadas lógicas; no sale en las capturas.
    bool cursor_visible;
    float cursor_x, cursor_y;
    TramaFontMetrics font_metrics[TRAMA_FONT_SIZE_CACHE];
} TramaRenderer;

// `sdl` puede ser NULL para dibujar sin ventana (pruebas, capturas).
bool trama_renderer_initialize(
    TramaRenderer *renderer,
    SDL_Renderer *sdl,
    const char *font_path,
    int width,
    int height,
    float scale
);
bool trama_renderer_resize(TramaRenderer *renderer, int width, int height, float scale);
Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
);
// Dibuja el frame en `pixels` y, con ventana, lo presenta.
bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu,
    const TramaInspectorPanel *inspector_panel
);
void trama_renderer_destroy(TramaRenderer *renderer);

#endif
