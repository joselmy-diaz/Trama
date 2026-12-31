// El programa de la orden `kintsugictl theme` (bindings/kintsugi/trama.plugin): la orden
// `theme` del programa `trama`, sin abrir ventanas ni cargar SDL.
#include "theme_command.h"

#include <stdlib.h>

int main(int argc, char *argv[]) {
    const char **args = calloc((size_t)argc + 2, sizeof *args);
    if (!args) return 1;
    args[0] = "kintsugictl";
    args[1] = "theme";
    for (int i = 1; i < argc; i++) args[i + 1] = argv[i];
    int code = trama_theme_command("kintsugictl", argc + 1, args);
    free(args);
    return code;
}
