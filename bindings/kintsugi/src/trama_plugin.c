// Plugin `trama` de la VM de Kintsugi: interfaces de Trama desde los scripts.
//
//   function Contador(props) {
//       return <column gap="8">
//           <text size="24">Contador: {contador}</text>
//           <button onClick={sumar}>Sumar</button>
//       </column>;
//   }
//   trama.window(Contador, {title: "Demo"});
//
// Funciones:
//   trama.element(etiqueta, atributos, hijos)  en lo que se compila el marcado
//   trama.window(vista, opciones)              abre una ventana (bloquea hasta cerrarla)
//   trama.watch("variable", funcion)           avisa cuando cambia una variable
//   trama.each(lista, componente)              componente(item, indice) por cada item
//   trama.markup(vista)                        el documento como texto .trama
//   trama.check(vista)                         true si la vista es un documento válido
//   trama.parse(texto)                         marcado .trama -> objeto de Trama (o {error, line})
//   trama.load("pagina.trama", {n: 1})         una página .trama como vista del programa
//   trama.components("ui.trama")               sus <component> como etiquetas: <ui.Card/>
//   trama.route()                              por dónde va el programa: {path, parts, query, text, back, forward}
//   trama.go("/notes/3", opciones)             ir a una ruta; trama.back() y trama.forward(), por el historial
//   trama.match("/notes/:id")                  {id} si la ruta es de esa forma; si no, null
//   trama.replay("id")                         reinicia las animaciones de ese elemento
//   trama.scroll("id", "top"|"bottom"|px)      mueve un <scroll>, con lo que se acabe de añadir

#include "ui.h"
#include "tk_error.h"
#include "kintsugi_sdk.h"

#include "animation.h"
#include "app.h"
#include "hyprland.h"
#include "markup.h"
#include "page.h"
#include "theme.h"
#include "tk_components.h"
#include "tk_document.h"
#include "tk_node.h"
#include "tk_route.h"
#include "tk_view.h"
#include "tk_host.h"
#include "tk_watch.h"
#include "trama_window.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KFN_PLUGIN_NAME("trama");
KFN_PLUGIN_VERSION(TRAMA_VERSION);
KFN_PLUGIN_DESC("Declarative interfaces: markup in scripts, windows and state (" TRAMA_FEATURES ")");

static const char* script_path(KContext* ctx) {
    const char* path = kvm_script_path(kctx_vm(ctx));
    return path ? path : "";
}

// En el demonio solo valen element, each y watch: las demás leen archivos
// (una ruta, <import>, <image>, <video>, páginas) o abren ventanas, y un
// script instalado leería lo que pueda leer el usuario del demonio (el estado
// global entero) aunque sus permisos no lo cubran. Como fs y ffi.
static const char* const DAEMON_ERROR = "not available to scripts installed in the daemon";

// Ejecuta la vista una vez (si es una función) y construye su documento.
static TkDocument* build_once(KContext* ctx, KValue view, char* error, size_t error_size) {
    KValue node = view;
    if (vm_is_callable(view)) {
        KValue props = tk_props_empty();
        node = vm_call(kctx_vm(ctx), view, &props, 1);
        dc_release(props);
    } else {
        dc_retain(node);
    }
    TkDocument* document = tk_document_build(kctx_vm(ctx), node, script_path(ctx), error, error_size);
    dc_release(node);
    return document;
}

KFN_DESC(trama_element) { return "Creates a Trama object: element(tag, attributes, children, order?)"; }
KFN_FUN(trama_element) {
    (void)self;
    char error[256] = { 0 };
    KValue node = tk_element(kctx_vm(ctx), kfn_arg(args, 0), kfn_arg(args, 1), kfn_arg(args, 2),
                             kfn_arg(args, 3), error, sizeof error);
    if (error[0]) TK_ERROR("trama.element: %s\n", error);
    return node;
}

static int option_int(KValue options, const char* name, int fallback) {
    return kv_num_to_int(kv_number_or(kfn_option(options, name), fallback));
}

