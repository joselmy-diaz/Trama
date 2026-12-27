// Lo que este plugin da a otros programas además de sus funciones: abrir
// documentos .trama (kintsugictl, `opens` en trama.plugin) y las ventanas de lo que lanza vm.run.

#include "tk_host.h"

#include "document_run.h"
#include "kintsugi_sdk.h"

#include <stdlib.h>
#include <string.h>

KFN_PLUGIN_OPEN(path, options) {
    double frames = kv_number_or(kfn_option(options, "frames"), 0);
    TramaDocumentRunOptions o = {
        .theme_path = kfn_option_text(options, "theme"),
        .check_only = kv_is_true(kfn_option(options, "check")),
        .width = kv_num_to_int(kv_number_or(kfn_option(options, "width"), 0)),
        .height = kv_num_to_int(kv_number_or(kfn_option(options, "height"), 0)),
        .max_frames = frames > 0 ? (unsigned long)frames : 0,
        .capture_path = kfn_option_text(options, "capture"),
        .screen = kv_is_true(kfn_option(options, "screen")),
        .max_fps = kv_number_or(kfn_option(options, "max_fps"), 0),
    };
    return trama_document_run(path, &o) == 0 ? 0 : 1;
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
