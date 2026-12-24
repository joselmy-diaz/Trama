// Respuestas del socket de Hyprland (j/clients, j/monitors) y el ancla de
// trama.window({widget: {anchor}}): hyprland.c. El socket es de otro
// programa: lo que devuelva no puede tumbar la ventana.
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "hyprland.h"

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const char* json = (const char*)data;
    TramaHyprClient client;
    trama_hypr_find_client(json, size, 4242, &client);
    trama_hypr_find_client(json, size, 1, &client);
    TramaHyprMonitor monitor;
    if (trama_hypr_find_monitor(json, size, 0, &monitor) ||
        trama_hypr_find_monitor(json, size, -1, &monitor)) {
        int x = 0, y = 0;
        trama_hypr_place(&monitor, TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT, 20, 260, 190, &x, &y);
        trama_hypr_place(&monitor, 0, 0, 100, 100, &x, &y);
    }
    // El ancla es un texto acabado en '\0'.
    char* text = malloc(size + 1);
    if (!text) return 0;
    memcpy(text, data, size);
    text[size] = '\0';
    unsigned anchor = 0;
    trama_hypr_parse_anchor(text, &anchor);
    free(text);
    return 0;
}
