// Lo que este plugin da a otros programas además de sus funciones: abrir
// documentos .trama (kintsugictl, `opens` en trama.plugin), poner una capa en
// una ventana (Karakuri) y las ventanas de lo que lanza vm.run.

#include "tk_host.h"

#include "document_run.h"
#include "kintsugi_sdk.h"

#include <stdlib.h>
#include <string.h>

static const char* text_option(KValue options, const char* name) {
    KValue v = dc_is_dict(options) ? dc_dict_get(options, name) : KV_NULL;
    return dc_is_string(v) ? dc_string_chars(v) : NULL;
}

static double number_option(KValue options, const char* name) {
    KValue v = dc_is_dict(options) ? dc_dict_get(options, name) : KV_NULL;
    return kv_is_number(v) ? kv_to_number(v) : 0;
}

static bool true_option(KValue options, const char* name) {
    return dc_is_dict(options) && kv_is_true(dc_dict_get(options, name));
}

KFN_PLUGIN_OPEN(path, options) {
    double frames = number_option(options, "frames");
    TramaDocumentRunOptions o = {
        .theme_path = text_option(options, "theme"),
        .check_only = true_option(options, "check"),
        .width = (int)number_option(options, "width"),
        .height = (int)number_option(options, "height"),
        .max_frames = frames > 0 ? (unsigned long)frames : 0,
        .capture_path = text_option(options, "capture"),
        .screen = true_option(options, "screen"),
        .max_fps = number_option(options, "max_fps"),
    };
    return trama_document_run(path, &o) == 0 ? 0 : 1;
}

// La capa de la próxima ventana de este hilo (la recoge tk_host_take_layer).
static _Thread_local const TramaLayer* next_layer;

__attribute__((visibility("default"))) bool trama_set_layer(const TramaLayer* layer) {
    next_layer = NULL;
    if (layer && (layer->size < sizeof(TramaLayer) || !layer->open || !layer->frame || !layer->draw)) return false;
    next_layer = layer;
    return true;
}

const TramaLayer* tk_host_take_layer(void) {
    const TramaLayer* layer = next_layer;
    next_layer = NULL;
    return layer;
}

void tk_host_run_environment(void) {
    const char* window = getenv("KINTSUGI_RUN_WINDOW");
    if (!window) return;
    // La captura y el ratón grabado que hubiera son de quien lo lanzó.
    unsetenv("TRAMA_INPUT");
    unsetenv("TRAMA_CAPTURE");
    const char* capture = getenv("KINTSUGI_RUN_CAPTURE");
    if (capture) setenv("TRAMA_CAPTURE", capture, 1);
    if (strcmp(window, "no") == 0) {
        setenv("SDL_VIDEODRIVER", "dummy", 1);
        setenv("TRAMA_FRAMES", "2", 1);
    }
    unsetenv("KINTSUGI_RUN_WINDOW");
    unsetenv("KINTSUGI_RUN_CAPTURE");
}
