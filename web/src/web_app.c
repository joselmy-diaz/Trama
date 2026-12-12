// Sesiones de TramaWeb, conversión del documento a HTML y eventos.

#include "trama_web.h"

#include "actions.h"
#include "markup.h"
#include "media.h"
#include "page.h"
#include "theme.h"
#include "trama_document.h"
#include "trama_scope.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

enum {
    DEFAULT_MAX_SESSIONS = 200,
    DEFAULT_IDLE_TIMEOUT = 30 * 60,
    DEFAULT_VIEWPORT_WIDTH = 1280,
    MAX_VIEWPORT_WIDTH = 16384
};

typedef struct {
    const MarkupNode *node;
    TramaPage *page;
} WebNodeRef;

typedef struct WebSession {
    char token[TRAMA_WEB_TOKEN_LENGTH + 1];
    TramaPage page;
    WebNodeRef *nodes;      // data-n del último HTML -> nodo y página
    size_t node_count;
    size_t node_capacity;
    uint64_t render_version;
    unsigned width;
    time_t last_used;       // para caducar
    uint64_t use_order;     // para olvidar la menos usada (LRU)
    struct WebSession *next;
} WebSession;

struct TramaWebApp {
    pthread_mutex_t lock;
    char document_path[PATH_MAX];
    char root[PATH_MAX];
    char title[128];
    WebSession *sessions;
    size_t session_count;
    size_t max_sessions;
    unsigned idle_timeout;
    uint64_t next_version;
    uint64_t next_use;
};

// ---------------------------------------------------------------------------
// Imágenes y videos: el navegador los carga; aquí solo se comprueba que existen.
// ---------------------------------------------------------------------------

static bool web_media_load(
    const MarkupNode *node,
    const char *path,
    TramaImageResource **resource,
    char *error,
    size_t error_size
) {
    *resource = NULL;
    bool is_video = strcmp(node->name, "video") == 0;
    if (is_video ? !trama_media_is_video_path(path) : !trama_media_is_image_path(path)) {
        snprintf(
            error,
            error_size,
            is_video
                ? "video format not supported (use MP4, WebM, MKV, MOV or OGV): %s"
                : "image format not supported (use PNG, JPEG, WebP or SVG): %s",
            path
        );
        return false;
    }
    if (access(path, R_OK) != 0) {
        snprintf(error, error_size, "could not open the %s: %s", node->name, path);
        return false;
    }
    return true;
}

static const TramaMediaLoader web_media_loader = { .load = web_media_load, .release = NULL };

// ---------------------------------------------------------------------------
// Aplicación y sesiones
// ---------------------------------------------------------------------------

TramaWebApp *trama_web_app_create(
    const char *document_path,
    const TramaWebAppOptions *options,
    char *error,
    size_t error_size
) {
    TramaWebApp *app = calloc(1, sizeof(*app));
    if (!app) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    pthread_mutex_init(&app->lock, NULL);
    app->max_sessions = options && options->max_sessions ? options->max_sessions : DEFAULT_MAX_SESSIONS;
    app->idle_timeout = options && options->idle_timeout_seconds
        ? options->idle_timeout_seconds
        : DEFAULT_IDLE_TIMEOUT;

    if (!realpath(document_path, app->document_path)) {
        snprintf(error, error_size, "could not open the document: %s", document_path);
        trama_web_app_destroy(app);
        return NULL;
    }
    snprintf(app->root, sizeof(app->root), "%s", app->document_path);
    char *slash = strrchr(app->root, '/');
    if (slash == app->root) {
        slash[1] = '\0';
    } else if (slash) {
        *slash = '\0';
    }
    const char *name = strrchr(app->document_path, '/');
    name = name ? name + 1 : app->document_path;
    snprintf(app->title, sizeof(app->title), "%s", name);
    char *extension = strrchr(app->title, '.');
    if (extension && extension != app->title) {
        *extension = '\0';
    }

    // El documento se valida una vez al arrancar: los errores salen enseguida.
    trama_page_set_media_loader(&web_media_loader);
    TramaPage check = { 0 };
    bool loaded = trama_page_load(&check, app->document_path, error, error_size);
    trama_page_destroy(&check);
    if (!loaded) {
        trama_web_app_destroy(app);
        return NULL;
    }
    return app;
}

static void free_session(WebSession *session) {
    trama_page_destroy(&session->page);
    free(session->nodes);
    free(session);
}

void trama_web_app_destroy(TramaWebApp *app) {
    if (!app) {
        return;
    }
    WebSession *session = app->sessions;
    while (session) {
        WebSession *next = session->next;
        free_session(session);
        session = next;
    }
    pthread_mutex_destroy(&app->lock);
    free(app);
}

const char *trama_web_app_title(const TramaWebApp *app) {
    return app->title;
}

const char *trama_web_app_root(const TramaWebApp *app) {
    return app->root;
}

