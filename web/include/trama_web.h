#ifndef TRAMA_WEB_H
#define TRAMA_WEB_H

// TramaWeb: sirve un documento .trama al navegador.
//
// El servidor guarda el estado de cada visitante (una sesión con su propia
// copia de la página: variables de <context>, navegación, <outlet>) y
// convierte el árbol a HTML y CSS con el mismo modelo de layout que la
// ventana (Clay): column/row/grid son cajas flex, `fill` crece, `auto` se
// ajusta al contenido y los números son píxeles. Los eventos (`onclick`,
// `onhover`, teclas, escribir en un <input>...) llegan por POST, se ejecutan
// con el lenguaje de acciones de Trama y la respuesta trae el HTML nuevo.
//
// Imágenes y videos los carga el navegador desde la carpeta del documento.

#include "web_buffer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TRAMA_WEB_TOKEN_LENGTH 32   // hex: 128 bits aleatorios

typedef struct TramaWebApp TramaWebApp;

typedef struct {
    size_t max_sessions;          // 0 = 200
    unsigned idle_timeout_seconds; // 0 = 30 minutos
} TramaWebAppOptions;

// Carga y valida el documento (y el tema ya cargado con trama_theme_load).
TramaWebApp *trama_web_app_create(
    const char *document_path,
    const TramaWebAppOptions *options,
    char *error,
    size_t error_size
);
void trama_web_app_destroy(TramaWebApp *app);
const char *trama_web_app_title(const TramaWebApp *app);
// Carpeta del documento (ruta real): solo se sirven archivos de dentro.
const char *trama_web_app_root(const TramaWebApp *app);

// --- Sesiones (seguras entre hilos) -----------------------------------------

typedef enum {
    TRAMA_WEB_OK = 0,
    TRAMA_WEB_BAD_REQUEST,   // evento o nodo que no existe, valor demasiado largo
    TRAMA_WEB_NO_SESSION,    // la sesión caducó: el cliente recarga la página
    TRAMA_WEB_ACTION_FAILED, // la acción del documento falló (mensaje en error)
    TRAMA_WEB_SERVER_ERROR   // sin memoria, no se pudo cargar la página...
} TramaWebStatus;

// Contenido de #trama-root para la sesión `token` (si no existe o es NULL,
// crea una y deja su token en `new_token`). `render_version` identifica este
// HTML: los eventos lo devuelven para saber a qué nodos se refieren.
TramaWebStatus trama_web_render_page(
    TramaWebApp *app,
    const char *token,
    char new_token[TRAMA_WEB_TOKEN_LENGTH + 1],
    unsigned viewport_width,
    WebBuffer *html,
    uint64_t *render_version,
    char *error,
    size_t error_size
);

#define TRAMA_WEB_MAX_EVENT_NODES 64

typedef struct {
    const char *name;       // onclick, onhover, onmousedown, onmouseup, onwheel,
                            // onkeydown, onkeyup, input, resize, viewport
    // Índices data-n del último HTML. Los eventos del puntero llegan a todos
    // los elementos bajo el cursor que los escuchan, de fuera hacia dentro
    // (como en la ventana). Vacío en teclas, resize y viewport.
    const long *nodes;
    size_t node_count;
    const char *value;      // texto del <input> (evento "input")
    uint64_t render_version;
    unsigned viewport_width;
} TramaWebEvent;

// Ejecuta el evento y deja el HTML nuevo en `html`. Si el HTML del cliente
// era viejo (otra pestaña cambió la página), no ejecuta nada y solo responde
// con el HTML actual.
TramaWebStatus trama_web_handle_event(
    TramaWebApp *app,
    const char *token,
    const TramaWebEvent *event,
    WebBuffer *html,
    uint64_t *render_version,
    char *error,
    size_t error_size
);

// --- Servidor HTTP ------------------------------------------------------------

typedef struct TramaWebServer TramaWebServer;

typedef struct {
    const char *host;   // NULL = 127.0.0.1
    uint16_t port;      // 0 = uno libre (ver trama_web_server_port)
    bool log_requests;
} TramaWebServerOptions;

// Abre el puerto y atiende en un hilo propio.
TramaWebServer *trama_web_server_start(
    TramaWebApp *app,
    const TramaWebServerOptions *options,
    char *error,
    size_t error_size
);
uint16_t trama_web_server_port(const TramaWebServer *server);
// Deja de aceptar conexiones, espera a las que están en curso y libera.
void trama_web_server_stop(TramaWebServer *server);

#endif
