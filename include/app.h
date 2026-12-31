#ifndef TRAMA_APP_H
#define TRAMA_APP_H

#include "trama_document.h"
#include "trama_layer.h"

#include <stdbool.h>

// Lo que recibe on_frame en cada frame, antes de construirlo.
typedef struct {
    double time;              // segundos de CLOCK_MONOTONIC: el mismo reloj en todos los procesos
    double dt;                // segundos desde el frame anterior (0 en el primero)
    unsigned long frame;      // 0, 1, 2...
    int x, y;                 // posición de la ventana en el escritorio (0, 0 si el sistema no la da)
    int width, height;        // tamaño de la ventana
    int screen_x, screen_y;   // la pantalla en la que está la ventana
    int screen_width, screen_height;
    bool focused;             // la ventana tiene el foco del teclado
} TramaFrameInfo;

typedef struct {
    bool size_provided;
    int width;
    int height;
    const char *title;        // NULL = "Trama"
    unsigned long max_frames; // 0 = hasta cerrar la ventana (pruebas: N frames)
    const char *capture_path; // si no es NULL, al cerrar guarda el último frame (PNG, BMP, QOI)
    bool fullscreen;          // pantalla completa (trama.screen, --screen); Ctrl+Q la cierra
    bool no_keyboard;         // con KMS/DRM, se abre aunque no haya teclado: la cierra quien la abrió
    const char *video_driver; // driver de vídeo de SDL ("kmsdrm"...); NULL: el de SDL
    bool position_provided;   // x, y: dónde abrir la ventana (si no, centrada)
    // La app necesita saber dónde está la ventana en el escritorio (onframe).
    // En Wayland una ventana no puede saberlo (SDL da 0, 0): entonces se usa
    // X11 (XWayland) si lo hay y nadie eligió otro driver.
    bool needs_desktop_position;
    int x;
    int y;
    // Opcional: se llama en cada frame tras leer los eventos y antes de
    // construir la interfaz (fuera del layout: puede cambiar el estado).
    void (*on_frame)(void *self, const TramaFrameInfo *info);
    void *on_frame_self;
    // Opcional: se llama tras mostrar cada frame, antes de esperar al siguiente.
    // Para lo que puede tardar un poco sin retrasar lo que se ve.
    void (*on_shown)(void);
    // Visor de fotogramas desde el principio (si no, TRAMA_FPS=1 o F3).
    bool show_fps;
    // Máximo de fotogramas por segundo (animaciones incluidas). 0: el de
    // TRAMA_MAX_FPS, y si no está, sin límite (lo marca el vsync).
    double max_fps;
    // Clase de la ventana (app_id en Wayland, WM_CLASS en X11): la que usan
    // las reglas del escritorio. NULL: la de SDL (el nombre del programa).
    const char *window_class;
    // Widget de escritorio: por ahora, en Hyprland (hyprland.h), flotante,
    // en todos los escritorios, sin borde ni foco y anclado a widget_anchor
    // (TRAMA_ANCHOR_*) a widget_margin de los bordes. En otro escritorio,
    // una ventana normal.
    bool widget;
    unsigned widget_anchor;
    int widget_margin;
    // Ventana con transparencia: no se pinta el fondo del tema y se ve el
    // escritorio donde la interfaz no pinta (o pinta con alfa). El desenfoque
    // de lo de detrás lo pone el compositor, si lo hace. Sin escritorio
    // (KMS/DRM) no cambia nada que se note: detrás hay negro.
    bool transparent;
    // Sin esperar al monitor: tantos fotogramas como se pueda (o max_fps).
    // Por defecto se espera (vsync). TRAMA_VSYNC=0 también lo apaga.
    bool no_vsync;
    // Otro programa que pinta debajo de la interfaz (trama_layer.h), o NULL.
    // Tiene que vivir hasta que trama_app_run vuelva.
    const TramaLayer *layer;
    // La letra de font="mono" en esta ventana (un TTF u OTF). NULL: la del
    // tema o una del sistema. TRAMA_FONT_MONO gana a todas.
    const char *font_mono;
} TramaWindowOptions;

// Driver para la pantalla completa: "kmsdrm" si no hay escritorio (ni
// DISPLAY ni WAYLAND_DISPLAY) y SDL_VIDEODRIVER no elige otro; si no, NULL
// (pantalla completa en el escritorio). KMS/DRM dibuja directo en la tarjeta
// gráfica: sirve en una TTY, en un kiosco o en un instalador, sin X ni Wayland.
const char *trama_app_screen_driver(void);

// Fuente para el texto: TRAMA_FONT, la del tema o una del sistema. NULL si no hay.
const char *trama_app_find_font(void);

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
);

// El ratón en la ventana abierta (el del último frame) y si está pulsado el botón
// izquierdo y Mayúsculas. false sin ventana.
bool trama_app_pointer(int *x, int *y, bool *down, bool *shift);

// Pone un texto en el portapapeles. false sin ventana o si no se pudo.
bool trama_app_copy(const char *text);

#endif
