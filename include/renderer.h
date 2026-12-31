#ifndef TRAMA_RENDERER_H
#define TRAMA_RENDERER_H

// Dibuja los comandos de Clay con ThorVG: en un canvas de CPU (`pixels`),
// que el backend de ventanas (backend.h) lleva a la pantalla, o con la GPU
// (OpenGL) directamente en la ventana. El layout trabaja
// en unidades lógicas; el canvas tiene los píxeles reales de la pantalla
// (`scale` en pantallas HiDPI), así que el texto y los bordes se ven nítidos
// en cualquier densidad.

#include "clay.h"
#include "font_fallback.h"
#include "frame_stats.h"
#include "text_render.h"

#include <stdbool.h>
#include <stdint.h>

enum {
    TRAMA_CONTEXT_MENU_WIDTH = 232,         // ancho mínimo (crece con el texto)
    TRAMA_CONTEXT_MENU_MAX_WIDTH = 420,
    TRAMA_CONTEXT_MENU_PADDING = 8,
    TRAMA_CONTEXT_MENU_ROW_HEIGHT = 28,
    TRAMA_CONTEXT_MENU_SEPARATOR_HEIGHT = 9,
    TRAMA_CONTEXT_MENU_MAX_ROWS = 16,      // = TRAMA_MENU_MAX_ITEMS
    TRAMA_CONTEXT_MENU_LABEL_LENGTH = 64,
    TRAMA_INSPECTOR_PANEL_WIDTH = 380,
    TRAMA_INSPECTOR_PANEL_MARGIN = 10,
    TRAMA_INSPECTOR_PANEL_ROW_HEIGHT = 18,
    TRAMA_FONT_SIZE_CACHE = 257,
    TRAMA_RENDER_REGIONS = 8               // zonas separadas que se repintan en un frame
};

// Menú contextual: las opciones que pone la app (trama_scope.h).
typedef struct {
    bool separator;
    bool disabled;             // se ve apagada y no se puede elegir
    char label[TRAMA_CONTEXT_MENU_LABEL_LENGTH];
} TramaMenuRow;

typedef struct {
    bool visible;
    int x;
    int y;
    int width;
    int mouse_x;
    int mouse_y;
    TramaMenuRow rows[TRAMA_CONTEXT_MENU_MAX_ROWS];
    int row_count;
} TramaContextMenu;

static inline int trama_context_menu_row_height(const TramaMenuRow *row) {
    return row->separator ? TRAMA_CONTEXT_MENU_SEPARATOR_HEIGHT : TRAMA_CONTEXT_MENU_ROW_HEIGHT;
}

static inline int trama_context_menu_height(const TramaContextMenu *menu) {
    int height = 2 * TRAMA_CONTEXT_MENU_PADDING;
    for (int i = 0; i < menu->row_count; i++) height += trama_context_menu_row_height(&menu->rows[i]);
    return height;
}

// La fila que se puede elegir bajo (x, y), o -1 (fuera, separador o apagada).
static inline int trama_context_menu_row_at(const TramaContextMenu *menu, int x, int y) {
    if (x < menu->x || x >= menu->x + menu->width) return -1;
    int top = menu->y + TRAMA_CONTEXT_MENU_PADDING;
    for (int i = 0; i < menu->row_count; i++) {
        int height = trama_context_menu_row_height(&menu->rows[i]);
        if (y >= top && y < top + height) {
            return !menu->rows[i].separator && !menu->rows[i].disabled ? i : -1;
        }
        top += height;
    }
    return -1;
}

typedef struct {
    bool known;
    float ascent;   // positivo, sobre la línea base
    float descent;  // positivo, bajo la línea base
    float line_gap;
    float x_height; // lo que mide una «x» (0 si la fuente no la tiene)
} TramaFontMetrics;

// Rectángulo en píxeles reales del canvas. width o height 0: vacío.
typedef struct {
    int x, y, width, height;
} TramaRegion;

struct TramaDamage;
struct TramaGhosts;
struct GlyphLayer;