// Una opción que no existe se dice (la ventana se abre sin ella). La VM web
// lleva la misma lista: KintsugiWed/trama/src/index.js.
static bool known_option(const char* key, KValue value, void* window) {
    static const char* const names[] = {
        "title", "width", "height", "x", "y", "theme", "frames", "capture", "max_fps", "fps", "vsync", "driver",
        "values", "onframe", "route", "onroute", "class", "widget", "transparent", "menu", "keyboard", "font_mono",
    };
    (void)value;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (strcmp(names[i], key) == 0) return true;
    TK_ERROR("%s: unknown option \"%s\"\n", (const char*)window, key);
    return true;
}

// onframe: una función del script a la que se llama en cada frame con la
// posición de la ventana y el tiempo (animaciones, varias ventanas a la vez).
typedef struct {
    struct VM* vm;
    KValue     fn;
} FrameHook;

static void frame_hook(void* self, const TramaFrameInfo* info) {
    FrameHook* hook = self;
    KValue frame = dc_tree_new();
    kfn_put(frame, "time", kv_num_value(info->time));
    kfn_put(frame, "dt", kv_num_value(info->dt));
    kfn_put(frame, "frame", kv_num_value((double)info->frame));
    kfn_put(frame, "x", kv_num_value(info->x));
    kfn_put(frame, "y", kv_num_value(info->y));
    kfn_put(frame, "width", kv_num_value(info->width));
    kfn_put(frame, "height", kv_num_value(info->height));
    kfn_put(frame, "screen_x", kv_num_value(info->screen_x));
    kfn_put(frame, "screen_y", kv_num_value(info->screen_y));
    kfn_put(frame, "screen_width", kv_num_value(info->screen_width));
    kfn_put(frame, "screen_height", kv_num_value(info->screen_height));
    dc_dict_put(frame, "focused", info->focused ? KV_TRUE : KV_FALSE);
    dc_release(vm_call(hook->vm, hook->fn, &frame, 1));
    dc_release(frame);
}

// Un archivo de la app (el tema, la letra) va junto al programa, como sus
// imágenes: una app instalada se abre desde cualquier carpeta.
static const char* app_file(const char* given, const char* script, char* out, size_t size) {
    const char* slash = script ? strrchr(script, '/') : NULL;
    if (!given || !given[0] || given[0] == '/' || !slash) return given;
    int len = snprintf(out, size, "%.*s/%s", (int)(slash - script), script, given);
    return len > 0 && (size_t)len < size ? out : given;
}

// El tema es un archivo si lleva "/" o acaba en .conf; si no, uno de los de Trama.
static const char* app_theme(const char* given, const char* script, char* out, size_t size) {
    size_t n = given ? strlen(given) : 0;
    bool file = n && (strchr(given, '/') || (n > 5 && strcmp(given + n - 5, ".conf") == 0));
    return file ? app_file(given, script, out, size) : given;
}

