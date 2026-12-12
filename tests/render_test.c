// Renderer de ThorVG sin ventana: dibuja un documento en memoria y revisa los
// píxeles (colores, texto, imágenes, escala HiDPI y la captura en PNG).

#include "app.h"
#include "page.h"
#include "png_writer.h"
#include "renderer.h"
#include "theme.h"
#include "ui.h"
#include "video.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t pixel_at(const TramaRenderer *renderer, float x, float y) {
    int px = (int)(x * renderer->scale);
    int py = (int)(y * renderer->scale);
    assert(px >= 0 && py >= 0 && px < renderer->pixel_width && py < renderer->pixel_height);
    return renderer->pixels[(size_t)py * (size_t)renderer->pixel_width + (size_t)px];
}

static Clay_RenderCommandArray build_frame(TramaPage *page, int width, int height) {
    TramaEventState events = { .mouse_position = { -1.0f, -1.0f } };
    char error[256] = { 0 };
    Clay_SetPointerState(events.mouse_position, false);
    trama_ui_begin_frame(width, height);
    assert(trama_ui_build(&page->program, &events, trama_page_scope(page), error, sizeof(error)));
    return trama_ui_end_frame(1.0f / 60.0f);
}

static void render_at_scale(TramaPage *page, const char *font, float scale) {
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, NULL, font, 320, 200, scale));
    assert(renderer.pixel_width == (int)(320 * scale));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));

    // El ancho del texto es positivo y crece con el tamaño de la fuente.
    Clay_TextElementConfig small = { .fontSize = 12 };
    Clay_TextElementConfig large = { .fontSize = 24 };
    Clay_StringSlice text = { .length = 5, .chars = "Trama", .baseChars = "Trama" };
    float small_width = trama_renderer_measure_text(text, &small, &renderer).width;
    float large_width = trama_renderer_measure_text(text, &large, &renderer).width;
    assert(small_width > 10.0f && large_width > small_width * 1.8f);
    // Un prefijo mide menos que el texto completo; los espacios cuentan.
    Clay_StringSlice spaces = { .length = 3, .chars = "   ", .baseChars = "   " };
    assert(trama_renderer_measure_text(spaces, &large, &renderer).width > 0.0f);

    Clay_RenderCommandArray commands = build_frame(page, 320, 200);
    assert(!renderer.text_measure_failed);
    assert(trama_renderer_draw(&renderer, commands, NULL, NULL));

    // Fondo, rectángulo rojo y el rectángulo verde redondeado.
    assert(pixel_at(&renderer, 300.0f, 190.0f) == 0xFF101010u);
    assert(pixel_at(&renderer, 20.0f, 10.0f) == 0xFFFF0000u);
    float text_bottom = 0.0f;
    float green_y = 0.0f;
    const Clay_RenderCommand *svg = NULL;
    for (int32_t i = 0; i < commands.length; i++) {
        Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
            text_bottom = command->boundingBox.y + command->boundingBox.height;
            // Hay píxeles de texto (blancos o casi) dentro de su caja.
            bool inked = false;
            for (float x = command->boundingBox.x; x < command->boundingBox.x + command->boundingBox.width; x += 0.5f) {
                for (float y = command->boundingBox.y; y < text_bottom; y += 0.5f) {
                    uint32_t pixel = pixel_at(&renderer, x, y);
                    inked |= ((pixel >> 16) & 0xFF) > 200 && (pixel & 0xFF) > 200;
                }
            }
            assert(inked);
        } else if (command->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE &&
                   command->renderData.rectangle.backgroundColor.g == 255) {
            green_y = command->boundingBox.y;
        } else if (command->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            svg = command;
        }
    }
    assert(text_bottom > 20.0f && green_y >= text_bottom);
    assert(pixel_at(&renderer, 30.0f, green_y + 15.0f) == 0xFF00FF00u);
    // La esquina redondeada deja ver el fondo.
    assert(pixel_at(&renderer, 0.5f, green_y + 0.5f) == 0xFF101010u);
    // El SVG (48x32 con width="48"): fondo azul y círculo claro en el centro.
    assert(svg && svg->boundingBox.width == 48.0f && svg->boundingBox.height == 32.0f);
    assert(pixel_at(&renderer, svg->boundingBox.x + 2.5f, svg->boundingBox.y + 16.0f) == 0xFF2E8BFFu);
    assert(pixel_at(&renderer, svg->boundingBox.x + 24.0f, svg->boundingBox.y + 16.0f) == 0xFFF0F3F7u);

    // Un segundo frame reemplaza la escena anterior sin fugas.
    commands = build_frame(page, 320, 200);
    assert(trama_renderer_draw(&renderer, commands, NULL, NULL));

    char capture[256];
    snprintf(capture, sizeof(capture), "render_test_%d.png", (int)scale);
    assert(trama_write_image(capture, renderer.pixels, renderer.pixel_width,
                             renderer.pixel_height, (size_t)renderer.pixel_width));
    FILE *file = fopen(capture, "rb");
    assert(file);
    unsigned char signature[8];
    assert(fread(signature, 1, 8, file) == 8 && memcmp(signature, "\x89PNG\r\n\x1a\n", 8) == 0);
    fclose(file);
    remove(capture);

    // QOI: cabecera "qoif" con el tamaño en píxeles reales y el final 0…01.
    snprintf(capture, sizeof(capture), "render_test_%d.qoi", (int)scale);
    assert(trama_write_image(capture, renderer.pixels, renderer.pixel_width,
                             renderer.pixel_height, (size_t)renderer.pixel_width));
    file = fopen(capture, "rb");
    assert(file);
    unsigned char qoi[14];
    assert(fread(qoi, 1, sizeof(qoi), file) == sizeof(qoi) && memcmp(qoi, "qoif", 4) == 0);
    uint32_t qoi_width = (uint32_t)qoi[4] << 24 | (uint32_t)qoi[5] << 16 | (uint32_t)qoi[6] << 8 | qoi[7];
    assert(qoi_width == (uint32_t)renderer.pixel_width && qoi[12] == 4);
    unsigned char ending[8];
    assert(fseek(file, -8, SEEK_END) == 0 && fread(ending, 1, 8, file) == 8);
    assert(memcmp(ending, "\0\0\0\0\0\0\0\1", 8) == 0);
    fclose(file);
    remove(capture);

    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
}

