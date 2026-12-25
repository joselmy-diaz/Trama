// Backend sin ventana (ver backend.h): los fotogramas van por un socket ya
// abierto y por él llega la entrada. Quien está al otro lado los enseña donde
// quiera (kintsugi-web.js de KintsugiWed, en una página del navegador). Se
// elige con TRAMA_REMOTE_FD=N, el socket (AF_UNIX, SOCK_STREAM) que dejó
// abierto quien lanzó el programa: no se escucha en ningún sitio.
//
// Mensajes, en los dos sentidos: uint32 longitud (de lo que sigue), un byte de
// tipo y los datos; los números, int32 en el orden de la máquina (es local).
//   salen:   H versión                     al abrir
//            T título
//            F ancho alto x y w h + RGBA   lo que cambió, en píxeles; hasta que
//                                          no llega A no se manda otro
//            C cursor (TramaCursor)        P texto copiado
//   entran:  S ancho alto escala×1000      A (fotograma visto)    Q (cerrar)
//            M x y   D x y botón   U x y botón   W dx×1000 dy×1000
//            K pulsada modificadores nombre      (1 mayúsculas, 2 ctrl, 4 alt, 8 repetida)
//            X texto escrito               V texto del portapapeles
// El tamaño lo manda el otro lado: el del programa se ignora.
#include "backend.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PROTOCOL_VERSION 1
#define MAX_MESSAGE (4u << 20)     // de entrada: lo que se pega
#define MAX_PIXELS 8192            // de lado
#define QUEUE_SIZE 512
#define FRAME_SECONDS (1.0 / 60.0)
#define SIZE_WAIT_MS 5000          // el primer tamaño, al abrir
#define SEND_WAIT_MS 15000         // si nadie lee en este tiempo, se cierra

typedef struct {
    TramaInput input;
    bool move;                     // solo mueve el puntero: no es un evento
    int x, y;                      // el puntero desde este momento
} QueuedInput;

typedef struct {
    TramaBackend base;
    int fd;
    bool lost;                     // el otro lado se fue
    int width, height;
    float scale;
    TramaPointerState pointer;
    unsigned char *in;             // lo recibido que aún no es un mensaje entero
    size_t in_length, in_capacity;
    QueuedInput queue[QUEUE_SIZE];
    size_t queue_head, queue_count;
    bool frame_done, pressed_now, key_now, quit_now;   // lo que ya se dio en este fotograma
    bool waiting;                  // hay un fotograma sin su A
    TramaRegion dirty;             // lo cambiado desde el último que se mandó
    int sent_width, sent_height;
    double presented;
    unsigned char *out;
    size_t out_capacity;
    char *clipboard;
    char error[128];
} Remote;

// El socket del proceso: si el programa abre otra ventana al cerrar una, sigue por él.
static int remote_fd = -1;

static Remote *remote_of(TramaBackend *backend) { return (Remote *)backend; }

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool empty_region(TramaRegion r) { return r.width <= 0 || r.height <= 0; }

static TramaRegion join(TramaRegion a, TramaRegion b) {
    if (empty_region(a)) return b;
    if (empty_region(b)) return a;
    int right = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    int bottom = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    TramaRegion r = { .x = a.x < b.x ? a.x : b.x, .y = a.y < b.y ? a.y : b.y };
    r.width = right - r.x;
    r.height = bottom - r.y;
    return r;
}

// ---------------------------------------------------------------- mandar

static bool send_all(Remote *r, const void *data, size_t length) {
    const unsigned char *at = data;
    while (length > 0 && !r->lost) {
        ssize_t n = send(r->fd, at, length, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            at += n;
            length -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = { .fd = r->fd, .events = POLLOUT };
            if (poll(&p, 1, SEND_WAIT_MS) == 0) r->lost = true;
        } else {
            r->lost = true;
        }
    }
    return !r->lost;
}

