// TramaWeb: HTML generado, eventos, sesiones y el servidor HTTP de verdad.

#include "theme.h"
#include "trama_web.h"

#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define DOCUMENT TRAMA_TEST_DIR "/web_app.trama"

static bool contains(const WebBuffer *html, const char *text) {
    return html->data && strstr(html->data, text) != NULL;
}

// data-n del primer elemento que tiene `marker` (p. ej. id="t-plus").
static long node_index(const WebBuffer *html, const char *marker) {
    const char *at = strstr(html->data, marker);
    assert(at);
    const char *tag = at;
    while (tag > html->data && *tag != '<') tag--;
    const char *n = strstr(tag, "data-n=\"");
    assert(n && n < at + strlen(marker) + 64);
    return strtol(n + 8, NULL, 10);
}

static TramaWebStatus send_event(TramaWebApp *app, const char *token, const char *name,
                                 const long *nodes, size_t count, const char *value,
                                 uint64_t *version, WebBuffer *html) {
    web_buffer_free(html);
    TramaWebEvent event = {
        .name = name,
        .nodes = nodes,
        .node_count = count,
        .value = value,
        .render_version = *version,
        .viewport_width = 1280
    };
    char error[256] = { 0 };
    TramaWebStatus status = trama_web_handle_event(app, token, &event, html, version, error, sizeof(error));
    if (status != TRAMA_WEB_OK && status != TRAMA_WEB_BAD_REQUEST && status != TRAMA_WEB_NO_SESSION) {
        fprintf(stderr, "event %s: %s\n", name, error);
    }
    return status;
}

