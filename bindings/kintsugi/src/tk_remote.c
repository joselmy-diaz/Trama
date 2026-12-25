#include "tk_remote.h"
#include "tk_error.h"

#include "kintsugi_sdk.h"
#include "input_type.h"
#include "theme.h"
#include "tk_document.h"
#include "tk_events.h"
#include "tk_values.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

#define MAX_MESSAGE (4u << 20)     // de entrada: lo que se escribe en un campo
#define MAX_FILE (64l << 20)       // una imagen o un video
#define SEND_WAIT_MS 15000         // si nadie lee en este tiempo, se cierra
#define MEASURE_WAIT 1.0           // segundos
#define MEASURED_MAX 512
// Documentos anteriores, de los que se mandaron, que siguen vivos: un clic puede llegar cuando ya hay
// otro, y tiene que llamar a la función del que se veía.
#define OLD_MAX 8
#define LAYER_AHEAD 2              // fotogramas de una capa que pueden ir de camino

typedef struct {
    char*  data;
    size_t len, cap;
    bool   failed;
} Text;

typedef struct {
    uint32_t    rev;
    TkDocument* document;
} Old;

typedef struct {
    char* text;
    int   size;
    bool  mono;
    float width, height;
} Measured;

// La conexión: una por programa, aunque abra una ventana encima de otra.
static struct {
    int        fd;
    bool       lost;
    int        unseen;          // los J sin su A
    int        width, height;
    unsigned char* in;          // lo recibido que aún no es un mensaje entero
    size_t     in_len, in_cap;
    uint32_t   last_rev;
    Measured   measured[MEASURED_MAX];
    size_t     nmeasured;
    int32_t    asked, answered; // trama.measure: el número de la pregunta y de la respuesta
    float      answer[2];
} wire;

typedef struct Remote {
    struct Remote* under;       // la ventana que hay debajo
    struct VM* vm;
    TkView*    view;
    TramaDocumentSource source;
    const char* title;
    bool       quit;
    bool       covered;         // otra ventana ocupó la página: hay que mandarla entera
    char**     events;          // los E por atender, en orden
    size_t     nevents, events_cap;
    uint32_t   rev;
    int64_t    seen;
    bool       new_document;    // el actual aún no se mandó
    Old        old[OLD_MAX];
    size_t     nold;
    char*      sent_values;     // lo último que se mandó, para no repetirlo
    char*      sent_theme;
    const TramaLayer* layer;    // lo que hay debajo de la interfaz, o NULL
    TramaLayerFrame   layer_frame;
    bool       layer_all;       // la página no tiene nada de la capa
    int        layer_unseen;    // fotogramas suyos sin contestar
} Remote;

static Remote* active;          // la vista que se está enseñando

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// ---------------------------------------------------------------- JSON

static void add_bytes(Text* t, const char* s, size_t n) {
    if (t->failed) return;
    if (t->len + n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap : 4096;
        while (t->len + n + 1 > cap) cap *= 2;
        char* data = realloc(t->data, cap);
        if (!data) {
            t->failed = true;
            return;
        }
        t->data = data;
        t->cap = cap;
    }
    memcpy(t->data + t->len, s, n);
    t->len += n;
    t->data[t->len] = '\0';
}

static void add(Text* t, const char* s) { add_bytes(t, s, strlen(s)); }

static void addf(Text* t, const char* format, ...) {
    char small[256];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(small, sizeof small, format, args);
    va_end(args);
    if (n > 0) add_bytes(t, small, (size_t)n < sizeof small ? (size_t)n : sizeof small - 1);
}

static void add_string(Text* t, const char* s) {
    add(t, "\"");
    const char* start = s;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        add_bytes(t, start, (size_t)(s - start));
        addf(t, "\\u%04x", c);
        start = s + 1;
    }
    add_bytes(t, start, (size_t)(s - start));
    add(t, "\"");
}

static void add_number(Text* t, double n) { addf(t, "%.6g", isfinite(n) ? n : 0.0); }

// ---------------------------------------------------------------- mandar

