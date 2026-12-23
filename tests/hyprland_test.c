// Widgets en Hyprland (hyprland.c) sin Hyprland: los lectores de JSON, el
// ancla y la posición, y el camino entero contra un Hyprland falso (un
// socket en XDG_RUNTIME_DIR/hypr/FIRMA/.socket.sock que responde como el de
// verdad y anota las órdenes que recibe).
#include "hyprland.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define LEN(s) strlen(s)

// ---------------------------------------------------------------- JSON

static const char *CLIENTS =
    "[{\"address\": \"0x1111\", \"mapped\": true, \"at\": [0, 0], \"size\": [800, 600],\n"
    "  \"class\": \"kitty\", \"title\": \"a \\\"quoted\\\" title\", \"pid\": 100, \"monitor\": 0,\n"
    "  \"grouped\": [], \"tags\": [\"x\"], \"pinned\": false},\n"
    " {\"address\": \"0x2222\", \"class\": \"kintsugi-widget\", \"pid\": %ld, \"monitor\": 1,\n"
    "  \"workspace\": {\"id\": 2, \"name\": \"2\"}, \"pinned\": %s}]";

static const char *MONITORS =
    "[{\"id\": 0, \"name\": \"eDP-1\", \"width\": 2880, \"height\": 1800, \"x\": 0, \"y\": 0,\n"
    "  \"scale\": 2.00, \"transform\": 0, \"focused\": false, \"reserved\": [0, 30, 0, 0]},\n"
    " {\"id\": 1, \"name\": \"DP-1\", \"width\": 1920, \"height\": 1080, \"x\": 1440, \"y\": 0,\n"
    "  \"scale\": 1.00, \"transform\": 0, \"focused\": true, \"reserved\": [0, 40, 0, 0]}]";

static void test_json(void) {
    char clients[1024];
    snprintf(clients, sizeof clients, CLIENTS, 4242L, "false");
    TramaHyprClient client;
    assert(trama_hypr_find_client(clients, LEN(clients), 4242, &client));
    assert(client.found && strcmp(client.address, "0x2222") == 0 && client.monitor == 1 && !client.pinned);
    assert(trama_hypr_find_client(clients, LEN(clients), 100, &client) && strcmp(client.address, "0x1111") == 0);
    assert(!trama_hypr_find_client(clients, LEN(clients), 7, &client) && !client.found);
    // Cortado por cualquier sitio: nunca lee de más ni da algo a medias.
    for (size_t cut = 0; cut < LEN(clients); cut++) {
        TramaHyprClient partial;
        if (trama_hypr_find_client(clients, cut, 4242, &partial)) assert(strcmp(partial.address, "0x2222") == 0);
    }

    TramaHyprMonitor monitor;
    assert(trama_hypr_find_monitor(MONITORS, LEN(MONITORS), 0, &monitor));
    assert(monitor.id == 0 && monitor.width == 2880 && monitor.scale == 2.0f && monitor.reserved[1] == 30);
    assert(trama_hypr_find_monitor(MONITORS, LEN(MONITORS), -1, &monitor) && monitor.id == 1 && monitor.focused);
    assert(trama_hypr_find_monitor(MONITORS, LEN(MONITORS), 9, &monitor) && monitor.id == 1);   // el del foco
    assert(!trama_hypr_find_monitor("[]", 2, 0, &monitor));
    assert(!trama_hypr_find_monitor("{", 1, 0, &monitor));
    assert(!trama_hypr_find_client("not json", 8, 1, &client));
}

