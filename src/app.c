#include "app.h"

#include "animation.h"
#include "audio.h"
#include "backend.h"
#include "gl_layer.h"
#include "hyprland.h"
#include "png_writer.h"
#include "renderer.h"
#include "theme.h"
#include "ui.h"
#include "video.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

const char *trama_app_find_font(void) {
    const char *configured_path = getenv("TRAMA_FONT");
    if (configured_path) {
        return configured_path;
    }
    const char *theme_font = trama_theme_get()->font_path;
    if (theme_font[0]) {
        return theme_font;
    }
    static const char *const candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/gnu-free/FreeSans.otf"
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (access(candidates[i], R_OK) == 0) {
            return candidates[i];
        }
    }
    return NULL;
}

static void reset_frame_events(TramaEventState *events) {
    events->mouse_pressed = false;
    events->mouse_released = false;
    events->mouse_clicked = false;
    events->wheel_moved = false;
    events->key_pressed = false;
    events->key_released = false;
    events->window_resized = false;
    events->backspace = false;
    events->delete_forward = false;
    events->select_all = false;
    events->move_left = false;
    events->move_right = false;
    events->move_home = false;
    events->move_end = false;
    events->move_up = false;
    events->move_down = false;
    events->newline = false;
    events->tab = false;
    events->shift_down = false;
    events->ctrl_down = false;
    events->alt_down = false;
    events->key_typed = false;
    events->key_name[0] = '\0';   // cada fotograma, la suya (onkey no repite una vieja)
    events->copy = false;
    events->cut = false;
    events->paste = false;
    events->mouse_down = false;
    events->right_pressed = false;
    events->mouse_moved = false;
    for (int i = 0; i < 3; i++) events->buttons[i].pressed = events->buttons[i].released = false;   // down sigue
    events->wheel_delta = (Clay_Vector2){ 0.0f, 0.0f };
    events->text_input[0] = '\0';
    events->paste_text[0] = '\0';
    events->input_error[0] = '\0';
}

static void position_context_menu(
    TramaContextMenu *menu,
    int x,
    int y,
    int window_width,
    int window_height
) {
    int max_x = window_width - menu->width;
    int max_y = window_height - trama_context_menu_height(menu);
    menu->x = x < 0 ? 0 : (x > max_x ? (max_x > 0 ? max_x : 0) : x);
    menu->y = y < 0 ? 0 : (y > max_y ? (max_y > 0 ? max_y : 0) : y);
}

// Rellena el menú con las opciones que pone la app: las de la etiqueta con
// `menu` más interior bajo el ratón o, si no hay, las de la ventana.
// Devuelve el documento que las atenderá (NULL si no hay ninguna: no se abre).
static TramaScope *fill_context_menu(TramaContextMenu *menu, TramaScope *window_scope, TramaRenderer *renderer) {
    menu->row_count = 0;
    TramaMenuItem items[TRAMA_MENU_MAX_ITEMS];
    size_t count = 0;
    TramaScope *scope = NULL;
    const char *value = NULL, *element_id = NULL;
    if (trama_ui_menu_target(&value, &element_id, &scope) && scope && scope->menu.open) {
        count = scope->menu.open(scope->menu.self, value, element_id, items, TRAMA_MENU_MAX_ITEMS);
    }
    if (count == 0) {   // ninguna etiqueta con menú (o vacío): el de la ventana
        scope = window_scope;
        count = scope && scope->menu.open ? scope->menu.open(scope->menu.self, NULL, NULL, items,
                                                             TRAMA_MENU_MAX_ITEMS) : 0;
    }
    if (count > TRAMA_MENU_MAX_ITEMS) count = TRAMA_MENU_MAX_ITEMS;
    menu->width = TRAMA_CONTEXT_MENU_WIDTH;
    Clay_TextElementConfig config = { .fontSize = (uint16_t)trama_theme_get()->context_item_size };
    for (size_t i = 0; i < count; i++) {
        TramaMenuRow *row = &menu->rows[menu->row_count++];
        *row = (TramaMenuRow){ .separator = items[i].separator, .disabled = items[i].disabled };
        snprintf(row->label, sizeof row->label, "%s", items[i].label);
        // Ancho: el mínimo o lo que ocupe la opción más larga.
        size_t length = strlen(row->label);
        if (row->separator || !length || !renderer) continue;
        Clay_StringSlice text = { .length = (int32_t)length, .chars = row->label, .baseChars = row->label };
        int needed = (int)trama_renderer_measure_text(text, &config, renderer).width + 3 * TRAMA_CONTEXT_MENU_PADDING;
        if (needed > menu->width) menu->width = needed;
    }
    if (menu->width > TRAMA_CONTEXT_MENU_MAX_WIDTH) menu->width = TRAMA_CONTEXT_MENU_MAX_WIDTH;
    return count > 0 ? scope : NULL;
}

static void activate_context_menu_item(TramaContextMenu *menu, TramaScope *menu_scope) {
    int row = trama_context_menu_row_at(menu, menu->mouse_x, menu->mouse_y);
    menu->visible = false;
    if (row >= 0 && menu_scope && menu_scope->menu.choose) menu_scope->menu.choose(menu_scope->menu.self, (size_t)row);
}

// Densidad de la pantalla: píxeles reales por unidad del layout, la que da
// el backend. TRAMA_SCALE la fija a mano (p. ej. en X11, donde SDL no la informa).
static float display_scale(float measured) {
    const char *configured = getenv("TRAMA_SCALE");
    if (configured && configured[0]) {
        char *end = NULL;
        float value = strtof(configured, &end);
        if (end && *end == '\0' && value >= 0.5f && value <= 4.0f) {
            return value;
        }
    }
    return measured;
}