static void send_all(const void* data, size_t length) {
    const unsigned char* at = data;
    while (length > 0 && !wire.lost) {
        ssize_t n = send(wire.fd, at, length, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            at += n;
            length -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = { .fd = wire.fd, .events = POLLOUT };
            if (poll(&p, 1, SEND_WAIT_MS) == 0) wire.lost = true;
        } else {
            wire.lost = true;
        }
    }
}

static void send_message(char type, const void* data, size_t length) {
    unsigned char start[5];
    uint32_t total = (uint32_t)length + 1;
    memcpy(start, &total, 4);
    start[4] = (unsigned char)type;
    send_all(start, sizeof start);
    send_all(data, length);
}

// ---------------------------------------------------------------- el documento

typedef struct {
    Text*  out;
    const TkDocument* document;
    const TramaValueStore* values;
    size_t count;              // elementos vistos
} Walk;

static void write_node(Text* t, const MarkupNode* node) {
    if (node->type == MARKUP_NODE_TEXT) {
        add_string(t, node->text);
        return;
    }
    add(t, "{\"t\":");
    add_string(t, node->name);
    if (node->attribute_count) {
        add(t, ",\"a\":[");
        for (size_t i = 0; i < node->attribute_count; i++) {
            if (i) add(t, ",");
            add_string(t, node->attributes[i].name);
            add(t, ",");
            add_string(t, node->attributes[i].value);
        }
        add(t, "]");
    }
    if (node->children) {
        add(t, ",\"c\":[");
        for (const MarkupNode* c = node->children; c; c = c->next) {
            if (c != node->children) add(t, ",");
            write_node(t, c);
        }
        add(t, "]");
    }
    add(t, "}");
}

static void each_element(const MarkupNode* node, void (*visit)(Walk*, const MarkupNode*), Walk* walk) {
    if (node->type != MARKUP_NODE_ELEMENT) return;
    visit(walk, node);
    for (const MarkupNode* c = node->children; c; c = c->next) each_element(c, visit, walk);
}

static void separate(Walk* walk) {
    if (walk->count++) add(walk->out, ",");
}

static void write_value(Walk* walk, const MarkupNode* node) {
    const char* name = markup_get_attribute(node, "bind");
    const char* value = name ? trama_values_get(walk->values, name) : NULL;
    if (!value) return;
    separate(walk);
    add_string(walk->out, name);
    add(walk->out, ":");
    add_string(walk->out, value);
}

static void write_points(Walk* walk, const MarkupNode* node) {
    const char* name = markup_get_attribute(node, "points");
    size_t count = 0;
    const TramaPoint* points = name ? tk_document_points(walk->document, name, &count) : NULL;
    if (!points) return;
    separate(walk);
    add_string(walk->out, name);
    add(walk->out, ":[");
    for (size_t i = 0; i < count; i++) {
        if (i) add(walk->out, ",");
        add_number(walk->out, points[i].x);
        add(walk->out, ",");
        add_number(walk->out, points[i].y);
        add(walk->out, ",");
        add_number(walk->out, points[i].radius);
        addf(walk->out, ",%u,%.3g", (unsigned)(points[i].color >> 8), (points[i].color & 0xFFu) / 255.0);
    }
    add(walk->out, "]");
}

static const char* media_source(const MarkupNode* node) {
    return strcmp(node->name, "image") == 0 || strcmp(node->name, "video") == 0 ? markup_get_attribute(node, "src") : NULL;
}

// Dónde está el archivo: relativo al programa, como en page.c.
static bool media_path(const TkDocument* document, const char* source, char* out, size_t size) {
    const char* slash = source[0] == '/' ? NULL : strrchr(document->page.path, '/');
    int directory = slash ? (int)(slash - document->page.path + 1) : 0;
    int n = snprintf(out, size, "%.*s%s", directory, document->page.path, source);
    return n > 0 && (size_t)n < size;
}

// Cada imagen con una marca que cambia si cambia el archivo.
static void write_file(Walk* walk, const MarkupNode* node) {
    const char* source = media_source(node);
    char path[TRAMA_PAGE_PATH_LENGTH];
    struct stat info;
    if (!source || !media_path(walk->document, source, path, sizeof path) || stat(path, &info) != 0) return;
    separate(walk);
    add_string(walk->out, source);
    addf(walk->out, ":\"%lld.%ld-%lld\"", (long long)info.st_mtim.tv_sec, (long)info.st_mtim.tv_nsec, (long long)info.st_size);
}