// Abre la vista: en una ventana (trama.window) o a pantalla completa
// (trama.screen; sin escritorio, con KMS/DRM). `name` es para los mensajes.
static KValue open_view(KContext* ctx, KValue view, KValue options, bool screen, const TramaLayer* layer,
                        const char* name) {
    tk_host_run_environment();

    char error[512] = { 0 };
    // Con una capa abre la ventana otro plugin (Karakuri), que pasa también sus opciones.
    if (!layer && dc_is_dict(options)) dc_dict_foreach(options, known_option, (void*)name);
    // El tema que pide la app (un preset o un archivo); el del usuario va encima.
    char theme[4096];
    if (!trama_theme_load_layers(app_theme(kfn_option_text(options, "theme"), script_path(ctx), theme, sizeof theme), NULL, error, sizeof error)) {
        TK_ERROR("%s: %s\n", name, error);
        return KV_FALSE;
    }
    const char* font = trama_app_find_font();
    if (!font) {
        TK_ERROR("%s: no font found; set TRAMA_FONT to the path of a TTF/OTF\n", name);
        return KV_FALSE;
    }
    // route: por dónde empieza si no la dan desde fuera. onroute: al cambiar.
    if (!tk_route_open(kctx_vm(ctx), kfn_option_text(options, "route"), error, sizeof error)) {
        TK_ERROR("%s: route: %s\n", name, error);
        return KV_FALSE;
    }
    KValue onroute = kfn_option(options, "onroute");
    if (!kv_is_null(onroute) && !vm_is_callable(onroute)) {
        TK_ERROR("%s: onroute must be a function\n", name);
        return KV_FALSE;
    }
    // trama.window("app.trama"): una página .trama que usa lo del programa.
    KValue page = KV_NULL;
    if (dc_is_string(view)) {
        page = tk_page_view(kctx_vm(ctx), view, kfn_option(options, "values"), error, sizeof error);
        if (kv_is_null(page)) {
            TK_ERROR("%s: %s\n", name, error);
            return KV_FALSE;
        }
        view = page;
    }
    TkView* tk_view = tk_view_new(kctx_vm(ctx), view, onroute, script_path(ctx), error, sizeof error);
    dc_release(page);
    if (!tk_view) {
        TK_ERROR("%s: %s\n", name, error);
        return KV_FALSE;
    }

    TramaWindowOptions window = {
        .title = kfn_option_text(options, "title"),
        .max_frames = (unsigned long)option_int(options, "frames", 0),
        .capture_path = kfn_option_text(options, "capture"),
        .fullscreen = screen,
        .show_fps = kv_is_true(kfn_option(options, "fps")),   // visor de fotogramas (también F3)
    };
    window.layer = layer;
    char font_mono[4096];
    window.font_mono = app_file(kfn_option_text(options, "font_mono"), script_path(ctx), font_mono, sizeof font_mono);
    KValue vsync = kfn_option(options, "vsync");
    window.no_vsync = !kv_is_null(vsync) && !kv_is_true(vsync);
    KValue max_fps = kfn_option(options, "max_fps");   // límite de fotogramas por segundo
    if (kv_is_number(max_fps)) window.max_fps = kv_to_number(max_fps);
    if (screen) {
        // driver: "auto" (o sin dar) elige KMS/DRM si no hay escritorio.
        const char* driver = kfn_option_text(options, "driver");
        window.video_driver = (!driver || strcmp(driver, "auto") == 0) ? trama_app_screen_driver() : driver;
        LOG_INFO("%s: %s", name, window.video_driver && strcmp(window.video_driver, "kmsdrm") == 0
                     ? "no desktop: drawing on the screen with KMS/DRM (Ctrl+Q closes)"
                     : "full screen (Ctrl+Q closes)");
    }
    // keyboard: false, para una pantalla que nadie toca.
    KValue keyboard = kfn_option(options, "keyboard");
    window.no_keyboard = !kv_is_null(keyboard) && !kv_is_true(keyboard);
    window.transparent = !screen && kv_is_true(kfn_option(options, "transparent"));
    // Sin opciones en el script, el entorno puede pedir N frames y una
    // captura (pruebas y documentación: TRAMA_FRAMES=3 TRAMA_CAPTURE=a.png).
    const char* env_frames = getenv("TRAMA_FRAMES");
    if (!window.max_frames && env_frames) window.max_frames = strtoul(env_frames, NULL, 10);
    if (!window.capture_path) window.capture_path = getenv("TRAMA_CAPTURE");
    int width = option_int(options, "width", 0), height = option_int(options, "height", 0);
    if (!screen && width > 0 && height > 0) {
        window.size_provided = true;
        window.width = width;
        window.height = height;
    }
    KValue x = kfn_option(options, "x"), y = kfn_option(options, "y");
    if (!screen && kv_is_number(x) && kv_is_number(y)) {
        window.position_provided = true;
        window.x = kv_value_to_int(x);
        window.y = kv_value_to_int(y);
    }
    FrameHook hook = { .vm = kctx_vm(ctx), .fn = kfn_option(options, "onframe") };
    if (vm_is_callable(hook.fn)) {
        window.on_frame = frame_hook;
        window.on_frame_self = &hook;
        window.needs_desktop_position = true;   // onframe da x, y: en Wayland, X11
    }
    window.on_shown = dc_collect_idle;   // los ciclos de objetos, entre dos frames
    if (window.position_provided) window.needs_desktop_position = true;
    // widget: true, o {anchor: "top right", margin: 20}. class: la clase
    // de la ventana (con widget, "kintsugi-widget" si no se da).
    window.window_class = kfn_option_text(options, "class");
    KValue widget = kfn_option(options, "widget");
    if (!screen && (kv_is_true(widget) || dc_is_dict(widget))) {
        window.widget = true;
        window.widget_anchor = TRAMA_ANCHOR_TOP | TRAMA_ANCHOR_RIGHT;
        window.widget_margin = 20;
        if (dc_is_dict(widget)) {
            const char* anchor = kfn_option_text(widget, "anchor");
            if (anchor && !trama_hypr_parse_anchor(anchor, &window.widget_anchor)) {
                TK_ERROR("%s: widget.anchor: '%s' (use top, bottom, left, right or center)\n", name, anchor);
                tk_view_destroy(tk_view);
                return KV_FALSE;
            }
            window.widget_margin = option_int(widget, "margin", 20);
        }
        if (!window.window_class) window.window_class = "kintsugi-widget";
    }
    // Una app instalada: la clase de su entrada del menú (la pone kintsugictl).
    if (!window.window_class) window.window_class = getenv("KINTSUGI_WINDOW_CLASS");
    // menu: opciones del clic derecho (lista o función que la devuelve).
    KValue menu = kfn_option(options, "menu");
    if (!kv_is_null(menu) && !dc_is_array(menu) && !vm_is_callable(menu)) {
        TK_ERROR("%s: menu must be a list of options or a function that returns one\n", name);
        tk_view_destroy(tk_view);
        return KV_FALSE;
    }
    tk_view_set_menu(tk_view, menu);
    TramaDocumentSource source;
    tk_view_source(tk_view, &source);
    int result = trama_app_run(&source, &window, font);
    tk_view_destroy(tk_view);
    return result == 0 ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_window) {
    return "Opens a window with the view (component function, Trama object, or the path of a .trama page that uses "
           "the program's variables, functions and components). "
           "Options: title, width, height, x, y (where on the desktop), theme, frames, capture (PNG of the last frame), "
           "max_fps (frames per second limit, animations included), "
           "vsync (false: do not wait for the monitor), values ({name} of a .trama page), "
           "font_mono (a TTF or OTF file for font=\"mono\", instead of the one of the theme), "
           "onframe (function called every frame with {time, dt, frame, x, y, width, height, screen_*, focused}), "
           "route (where it starts, \"/home\", unless it is opened with another: kintsugictl 'app.pz#/notes'), "
           "onroute (function called with trama.route() when it opens and every time the route changes), "
           "class (window class for desktop rules), widget (true or {anchor: \"top right\", margin: 20}: "
           "a desktop widget; for now on Hyprland: floating, on every workspace, without border or focus), "
           "transparent (true: the desktop shows through where the view paints nothing or a color with opacity, "
           "like <ui bg-canvas/60>; the blur behind it is up to the desktop), "
           "menu (right-click menu: a list of {label, onselect, enabled} and \"-\" for a line, or a function that "
           "returns one; an element with menu={...} under the pointer replaces it)";
}
KFN_FUN(trama_window) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.window")) return KV_NULL;
    return open_view(ctx, kfn_arg(args, 0), kfn_arg(args, 1), false, NULL, "trama.window");
}

