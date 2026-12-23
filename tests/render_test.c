// Renderer de ThorVG sin ventana: dibuja un documento en memoria y revisa los
// píxeles (colores, texto, imágenes, escala HiDPI y la captura en PNG).

#include "animation.h"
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
    assert(trama_renderer_initialize(&renderer, font, 320, 200, scale));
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
    assert(trama_renderer_draw(&renderer, commands, NULL));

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
    assert(text_bottom > 20.0f && green_y >= text_bottom - 0.5f);   // la caja, en un píxel entero
    assert(pixel_at(&renderer, 30.0f, green_y + 15.0f) == 0xFF00FF00u);
    // La esquina redondeada deja ver el fondo.
    assert(pixel_at(&renderer, 0.5f, green_y + 0.5f) == 0xFF101010u);
    // El SVG (48x32 con width="48"): fondo azul y círculo claro en el centro.
    assert(svg && svg->boundingBox.width == 48.0f && svg->boundingBox.height == 32.0f);
    assert(pixel_at(&renderer, svg->boundingBox.x + 2.5f, svg->boundingBox.y + 16.0f) == 0xFF2E8BFFu);
    assert(pixel_at(&renderer, svg->boundingBox.x + 24.0f, svg->boundingBox.y + 16.0f) == 0xFFF0F3F7u);

    // Un segundo frame reemplaza la escena anterior sin fugas.
    commands = build_frame(page, 320, 200);
    assert(trama_renderer_draw(&renderer, commands, NULL));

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
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 2.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));

    uint32_t seen[8] = { 0 };
    int distinct = 0;
    for (int frame = 0; frame < 45; frame++) {
        trama_videos_update();
        Clay_RenderCommandArray commands = build_frame(&page, 320, 200);
        assert(trama_renderer_draw(&renderer, commands, NULL));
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

// opacity en una imagen mezcla sus píxeles con lo de detrás, sin recuadro.
static void render_image_opacity(const char *font) {
    TramaPage page = { 0 };
    char error[512] = { 0 };
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/image_opacity_test.trama", error, sizeof(error)));
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    Clay_RenderCommandArray commands = build_frame(&page, 320, 200);
    assert(trama_renderer_draw(&renderer, commands, NULL));
    // vector.svg (48x32): esquinas transparentes, fondo #2E8BFF. Al 50 % sobre #101010.
    assert(pixel_at(&renderer, 0.5f, 0.5f) == 0xFF101010u);
    uint32_t half = pixel_at(&renderer, 2.5f, 16.0f);
    assert(abs((int)((half >> 16) & 0xFF) - 0x1F) <= 2 && abs((int)((half >> 8) & 0xFF) - 0x4D) <= 2 &&
           abs((int)(half & 0xFF) - 0x87) <= 2);
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

static double motion_time;
static double motion_clock(void) { return motion_time; }

// Un fotograma con el puntero en (x, y) a la hora `t` del motor de animaciones.
static uint32_t motion_frame(TramaPage *page, TramaRenderer *renderer, double t, float x, float y,
                             float px, float py) {
    motion_time = t;
    TramaEventState events = { .mouse_position = { x, y } };
    char error[256] = { 0 };
    Clay_SetPointerState(events.mouse_position, false);
    trama_ui_begin_frame(320, 200);
    assert(trama_ui_build(&page->program, &events, trama_page_scope(page), error, sizeof(error)));
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    assert(trama_renderer_draw(renderer, commands, NULL));
    return pixel_at(renderer, px, py);
}

// hover: con transition: el fondo va de negro a rojo en un segundo (lineal),
// con el reloj del motor fijado por la prueba; opacity-50 mezcla con el fondo.
static void render_motion(const char *font) {
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/motion_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    assert(trama_page_load(&page, path, error, sizeof(error)));
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    trama_animation_set_clock(motion_clock);

    assert(motion_frame(&page, &renderer, 10.0, -1.0f, -1.0f, 50.0f, 50.0f) == 0xFF000000u);
    assert(motion_frame(&page, &renderer, 10.0, -1.0f, -1.0f, 50.0f, 50.0f) == 0xFF000000u);
    // Verde al 50 % sobre #101010.
    uint32_t green = pixel_at(&renderer, 50.0f, 120.0f);
    assert(((green >> 8) & 0xFF) >= 0x80 && ((green >> 8) & 0xFF) <= 0x90 && (green & 0xFF) <= 0x10);
    // Clay sabe que está encima un fotograma después de mover el puntero.
    motion_frame(&page, &renderer, 11.0, 50.0f, 50.0f, 50.0f, 50.0f);
    motion_frame(&page, &renderer, 11.0, 50.0f, 50.0f, 50.0f, 50.0f);
    assert(trama_animation_running());
    uint32_t half = motion_frame(&page, &renderer, 11.5, 50.0f, 50.0f, 50.0f, 50.0f);
    uint32_t red = (half >> 16) & 0xFF;
    assert(red >= 0x70 && red <= 0x90 && (half & 0xFFFF) == 0);
    assert(motion_frame(&page, &renderer, 12.1, 50.0f, 50.0f, 50.0f, 50.0f) == 0xFFFF0000u);
    assert(!trama_animation_running());
    // Sale el puntero: vuelve a negro con la misma transición.
    motion_frame(&page, &renderer, 13.0, -1.0f, -1.0f, 50.0f, 50.0f);
    motion_frame(&page, &renderer, 13.0, -1.0f, -1.0f, 50.0f, 50.0f);
    red = (motion_frame(&page, &renderer, 13.5, -1.0f, -1.0f, 50.0f, 50.0f) >> 16) & 0xFF;
    assert(red >= 0x70 && red <= 0x90);
    assert(motion_frame(&page, &renderer, 14.1, -1.0f, -1.0f, 50.0f, 50.0f) == 0xFF000000u);

    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

// exit-fade: al desaparecer el elemento (otra versión del documento sin
// él, con el mismo renderer), se sigue viendo y se desvanece con su curva
// (400 ms, lineal); luego, el fondo.
static double exit_now;
static double exit_clock(void) { return exit_now; }

static uint32_t exit_frame(TramaPage *page, TramaRenderer *renderer, double at) {
    exit_now = at;
    Clay_RenderCommandArray commands = build_frame(page, 320, 200);
    assert(trama_renderer_draw(renderer, commands, NULL));
    return pixel_at(renderer, 50.0f, 30.0f);
}

static void render_exit(const char *font) {
    TramaPage shown = { 0 }, gone = { 0 };
    char error[512] = { 0 };
    assert(trama_page_load(&shown, TRAMA_TEST_DIR "/exit_test.trama", error, sizeof(error)));
    assert(trama_page_load(&gone, TRAMA_TEST_DIR "/exit_gone_test.trama", error, sizeof(error)));
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    trama_animation_set_clock(exit_clock);

    assert(exit_frame(&shown, &renderer, 20.0) == 0xFFFF0000u);
    assert(exit_frame(&shown, &renderer, 20.02) == 0xFFFF0000u);
    // Ya no está: su fantasma, a punto de empezar a irse.
    uint32_t start = exit_frame(&gone, &renderer, 20.04);
    assert(((start >> 16) & 0xFF) >= 0xF0);
    // A la mitad (200 ms, lineal): rojo a medias sobre #101010.
    uint32_t half = exit_frame(&gone, &renderer, 20.24);
    unsigned red = (half >> 16) & 0xFF;
    assert(red >= 0x70 && red <= 0x98);
    assert(trama_animation_running());
    // Terminó: el fondo, también en lo que repintó la última vez.
    assert(exit_frame(&gone, &renderer, 20.5) == 0xFF101010u);
    assert(exit_frame(&gone, &renderer, 20.52) == 0xFF101010u);
    // Vuelve: se ve tal cual (sin fantasma de por medio).
    assert(exit_frame(&shown, &renderer, 21.0) == 0xFFFF0000u);
    // Otra página: lo que se iba se olvida.
    exit_frame(&gone, &renderer, 21.02);
    trama_renderer_forget_ghosts(&renderer);
    assert(exit_frame(&gone, &renderer, 21.04) == 0xFF101010u);

    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&shown);
    trama_page_destroy(&gone);
}

// draggable: levantado, se dibuja donde va el ratón, encima de todo y sin el
// recorte de su <scroll>; su sitio queda vacío. Al soltarlo, vuelve.
static uint32_t dnd_frame(TramaPage *page, TramaRenderer *renderer, float x, float y, bool down, bool pressed,
                          float px, float py) {
    TramaEventState events = { .mouse_position = { x, y }, .mouse_down = down, .mouse_pressed = pressed,
                               .mouse_clicked = pressed, .mouse_released = !down && !pressed };
    char error[256] = { 0 };
    exit_now += 1.0 / 60.0;
    Clay_SetPointerState(events.mouse_position, down);
    trama_ui_begin_frame(320, 200);
    assert(trama_ui_build(&page->program, &events, trama_page_scope(page), error, sizeof(error)));
    assert(trama_renderer_draw(renderer, trama_ui_end_frame(1.0f / 60.0f), NULL));
    return pixel_at(renderer, px, py);
}

static void render_dnd(const char *font) {
    TramaPage page = { 0 };
    char error[512] = { 0 };
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/dnd_render_test.trama", error, sizeof(error)));
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    exit_now = 40.0;
    trama_animation_set_clock(exit_clock);

    for (int i = 0; i < 2; i++) assert(dnd_frame(&page, &renderer, 300, 190, false, false, 50, 20) == 0xFFFF0000u);
    assert(dnd_frame(&page, &renderer, 50, 20, true, true, 50, 150) == 0xFF0000FFu);
    assert(dnd_frame(&page, &renderer, 60, 30, true, false, 50, 150) == 0xFF0000FFu);
    // Cogido por (50, 20): con el ratón en (50, 150) va de y 130 a 170.
    assert(dnd_frame(&page, &renderer, 50, 150, true, false, 50, 150) == 0xFFFF0000u);
    assert(pixel_at(&renderer, 50, 20) == 0xFF101010u);     // su sitio, vacío
    assert(pixel_at(&renderer, 200, 150) == 0xFF0000FFu);   // el resto, como estaba
    assert(pixel_at(&renderer, 50, 125) == 0xFF0000FFu);
    // Otro sitio: lo de antes se repinta (no queda rastro).
    assert(dnd_frame(&page, &renderer, 250, 150, true, false, 250, 150) == 0xFFFF0000u);
    assert(pixel_at(&renderer, 50, 150) == 0xFF0000FFu);
    // Soltado: vuelve a su sitio.
    dnd_frame(&page, &renderer, 250, 150, false, false, 50, 20);
    for (int i = 0; i < 90; i++) dnd_frame(&page, &renderer, 250, 150, false, false, 50, 20);
    assert(pixel_at(&renderer, 50, 20) == 0xFFFF0000u);
    assert(pixel_at(&renderer, 250, 150) == 0xFF0000FFu);

    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

// translate, rotate y scale (también dentro de un <scroll>, que recorta), y
// hover: con transition-transform: la caja se mueve, el layout no.
static void render_transforms(const char *font) {
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/transform_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    if (!trama_page_load(&page, path, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    trama_animation_set_clock(motion_clock);
    const uint32_t background = 0xFF101010u;

    motion_frame(&page, &renderer, 10.0, -1.0f, -1.0f, 0.0f, 0.0f);
    // El <scroll> se mueve 200 px con lo suyo; su hermano no.
    assert(pixel_at(&renderer, 20.0f, 20.0f) == background);
    assert(pixel_at(&renderer, 220.0f, 20.0f) == 0xFFFF00FFu);
    assert(pixel_at(&renderer, 60.0f, 20.0f) == 0xFF00FFFFu);
    // translate-x-[100]
    assert(pixel_at(&renderer, 20.0f, 60.0f) == background);
    assert(pixel_at(&renderer, 120.0f, 60.0f) == 0xFFFF0000u);
    // rotate-45: un rombo; la esquina queda vacía y el centro lleno.
    assert(pixel_at(&renderer, 2.0f, 82.0f) == background);
    assert(pixel_at(&renderer, 20.0f, 100.0f) == 0xFF00FF00u);
    assert(pixel_at(&renderer, 20.0f, 83.0f) == 0xFF00FF00u);
    // scale-50: de 10 a 30.
    assert(pixel_at(&renderer, 5.0f, 125.0f) == background);
    assert(pixel_at(&renderer, 20.0f, 140.0f) == 0xFF0000FFu);
    // hover:translate-x-[100] en un segundo (lineal): a mitad, 50 px.
    assert(pixel_at(&renderer, 20.0f, 180.0f) == 0xFFFFFFFFu);
    motion_frame(&page, &renderer, 11.0, 20.0f, 180.0f, 0.0f, 0.0f);
    motion_frame(&page, &renderer, 11.0, 20.0f, 180.0f, 0.0f, 0.0f);
    assert(trama_animation_running());
    assert(motion_frame(&page, &renderer, 11.5, 20.0f, 180.0f, 30.0f, 180.0f) == background);
    assert(pixel_at(&renderer, 70.0f, 180.0f) == 0xFFFFFFFFu);
    assert(motion_frame(&page, &renderer, 12.1, 20.0f, 180.0f, 120.0f, 180.0f) == 0xFFFFFFFFu);
    assert(!trama_animation_running());

    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

// animate-spin gira sin parar; animate-fade-in (con duration-1000) aparece
// una vez, desde el primer fotograma en que se dibuja.
static void render_keyframes(const char *font) {
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/keyframes_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    if (!trama_page_load(&page, path, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    assert(trama_ui_initialize(320, 200, trama_renderer_measure_text, &renderer));
    trama_animation_set_clock(motion_clock);
    const uint32_t background = 0xFF101010u;

    // Hora 0: sin girar y transparente.
    assert(motion_frame(&page, &renderer, 20.0, -1.0f, -1.0f, 2.0f, 2.0f) == 0xFFFFFF00u);
    assert(pixel_at(&renderer, 20.0f, 60.0f) == background);
    assert(trama_animation_running());
    // Un octavo de vuelta: 45°, la esquina queda vacía. A mitad del fundido, gris.
    assert(motion_frame(&page, &renderer, 20.125, -1.0f, -1.0f, 2.0f, 2.0f) == background);
    assert(pixel_at(&renderer, 20.0f, 20.0f) == 0xFFFFFF00u);
    uint32_t gray = motion_frame(&page, &renderer, 20.5, -1.0f, -1.0f, 20.0f, 60.0f);
    assert((gray & 0xFF) > 0x40 && (gray & 0xFF) < 0xF0);
    // Una vuelta entera; el fundido ya terminó (pero spin sigue).
    assert(motion_frame(&page, &renderer, 21.0, -1.0f, -1.0f, 2.0f, 2.0f) == 0xFFFFFF00u);
    assert(pixel_at(&renderer, 20.0f, 60.0f) == 0xFFFFFFFFu);
    assert(trama_animation_running());

    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    trama_page_destroy(&page);
}

// Visor de fotogramas: el panel arriba a la izquierda, con una barra verde
// por frame a tiempo; sin visible, nada.
static void render_frame_stats(const char *font) {
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 1.0f));
    TramaFrameStats stats;
    trama_frame_stats_init(&stats, true);
    double now = 10.0;
    for (int i = 0; i < 120; i++) {
        now += 0.010;
        trama_frame_stats_add(&stats, now, 0.010, 0.0);
    }
    renderer.frame_stats = &stats;
    Clay_RenderCommandArray empty = { 0 };
    assert(trama_renderer_draw(&renderer, empty, NULL));
    // La última barra (10 ms de 50: 5.6 px de alto), justo encima de la base.
    uint32_t bar = pixel_at(&renderer, 8.0f + 8.0f + 1.5f * 119.0f + 0.5f, 8.0f + 88.0f - 6.0f - 2.0f);
    assert(bar == 0xFF5AC878u);
    assert(renderer.drawn_at > 0.0);
    stats.visible = false;
    assert(trama_renderer_draw(&renderer, empty, NULL));
    assert(pixel_at(&renderer, 8.0f + 8.0f + 1.5f * 119.0f + 0.5f, 8.0f + 88.0f - 6.0f - 2.0f) != 0xFF5AC878u);
    trama_renderer_destroy(&renderer);
}

// Zonas que cambian: el mismo frame dos veces no repinta nada; un
// rectángulo que cambia de color repinta solo su caja (con margen), y lo
// de fuera se queda como estaba.
static Clay_RenderCommand rect_command(float x, float y, float w, float h, Clay_Color color) {
    Clay_RenderCommand command = { 0 };
    command.commandType = CLAY_RENDER_COMMAND_TYPE_RECTANGLE;
    command.boundingBox = (Clay_BoundingBox){ x, y, w, h };
    command.renderData.rectangle.backgroundColor = color;
    return command;
}

static void render_damage(const char *font) {
    TramaRenderer renderer;
    assert(trama_renderer_initialize(&renderer, font, 320, 200, 2.0f));
    renderer.partial = true;
    Clay_RenderCommand items[2] = {
        rect_command(10, 10, 40, 30, (Clay_Color){ 255, 0, 0, 255 }),
        rect_command(200, 120, 50, 50, (Clay_Color){ 0, 0, 255, 255 }),
    };
    Clay_RenderCommandArray commands = { .capacity = 2, .length = 2, .internalArray = items };
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 640 && renderer.changed.height == 400);   // el primero, entero
    assert(pixel_at(&renderer, 20, 20) == 0xFFFF0000u);
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 0 && renderer.changed.height == 0);       // igual: nada

    items[1].renderData.rectangle.backgroundColor = (Clay_Color){ 0, 255, 0, 255 };
    assert(trama_renderer_draw(&renderer, commands, NULL));
    TramaRegion c = renderer.changed;
    assert(c.x <= 400 && c.y <= 240 && c.x + c.width >= 500 && c.y + c.height >= 340);
    assert(c.x > 300 && c.y > 200 && c.width < 120 && c.height < 120);
    assert(pixel_at(&renderer, 220, 140) == 0xFF00FF00u);
    assert(pixel_at(&renderer, 20, 20) == 0xFFFF0000u);   // fuera de la zona: sigue

    // Se mueve: repinta donde estaba y donde está.
    items[0].boundingBox.x = 60;
    assert(trama_renderer_draw(&renderer, commands, NULL));
    c = renderer.changed;
    assert(c.x <= 20 && c.x + c.width >= 200 && c.y + c.height < 120);
    assert(pixel_at(&renderer, 20, 20) != 0xFFFF0000u);   // donde estaba ya no está
    assert(pixel_at(&renderer, 70, 20) == 0xFFFF0000u);

    // Solo cambia el orden (uno encima del otro): todo.
    Clay_RenderCommand swap = items[0];
    items[0] = items[1];
    items[1] = swap;
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 640);

    // La app pide repintar todo (la ventana se expuso).
    renderer.redraw_all = true;
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 640);
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 0);

    // Sin pintar por zonas (TRAMA_REDRAW=full): siempre todo.
    renderer.partial = false;
    assert(trama_renderer_draw(&renderer, commands, NULL));
    assert(renderer.changed.width == 640);
    trama_renderer_destroy(&renderer);
}

// Una página animada dibujada por zonas y entera, frame a frame (con el
// ratón que entra y sale de una tarjeta con sombra): los píxeles son los
// mismos. Una diferencia de 1 por canal se tolera (suavizado).
static void render_damage_page(const char *font, float scale) {
    char path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/damage_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
    char error[512] = { 0 };
    if (!trama_page_load(&page, path, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }
    TramaRenderer zones, whole;
    assert(trama_renderer_initialize(&zones, font, 800, 400, scale));
    assert(trama_renderer_initialize(&whole, font, 800, 400, scale));
    zones.partial = true;
    whole.partial = false;
    assert(trama_ui_initialize(800, 400, trama_renderer_measure_text, &zones));
    trama_animation_set_clock(motion_clock);
    int partial_frames = 0;
    for (int frame = 0; frame < 150; frame++) {
        motion_time = 30.0 + frame / 60.0;
        // El ratón sobre la tarjeta (hover) entre los frames 40 y 80.
        float mouse = frame >= 40 && frame < 80 ? 200.0f : -1.0f;
        TramaEventState events = { .mouse_position = { mouse, mouse > 0 ? 30.0f : -1.0f } };
        Clay_SetPointerState(events.mouse_position, false);
        trama_ui_begin_frame(800, 400);
        assert(trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof(error)));
        Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
        assert(trama_renderer_draw(&zones, commands, NULL));
        assert(trama_renderer_draw(&whole, commands, NULL));
        if (zones.changed.width < zones.pixel_width) partial_frames++;
        size_t count = (size_t)zones.pixel_width * (size_t)zones.pixel_height;
        for (size_t i = 0; i < count; i++) {
            uint32_t a = zones.pixels[i], b = whole.pixels[i];
            for (int shift = 0; shift < 32; shift += 8) {
                int d = (int)((a >> shift) & 0xFF) - (int)((b >> shift) & 0xFF);
                if (d > 1 || d < -1) {
                    fprintf(stderr, "frame %d, pixel (%zu, %zu): %08x por zonas, %08x entero\n", frame,
                            i % (size_t)zones.pixel_width, i / (size_t)zones.pixel_width, a, b);
                    assert(false);
                }
            }
        }
    }
    assert(partial_frames > 100);   // casi todos se pintaron por zonas
    trama_animation_set_clock(NULL);
    trama_animation_reset();
    trama_ui_destroy();
    trama_renderer_destroy(&zones);
    trama_renderer_destroy(&whole);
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
    render_image_opacity(font);
    render_motion(font);
    render_transforms(font);
    render_keyframes(font);
    render_exit(font);
    render_dnd(font);
    render_frame_stats(font);
    render_damage(font);
    render_damage_page(font, 1.0f);
    render_damage_page(font, 1.5f);
    puts("render tests passed");
    return 0;
}