static char* theme_json(void) {
    const TramaTheme* theme = trama_theme_get();
    const struct { const char* name; Clay_Color color; } colors[] = {
#define COLOR(field) { #field, theme->field }
        COLOR(canvas), COLOR(text), COLOR(muted), COLOR(surface), COLOR(primary), COLOR(secondary), COLOR(accent),
        COLOR(success), COLOR(warning), COLOR(danger), COLOR(border), COLOR(input_background), COLOR(input_text),
        COLOR(input_placeholder), COLOR(input_border), COLOR(input_border_focused), COLOR(selection), COLOR(separator),
        COLOR(rect), COLOR(button), COLOR(button_hover), COLOR(button_pressed), COLOR(button_text), COLOR(scroll_track),
        COLOR(scroll_thumb), COLOR(context_background), COLOR(context_header), COLOR(context_highlight),
        COLOR(context_text), COLOR(context_text_hover),
#undef COLOR
    };
    Text t = { 0 };
    add(&t, "{\"colors\":{");
    for (size_t i = 0; i < sizeof colors / sizeof colors[0]; i++) {
        const Clay_Color c = colors[i].color;
        addf(&t, "%s\"%s\":[%.6g,%.6g,%.6g,%.6g]", i ? "," : "", colors[i].name, c.r, c.g, c.b, c.a);
    }
    addf(&t, "},\"sizes\":{\"text_size\":%d,\"button_text_size\":%d,\"input_text_size\":%d}}", (int)theme->default_text_size,
         (int)theme->button_text_size, (int)theme->input_text_size);
    if (t.failed) {
        free(t.data);
        return NULL;
    }
    return t.data;
}

static char* values_json(Remote* r, const TkDocument* document) {
    Text t = { 0 };
    TramaValueStore values = tk_values_store(tk_view_values(r->view));
    Walk walk = { .out = &t, .document = document, .values = &values };
    add(&t, "{");
    each_element(document->page.document.root, write_value, &walk);
    add(&t, "}");
    if (t.failed) {
        free(t.data);
        return NULL;
    }
    return t.data;
}

static bool replace(char** kept, char* fresh) {
    if (!fresh) return false;
    if (*kept && strcmp(*kept, fresh) == 0) {
        free(fresh);
        return false;
    }
    free(*kept);
    *kept = fresh;
    return true;
}

// Manda lo que cambió desde la última vez, si lo hay.
static void send_state(Remote* r) {
    const TkDocument* document = tk_view_document(r->view);
    bool values = replace(&r->sent_values, values_json(r, document));
    bool theme = replace(&r->sent_theme, theme_json());
    if (!r->new_document && !values && !theme && r->seen == 0) return;
    Text t = { 0 };
    bool menu = tk_view_has_menu(r->view);
    addf(&t, "{\"rev\":%u,\"seen\":%lld,\"menu\":%s,\"nested\":%s,\"layer\":%s,\"values\":", r->rev, (long long)r->seen, menu ? "true" : "false",
         r->under ? "true" : "false", r->layer ? "true" : "false");
    add(&t, r->sent_values ? r->sent_values : "{}");
    if (theme) {
        add(&t, ",\"theme\":");
        add(&t, r->sent_theme);
    }
    if (r->new_document) {
        const MarkupNode* root = document->page.document.root;
        Walk walk = { .out = &t, .document = document };
        add(&t, ",\"doc\":");
        write_node(&t, root);
        add(&t, ",\"points\":{");
        each_element(root, write_points, &walk);
        walk.count = 0;
        add(&t, "},\"files\":{");
        each_element(root, write_file, &walk);
        add(&t, "}");
    }
    add(&t, "}");
    if (t.failed) {
        TK_ERROR("trama: out of memory to send the view\n");
        wire.lost = true;
    } else {
        send_message('J', t.data, t.len);
        wire.unseen++;
        r->new_document = false;
        r->seen = 0;   // ya se dijo
    }
    free(t.data);
}

// ---------------------------------------------------------------- archivos

