// Las llamadas clave (trama_host.h) de esta Trama: lo que kintsugictl usa
// para abrir documentos .trama sin enlazar Trama.

#include "tk_host.h"

#include <stddef.h>

#include "document_run.h"
#include "theme_command.h"

#ifndef TRAMA_VERSION
#define TRAMA_VERSION "0.0.0"
#endif
#ifndef TRAMA_NAME
#define TRAMA_NAME "trama"
#endif
#ifndef TRAMA_FEATURES
#define TRAMA_FEATURES "window,screen,svg"
#endif

static int open_file(const char* path, const TramaHostOpenOptions* options) {
    TramaDocumentRunOptions o = { 0 };
    // Un anfitrión más viejo manda una estructura más corta: los campos que
    // no conoce quedan en cero.
    TramaHostOpenOptions in = { 0 };
    if (options) {
        size_t n = options->size < sizeof in ? options->size : sizeof in;
        const unsigned char* from = (const unsigned char*)options;
        unsigned char* to = (unsigned char*)&in;
        for (size_t i = 0; i < n; i++) to[i] = from[i];
    }
    o.theme_path = in.theme;
    o.check_only = in.check_only;
    o.width = in.width;
    o.height = in.height;
    o.max_frames = in.max_frames;
    o.capture_path = in.capture_path;
    o.screen = in.screen;
    o.max_fps = in.max_fps;
    return trama_document_run(path, &o);
}

static int theme_command(int argc, const char* argv[]) {
    return trama_theme_command("kintsugictl", argc, argv);
}

// La capa de la próxima ventana de este hilo (la recoge tk_host_take_layer).
static _Thread_local const TramaLayer* next_layer;

static bool set_layer(const TramaLayer* layer) {
    next_layer = NULL;
    if (layer && (layer->size < offsetof(TramaLayer, stream) || !layer->open || !layer->frame || !layer->draw)) return false;
    next_layer = layer;
    return true;
}

const TramaLayer* tk_host_take_layer(void) {
    const TramaLayer* layer = next_layer;
    next_layer = NULL;
    return layer;
}

static const TramaHostApi API = {
    .api_version = TRAMA_HOST_API_VERSION,
    .size = sizeof(TramaHostApi),
    .name = TRAMA_NAME,
    .version = TRAMA_VERSION,
    .features = TRAMA_FEATURES,
    .open_file = open_file,
    .theme_command = theme_command,
    .set_layer = set_layer,
};

__attribute__((visibility("default"))) const TramaHostApi* trama_host_api(void) {
    return &API;
}