// La ventana de otro plugin, con lo suyo debajo de la interfaz (trama_window.h).
__attribute__((visibility("default")))
KValue trama_open_window(KContext* ctx, KValue view, KValue options, const TramaLayer* layer, const char* name) {
    if (!kfn_outside_daemon(ctx, name)) return KV_NULL;
    if (!layer || layer->size < sizeof(TramaLayer) || !layer->open || !layer->frame || !layer->draw) {
        TK_ERROR("%s: it was built for another version of Trama: build it again\n", name);
        return KV_FALSE;
    }
    char error[256] = { 0 };
    KValue empty = KV_NULL;
    if (kv_is_null(view)) {
        KValue tag = dc_string_new("column");
        view = empty = tk_element(kctx_vm(ctx), tag, KV_NULL, KV_NULL, KV_NULL, error, sizeof error);
        dc_release(tag);
    }
    // screen: true, la pantalla entera, como trama.screen (sin escritorio, con KMS/DRM).
    KValue result = open_view(ctx, view, options, kv_is_true(kfn_option(options, "screen")), layer, name);
    dc_release(empty);
    return result;
}

KFN_DESC(trama_screen) {
    return "Shows the view on the whole screen; without a desktop (no X or Wayland) it draws with KMS/DRM. "
           "Ctrl+Q closes. Options: title, theme, frames, capture, driver (\"auto\", \"kmsdrm\"...), "
           "keyboard (false: opens even if no keyboard can be read)";
}
KFN_FUN(trama_screen) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.screen")) return KV_NULL;
    return open_view(ctx, kfn_arg(args, 0), kfn_arg(args, 1), true, NULL, "trama.screen");
}