static bool uses_file(const MarkupNode* node, const char* wanted) {
    if (node->type != MARKUP_NODE_ELEMENT) return false;
    const char* source = media_source(node);
    if (source && strcmp(source, wanted) == 0) return true;
    for (const MarkupNode* c = node->children; c; c = c->next) if (uses_file(c, wanted)) return true;
    return false;
}

// Solo lo que nombra el documento: por aquí no se piden otros archivos.
static void send_file(Remote* r, const char* source) {
    const TkDocument* document = tk_view_document(r->view);
    char path[TRAMA_PAGE_PATH_LENGTH];
    unsigned char* bytes = NULL;
    size_t length = 0;
    struct stat info;
    if (uses_file(document->page.document.root, source) && media_path(document, source, path, sizeof path) &&
        stat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_size <= MAX_FILE) {
        FILE* file = fopen(path, "rbe");
        bytes = file ? malloc((size_t)info.st_size + 1) : NULL;
        if (bytes) length = fread(bytes, 1, (size_t)info.st_size, file);
        if (file) fclose(file);
    }
    int32_t name = (int32_t)strlen(source);
    unsigned char* out = malloc(4 + (size_t)name + length);
    if (out) {
        memcpy(out, &name, 4);
        memcpy(out + 4, source, (size_t)name);
        if (length) memcpy(out + 4 + name, bytes, length);
        send_message('I', out, 4 + (size_t)name + length);
    }
    free(out);
    free(bytes);
}

// ---------------------------------------------------------------- la capa

// Teclas y ratón: los números de los mensajes de backend_remote.c.
static void layer_input(Remote* r, char type, const int32_t* n, const unsigned char* data, size_t length) {
    TramaLayerFrame* frame = &r->layer_frame;
    if (type == 'K') {
        if (length <= 8 || !r->layer->key) return;
        char name[32];
        snprintf(name, sizeof name, "%.*s", (int)(length - 8), (const char*)data + 8);
        r->layer->key(r->layer->self, name, n[0] != 0);
        return;
    }
    if (length < 8) return;
    frame->mouse_x = n[0];
    frame->mouse_y = n[1];
    if (type == 'M' || length < 12 || n[2] != 1) return;   // solo el botón izquierdo
    frame->mouse_down = type == 'D';
    if (type == 'D') frame->mouse_pressed = true;
}

static void send_layer(void* host, const void* data, size_t length) {
    (void)host;
    send_message('L', data, length);
}

// Avanza siempre; si la página va por detrás, este fotograma no se manda.
static void run_layer(Remote* r) {
    if (!r->layer) return;
    TramaLayerFrame* frame = &r->layer_frame;
    double now = now_seconds();
    frame->size = sizeof *frame;
    frame->dt = frame->time > 0.0 ? now - frame->time : 0.0;
    frame->time = now;
    frame->width = frame->pixel_width = wire.width;
    frame->height = frame->pixel_height = wire.height;
    r->layer->frame(r->layer->self, frame);
    frame->mouse_pressed = false;
    if (r->covered || r->layer_unseen >= LAYER_AHEAD) return;
    r->layer->stream(r->layer->self, frame, r->layer_all, send_layer, NULL);
    r->layer_all = false;
    r->layer_unseen++;
    send_message('l', "", 0);
}

// ---------------------------------------------------------------- recibir

static void on_message(Remote* r, char type, const unsigned char* data, size_t length) {
    int32_t n[3] = { 0 };
    memcpy(n, data, length < sizeof n ? length : sizeof n);
    switch (type) {
        case 'A': if (wire.unseen > 0) wire.unseen--; break;
        case 'Q': r->quit = true; break;
        case 'l': if (r->layer_unseen > 0) r->layer_unseen--; break;
        case 'K':
        case 'M':
        case 'D':
        case 'U': if (r->layer) layer_input(r, type, n, data, length); break;
        case 'S':
            if (length >= 8 && n[0] > 0 && n[1] > 0) {
                wire.width = n[0];
                wire.height = n[1];
            }
            break;
        case 'm':
            if (length < 12) break;
            wire.answered = n[0];
            wire.answer[0] = (float)n[1] / 1000.0f;
            wire.answer[1] = (float)n[2] / 1000.0f;
            break;
        case 'E':
        case 'I': {
            if (r->nevents == r->events_cap) {
                size_t cap = r->events_cap ? r->events_cap * 2 : 32;
                char** grown = realloc(r->events, cap * sizeof *grown);
                if (!grown) break;
                r->events = grown;
                r->events_cap = cap;
            }
            // Se atienden después: puede estar esperando un trama.measure.
            char* text = malloc(length + 2);
            if (!text) break;
            text[0] = type;
            memcpy(text + 1, data, length);
            text[length + 1] = '\0';
            r->events[r->nevents++] = text;
            break;
        }
        default: break;   // de una versión más nueva
    }
}