// `head` y `body` son un solo mensaje.
static bool send_message(Remote *r, char type, const void *head, size_t head_length, const void *body, size_t body_length) {
    unsigned char start[5];
    uint32_t length = (uint32_t)(1 + head_length + body_length);
    memcpy(start, &length, 4);
    start[4] = (unsigned char)type;
    return send_all(r, start, sizeof start) && send_all(r, head, head_length) && send_all(r, body, body_length);
}

static bool send_text(Remote *r, char type, const char *text) {
    return send_message(r, type, NULL, 0, text, strlen(text));
}

// ---------------------------------------------------------------- recibir

static void queue_input(Remote *r, QueuedInput item) {
    if (item.move && r->queue_count > 0) {   // dos movimientos seguidos: el último
        QueuedInput *last = &r->queue[(r->queue_head + r->queue_count - 1) % QUEUE_SIZE];
        if (last->move) {
            *last = item;
            return;
        }
    }
    if (r->queue_count == QUEUE_SIZE) return;   // el programa no lee: se pierde lo nuevo
    r->queue[(r->queue_head + r->queue_count++) % QUEUE_SIZE] = item;
}

static void queue_event(Remote *r, TramaInput input) { queue_input(r, (QueuedInput){ .input = input }); }

static TramaKey key_named(const char *name) {
    static const struct { const char *name; TramaKey key; } keys[] = {
        { "Backspace", TRAMA_KEY_BACKSPACE }, { "Delete", TRAMA_KEY_DELETE }, { "Left", TRAMA_KEY_LEFT },
        { "Right", TRAMA_KEY_RIGHT }, { "Home", TRAMA_KEY_HOME }, { "End", TRAMA_KEY_END }, { "Up", TRAMA_KEY_UP },
        { "Down", TRAMA_KEY_DOWN }, { "Return", TRAMA_KEY_ENTER }, { "Tab", TRAMA_KEY_TAB },
        { "Escape", TRAMA_KEY_ESCAPE }, { "F3", TRAMA_KEY_F3 }, { "A", TRAMA_KEY_A }, { "C", TRAMA_KEY_C },
        { "Q", TRAMA_KEY_Q }, { "V", TRAMA_KEY_V }, { "X", TRAMA_KEY_X },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (strcmp(name, keys[i].name) == 0) return keys[i].key;
    }
    return TRAMA_KEY_OTHER;
}

static void copy_text(char *to, size_t size, const unsigned char *from, size_t length) {
    size_t n = length < size - 1 ? length : size - 1;
    while (n < length && n > 0 && (from[n] & 0xC0) == 0x80) n--;   // sin partir un carácter
    memcpy(to, from, n);
    to[n] = '\0';
}

static void set_size(Remote *r, int32_t width, int32_t height, int32_t scale) {
    if (width < 1 || height < 1 || scale < 500 || scale > 4000) return;
    float s = (float)scale / 1000.0f;
    int most = (int)(MAX_PIXELS / s);
    r->width = width < most ? width : most;
    r->height = height < most ? height : most;
    r->scale = s;
    queue_event(r, (TramaInput){ .type = TRAMA_INPUT_RESIZED });
}

