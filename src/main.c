#include "app.h"
#include "page.h"
#include "theme.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef TRAMA_SOURCE_DIR
#define TRAMA_SOURCE_DIR "."
#endif

static bool parse_dimension(const char *text, int *dimension) {
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value <= 0 || value > 16384) {
        return false;
    }
    *dimension = (int)value;
    return true;
}

static bool parse_size(const char *text, int *width, int *height) {
    const char *separator = strchr(text, 'x');
    if (!separator) {
        separator = strchr(text, 'X');
    }
    if (!separator || separator == text || separator[1] == '\0') {
        return false;
    }
    size_t width_length = (size_t)(separator - text);
    if (width_length >= 16) {
        return false;
    }
    char width_text[16];
    memcpy(width_text, text, width_length);
    width_text[width_length] = '\0';
    return parse_dimension(width_text, width) &&
        parse_dimension(separator + 1, height);
}

int main(int argc, char **argv) {
    bool check_only = false;
    const char *theme_path = NULL;
    TramaWindowOptions window_options = { 0 };
    const char *path = TRAMA_SOURCE_DIR "/examples/basic.trama";
    bool path_provided = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) {
            check_only = true;
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (window_options.size_provided ||
                !parse_size(argv[++i], &window_options.width, &window_options.height)) {
                fprintf(stderr, "Tamano invalido. Usa --size ANCHOxALTO.\n");
                return 2;
            }
            window_options.size_provided = true;
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            if (window_options.size_provided ||
                !parse_dimension(argv[++i], &window_options.width)) {
                fprintf(stderr, "Ancho invalido.\n");
                return 2;
            }
            window_options.size_provided = true;
            window_options.height = -1;
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            if (!window_options.size_provided ||
                window_options.height != -1 ||
                !parse_dimension(argv[++i], &window_options.height)) {
                fprintf(stderr, "Usa --width ANCHO --height ALTO.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            // Cierra la ventana tras N frames (pruebas automáticas).
            char *end = NULL;
            window_options.max_frames = strtoul(argv[++i], &end, 10);
            if (!end || *end != '\0' || window_options.max_frames == 0) {
                fprintf(stderr, "--frames requiere un numero positivo.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            // Guarda el último frame al cerrar (con --frames: captura sin intervenir).
            window_options.capture_path = argv[++i];
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            theme_path = argv[++i];
        } else if (argv[i][0] != '-' && !path_provided) {
            path = argv[i];
            path_provided = true;
        } else {
            fprintf(
                stderr,
                "Uso: %s [--size ANCHOxALTO | --width ANCHO --height ALTO] [--theme archivo.conf] [--check] [--frames N] [--capture archivo.png] [archivo.trama]\n",
                argv[0]
            );
            return 2;
        }
    }
    if (window_options.size_provided && window_options.height <= 0) {
        fprintf(stderr, "Al especificar --width, tambien debes especificar --height.\n");
        return 2;
    }

    char theme_error[512] = { 0 };
    if (!trama_theme_load(theme_path, theme_error, sizeof(theme_error))) {
        fprintf(stderr, "%s\n", theme_error);
        return 1;
    }

    TramaPage page = { 0 };
    char page_error[512] = { 0 };
    if (!trama_page_load(&page, path, page_error, sizeof(page_error))) {
        fprintf(stderr, "%s\n", page_error);
        trama_page_destroy(&page);
        return 1;
    }
    if (check_only) {
        printf("Documento valido: %s\n", path);
        trama_page_destroy(&page);
        return 0;
    }

    const char *font_path = trama_app_find_font();
    if (!font_path) {
        fprintf(stderr, "No se encontro una fuente. Define TRAMA_FONT con la ruta a un archivo TTF/OTF.\n");
        trama_page_destroy(&page);
        return 1;
    }

    TramaDocumentSource source;
    trama_page_document_source(&page, &source);
    int result = trama_app_run(&source, &window_options, font_path);
    trama_page_destroy(&page);
    return result;
}