// Lee lo que haya; si no hay nada, espera hasta `wait_ms`.
static void receive(Remote* r, int wait_ms) {
    struct pollfd p = { .fd = wire.fd, .events = POLLIN };
    if (wire.lost || poll(&p, 1, wait_ms) <= 0) return;
    while (!wire.lost) {
        if (wire.in_cap - wire.in_len < 4096) {
            size_t cap = wire.in_cap ? wire.in_cap * 2 : 16384;
            unsigned char* grown = realloc(wire.in, cap);
            if (!grown) {
                wire.lost = true;
                return;
            }
            wire.in = grown;
            wire.in_cap = cap;
        }
        ssize_t n = recv(wire.fd, wire.in + wire.in_len, wire.in_cap - wire.in_len, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n <= 0) {
            wire.lost = true;
            return;
        }
        wire.in_len += (size_t)n;
        size_t at = 0;
        while (wire.in_len - at >= 5) {
            uint32_t length;
            memcpy(&length, wire.in + at, 4);
            if (length < 1 || length > MAX_MESSAGE) {
                wire.lost = true;
                return;
            }
            if (wire.in_len - at - 4 < length) break;
            on_message(r, (char)wire.in[at + 4], wire.in + at + 5, length - 1);
            at += 4 + (size_t)length;
        }
        if (at > 0) {
            memmove(wire.in, wire.in + at, wire.in_len - at);
            wire.in_len -= at;
        }
    }
}

// ---------------------------------------------------------------- eventos

static const char* text_field(KValue event, const char* key) {
    KValue v = dc_dict_get(event, key);
    return dc_is_string(v) ? dc_string_chars(v) : "";
}

static int64_t int_field(KValue event, const char* key) {
    KValue v = dc_dict_get(event, key);
    return kv_is_number(v) ? (int64_t)kv_to_number(v) : 0;
}

static const MarkupNode* node_at(const MarkupNode* node, int64_t* left) {
    if (node->type != MARKUP_NODE_ELEMENT) return NULL;
    if ((*left)-- == 0) return node;
    for (const MarkupNode* c = node->children; c; c = c->next) {
        const MarkupNode* found = node_at(c, left);
        if (found) return found;
    }
    return NULL;
}

static bool copy_field(const char* key, KValue value, void* event) {
    dc_dict_put(*(KValue*)event, key, value);
    return true;
}

typedef struct {
    Remote* r;
    const char* name;
    KValue value;             // los campos del evento, o null
} Fire;

static void fire(const Fire* f, const MarkupNode* node, const char* field) {
    const char* handler = markup_get_attribute(node, f->name);
    if (!handler) return;
    KValue event = tk_event_new(f->name, markup_get_attribute(node, "id"));
    if (dc_is_dict(f->value)) dc_dict_foreach(f->value, copy_field, &event);
    if (field) tk_event_put_field(event, node, field);
    char error[256] = { 0 };
    if (!tk_events_fire(tk_view_events(f->r->view), node, f->name, handler, event, error, sizeof error)) TK_ERROR("trama: %s\n", error);
    dc_release(event);
}

static void fire_all(const Fire* f, const MarkupNode* node) {
    if (node->type != MARKUP_NODE_ELEMENT) return;
    fire(f, node, NULL);
    for (const MarkupNode* c = node->children; c; c = c->next) fire_all(f, c);
}