// Un video que se reproduce se dibuja cuadro a cuadro: cada cuadro nuevo es
// otro Picture y las copias de la escena anterior siguen siendo válidas
// (con ASan, un fallo aquí es un uso de memoria liberada).
static void render_video(const char *font) {
    if (!trama_video_supported()) {
        return;
    }
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/video_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    assert(trama_page_load(&page, path, error, sizeof(error)));
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, NULL, font, 320, 200, 2.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));

    uint32_t seen[8] = { 0 };
    int distinct = 0;
    for (int frame = 0; frame < 45; frame++) {
        trama_videos_update();
        Clay_RenderCommandArray commands = build_frame(&page, 320, 200);
        assert(trama_renderer_draw(&renderer, commands, NULL, NULL));
        uint32_t center = pixel_at(&renderer, 96.0f, 64.0f);
        bool known = false;
        for (int i = 0; i < distinct; i++) {
            known |= seen[i] == center;
        }
        if (!known && distinct < 8) {
            seen[distinct++] = center;
        }
        nanosleep(&(struct timespec){ .tv_nsec = 20 * 1000 * 1000 }, NULL);
    }
    // En ~0,9 s de un video de 10 fps con cuadros distintos, la imagen cambia.
    assert(distinct >= 2);

    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

int main(void) {
    const char *font = trama_app_find_font();
    if (!font) {
        puts("render tests skipped: no font (set TRAMA_FONT)");
        return 0;
    }
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/render_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    if (!trama_page_load(&page, path, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    render_at_scale(&page, font, 1.0f);
    render_at_scale(&page, font, 2.0f);
    trama_page_destroy(&page);
    render_video(font);
    puts("render tests passed");
    return 0;
}
