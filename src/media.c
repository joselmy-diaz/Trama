#include "media.h"

#include "video.h"

#include <thorvg_capi.h>

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned graphics_users = 0;

static unsigned graphics_thread_count(void) {
    // TRAMA_THREADS=N fija los hilos de dibujo (0 = todo en el hilo principal).
    const char *configured = getenv("TRAMA_THREADS");
    if (configured && configured[0]) {
        char *end = NULL;
        unsigned long value = strtoul(configured, &end, 10);
        if (end && *end == '\0' && value <= 64) {
            return (unsigned)value;
        }
    }
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (cores <= 1) {
        return 0;
    }
    // Hasta 8: con una escena de ~2000 figuras el raster pasa de 2,0 ms con 4
    // hilos a 1,55 con 8; con más ya no baja (cada figura es una tarea y el
    // reparto cuesta más de lo que ahorra). La decodificación de imágenes
    // también va en estos hilos (las tareas de los cargadores de ThorVG).
    return cores - 1 > 8 ? 8 : (unsigned)(cores - 1);
}

bool trama_graphics_acquire(void) {
    if (graphics_users == 0 && tvg_engine_init(graphics_thread_count()) != TVG_RESULT_SUCCESS) {
        return false;
    }
    graphics_users++;
    return true;
}

void trama_graphics_release(void) {
    if (graphics_users == 0) {
        return;
    }
    if (--graphics_users == 0) {
        tvg_engine_term();
    }
}

static bool extension_in(const char *path, const char *const *extensions, size_t count) {
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    if (!dot || (slash && dot < slash)) {
        return false;
    }
    char normalized[8] = { 0 };
    size_t length = strlen(dot);
    if (length >= sizeof(normalized)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        normalized[i] = (char)tolower((unsigned char)dot[i]);
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(normalized, extensions[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool trama_media_is_image_path(const char *path) {
    // JPEG y WebP pueden no estar (TRAMA_IMAGE_JPG / TRAMA_IMAGE_WEBP al compilar).
    static const char *const extensions[] = {
        ".png", ".svg",
#ifdef TRAMA_IMAGE_JPG
        ".jpg", ".jpeg",
#endif
#ifdef TRAMA_IMAGE_WEBP
        ".webp",
#endif
    };
    return path && extension_in(path, extensions, sizeof(extensions) / sizeof(extensions[0]));
}

bool trama_media_is_video_path(const char *path) {
    static const char *const extensions[] = {
        ".mp4", ".m4v", ".mov", ".webm", ".mkv", ".ogv", ".avi"
    };
    return path && extension_in(path, extensions, sizeof(extensions) / sizeof(extensions[0]));
}

static TramaImageFit fit_from_node(const MarkupNode *node) {
    const char *fit = markup_get_attribute(node, "fit");
    if (fit && strcmp(fit, "cover") == 0) {
        return TRAMA_IMAGE_FIT_COVER;
    }
    if (fit && strcmp(fit, "fill") == 0) {
        return TRAMA_IMAGE_FIT_FILL;
    }
    return TRAMA_IMAGE_FIT_CONTAIN;
}

static bool flag_attribute(const MarkupNode *node, const char *name, bool fallback) {
    const char *value = markup_get_attribute(node, name);
    return value ? strcmp(value, "true") == 0 : fallback;
}

static void release_resource(TramaImageResource *resource) {
    if (!resource) {
        return;
    }
    // El video publica sus cuadros en resource->picture: se cierra antes.
    if (resource->video) {
        trama_video_close(resource->video);
    }
    if (resource->picture) {
        tvg_paint_rel(resource->picture);
    }
    free(resource);
    // Cada recurso de default_load tomó el motor una vez.
    trama_graphics_release();
}

static bool load_image(
    TramaImageResource *resource,
    const char *path,
    char *error,
    size_t error_size
) {
    // ThorVG guarda en caché lo que ya cargó usando la ruta como clave.
    char absolute[PATH_MAX];
    if (!realpath(path, absolute)) {
        snprintf(error, error_size, "could not open the image: %s", path);
        return false;
    }
    Tvg_Paint picture = tvg_picture_new();
    if (!picture) {
        snprintf(error, error_size, "out of memory loading the image: %s", path);
        return false;
    }
    float width = 0.0f;
    float height = 0.0f;
    if (tvg_picture_load(picture, absolute) != TVG_RESULT_SUCCESS ||
        tvg_picture_get_size(picture, &width, &height) != TVG_RESULT_SUCCESS) {
        tvg_paint_rel(picture);
        snprintf(error, error_size, "could not decode the image: %s", path);
        return false;
    }
    if (!(width >= 1.0f) || !(height >= 1.0f) || width > 65535.0f || height > 65535.0f) {
        tvg_paint_rel(picture);
        snprintf(error, error_size, "the image has an invalid size: %s", path);
        return false;
    }
    resource->picture = picture;
    resource->width = (int)(width + 0.5f);
    resource->height = (int)(height + 0.5f);
    return true;
}

bool trama_media_supported(const MarkupNode *node, const char *path, char *error, size_t error_size) {
    bool is_video = strcmp(node->name, "video") == 0;
    if (is_video ? trama_media_is_video_path(path) : trama_media_is_image_path(path)) {
        return true;
    }
    snprintf(
        error,
        error_size,
        is_video
            ? "video format not supported (use MP4, WebM, MKV, MOV or OGV): %s"
            : "image format not supported (use PNG"
#ifdef TRAMA_IMAGE_JPG
              ", JPEG"
#endif
#ifdef TRAMA_IMAGE_WEBP
              ", WebP"
#endif
              " or SVG; this build has no other): %s",
        path
    );
    return false;
}

static bool default_load(
    const MarkupNode *node,
    const char *path,
    TramaImageResource **out,
    char *error,
    size_t error_size
) {
    *out = NULL;
    if (!trama_media_supported(node, path, error, error_size)) {
        return false;
    }
    if (!trama_graphics_acquire()) {
        snprintf(error, error_size, "could not start the ThorVG engine");
        return false;
    }
    TramaImageResource *resource = calloc(1, sizeof(*resource));
    if (!resource) {
        trama_graphics_release();
        snprintf(error, error_size, "out of memory loading: %s", path);
        return false;
    }
    resource->fit = fit_from_node(node);
    bool loaded;
    if (strcmp(node->name, "video") == 0) {
        TramaVideoOptions options = {
            .autoplay = flag_attribute(node, "autoplay", true),
            .loop = flag_attribute(node, "loop", false),
            .muted = flag_attribute(node, "muted", false),
            .controls = flag_attribute(node, "controls", true)
        };
        loaded = trama_video_open(&resource->video, resource, path, &options, error, error_size);
    } else {
        loaded = load_image(resource, path, error, error_size);
    }
    if (!loaded) {
        free(resource);
        trama_graphics_release();
        return false;
    }
    *out = resource;
    return true;
}

const TramaMediaLoader *trama_media_default_loader(void) {
    static const TramaMediaLoader loader = {
        .load = default_load,
        .release = release_resource
    };
    return &loader;
}