static void store_field(Remote* r, const MarkupNode* node, KValue text) {
    const char* bind = node ? markup_get_attribute(node, "bind") : NULL;
    if (!bind || !dc_is_string(text) || (strcmp(node->name, "input") != 0 && strcmp(node->name, "textarea") != 0)) return;
    TramaValueStore values = tk_values_store(tk_view_values(r->view));
    const char* now = trama_values_get(&values, bind);
    char* before = strdup(now ? now : "");
    TramaInputSpec spec = trama_input_spec(node);
    TramaValueKind kind = trama_input_is_numeric(spec.type) ? TRAMA_VALUE_NUMBER
        : spec.type == TRAMA_INPUT_TYPE_CHECKBOX ? TRAMA_VALUE_BOOL : TRAMA_VALUE_TEXT;
    char error[256] = { 0 };
    if (!values.set_as(values.self, bind, dc_string_chars(text), kind, error, sizeof error)) TK_ERROR("trama: %s\n", error);
    now = trama_values_get(&values, bind);
    // Uno que no cambia no avisa.
    if (before && now && strcmp(before, now) != 0) fire(&(Fire){ r, "onChange", KV_NULL }, node, now);
    free(before);
}

// Siempre contesta: la página espera la respuesta de ese `seq`. document NULL: ninguno.
static void open_menu(Remote* r, int64_t seq, const TkDocument* document, const MarkupNode* node) {
    TramaMenuItem items[TRAMA_MENU_MAX_ITEMS];
    size_t count = document ? tk_view_open_menu(r->view, document, node ? markup_get_attribute(node, "menu") : NULL,
                                                node ? markup_get_attribute(node, "id") : NULL, items, TRAMA_MENU_MAX_ITEMS) : 0;
    Text t = { 0 };
    addf(&t, "{\"seq\":%lld,\"items\":[", (long long)seq);
    for (size_t i = 0; i < count; i++) {
        if (i) add(&t, ",");
        if (items[i].separator) {
            add(&t, "{\"separator\":true}");
            continue;
        }
        add(&t, "{\"label\":");
        add_string(&t, items[i].label);
        addf(&t, ",\"disabled\":%s}", items[i].disabled ? "true" : "false");
    }
    add(&t, "]}");
    if (!t.failed) send_message('O', t.data, t.len);
    free(t.data);
}

static void on_event(Remote* r, KValue event) {
    const char* name = text_field(event, "name");
    KValue value = dc_dict_get(event, "value"), nodes = dc_dict_get(event, "nodes");
    int64_t seq = int_field(event, "seq");
    if (seq > 0) r->seen = seq;
    TkDocument* current = tk_view_document(r->view);
    TkDocument* document = NULL;
    uint32_t rev = (uint32_t)int_field(event, "rev");
    if (rev == r->rev && !r->new_document) document = current;
    for (size_t i = 0; i < OLD_MAX && !document; i++) if (r->old[i].rev == rev) document = r->old[i].document;
    uint32_t count = dc_is_array(nodes) ? dc_array_len(nodes) : 0;
    if (strcmp(name, "menu") == 0) {
        KValue at = count ? dc_array_get(nodes, 0) : KV_NULL;
        int64_t left = kv_is_number(at) ? (int64_t)kv_to_number(at) : -1;
        const MarkupNode* node = document && left >= 0 ? node_at(document->page.document.root, &left) : NULL;
        open_menu(r, seq, count && !node ? NULL : document, node);
        return;
    }
    if (!document) return;   // de otra ventana, o de hace rato: lo que se pulsó ya no se ve
    if (strcmp(name, "navigate") == 0) {
        r->source.navigate(r->source.self, kv_is_number(value) && kv_to_number(value) > 0 ? 1 : -1);
        return;
    }
    if (strcmp(name, "choose") == 0) {
        const TramaMenuSource* menu = &r->source.scope(r->source.self)->menu;
        if (kv_is_number(value) && kv_to_number(value) >= 0) menu->choose(menu->self, (size_t)kv_to_number(value));
        return;
    }

    const MarkupNode* root = document->page.document.root;
    TkEvents* events = tk_view_events(r->view);
    tk_events_set_document(events, document);
    if (document != current) tk_values_set_binds(tk_view_values(r->view), document->binds);
    bool key = strncmp(name, "onkey", 5) == 0;
    Fire f = { r, name, value };
    if (strcmp(name, "resize") == 0) {
        f.name = "onresize";
        fire(&f, root, NULL);
    } else if (key && count == 0) {
        fire_all(&f, root);
    }
    for (uint32_t i = 0; i < count && !r->covered; i++) {
        KValue at = dc_array_get(nodes, i);
        int64_t left = kv_is_number(at) ? (int64_t)kv_to_number(at) : -1;
        const MarkupNode* node = left >= 0 ? node_at(root, &left) : NULL;
        if (!node) continue;
        if (strcmp(name, "input") == 0) {
            store_field(r, node, value);
        } else if (strcmp(name, "submit") == 0) {
            const char* bind = markup_get_attribute(node, "bind");
            TramaValueStore values = tk_values_store(tk_view_values(r->view));
            const char* text = bind ? trama_values_get(&values, bind) : NULL;
            fire(&(Fire){ r, "onSubmit", KV_NULL }, node, text ? text : "");
        } else if (strncmp(name, "on", 2) == 0) {
            fire(&f, node, NULL);
        }
    }
    tk_events_set_document(events, current);
    if (document != current) tk_values_set_binds(tk_view_values(r->view), current->binds);
}

