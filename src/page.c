#include "page.h"

#include "image.h"
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct TramaPageImage {
    TramaImageResource resource;
    struct TramaPageImage *next;
};

enum {
    TRAMA_PAGE_MAX_VIEW_DEPTH = 16
};

static bool load_page_candidate(
    TramaPage *candidate,
    const char *path,
    char *error,
    size_t error_size,
    TramaPage *parent_page
);

static char *read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long file_size = ftell(file);
    if (file_size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *buffer = malloc((size_t)file_size + 1);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    size_t bytes_read = fread(buffer, 1, (size_t)file_size, file);
    if (bytes_read != (size_t)file_size || ferror(file)) {
        free(buffer);
        fclose(file);
        return NULL;
    }
    buffer[bytes_read] = '\0';
    *length = bytes_read;
    fclose(file);
    return buffer;
}

TramaScope *trama_page_scope(TramaPage *page) {
    if (!page) {
        return NULL;
    }
    // Se vuelve a enlazar en cada llamada: trama_page_load copia la página
    // candidata sobre la definitiva y la dirección del contexto cambia.
    trama_context_bind_scope(&page->context, &page->scope);
    return &page->scope;
}

void trama_page_destroy(TramaPage *page) {
    if (!page) {
        return;
    }
    TramaPageImage *image = page->images;
    while (image) {
        TramaPageImage *next = image->next;
        bl_image_destroy(&image->resource.bitmap);
        free(image);
        image = next;
    }
    TramaPageView *view = page->views;
    while (view) {
        TramaPageView *next_view = view->next;
        TramaPage *embedded_page = view->pages;
        while (embedded_page) {
            TramaPage *next_page = embedded_page->cache_next;
            embedded_page->cache_next = NULL;
            trama_page_destroy(embedded_page);
            free(embedded_page);
            embedded_page = next_page;
        }
        free(view);
        view = next_view;
    }
    markup_free(&page->document);
    free(page->source);
    memset(page, 0, sizeof(*page));
}

static bool resolve_relative_path(
    const char *page_path,
    const char *relative_path,
    char *resolved_path,
    size_t resolved_size
) {
    if (!page_path || !relative_path || !resolved_path ||
        relative_path[0] == '/' || relative_path[0] == '\\') {
        return false;
    }
    const char *separator = strrchr(page_path, '/');
    const char *backslash = strrchr(page_path, '\\');
    if (backslash && (!separator || backslash > separator)) {
        separator = backslash;
    }
    size_t directory_length = separator
        ? (size_t)(separator - page_path + 1)
        : 0;
    size_t relative_length = strlen(relative_path);
    if (directory_length + relative_length >= resolved_size) {
        return false;
    }
    memcpy(resolved_path, page_path, directory_length);
    memcpy(resolved_path + directory_length, relative_path, relative_length + 1);
    return true;
}

static bool has_trama_extension(const char *path) {
    size_t length = strlen(path);
    return length >= 6 && strcmp(path + length - 6, ".trama") == 0;
}

static TramaPageView *find_page_view(const TramaPage *page, const char *id) {
    for (TramaPageView *view = page->views; view; view = view->next) {
        if (strcmp(view->id, id) == 0) {
            return view;
        }
    }
    return NULL;
}

static bool load_page_views(
    TramaPage *page,
    MarkupNode *node,
    char *error,
    size_t error_size
) {
    if (node->type != MARKUP_NODE_ELEMENT) {
        return true;
    }
    if (strcmp(node->name, "outlet") == 0) {
        const char *id = markup_get_attribute(node, "id");
        const char *source = markup_get_attribute(node, "src");
        char view_path[TRAMA_PAGE_PATH_LENGTH];
        if (find_page_view(page, id)) {
            snprintf(error, error_size, "id de <outlet> duplicado: '%s'", id);
            return false;
        }
        if (!has_trama_extension(source) ||
            !resolve_relative_path(page->path, source, view_path, sizeof(view_path))) {
            snprintf(error, error_size, "ruta relativa invalida en <outlet>: %s", source);
            return false;
        }

        TramaPageView *view = calloc(1, sizeof(*view));
        TramaPage *embedded_page = calloc(1, sizeof(*embedded_page));
        if (!view || !embedded_page) {
            free(view);
            free(embedded_page);
            snprintf(error, error_size, "sin memoria para cargar <outlet> '%s'", id);
            return false;
        }
        snprintf(view->id, sizeof(view->id), "%s", id);
        TramaPageView **tail = &page->views;
        while (*tail) {
            tail = &(*tail)->next;
        }
        *tail = view;
        if (!load_page_candidate(
                embedded_page,
                view_path,
                error,
                error_size,
                page
            )) {
            trama_page_destroy(embedded_page);
            free(embedded_page);
            return false;
        }
        view->pages = embedded_page;
        view->active_page = embedded_page;
        node->render_data = view;
        return true;
    }

    for (MarkupNode *child = node->children; child; child = child->next) {
        if (!load_page_views(page, child, error, error_size)) {
            return false;
        }
    }
    return true;
}