static void test_sessions_and_events(void) {
    char error[512] = { 0 };
    TramaWebApp *app = trama_web_app_create(DOCUMENT, NULL, error, sizeof(error));
    if (!app) fprintf(stderr, "%s\n", error);
    assert(app);
    assert(strcmp(trama_web_app_title(app), "web_app") == 0);

    char token[TRAMA_WEB_TOKEN_LENGTH + 1];
    WebBuffer html = { 0 };
    uint64_t version = 0;
    assert(trama_web_render_page(app, NULL, token, 1280, &html, &version, error, sizeof(error)) == TRAMA_WEB_OK);
    assert(strlen(token) == TRAMA_WEB_TOKEN_LENGTH && version > 0);

    // Texto escapado, colores del tema, responsive (md:gap a 1280 px),
    // botones, campos, rejilla, scroll, imagen, video y <outlet>.
    assert(contains(&html, "Web &amp; &quot;Trama&quot;"));
    assert(contains(&html, "gap:20px"));
    assert(contains(&html, "id=\"t-plus\""));
    assert(contains(&html, "data-ev=\"onclick\""));
    assert(contains(&html, "class=\"i\""));
    assert(contains(&html, "placeholder=\"Your name\""));
    assert(contains(&html, "class=\"c s\""));
    assert(contains(&html, "src=\"/_trama/file/vector.svg\""));
    assert(contains(&html, "object-fit:cover"));
    assert(contains(&html, "<video class=\"m\" playsinline"));
    assert(contains(&html, " loop muted controls"));
    assert(contains(&html, "General panel"));
    assert(contains(&html, "data-ev=\"onkeydown\""));
    assert(contains(&html, "rgba(255,0,0,1)"));
    // Rejilla de 2 columnas con 3 hijos: dos filas.
    const char *grid_row = "flex-direction:row;align-items:flex-start;gap:6px";
    const char *first_row = strstr(html.data, grid_row);
    assert(first_row && strstr(first_row + 1, grid_row));

    // A 600 px el gap responsive vuelve al valor base.
    WebBuffer narrow = { 0 };
    uint64_t narrow_version = 0;
    char unused[TRAMA_WEB_TOKEN_LENGTH + 1];
    assert(trama_web_render_page(app, token, unused, 600, &narrow, &narrow_version, error, sizeof(error)) == TRAMA_WEB_OK);
    assert(unused[0] == '\0'); // la sesión ya existía
    assert(strstr(narrow.data, "gap:12px") && !strstr(narrow.data, "gap:20px"));
    web_buffer_free(&narrow);
    version = narrow_version;
    assert(send_event(app, token, "viewport", NULL, 0, NULL, &version, &html) == TRAMA_WEB_OK);

    // onclick suma 1.
    long plus = node_index(&html, "id=\"t-plus\"");
    assert(send_event(app, token, "onclick", &plus, 1, NULL, &version, &html) == TRAMA_WEB_OK);
    assert(contains(&html, ">1</span>"));

    // Un clic en el botón anidado llega a la columna y al botón: +2.
    long nested = node_index(&html, "id=\"t-nested\"");
    long column = -1;
    {
        // La columna con onclick es el elemento con data-ev justo antes.
        const char *at = strstr(html.data, "id=\"t-nested\"");
        const char *search = html.data;
        const char *last = NULL;
        while ((search = strstr(search, "<div class=\"c\" data-n=\"")) && search < at) {
            last = search;
            search++;
        }
        assert(last);
        column = strtol(last + strlen("<div class=\"c\" data-n=\""), NULL, 10);
    }
    long both[2] = { column, nested };
    assert(send_event(app, token, "onclick", both, 2, NULL, &version, &html) == TRAMA_WEB_OK);
    assert(contains(&html, ">3</span>"));

    // Escribir en el <input> cambia la variable enlazada (y se escapa).
    long input = node_index(&html, "class=\"i\"");
    assert(send_event(app, token, "input", &input, 1, "Ana <b>", &version, &html) == TRAMA_WEB_OK);
    assert(contains(&html, "value=\"Ana &lt;b&gt;\""));
    assert(contains(&html, ">Ana &lt;b&gt;</span>"));

    // Teclas: llegan a todos los que tienen onkeydown.
    assert(send_event(app, token, "onkeydown", NULL, 0, NULL, &version, &html) == TRAMA_WEB_OK);

    // HTML viejo: no se ejecuta, solo se devuelve el actual.
    uint64_t stale = version - 1;
    uint64_t before = version;
    assert(send_event(app, token, "onclick", &plus, 1, NULL, &stale, &html) == TRAMA_WEB_OK);
    assert(contains(&html, ">3</span>") && stale > before);
    version = stale;

    // Errores: nodo inexistente, evento que el nodo no tiene, valor largo.
    long missing = 9999;
    assert(send_event(app, token, "onclick", &missing, 1, NULL, &version, &html) == TRAMA_WEB_BAD_REQUEST);
    assert(send_event(app, token, "onclick", &input, 1, NULL, &version, &html) == TRAMA_WEB_BAD_REQUEST);
    char long_value[400];
    memset(long_value, 'x', sizeof(long_value) - 1);
    long_value[sizeof(long_value) - 1] = '\0';
    assert(send_event(app, token, "input", &input, 1, long_value, &version, &html) == TRAMA_WEB_BAD_REQUEST);
    assert(send_event(app, token, "nope", NULL, 0, NULL, &version, &html) == TRAMA_WEB_BAD_REQUEST);
    assert(send_event(app, "0123456789abcdef0123456789abcdef", "onclick", &plus, 1, NULL, &version, &html) == TRAMA_WEB_NO_SESSION);

    // render navega a otra página (y vuelve).
    WebBuffer fresh = { 0 };
    assert(trama_web_render_page(app, token, unused, 1280, &fresh, &version, error, sizeof(error)) == TRAMA_WEB_OK);
    long next = node_index(&fresh, "id=\"t-next\"");
    web_buffer_free(&fresh);
    assert(send_event(app, token, "onclick", &next, 1, NULL, &version, &html) == TRAMA_WEB_OK);
    assert(contains(&html, "Second page"));
    long back = node_index(&html, "id=\"t-back\"");
    assert(send_event(app, token, "onclick", &back, 1, NULL, &version, &html) == TRAMA_WEB_OK);
    assert(contains(&html, "id=\"t-plus\""));

    // Otra sesión tiene su propio estado.
    char other[TRAMA_WEB_TOKEN_LENGTH + 1];
    WebBuffer other_html = { 0 };
    uint64_t other_version = 0;
    assert(trama_web_render_page(app, NULL, other, 1280, &other_html, &other_version, error, sizeof(error)) == TRAMA_WEB_OK);
    assert(strcmp(other, token) != 0);
    assert(strstr(other_html.data, ">0</span>"));
    web_buffer_free(&other_html);

    web_buffer_free(&html);
    trama_web_app_destroy(app);
}