static void run_events(Remote* r) {
    KValue parse = kvm_root_get(r->vm, "from_json");
    // Uno que llega mientras tanto (trama.measure) se añade al final.
    for (size_t i = 0; i < r->nevents; i++) {
        char* text = r->events[i];
        if (r->covered) {
            // Uno de sus manejadores abrió otra ventana: lo que quedaba, el segundo
            // clic de un doble clic, no era para repetirlo al volver.
        } else if (text[0] == 'I') {
            send_file(r, text + 1);
        } else {
            KValue json = dc_string_new(text + 1);
            KValue event = vm_call(r->vm, parse, &json, 1);
            if (dc_is_dict(event)) on_event(r, event);
            dc_release(event);
            dc_release(json);
        }
        free(text);
    }
    r->nevents = 0;
    dc_release(parse);
}

// ---------------------------------------------------------------- la vista

bool tk_remote_shows(const TramaLayer* layer) {
    return !layer || (layer->size >= offsetof(TramaLayer, stream) + sizeof layer->stream && layer->stream);
}

bool tk_remote_wanted(void) {
    const char* html = getenv("TRAMA_REMOTE_HTML");
    return html && strcmp(html, "1") == 0 && trama_remote_socket() >= 0;
}

bool tk_remote_replay(const char* id) {
    if (!active) return false;
    send_message('R', id, strlen(id));
    return true;
}

bool tk_remote_measure(const char* text, int size, bool mono, float* width, float* height) {
    Remote* r = active;
    if (!r) return false;
    for (size_t i = 0; i < wire.nmeasured; i++) {
        const Measured* m = &wire.measured[i];
        if (m->size == size && m->mono == mono && strcmp(m->text, text) == 0) {
            *width = m->width;
            *height = m->height;
            return true;
        }
    }
    // Si no contestó a la anterior (la página está parada), no se espera otra vez.
    if (wire.asked != wire.answered) {
        receive(r, 0);
        if (wire.asked != wire.answered) return false;
    }
    size_t length = strlen(text);
    unsigned char* question = malloc(12 + length);
    if (!question) return false;
    int32_t head[3] = { ++wire.asked, size, mono };
    memcpy(question, head, sizeof head);
    memcpy(question + sizeof head, text, length);
    send_message('m', question, sizeof head + length);
    free(question);
    double until = now_seconds() + MEASURE_WAIT;
    while (wire.answered != wire.asked && !wire.lost && now_seconds() < until) receive(r, 50);
    if (wire.answered != wire.asked) return false;
    *width = wire.answer[0];
    *height = wire.answer[1];
    if (wire.nmeasured < MEASURED_MAX && length < 256) {
        char* copy = strdup(text);
        if (copy) wire.measured[wire.nmeasured++] = (Measured){ copy, size, mono, *width, *height };
    }
    return true;
}

// El documento que se dejó de ver sigue vivo un rato, en el sitio del más viejo.
static void keep_old(Remote* r, TkDocument* document) {
    Old* slot = &r->old[r->nold++ % OLD_MAX];
    tk_document_destroy(slot->document);
    *slot = (Old){ .rev = r->rev, .document = document };
}

