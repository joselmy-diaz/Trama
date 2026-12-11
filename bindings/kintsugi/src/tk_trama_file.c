#include "tk_trama_file.h"

#include "app.h"
#include "page.h"
#include "theme.h"

#include <stdio.h>

int tk_trama_file_run(const char* path, const TkTramaFileOptions* options) {
    TkTramaFileOptions none = { 0 };
    if (!options) options = &none;

    char error[512] = { 0 };
    if (!trama_theme_load(options->theme_path, error, sizeof error)) {
        fprintf(stderr, "❌ %s\n", error);
        return 1;
    }

    TramaPage page = { 0 };
    if (!trama_page_load(&page, path, error, sizeof error)) {
        fprintf(stderr, "❌ %s\n", error);
        trama_page_destroy(&page);
        return 1;
    }
    if (options->check_only) {
        printf("Documento válido: %s\n", path);
        trama_page_destroy(&page);
        return 0;
    }

    const char* font = trama_app_find_font();
    if (!font) {
        fprintf(stderr, "❌ No se encontró una fuente. Define TRAMA_FONT con la ruta a un archivo TTF/OTF.\n");
        trama_page_destroy(&page);
        return 1;
    }

    TramaWindowOptions window = {
        .max_frames = options->max_frames,
        .capture_path = options->capture_path,
    };
    if (options->width > 0 && options->height > 0) {
        window.size_provided = true;
        window.width = options->width;
        window.height = options->height;
    }
    TramaDocumentSource source;
    trama_page_document_source(&page, &source);
    int result = trama_app_run(&source, &window, font);
    trama_page_destroy(&page);
    return result == 0 ? 0 : 1;
}