static void test_anchor_and_place(void) {
    unsigned anchor = 0;
    assert(trama_hypr_parse_anchor("top right", &anchor) && anchor == (TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT));
    assert(trama_hypr_parse_anchor("  bottom  left ", &anchor) && anchor == (TRAMA_ANCHOR_BOTTOM | TRAMA_ANCHOR_LEFT));
    assert(trama_hypr_parse_anchor("center", &anchor) && anchor == 0);
    assert(!trama_hypr_parse_anchor("top middle", &anchor));

    TramaHyprMonitor m;
    assert(trama_hypr_find_monitor(MONITORS, LEN(MONITORS), 0, &m));
    int x = 0, y = 0;
    // 2880×1800 a escala 2 = 1440×900 lógicos; 30 arriba para una barra.
    trama_hypr_place(&m, TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT, 20, 260, 190, &x, &y);
    assert(x == 1440 - 20 - 260 && y == 30 + 20);
    trama_hypr_place(&m, TRAMA_ANCHOR_BOTTOM | TRAMA_ANCHOR_LEFT, 10, 100, 50, &x, &y);
    assert(x == 10 && y == 900 - 10 - 50);
    trama_hypr_place(&m, 0, 0, 100, 100, &x, &y);   // centrado (sin contar la barra)
    assert(x == (1440 - 100) / 2 && y == 30 + (870 - 100) / 2);
    // Segundo monitor, a la derecha del primero: coordenadas del escritorio.
    assert(trama_hypr_find_monitor(MONITORS, LEN(MONITORS), 1, &m));
    trama_hypr_place(&m, TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT, 20, 260, 190, &x, &y);
    assert(x == 1440 + 1920 - 20 - 260 && y == 40 + 20);
    // Girado 90°: ancho y alto se cambian.
    m.transform = 1;
    trama_hypr_place(&m, TRAMA_ANCHOR_BOTTOM | TRAMA_ANCHOR_RIGHT, 0, 100, 100, &x, &y);
    assert(x == 1440 + 1080 - 100 && y == 1920 - 100);
}

// ---------------------------------------------------------------- Hyprland falso

typedef enum {
    HYPR_LUA,                  // 0.55+: eval hl.window_rule y dispatch hl.dsp.*
    HYPR_053,                  // 0.53-0.54: keyword windowrule ... match:class
    HYPR_OLD                   // antes: keyword windowrulev2 y dispatch setfloating...
} HyprVersion;

typedef struct {
    int listener;
    HyprVersion version;
    bool pinned;               // lo que dice j/clients de la ventana
    char log[64][512];         // órdenes recibidas
    int count;
    pthread_mutex_t lock;
    bool stop;
} FakeHyprland;