static void rebuilt(Remote* r) {
    TkDocument* document = tk_view_take_previous(r->view);
    if (r->new_document) {   // no llegó a mandarse: nadie puede pulsar en él
        tk_document_destroy(document);
        return;
    }
    if (document) keep_old(r, document);
    r->rev = ++wire.last_rev;
    r->new_document = true;
}

static void show_title(const Remote* r) { send_message('T', r->title, strlen(r->title)); }

void* tk_remote_leave(void) {
    Remote* r = active;
    active = NULL;
    return r;
}

void tk_remote_back(void* view) {
    Remote* r = active = view;
    if (!r) return;
    wire.unseen = 0;   // sus A los leyó la otra
    r->covered = true;
}

// Se cerró la ventana que la tapaba: la página tiene que verla entera.
static void uncover(Remote* r) {
    r->covered = false;
    if (!r->new_document) {   // lo pulsado antes no vale para esta
        r->rev = ++wire.last_rev;
        r->new_document = true;
    }
    free(r->sent_theme);
    r->sent_theme = NULL;
    r->layer_all = true;
    r->layer_unseen = 0;
    r->layer_frame.time = 0.0;   // lo que estuvo tapada no cuenta
    r->layer_frame.mouse_down = false;
    show_title(r);
}

static void call_frame(const TramaWindowOptions* options, unsigned long frame, double* last) {
    if (!options->on_frame) return;
    TramaFrameInfo info = { 0 };
    info.time = now_seconds();
    info.dt = *last > 0.0 ? info.time - *last : 0.0;
    *last = info.time;
    info.frame = frame;
    info.width = info.screen_width = wire.width;
    info.height = info.screen_height = wire.height;
    options->on_frame(options->on_frame_self, &info);
}

int tk_remote_run(struct VM* vm, TkView* view, const TramaWindowOptions* options) {
    Remote* r = calloc(1, sizeof *r);
    if (!r) {
        TK_ERROR("trama: out of memory for the view\n");
        return 1;
    }
    r->vm = vm;
    r->view = view;
    r->title = options->title ? options->title : "Trama";
    wire.fd = trama_remote_socket();
    if (!wire.width) {   // hasta que la página diga el suyo
        wire.width = options->size_provided ? options->width : 960;
        wire.height = options->size_provided ? options->height : 640;
    }
    r->layer = options->layer;
    r->layer_all = true;
    r->rev = ++wire.last_rev;
    r->new_document = true;
    tk_view_source(view, &r->source);
    r->under = active;
    active = r;
    show_title(r);

    int status = 0;
    double theme_checked = now_seconds(), last = 0.0;
    const double period = 1.0 / (options->max_fps > 0.0 && options->max_fps < 60.0 ? options->max_fps : 60.0);
    double due = now_seconds();   // el siguiente fotograma
    for (unsigned long frame = 0; !options->max_frames || frame < options->max_frames;) {
        if (r->covered) uncover(r);   // la abrió un manejador, o uno que seguía tras un await
        if (wire.unseen == 0) send_state(r);
        double left = due - now_seconds();
        receive(r, left > 0.0 ? (int)ceil(left * 1000.0) : 0);
        if (wire.lost || r->quit) break;
        tk_values_frame_start(tk_view_values(view));
        run_events(r);
        double now = now_seconds();
        if (now - theme_checked >= 0.5) {
            theme_checked = now;
            trama_theme_reload_if_changed();
        }
        if (now >= due) {   // lo que llega se atiende enseguida; onframe, a su ritmo
            due = now + period;
            call_frame(options, frame++, &last);
            run_layer(r);
        }
        TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
        char error[256] = { 0 };
        if (!r->source.update(r->source.self, &change, error, sizeof error)) {
            TK_ERROR("trama: %s\n", error);
            status = 1;
            break;
        }
        if (change == TRAMA_DOCUMENT_CLOSE) break;
        if (change == TRAMA_DOCUMENT_REBUILT) rebuilt(r);
    }
    active = r->under;
    if (active) active->covered = true;
    for (size_t i = 0; i < OLD_MAX; i++) tk_document_destroy(r->old[i].document);
    for (size_t i = 0; i < r->nevents; i++) free(r->events[i]);
    free(r->events);
    free(r->sent_values);
    free(r->sent_theme);
    free(r);
    return status;
}
