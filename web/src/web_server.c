// Servidor HTTP/1.1 de TramaWeb: un hilo por conexión, sin keep-alive.
//
// Rutas:
//   GET  /                     la página (crea la sesión: cookie trama_session)
//   GET  /_trama/client.js|css el cliente
//   GET  /_trama/file/RUTA     imágenes, videos y fuentes de la carpeta del documento
//   POST /_trama/event         un evento; responde con el HTML nuevo

#include "trama_web.h"

#include "theme.h"
#include "web_client.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

enum {
    MAX_HEADER_BYTES = 16 * 1024,
    MAX_BODY_BYTES = 64 * 1024,
    MAX_CONNECTIONS = 128,
    IO_TIMEOUT_SECONDS = 15
};

struct TramaWebServer {
    TramaWebApp *app;
    int listener;
    uint16_t port;
    bool log_requests;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t idle;
    unsigned active;
    bool stopping;
};

typedef struct {
    char method[8];
    char path[2048];
    char cookie_session[TRAMA_WEB_TOKEN_LENGTH + 1];
    unsigned cookie_width;
    bool has_trama_header;
    bool has_range;
    long long range_start;
    long long range_end;   // -1 = hasta el final
    size_t content_length;
    char *body;
} Request;

typedef struct {
    TramaWebServer *server;
    int socket;
} Connection;

// ---------------------------------------------------------------------------
// E/S
// ---------------------------------------------------------------------------