static void on_message(Remote *r, char type, const unsigned char *data, size_t length) {
    int32_t n[3] = { 0 };
    memcpy(n, data, length < sizeof n ? length : sizeof n);
    size_t numbers = length / sizeof(int32_t);
    switch (type) {
        case 'S': if (numbers >= 3) set_size(r, n[0], n[1], n[2]); break;
        case 'A': r->waiting = false; break;
        case 'Q': queue_event(r, (TramaInput){ .type = TRAMA_INPUT_QUIT }); break;
        case 'M': if (numbers >= 2) queue_input(r, (QueuedInput){ .move = true, .x = n[0], .y = n[1] }); break;
        case 'D':
        case 'U':
            if (numbers < 3 || n[2] < TRAMA_BUTTON_LEFT || n[2] > TRAMA_BUTTON_FORWARD) break;
            queue_event(r, (TramaInput){ .type = type == 'D' ? TRAMA_INPUT_BUTTON_DOWN : TRAMA_INPUT_BUTTON_UP,
                                         .x = n[0], .y = n[1], .button = (TramaButton)n[2] });
            break;
        case 'W':
            if (numbers >= 2) {
                queue_event(r, (TramaInput){ .type = TRAMA_INPUT_WHEEL, .dx = (float)n[0] / 1000.0f,
                                             .dy = (float)n[1] / 1000.0f, .add = true });
            }
            break;
        case 'K': {
            if (numbers < 2) break;
            TramaInput key = { .type = n[0] ? TRAMA_INPUT_KEY_DOWN : TRAMA_INPUT_KEY_UP,
                               .shift = (n[1] & 1) != 0, .ctrl = (n[1] & 2) != 0, .alt = (n[1] & 4) != 0,
                               .repeat = (n[1] & 8) != 0 };
            copy_text(key.name, sizeof key.name, data + 8, length - 8);
            key.key = key_named(key.name);
            queue_event(r, key);
            break;
        }
        case 'X': {
            TramaInput text = { .type = TRAMA_INPUT_TEXT };
            copy_text(text.text, sizeof text.text, data, length);
            if (text.text[0]) queue_event(r, text);
            break;
        }
        case 'V': {
            char *text = malloc(length + 1);
            if (!text) break;
            memcpy(text, data, length);
            text[length] = '\0';
            free(r->clipboard);
            r->clipboard = text;
            break;
        }
        default: break;   // de una versión más nueva
    }
}

// Lee lo que haya, sin esperar.
static void receive(Remote *r) {
    while (!r->lost) {
        if (r->in_capacity - r->in_length < 4096) {
            size_t capacity = r->in_capacity ? r->in_capacity * 2 : 16384;
            unsigned char *grown = realloc(r->in, capacity);
            if (!grown) {
                r->lost = true;
                return;
            }
            r->in = grown;
            r->in_capacity = capacity;
        }
        ssize_t n = recv(r->fd, r->in + r->in_length, r->in_capacity - r->in_length, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n <= 0) {
            r->lost = true;
            return;
        }
        r->in_length += (size_t)n;
        size_t at = 0;
        while (r->in_length - at >= 5) {
            uint32_t length;
            memcpy(&length, r->in + at, 4);
            if (length < 1 || length > MAX_MESSAGE) {
                r->lost = true;
                return;
            }
            if (r->in_length - at - 4 < length) break;
            on_message(r, (char)r->in[at + 4], r->in + at + 5, length - 1);
            at += 4 + (size_t)length;
        }
        if (at > 0) {
            memmove(r->in, r->in + at, r->in_length - at);
            r->in_length -= at;
        }
    }
}

// ---------------------------------------------------------------- operaciones

static bool remote_next_input(TramaBackend *backend, TramaInput *input) {
    Remote *r = remote_of(backend);
    if (r->frame_done) {
        r->frame_done = r->pressed_now = r->key_now = r->quit_now = false;
        receive(r);
    }
    while (r->queue_count > 0) {
        const QueuedInput *next = &r->queue[r->queue_head];
        TramaInputType type = next->input.type;
        bool key = !next->move && (type == TRAMA_INPUT_KEY_DOWN || type == TRAMA_INPUT_KEY_UP);
        // La interfaz ve una tecla por fotograma, y un clic, pulsado al menos
        // uno: por la red llegan juntos, así que lo demás espera al siguiente.
        if ((key && r->key_now) || (!next->move && type == TRAMA_INPUT_BUTTON_UP && r->pressed_now)) break;
        QueuedInput item = *next;
        r->queue_head = (r->queue_head + 1) % QUEUE_SIZE;
        r->queue_count--;
        if (item.move) {
            r->pointer.x = item.x;
            r->pointer.y = item.y;
            continue;
        }
        if (type == TRAMA_INPUT_BUTTON_DOWN || type == TRAMA_INPUT_BUTTON_UP) {
            r->pointer.x = item.input.x;
            r->pointer.y = item.input.y;
            if (item.input.button == TRAMA_BUTTON_LEFT) r->pointer.left_down = type == TRAMA_INPUT_BUTTON_DOWN;
            if (type == TRAMA_INPUT_BUTTON_DOWN) r->pressed_now = true;
        }
        if (key) r->key_now = true;
        *input = item.input;
        return true;
    }
    if (r->lost && !r->quit_now) {   // se cerró la página: se cierra la ventana
        r->quit_now = true;
        *input = (TramaInput){ .type = TRAMA_INPUT_QUIT };
        return true;
    }
    r->frame_done = true;
    return false;
}

