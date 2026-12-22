// Imágenes (PNG, JPEG, SVG) y videos de los documentos, sin ventana.

#include "image.h"
#include "media.h"
#include "page.h"
#include "ui.h"
#include "video.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static Clay_Dimensions measure_nothing(Clay_StringSlice text, Clay_TextElementConfig *config, void *data) {
    (void)text;
    (void)config;
    (void)data;
    return (Clay_Dimensions){ 0 };
}

static void sleep_ms(long ms) {
    struct timespec wait = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&wait, NULL);
}

static MarkupNode *child_named(MarkupNode *root, const char *name) {
    for (MarkupNode *child = root->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_ELEMENT && strcmp(child->name, name) == 0) {
            return child;
        }
    }
    return NULL;
}

static void test_formats(void) {
    assert(trama_media_is_image_path("a/b.PNG"));
    assert(trama_media_is_image_path("x.svg"));
#ifdef TRAMA_IMAGE_WEBP
    assert(trama_media_is_image_path("x.webp"));
#else
    assert(!trama_media_is_image_path("x.webp"));   // compilado sin WebP
#endif
    assert(!trama_media_is_image_path("x.gif"));
    assert(!trama_media_is_image_path("dir.png/x"));
    assert(trama_media_is_video_path("clip.MP4"));
    assert(trama_media_is_video_path("clip.webm"));
    assert(!trama_media_is_video_path("clip.png"));
}

static void test_image_page(void) {
    char path[TRAMA_PAGE_PATH_LENGTH];
    char error[512] = { 0 };
    snprintf(path, sizeof(path), "%s/image_test.trama", TRAMA_TEST_DIR);
    TramaPage page = { 0 };
#ifndef TRAMA_IMAGE_JPG
    // Compilado sin JPEG: shark.jpeg se rechaza con un mensaje.
    assert(!trama_page_load(&page, path, error, sizeof(error)));
    assert(strstr(error, "image format not supported"));
    return;
#endif
    assert(trama_page_load(&page, path, error, sizeof(error)));
    // image.png, shark.jpeg e image.png con su tamaño real.
    MarkupNode *first = page.document.root->children->next;
    const TramaImageResource *png = first->render_data;
    const TramaImageResource *jpeg = first->next->render_data;
    assert(png && png->picture && png->width > 0 && png->height > 0 && !png->video);
    assert(jpeg && jpeg->picture && jpeg->width > 0 && jpeg->height > 0);
    assert(png->fit == TRAMA_IMAGE_FIT_COVER && jpeg->fit == TRAMA_IMAGE_FIT_CONTAIN);
    trama_page_destroy(&page);
}

static void test_bad_media(void) {
    char error[512] = { 0 };
    TramaPage page = { 0 };
    // Un video en <image>: error claro, sin fugas.
    assert(!trama_page_load(&page, TRAMA_TEST_DIR "/bad_media.trama", error, sizeof(error)));
    assert(strstr(error, "image format not supported"));
    trama_page_destroy(&page);
}

// Un cargador que no decodifica nada (como el de TramaWeb).
static int fake_loads = 0;
static bool fake_load(const MarkupNode *node, const char *path, TramaImageResource **out,
                      char *error, size_t error_size) {
    (void)node;
    (void)error;
    (void)error_size;
    assert(strstr(path, TRAMA_TEST_DIR) == path);
    fake_loads++;
    *out = NULL;
    return true;
}

static void test_custom_loader(void) {
    static const TramaMediaLoader loader = { .load = fake_load, .release = NULL };
    trama_page_set_media_loader(&loader);
    char error[512] = { 0 };
    TramaPage page = { 0 };
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/video_test.trama", error, sizeof(error)));
    assert(fake_loads == 2);
    trama_page_destroy(&page);
    trama_page_set_media_loader(NULL);
}

static void test_video_page(void) {
    char error[512] = { 0 };
    TramaPage page = { 0 };
    bool loaded = trama_page_load(&page, TRAMA_TEST_DIR "/video_test.trama", error, sizeof(error));
    if (!TRAMA_HAVE_VIDEO) {
        assert(!loaded && strstr(error, "without video support"));
        trama_page_destroy(&page);
        return;
    }
    if (!loaded) {
        fprintf(stderr, "%s\n", error);
    }
    assert(loaded);
    MarkupNode *video_node = child_named(page.document.root, "video");
    MarkupNode *svg_node = child_named(page.document.root, "image");
    TramaImageResource *video = video_node->render_data;
    const TramaImageResource *svg = svg_node->render_data;
    assert(video && video->video && video->width == 96 && video->height == 64);
    assert(svg && svg->picture && svg->width == 48 && svg->height == 32);
    assert(trama_videos_need_audio());
    assert(trama_video_playing(video->video)); // autoplay por defecto

    // Llegan cuadros y el sonido (la onda de 440 Hz) se puede mezclar.
    bool audible = false;
    int16_t samples[512 * TRAMA_AUDIO_CHANNELS];
    for (int i = 0; i < 200 && (!video->picture || !audible); i++) {
        trama_videos_update();
        trama_videos_mix_audio(samples, 512);
        for (size_t s = 0; s < sizeof(samples) / sizeof(samples[0]); s++) {
            audible |= samples[s] != 0;
        }
        sleep_ms(10);
    }
    assert(video->picture);
    assert(audible);

    // Un clic con controls pausa; otro reanuda. El onClick también corre.
    assert(trama_ui_initialize(640, 480, measure_nothing, NULL));
    TramaEventState events = { 0 };
    char layout_error[192] = { 0 };
    for (int frame = 0; frame < 2; frame++) {
        Clay_SetPointerState(events.mouse_position, events.mouse_down);
        trama_ui_begin_frame(640, 480);
        assert(trama_ui_build(&page.program, &events, trama_page_scope(&page),
                              layout_error, sizeof(layout_error)));
        Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
        if (frame == 0) {
            bool saw_video = false;
            for (int32_t i = 0; i < commands.length; i++) {
                Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
                if (command->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE &&
                    command->renderData.image.imageData == video) {
                    saw_video = true;
                    // width="192": el alto sigue la proporción (96x64).
                    assert(command->boundingBox.width == 192.0f);
                    assert(command->boundingBox.height == 128.0f);
                    events.mouse_position = (Clay_Vector2){
                        command->boundingBox.x + 10.0f, command->boundingBox.y + 10.0f
                    };
                    events.mouse_clicked = true;
                }
            }
            assert(saw_video);
        } else {
            events.mouse_clicked = false;
        }
    }
    assert(!trama_video_playing(video->video));
    assert(strcmp(trama_context_get(&page.context, "clicks"), "1") == 0);
    trama_video_toggle(video->video);
    assert(trama_video_playing(video->video));
    trama_ui_destroy();

    // Con loop sigue reproduciéndose tras su duración (0,6 s).
    for (int i = 0; i < 100; i++) {
        trama_videos_update();
        trama_videos_mix_audio(samples, 512);
        sleep_ms(10);
    }
    assert(trama_video_playing(video->video));
    trama_page_destroy(&page);
    assert(!trama_videos_need_audio());
}

int main(void) {
    test_formats();
    test_image_page();
    test_bad_media();
    test_custom_loader();
    test_video_page();
    puts("media tests passed");
    return 0;
}