static bool is_supported_image_format(const char *path) {
    const char *extension = strrchr(path, '.');
    if (!extension) {
        return false;
    }
    char normalized[6] = { 0 };
    size_t length = strlen(extension);
    if (length >= sizeof(normalized)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        normalized[i] = (char)tolower((unsigned char)extension[i]);
    }
    return strcmp(normalized, ".png") == 0 ||
        strcmp(normalized, ".jpg") == 0 ||
        strcmp(normalized, ".jpeg") == 0;
}

static TramaImageFit image_fit_from_node(const MarkupNode *node) {
    const char *fit = markup_get_attribute(node, "fit");
    if (fit && strcmp(fit, "cover") == 0) {
        return TRAMA_IMAGE_FIT_COVER;
    }
    if (fit && strcmp(fit, "fill") == 0) {
        return TRAMA_IMAGE_FIT_FILL;
    }
    return TRAMA_IMAGE_FIT_CONTAIN;
}

static bool load_page_images(
    TramaPage *page,
    MarkupNode *node,
    char *error,
    size_t error_size
) {
    if (node->type != MARKUP_NODE_ELEMENT) {
        return true;
    }
    if (strcmp(node->name, "image") == 0) {
        const char *source = markup_get_attribute(node, "src");
        char image_path[TRAMA_PAGE_PATH_LENGTH];
        if (!source || !source[0]) {
            snprintf(error, error_size, "<image> requiere un atributo src (linea %u)", node->line);
            return false;
        }
        if (!resolve_relative_path(page->path, source, image_path, sizeof(image_path))) {
            snprintf(error, error_size, "ruta de imagen invalida en linea %u: %s", node->line, source);
            return false;
        }
        if (!is_supported_image_format(image_path)) {
            snprintf(error, error_size, "formato de imagen no admitido (usa PNG o JPEG): %s", source);
            return false;
        }

        TramaPageImage *page_image = calloc(1, sizeof(*page_image));
        if (!page_image) {
            snprintf(error, error_size, "sin memoria para cargar la imagen: %s", source);
            return false;
        }
        BLResult result = bl_image_init(&page_image->resource.bitmap);
        if (result != BL_SUCCESS) {
            free(page_image);
            snprintf(error, error_size, "no se pudo inicializar la imagen: %s", source);
            return false;
        }
        page_image->next = page->images;
        page->images = page_image;

        result = bl_image_read_from_file(
            &page_image->resource.bitmap,
            image_path,
            NULL
        );
        if (result != BL_SUCCESS) {
            snprintf(error, error_size, "no se pudo decodificar la imagen: %s", image_path);
            return false;
        }
        BLImageData image_data = { 0 };
        result = bl_image_get_data(&page_image->resource.bitmap, &image_data);
        if (result != BL_SUCCESS || image_data.size.w <= 0 || image_data.size.h <= 0 ||
            image_data.size.w > 65535 || image_data.size.h > 65535) {
            snprintf(error, error_size, "la imagen tiene dimensiones invalidas: %s", image_path);
            return false;
        }
        page_image->resource.fit = image_fit_from_node(node);
        page_image->resource.width = image_data.size.w;
        page_image->resource.height = image_data.size.h;
        node->render_data = &page_image->resource;
    }

    for (MarkupNode *child = node->children; child; child = child->next) {
        if (!load_page_images(page, child, error, error_size)) {
            return false;
        }
    }
    return true;
}

