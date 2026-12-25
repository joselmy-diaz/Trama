#ifndef TRAMA_BACKEND_H
#define TRAMA_BACKEND_H

// Lo que Trama necesita del sistema de ventanas: abrir una superficie, leer
// la entrada y mostrar los píxeles que dibuja el renderer. app.c (el bucle,
// la interfaz y el menú) solo habla con esto; cada sistema es
// un backend (backend_sdl.c: SDL2, en X11, Wayland y KMS/DRM; backend_remote.c:
// por un socket, para enseñarlo en otro sitio).
//
// Coordenadas: unidades lógicas de la ventana (las del layout). Los píxeles
// de present son los reales (escala HiDPI incluida).

#include "app.h"
#include "renderer.h"
#include "ui.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TRAMA_INPUT_QUIT,          // cerrar la ventana
    TRAMA_INPUT_RESIZED,       // cambió el tamaño
    TRAMA_INPUT_WHEEL,         // rueda o dos dedos: dx, dy (add: se suma a lo de este frame)
    TRAMA_INPUT_BUTTON_DOWN,   // button en (x, y)
    TRAMA_INPUT_BUTTON_UP,
    TRAMA_INPUT_KEY_DOWN,      // key, name, repeat, shift, ctrl
    TRAMA_INPUT_KEY_UP,        // key, name
    TRAMA_INPUT_TEXT,          // text (UTF-8)
    TRAMA_INPUT_EXPOSED        // el sistema perdió lo mostrado: hay que repintar todo
} TramaInputType;

typedef enum {
    TRAMA_BUTTON_LEFT = 1,
    TRAMA_BUTTON_MIDDLE = 2,
    TRAMA_BUTTON_RIGHT = 3,
    TRAMA_BUTTON_BACK = 4,     // los laterales
    TRAMA_BUTTON_FORWARD = 5
} TramaButton;

// Las teclas que la interfaz trata aparte; las demás son TRAMA_KEY_OTHER
// (su nombre sigue llegando a los scripts en name).
typedef enum {
    TRAMA_KEY_OTHER = 0,
    TRAMA_KEY_BACKSPACE,
    TRAMA_KEY_DELETE,
    TRAMA_KEY_LEFT,
    TRAMA_KEY_RIGHT,
    TRAMA_KEY_HOME,
    TRAMA_KEY_END,
    TRAMA_KEY_UP,
    TRAMA_KEY_DOWN,
    TRAMA_KEY_ENTER,
    TRAMA_KEY_TAB,
    TRAMA_KEY_ESCAPE,
    TRAMA_KEY_F3,
    TRAMA_KEY_A,
    TRAMA_KEY_C,
    TRAMA_KEY_Q,
    TRAMA_KEY_V,
    TRAMA_KEY_X
} TramaKey;

typedef struct {
    TramaInputType type;
    int x, y;                 // BUTTON_*: dónde
    TramaButton button;
    float dx, dy;             // WHEEL
    bool add;
    TramaKey key;             // KEY_*
    bool repeat, shift, ctrl, alt;
    char name[32];            // nombre de la tecla, el de SDL ("Return", "A", "Left")
    char text[32];            // TEXT
} TramaInput;

// Dónde está el puntero ahora y si el botón izquierdo está pulsado.
typedef struct {
    int x, y;
    bool left_down;
} TramaPointerState;

typedef struct TramaBackend TramaBackend;

typedef struct {
    // Siguiente evento de este frame; false cuando no quedan.
    bool (*next_input)(TramaBackend *backend, TramaInput *input);
    void (*pointer)(TramaBackend *backend, TramaPointerState *state);
    // Tamaño lógico y escala (píxeles reales por unidad; TRAMA_SCALE la cambia en app.c).
    void (*size)(TramaBackend *backend, int *width, int *height, float *scale);
    // x, y y la pantalla de TramaFrameInfo (0 si el sistema no lo dice).
    void (*geometry)(TramaBackend *backend, TramaFrameInfo *info);
    // Muestra el frame: ARGB8888 premultiplicado, pixel_width × pixel_height
    // (con la GPU, pixels es NULL: ya está pintado en la ventana).
    // `changed` es lo único distinto del frame anterior (NULL: todo; vacío:
    // nada, y el backend puede no mostrar nada si no lo necesita).
    bool (*present)(TramaBackend *backend, const uint32_t *pixels, int pixel_width, int pixel_height,
                    const TramaRegion *changed);
    // Texto del portapapeles (malloc; lo libera quien llama) o NULL.
    char *(*clipboard_get)(TramaBackend *backend);
    bool (*clipboard_set)(TramaBackend *backend, const char *text);
    // Motivo del último fallo.
    const char *(*error)(TramaBackend *backend);
    void (*close)(TramaBackend *backend);
    // Espera hasta `seconds` a que llegue un evento (se llama cuando nada
    // cambió y no hubo que mostrar nada). NULL: no espera.
    void (*wait)(TramaBackend *backend, double seconds);
    // Motor de GPU: el contexto de OpenGL de la ventana (activo en este
    // hilo), o NULL si se dibuja con la CPU. Con él, present no recibe
    // píxeles: cambia los búferes de la ventana. NULL: siempre la CPU.
    void *(*gl_context)(TramaBackend *backend);
    // El renderer no pudo usar la GPU: suelta el contexto y sigue con la
    // CPU en la misma ventana. false si tampoco se pudo.
    bool (*gl_fallback)(TramaBackend *backend);
    // Con la GPU: copia lo pintado (antes de present) en `pixels`, ARGB8888
    // de arriba abajo. Para las capturas; NULL o false si no se puede.
    bool (*read_pixels)(TramaBackend *backend, uint32_t *pixels, int pixel_width, int pixel_height);
    // La forma del cursor del sistema (resize: las flechas de cambiar el
    // tamaño). Se llama solo cuando cambia. NULL: siempre la flecha.
    void (*cursor)(TramaBackend *backend, TramaCursor cursor);
    // Con la GPU: una función de OpenGL por su nombre (capas, gl_layer.h).
    void *(*gl_proc)(TramaBackend *backend, const char *name);
} TramaBackendOps;

struct TramaBackend {
    const TramaBackendOps *ops;
};

// SDL2. NULL si no se pudo abrir (ya escribió el motivo en stderr).
TramaBackend *trama_backend_sdl_open(const TramaWindowOptions *options);

// Sin ventana, por un socket (backend_remote.c): si TRAMA_REMOTE_FD lo pide.
bool trama_backend_remote_wanted(void);
// NULL si no se pudo (ya escribió el motivo en stderr).
TramaBackend *trama_backend_remote_open(const TramaWindowOptions *options);

// trama_app_run con un backend ya abierto (NULL: el de SDL). La app lo
// cierra al terminar (ops->close), también si falla al abrir.
int trama_app_run_with_backend(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path,
    TramaBackend *backend
);

#endif
