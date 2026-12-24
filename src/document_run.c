#include "document_run.h"

#include "app.h"
#include "page.h"
#include "theme.h"

#include <stdio.h>

int trama_document_run(const char* path, const TramaDocumentRunOptions* options) {
    TramaDocumentRunOptions none = { 0 };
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
        printf("Valid document: %s\n", path);
        trama_page_destroy(&page);
        return 0;
    }

    const char* font = trama_app_find_font();
    if (!font) {
        fprintf(stderr, "❌ No font found. Set TRAMA_FONT to the path of a TTF/OTF file.\n");
        trama_page_destroy(&page);
        return 1;
    }

    TramaWindowOptions window = {
        .max_frames = options->max_frames,
        .capture_path = options->capture_path,
        .fullscreen = options->screen,
        .video_driver = options->screen ? trama_app_screen_driver() : NULL,
        .max_fps = options->max_fps,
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