static bool load_page_candidate(
    TramaPage *candidate,
    const char *path,
    char *error,
    size_t error_size,
    TramaPage *parent_page
) {
    if (parent_page) {
        if (parent_page->depth + 1 >= TRAMA_PAGE_MAX_VIEW_DEPTH) {
            snprintf(error, error_size, "las paginas embebidas exceden el limite de profundidad");
            return false;
        }
        for (const TramaPage *ancestor = parent_page; ancestor; ancestor = ancestor->parent_page) {
            if (strcmp(ancestor->path, path) == 0) {
                snprintf(error, error_size, "ciclo detectado al cargar la pagina embebida: %s", path);
                return false;
            }
        }
        candidate->parent_page = parent_page;
        candidate->depth = parent_page->depth + 1;
    }
    size_t path_length = strlen(path);
    if (path_length >= sizeof(candidate->path)) {
        snprintf(error, error_size, "la ruta de la pagina es demasiado larga");
        return false;
    }
    memcpy(candidate->path, path, path_length + 1);

    size_t source_length = 0;
    candidate->source = read_file(path, &source_length);
    if (!candidate->source) {
        snprintf(error, error_size, "no se pudo leer el archivo: %s", path);
        return false;
    }
    if (!markup_parse(&candidate->document, candidate->source, source_length) ||
        !markup_validate(&candidate->document)) {
        if (candidate->document.error_line > 0) {
            snprintf(
                error,
                error_size,
                "%s:%u: %s",
                path,
                candidate->document.error_line,
                candidate->document.error
            );
        } else {
            snprintf(error, error_size, "%s: %s", path, candidate->document.error);
        }
        return false;
    }

    return trama_page_prepare(candidate, error, error_size);
}

bool trama_page_prepare(TramaPage *candidate, char *error, size_t error_size) {
    const char *path = candidate->path;
    if (!candidate->document.root) {
        snprintf(error, error_size, "%s: el documento esta vacio", path);
        return false;
    }
    char detail[192] = { 0 };
    if (!load_page_views(
            candidate,
            candidate->document.root,
            detail,
            sizeof(detail)
        )) {
        snprintf(error, error_size, "%s: %s", path, detail);
        return false;
    }
    if (!trama_ui_validate_styles(candidate->document.root, detail, sizeof(detail))) {
        snprintf(error, error_size, "%s: %s", path, detail);
        return false;
    }
    if (!load_page_images(
            candidate,
            candidate->document.root,
            detail,
            sizeof(detail)
        )) {
        snprintf(error, error_size, "%s: %s", path, detail);
        return false;
    }
    if (!trama_context_initialize(
            &candidate->context,
            candidate->document.root,
            detail,
            sizeof(detail)
        ) ||
        (!candidate->host_events && !trama_actions_validate(
            candidate->document.root,
            &candidate->context,
            detail,
            sizeof(detail)
        )) ||
        !trama_bytecode_compile(
            candidate->document.root,
            &candidate->program,
            detail,
            sizeof(detail)
        )) {
        snprintf(error, error_size, "%s: %s", path, detail);
        return false;
    }
    return true;
}

bool trama_page_load(
    TramaPage *page,
    const char *path,
    char *error,
    size_t error_size
) {
    if (!page || !path || !error || error_size == 0) {
        return false;
    }
    TramaPage candidate = { 0 };
    if (!load_page_candidate(&candidate, path, error, error_size, NULL)) {
        trama_page_destroy(&candidate);
        return false;
    }
    trama_page_destroy(page);
    *page = candidate;
    return true;
}

bool trama_page_load_relative(
    TramaPage *page,
    const char *path,
    char *error,
    size_t error_size
) {
    if (!page || !path || !error || error_size == 0) {
        return false;
    }
    if (!page->path[0] || path[0] == '/' || path[0] == '\\') {
        snprintf(error, error_size, "ruta relativa de pagina invalida");
        return false;
    }

    char resolved_path[TRAMA_PAGE_PATH_LENGTH];
    if (!resolve_relative_path(page->path, path, resolved_path, sizeof(resolved_path))) {
        snprintf(error, error_size, "la ruta de la pagina es demasiado larga");
        return false;
    }
    return trama_page_load(page, resolved_path, error, error_size);
}

static bool navigate_page_view(
    TramaPage *page,
    const char *view_id,
    const char *relative_path,
    bool *changed,
    char *error,
    size_t error_size
) {
    TramaPageView *view = find_page_view(page, view_id);
    if (!view) {
        snprintf(error, error_size, "no existe un <outlet> con id '%s'", view_id);
        return false;
    }

    char resolved_path[TRAMA_PAGE_PATH_LENGTH];
    if (!has_trama_extension(relative_path) ||
        !resolve_relative_path(page->path, relative_path, resolved_path, sizeof(resolved_path))) {
        snprintf(error, error_size, "ruta relativa invalida para el <outlet> '%s'", view_id);
        return false;
    }
    if (view->active_page && strcmp(view->active_page->path, resolved_path) == 0) {
        return true;
    }
    for (TramaPage *cached = view->pages; cached; cached = cached->cache_next) {
        if (strcmp(cached->path, resolved_path) == 0) {
            view->active_page = cached;
            *changed = true;
            return true;
        }
    }

    TramaPage *embedded_page = calloc(1, sizeof(*embedded_page));
    if (!embedded_page) {
        snprintf(error, error_size, "sin memoria para navegar al <outlet> '%s'", view_id);
        return false;
    }
    if (!load_page_candidate(
            embedded_page,
            resolved_path,
            error,
            error_size,
            page
        )) {
        trama_page_destroy(embedded_page);
        free(embedded_page);
        return false;
    }
    embedded_page->cache_next = view->pages;
    view->pages = embedded_page;
    view->active_page = embedded_page;
    *changed = true;
    return true;
}