static void test_session_limit(void) {
    char error[512] = { 0 };
    TramaWebAppOptions options = { .max_sessions = 2 };
    TramaWebApp *app = trama_web_app_create(DOCUMENT, &options, error, sizeof(error));
    assert(app);
    char tokens[3][TRAMA_WEB_TOKEN_LENGTH + 1];
    for (int i = 0; i < 3; i++) {
        WebBuffer html = { 0 };
        uint64_t version = 0;
        assert(trama_web_render_page(app, NULL, tokens[i], 800, &html, &version, error, sizeof(error)) == TRAMA_WEB_OK);
        web_buffer_free(&html);
    }
    // La más antigua se olvidó: un evento suyo pide recargar.
    WebBuffer html = { 0 };
    uint64_t version = 1;
    assert(send_event(app, tokens[0], "viewport", NULL, 0, NULL, &version, &html) == TRAMA_WEB_NO_SESSION);
    web_buffer_free(&html);
    trama_web_app_destroy(app);
}

static void test_bad_documents(void) {
    char error[512] = { 0 };
    assert(!trama_web_app_create(TRAMA_TEST_DIR "/does-not-exist.trama", NULL, error, sizeof(error)));
    assert(strstr(error, "could not open"));
    assert(!trama_web_app_create(TRAMA_TEST_DIR "/bad_media.trama", NULL, error, sizeof(error)));
    assert(strstr(error, "image format not supported"));
}

// --- HTTP ----------------------------------------------------------------------

static char *http(uint16_t port, const char *request) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons(port) };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    assert(connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0);
    size_t length = strlen(request);
    assert(write(fd, request, length) == (ssize_t)length);
    size_t capacity = 1 << 16;
    size_t used = 0;
    char *response = malloc(capacity);
    assert(response);
    for (;;) {
        if (used + 1 == capacity) {
            capacity *= 2;
            response = realloc(response, capacity);
            assert(response);
        }
        ssize_t got = read(fd, response + used, capacity - used - 1);
        if (got <= 0) break;
        used += (size_t)got;
    }
    response[used] = '\0';
    close(fd);
    return response;
}