static bool random_token(char token[TRAMA_WEB_TOKEN_LENGTH + 1]) {
    unsigned char bytes[TRAMA_WEB_TOKEN_LENGTH / 2];
    size_t filled = 0;
    while (filled < sizeof(bytes)) {
        ssize_t got = getrandom(bytes + filled, sizeof(bytes) - filled, 0);
        if (got <= 0) {
            return false;
        }
        filled += (size_t)got;
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); i++) {
        token[2 * i] = hex[bytes[i] >> 4];
        token[2 * i + 1] = hex[bytes[i] & 15];
    }
    token[TRAMA_WEB_TOKEN_LENGTH] = '\0';
    return true;
}

// Comparación en tiempo constante: no deja adivinar el token por tiempos.
static bool token_equals(const char *a, const char *b) {
    unsigned char difference = 0;
    for (size_t i = 0; i < TRAMA_WEB_TOKEN_LENGTH; i++) {
        difference |= (unsigned char)(a[i] ^ b[i]);
    }
    return difference == 0;
}

static bool token_valid(const char *token) {
    if (!token || strlen(token) != TRAMA_WEB_TOKEN_LENGTH) {
        return false;
    }
    for (size_t i = 0; i < TRAMA_WEB_TOKEN_LENGTH; i++) {
        char c = token[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

// Con app->lock tomado.
static WebSession *find_session(TramaWebApp *app, const char *token) {
    if (!token_valid(token)) {
        return NULL;
    }
    for (WebSession *session = app->sessions; session; session = session->next) {
        if (token_equals(session->token, token)) {
            return session;
        }
    }
    return NULL;
}

// Quita las sesiones caducadas y, si sigue lleno, la que lleva más tiempo sin uso.
static void evict_sessions(TramaWebApp *app, time_t now) {
    WebSession **link = &app->sessions;
    while (*link) {
        WebSession *session = *link;
        if (now - session->last_used > (time_t)app->idle_timeout) {
            *link = session->next;
            free_session(session);
            app->session_count--;
        } else {
            link = &session->next;
        }
    }
    while (app->session_count >= app->max_sessions && app->sessions) {
        WebSession **oldest = &app->sessions;
        for (WebSession **candidate = &app->sessions; *candidate; candidate = &(*candidate)->next) {
            if ((*candidate)->use_order < (*oldest)->use_order) {
                oldest = candidate;
            }
        }
        WebSession *session = *oldest;
        *oldest = session->next;
        free_session(session);
        app->session_count--;
    }
}

static WebSession *create_session(TramaWebApp *app, char *error, size_t error_size) {
    time_t now = time(NULL);
    evict_sessions(app, now);
    WebSession *session = calloc(1, sizeof(*session));
    if (!session || !random_token(session->token)) {
        free(session);
        snprintf(error, error_size, "could not create the session");
        return NULL;
    }
    trama_page_set_media_loader(&web_media_loader);
    if (!trama_page_load(&session->page, app->document_path, error, error_size)) {
        free_session(session);
        return NULL;
    }
    session->width = DEFAULT_VIEWPORT_WIDTH;
    session->last_used = now;
    session->use_order = ++app->next_use;
    session->next = app->sessions;
    app->sessions = session;
    app->session_count++;
    return session;
}

// ---------------------------------------------------------------------------
// HTML
// ---------------------------------------------------------------------------

typedef enum { SIZE_GROW, SIZE_FIT, SIZE_FIXED } SizeKind;

typedef struct {
    SizeKind kind;
    float px;
} Size;

typedef struct {
    TramaWebApp *app;
    WebSession *session;
    WebBuffer *out;
    unsigned width;
    char *error;
    size_t error_size;
    bool failed;
} Render;

static const char *attr(const Render *render, const MarkupNode *node, const char *name) {
    return markup_get_attribute_at_width(node, name, render->width);
}

static bool parse_color(const char *text, Clay_Color *color) {
    if (!text) {
        return false;
    }
    if (text[0] != '#') {
        return trama_theme_resolve_color(text, color);
    }
    size_t length = strlen(text);
    char *end = NULL;
    unsigned long value = strtoul(text + 1, &end, 16);
    if ((length != 7 && length != 9) || !end || *end != '\0') {
        return false;
    }
    if (length == 7) {
        *color = (Clay_Color){ (value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF, 255 };
    } else {
        *color = (Clay_Color){ (value >> 24) & 0xFF, (value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF };
    }
    return true;
}

static Clay_Color color_attr(const Render *render, const MarkupNode *node, const char *name, Clay_Color fallback) {
    Clay_Color color;
    return parse_color(attr(render, node, name), &color) ? color : fallback;
}

static float number_attr(const Render *render, const MarkupNode *node, const char *name, float fallback) {
    const char *value = attr(render, node, name);
    if (!value) {
        return fallback;
    }
    char *end = NULL;
    float number = strtof(value, &end);
    return end != value && *end == '\0' && isfinite(number) && number >= 0.0f ? number : fallback;
}

static bool flag_attr(const Render *render, const MarkupNode *node, const char *name, bool fallback) {
    const char *value = attr(render, node, name);
    return value ? strcmp(value, "true") == 0 : fallback;
}

// Igual que sizing_for de ui.c: sin valor o "fill" crece, "auto" se ajusta.
static Size size_attr(const Render *render, const MarkupNode *node, const char *name, float fallback) {
    const char *value = attr(render, node, name);
    if (!value || strcmp(value, "fill") == 0) {
        return (Size){ SIZE_GROW, 0.0f };
    }
    if (strcmp(value, "auto") == 0) {
        return (Size){ SIZE_FIT, 0.0f };
    }
    char *end = NULL;
    float number = strtof(value, &end);
    if (end == value || *end != '\0' || !isfinite(number) || number < 0.0f || number > 65535.0f) {
        return (Size){ SIZE_FIXED, fallback };
    }
    return (Size){ SIZE_FIXED, number };
}

static void css_color(WebBuffer *out, const char *property, Clay_Color color) {
    web_buffer_printf(out, "%s:rgba(%d,%d,%d,%.3g);", property, (int)color.r, (int)color.g,
                      (int)color.b, color.a / 255.0f);
}

// Tamaño de un hijo dentro de una caja flex: en el eje principal decide
// `flex`; en el cruzado, crecer es estirarse.
static void css_size(WebBuffer *out, Size size, bool width_axis, bool parent_horizontal) {
    const char *dimension = width_axis ? "width" : "height";
    if (width_axis == parent_horizontal) {
        switch (size.kind) {
            case SIZE_GROW: web_buffer_puts(out, "flex:1 1 0px;"); break;
            case SIZE_FIT: web_buffer_puts(out, "flex:0 0 auto;"); break;
            case SIZE_FIXED: web_buffer_printf(out, "flex:0 0 auto;%s:%gpx;", dimension, size.px); break;
        }
    } else {
        switch (size.kind) {
            case SIZE_GROW: web_buffer_puts(out, "align-self:stretch;"); break;
            case SIZE_FIT: break;
            case SIZE_FIXED: web_buffer_printf(out, "%s:%gpx;", dimension, size.px); break;
        }
    }
}

static const char *flex_position(const char *value, bool horizontal_axis) {
    if (!value) {
        return "flex-start";
    }
    if (strcmp(value, "center") == 0) {
        return "center";
    }
    if (strcmp(value, horizontal_axis ? "right" : "bottom") == 0) {
        return "flex-end";
    }
    return "flex-start";
}

static void css_alignment(const Render *render, WebBuffer *out, const MarkupNode *node, bool horizontal) {
    const char *x = flex_position(attr(render, node, "align"), true);
    const char *y = flex_position(attr(render, node, "valign"), false);
    web_buffer_printf(out, "flex-direction:%s;justify-content:%s;align-items:%s;",
                      horizontal ? "row" : "column", horizontal ? x : y, horizontal ? y : x);
}

static void css_box(const Render *render, WebBuffer *out, const MarkupNode *node,
                    float padding, float gap, float radius, Clay_Color background) {
    if (padding > 0.0f) web_buffer_printf(out, "padding:%gpx;", padding);
    if (gap > 0.0f) web_buffer_printf(out, "gap:%gpx;", gap);
    if (radius > 0.0f) web_buffer_printf(out, "border-radius:%gpx;", radius);
    if (background.a > 0.0f) css_color(out, "background", background);
    const char *border = attr(render, node, "border");
    Clay_Color border_color;
    if (border && parse_color(border, &border_color)) {
        // Como en la ventana: 1 px por dentro, sin ocupar sitio en el layout.
        web_buffer_printf(out, "box-shadow:inset 0 0 0 1px rgba(%d,%d,%d,%.3g);",
                          (int)border_color.r, (int)border_color.g, (int)border_color.b,
                          border_color.a / 255.0f);
    }
}

static long add_node_ref(Render *render, const MarkupNode *node, TramaPage *page) {
    WebSession *session = render->session;
    if (session->node_count == session->node_capacity) {
        size_t capacity = session->node_capacity ? session->node_capacity * 2 : 64;
        WebNodeRef *grown = realloc(session->nodes, capacity * sizeof(*grown));
        if (!grown) {
            render->failed = true;
            return -1;
        }
        session->nodes = grown;
        session->node_capacity = capacity;
    }
    session->nodes[session->node_count] = (WebNodeRef){ node, page };
    return (long)session->node_count++;
}

static const char *const pointer_events[] = {
    "onclick", "onhover", "onmousedown", "onmouseup", "onwheel", "onkeydown", "onkeyup", "onresize"
};

// data-n (índice del nodo) y data-ev (eventos que tiene) si hace falta.
static void node_attributes(Render *render, const MarkupNode *node, TramaPage *page, bool always) {
    bool has_events = false;
    for (size_t i = 0; i < sizeof(pointer_events) / sizeof(pointer_events[0]); i++) {
        has_events |= markup_get_attribute(node, pointer_events[i]) != NULL;
    }
    if (!has_events && !always) {
        return;
    }
    long index = add_node_ref(render, node, page);
    if (index < 0) {
        return;
    }
    web_buffer_printf(render->out, " data-n=\"%ld\"", index);
    if (has_events) {
        web_buffer_puts(render->out, " data-ev=\"");
        bool first = true;
        for (size_t i = 0; i < sizeof(pointer_events) / sizeof(pointer_events[0]); i++) {
            if (markup_get_attribute(node, pointer_events[i])) {
                web_buffer_printf(render->out, "%s%s", first ? "" : " ", pointer_events[i]);
                first = false;
            }
        }
        web_buffer_puts(render->out, "\"");
    }
    const char *id = markup_get_attribute(node, "id");
    if (id) {
        web_buffer_puts(render->out, " id=\"t-");
        web_buffer_escape_html(render->out, id);
        web_buffer_puts(render->out, "\"");
    }
}

// URL de un archivo del documento, o false si queda fuera de la carpeta.
static bool media_url(Render *render, const TramaPage *page, const char *source, WebBuffer *url) {
    char joined[PATH_MAX];
    const char *slash = strrchr(page->path, '/');
    int directory = slash ? (int)(slash - page->path + 1) : 0;
    if (source[0] == '/' ||
        snprintf(joined, sizeof(joined), "%.*s%s", directory, page->path, source) >= (int)sizeof(joined)) {
        return false;
    }
    char resolved[PATH_MAX];
    if (!realpath(joined, resolved)) {
        return false;
    }
    size_t root_length = strlen(render->app->root);
    bool root_is_slash = strcmp(render->app->root, "/") == 0;
    if (!root_is_slash &&
        (strncmp(resolved, render->app->root, root_length) != 0 || resolved[root_length] != '/')) {
        return false;
    }
    web_buffer_puts(url, "/_trama/file/");
    web_buffer_escape_url_path(url, resolved + (root_is_slash ? 1 : root_length + 1));
    return !url->failed;
}

static float color_channel(float channel) {
    float normalized = channel / 255.0f;
    return normalized <= 0.04045f ? normalized / 12.92f : powf((normalized + 0.055f) / 1.055f, 2.4f);
}

static float contrast(Clay_Color a, Clay_Color b) {
    float la = 0.2126f * color_channel(a.r) + 0.7152f * color_channel(a.g) + 0.0722f * color_channel(a.b);
    float lb = 0.2126f * color_channel(b.r) + 0.7152f * color_channel(b.g) + 0.0722f * color_channel(b.b);
    return (fmaxf(la, lb) + 0.05f) / (fminf(la, lb) + 0.05f);
}

static Clay_Color adjust(Clay_Color color, float amount) {
    float target = amount > 0.0f ? 255.0f : 0.0f;
    float strength = fabsf(amount);
    return (Clay_Color){
        color.r + (target - color.r) * strength,
        color.g + (target - color.g) * strength,
        color.b + (target - color.b) * strength,
        color.a
    };
}

static void render_element(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal);

static void render_children(Render *render, const MarkupNode *node, TramaPage *page, bool horizontal) {
    for (const MarkupNode *child = node->children; child && !render->failed; child = child->next) {
        if (child->type == MARKUP_NODE_ELEMENT) {
            render_element(render, child, page, horizontal);
        }
    }
}

static void render_text_content(Render *render, const MarkupNode *node, TramaPage *page) {
    const char *binding = markup_get_attribute(node, "bind");
    if (binding) {
        const char *value = trama_scope_get(trama_page_scope(page), binding);
        if (!value) {
            snprintf(render->error, render->error_size, "variable not declared in bind: '%s'", binding);
            render->failed = true;
            return;
        }
        web_buffer_escape_html(render->out, value);
        return;
    }
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_TEXT) {
            web_buffer_escape_html(render->out, child->text);
        }
    }
}

static void render_text(Render *render, const MarkupNode *node, TramaPage *page) {
    const TramaTheme *theme = trama_theme_get();
    WebBuffer *out = render->out;
    web_buffer_puts(out, "<span class=\"t\"");
    node_attributes(render, node, page, false);
    web_buffer_printf(out, " style=\"font-size:%gpx;", number_attr(render, node, "size", theme->default_text_size));
    css_color(out, "color", color_attr(render, node, "color", theme->text));
    if (flag_attr(render, node, "underline", false)) web_buffer_puts(out, "text-decoration:underline;");
    if (flag_attr(render, node, "selectable", false)) web_buffer_puts(out, "user-select:text;cursor:text;");
    web_buffer_puts(out, "\">");
    render_text_content(render, node, page);
    web_buffer_puts(out, "</span>");
}

static void render_button(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    const TramaTheme *theme = trama_theme_get();
    WebBuffer *out = render->out;
    Clay_Color background = color_attr(render, node, "background", theme->button);
    bool custom_background = attr(render, node, "background") != NULL;
    Clay_Color text = theme->button_text;
    if (attr(render, node, "color")) {
        text = color_attr(render, node, "color", theme->button_text);
    } else if (contrast(theme->text, background) > contrast(text, background)) {
        text = theme->text;
    }
    Clay_Color hover = custom_background ? adjust(background, 0.12f) : theme->button_hover;
    Clay_Color pressed = custom_background ? adjust(background, -0.16f) : theme->button_pressed;

    web_buffer_puts(out, "<button type=\"button\" class=\"b\"");
    node_attributes(render, node, page, false);
    web_buffer_puts(out, " style=\"");
    css_size(out, size_attr(render, node, "width", 0.0f), true, parent_horizontal);
    css_size(out, attr(render, node, "height") ? size_attr(render, node, "height", 0.0f)
                                               : (Size){ SIZE_FIT, 0.0f },
             false, parent_horizontal);
    css_alignment(render, out, node, false);
    css_box(render, out, node, number_attr(render, node, "padding", 10.0f),
            number_attr(render, node, "gap", 0.0f), number_attr(render, node, "radius", 8.0f),
            (Clay_Color){ 0, 0, 0, 0 });
    css_color(out, "--bg", background);
    css_color(out, "--bg-hover", hover);
    css_color(out, "--bg-active", pressed);
    css_color(out, "color", text);
    web_buffer_printf(out, "font-size:%gpx;\">", theme->button_text_size);
    for (const MarkupNode *child = node->children; child; child = child->next) {
        if (child->type == MARKUP_NODE_TEXT) {
            web_buffer_escape_html(out, child->text);
        }
    }
    web_buffer_puts(out, "</button>");
}

static void render_input(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    const TramaTheme *theme = trama_theme_get();
    WebBuffer *out = render->out;
    const char *binding = markup_get_attribute(node, "bind");
    const char *value = binding ? trama_scope_get(trama_page_scope(page), binding) : NULL;
    if (!value) {
        snprintf(render->error, render->error_size,
                 "<input> needs a bind to a declared variable (line %u)", node->line);
        render->failed = true;
        return;
    }
    web_buffer_printf(out, "<input class=\"i\" type=\"text\" maxlength=\"%d\"", TRAMA_CONTEXT_VALUE_LENGTH - 1);
    node_attributes(render, node, page, true);
    web_buffer_puts(out, " value=\"");
    web_buffer_escape_html(out, value);
    web_buffer_puts(out, "\"");
    const char *placeholder = markup_get_attribute(node, "placeholder");
    if (placeholder) {
        web_buffer_puts(out, " placeholder=\"");
        web_buffer_escape_html(out, placeholder);
        web_buffer_puts(out, "\"");
    }
    web_buffer_puts(out, " style=\"");
    css_size(out, size_attr(render, node, "width", 0.0f), true, parent_horizontal);
    css_size(out, (Size){ SIZE_FIXED, number_attr(render, node, "height", 40.0f) }, false, parent_horizontal);
    web_buffer_printf(out, "padding:0 %gpx;border-radius:%gpx;font-size:%gpx;",
                      number_attr(render, node, "padding", 8.0f),
                      number_attr(render, node, "radius", 8.0f), theme->input_text_size);
    css_color(out, "background", color_attr(render, node, "background", theme->input_background));
    css_color(out, "color", color_attr(render, node, "color", theme->input_text));
    css_color(out, "--border", theme->input_border);
    css_color(out, "--border-focus", theme->input_border_focused);
    css_color(out, "--placeholder", theme->input_placeholder);
    web_buffer_puts(out, "\">");
}

static void render_media(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    WebBuffer *out = render->out;
    bool is_video = strcmp(node->name, "video") == 0;
    WebBuffer url = { 0 };
    const char *source = markup_get_attribute(node, "src");
    if (!source || !media_url(render, page, source, &url)) {
        // Fuera de la carpeta del documento: no se sirve.
        web_buffer_free(&url);
        web_buffer_puts(out, "<div class=\"missing\"></div>");
        return;
    }
    web_buffer_puts(out, is_video ? "<video class=\"m\" playsinline" : "<img class=\"m\" alt=\"\"");
    node_attributes(render, node, page, false);
    web_buffer_puts(out, " src=\"");
    web_buffer_escape_html(out, url.data);
    web_buffer_puts(out, "\"");
    web_buffer_free(&url);
    if (is_video) {
        if (flag_attr(render, node, "autoplay", true)) web_buffer_puts(out, " autoplay data-autoplay");
        if (flag_attr(render, node, "loop", false)) web_buffer_puts(out, " loop");
        if (flag_attr(render, node, "muted", false)) web_buffer_puts(out, " muted");
        if (flag_attr(render, node, "controls", true)) web_buffer_puts(out, " controls");
    }
    const char *fit = attr(render, node, "fit");
    web_buffer_printf(out, " style=\"object-fit:%s;",
                      fit && (strcmp(fit, "cover") == 0 || strcmp(fit, "fill") == 0) ? fit : "contain");
    // Sin ancho o sin alto, el navegador conserva la proporción (como Trama).
    float width = number_attr(render, node, "width", 0.0f);
    float height = number_attr(render, node, "height", 0.0f);
    if (width > 0.0f) css_size(out, (Size){ SIZE_FIXED, width }, true, parent_horizontal);
    if (height > 0.0f) css_size(out, (Size){ SIZE_FIXED, height }, false, parent_horizontal);
    if (width <= 0.0f && height <= 0.0f) web_buffer_puts(out, "flex:0 0 auto;");
    if ((width > 0.0f) != (height > 0.0f)) {
        web_buffer_printf(out, "%s:auto;", width > 0.0f ? "height" : "width");
    }
    web_buffer_puts(out, is_video ? "\"></video>" : "\">");
}

static void render_leaf_box(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    const TramaTheme *theme = trama_theme_get();
    WebBuffer *out = render->out;
    web_buffer_puts(out, "<div");
    node_attributes(render, node, page, false);
    web_buffer_puts(out, " style=\"");
    if (strcmp(node->name, "rect") == 0) {
        css_size(out, (Size){ SIZE_FIXED, number_attr(render, node, "width", 120.0f) }, true, parent_horizontal);
        css_size(out, (Size){ SIZE_FIXED, number_attr(render, node, "height", 48.0f) }, false, parent_horizontal);
        float radius = number_attr(render, node, "radius", 0.0f);
        if (radius > 0.0f) web_buffer_printf(out, "border-radius:%gpx;", radius);
        css_color(out, "background", color_attr(render, node, "color", theme->rect));
    } else if (strcmp(node->name, "separator") == 0) {
        const char *orientation = attr(render, node, "orientation");
        bool vertical = orientation && strcmp(orientation, "vertical") == 0;
        float thickness = number_attr(render, node, "thickness", 1.0f);
        Size width = attr(render, node, "width") ? size_attr(render, node, "width", 0.0f)
            : (vertical ? (Size){ SIZE_FIXED, thickness } : (Size){ SIZE_GROW, 0.0f });
        Size height = attr(render, node, "height") ? size_attr(render, node, "height", 0.0f)
            : (vertical ? (Size){ SIZE_GROW, 0.0f } : (Size){ SIZE_FIXED, thickness });
        css_size(out, width, true, parent_horizontal);
        css_size(out, height, false, parent_horizontal);
        css_color(out, "background", color_attr(render, node, "color", theme->separator));
    } else { // spacer
        Size width = attr(render, node, "width") ? size_attr(render, node, "width", 0.0f) : (Size){ SIZE_FIXED, 0.0f };
        Size height = attr(render, node, "height") ? size_attr(render, node, "height", 0.0f) : (Size){ SIZE_FIXED, 0.0f };
        css_size(out, width, true, parent_horizontal);
        css_size(out, height, false, parent_horizontal);
    }
    web_buffer_puts(out, "\"></div>");
}

static void render_container(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    const TramaTheme *theme = trama_theme_get();
    WebBuffer *out = render->out;
    bool is_grid = strcmp(node->name, "grid") == 0;
    bool is_scroll = strcmp(node->name, "scroll") == 0;
    bool is_outlet = strcmp(node->name, "outlet") == 0;
    const char *direction = attr(render, node, "direction");
    bool horizontal = !is_grid && (direction ? strcmp(direction, "row") == 0 : strcmp(node->name, "row") == 0);

    web_buffer_puts(out, is_scroll ? "<div class=\"c s\"" : "<div class=\"c\"");
    node_attributes(render, node, page, is_scroll);
    web_buffer_puts(out, " style=\"");
    css_size(out, size_attr(render, node, "width", 0.0f), true, parent_horizontal);
    css_size(out, size_attr(render, node, "height", 0.0f), false, parent_horizontal);
    if (is_grid) {
        web_buffer_puts(out, "flex-direction:column;justify-content:flex-start;align-items:flex-start;");
    } else {
        css_alignment(render, out, node, horizontal);
    }
    float gap = number_attr(render, node, "gap", 0.0f);
    css_box(render, out, node, number_attr(render, node, "padding", 0.0f), gap,
            number_attr(render, node, "radius", 0.0f),
            color_attr(render, node, "background", is_outlet ? theme->surface : (Clay_Color){ 0, 0, 0, 0 }));
    web_buffer_puts(out, "\">");

    if (is_outlet) {
        TramaPageView *view = node->render_data;
        if (!view || !view->active_page || !view->active_page->document.root) {
            snprintf(render->error, render->error_size, "<outlet> has no active page (line %u)", node->line);
            render->failed = true;
            return;
        }
        render_element(render, view->active_page->document.root, view->active_page, horizontal);
    } else if (is_grid) {
        // Filas de `columns` hijos, como el bytecode de layout (OPEN_GRID_ROW).
        unsigned long columns = strtoul(attr(render, node, "columns") ? attr(render, node, "columns") : "1", NULL, 10);
        if (columns < 1 || columns > 64) columns = 1;
        // Cada fila crece a lo ancho, se ajusta en alto y usa el gap de la rejilla.
        unsigned long index = 0;
        bool row_open = false;
        for (const MarkupNode *child = node->children; child && !render->failed; child = child->next) {
            if (child->type != MARKUP_NODE_ELEMENT) {
                continue;
            }
            if (!row_open) {
                web_buffer_puts(out, "<div class=\"c\" style=\"align-self:stretch;flex:0 0 auto;"
                                     "flex-direction:row;align-items:flex-start;");
                if (gap > 0.0f) {
                    web_buffer_printf(out, "gap:%gpx;", gap);
                }
                web_buffer_puts(out, "\">");
                row_open = true;
            }
            render_element(render, child, page, true);
            if (++index % columns == 0) {
                web_buffer_puts(out, "</div>");
                row_open = false;
            }
        }
        if (row_open) {
            web_buffer_puts(out, "</div>");
        }
    } else {
        render_children(render, node, page, horizontal);
    }
    web_buffer_puts(out, "</div>");
}

static void render_element(Render *render, const MarkupNode *node, TramaPage *page, bool parent_horizontal) {
    if (render->failed || node->type != MARKUP_NODE_ELEMENT) {
        return;
    }
    const char *name = node->name;
    if (strcmp(name, "context") == 0) {
        return;
    }
    if (strcmp(name, "text") == 0) {
        render_text(render, node, page);
    } else if (strcmp(name, "button") == 0) {
        render_button(render, node, page, parent_horizontal);
    } else if (strcmp(name, "input") == 0) {
        render_input(render, node, page, parent_horizontal);
    } else if (strcmp(name, "image") == 0 || strcmp(name, "video") == 0) {
        render_media(render, node, page, parent_horizontal);
    } else if (strcmp(name, "rect") == 0 || strcmp(name, "separator") == 0 || strcmp(name, "spacer") == 0) {
        render_leaf_box(render, node, page, parent_horizontal);
    } else {
        render_container(render, node, page, parent_horizontal);
    }
    if (render->out->failed) {
        render->failed = true;
    }
}

// Con app->lock tomado.
static TramaWebStatus render_session(
    TramaWebApp *app,
    WebSession *session,
    WebBuffer *html,
    uint64_t *render_version,
    char *error,
    size_t error_size
) {
    session->node_count = 0;
    Render render = {
        .app = app,
        .session = session,
        .out = html,
        .width = session->width,
        .error = error,
        .error_size = error_size
    };
    if (error_size) error[0] = '\0';
    render_element(&render, session->page.document.root, &session->page, false);
    if (render.failed || html->failed) {
        if (!error[0]) snprintf(error, error_size, "out of memory rendering the page");
        session->node_count = 0;
        return TRAMA_WEB_SERVER_ERROR;
    }
    session->render_version = ++app->next_version;
    *render_version = session->render_version;
    return TRAMA_WEB_OK;
}

static unsigned clamp_width(unsigned width) {
    return width == 0 ? DEFAULT_VIEWPORT_WIDTH : (width > MAX_VIEWPORT_WIDTH ? MAX_VIEWPORT_WIDTH : width);
}

TramaWebStatus trama_web_render_page(
    TramaWebApp *app,
    const char *token,
    char new_token[TRAMA_WEB_TOKEN_LENGTH + 1],
    unsigned viewport_width,
    WebBuffer *html,
    uint64_t *render_version,
    char *error,
    size_t error_size
) {
    new_token[0] = '\0';
    pthread_mutex_lock(&app->lock);
    WebSession *session = find_session(app, token);
    if (!session) {
        session = create_session(app, error, error_size);
        if (!session) {
            pthread_mutex_unlock(&app->lock);
            return TRAMA_WEB_SERVER_ERROR;
        }
        memcpy(new_token, session->token, TRAMA_WEB_TOKEN_LENGTH + 1);
    }
    session->last_used = time(NULL);
    session->use_order = ++app->next_use;
    if (viewport_width) {
        session->width = clamp_width(viewport_width);
    }
    TramaWebStatus status = render_session(app, session, html, render_version, error, error_size);
    pthread_mutex_unlock(&app->lock);
    return status;
}

// ---------------------------------------------------------------------------
// Eventos
// ---------------------------------------------------------------------------

static bool dispatch(const WebNodeRef *ref, const char *event_name, char *error, size_t error_size) {
    const char *handler = markup_get_attribute(ref->node, event_name);
    if (!handler) {
        return true;
    }
    TramaScope *scope = trama_page_scope(ref->page);
    char detail[192] = { 0 };
    if (trama_events_dispatch(&scope->events, ref->node, event_name, handler, detail, sizeof(detail))) {
        return true;
    }
    snprintf(error, error_size, "<%s> %s: %s", ref->node->name, event_name, detail);
    return false;
}

static bool is_pointer_event(const char *name) {
    return strcmp(name, "onclick") == 0 || strcmp(name, "onhover") == 0 ||
        strcmp(name, "onmousedown") == 0 || strcmp(name, "onmouseup") == 0 ||
        strcmp(name, "onwheel") == 0;
}

// Con app->lock tomado. Ejecuta el evento sobre el árbol del último HTML.
static const WebNodeRef *node_ref(const WebSession *session, const TramaWebEvent *event, size_t index) {
    if (index >= event->node_count) {
        return NULL;
    }
    long node = event->nodes[index];
    return node >= 0 && (size_t)node < session->node_count ? &session->nodes[node] : NULL;
}

static TramaWebStatus apply_event(WebSession *session, const TramaWebEvent *event, char *error, size_t error_size) {
    const char *name = event->name;
    if (event->node_count > TRAMA_WEB_MAX_EVENT_NODES) {
        snprintf(error, error_size, "too many elements in one event");
        return TRAMA_WEB_BAD_REQUEST;
    }
    const WebNodeRef *ref = node_ref(session, event, 0);
    if (strcmp(name, "input") == 0) {
        const char *binding = ref ? markup_get_attribute(ref->node, "bind") : NULL;
        if (!binding || strcmp(ref->node->name, "input") != 0 || !event->value) {
            snprintf(error, error_size, "invalid input event");
            return TRAMA_WEB_BAD_REQUEST;
        }
        if (strlen(event->value) >= TRAMA_CONTEXT_VALUE_LENGTH) {
            snprintf(error, error_size, "the text exceeds the field limit");
            return TRAMA_WEB_BAD_REQUEST;
        }
        char detail[192] = { 0 };
        if (!trama_scope_set(trama_page_scope(ref->page), binding, event->value, detail, sizeof(detail))) {
            snprintf(error, error_size, "could not set '%s': %s", binding, detail);
            return TRAMA_WEB_ACTION_FAILED;
        }
        return TRAMA_WEB_OK;
    }
    if (is_pointer_event(name)) {
        if (event->node_count == 0) {
            snprintf(error, error_size, "the event has no element");
            return TRAMA_WEB_BAD_REQUEST;
        }
        // Primero se comprueban todos: o se ejecutan todos o ninguno.
        for (size_t i = 0; i < event->node_count; i++) {
            const WebNodeRef *target = node_ref(session, event, i);
            if (!target || !markup_get_attribute(target->node, name)) {
                snprintf(error, error_size, "the element has no %s", name);
                return TRAMA_WEB_BAD_REQUEST;
            }
        }
        for (size_t i = 0; i < event->node_count; i++) {
            if (!dispatch(node_ref(session, event, i), name, error, error_size)) {
                return TRAMA_WEB_ACTION_FAILED;
            }
        }
        return TRAMA_WEB_OK;
    }
    bool key = strcmp(name, "onkeydown") == 0 || strcmp(name, "onkeyup") == 0;
    bool resize = strcmp(name, "resize") == 0;
    if (key || resize) {
        // Como en la ventana: las teclas llegan a todos los elementos que las
        // escuchan; onresize, a los <ui>. La navegación que pidan las acciones
        // se hace después (source.update), así que el árbol no cambia aquí.
        for (size_t i = 0; i < session->node_count; i++) {
            const WebNodeRef *target = &session->nodes[i];
            if (resize && strcmp(target->node->name, "ui") != 0) {
                continue;
            }
            if (!dispatch(target, key ? name : "onresize", error, error_size)) {
                return TRAMA_WEB_ACTION_FAILED;
            }
        }
        return TRAMA_WEB_OK;
    }
    if (strcmp(name, "viewport") == 0) {
        return TRAMA_WEB_OK; // solo cambia el ancho (atributos responsive)
    }
    snprintf(error, error_size, "unknown event: %s", name);
    return TRAMA_WEB_BAD_REQUEST;
}

TramaWebStatus trama_web_handle_event(
    TramaWebApp *app,
    const char *token,
    const TramaWebEvent *event,
    WebBuffer *html,
    uint64_t *render_version,
    char *error,
    size_t error_size
) {
    if (error_size) error[0] = '\0';
    if (!event || !event->name) {
        snprintf(error, error_size, "missing event");
        return TRAMA_WEB_BAD_REQUEST;
    }
    pthread_mutex_lock(&app->lock);
    WebSession *session = find_session(app, token);
    if (!session) {
        pthread_mutex_unlock(&app->lock);
        snprintf(error, error_size, "the session expired");
        return TRAMA_WEB_NO_SESSION;
    }
    session->last_used = time(NULL);
    session->use_order = ++app->next_use;
    if (event->viewport_width) {
        session->width = clamp_width(event->viewport_width);
    }
    TramaWebStatus status = TRAMA_WEB_OK;
    // HTML viejo (otra pestaña con la misma sesión): solo se devuelve el actual.
    if (event->render_version == session->render_version) {
        status = apply_event(session, event, error, error_size);
        if (status == TRAMA_WEB_OK) {
            TramaDocumentSource source;
            trama_page_document_source(&session->page, &source);
            TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
            if (!source.update(source.self, &change, error, error_size)) {
                status = TRAMA_WEB_ACTION_FAILED;
            }
        }
    }
    if (status == TRAMA_WEB_OK) {
        status = render_session(app, session, html, render_version, error, error_size);
    }
    pthread_mutex_unlock(&app->lock);
    return status;
}