static bool starts(const char *text, const char *prefix) {
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static void *serve(void *self) {
    FakeHyprland *fake = self;
    for (;;) {
        int fd = accept(fake->listener, NULL, NULL);
        if (fd < 0) return NULL;
        char command[1024] = { 0 };
        ssize_t n = read(fd, command, sizeof command - 1);
        if (n <= 0 || strcmp(command, "stop") == 0) {
            close(fd);
            return NULL;
        }
        pthread_mutex_lock(&fake->lock);
        if (fake->count < 64) snprintf(fake->log[fake->count++], sizeof fake->log[0], "%s", command);
        HyprVersion version = fake->version;
        bool pinned = fake->pinned;
        pthread_mutex_unlock(&fake->lock);
        char reply[2048];
        if (strcmp(command, "j/clients") == 0) {
            snprintf(reply, sizeof reply, CLIENTS, (long)getpid(), pinned ? "true" : "false");
        } else if (strcmp(command, "j/monitors") == 0) {
            snprintf(reply, sizeof reply, "%s", MONITORS);
        } else if (starts(command, "eval hl.window_rule(") || starts(command, "dispatch hl.dsp.")) {
            snprintf(reply, sizeof reply, "%s", version == HYPR_LUA ? "ok" : "invalid dispatcher");
        } else if (starts(command, "keyword windowrule ") && strstr(command, "match:class")) {
            snprintf(reply, sizeof reply, "%s", version == HYPR_053 ? "ok" : "invalid field windowrule");
        } else if (starts(command, "keyword windowrulev2 ") || starts(command, "dispatch ")) {
            snprintf(reply, sizeof reply, "%s", version != HYPR_LUA ? "ok" : "keyword is not available with lua");
        } else {
            snprintf(reply, sizeof reply, "unknown request");
        }
        ssize_t written = write(fd, reply, strlen(reply));
        (void)written;
        close(fd);
    }
}

static char runtime_dir[256];
static char socket_file[sizeof(((struct sockaddr_un *)0)->sun_path)];

static void start_fake(FakeHyprland *fake, pthread_t *thread) {
    snprintf(runtime_dir, sizeof runtime_dir, "/tmp/trama-hypr-%ld", (long)getpid());
    char dir[300];
    mkdir(runtime_dir, 0700);
    snprintf(dir, sizeof dir, "%s/hypr", runtime_dir);
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/hypr/test", runtime_dir);
    mkdir(dir, 0700);
    snprintf(socket_file, sizeof socket_file, "%s/.socket.sock", dir);
    unlink(socket_file);
    fake->listener = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    snprintf(address.sun_path, sizeof address.sun_path, "%s", socket_file);
    assert(bind(fake->listener, (struct sockaddr *)&address, sizeof address) == 0);
    assert(listen(fake->listener, 8) == 0);
    pthread_mutex_init(&fake->lock, NULL);
    setenv("XDG_RUNTIME_DIR", runtime_dir, 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "test", 1);
    assert(pthread_create(thread, NULL, serve, fake) == 0);
}

static void stop_fake(FakeHyprland *fake, pthread_t thread) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    snprintf(address.sun_path, sizeof address.sun_path, "%s", socket_file);
    assert(connect(fd, (struct sockaddr *)&address, sizeof address) == 0);
    assert(write(fd, "stop", 4) == 4);
    close(fd);
    pthread_join(thread, NULL);
    close(fake->listener);
    unlink(socket_file);
    char dir[300];
    snprintf(dir, sizeof dir, "%s/hypr/test", runtime_dir);
    rmdir(dir);
    snprintf(dir, sizeof dir, "%s/hypr", runtime_dir);
    rmdir(dir);
    rmdir(runtime_dir);
    pthread_mutex_destroy(&fake->lock);
}

static bool logged(FakeHyprland *fake, const char *command) {
    pthread_mutex_lock(&fake->lock);
    bool found = false;
    for (int i = 0; i < fake->count && !found; i++) found = strcmp(fake->log[i], command) == 0;
    pthread_mutex_unlock(&fake->lock);
    return found;
}

static void set_fake(FakeHyprland *fake, HyprVersion version, bool pinned) {
    pthread_mutex_lock(&fake->lock);
    fake->version = version;
    fake->pinned = pinned;
    fake->count = 0;
    pthread_mutex_unlock(&fake->lock);
}

static void place(TramaHyprWidget *widget, int width, int height) {
    int frames = 0;
    while (!trama_hypr_widget_frame(widget, width, height)) frames++;
    assert(widget->placed && frames < 10);
    assert(trama_hypr_widget_frame(widget, width, height));   // ya está: no hace nada más
}