typedef struct {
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
    // Visor de fotogramas (NULL o no visible: nada) y cuándo terminó el
    // último dibujo, antes de presentarlo (CLOCK_MONOTONIC, segundos).
    TramaFrameStats *frame_stats;
    double drawn_at;
    // Zonas que cambian: cada draw compara lo que dibuja con el frame
    // anterior y pinta solo lo distinto. `regions` es lo que se repintó (en
    // píxeles; ninguna si nada cambió y `pixels` sigue igual) y `changed`,
    // la caja que las contiene (vacía si ninguna).
    struct TramaDamage *damage;
    TramaRegion regions[TRAMA_RENDER_REGIONS];
    int region_count;
    TramaRegion changed;
    bool redraw_all;          // el siguiente draw repinta todo (lo pide la app)
    bool partial;             // pintar solo lo que cambió (TRAMA_REDRAW=full lo apaga)
    // Motor de GPU (OpenGL): pinta en la ventana del contexto `gl_context`
    // (activo en este hilo) y no hay `pixels`. Sin él, el de CPU.
    bool gpu;
    void *gl_context;
    unsigned gl_framebuffer;  // dónde pinta: 0, la ventana (gl_layer.h pone el suyo)
    bool transparent;         // sin el fondo del tema debajo de todo (lo pone la app)
    TramaFontMetrics font_metrics[TRAMA_FONT_SIZE_CACHE];
    char font_path[4096];     // la del tema: de ella sale el nombre de su negrita
    // Las otras fuentes (font="mono", bold), por su id menos uno: cada una se
    // carga la primera vez que algo la usa.
    struct TramaExtraFont {
        int state;            // 0 sin probar, 1 lista, -1 no hay
        char name[256];
        void *left;           // Tvg_Paint: como measure_left/right
        void *right;
        TramaFontMetrics metrics[TRAMA_FONT_SIZE_CACHE];
        TramaFontMap *map;    // qué caracteres tiene (NULL: no se sabe)
        float advance;        // lo que avanza cada letra, por píxel de tamaño (0: sin medir; < 0: no es fija)
    } fonts[TRAMA_FONT_COUNT - 1];
    // Dónde se buscan los caracteres que no tiene la fuente del texto (iconos;
    // font_fallback.h). NULL hasta que un texto lleva uno de ellos.
    TramaFontMap *font_map;   // la de font_path
    struct TramaExtraFont *fallbacks;   // TRAMA_FONT_FALLBACK_MAX
    // Salidas (exit=): lo último que se dibujó de cada elemento que las
    // tiene y los "fantasmas" de los que ya no están, que se van animados.
    struct TramaGhosts *ghosts;
    char font_mono[4096];     // la de la ventana (TramaWindowOptions), o vacía
    struct GlyphLayer *glyphs;   // las letras de la monoespaciada ya dibujadas (NULL: siempre como figuras)
} TramaRenderer;

bool trama_renderer_initialize(
    TramaRenderer *renderer,
    const char *font_path,
    int width,
    int height,
    float scale
);
// Con la GPU: pinta con OpenGL en la ventana de `gl_context` (SDL_GLContext,
// activo en el hilo que dibuja). false si ThorVG no tiene el motor o no pudo
// usarlo (libGL, OpenGL 3.3): entonces, el de CPU.
bool trama_renderer_initialize_gl(
    TramaRenderer *renderer,
    const char *font_path,
    int width,
    int height,
    float scale,
    void *gl_context
);
bool trama_renderer_resize(TramaRenderer *renderer, int width, int height, float scale);
Clay_Dimensions trama_renderer_measure_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
);
// Dibuja el frame en `pixels`: solo la zona que cambió desde el anterior
// (`changed`; vacía si no cambió nada).
bool trama_renderer_draw(
    TramaRenderer *renderer,
    Clay_RenderCommandArray commands,
    const TramaContextMenu *context_menu
);
/** Olvida las salidas en curso y lo guardado para ellas (otra página). */
void trama_renderer_forget_ghosts(TramaRenderer *renderer);
void trama_renderer_destroy(TramaRenderer *renderer);

#endif