static void remote_pointer(TramaBackend *backend, TramaPointerState *state) { *state = remote_of(backend)->pointer; }

static void remote_size(TramaBackend *backend, int *width, int *height, float *scale) {
    const Remote *r = remote_of(backend);
    *width = r->width;
    *height = r->height;
    *scale = r->scale;
}

static void remote_geometry(TramaBackend *backend, TramaFrameInfo *info) {
    const Remote *r = remote_of(backend);
    info->x = info->y = info->screen_x = info->screen_y = 0;
    info->screen_width = r->width;
    info->screen_height = r->height;
}

static bool remote_present(TramaBackend *backend, const uint32_t *pixels, int pixel_width, int pixel_height,
                           const TramaRegion *changed) {
    Remote *r = remote_of(backend);
    TramaRegion all = { .x = 0, .y = 0, .width = pixel_width, .height = pixel_height };
    if (!changed || pixel_width != r->sent_width || pixel_height != r->sent_height) r->dirty = all;
    else r->dirty = join(r->dirty, *changed);
    if (!changed || !empty_region(*changed)) {   // sin monitor que marque el paso
        double left = r->presented + FRAME_SECONDS - now_seconds();
        if (left > 0.0 && left <= FRAME_SECONDS) {
            struct timespec ts = { .tv_nsec = (long)(left * 1e9) };
            nanosleep(&ts, NULL);
        }
        r->presented = now_seconds();
    }
    if (r->waiting) receive(r);
    if (r->waiting || r->lost || empty_region(r->dirty) || !pixels) return true;

    TramaRegion d = r->dirty;
    if (d.x < 0) { d.width += d.x; d.x = 0; }
    if (d.y < 0) { d.height += d.y; d.y = 0; }
    if (d.width > pixel_width - d.x) d.width = pixel_width - d.x;
    if (d.height > pixel_height - d.y) d.height = pixel_height - d.y;
    r->dirty = (TramaRegion){ 0 };
    r->sent_width = pixel_width;
    r->sent_height = pixel_height;
    if (empty_region(d)) return true;
    size_t size = (size_t)d.width * (size_t)d.height * 4;
    if (size > r->out_capacity) {
        unsigned char *grown = realloc(r->out, size);
        if (!grown) {
            snprintf(r->error, sizeof r->error, "out of memory");
            return false;
        }
        r->out = grown;
        r->out_capacity = size;
    }
    // ARGB premultiplicado -> RGBA opaco: lo transparente, sobre negro.
    unsigned char *to = r->out;
    for (int y = 0; y < d.height; y++) {
        const uint32_t *row = pixels + (size_t)(d.y + y) * (size_t)pixel_width + (size_t)d.x;
        for (int x = 0; x < d.width; x++, to += 4) {
            uint32_t p = row[x];
            to[0] = (unsigned char)(p >> 16);
            to[1] = (unsigned char)(p >> 8);
            to[2] = (unsigned char)p;
            to[3] = 255;
        }
    }
    int32_t head[6] = { pixel_width, pixel_height, d.x, d.y, d.width, d.height };
    r->waiting = true;
    send_message(r, 'F', head, sizeof head, r->out, size);
    return true;   // si se perdió, next_input lo dice
}