static bool send_all(int socket, const char *data, size_t length) {
    while (length > 0) {
        ssize_t sent = send(socket, data, length, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        if (sent <= 0) {
            return false;
        }
        data += sent;
        length -= (size_t)sent;
    }
    return true;
}

static const char *status_text(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 410: return "Gone";
        case 413: return "Payload Too Large";
        case 416: return "Range Not Satisfiable";
        case 422: return "Unprocessable Content";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

// Cabeceras comunes. `extra` termina cada línea en \r\n (o es NULL).
static bool send_head(int socket, int status, const char *content_type, long long length,
                      const char *extra) {
    WebBuffer head = { 0 };
    web_buffer_printf(&head, "HTTP/1.1 %d %s\r\n", status, status_text(status));
    if (content_type) {
        web_buffer_printf(&head, "Content-Type: %s\r\n", content_type);
    }
    web_buffer_printf(&head, "Content-Length: %lld\r\n", length);
    web_buffer_puts(&head,
        "Connection: close\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: same-origin\r\n"
        "X-Frame-Options: DENY\r\n");
    if (extra) {
        web_buffer_puts(&head, extra);
    }
    web_buffer_puts(&head, "\r\n");
    bool ok = !head.failed && send_all(socket, head.data, head.length);
    web_buffer_free(&head);
    return ok;
}

static void send_text(int socket, int status, const char *text) {
    size_t length = strlen(text);
    if (send_head(socket, status, "text/plain; charset=utf-8", (long long)length,
                  "Cache-Control: no-store\r\n")) {
        send_all(socket, text, length);
    }
}

// ---------------------------------------------------------------------------
// Petición
// ---------------------------------------------------------------------------

static const char *find_header_end(const char *data, size_t length) {
    for (size_t i = 3; i < length; i++) {
        if (data[i - 3] == '\r' && data[i - 2] == '\n' && data[i - 1] == '\r' && data[i] == '\n') {
            return data + i + 1;
        }
    }
    return NULL;
}

static void parse_cookies(Request *request, const char *value) {
    const char *cursor = value;
    while (*cursor) {
        while (*cursor == ' ' || *cursor == ';') cursor++;
        const char *equals = strchr(cursor, '=');
        if (!equals) break;
        const char *end = strchr(equals, ';');
        size_t name_length = (size_t)(equals - cursor);
        size_t value_length = end ? (size_t)(end - equals - 1) : strlen(equals + 1);
        if (name_length == 13 && strncmp(cursor, "trama_session", 13) == 0 &&
            value_length == TRAMA_WEB_TOKEN_LENGTH) {
            memcpy(request->cookie_session, equals + 1, TRAMA_WEB_TOKEN_LENGTH);
            request->cookie_session[TRAMA_WEB_TOKEN_LENGTH] = '\0';
        } else if (name_length == 7 && strncmp(cursor, "trama_w", 7) == 0) {
            unsigned long width = strtoul(equals + 1, NULL, 10);
            request->cookie_width = width > 16384 ? 16384 : (unsigned)width;
        }
        if (!end) break;
        cursor = end + 1;
    }
}

static void parse_range(Request *request, const char *value) {
    // Solo un rango: bytes=INICIO-[FIN]
    long long start = 0;
    long long end = -1;
    if (strncmp(value, "bytes=", 6) != 0 || strchr(value, ',')) {
        return;
    }
    const char *cursor = value + 6;
    char *after = NULL;
    if (*cursor == '-') {
        return; // sufijos (bytes=-N) no hacen falta para <video>
    }
    start = strtoll(cursor, &after, 10);
    if (after == cursor || *after != '-' || start < 0) {
        return;
    }
    cursor = after + 1;
    if (*cursor) {
        end = strtoll(cursor, &after, 10);
        if (after == cursor || *after != '\0' || end < start) {
            return;
        }
    }
    request->has_range = true;
    request->range_start = start;
    request->range_end = end;
}

// Lee la petición entera. Devuelve el código de error HTTP o 0.
static int read_request(int socket, Request *request, char *buffer, size_t capacity) {
    size_t length = 0;
    const char *body_start = NULL;
    while (!body_start) {
        // Un byte reservado para el '\0': las cabeceras se leen como texto.
        if (length + 1 >= capacity) {
            return 413;
        }
        ssize_t got = recv(socket, buffer + length, capacity - 1 - length, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return -1;
        length += (size_t)got;
        buffer[length] = '\0';
        body_start = find_header_end(buffer, length);
    }
    size_t header_length = (size_t)(body_start - buffer);

    // Línea de petición.
    char *line_end = memchr(buffer, '\r', header_length);
    if (!line_end) return 400;
    *line_end = '\0';
    char target[sizeof(request->path)];
    char version[16];
    if (sscanf(buffer, "%7s %2047s %15s", request->method, target, version) != 3 ||
        strncmp(version, "HTTP/1.", 7) != 0 || target[0] != '/') {
        return 400;
    }
    char *query = strchr(target, '?');
    if (query) *query = '\0';
    snprintf(request->path, sizeof(request->path), "%s", target);

    // Cabeceras.
    char *cursor = line_end + 2;
    while (cursor < buffer + header_length - 2) {
        char *end = strstr(cursor, "\r\n");
        if (!end) break;
        *end = '\0';
        char *colon = strchr(cursor, ':');
        if (colon) {
            *colon = '\0';
            char *value = colon + 1;
            while (*value == ' ' || *value == '\t') value++;
            if (strcasecmp(cursor, "Content-Length") == 0) {
                char *after = NULL;
                unsigned long long parsed = strtoull(value, &after, 10);
                if (after == value || *after != '\0') return 400;
                if (parsed > MAX_BODY_BYTES) return 413;
                request->content_length = (size_t)parsed;
            } else if (strcasecmp(cursor, "Cookie") == 0) {
                parse_cookies(request, value);
            } else if (strcasecmp(cursor, "X-Trama") == 0) {
                request->has_trama_header = strcmp(value, "1") == 0;
            } else if (strcasecmp(cursor, "Range") == 0) {
                parse_range(request, value);
            } else if (strcasecmp(cursor, "Transfer-Encoding") == 0) {
                return 400; // sin chunked: los clientes de Trama mandan Content-Length
            }
        }
        cursor = end + 2;
    }

    // Cuerpo.
    if (request->content_length > 0) {
        request->body = malloc(request->content_length + 1);
        if (!request->body) return 500;
        size_t have = length - header_length;
        if (have > request->content_length) have = request->content_length;
        memcpy(request->body, body_start, have);
        while (have < request->content_length) {
            ssize_t got = recv(socket, request->body + have, request->content_length - have, 0);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return -1;
            have += (size_t)got;
        }
        request->body[request->content_length] = '\0';
    }
    return 0;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Decodifica %XX (y '+' como espacio si `form`). false si hay bytes nulos.
static bool url_decode(char *text, bool form) {
    char *out = text;
    for (char *in = text; *in; in++) {
        if (*in == '%' && hex_value(in[1]) >= 0 && hex_value(in[2]) >= 0) {
            char c = (char)(hex_value(in[1]) * 16 + hex_value(in[2]));
            if (c == '\0') return false;
            *out++ = c;
            in += 2;
        } else if (*in == '+' && form) {
            *out++ = ' ';
        } else {
            *out++ = *in;
        }
    }
    *out = '\0';
    return true;
}

// Busca `name` en un cuerpo x-www-form-urlencoded (ya copiado: se modifica).
static const char *form_value(char *body, const char *name) {
    size_t name_length = strlen(name);
    char *cursor = body;
    while (cursor && *cursor) {
        char *next = strchr(cursor, '&');
        if (next) *next = '\0';
        if (strncmp(cursor, name, name_length) == 0 && cursor[name_length] == '=') {
            char *value = cursor + name_length + 1;
            return url_decode(value, true) ? value : NULL;
        }
        if (next) *next = '&';
        cursor = next ? next + 1 : NULL;
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// Rutas
// ---------------------------------------------------------------------------

static void cookie_header(WebBuffer *headers, const char *token) {
    if (token && token[0]) {
        web_buffer_printf(headers,
            "Set-Cookie: trama_session=%s; Path=/; HttpOnly; SameSite=Strict\r\n", token);
    }
}

static int serve_page(TramaWebServer *server, int socket, const Request *request) {
    WebBuffer content = { 0 };
    char new_token[TRAMA_WEB_TOKEN_LENGTH + 1];
    char error[512] = { 0 };
    uint64_t version = 0;
    unsigned width = request->cookie_width ? request->cookie_width : 1280;
    TramaWebStatus status = trama_web_render_page(
        server->app,
        request->cookie_session[0] ? request->cookie_session : NULL,
        new_token,
        width,
        &content,
        &version,
        error,
        sizeof(error)
    );
    if (status != TRAMA_WEB_OK) {
        web_buffer_free(&content);
        send_text(socket, 500, error[0] ? error : "could not render the page");
        return 500;
    }
    const TramaTheme *theme = trama_theme_get();
    WebBuffer page = { 0 };
    web_buffer_puts(&page, "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
                           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
    web_buffer_escape_html(&page, trama_web_app_title(server->app));
    web_buffer_printf(&page,
        "</title><link rel=\"stylesheet\" href=\"/_trama/client.css\"></head>"
        "<body style=\"background:rgba(%d,%d,%d,%.3g);color:rgba(%d,%d,%d,%.3g)\">"
        "<div id=\"trama-root\" data-r=\"%llu\" data-w=\"%u\">",
        (int)theme->canvas.r, (int)theme->canvas.g, (int)theme->canvas.b, theme->canvas.a / 255.0f,
        (int)theme->text.r, (int)theme->text.g, (int)theme->text.b, theme->text.a / 255.0f,
        (unsigned long long)version, width);
    web_buffer_append(&page, content.data ? content.data : "", content.length);
    web_buffer_puts(&page, "</div><script src=\"/_trama/client.js\"></script></body></html>\n");
    web_buffer_free(&content);

    WebBuffer headers = { 0 };
    web_buffer_puts(&headers,
        "Cache-Control: no-store\r\n"
        "Content-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; "
        "img-src 'self' data:; media-src 'self'; script-src 'self'; frame-ancestors 'none'\r\n");
    cookie_header(&headers, new_token);
    int code = 500;
    if (!page.failed && !headers.failed) {
        if (send_head(socket, 200, "text/html; charset=utf-8", (long long)page.length, headers.data)) {
            send_all(socket, page.data, page.length);
        }
        code = 200;
    } else {
        send_text(socket, 500, "out of memory");
    }
    web_buffer_free(&page);
    web_buffer_free(&headers);
    return code;
}

static int parse_nodes(const char *text, long *nodes, size_t capacity, size_t *count) {
    *count = 0;
    if (!text || !*text) {
        return 0;
    }
    const char *cursor = text;
    while (*cursor) {
        if (*count == capacity) return -1;
        char *end = NULL;
        long value = strtol(cursor, &end, 10);
        if (end == cursor || value < 0) return -1;
        nodes[(*count)++] = value;
        if (*end == ',') end++;
        else if (*end != '\0') return -1;
        cursor = end;
    }
    return 0;
}

static int serve_event(TramaWebServer *server, int socket, Request *request) {
    // La cabecera X-Trama obliga a los navegadores a una comprobación CORS:
    // otra web no puede mandar eventos con la cookie del visitante.
    if (!request->has_trama_header) {
        send_text(socket, 403, "missing X-Trama header");
        return 403;
    }
    if (!request->body) {
        send_text(socket, 400, "missing event");
        return 400;
    }
    // form_value modifica el texto: una copia por campo.
    char *copies[5] = { 0 };
    const char *names[5] = { "e", "n", "v", "r", "w" };
    const char *values[5] = { 0 };
    for (int i = 0; i < 5; i++) {
        copies[i] = strdup(request->body);
        values[i] = copies[i] ? form_value(copies[i], names[i]) : NULL;
    }
    long nodes[TRAMA_WEB_MAX_EVENT_NODES];
    TramaWebEvent event = {
        .name = values[0],
        .nodes = nodes,
        .value = values[2],
        .render_version = values[3] ? strtoull(values[3], NULL, 10) : 0,
        .viewport_width = values[4] ? (unsigned)strtoul(values[4], NULL, 10) : 0
    };
    int code;
    if (!event.name || parse_nodes(values[1], nodes, TRAMA_WEB_MAX_EVENT_NODES, &event.node_count) != 0) {
        send_text(socket, 400, "invalid event");
        code = 400;
    } else {
        WebBuffer html = { 0 };
        char error[512] = { 0 };
        uint64_t version = 0;
        TramaWebStatus status = trama_web_handle_event(
            server->app,
            request->cookie_session,
            &event,
            &html,
            &version,
            error,
            sizeof(error)
        );
        switch (status) {
            case TRAMA_WEB_OK: {
                char extra[96];
                snprintf(extra, sizeof(extra), "Cache-Control: no-store\r\nX-Trama-Render: %llu\r\n",
                         (unsigned long long)version);
                if (send_head(socket, 200, "text/html; charset=utf-8", (long long)html.length, extra)) {
                    send_all(socket, html.data ? html.data : "", html.length);
                }
                code = 200;
                break;
            }
            case TRAMA_WEB_NO_SESSION: code = 410; send_text(socket, code, error); break;
            case TRAMA_WEB_BAD_REQUEST: code = 400; send_text(socket, code, error); break;
            case TRAMA_WEB_ACTION_FAILED: code = 422; send_text(socket, code, error); break;
            default: code = 500; send_text(socket, code, error[0] ? error : "server error"); break;
        }
        web_buffer_free(&html);
    }
    for (int i = 0; i < 5; i++) {
        free(copies[i]);
    }
    return code;
}

static const char *static_content_type(const char *path) {
    static const struct { const char *extension; const char *type; } types[] = {
        { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" },
        { ".webp", "image/webp" }, { ".svg", "image/svg+xml" }, { ".gif", "image/gif" },
        { ".ico", "image/x-icon" }, { ".mp4", "video/mp4" }, { ".m4v", "video/mp4" },
        { ".mov", "video/quicktime" }, { ".webm", "video/webm" }, { ".mkv", "video/x-matroska" },
        { ".ogv", "video/ogg" }, { ".avi", "video/x-msvideo" }, { ".mp3", "audio/mpeg" },
        { ".ogg", "audio/ogg" }, { ".opus", "audio/ogg" }, { ".wav", "audio/wav" },
        { ".m4a", "audio/mp4" }, { ".ttf", "font/ttf" }, { ".otf", "font/otf" },
        { ".woff", "font/woff" }, { ".woff2", "font/woff2" }
    };
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/')) {
        return NULL;
    }
    char extension[8] = { 0 };
    size_t length = strlen(dot);
    if (length >= sizeof(extension)) {
        return NULL;
    }
    for (size_t i = 0; i < length; i++) {
        extension[i] = (char)tolower((unsigned char)dot[i]);
    }
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        if (strcmp(extension, types[i].extension) == 0) {
            return types[i].type;
        }
    }
    return NULL;
}

// Solo archivos multimedia de dentro de la carpeta del documento (nunca el
// .trama ni nada fuera de ella, aunque haya enlaces simbólicos).
static int serve_file(TramaWebServer *server, int socket, const Request *request, bool head_only) {
    char relative[sizeof(request->path)];
    snprintf(relative, sizeof(relative), "%s", request->path + strlen("/_trama/file/"));
    if (!url_decode(relative, false) || !relative[0] || relative[0] == '/' ||
        strstr(relative, "..") || strchr(relative, '\\')) {
        send_text(socket, 404, "not found");
        return 404;
    }
    const char *type = static_content_type(relative);
    const char *root = trama_web_app_root(server->app);
    char joined[PATH_MAX];
    char resolved[PATH_MAX];
    size_t root_length = strlen(root);
    bool root_is_slash = strcmp(root, "/") == 0;
    if (!type ||
        snprintf(joined, sizeof(joined), "%s/%s", root_is_slash ? "" : root, relative) >= (int)sizeof(joined) ||
        !realpath(joined, resolved) ||
        (!root_is_slash && (strncmp(resolved, root, root_length) != 0 || resolved[root_length] != '/'))) {
        send_text(socket, 404, "not found");
        return 404;
    }
    int file = open(resolved, O_RDONLY | O_CLOEXEC);
    struct stat info;
    if (file < 0 || fstat(file, &info) != 0 || !S_ISREG(info.st_mode)) {
        if (file >= 0) close(file);
        send_text(socket, 404, "not found");
        return 404;
    }
    long long size = (long long)info.st_size;
    long long start = 0;
    long long end = size - 1;
    int status = 200;
    if (request->has_range) {
        if (request->range_start >= size) {
            close(file);
            char extra[64];
            snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", size);
            send_head(socket, 416, NULL, 0, extra);
            return 416;
        }
        start = request->range_start;
        end = request->range_end < 0 || request->range_end >= size ? size - 1 : request->range_end;
        status = 206;
    }
    char extra[256];
    int written = snprintf(extra, sizeof(extra),
        "Accept-Ranges: bytes\r\nCache-Control: no-cache\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; sandbox\r\n");
    if (status == 206) {
        snprintf(extra + written, sizeof(extra) - (size_t)written,
                 "Content-Range: bytes %lld-%lld/%lld\r\n", start, end, size);
    }
    long long length = size == 0 ? 0 : end - start + 1;
    if (send_head(socket, status, type, length, extra) && !head_only && length > 0 &&
        lseek(file, (off_t)start, SEEK_SET) == (off_t)start) {
        char chunk[64 * 1024];
        long long remaining = length;
        while (remaining > 0) {
            ssize_t got = read(file, chunk, remaining < (long long)sizeof(chunk) ? (size_t)remaining : sizeof(chunk));
            if (got <= 0 || !send_all(socket, chunk, (size_t)got)) {
                break;
            }
            remaining -= got;
        }
    }
    close(file);
    return status;
}

static int route(TramaWebServer *server, int socket, Request *request) {
    bool get = strcmp(request->method, "GET") == 0;
    bool head = strcmp(request->method, "HEAD") == 0;
    bool post = strcmp(request->method, "POST") == 0;
    const char *path = request->path;
    if (strcmp(path, "/_trama/event") == 0) {
        if (!post) {
            send_text(socket, 405, "use POST");
            return 405;
        }
        return serve_event(server, socket, request);
    }
    if (!get && !head) {
        send_text(socket, 405, "method not allowed");
        return 405;
    }
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        return serve_page(server, socket, request);
    }
    if (strcmp(path, "/_trama/client.js") == 0 || strcmp(path, "/_trama/client.css") == 0) {
        bool js = strcmp(path, "/_trama/client.js") == 0;
        const char *body = js ? trama_web_client_js : trama_web_client_css;
        size_t length = strlen(body);
        if (send_head(socket, 200, js ? "text/javascript; charset=utf-8" : "text/css; charset=utf-8",
                      (long long)length, "Cache-Control: no-cache\r\n") && !head) {
            send_all(socket, body, length);
        }
        return 200;
    }
    if (strncmp(path, "/_trama/file/", strlen("/_trama/file/")) == 0) {
        return serve_file(server, socket, request, head);
    }
    send_text(socket, 404, "not found");
    return 404;
}

static void *connection_thread(void *argument) {
    Connection *connection = argument;
    TramaWebServer *server = connection->server;
    int socket = connection->socket;
    free(connection);

    struct timeval timeout = { IO_TIMEOUT_SECONDS, 0 };
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    char *buffer = malloc(MAX_HEADER_BYTES);
    Request request = { .range_end = -1 };
    int code = buffer ? read_request(socket, &request, buffer, MAX_HEADER_BYTES) : 500;
    if (code > 0) {
        send_text(socket, code, status_text(code));
    } else if (code == 0) {
        code = route(server, socket, &request);
        if (server->log_requests) {
            fprintf(stderr, "%s %s %d\n", request.method, request.path, code);
        }
    }
    free(request.body);
    free(buffer);
    shutdown(socket, SHUT_WR);
    close(socket);

    pthread_mutex_lock(&server->lock);
    server->active--;
    pthread_cond_broadcast(&server->idle);
    pthread_mutex_unlock(&server->lock);
    return NULL;
}

static void *accept_thread(void *argument) {
    TramaWebServer *server = argument;
    for (;;) {
        pthread_mutex_lock(&server->lock);
        bool stopping = server->stopping;
        pthread_mutex_unlock(&server->lock);
        if (stopping) {
            break;
        }
        struct pollfd poller = { .fd = server->listener, .events = POLLIN };
        if (poll(&poller, 1, 200) <= 0) {
            continue;
        }
        int socket = accept(server->listener, NULL, NULL);
        if (socket < 0) {
            continue;
        }
        fcntl(socket, F_SETFD, FD_CLOEXEC);
        pthread_mutex_lock(&server->lock);
        bool full = server->active >= MAX_CONNECTIONS;
        if (!full) {
            server->active++;
        }
        pthread_mutex_unlock(&server->lock);
        if (full) {
            send_text(socket, 503, "too many connections");
            close(socket);
            continue;
        }
        Connection *connection = malloc(sizeof(*connection));
        pthread_t thread;
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        if (connection) {
            connection->server = server;
            connection->socket = socket;
        }
        if (!connection || pthread_create(&thread, &attributes, connection_thread, connection) != 0) {
            free(connection);
            close(socket);
            pthread_mutex_lock(&server->lock);
            server->active--;
            pthread_cond_broadcast(&server->idle);
            pthread_mutex_unlock(&server->lock);
        }
        pthread_attr_destroy(&attributes);
    }
    return NULL;
}

TramaWebServer *trama_web_server_start(
    TramaWebApp *app,
    const TramaWebServerOptions *options,
    char *error,
    size_t error_size
) {
    const char *host = options && options->host ? options->host : "127.0.0.1";
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", options ? options->port : 0);
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_flags = AI_PASSIVE };
    struct addrinfo *addresses = NULL;
    int result = getaddrinfo(host, port_text, &hints, &addresses);
    if (result != 0) {
        snprintf(error, error_size, "invalid address %s: %s", host, gai_strerror(result));
        return NULL;
    }
    int listener = -1;
    int last_error = 0;
    for (struct addrinfo *address = addresses; address; address = address->ai_next) {
        listener = socket(address->ai_family, address->ai_socktype | SOCK_CLOEXEC, address->ai_protocol);
        if (listener < 0) {
            last_error = errno;
            continue;
        }
        int yes = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(listener, address->ai_addr, address->ai_addrlen) == 0 && listen(listener, 64) == 0) {
            break;
        }
        last_error = errno;
        close(listener);
        listener = -1;
    }
    freeaddrinfo(addresses);
    if (listener < 0) {
        snprintf(error, error_size, "could not listen on %s:%s: %s", host, port_text, strerror(last_error));
        return NULL;
    }

    TramaWebServer *server = calloc(1, sizeof(*server));
    if (!server) {
        close(listener);
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    server->app = app;
    server->listener = listener;
    server->log_requests = options && options->log_requests;
    pthread_mutex_init(&server->lock, NULL);
    pthread_cond_init(&server->idle, NULL);

    struct sockaddr_storage bound;
    socklen_t bound_length = sizeof(bound);
    if (getsockname(listener, (struct sockaddr *)&bound, &bound_length) == 0) {
        server->port = ntohs(bound.ss_family == AF_INET6
            ? ((struct sockaddr_in6 *)&bound)->sin6_port
            : ((struct sockaddr_in *)&bound)->sin_port);
    }
    if (pthread_create(&server->thread, NULL, accept_thread, server) != 0) {
        snprintf(error, error_size, "could not start the server thread");
        close(listener);
        pthread_cond_destroy(&server->idle);
        pthread_mutex_destroy(&server->lock);
        free(server);
        return NULL;
    }
    return server;
}

uint16_t trama_web_server_port(const TramaWebServer *server) {
    return server->port;
}

void trama_web_server_stop(TramaWebServer *server) {
    if (!server) {
        return;
    }
    pthread_mutex_lock(&server->lock);
    server->stopping = true;
    pthread_mutex_unlock(&server->lock);
    pthread_join(server->thread, NULL);
    close(server->listener);
    pthread_mutex_lock(&server->lock);
    while (server->active > 0) {
        pthread_cond_wait(&server->idle, &server->lock);
    }
    pthread_mutex_unlock(&server->lock);
    pthread_cond_destroy(&server->idle);
    pthread_mutex_destroy(&server->lock);
    free(server);
}