static bool process_page_view_requests(
    TramaPage *page,
    bool *changed,
    char *error,
    size_t error_size
) {
    if (page->context.view_requested) {
        char view_id[sizeof(page->context.view_id)];
        char path[sizeof(page->context.view_path)];
        snprintf(view_id, sizeof(view_id), "%s", page->context.view_id);
        snprintf(path, sizeof(path), "%s", page->context.view_path);
        page->context.view_requested = false;
        page->context.view_id[0] = '\0';
        page->context.view_path[0] = '\0';
        if (!navigate_page_view(page, view_id, path, changed, error, error_size)) {
            return false;
        }
    }

    for (TramaPageView *view = page->views; view; view = view->next) {
        if (view->active_page &&
            !process_page_view_requests(view->active_page, changed, error, error_size)) {
            return false;
        }
    }
    return true;
}

bool trama_page_process_view_requests(
    TramaPage *page,
    bool *changed,
    char *error,
    size_t error_size
) {
    if (!page || !changed || !error || error_size == 0) {
        return false;
    }
    *changed = false;
    return process_page_view_requests(page, changed, error, error_size);
}

static bool take_page_render_request(
    TramaPage *page,
    char *path,
    size_t path_size,
    bool *requested,
    char *error,
    size_t error_size
) {
    if (page->context.render_requested) {
        if (!resolve_relative_path(
                page->path,
                page->context.render_path,
                path,
                path_size
            )) {
            snprintf(error, error_size, "ruta relativa invalida en la accion render");
            return false;
        }
        page->context.render_requested = false;
        page->context.render_path[0] = '\0';
        *requested = true;
        return true;
    }
    for (TramaPageView *view = page->views; view; view = view->next) {
        if (view->active_page &&
            !take_page_render_request(
                view->active_page,
                path,
                path_size,
                requested,
                error,
                error_size
            )) {
            return false;
        }
        if (*requested) {
            return true;
        }
    }
    return true;
}

bool trama_page_take_render_request(
    TramaPage *page,
    char *path,
    size_t path_size,
    bool *requested,
    char *error,
    size_t error_size
) {
    if (!page || !path || path_size == 0 || !requested || !error || error_size == 0) {
        return false;
    }
    *requested = false;
    return take_page_render_request(
        page,
        path,
        path_size,
        requested,
        error,
        error_size
    );
}

static const TramaBytecode *page_source_program(void *self) {
    return &((TramaPage *)self)->program;
}

static TramaScope *page_source_scope(void *self) {
    return trama_page_scope(self);
}

static bool page_source_update(
    void *self,
    TramaDocumentChange *change,
    char *error,
    size_t error_size
) {
    TramaPage *page = self;
    *change = TRAMA_DOCUMENT_UNCHANGED;
    bool view_changed = false;
    if (!trama_page_process_view_requests(page, &view_changed, error, error_size)) {
        return false;
    }
    if (view_changed) {
        *change = TRAMA_DOCUMENT_REPLACED;
        return true;
    }
    char requested_path[TRAMA_PAGE_PATH_LENGTH];
    bool render_requested = false;
    if (!trama_page_take_render_request(
            page,
            requested_path,
            sizeof(requested_path),
            &render_requested,
            error,
            error_size
        )) {
        return false;
    }
    if (render_requested) {
        char page_error[512] = { 0 };
        if (trama_page_load(page, requested_path, page_error, sizeof(page_error))) {
            *change = TRAMA_DOCUMENT_REPLACED;
        } else {
            // No es fatal: se queda la página actual.
            fprintf(stderr, "No se pudo renderizar '%s': %s\n", requested_path, page_error);
        }
    }
    return true;
}

void trama_page_document_source(TramaPage *page, TramaDocumentSource *source) {
    *source = (TramaDocumentSource) {
        .self = page,
        .program = page_source_program,
        .scope = page_source_scope,
        .update = page_source_update
    };
}