KFN_DESC(trama_route) {
    return "Where the program is: {path: \"/notes/my list\", parts, query, text, back, forward}. text is the route as it "
           "is written in a link; back and forward say if there is history";
}
KFN_FUN(trama_route) {
    (void)self;
    (void)args;
    return tk_route_value(kctx_vm(ctx));
}

KFN_DESC(trama_go) {
    return "Goes to a route: go(\"/notes/3?tab=all\"), go([\"notes\", name], {query: {tab: \"all\"}}) or, on the same path, "
           "go(\"\", {query}). replace: true does not add it to the history. true if the route changed";
}
KFN_FUN(trama_go) {
    (void)self;
    char error[200] = { 0 };
    bool changed = false;
    if (!tk_route_go(kctx_vm(ctx), kfn_arg(args, 0), kfn_arg(args, 1), &changed, error, sizeof error)) {
        TK_ERROR("trama.go: %s\n", error);
    }
    return changed ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_back) { return "Goes back to the previous route (also Alt+Left); false if there is none"; }
KFN_FUN(trama_back) {
    (void)self;
    (void)args;
    return tk_route_move(kctx_vm(ctx), -1) ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_forward) { return "Goes forward again after trama.back (also Alt+Right); false if there is nowhere to go"; }
KFN_FUN(trama_forward) {
    (void)self;
    (void)args;
    return tk_route_move(kctx_vm(ctx), 1) ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_match) {
    return "Compares the route with a pattern: match(\"/notes/:id\") gives {id: \"3\"} in /notes/3, match(\"/files/*\") "
           "gives {rest: \"a/b\"} in /files/a/b, and null if it is another route";
}
KFN_FUN(trama_match) {
    (void)self;
    KValue pattern = kfn_arg(args, 0);
    if (!dc_is_string(pattern)) {
        TK_ERROR("trama.match: usage: trama.match(\"/notes/:id\")\n");
        return KV_NULL;
    }
    return tk_route_match(kctx_vm(ctx), dc_string_chars(pattern));
}

KFN_DESC(trama_watch) { return "Calls function(new, old) when the global variable changes"; }
KFN_FUN(trama_watch) {
    (void)self;
    KValue name = kfn_arg(args, 0), fn = kfn_arg(args, 1);
    if (!dc_is_string(name) || !vm_is_callable(fn)) {
        TK_ERROR("trama.watch: usage: trama.watch(\"variable\", function)\n");
        return KV_FALSE;
    }
    return tk_watch_add(kctx_vm(ctx), dc_string_chars(name), fn) ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_measure) {
    return "Size in pixels of a line of text in the open window: measure(text, {size: 15, font: \"mono\"}) gives "
           "{width, height}, or null without a window";
}
KFN_FUN(trama_measure) {
    (void)self;
    (void)ctx;
    KValue text = kfn_arg(args, 0), options = kfn_arg(args, 1);
    if (!dc_is_string(text)) {
        TK_ERROR("trama.measure: the first argument must be a text\n");
        return KV_NULL;
    }
    int size = option_int(options, "size", 16);
    const char* font = kfn_option_text(options, "font");
    float width, height;
    bool mono = font && strcmp(font, "mono") == 0;
    if (size < 1 || size > 1000 ||
        !trama_ui_measure_text(dc_string_chars(text), dc_string_len(text), (uint16_t)size, mono, &width, &height)) {
        return KV_NULL;
    }
    KValue result = dc_tree_new();
    kfn_put(result, "width", kv_num_value(width));
    kfn_put(result, "height", kv_num_value(height));
    return result;
}