// ============================================================================
// Ventana y bucle principal
// ============================================================================

typedef struct {
    TramaBackend *backend;        // la ventana (backend.h)
    TramaRenderer renderer;
    TramaAudio audio;
    TramaContextMenu context_menu;
    bool menu_requested;          // clic derecho: el menú se abre tras construir el frame
    int menu_request_x, menu_request_y;
    bool right_down;              // el botón derecho está pulsado
    TramaScope *menu_scope;       // quien atiende las opciones de la app del menú abierto
    // Lo que pinta debajo de la interfaz (NULL: nada). gl_layer, solo con la GPU.
    const TramaLayer *layer;
    TramaGlLayer *gl_layer;
    TramaLayerFrame layer_frame;
    bool layer_open;
    const TramaDocumentSource *source;
    TramaFrameStats frame_stats;  // visor de fotogramas (fps, TRAMA_FPS, F3)
    TramaEventState events;
    Clay_Vector2 scroll_delta;
    bool suppress_left_release;   // el clic que cerró el menú no llega a la interfaz
    bool menu_blocks_ui;          // en este frame el menú se queda el ratón
    int window_width;
    int window_height;
    float window_scale;
    bool fullscreen;              // Ctrl+Q cierra (no hay botón de cerrar)
    bool idle;                    // el último frame no cambió nada en pantalla
    bool capture_now;             // GPU: leer este frame para la captura
    uint32_t *captured;           // lo leído (GPU); con la CPU, renderer.pixels
    TramaCursor cursor;           // el que tiene puesto la ventana
    // TRAMA_INPUT: ratón grabado para las pruebas (ver load_input_script).
    struct {
        struct InputStep { unsigned long frame; char action; float x, y; char text[64]; unsigned mods; } *steps;
        size_t count, next;
        bool active, down;
        int x, y;
        unsigned mods;            // los del último paso del ratón (MOD_*)
    } script;
    bool pointer_known;           // el sitio del ratón en el fotograma anterior
    int pointer_x, pointer_y;
} TramaApp;

static void app_close(TramaApp *app) {
    free(app->script.steps);
    if (app->layer_open && app->layer->close) app->layer->close(app->layer->self);
    app->layer_open = false;
    trama_gl_layer_close(app->gl_layer);
    app->gl_layer = NULL;
    trama_ui_destroy();
    trama_renderer_destroy(&app->renderer);
    if (app->backend) app->backend->ops->close(app->backend);
    app->backend = NULL;
}

// Tamaño y escala de la ventana ahora.
static void read_window_size(TramaApp *app) {
    float scale = 1.0f;
    app->backend->ops->size(app->backend, &app->window_width, &app->window_height, &scale);
    app->window_scale = display_scale(scale);
}

static void *layer_gl_proc(void *host, const char *name) {
    TramaBackend *backend = host;
    return backend->ops->gl_proc(backend, name);
}

// La capa (trama_layer.h): con la GPU, la interfaz pasa a pintarse en su
// textura. false (con el motivo) si falla.
static bool open_layer(TramaApp *app, const TramaLayer *layer) {
    char error[256] = { 0 };
    bool gpu = app->renderer.gpu && app->backend->ops->gl_proc;
    if (gpu) {
        app->gl_layer = trama_gl_layer_open(layer_gl_proc, app->backend, error, sizeof error);
        if (!app->gl_layer) {
            fprintf(stderr, "%s\n", error);
            return false;
        }
    }
    app->layer = layer;
    app->layer_open = layer->open(layer->self, gpu ? layer_gl_proc : NULL, app->backend, error, sizeof error);
    if (!app->layer_open) {
        fprintf(stderr, "%s\n", error);
        return false;
    }
    if (!gpu) return true;
    TramaRenderer *renderer = &app->renderer;
    renderer->transparent = true;   // debajo está la capa
    renderer->gl_framebuffer = trama_gl_layer_framebuffer(app->gl_layer);
    if (trama_gl_layer_resize(app->gl_layer, renderer->pixel_width, renderer->pixel_height) &&
        trama_renderer_resize(renderer, renderer->width, renderer->height, renderer->scale)) return true;
    fprintf(stderr, "Could not draw the interface over the layer\n");
    return false;
}