static void remote_wait(TramaBackend *backend, double seconds) {
    Remote *r = remote_of(backend);
    if (r->queue_count > 0 || r->lost) return;
    struct pollfd p = { .fd = r->fd, .events = POLLIN };
    poll(&p, 1, (int)(seconds * 1000.0));
}

static char *remote_clipboard_get(TramaBackend *backend) {
    Remote *r = remote_of(backend);
    char *copy = strdup(r->clipboard ? r->clipboard : "");
    if (!copy) snprintf(r->error, sizeof r->error, "out of memory");
    return copy;
}

static bool remote_clipboard_set(TramaBackend *backend, const char *text) {
    Remote *r = remote_of(backend);
    if (send_text(r, 'P', text)) return true;
    snprintf(r->error, sizeof r->error, "the connection closed");
    return false;
}

static void remote_cursor(TramaBackend *backend, TramaCursor cursor) {
    int32_t shape = (int32_t)cursor;
    send_message(remote_of(backend), 'C', &shape, sizeof shape, NULL, 0);
}

static const char *remote_error(TramaBackend *backend) { return remote_of(backend)->error; }

static void remote_close(TramaBackend *backend) {
    Remote *r = remote_of(backend);
    if (!r) return;
    free(r->in);
    free(r->out);
    free(r->clipboard);
    free(r);   // el socket sigue: puede haber otra ventana
}

static const TramaBackendOps remote_ops = {
    .next_input = remote_next_input,
    .pointer = remote_pointer,
    .size = remote_size,
    .geometry = remote_geometry,
    .present = remote_present,
    .wait = remote_wait,
    .cursor = remote_cursor,
    .clipboard_get = remote_clipboard_get,
    .clipboard_set = remote_clipboard_set,
    .error = remote_error,
    .close = remote_close,
};

bool trama_backend_remote_wanted(void) {
    const char *given = getenv("TRAMA_REMOTE_FD");
    return remote_fd >= 0 || (given && *given);
}

int trama_remote_socket(void) {
    if (remote_fd < 0) {
        const char *given = getenv("TRAMA_REMOTE_FD");
        char *end = NULL;
        long fd = given ? strtol(given, &end, 10) : -1;
        int type = 0;
        socklen_t size = sizeof type;
        if (!end || *end || fd < 0 || fd > 1 << 20 ||
            getsockopt((int)fd, SOL_SOCKET, SO_TYPE, &type, &size) != 0 || type != SOCK_STREAM) {
            fprintf(stderr, "TRAMA_REMOTE_FD: \"%s\" is not an open socket\n", given ? given : "");
            return -1;
        }
        // Solo de este programa: ni el socket ni la variable pasan a los que él lance.
        fcntl((int)fd, F_SETFD, FD_CLOEXEC);
        unsetenv("TRAMA_REMOTE_FD");
        remote_fd = (int)fd;
    }
    return remote_fd;
}

TramaBackend *trama_backend_remote_open(const TramaWindowOptions *options) {
    if (trama_remote_socket() < 0) return NULL;
    Remote *r = calloc(1, sizeof *r);
    if (!r) {
        fprintf(stderr, "Could not open the window: out of memory\n");
        return NULL;
    }
    r->base.ops = &remote_ops;
    r->fd = remote_fd;
    r->scale = 1.0f;
    r->pointer = (TramaPointerState){ .x = -1, .y = -1 };
    r->frame_done = true;
    int32_t version = PROTOCOL_VERSION;
    send_message(r, 'H', &version, sizeof version, NULL, 0);
    send_text(r, 'T', options->title ? options->title : "Trama");
    double until = now_seconds() + SIZE_WAIT_MS / 1000.0;
    while (r->width == 0 && !r->lost && now_seconds() < until) {
        struct pollfd p = { .fd = r->fd, .events = POLLIN };
        poll(&p, 1, 100);
        receive(r);
    }
    if (r->width == 0) {   // no lo dijo: el del programa
        r->width = options->size_provided && options->width > 0 ? options->width : 960;
        r->height = options->size_provided && options->height > 0 ? options->height : 640;
    }
    return &r->base;
}