KFN_DESC(trama_mouse) {
    return "Where the mouse is in the open window: {x, y, down, shift} (down: the left button; shift: the key), "
           "or null without a window";
}
KFN_FUN(trama_mouse) {
    (void)self;
    (void)ctx;
    (void)args;
    int x, y;
    bool down, shift;
    if (!trama_app_pointer(&x, &y, &down, &shift)) return KV_NULL;
    KValue result = dc_tree_new();
    kfn_put(result, "x", kv_num_value(x));
    kfn_put(result, "y", kv_num_value(y));
    dc_dict_put(result, "down", down ? KV_TRUE : KV_FALSE);
    dc_dict_put(result, "shift", shift ? KV_TRUE : KV_FALSE);
    return result;
}

KFN_DESC(trama_copy) { return "Puts a text in the clipboard, with a window open: copy(text) gives true if it could"; }
KFN_FUN(trama_copy) {
    (void)self;
    (void)ctx;
    KValue text = kfn_arg(args, 0);
    if (!dc_is_string(text)) {
        TK_ERROR("trama.copy: the argument must be a text\n");
        return KV_FALSE;
    }
    return trama_app_copy(dc_string_chars(text)) ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_replay) {
    return "Restarts the animate-* and enter= animations of the element with that id and everything inside it, "
           "as if it appeared again (next frame)";
}
KFN_FUN(trama_replay) {
    (void)self;
    (void)ctx;
    KValue id = kfn_arg(args, 0);
    if (!dc_is_string(id) || dc_string_chars(id)[0] == '\0') {
        TK_ERROR("trama.replay: usage: trama.replay(\"id\")\n");
        return KV_FALSE;
    }
    trama_animation_replay(dc_string_chars(id));
    return KV_TRUE;
}

KFN_DESC(trama_scroll) {
    return "Moves the <scroll> with that id: scroll(id, \"top\" | \"bottom\" | pixels). It is done after the next "
           "draw, so it counts what the same event added";
}
KFN_FUN(trama_scroll) {
    (void)self;
    (void)ctx;
    KValue id = kfn_arg(args, 0), to = kfn_arg(args, 1);
    const char* name = dc_is_string(id) ? dc_string_chars(id) : "";
    const char* place = dc_is_string(to) ? dc_string_chars(to) : "";
    double pixels = kv_is_number(to) ? kv_to_number(to) : -1.0;
    bool top = strcmp(place, "top") == 0, bottom = strcmp(place, "bottom") == 0;
    if (!name[0] || !(top || bottom || (isfinite(pixels) && pixels >= 0.0))) {
        TK_ERROR("trama.scroll: usage: trama.scroll(\"id\", \"top\" | \"bottom\" | pixels)\n");
        return KV_FALSE;
    }
    trama_ui_scroll_to(name, top ? TRAMA_SCROLL_TOP : bottom ? TRAMA_SCROLL_BOTTOM : TRAMA_SCROLL_PIXELS,
                       (float)pixels);
    return KV_TRUE;
}

