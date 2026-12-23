// Widgets en Hyprland con una ventana normal (ver hyprland.h).
#include "hyprland.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

// ============================================================================
// JSON mínimo: solo lo que hace falta de j/clients y j/monitors. Todo con
// límites: `end` es el final de lo que se puede leer.
// ============================================================================

#define JSON_MAX_DEPTH 64

static const char *skip_space(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

// p en la comilla de apertura; devuelve lo que sigue a la de cierre, o NULL.
static const char *skip_string(const char *p, const char *end) {
    if (p >= end || *p != '"') return NULL;
    for (p++; p < end; p++) {
        if (*p == '\\') {
            p++;
            if (p >= end) return NULL;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

// Salta un valor cualquiera; devuelve lo que le sigue, o NULL si está mal.
static const char *skip_value(const char *p, const char *end, int depth) {
    if (depth > JSON_MAX_DEPTH) return NULL;
    p = skip_space(p, end);
    if (p >= end) return NULL;
    if (*p == '"') return skip_string(p, end);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        bool object = *p == '{';
        p = skip_space(p + 1, end);
        if (p < end && *p == close) return p + 1;
        for (;;) {
            if (object) {
                p = skip_string(skip_space(p, end), end);
                if (!p) return NULL;
                p = skip_space(p, end);
                if (p >= end || *p != ':') return NULL;
                p++;
            }
            p = skip_value(p, end, depth + 1);
            if (!p) return NULL;
            p = skip_space(p, end);
            if (p >= end) return NULL;
            if (*p == close) return p + 1;
            if (*p != ',') return NULL;
            p++;
        }
    }
    // número, true, false o null
    const char *start = p;
    while (p < end && (*p == '-' || *p == '+' || *p == '.' || (*p >= '0' && *p <= '9') ||
                       (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'))) {
        p++;
    }
    return p > start ? p : NULL;
}

// En el objeto que empieza en `object`, el valor de `key` (solo el primer
// nivel). NULL si no está o el objeto está mal.
static const char *object_field(const char *object, const char *end, const char *key) {
    const char *p = skip_space(object, end);
    if (p >= end || *p != '{') return NULL;
    p = skip_space(p + 1, end);
    if (p < end && *p == '}') return NULL;
    size_t key_length = strlen(key);
    for (;;) {
        p = skip_space(p, end);
        const char *name = p + 1;
        const char *after = skip_string(p, end);
        if (!after) return NULL;
        bool match = (size_t)(after - 1 - name) == key_length && memcmp(name, key, key_length) == 0;
        p = skip_space(after, end);
        if (p >= end || *p != ':') return NULL;
        p = skip_space(p + 1, end);
        if (match) return p;
        p = skip_value(p, end, 1);
        if (!p) return NULL;
        p = skip_space(p, end);
        if (p >= end || *p != ',') return NULL;
        p++;
    }
}

static bool read_number(const char *value, const char *end, double *out) {
    if (!value || value >= end) return false;
    char text[64];
    size_t n = 0;
    while (value + n < end && n < sizeof text - 1 &&
           (value[n] == '-' || value[n] == '+' || value[n] == '.' || value[n] == 'e' || value[n] == 'E' ||
            (value[n] >= '0' && value[n] <= '9'))) {
        text[n] = value[n];
        n++;
    }
    if (n == 0) return false;
    text[n] = '\0';
    char *stop = NULL;
    double number = strtod(text, &stop);
    if (stop == text) return false;
    *out = number;
    return true;
}

static bool field_int(const char *object, const char *end, const char *key, int *out) {
    double number = 0;
    if (!read_number(object_field(object, end, key), end, &number)) return false;
    if (number < -1e9 || number > 1e9) return false;
    *out = (int)number;
    return true;
}

static bool field_bool(const char *object, const char *end, const char *key, bool *out) {
    const char *value = object_field(object, end, key);
    if (!value) return false;
    if (end - value >= 4 && memcmp(value, "true", 4) == 0) *out = true;
    else if (end - value >= 5 && memcmp(value, "false", 5) == 0) *out = false;
    else return false;
    return true;
}

// Texto sin escapes (las direcciones no los llevan).
static bool field_text(const char *object, const char *end, const char *key, char *out, size_t size) {
    const char *value = object_field(object, end, key);
    if (!value || value >= end || *value != '"') return false;
    size_t n = 0;
    for (const char *p = value + 1; p < end; p++) {
        if (*p == '"') {
            out[n] = '\0';
            return true;
        }
        if (*p == '\\' || n + 1 >= size) return false;
        out[n++] = *p;
    }
    return false;
}

// Recorre un arreglo de objetos: llama a `visit` con cada uno hasta que
// devuelva true. false si el JSON está mal o nadie dijo true.
static bool each_object(const char *json, size_t length,
                        bool (*visit)(const char *object, const char *end, void *self), void *self) {
    const char *end = json + length;
    const char *p = skip_space(json, end);
    if (p >= end || *p != '[') return false;
    p = skip_space(p + 1, end);
    if (p < end && *p == ']') return false;
    for (;;) {
        p = skip_space(p, end);
        const char *next = skip_value(p, end, 1);
        if (!next) return false;
        if (*p == '{' && visit(p, next, self)) return true;
        p = skip_space(next, end);
        if (p >= end || *p != ',') return false;
        p++;
    }
}

typedef struct {
    long pid;
    TramaHyprClient *client;
} ClientSearch;

static bool visit_client(const char *object, const char *end, void *self) {
    ClientSearch *search = self;
    int pid = 0;
    if (!field_int(object, end, "pid", &pid) || pid != search->pid) return false;
    TramaHyprClient client = { .monitor = -1 };
    if (!field_text(object, end, "address", client.address, sizeof client.address)) return false;
    field_int(object, end, "monitor", &client.monitor);
    field_bool(object, end, "pinned", &client.pinned);
    client.found = true;
    *search->client = client;
    return true;
}

bool trama_hypr_find_client(const char *json, size_t length, long pid, TramaHyprClient *client) {
    memset(client, 0, sizeof *client);
    client->monitor = -1;
    if (!json || pid <= 0) return false;
    ClientSearch search = { .pid = pid, .client = client };
    return each_object(json, length, visit_client, &search);
}

typedef struct {
    int id;
    bool want_focused;
    TramaHyprMonitor *monitor;
} MonitorSearch;

static bool read_monitor(const char *object, const char *end, TramaHyprMonitor *monitor) {
    TramaHyprMonitor m = { .scale = 1.0f };
    double scale = 1.0;
    if (!field_int(object, end, "id", &m.id) || !field_int(object, end, "x", &m.x) ||
        !field_int(object, end, "y", &m.y) || !field_int(object, end, "width", &m.width) ||
        !field_int(object, end, "height", &m.height)) {
        return false;
    }
    if (read_number(object_field(object, end, "scale"), end, &scale) && scale >= 0.25 && scale <= 10.0) {
        m.scale = (float)scale;
    }
    field_int(object, end, "transform", &m.transform);
    field_bool(object, end, "focused", &m.focused);
    const char *reserved = object_field(object, end, "reserved");
    if (reserved && reserved < end && *reserved == '[') {
        const char *p = reserved + 1;
        for (int i = 0; i < 4; i++) {
            double number = 0;
            p = skip_space(p, end);
            if (!read_number(p, end, &number)) break;
            m.reserved[i] = number > 0 && number < 100000 ? (int)number : 0;
            p = skip_value(p, end, 1);
            if (!p) break;
            p = skip_space(p, end);
            if (p >= end || *p != ',') break;
            p++;
        }
    }
    if (m.width <= 0 || m.height <= 0 || m.width > 100000 || m.height > 100000) return false;
    m.found = true;
    *monitor = m;
    return true;
}

static bool visit_monitor(const char *object, const char *end, void *self) {
    MonitorSearch *search = self;
    TramaHyprMonitor m;
    if (!read_monitor(object, end, &m)) return false;
    if (search->want_focused ? m.focused : m.id == search->id) {
        *search->monitor = m;
        return true;
    }
    return false;
}

bool trama_hypr_find_monitor(const char *json, size_t length, int id, TramaHyprMonitor *monitor) {
    memset(monitor, 0, sizeof *monitor);
    if (!json) return false;
    MonitorSearch search = { .id = id, .want_focused = id < 0, .monitor = monitor };
    if (id >= 0 && each_object(json, length, visit_monitor, &search)) return true;
    search.want_focused = true;
    return each_object(json, length, visit_monitor, &search);
}

bool trama_hypr_parse_anchor(const char *text, unsigned *anchor) {
    *anchor = 0;
    if (!text) return true;
    const char *p = text;
    while (*p) {
        while (*p == ' ') p++;
        const char *word = p;
        while (*p && *p != ' ') p++;
        size_t n = (size_t)(p - word);
        if (n == 0) break;
        if (n == 3 && memcmp(word, "top", 3) == 0) *anchor |= TRAMA_ANCHOR_TOP;
        else if (n == 6 && memcmp(word, "bottom", 6) == 0) *anchor |= TRAMA_ANCHOR_BOTTOM;
        else if (n == 4 && memcmp(word, "left", 4) == 0) *anchor |= TRAMA_ANCHOR_LEFT;
        else if (n == 5 && memcmp(word, "right", 5) == 0) *anchor |= TRAMA_ANCHOR_RIGHT;
        else if (!(n == 6 && memcmp(word, "center", 6) == 0)) return false;
    }
    return true;
}

void trama_hypr_place(const TramaHyprMonitor *monitor, unsigned anchor, int margin,
                      int width, int height, int *x, int *y) {
    float scale = monitor->scale > 0 ? monitor->scale : 1.0f;
    bool rotated = monitor->transform % 2 == 1;
    int screen_w = (int)((float)(rotated ? monitor->height : monitor->width) / scale);
    int screen_h = (int)((float)(rotated ? monitor->width : monitor->height) / scale);
    int left = monitor->reserved[0], top = monitor->reserved[1];
    int right = screen_w - monitor->reserved[2], bottom = screen_h - monitor->reserved[3];
    int px, py;
    if (anchor & TRAMA_ANCHOR_LEFT) px = left + margin;
    else if (anchor & TRAMA_ANCHOR_RIGHT) px = right - margin - width;
    else px = left + (right - left - width) / 2;
    if (anchor & TRAMA_ANCHOR_TOP) py = top + margin;
    else if (anchor & TRAMA_ANCHOR_BOTTOM) py = bottom - margin - height;
    else py = top + (bottom - top - height) / 2;
    *x = monitor->x + px;
    *y = monitor->y + py;
}

// ============================================================================
// Socket de Hyprland: una orden por conexión, la respuesta hasta que cierra.
// ============================================================================

#define REPLY_MAX (4u << 20)   // j/clients con muchas ventanas cabe de sobra

static bool socket_path(char *path, size_t size) {
    const char *signature = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!signature || !*signature || strchr(signature, '/')) return false;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && *runtime) {
        int n = snprintf(path, size, "%s/hypr/%s/.socket.sock", runtime, signature);
        if (n > 0 && (size_t)n < size && access(path, F_OK) == 0) return true;
    }
    int n = snprintf(path, size, "/tmp/hypr/%s/.socket.sock", signature);   // Hyprland viejo
    return n > 0 && (size_t)n < size && access(path, F_OK) == 0;
}

// Manda `command` y devuelve la respuesta (malloc, acabada en '\0'), o NULL.
static char *hypr_request(const char *command, size_t *length) {
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    if (!socket_path(address.sun_path, sizeof address.sun_path)) return NULL;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return NULL;
    struct timeval timeout = { .tv_sec = 0, .tv_usec = 500000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    char *reply = NULL;
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0) goto done;
    size_t command_length = strlen(command);
    if (write(fd, command, command_length) != (ssize_t)command_length) goto done;
    size_t capacity = 4096, used = 0;
    reply = malloc(capacity);
    if (!reply) goto done;
    for (;;) {
        if (used + 1 >= capacity) {
            if (capacity >= REPLY_MAX) break;
            char *bigger = realloc(reply, capacity * 2);
            if (!bigger) break;
            reply = bigger;
            capacity *= 2;
        }
        ssize_t n = read(fd, reply + used, capacity - used - 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    reply[used] = '\0';
    if (length) *length = used;
done:
    close(fd);
    return reply;
}

// Una orden que responde "ok". true si la aceptó.
static bool hypr_ok(const char *command) {
    char *reply = hypr_request(command, NULL);
    bool ok = reply && strncmp(reply, "ok", 2) == 0;
    free(reply);
    return ok;
}

bool trama_hypr_available(void) {
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    return socket_path(path, sizeof path);
}

// La clase va dentro de una regex y de un texto de Lua: solo letras,
// cifras, '.', '-' y '_'.
static bool safe_class(const char *text) {
    if (!text || !*text || strlen(text) > 64) return false;
    for (const char *p = text; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '-' || c == '_')) {
            return false;
        }
    }
    return true;
}

// Expresión de move (coordenadas del monitor) para un eje: margen al
// principio, al final o centrado.
static void axis_expression(char *out, size_t size, bool start, bool end, const char *monitor,
                            const char *window, int margin) {
    if (start) snprintf(out, size, "%d", margin);
    else if (end) snprintf(out, size, "%s - %s - %d", monitor, window, margin);
    else snprintf(out, size, "(%s - %s) * 0.5", monitor, window);
}

// Hyprland 0.55+ (configuración en Lua): una regla con todo, también el
// tamaño y la posición, así la ventana nace ya colocada.
static bool rules_lua(const char *window_class, unsigned anchor, int margin, int width, int height,
                      bool blur) {
    char x[64], y[64], command[1024];
    axis_expression(x, sizeof x, anchor & TRAMA_ANCHOR_LEFT, anchor & TRAMA_ANCHOR_RIGHT,
                    "monitor_w", "window_w", margin);
    axis_expression(y, sizeof y, anchor & TRAMA_ANCHOR_TOP, anchor & TRAMA_ANCHOR_BOTTOM,
                    "monitor_h", "window_h", margin);
    const char *format =
        "eval hl.window_rule({ %smatch = { class = \"^(%s)$\" }, float = true, pin = true, "
        "size = { %d, %d }, move = { \"%s\", \"%s\" }, border_size = 0, no_shadow = true, "
        "no_focus = true, no_anim = true, no_blur = %s, no_dim = true })";
    // Con nombre, volver a arrancar reemplaza la regla en vez de añadir otra;
    // si esta versión no acepta el nombre, sin él.
    char name[96];
    snprintf(name, sizeof name, "name = \"trama-%s\", ", window_class);
    snprintf(command, sizeof command, format, name, window_class, width, height, x, y,
             blur ? "false" : "true");
    if (hypr_ok(command)) return true;
    snprintf(command, sizeof command, format, "", window_class, width, height, x, y,
             blur ? "false" : "true");
    return hypr_ok(command);
}

// Reglas de una en una con la sintaxis de hyprlang: la de 0.53-0.54
// ("efecto valor, match:class ...") y las de antes ("efecto,class:...").
static bool rules_hyprlang(const char *window_class, bool blur) {
    static const char *const rules[][2] = {
        { "float", "on" }, { "pin", "on" }, { "border_size", "0" }, { "no_shadow", "on" },
        { "no_focus", "on" }, { "no_anim", "on" }, { "no_blur", "on" }, { "no_dim", "on" },
    };
    static const char *const old_rules[] = { "float", "pin", "noborder", "noshadow", "nofocus", "noanim",
                                             "noblur", "nodim" };
    static const char *const old_forms[] = { "keyword windowrulev2 %s,class:^(%s)$",
                                             "keyword windowrule %s,class:^(%s)$" };
    size_t count = sizeof rules / sizeof rules[0];
    char command[512];
    snprintf(command, sizeof command, "keyword windowrule %s %s, match:class ^(%s)$", rules[0][0], rules[0][1],
             window_class);
    if (hypr_ok(command)) {
        for (size_t r = 1; r < count; r++) {
            if (blur && strcmp(rules[r][0], "no_blur") == 0) continue;
            snprintf(command, sizeof command, "keyword windowrule %s %s, match:class ^(%s)$", rules[r][0],
                     rules[r][1], window_class);
            hypr_ok(command);   // una regla que esta versión no conoce no impide las demás
        }
        return true;
    }
    for (size_t f = 0; f < sizeof old_forms / sizeof old_forms[0]; f++) {
        snprintf(command, sizeof command, old_forms[f], old_rules[0], window_class);
        if (!hypr_ok(command)) continue;
        for (size_t r = 1; r < count; r++) {
            if (blur && strcmp(old_rules[r], "noblur") == 0) continue;
            snprintf(command, sizeof command, old_forms[f], old_rules[r], window_class);
            hypr_ok(command);
        }
        return true;
    }
    return false;
}

void trama_hypr_widget_begin(TramaHyprWidget *widget, const char *window_class,
                             unsigned anchor, int margin, int width, int height, bool blur) {
    memset(widget, 0, sizeof *widget);
    if (!trama_hypr_available()) {
        fprintf(stderr, "Trama: widget needs Hyprland for now (no HYPRLAND_INSTANCE_SIGNATURE or socket); "
                        "opening a normal window\n");
        return;
    }
    widget->active = true;
    widget->anchor = anchor;
    widget->margin = margin;
    if (!safe_class(window_class)) {
        if (window_class && *window_class) {
            fprintf(stderr, "Trama: widget class '%s' has characters other than letters, digits, '.', '-' "
                            "and '_': no window rules\n", window_class);
        }
        return;
    }
    // Reglas para la clase: así la ventana nace flotante, sin borde y (con
    // Lua) ya en su sitio. Vale la primera sintaxis que Hyprland acepte.
    if (width > 0 && height > 0 && rules_lua(window_class, anchor, margin, width, height, blur)) return;
    if (rules_hyprlang(window_class, blur)) return;
    fprintf(stderr, "Trama: Hyprland did not accept the window rules; the widget will be placed after it opens\n");
}

#define FIND_ATTEMPTS 300   // frames buscando la ventana (unos segundos)

// Un dispatcher: primero como Lua (0.55+), luego como antes. true si
// Hyprland aceptó alguno.
static bool dispatch(const char *lua, const char *legacy) {
    char command[512];
    snprintf(command, sizeof command, "dispatch %s", lua);
    if (hypr_ok(command)) return true;
    if (!legacy) return false;
    snprintf(command, sizeof command, "dispatch %s", legacy);
    return hypr_ok(command);
}

bool trama_hypr_widget_frame(TramaHyprWidget *widget, int width, int height) {
    if (!widget->active || widget->placed) return true;
    if (widget->attempts++ >= FIND_ATTEMPTS) {
        fprintf(stderr, "Trama: the window did not show up in Hyprland; it stays a normal window\n");
        widget->placed = true;
        return true;
    }
    // Se pregunta cada 5 frames: la ventana tarda un poco en aparecer.
    if (widget->attempts % 5 != 1) return false;
    size_t length = 0;
    char *clients = hypr_request("j/clients", &length);
    TramaHyprClient client;
    bool found = clients && trama_hypr_find_client(clients, length, (long)getpid(), &client);
    free(clients);
    if (!found) return false;
    TramaHyprMonitor monitor;
    char *monitors = hypr_request("j/monitors", &length);
    bool have_monitor = monitors && trama_hypr_find_monitor(monitors, length, client.monitor, &monitor);
    free(monitors);
    const char *a = client.address;
    char lua[256], legacy[256];
    bool ok = true;
    snprintf(lua, sizeof lua, "hl.dsp.window.float({ window = \"address:%s\", action = \"set\" })", a);
    snprintf(legacy, sizeof legacy, "setfloating address:%s", a);
    ok &= dispatch(lua, legacy);
    snprintf(lua, sizeof lua, "hl.dsp.window.resize({ window = \"address:%s\", x = %d, y = %d, relative = false })",
             a, width, height);
    snprintf(legacy, sizeof legacy, "resizewindowpixel exact %d %d,address:%s", width, height, a);
    ok &= dispatch(lua, legacy);
    if (have_monitor) {
        int x = 0, y = 0;
        trama_hypr_place(&monitor, widget->anchor, widget->margin, width, height, &x, &y);
        snprintf(lua, sizeof lua, "hl.dsp.window.move({ window = \"address:%s\", x = %d, y = %d, relative = false })",
                 a, x, y);
        snprintf(legacy, sizeof legacy, "movewindowpixel exact %d %d,address:%s", x, y, a);
        ok &= dispatch(lua, legacy);
    }
    // pin alterna en la forma antigua: solo si no está ya fijada.
    snprintf(lua, sizeof lua, "hl.dsp.window.pin({ window = \"address:%s\", action = \"set\" })", a);
    snprintf(legacy, sizeof legacy, "pin address:%s", a);
    ok &= dispatch(lua, client.pinned ? NULL : legacy) || client.pinned;
    if (!ok) fprintf(stderr, "Trama: Hyprland did not accept some widget commands (floating, size, position or pin)\n");
    widget->placed = true;
    return true;
}