static void test_http(void) {
    char error[512] = { 0 };
    TramaWebApp *app = trama_web_app_create(DOCUMENT, NULL, error, sizeof(error));
    assert(app);
    TramaWebServerOptions options = { .host = "127.0.0.1", .port = 0 };
    TramaWebServer *server = trama_web_server_start(app, &options, error, sizeof(error));
    if (!server) fprintf(stderr, "%s\n", error);
    assert(server);
    uint16_t port = trama_web_server_port(server);
    assert(port > 0);

    char *page = http(port, "GET / HTTP/1.1\r\nHost: x\r\nCookie: trama_w=900\r\n\r\n");
    assert(strncmp(page, "HTTP/1.1 200 OK", 15) == 0);
    assert(strstr(page, "Content-Security-Policy:"));
    assert(strstr(page, "<div id=\"trama-root\" data-r=\""));
    assert(strstr(page, "data-w=\"900\""));
    const char *cookie = strstr(page, "Set-Cookie: trama_session=");
    assert(cookie && strstr(cookie, "HttpOnly; SameSite=Strict"));
    char token[TRAMA_WEB_TOKEN_LENGTH + 1];
    memcpy(token, cookie + strlen("Set-Cookie: trama_session="), TRAMA_WEB_TOKEN_LENGTH);
    token[TRAMA_WEB_TOKEN_LENGTH] = '\0';
    const char *root = strstr(page, "data-r=\"");
    unsigned long long version = strtoull(root + 8, NULL, 10);
    WebBuffer body = { 0 };
    web_buffer_puts(&body, strstr(page, "\r\n\r\n") + 4);
    long plus = node_index(&body, "id=\"t-plus\"");
    web_buffer_free(&body);
    free(page);

    char *script = http(port, "GET /_trama/client.js HTTP/1.1\r\n\r\n");
    assert(strstr(script, "text/javascript") && strstr(script, "X-Trama"));
    free(script);

    char *image = http(port, "GET /_trama/file/vector.svg HTTP/1.1\r\n\r\n");
    assert(strncmp(image, "HTTP/1.1 200", 12) == 0 && strstr(image, "image/svg+xml") && strstr(image, "<svg"));
    free(image);

    char *range = http(port, "GET /_trama/file/video.webm HTTP/1.1\r\nRange: bytes=0-9\r\n\r\n");
    assert(strncmp(range, "HTTP/1.1 206", 12) == 0 && strstr(range, "Content-Length: 10\r\n"));
    assert(strstr(range, "Content-Range: bytes 0-9/"));
    free(range);

    // Fuera de la carpeta, el propio documento o rutas raras: 404.
    const char *forbidden[] = {
        "GET /_trama/file/../CMakeLists.txt HTTP/1.1\r\n\r\n",
        "GET /_trama/file/%2e%2e/CMakeLists.txt HTTP/1.1\r\n\r\n",
        "GET /_trama/file/web_app.trama HTTP/1.1\r\n\r\n",
        "GET /_trama/file//etc/passwd HTTP/1.1\r\n\r\n",
        "GET /nothing HTTP/1.1\r\n\r\n"
    };
    for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        char *response = http(port, forbidden[i]);
        assert(strncmp(response, "HTTP/1.1 404", 12) == 0);
        free(response);
    }

    // Eventos: sin X-Trama se rechazan (otra web no puede mandarlos).
    char request[1024];
    char form[128];
    snprintf(form, sizeof(form), "e=onclick&n=%ld&r=%llu&w=900", plus, version);
    snprintf(request, sizeof(request),
             "POST /_trama/event HTTP/1.1\r\nCookie: trama_session=%s\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n\r\n%s",
             token, strlen(form), form);
    char *rejected = http(port, request);
    assert(strncmp(rejected, "HTTP/1.1 403", 12) == 0);
    free(rejected);

    snprintf(request, sizeof(request),
             "POST /_trama/event HTTP/1.1\r\nCookie: trama_session=%s\r\nX-Trama: 1\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n\r\n%s",
             token, strlen(form), form);
    char *accepted = http(port, request);
    assert(strncmp(accepted, "HTTP/1.1 200", 12) == 0);
    assert(strstr(accepted, "X-Trama-Render: "));
    assert(strstr(accepted, ">1</span>"));
    free(accepted);

    // Sesión desconocida: 410 (el cliente recarga). GET sobre /_trama/event: 405.
    snprintf(request, sizeof(request),
             "POST /_trama/event HTTP/1.1\r\nCookie: trama_session=%s\r\nX-Trama: 1\r\n"
             "Content-Length: %zu\r\n\r\n%s",
             "ffffffffffffffffffffffffffffffff", strlen(form), form);
    char *gone = http(port, request);
    assert(strncmp(gone, "HTTP/1.1 410", 12) == 0);
    free(gone);
    char *wrong_method = http(port, "GET /_trama/event HTTP/1.1\r\n\r\n");
    assert(strncmp(wrong_method, "HTTP/1.1 405", 12) == 0);
    free(wrong_method);
    char *garbage = http(port, "NONSENSE\r\n\r\n");
    assert(strncmp(garbage, "HTTP/1.1 400", 12) == 0);
    free(garbage);
    char *too_big = http(port, "POST /_trama/event HTTP/1.1\r\nX-Trama: 1\r\nContent-Length: 999999999\r\n\r\n");
    assert(strncmp(too_big, "HTTP/1.1 413", 12) == 0);
    free(too_big);

    trama_web_server_stop(server);
    trama_web_app_destroy(app);
}

int main(void) {
    char error[256];
    assert(trama_theme_load(NULL, error, sizeof(error)));
    test_sessions_and_events();
    test_session_limit();
    test_bad_documents();
    test_http();
    puts("web tests passed");
    return 0;
}