KFN_DESC(trama_each) { return "Calls component(item, index) for each item and returns the array of results"; }
KFN_FUN(trama_each) {
    (void)self;
    KValue list = kfn_arg(args, 0), component = kfn_arg(args, 1);
    if (!dc_is_array(list) || !vm_is_callable(component)) {
        TK_ERROR("trama.each: usage: trama.each(list, component)\n");
        return KV_NULL;
    }
    uint32_t n = dc_array_len(list);
    KValue result = dc_array_new(n);
    for (uint32_t i = 0; i < n; i++) {
        KValue call_args[2] = { dc_array_get(list, i), kv_int(i) };
        KValue item = vm_call(kctx_vm(ctx), component, call_args, 2);
        if (!kv_is_null(item)) dc_array_push(result, item);
        dc_release(item);
    }
    return result;
}

KFN_DESC(trama_markup) { return "Returns the view document as .trama text"; }
KFN_FUN(trama_markup) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.markup")) return KV_NULL;
    char error[512] = { 0 };
    TkDocument* document = build_once(ctx, kfn_arg(args, 0), error, sizeof error);
    if (!document) {
        TK_ERROR("trama.markup: %s\n", error);
        return KV_NULL;
    }
    char* text = tk_document_markup(document);
    KValue result = dc_string_new(text ? text : "");
    free(text);
    tk_document_destroy(document);
    return result;
}

// ---------------------------------------------------------------------------
// trama.parse(texto, ruta): el marcado de un .trama como objeto de Trama.
// Se comprueba igual que un archivo (etiquetas, utilidades, <context>,
// acciones y bind); las rutas (<image src>, <outlet>) son relativas a `ruta`
// (relativa al script; por defecto, el propio script). Si no vale devuelve
// {error: "...", line: N} (line 0 si el error no es de una línea).

static KValue parsed_node(const MarkupNode* node) {
    char error[8];
    return tk_markup_value(NULL, node, error, sizeof error);
}

static KValue parse_error(const char* message, unsigned line) {
    KValue result = dc_tree_new();
    kfn_put(result, "error", dc_string_new(message));
    dc_dict_put(result, "line", kv_int((int64_t)line));
    return result;
}

// Error de trama_page_prepare: "ruta: detalle", "ruta:N: detalle" o
// "ruta: etiqueta:N: detalle". Devuelve el detalle y deja la línea en *line.
static const char* error_detail(const char* error, const char* path, unsigned* line) {
    *line = 0;
    size_t n = strlen(path);
    const char* at = n && strncmp(error, path, n) == 0 ? error + n : error;
    for (int round = 0; round < 2; round++) {
        if (*at == ':' && at[1] >= '0' && at[1] <= '9') {
            char* end = NULL;
            unsigned long number = strtoul(at + 1, &end, 10);
            if (end && *end == ':') {
                *line = (unsigned)number;
                at = end + 1;
            }
        }
        while (*at == ':' || *at == ' ') at++;
        // "etiqueta:N:" (errores de las acciones y de bind)
        const char* word = at;
        while ((*word >= 'a' && *word <= 'z') || *word == '-') word++;
        if (word == at || *word != ':') break;
        at = word;
    }
    return at;
}