static void test_widget(void) {
    FakeHyprland fake = { .version = HYPR_LUA };
    pthread_t thread;
    start_fake(&fake, &thread);
    assert(trama_hypr_available());
    TramaHyprWidget widget;

    // 0.55+ (Lua): una regla con todo, tamaño y posición incluidos; luego,
    // al aparecer la ventana (j/clients con nuestro PID, monitor 1), los
    // dispatchers de Lua con su dirección.
    set_fake(&fake, HYPR_LUA, false);
    trama_hypr_widget_begin(&widget, "kintsugi-widget", TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT, 20, 260, 190, false);
    assert(widget.active);
    assert(logged(&fake, "eval hl.window_rule({ name = \"trama-kintsugi-widget\", match = { class = "
                         "\"^(kintsugi-widget)$\" }, float = true, pin = true, size = { 260, 190 }, "
                         "move = { \"monitor_w - window_w - 20\", \"20\" }, border_size = 0, no_shadow = true, "
                         "no_focus = true, no_anim = true, no_blur = true, no_dim = true })"));
    assert(!logged(&fake, "keyword windowrulev2 float,class:^(kintsugi-widget)$"));
    place(&widget, 260, 190);
    assert(logged(&fake, "dispatch hl.dsp.window.float({ window = \"address:0x2222\", action = \"set\" })"));
    assert(logged(&fake, "dispatch hl.dsp.window.resize({ window = \"address:0x2222\", x = 260, y = 190, "
                         "relative = false })"));
    assert(logged(&fake, "dispatch hl.dsp.window.move({ window = \"address:0x2222\", x = 3080, y = 60, "
                         "relative = false })"));   // 1440+1920-20-260, 40+20
    assert(logged(&fake, "dispatch hl.dsp.window.pin({ window = \"address:0x2222\", action = \"set\" })"));
    assert(!logged(&fake, "dispatch setfloating address:0x2222"));

    // Una ventana transparente sí quiere el desenfoque.
    set_fake(&fake, HYPR_LUA, false);
    trama_hypr_widget_begin(&widget, "glass", TRAMA_ANCHOR_TOP, 0, 10, 10, true);
    assert(logged(&fake, "eval hl.window_rule({ name = \"trama-glass\", match = { class = \"^(glass)$\" }, "
                         "float = true, pin = true, size = { 10, 10 }, move = { \"(monitor_w - window_w) * 0.5\", "
                         "\"0\" }, border_size = 0, no_shadow = true, no_focus = true, no_anim = true, "
                         "no_blur = false, no_dim = true })"));

    // 0.53-0.54: reglas "efecto valor, match:class" y dispatchers de antes.
    set_fake(&fake, HYPR_053, false);
    trama_hypr_widget_begin(&widget, "clock", TRAMA_ANCHOR_BOTTOM | TRAMA_ANCHOR_LEFT, 5, 100, 50, false);
    assert(logged(&fake, "keyword windowrule float on, match:class ^(clock)$"));
    assert(logged(&fake, "keyword windowrule border_size 0, match:class ^(clock)$"));
    assert(logged(&fake, "keyword windowrule no_focus on, match:class ^(clock)$"));
    place(&widget, 100, 50);
    assert(logged(&fake, "dispatch setfloating address:0x2222"));
    assert(logged(&fake, "dispatch movewindowpixel exact 1445 1025,address:0x2222"));   // 1440+5, 1080-5-50
    assert(logged(&fake, "dispatch pin address:0x2222"));

    // Antes de 0.53: windowrulev2. Si ya está fijada, no se manda pin (alternaría).
    set_fake(&fake, HYPR_OLD, true);
    trama_hypr_widget_begin(&widget, "clock", TRAMA_ANCHOR_BOTTOM, 0, 100, 50, false);
    assert(logged(&fake, "keyword windowrulev2 float,class:^(clock)$"));
    assert(logged(&fake, "keyword windowrulev2 nofocus,class:^(clock)$"));
    place(&widget, 100, 50);
    assert(logged(&fake, "dispatch resizewindowpixel exact 100 50,address:0x2222"));
    assert(logged(&fake, "dispatch movewindowpixel exact 2350 1030,address:0x2222"));   // centrado abajo
    assert(!logged(&fake, "dispatch pin address:0x2222"));

    // Una clase con caracteres raros no entra en reglas (va en una regex y en Lua).
    set_fake(&fake, HYPR_LUA, false);
    trama_hypr_widget_begin(&widget, "a\" }) os.exit(", TRAMA_ANCHOR_TOP, 0, 10, 10, false);
    assert(widget.active);
    pthread_mutex_lock(&fake.lock);
    assert(fake.count == 0);
    pthread_mutex_unlock(&fake.lock);

    stop_fake(&fake, thread);

    // Sin Hyprland: ventana normal, sin errores.
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    assert(!trama_hypr_available());
    trama_hypr_widget_begin(&widget, "x", 0, 0, 10, 10, false);
    assert(!widget.active && trama_hypr_widget_frame(&widget, 10, 10));
}

int main(void) {
    test_json();
    test_anchor_and_place();
    test_widget();
    printf("hyprland_test: ok\n");
    return 0;
}