// Abre la ventana (con el backend: el de SDL si no se da otro), el renderer
// y la interfaz. false (con el motivo) si falla; el backend queda cerrado.
static bool app_open(TramaApp *app, const TramaWindowOptions *options, const char *font_path,
                     TramaBackend *backend) {
    app->backend = backend ? backend : trama_backend_sdl_open(options);
    if (!app->backend) return false;
    app->fullscreen = options->fullscreen;
    trama_frame_stats_init(&app->frame_stats, options->show_fps);
    read_window_size(app);
    // Con la GPU si el backend dio un contexto de OpenGL; si ThorVG no puede
    // usarlo, con la CPU en la misma ventana.
    TramaBackend *b = app->backend;
    void *gl = b->ops->gl_context ? b->ops->gl_context(b) : NULL;
    bool ready = gl && trama_renderer_initialize_gl(&app->renderer, font_path, app->window_width,
                                                    app->window_height, app->window_scale, gl);
    if (gl && !ready) {
        trama_renderer_destroy(&app->renderer);
        fprintf(stderr, "Trama: the GPU renderer could not start; drawing with the CPU\n");
        if (!b->ops->gl_fallback || !b->ops->gl_fallback(b)) {
            fprintf(stderr, "Could not draw with the CPU either: %s\n", b->ops->error(b));
            app_close(app);
            return false;
        }
        read_window_size(app);
    }
    if (!ready && !trama_renderer_initialize(&app->renderer, font_path, app->window_width, app->window_height,
                                             app->window_scale)) {
        fprintf(stderr, "Could not load the graphics resources or the font: %s\n", font_path);
        app_close(app);
        return false;
    }
    if (app->frame_stats.log) {
        fprintf(stderr, "Trama: drawing with the %s\n", app->renderer.gpu ? "GPU (OpenGL)" : "CPU");
    }
    app->renderer.frame_stats = &app->frame_stats;
    app->renderer.transparent = options->transparent;
    if (options->font_mono) {
        snprintf(app->renderer.font_mono, sizeof app->renderer.font_mono, "%s", options->font_mono);
    }
    if (!trama_ui_initialize(app->window_width, app->window_height, trama_renderer_measure_text, &app->renderer)) {
        fprintf(stderr, "Could not start the interface system\n");
        app_close(app);
        return false;
    }
    if (options->layer && !open_layer(app, options->layer)) {
        app_close(app);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- eventos

// Un botón que se pulsa o se suelta, para onmousedown y onmouseup (buttons).
static void note_button(TramaApp *app, int index, bool down, int x, int y) {
    TramaMouseButton *button = &app->events.buttons[index];
    if (!down && !button->down) return;   // se pulsó en otro sitio (el menú)
    button->down = down;
    Clay_Vector2 at = { (float)x, (float)y };
    if (down) {
        button->pressed = true;
        button->pressed_at = at;
    } else {
        button->released = true;
        button->released_at = at;
    }
}

static void on_left_button_down(TramaApp *app, int x, int y) {
    if (app->context_menu.visible) {
        app->context_menu.mouse_x = x;
        app->context_menu.mouse_y = y;
        activate_context_menu_item(&app->context_menu, app->menu_scope);
        app->menu_scope = NULL;
        app->menu_blocks_ui = true;
        app->suppress_left_release = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_pressed = true;
        app->events.mouse_clicked = true;
        note_button(app, 0, true, x, y);
    }
}

static void on_left_button_up(TramaApp *app, int x, int y) {
    note_button(app, 0, false, x, y);
    if (app->suppress_left_release) {
        app->suppress_left_release = false;
        app->menu_blocks_ui = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_released = true;
    }
}

// Clic derecho: se pide el menú. Se abre después de construir el frame
// (open_requested_menu), cuando ya se sabe qué etiqueta hay bajo el clic.
static void request_context_menu(TramaApp *app, int x, int y) {
    app->context_menu.visible = false;   // otro clic derecho con el menú abierto: uno nuevo
    app->menu_scope = NULL;
    app->menu_requested = true;
    app->menu_request_x = x;
    app->menu_request_y = y;
}

static void open_requested_menu(TramaApp *app, TramaScope *window_scope) {
    if (!app->menu_requested) return;
    // En un <selection> el botón derecho también dibuja el rectángulo: el menú
    // espera a que se suelte sin moverse.
    TramaSelecting selecting = trama_ui_selecting();
    if (selecting == TRAMA_SELECTING_PENDING) return;
    if (selecting == TRAMA_SELECTING_DRAGGING) {
        app->menu_requested = false;
        return;
    }
    app->menu_requested = false;
    app->menu_scope = fill_context_menu(&app->context_menu, window_scope, &app->renderer);
    if (!app->menu_scope) return;   // la app no puso opciones: no hay menú
    TramaContextMenu *menu = &app->context_menu;
    menu->visible = true;
    position_context_menu(menu, app->menu_request_x, app->menu_request_y, app->window_width, app->window_height);
}

static void on_right_button(TramaApp *app, bool down, int x, int y) {
    app->right_down = down;
    // Con un menú abierto, el clic es para cambiarlo de sitio, no para la interfaz.
    if (!down || (!app->context_menu.visible && !app->menu_blocks_ui)) note_button(app, 2, down, x, y);
    if (!down) return;
    app->events.right_pressed = true;
    request_context_menu(app, x, y);
}

static void on_middle_button(TramaApp *app, bool down, int x, int y) {
    if (!down || (!app->context_menu.visible && !app->menu_blocks_ui)) note_button(app, 1, down, x, y);
}

// Ctrl+V: el texto del portapapeles (o el motivo por el que no se pudo).
static void paste_clipboard(TramaBackend *backend, TramaEventState *events) {
    char *clipboard_text = backend->ops->clipboard_get(backend);
    if (!clipboard_text) {
        snprintf(events->input_error, sizeof(events->input_error), "could not read the clipboard: %s",
                 backend->ops->error(backend));
    } else if (strlen(clipboard_text) >= sizeof(events->paste_text)) {
        snprintf(events->input_error, sizeof(events->input_error), "the pasted text is too long (up to %zu bytes)",
                 sizeof(events->paste_text) - 1);
    } else {
        snprintf(events->paste_text, sizeof(events->paste_text), "%s", clipboard_text);
        events->paste = true;
    }
    free(clipboard_text);
}

// Las teclas de la capa: también con un menú abierto, para que ninguna se
// quede pulsada.
static void layer_key(const TramaApp *app, const char *name, bool down) {
    if (app->layer && app->layer->key) app->layer->key(app->layer->self, name, down);
}

static bool navigate(const TramaApp *app, int direction) {
    return app->source && app->source->navigate && app->source->navigate(app->source->self, direction);
}

static void on_key_down(TramaApp *app, const TramaInput *key) {
    // Alt+Izquierda y Alt+Derecha: atrás y adelante, como en un navegador.
    if (key->alt && !key->ctrl && !key->shift && (key->key == TRAMA_KEY_LEFT || key->key == TRAMA_KEY_RIGHT) &&
        navigate(app, key->key == TRAMA_KEY_LEFT ? -1 : 1)) return;
    TramaEventState *events = &app->events;
    bool initial_press = !key->repeat;
    events->key_pressed |= initial_press;
    events->key_typed = true;
    snprintf(events->key_name, sizeof(events->key_name), "%s", key->name);
    switch (key->key) {
        case TRAMA_KEY_BACKSPACE: events->backspace = true; break;
        case TRAMA_KEY_DELETE:    events->delete_forward = true; break;
        case TRAMA_KEY_LEFT:      events->move_left = true; break;
        case TRAMA_KEY_RIGHT:     events->move_right = true; break;
        case TRAMA_KEY_HOME:      events->move_home = true; break;
        case TRAMA_KEY_END:       events->move_end = true; break;
        case TRAMA_KEY_UP:        events->move_up = true; break;
        case TRAMA_KEY_DOWN:      events->move_down = true; break;
        case TRAMA_KEY_ENTER:     events->newline = true; break;
        case TRAMA_KEY_TAB:       events->tab = true; break;
        default: break;
    }
    events->shift_down = key->shift;
    events->ctrl_down = key->ctrl;
    events->alt_down = key->alt;
    if (!initial_press || !key->ctrl) return;
    if (key->key == TRAMA_KEY_A) events->select_all = true;
    else if (key->key == TRAMA_KEY_C) events->copy = true;
    else if (key->key == TRAMA_KEY_X) events->cut = true;
    else if (key->key == TRAMA_KEY_V) paste_clipboard(app->backend, events);
}

static void on_text_input(TramaEventState *events, const char *text) {
    size_t current_length = strlen(events->text_input);
    size_t input_length = strlen(text);
    if (current_length + input_length >= sizeof(events->text_input)) {
        snprintf(events->input_error, sizeof(events->input_error), "too much text received in one frame");
    } else {
        memcpy(events->text_input + current_length, text, input_length + 1);
    }
}

// TRAMA_INPUT=archivo: el ratón de las pruebas, sin ratón de verdad. Cada
// línea, «fotograma acción x y»: move (mover), down y up (botón izquierdo
// en x, y), middledown, middleup, rightdown y rightup (los otros) o wheel (rueda: x, y es cuánto), con
// Shift+, Ctrl+ o Alt+ delante si están pulsadas (Ctrl+down 10 20). Y el teclado: «fotograma key
// NOMBRE» (el nombre de SDL: Tab, Return, Space, Backspace; Shift+Tab, Ctrl+Shift+V),
// «fotograma hold NOMBRE» y «release NOMBRE» (dejarla pulsada: juegos) y
// «fotograma type texto». # empieza un comentario.
//   10 move 120 80
//   12 down 120 80
//   15 move 200 80
//   18 up 200 80
//   20 type hello
enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4 };

// Quita los modificadores de delante («Ctrl+Shift+»).
static unsigned read_modifiers(const char **name) {
    static const char *const prefixes[] = { "Shift+", "Ctrl+", "Alt+" };
    unsigned mods = 0;
    for (size_t i = 0; i < 3;) {
        size_t length = strlen(prefixes[i]);
        if (strncmp(*name, prefixes[i], length) == 0) {
            mods |= 1u << i;
            *name += length;
            i = 0;
        } else {
            i++;
        }
    }
    return mods;
}

static void load_input_script(TramaApp *app) {
    const char *path = getenv("TRAMA_INPUT");
    if (!path || !*path) return;
    FILE *file = fopen(path, "r");
    if (!file) {
        fprintf(stderr, "TRAMA_INPUT: could not open %s\n", path);
        return;
    }
    char line[256];
    unsigned number = 0;
    while (fgets(line, sizeof line, file)) {
        number++;
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        unsigned long frame;
        char written[40];
        float x = 0.0f, y = 0.0f;
        int read = sscanf(line, "%lu %39s %f %f", &frame, written, &x, &y);
        if (read <= 0) continue;
        const char *action = read >= 2 ? written : "";
        unsigned mods = read_modifiers(&action);
        struct InputStep typed = { .frame = frame };
        if (!mods && (strcmp(action, "key") == 0 || strcmp(action, "type") == 0 ||
                          strcmp(action, "hold") == 0 || strcmp(action, "release") == 0) &&
            sscanf(line, "%*u %*s %63[^\n]", typed.text) == 1) {
            typed.action = action[0];
            struct InputStep *more = realloc(app->script.steps, (app->script.count + 1) * sizeof *more);
            if (!more) break;
            app->script.steps = more;
            app->script.steps[app->script.count++] = typed;
            continue;
        }
        char kind = strcmp(action, "move") == 0 ? 'm' : strcmp(action, "down") == 0 ? 'd' :
                    strcmp(action, "rightdown") == 0 ? 'D' : strcmp(action, "rightup") == 0 ? 'U' :
                    strcmp(action, "middledown") == 0 ? 'M' : strcmp(action, "middleup") == 0 ? 'N' :
                    strcmp(action, "up") == 0 ? 'u' : strcmp(action, "wheel") == 0 ? 'w' : 0;
        if (read < 4 || !kind) {
            fprintf(stderr, "TRAMA_INPUT: %s:%u: expected 'frame move|down|up|middledown|middleup|rightdown|rightup|wheel x y', 'frame key|hold|release NAME' or "
                            "'frame type TEXT'\n", path, number);
            continue;
        }
        struct InputStep *grown = realloc(app->script.steps, (app->script.count + 1) * sizeof *grown);
        if (!grown) break;
        app->script.steps = grown;
        app->script.steps[app->script.count++] = (struct InputStep){ frame, kind, x, y, "", mods };
    }
    fclose(file);
    app->script.active = app->script.count > 0;
}

static void play_key(TramaApp *app, const char *name) {
    TramaInput key = { .type = TRAMA_INPUT_KEY_DOWN };
    unsigned mods = read_modifiers(&name);
    key.shift = mods & MOD_SHIFT;
    key.ctrl = mods & MOD_CTRL;
    key.alt = mods & MOD_ALT;
    static const struct { const char *name; TramaKey key; } keys[] = {
        { "Tab", TRAMA_KEY_TAB }, { "Return", TRAMA_KEY_ENTER }, { "Backspace", TRAMA_KEY_BACKSPACE },
        { "Delete", TRAMA_KEY_DELETE }, { "Left", TRAMA_KEY_LEFT }, { "Right", TRAMA_KEY_RIGHT },
        { "Up", TRAMA_KEY_UP }, { "Down", TRAMA_KEY_DOWN }, { "Home", TRAMA_KEY_HOME }, { "End", TRAMA_KEY_END },
        { "A", TRAMA_KEY_A }, { "C", TRAMA_KEY_C }, { "X", TRAMA_KEY_X }, { "V", TRAMA_KEY_V },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (strcmp(name, keys[i].name) == 0) key.key = keys[i].key;
    }
    snprintf(key.name, sizeof key.name, "%s", name);
    on_key_down(app, &key);
    if (strcmp(name, "Space") == 0) on_text_input(&app->events, " ");
}

// Lo que toca en este fotograma del ratón y el teclado grabados.
static void play_input_script(TramaApp *app, unsigned long frame) {
    while (app->script.next < app->script.count && app->script.steps[app->script.next].frame <= frame) {
        const struct InputStep *step = &app->script.steps[app->script.next++];
        if (step->action != 'k' && step->action != 't' && step->action != 'h' && step->action != 'r') {
            app->script.mods = step->mods;
        }
        if (step->action == 'w') {
            app->scroll_delta = (Clay_Vector2){ step->x, step->y };
            app->events.wheel_moved = true;
            app->events.wheel_delta = app->scroll_delta;
            continue;
        }
        if (step->action == 'h' || step->action == 'r') {
            layer_key(app, step->text, step->action == 'h');
            continue;
        }
        if (step->action == 'k' || step->action == 't') {
            if (step->action == 'k') {
                play_key(app, step->text);
                layer_key(app, step->text, true);
                layer_key(app, step->text, false);
            }
            else on_text_input(&app->events, step->text);
            continue;
        }
        app->script.x = (int)step->x;
        app->script.y = (int)step->y;
        if (step->action == 'd') {
            app->script.down = true;
            on_left_button_down(app, app->script.x, app->script.y);
        } else if (step->action == 'u') {
            app->script.down = false;
            on_left_button_up(app, app->script.x, app->script.y);
        } else if (step->action == 'M' || step->action == 'N') {
            on_middle_button(app, step->action == 'M', app->script.x, app->script.y);
        } else if (step->action == 'D' || step->action == 'U') {
            on_right_button(app, step->action == 'D', app->script.x, app->script.y);
        }
    }
}

// Un evento de entrada del backend. false si hay que cerrar.
static bool on_input(TramaApp *app, const TramaInput *input) {
    bool ui_free = !app->context_menu.visible && !app->menu_blocks_ui;
    if (input->type == TRAMA_INPUT_KEY_DOWN && !input->repeat) layer_key(app, input->name, true);
    if (input->type == TRAMA_INPUT_KEY_UP) layer_key(app, input->name, false);
    switch (input->type) {
        case TRAMA_INPUT_QUIT:
            return false;
        case TRAMA_INPUT_RESIZED:
            app->events.window_resized = true;
            break;
        case TRAMA_INPUT_EXPOSED:
            app->renderer.redraw_all = true;
            break;
        case TRAMA_INPUT_WHEEL:
            if (!app->context_menu.visible) {
                Clay_Vector2 delta = { input->dx, input->dy };
                if (input->add) {   // dos dedos: se suma lo de todo el frame
                    delta.x += app->scroll_delta.x;
                    delta.y += app->scroll_delta.y;
                }
                app->scroll_delta = delta;
                app->events.wheel_moved = true;
                app->events.wheel_delta = app->scroll_delta;
            }
            break;
        case TRAMA_INPUT_BUTTON_DOWN:
            if (input->button == TRAMA_BUTTON_LEFT) on_left_button_down(app, input->x, input->y);
            else if (input->button == TRAMA_BUTTON_MIDDLE) on_middle_button(app, true, input->x, input->y);
            else if (input->button == TRAMA_BUTTON_RIGHT) on_right_button(app, true, input->x, input->y);
            else if (ui_free && input->button >= TRAMA_BUTTON_BACK) navigate(app, input->button == TRAMA_BUTTON_BACK ? -1 : 1);
            break;
        case TRAMA_INPUT_BUTTON_UP:
            if (input->button == TRAMA_BUTTON_LEFT) on_left_button_up(app, input->x, input->y);
            else if (input->button == TRAMA_BUTTON_MIDDLE) on_middle_button(app, false, input->x, input->y);
            else if (input->button == TRAMA_BUTTON_RIGHT) on_right_button(app, false, input->x, input->y);
            break;
        case TRAMA_INPUT_KEY_DOWN:
            if (input->key == TRAMA_KEY_F3 && !input->repeat) {
                app->frame_stats.visible = !app->frame_stats.visible;   // visor de fotogramas
            } else if (app->fullscreen && input->key == TRAMA_KEY_Q && input->ctrl) {
                return false;   // a pantalla completa no hay botón de cerrar
            } else if (input->key == TRAMA_KEY_ESCAPE && app->context_menu.visible) {
                app->context_menu.visible = false;
                app->menu_scope = NULL;
                app->menu_blocks_ui = true;
            } else if (ui_free) {
                on_key_down(app, input);
            }
            break;
        case TRAMA_INPUT_KEY_UP:
            if (ui_free) {
                app->events.key_released = true;
                snprintf(app->events.key_name, sizeof(app->events.key_name), "%s", input->name);
            }
            break;
        case TRAMA_INPUT_TEXT:
            if (ui_free) on_text_input(&app->events, input->text);
            break;
    }
    return true;
}

// Lee los eventos del frame. false si se cerró la ventana.
static bool poll_events(TramaApp *app) {
    bool running = true;
    TramaInput input;
    while (app->backend->ops->next_input(app->backend, &input)) {
        if (!on_input(app, &input)) running = false;
    }
    return running;
}

// ---------------------------------------------------------------- frame

// Ajusta el renderer si cambió el tamaño de la ventana o la escala (HiDPI).
static bool follow_window_size(TramaApp *app) {
    read_window_size(app);
    if (app->window_width == app->renderer.width && app->window_height == app->renderer.height &&
        fabsf(app->window_scale - app->renderer.scale) <= 0.001f) {
        return true;
    }
    if (trama_renderer_resize(&app->renderer, app->window_width, app->window_height, app->window_scale) &&
        (!app->gl_layer ||
         trama_gl_layer_resize(app->gl_layer, app->renderer.pixel_width, app->renderer.pixel_height))) {
        return true;
    }
    fprintf(stderr, "Could not adapt rendering to the window size.\n");
    return false;
}

// La ventana abierta, para trama_app_pointer y trama_app_copy.
static struct {
    TramaBackend *backend;    // NULL: no hay ninguna
    TramaPointerState pointer;
} open_window;

bool trama_app_pointer(int *x, int *y, bool *down, bool *shift) {
    if (!open_window.backend) return false;
    *x = open_window.pointer.x;
    *y = open_window.pointer.y;
    *down = open_window.pointer.left_down;
    *shift = open_window.pointer.shift;
    return true;
}

bool trama_app_copy(const char *text) {
    return open_window.backend && open_window.backend->ops->clipboard_set(open_window.backend, text);
}

// TRAMA_INPUT: el ratón grabado, con sus modificadores o los del teclado.
static TramaPointerState script_pointer(const TramaApp *app, const TramaPointerState *real) {
    unsigned mods = app->script.mods;
    return (TramaPointerState){
        .x = app->script.x, .y = app->script.y, .left_down = app->script.down,
        .shift = real->shift || (mods & MOD_SHIFT), .ctrl = real->ctrl || (mods & MOD_CTRL),
        .alt = real->alt || (mods & MOD_ALT),
    };
}

// Ratón, menú contextual, barras de desplazamiento y rueda.
static void update_pointer(TramaApp *app, int *mouse_x, int *mouse_y) {
    TramaEventState *events = &app->events;
    TramaContextMenu *menu = &app->context_menu;
    TramaPointerState pointer_state = { 0 };
    app->backend->ops->pointer(app->backend, &pointer_state);
    if (app->script.active) {   // TRAMA_INPUT: el ratón grabado manda
        pointer_state = script_pointer(app, &pointer_state);
    }
    open_window.pointer = pointer_state;
    *mouse_x = pointer_state.x;
    *mouse_y = pointer_state.y;
    events->mouse_down = !menu->visible && !app->menu_blocks_ui && pointer_state.left_down;
    events->mouse_shift = pointer_state.shift;
    events->mouse_ctrl = pointer_state.ctrl;
    events->mouse_alt = pointer_state.alt;
    events->mouse_moved = app->pointer_known && !menu->visible && !app->menu_blocks_ui &&
        (pointer_state.x != app->pointer_x || pointer_state.y != app->pointer_y);
    app->pointer_known = true;
    app->pointer_x = pointer_state.x;
    app->pointer_y = pointer_state.y;
    events->right_down = app->right_down;
    trama_ui_filter_pointer_after_navigation(events);
    events->mouse_position = (Clay_Vector2){ (float)*mouse_x, (float)*mouse_y };
    position_context_menu(menu, menu->x, menu->y, app->window_width, app->window_height);
    menu->mouse_x = *mouse_x;
    menu->mouse_y = *mouse_y;
    Clay_Vector2 pointer = menu->visible || app->menu_blocks_ui
        ? (Clay_Vector2){ -1.0f, -1.0f }
        // El centro del píxel: en el borde entre dos filas, Clay daría las dos.
        : (Clay_Vector2){ events->mouse_position.x + 0.5f, events->mouse_position.y + 0.5f };
    Clay_SetPointerState(pointer, events->mouse_down);
    bool scrollbar_captured = trama_ui_handle_scrollbar_input(events);
    if (scrollbar_captured) {
        events->mouse_pressed = false;
        events->mouse_released = false;
        events->mouse_clicked = false;
        events->mouse_moved = false;
    }
    trama_ui_update_scroll_containers(!scrollbar_captured,
                                      menu->visible ? (Clay_Vector2){ 0.0f, 0.0f } : app->scroll_delta,
                                      1.0f / 60.0f);
    app->scroll_delta = (Clay_Vector2){ 0.0f, 0.0f };
}

#define COPY_MAX_LENGTH (4u * 1024u * 1024u)   // lo más que se copia de una vez

static void copy_selection(TramaBackend *backend, const TramaDocumentSource *source) {
    char *selected_text = malloc(COPY_MAX_LENGTH);
    if (!selected_text) return;
    if (trama_ui_copy_selection(source->scope(source->self), selected_text, COPY_MAX_LENGTH) &&
        !backend->ops->clipboard_set(backend, selected_text)) {
        fprintf(stderr, "Could not copy to the clipboard: %s\n", backend->ops->error(backend));
    }
    free(selected_text);
}

typedef enum { FRAME_DRAWN, FRAME_SKIPPED, FRAME_FAILED, FRAME_CLOSE } FrameResult;

static double monotonic_seconds(void);

// Construye la interfaz, deja que el documento se actualice y dibuja.
static FrameResult run_frame(TramaApp *app, const TramaDocumentSource *source) {
    if (!follow_window_size(app)) return FRAME_FAILED;
    int mouse_x = 0, mouse_y = 0;
    double phase_start = monotonic_seconds();
    update_pointer(app, &mouse_x, &mouse_y);

    trama_ui_begin_frame(app->window_width, app->window_height);
    // Ctrl+X: se copia antes de construir (al construir se borra la selección).
    if (app->events.cut) copy_selection(app->backend, source);
    char error[192] = { 0 };
    if (!trama_ui_build(source->program(source->self), &app->events, source->scope(source->self),
                        error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    open_requested_menu(app, source->scope(source->self));
    if (app->events.copy) copy_selection(app->backend, source);
    // resize: con el ratón en una esquina, las flechas de cambiar el tamaño.
    TramaCursor cursor = trama_ui_cursor();
    if (cursor != app->cursor && app->backend->ops->cursor) {
        app->backend->ops->cursor(app->backend, cursor);
        app->cursor = cursor;
    }
    // El tiempo de verdad desde el fotograma anterior (las transiciones de
    // Clay: a 144 Hz no van más rápido que a 60).
    Clay_RenderCommandArray commands = trama_ui_end_frame(trama_animation_frame_delta());
    if (app->renderer.text_measure_failed) {
        fprintf(stderr, "ThorVG could not measure text.\n");
        return FRAME_FAILED;
    }
    double now = monotonic_seconds();
    trama_frame_stats_phase(&app->frame_stats, TRAMA_FRAME_PHASE_LAYOUT, now - phase_start);
    phase_start = now;
    TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
    if (!source->update(source->self, &change, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    if (change == TRAMA_DOCUMENT_CLOSE) return FRAME_CLOSE;
    if (change == TRAMA_DOCUMENT_REPLACED) {   // otra página: se dibuja en el frame siguiente
        trama_ui_reset_page_state();
        trama_renderer_forget_ghosts(&app->renderer);   // lo que se iba era de la página de antes
        app->context_menu.visible = false;     // sus opciones eran de la página de antes
        app->menu_scope = NULL;
        app->menu_requested = false;
        return FRAME_SKIPPED;
    }
    if (change == TRAMA_DOCUMENT_REBUILT) {
        trama_ui_forget_nodes();
    }
    app->context_menu.mouse_x = mouse_x;
    app->context_menu.mouse_y = mouse_y;
    trama_videos_update();
    trama_audio_update(&app->audio);
    trama_frame_stats_phase(&app->frame_stats, TRAMA_FRAME_PHASE_UPDATE, monotonic_seconds() - phase_start);
    if (app->capture_now) app->renderer.redraw_all = true;   // la ventana entera, ahora
    if (!trama_renderer_draw(&app->renderer, commands, &app->context_menu)) {
        fprintf(stderr, "Could not render the frame.\n");
        return FRAME_FAILED;
    }
    if (app->gl_layer) {
        trama_gl_layer_compose(app->gl_layer, app->layer, &app->layer_frame);
        app->renderer.drawn_at = monotonic_seconds();
    }
    if (app->capture_now) {
        // Con la GPU lo pintado está en la ventana: se lee antes de mostrarlo.
        app->capture_now = false;
        TramaBackend *b = app->backend;
        size_t count = (size_t)app->renderer.pixel_width * (size_t)app->renderer.pixel_height;
        uint32_t *pixels = malloc(count * sizeof(*pixels));
        if (pixels && b->ops->read_pixels &&
            b->ops->read_pixels(b, pixels, app->renderer.pixel_width, app->renderer.pixel_height)) {
            free(app->captured);
            app->captured = pixels;
        } else {
            free(pixels);
        }
    }
    phase_start = monotonic_seconds();
    // La capa puede cambiar aunque la interfaz no: siempre se muestra.
    const TramaRegion *changed = app->gl_layer ? NULL : &app->renderer.changed;
    app->idle = changed && (changed->width <= 0 || changed->height <= 0);
    if (!app->backend->ops->present(app->backend, app->renderer.pixels, app->renderer.pixel_width,
                                    app->renderer.pixel_height, changed)) {
        fprintf(stderr, "Could not show the frame: %s\n", app->backend->ops->error(app->backend));
        return FRAME_FAILED;
    }
    trama_frame_stats_phase(&app->frame_stats, TRAMA_FRAME_PHASE_PRESENT, monotonic_seconds() - phase_start);
    return FRAME_DRAWN;
}

// PNG, BMP o QOI según la extensión, con los píxeles reales (HiDPI).
static bool save_capture(const TramaApp *app, const char *path) {
    const uint32_t *pixels = app->renderer.gpu ? app->captured : app->renderer.pixels;
    if (!pixels) {
        fprintf(stderr, "Could not read the frame from the GPU for the capture %s (TRAMA_RENDERER=cpu captures "
                        "without it)\n", path);
        return false;
    }
    if (trama_write_image(path, pixels, app->renderer.pixel_width,
                          app->renderer.pixel_height, (size_t)app->renderer.pixel_width)) {
        return true;
    }
    fprintf(stderr, "Could not save the capture to %s\n", path);
    return false;
}

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// on_frame: dónde está la ventana y cuánto tiempo pasó.
static void report_frame(TramaApp *app, const TramaWindowOptions *options, unsigned long frame,
                         double *last_time) {
    if (!options->on_frame) return;
    TramaFrameInfo info = { 0 };
    info.time = monotonic_seconds();
    info.dt = *last_time > 0.0 ? info.time - *last_time : 0.0;
    *last_time = info.time;
    info.frame = frame;
    info.focused = true;
    app->backend->ops->geometry(app->backend, &info);
    info.width = app->window_width;
    info.height = app->window_height;
    options->on_frame(options->on_frame_self, &info);
}

// La capa avanza: antes de construir la interfaz, que así ve lo de este frame.
static void advance_layer(TramaApp *app) {
    if (!app->layer) return;
    TramaPointerState pointer = { 0 };
    app->backend->ops->pointer(app->backend, &pointer);
    if (app->script.active) pointer = script_pointer(app, &pointer);
    double now = monotonic_seconds(), before = app->layer_frame.time;
    app->layer_frame = (TramaLayerFrame){
        .size = sizeof(TramaLayerFrame),
        .time = now,
        .dt = before > 0.0 ? now - before : 0.0,
        .width = app->window_width,
        .height = app->window_height,
        // Lo que tendrá el renderer al dibujar este frame (follow_window_size).
        .pixel_width = (int)lroundf((float)app->window_width * app->window_scale),
        .pixel_height = (int)lroundf((float)app->window_height * app->window_scale),
        .mouse_x = pointer.x,
        .mouse_y = pointer.y,
        .mouse_down = pointer.left_down,
        .mouse_pressed = app->events.mouse_pressed,
    };
    app->layer->frame(app->layer->self, &app->layer_frame);
}

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
) {
    return trama_app_run_with_backend(source, window_options, font_path, NULL);
}

int trama_app_run_with_backend(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path,
    TramaBackend *backend
) {
    TramaApp app = { 0 };
    // Widget: las reglas de Hyprland van antes de que exista la ventana.
    TramaHyprWidget widget = { 0 };
    if (window_options->widget && !backend) {
        trama_hypr_widget_begin(&widget, window_options->window_class, window_options->widget_anchor,
                                window_options->widget_margin,
                                window_options->size_provided ? window_options->width : 0,
                                window_options->size_provided ? window_options->height : 0,
                                window_options->transparent);
    }
    if (!app_open(&app, window_options, font_path, backend)) return 1;
    app.source = source;
    open_window.backend = app.backend;
    load_input_script(&app);

    // Límite de fotogramas: lo lleva el motor de animaciones (animation.c).
    double max_fps = window_options->max_fps;
    const char *env_max_fps = getenv("TRAMA_MAX_FPS");
    if (max_fps <= 0.0 && env_max_fps) max_fps = strtod(env_max_fps, NULL);
    trama_animation_set_max_fps(max_fps);

    unsigned long frame_count = 0;
    double theme_checked = monotonic_seconds();
    double last_frame_time = 0.0;
    unsigned long frames_reported = 0;
    double frame_started = 0.0;
    int status = 0;
    while (!window_options->max_frames || frame_count++ < window_options->max_frames) {
        // Visor de fotogramas: el frame anterior duró hasta aquí; trabajó
        // hasta que terminó de dibujar (después esperó al vsync).
        double started = monotonic_seconds();
        if (frame_started > 0.0) {
            trama_frame_stats_add(&app.frame_stats, started, started - frame_started,
                                  app.renderer.drawn_at - frame_started);
        }
        frame_started = started;
        reset_frame_events(&app.events);
        read_window_size(&app);
        app.menu_blocks_ui = false;
        if (!poll_events(&app)) break;
        if (app.script.active) play_input_script(&app, frames_reported);
        // Si el usuario cambia ~/.config/trama/theme.conf, se ve al momento.
        if (started - theme_checked >= 0.5) {
            theme_checked = started;
            trama_theme_reload_if_changed();
        }
        report_frame(&app, window_options, frames_reported++, &last_frame_time);
        advance_layer(&app);
        // Con la GPU, la captura se lee del último frame antes de mostrarlo.
        app.capture_now = window_options->capture_path && app.renderer.gpu && window_options->max_frames &&
                          frame_count == window_options->max_frames;
        FrameResult frame = run_frame(&app, source);
        if (frame == FRAME_FAILED) status = 1;
        if (frame == FRAME_FAILED || frame == FRAME_CLOSE) break;
        if (widget.active && !widget.placed) {
            trama_hypr_widget_frame(&widget, app.window_width, app.window_height);
        }
        if (window_options->on_shown) window_options->on_shown();
        // Nada cambió: no hubo vsync que marque el paso. Se espera a un
        // evento, como mucho un frame (los scripts y temporizadores siguen
        // a su ritmo).
        if (frame == FRAME_DRAWN && app.idle && app.backend->ops->wait) {
            double max = trama_animation_max_fps();
            app.backend->ops->wait(app.backend, max > 0.0 && max < 60.0 ? 1.0 / max : 1.0 / 60.0);
        }
        trama_animation_pace();   // espera si va más rápido que max_fps
    }
    trama_audio_close(&app.audio);

    if (window_options->capture_path && !save_capture(&app, window_options->capture_path)) status = 1;
    free(app.captured);
    open_window.backend = NULL;
    app_close(&app);
    return status;
}