KFN_DESC(trama_parse) { return "Parses .trama markup into a Trama object, or {error, line} if it is not valid"; }
KFN_FUN(trama_parse) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.parse")) return parse_error(DAEMON_ERROR, 0);
    KValue text = kfn_arg(args, 0);
    if (!dc_is_string(text)) return parse_error("trama.parse needs the markup text", 0);
    // Ruta base: la del script, o la que se pida relativa a su carpeta.
    char path[TRAMA_PAGE_PATH_LENGTH];
    const char* base = kfn_text(args, 1);
    if (!base) snprintf(path, sizeof path, "%s", script_path(ctx));
    else if (!kvm_path(kctx_vm(ctx), base, path, sizeof path)) return parse_error("the path is too long", 0);
    // Sin <ui> de raíz se envuelve (en la misma línea: los números no cambian)
    // y se devuelve lo de dentro.
    const char* source = dc_string_chars(text);
    const char* start = source;
    while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r') start++;
    bool wrapped = strncmp(start, "<ui", 3) != 0 ||
                   (start[3] != '>' && start[3] != ' ' && start[3] != '\n' && start[3] != '/');
    size_t length = strlen(source) + (wrapped ? 9 : 0);
    TramaPage* page = calloc(1, sizeof *page);
    if (!page || !(page->source = malloc(length + 1))) {
        free(page);
        return parse_error("out of memory parsing the markup", 0);
    }
    snprintf(page->source, length + 1, wrapped ? "<ui>%s</ui>" : "%s", source);
    snprintf(page->path, sizeof page->path, "%s", path);
    KValue result;
    char error[512] = { 0 };
    bool parsed = markup_parse(&page->document, page->source, length);
    if (!parsed || !markup_validate(&page->document)) {
        result = parse_error(page->document.error, page->document.error_line);
    } else if (!trama_page_prepare(page, error, sizeof error)) {
        unsigned line = 0;
        const char* detail = error_detail(error, page->path, &line);
        result = parse_error(detail, line);
    } else if (!wrapped) {
        result = parsed_node(page->document.root);
    } else {
        // Un solo elemento: ese; varios, un arreglo (se usa igual como hijos).
        const MarkupNode* first = page->document.root->children;
        if (first && !first->next) {
            result = parsed_node(first);
        } else {
            result = dc_array_new(4);
            for (const MarkupNode* child = first; child; child = child->next) {
                KValue item = parsed_node(child);
                dc_array_push(result, item);
                dc_release(item);
            }
        }
    }
    trama_page_destroy(page);
    free(page);
    return result;
}

// trama.load(fuente) y trama.components(fuente): fuente es la ruta de un
// .trama (relativa al script) o el marcado (si empieza por '<').

KFN_DESC(trama_load) {
    return "Loads a .trama page (path or markup) as a view of the program, with its components; trama.load(page, {name: value}) fills {name}; {error, line} if it fails";
}
KFN_FUN(trama_load) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.load")) return parse_error(DAEMON_ERROR, 0);
    char error[512] = { 0 };
    unsigned line = 0;
    KValue result = tk_load(kctx_vm(ctx), kfn_arg(args, 0), kfn_arg(args, 1), error, sizeof error, &line);
    return kv_is_null(result) ? parse_error(error, line) : result;
}

KFN_DESC(trama_components) {
    return "The <component> elements of a .trama file (path or markup) as tags for the program: {Name: component}";
}
KFN_FUN(trama_components) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.components")) return parse_error(DAEMON_ERROR, 0);
    char error[512] = { 0 };
    unsigned line = 0;
    KValue result = tk_components(kctx_vm(ctx), kfn_arg(args, 0), error, sizeof error, &line);
    return kv_is_null(result) ? parse_error(error, line) : result;
}

KFN_DESC(trama_validate) {
    return "Checks a view without printing: {ok: true}, or {ok: false, error} with where the element was written";
}
KFN_FUN(trama_validate) {
    (void)self;
    char error[512] = { 0 };
    bool ok = kfn_outside_daemon(ctx, "trama.validate");
    TkDocument* document = ok ? build_once(ctx, kfn_arg(args, 0), error, sizeof error) : NULL;
    if (!ok) snprintf(error, sizeof error, "%s", DAEMON_ERROR);
    KValue result = dc_tree_new();
    dc_dict_put(result, "ok", document ? KV_TRUE : KV_FALSE);
    if (document) {
        tk_document_destroy(document);
    } else {
        kfn_put(result, "error", dc_string_new(error[0] ? error : "the view could not be built"));
    }
    return result;
}

KFN_DESC(trama_check) { return "true if the view is a valid Trama document (otherwise explains the error)"; }
KFN_FUN(trama_check) {
    (void)self;
    if (!kfn_outside_daemon(ctx, "trama.check")) return KV_FALSE;
    char error[512] = { 0 };
    TkDocument* document = build_once(ctx, kfn_arg(args, 0), error, sizeof error);
    if (!document) {
        TK_ERROR("trama.check: %s\n", error);
        return KV_FALSE;
    }
    tk_document_destroy(document);
    return KV_TRUE;
}
