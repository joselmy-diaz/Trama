#include "app.h"

#include "png_writer.h"
#include "renderer.h"
#include "theme.h"
#include "ui.h"
#include "video.h"

#include <SDL2/SDL.h>
#include <dirent.h>
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    events->inspector_enabled = false;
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
    events->shift_down = false;
    events->copy = false;
    events->paste = false;
    events->mouse_down = false;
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
    int max_x = window_width - TRAMA_CONTEXT_MENU_WIDTH;
    int max_y = window_height - TRAMA_CONTEXT_MENU_HEIGHT;
    menu->x = x < 0 ? 0 : (x > max_x ? (max_x > 0 ? max_x : 0) : x);
    menu->y = y < 0 ? 0 : (y > max_y ? (max_y > 0 ? max_y : 0) : y);
}

static int context_menu_item_at(const TramaContextMenu *menu, int x, int y) {
    int items_y = menu->y + TRAMA_CONTEXT_MENU_PADDING +
        TRAMA_CONTEXT_MENU_HEADER_HEIGHT;
    if (x < menu->x || x >= menu->x + TRAMA_CONTEXT_MENU_WIDTH ||
        y < items_y || y >= items_y +
            TRAMA_CONTEXT_MENU_ROW_COUNT * TRAMA_CONTEXT_MENU_ROW_HEIGHT) {
        return -1;
    }
    return (y - items_y) / TRAMA_CONTEXT_MENU_ROW_HEIGHT;
}

static bool point_in_inspector_panel(
    const TramaInspectorPanel *panel,
    int x,
    int y,
    int window_width,
    int window_height
) {
    if (!panel->visible || !panel->text || !panel->text[0]) {
        return false;
    }
    size_t lines = 1;
    for (const char *cursor = panel->text; *cursor; cursor++) {
        if (*cursor == '\n') {
            lines++;
        }
    }
    int margin = TRAMA_INSPECTOR_PANEL_MARGIN;
    int panel_x = window_width - TRAMA_INSPECTOR_PANEL_WIDTH - margin;
    if (panel_x < margin) {
        panel_x = margin;
    }
    int available_height = window_height - 2 * margin;
    int desired_height = 42 + (int)lines * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT;
    int panel_height = desired_height < available_height
        ? desired_height
        : available_height;
    int panel_width = window_width - panel_x - margin;
    return x >= panel_x && x < panel_x + panel_width &&
        y >= margin && y < margin + panel_height;
}

static void activate_context_menu_item(
    SDL_Window *window,
    TramaContextMenu *menu
) {
    int item = context_menu_item_at(menu, menu->mouse_x, menu->mouse_y);
    if (item == 0) {
        menu->inspector_enabled = !menu->inspector_enabled;
    } else if (item >= 1 && item <= 3) {
        float requested_opacity = menu->opacity;
        if (item == 1) {
            requested_opacity = requested_opacity > 0.2f
                ? requested_opacity - 0.1f
                : 0.2f;
        } else if (item == 2) {
            requested_opacity = requested_opacity < 0.9f
                ? requested_opacity + 0.1f
                : 1.0f;
        } else {
            requested_opacity = 1.0f;
        }
        if (SDL_SetWindowOpacity(window, requested_opacity) != 0) {
            fprintf(stderr, "Could not change the window opacity: %s\n", SDL_GetError());
        } else {
            menu->opacity = requested_opacity;
        }
    }
    menu->visible = false;
}

// Densidad de la pantalla: píxeles reales por unidad del layout. TRAMA_SCALE
// la fija a mano (p. ej. en X11, donde SDL no la informa).
static float display_scale(SDL_Window *window, SDL_Renderer *renderer) {
    const char *configured = getenv("TRAMA_SCALE");
    if (configured && configured[0]) {
        char *end = NULL;
        float value = strtof(configured, &end);
        if (end && *end == '\0' && value >= 0.5f && value <= 4.0f) {
            return value;
        }
    }
    int window_width = 0;
    int window_height = 0;
    int pixel_width = 0;
    int pixel_height = 0;
    SDL_GetWindowSize(window, &window_width, &window_height);
    if (window_width <= 0 ||
        SDL_GetRendererOutputSize(renderer, &pixel_width, &pixel_height) != 0 ||
        pixel_width <= 0) {
        return 1.0f;
    }
    float scale = (float)pixel_width / (float)window_width;
    return scale >= 0.5f && scale <= 4.0f ? scale : 1.0f;
}

// Sonido de los <video>: un dispositivo de SDL que mezcla todos los videos.
// Se abre al aparecer el primer video con audio; si falla, siguen sin sonido.
typedef struct {
    SDL_AudioDeviceID device;
    bool failed;
} TramaAudio;

static void audio_callback(void *user_data, Uint8 *stream, int length) {
    (void)user_data;
    trama_videos_mix_audio(
        (int16_t *)stream,
        (size_t)length / (TRAMA_AUDIO_CHANNELS * sizeof(int16_t))
    );
}

static void ensure_audio(TramaAudio *audio) {
    if (audio->device || audio->failed || !trama_videos_need_audio()) {
        return;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "Video sound disabled: %s\n", SDL_GetError());
        audio->failed = true;
        return;
    }
    SDL_AudioSpec wanted = {
        .freq = TRAMA_AUDIO_RATE,
        .format = AUDIO_S16SYS,
        .channels = TRAMA_AUDIO_CHANNELS,
        .samples = 1024,
        .callback = audio_callback
    };
    audio->device = SDL_OpenAudioDevice(NULL, 0, &wanted, NULL, 0);
    if (!audio->device) {
        fprintf(stderr, "Video sound disabled: %s\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio->failed = true;
        return;
    }
    SDL_PauseAudioDevice(audio->device, 0);
}

static void close_audio(TramaAudio *audio) {
    if (audio->device) {
        SDL_CloseAudioDevice(audio->device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio->device = 0;
    }
}

// ============================================================================
// Ventana y bucle principal
// ============================================================================

typedef struct {
    SDL_Window *window;
    SDL_Renderer *sdl_renderer;
    TramaRenderer renderer;
    TramaAudio audio;
    TramaContextMenu context_menu;
    TramaInspectorPanel inspector_panel;
    char inspection_info[4096];
    TramaEventState events;
    Clay_Vector2 scroll_delta;
    bool suppress_left_release;   // el clic que cerró el menú no llega a la interfaz
    bool menu_blocks_ui;          // en este frame el menú o el inspector se quedan el ratón
    int window_width;
    int window_height;
    bool fullscreen;              // Ctrl+Q cierra (no hay botón de cerrar)
    // Puntero propio (KMS/DRM): SDL trata el touchpad como una pantalla
    // táctil y mueve el ratón a la posición absoluta del dedo. Aquí el dedo
    // mueve el cursor desde donde estaba (como en un escritorio), un toque
    // corto es un clic y dos dedos desplazan. Una pantalla táctil de verdad
    // (SDL_TOUCH_DEVICE_DIRECT) sigue siendo absoluta.
    struct {
        bool active;
        float x, y;               // posición del cursor, en píxeles de la ventana
        float speed;              // TRAMA_POINTER_SPEED (1 = el ancho del touchpad cruza la pantalla)
        int fingers;              // dedos sobre un touchpad
        Uint32 touch_start;       // cuándo empezó el toque (para distinguir un clic)
        float touch_moved;        // cuánto se movió el dedo desde entonces (píxeles)
        bool two_fingers;         // el toque llegó a tener dos dedos: no es un clic
        Uint32 last_touch;        // último evento del touchpad: el ratón se ignora un momento
        Uint32 last_motion;       // último movimiento de ratón (0 = ninguno todavía)
        int touch_mode;           // TRAMA_TOUCH: 0 = según el dispositivo, 1 = absoluto, 2 = relativo
        bool holding;             // un clic hecho con el dedo (botón "pulsado" este frame)
        bool release_next;        // soltarlo en el frame siguiente
        bool debug;               // TRAMA_INPUT_DEBUG: escribe los eventos de entrada
    } pointer;
} TramaApp;

const char *trama_app_screen_driver(void) {
    const char *forced = getenv("SDL_VIDEODRIVER");
    if (forced && *forced) return NULL;
    const char *x11 = getenv("DISPLAY"), *wayland = getenv("WAYLAND_DISPLAY");
    if ((x11 && *x11) || (wayland && *wayland)) return NULL;
    return "kmsdrm";
}

// ¿Se puede leer algún dispositivo de entrada? Con KMS/DRM, SDL lee el
// teclado y el ratón de /dev/input: sin acceso, nadie podría cerrar la
// pantalla (ni con Ctrl+Q ni con Ctrl+C, que no llegan a la terminal).
static bool input_readable(void) {
    DIR *dir = opendir("/dev/input");
    if (!dir) return false;
    bool found = false;
    struct dirent *entry;
    while (!found && (entry = readdir(dir))) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[300];
        snprintf(path, sizeof path, "/dev/input/%s", entry->d_name);
        found = access(path, R_OK) == 0;
    }
    closedir(dir);
    return found;
}

// Por qué no se pudo abrir la pantalla con KMS/DRM, y qué hacer.
static void explain_kmsdrm(void) {
    fprintf(stderr,
        "   KMS/DRM draws directly on the graphics card, without X or Wayland. It needs:\n"
        "   - access to /dev/dri/card* (the video group, or a seat: run it from a text console, Ctrl+Alt+F3)\n"
        "   - access to /dev/input/* for the keyboard and mouse (the input group)\n"
        "   - the driver of the card loaded, and no other program using the screen\n"
        "     (a running X or Wayland session on that console holds it)\n");
}

static void app_close(TramaApp *app) {
    trama_ui_destroy();
    trama_renderer_destroy(&app->renderer);
    if (app->sdl_renderer) SDL_DestroyRenderer(app->sdl_renderer);
    if (app->window) SDL_DestroyWindow(app->window);
    SDL_Quit();
}

// Crea la ventana, el renderer y la interfaz. false (con el motivo) si falla.
// ---------------------------------------------------------------- puntero propio

// Enciende el puntero propio. Trama dibuja el cursor: el de SDL no se mueve
// con warps (con un touchpad que SDL ve como ratón absoluto, cada warp hacía
// que el desplazamiento siguiente llevara el cursor a la posición del dedo).
static void pointer_start(TramaApp *app) {
    app->pointer.active = true;
    SDL_ShowCursor(SDL_DISABLE);
    app->renderer.cursor_visible = true;
    app->renderer.cursor_x = app->pointer.x;
    app->renderer.cursor_y = app->pointer.y;
}

static bool app_open(TramaApp *app, const TramaWindowOptions *options, const char *font_path) {
    const char *driver = options->video_driver;
    bool kmsdrm = driver && strcmp(driver, "kmsdrm") == 0;
    if (kmsdrm && !options->max_frames && !input_readable()) {
        fprintf(stderr, "Not opening the screen with KMS/DRM: no keyboard can be read (/dev/input), so it "
                        "could not be closed.\n"
                        "   Add your user to the input group (sudo usermod -aG input $USER, then log in again) "
                        "or run it as root.\n");
        return false;
    }
    if (driver) SDL_SetHint(SDL_HINT_VIDEODRIVER, driver);
    // Con KMS/DRM, los toques no se convierten en ratón (lo hace el puntero propio).
    if (kmsdrm) SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "Could not start SDL%s%s: %s\n", driver ? " with the video driver " : "",
                driver ? driver : "", SDL_GetError());
        if (kmsdrm) explain_kmsdrm();
        return false;
    }
    app->fullscreen = options->fullscreen;
    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
    int width = options->size_provided ? options->width : 1;
    int height = options->size_provided ? options->height : 1;
    if (options->fullscreen) {
        // Toda la pantalla: con KMS/DRM no hay escritorio ni ventanas.
        SDL_DisplayMode mode;
        if (SDL_GetDesktopDisplayMode(0, &mode) == 0) {
            width = mode.w;
            height = mode.h;
        }
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    } else {
        flags |= SDL_WINDOW_RESIZABLE;
        if (!options->size_provided) flags |= SDL_WINDOW_MAXIMIZED;
    }
    app->window = SDL_CreateWindow(
        options->title ? options->title : "Trama",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        width, height, flags
    );
    if (!app->window) {
        if (kmsdrm) {
            fprintf(stderr, "Could not open the screen with KMS/DRM: %s\n", SDL_GetError());
            explain_kmsdrm();
        } else {
            fprintf(stderr, "Could not create the window. Check that there is a graphical session "
                            "(DISPLAY or WAYLAND_DISPLAY), or use trama.screen to draw without one: %s\n",
                    SDL_GetError());
        }
        app_close(app);
        return false;
    }
    if (options->fullscreen) SDL_ShowCursor(SDL_ENABLE);
    // TRAMA_POINTER=relative|absolute fuerza el modo; por defecto, el puntero
    // propio solo con KMS/DRM (en un escritorio lo hace el sistema).
    const char *mode = getenv("TRAMA_POINTER");
    const char *current = SDL_GetCurrentVideoDriver();
    app->pointer.active = mode ? strcmp(mode, "relative") == 0
                               : (current && strcmp(current, "kmsdrm") == 0);
    const char *speed = getenv("TRAMA_POINTER_SPEED");
    app->pointer.speed = speed && atof(speed) > 0 ? (float)atof(speed) : 1.0f;
    const char *debug = getenv("TRAMA_INPUT_DEBUG");
    app->pointer.debug = debug && *debug && strcmp(debug, "0") != 0;
    const char *touch = getenv("TRAMA_TOUCH");
    app->pointer.touch_mode = !touch ? 0 : strcmp(touch, "absolute") == 0 ? 1 : strcmp(touch, "relative") == 0 ? 2 : 0;
    app->sdl_renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app->sdl_renderer) app->sdl_renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_SOFTWARE);
    if (!app->sdl_renderer) {
        fprintf(stderr, "Could not create the SDL renderer: %s\n", SDL_GetError());
        app_close(app);
        return false;
    }
    SDL_GetWindowSize(app->window, &width, &height);
    if (!trama_renderer_initialize(&app->renderer, app->sdl_renderer, font_path, width, height,
                                   display_scale(app->window, app->sdl_renderer))) {
        fprintf(stderr, "Could not load the graphics resources or the font: %s\n", font_path);
        app_close(app);
        return false;
    }
    if (!trama_ui_initialize(width, height, trama_renderer_measure_text, &app->renderer)) {
        fprintf(stderr, "Could not start the interface system: %s\n", SDL_GetError());
        app_close(app);
        return false;
    }
    app->context_menu.opacity = 1.0f;
    app->window_width = width;
    app->window_height = height;
    app->pointer.x = width / 2.0f;
    app->pointer.y = height / 2.0f;
    if (app->pointer.active) pointer_start(app);
    return true;
}


static void pointer_move_to(TramaApp *app, float x, float y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > app->window_width - 1) x = (float)(app->window_width - 1);
    if (y > app->window_height - 1) y = (float)(app->window_height - 1);
    app->pointer.x = x;
    app->pointer.y = y;
    app->renderer.cursor_x = x;   // el cursor que se ve lo dibuja Trama
    app->renderer.cursor_y = y;
}

// ¿Este dispositivo táctil es una pantalla (el dedo está donde toca) o un
// touchpad (movimiento relativo)? Algunos touchpads I2C tienen un segundo
// nodo "... Mouse" que el kernel marca como directo: si el nombre dice
// mouse o touchpad, es un touchpad. TRAMA_TOUCH=absolute|relative lo fuerza.
static bool touch_is_screen(TramaApp *app, SDL_TouchID id) {
    if (app->pointer.touch_mode) return app->pointer.touch_mode == 1;
    if (SDL_GetTouchDeviceType(id) != SDL_TOUCH_DEVICE_DIRECT) return false;
    for (int i = 0, n = SDL_GetNumTouchDevices(); i < n; i++) {
        if (SDL_GetTouchDevice(i) != id) continue;
        const char *name = SDL_GetTouchName(i);
        if (!name) break;
        char lower[128];
        size_t k = 0;
        for (; name[k] && k < sizeof lower - 1; k++) lower[k] = (char)tolower((unsigned char)name[k]);
        lower[k] = '\0';
        if (strstr(lower, "mouse") || strstr(lower, "touchpad") || strstr(lower, "trackpad")) return false;
        break;
    }
    return true;
}

// Un clic en la posición del cursor: pulsado este frame, suelto en el siguiente.
static void pointer_click(TramaApp *app) {
    if (app->context_menu.visible) {
        app->context_menu.mouse_x = (int)app->pointer.x;
        app->context_menu.mouse_y = (int)app->pointer.y;
        activate_context_menu_item(app->window, &app->context_menu);
        return;
    }
    app->events.mouse_pressed = true;
    app->events.mouse_clicked = true;
    app->pointer.holding = true;
    app->pointer.release_next = true;
}

static void pointer_debug(TramaApp *app, const char *what, const SDL_Event *event) {
    if (!app->pointer.debug) return;
    if (event->type == SDL_FINGERDOWN || event->type == SDL_FINGERUP || event->type == SDL_FINGERMOTION) {
        fprintf(stderr, "[input] %s touch=%lld type=%d finger=%lld x=%.3f y=%.3f dx=%.4f dy=%.4f fingers=%d\n",
                what, (long long)event->tfinger.touchId, (int)SDL_GetTouchDeviceType(event->tfinger.touchId),
                (long long)event->tfinger.fingerId, event->tfinger.x, event->tfinger.y,
                event->tfinger.dx, event->tfinger.dy, app->pointer.fingers);
    } else if (event->type == SDL_MOUSEMOTION) {
        fprintf(stderr, "[input] %s mouse=%u x=%d y=%d xrel=%d yrel=%d\n", what, event->motion.which,
                event->motion.x, event->motion.y, event->motion.xrel, event->motion.yrel);
    } else if (event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP) {
        fprintf(stderr, "[input] %s mouse=%u button=%d\n", what, event->button.which, event->button.button);
    }
}

#define TAP_MS 250          // un toque más corto que esto...
#define TAP_MOVE_PX 12.0f   // ...y que se mueve menos que esto es un clic
#define MOUSE_QUIET_MS 80   // tras tocar el touchpad, su "ratón" absoluto se ignora
#define MOTION_GAP_MS 100   // un movimiento tras esta pausa empieza un contacto nuevo
#define MOTION_JUMP_GAP_MS 30
#define MOTION_JUMP_PX 60   // ...y tras una pausa corta, un salto así también

// Eventos del tacto con el puntero propio. true si el evento ya se usó.
static bool pointer_touch(TramaApp *app, const SDL_Event *event) {
    if (event->type != SDL_FINGERDOWN && event->type != SDL_FINGERUP && event->type != SDL_FINGERMOTION)
        return false;
    pointer_debug(app, "touch", event);
    const SDL_TouchFingerEvent *f = &event->tfinger;
    float w = (float)app->window_width, h = (float)app->window_height;
    if (touch_is_screen(app, f->touchId)) {
        // Pantalla táctil: el dedo está donde toca.
        pointer_move_to(app, f->x * w, f->y * h);
        if (event->type == SDL_FINGERDOWN) {
            app->events.mouse_pressed = true;
            app->events.mouse_clicked = true;
            app->pointer.holding = true;
        } else if (event->type == SDL_FINGERUP) {
            app->events.mouse_released = true;
            app->pointer.holding = false;
        }
        return true;
    }
    // Touchpad: movimiento relativo.
    app->pointer.last_touch = f->timestamp;
    switch (event->type) {
        case SDL_FINGERDOWN:
            if (app->pointer.fingers++ == 0) {
                app->pointer.touch_start = f->timestamp;
                app->pointer.touch_moved = 0;
                app->pointer.two_fingers = false;
            } else {
                app->pointer.two_fingers = true;
            }
            break;
        case SDL_FINGERMOTION:
            if (app->pointer.fingers >= 2) {
                // Dos dedos: desplazar (el contenido sigue a los dedos).
                app->scroll_delta.y += f->dy * h / 25.0f;
                app->scroll_delta.x += f->dx * w / 25.0f;
                app->events.wheel_moved = true;
                app->events.wheel_delta = app->scroll_delta;
            } else {
                float mx = f->dx * w * app->pointer.speed, my = f->dy * h * app->pointer.speed;
                app->pointer.touch_moved += fabsf(mx) + fabsf(my);
                pointer_move_to(app, app->pointer.x + mx, app->pointer.y + my);
            }
            break;
        case SDL_FINGERUP:
            if (app->pointer.fingers > 0) app->pointer.fingers--;
            if (app->pointer.fingers == 0 && !app->pointer.two_fingers &&
                f->timestamp - app->pointer.touch_start <= TAP_MS && app->pointer.touch_moved < TAP_MOVE_PX) {
                pointer_click(app);
            }
            break;
    }
    return true;
}

// Ratón con el puntero propio: los eventos que SDL inventa a partir del tacto
// (o del touchpad como ratón absoluto) no mueven el cursor; un ratón de
// verdad lo mueve con su desplazamiento.
static bool pointer_mouse(TramaApp *app, const SDL_Event *event) {
    if (event->type != SDL_MOUSEMOTION && event->type != SDL_MOUSEBUTTONDOWN && event->type != SDL_MOUSEBUTTONUP)
        return false;
    Uint32 which = event->type == SDL_MOUSEMOTION ? event->motion.which : event->button.which;
    Uint32 when = event->type == SDL_MOUSEMOTION ? event->motion.timestamp : event->button.timestamp;
    bool from_touch = which == SDL_TOUCH_MOUSEID;
    if (event->type != SDL_MOUSEMOTION) {
        pointer_debug(app, from_touch ? "mouse-from-touch (ignored)" : "mouse", event);
        return from_touch;   // los botones de verdad (también los del touchpad) siguen su camino
    }
    bool touchpad_busy = app->pointer.fingers > 0 ||
                         (app->pointer.last_touch && when - app->pointer.last_touch < MOUSE_QUIET_MS);
    if (from_touch || touchpad_busy) {
        pointer_debug(app, "mouse-from-touch (ignored)", event);
        return true;
    }
    // Un touchpad que SDL entrega como ratón absoluto: al levantar el dedo y
    // ponerlo en otro sitio, el primer desplazamiento es el salto entre las
    // dos posiciones. Tras una pausa (o un salto grande tras una pausa
    // corta) ese movimiento no se suma: es un contacto nuevo. A un ratón de
    // verdad solo le cuesta un paso pequeño al volver a moverse.
    Uint32 gap = app->pointer.last_motion ? when - app->pointer.last_motion : MOTION_GAP_MS + 1;
    app->pointer.last_motion = when ? when : 1;
    int jump = abs(event->motion.xrel) + abs(event->motion.yrel);
    if (gap > MOTION_GAP_MS || (gap > MOTION_JUMP_GAP_MS && jump > MOTION_JUMP_PX)) {
        pointer_debug(app, "mouse (new contact: not added)", event);
        return true;
    }
    pointer_debug(app, "mouse", event);
    pointer_move_to(app, app->pointer.x + (float)event->motion.xrel * app->pointer.speed,
                    app->pointer.y + (float)event->motion.yrel * app->pointer.speed);
    return true;
}

// ---------------------------------------------------------------- eventos

static void on_left_button_down(TramaApp *app, const SDL_MouseButtonEvent *button) {
    if (app->context_menu.visible) {
        app->context_menu.mouse_x = button->x;
        app->context_menu.mouse_y = button->y;
        activate_context_menu_item(app->window, &app->context_menu);
        app->menu_blocks_ui = true;
        app->suppress_left_release = true;
    } else if (point_in_inspector_panel(&app->inspector_panel, button->x, button->y,
                                        app->window_width, app->window_height)) {
        app->menu_blocks_ui = true;
        app->suppress_left_release = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_pressed = true;
        app->events.mouse_clicked = true;
    }
}

static void on_left_button_up(TramaApp *app) {
    if (app->suppress_left_release) {
        app->suppress_left_release = false;
        app->menu_blocks_ui = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_released = true;
    }
}

static void open_context_menu(TramaApp *app, const SDL_MouseButtonEvent *button) {
    app->context_menu.visible = true;
    app->context_menu.x = button->x;
    app->context_menu.y = button->y;
    app->context_menu.mouse_x = button->x;
    app->context_menu.mouse_y = button->y;
    app->menu_blocks_ui = true;
}

// Ctrl+V: el texto del portapapeles (o el motivo por el que no se pudo).
static void paste_clipboard(TramaEventState *events) {
    char *clipboard_text = SDL_GetClipboardText();
    if (!clipboard_text) {
        snprintf(events->input_error, sizeof(events->input_error), "could not read the clipboard: %s", SDL_GetError());
    } else if (strlen(clipboard_text) >= sizeof(events->paste_text)) {
        snprintf(events->input_error, sizeof(events->input_error), "the pasted text exceeds the field limit");
    } else {
        snprintf(events->paste_text, sizeof(events->paste_text), "%s", clipboard_text);
        events->paste = true;
    }
    SDL_free(clipboard_text);
}

static void on_key_down(TramaEventState *events, const SDL_KeyboardEvent *key) {
    SDL_Keycode sym = key->keysym.sym;
    bool initial_press = key->repeat == 0;
    events->key_pressed |= initial_press;
    if (initial_press) snprintf(events->key_name, sizeof(events->key_name), "%s", SDL_GetKeyName(sym));
    switch (sym) {
        case SDLK_BACKSPACE: events->backspace = true; break;
        case SDLK_DELETE:    events->delete_forward = true; break;
        case SDLK_LEFT:      events->move_left = true; break;
        case SDLK_RIGHT:     events->move_right = true; break;
        case SDLK_HOME:      events->move_home = true; break;
        case SDLK_END:       events->move_end = true; break;
        default: break;
    }
    SDL_Keymod modifiers = SDL_GetModState();
    events->shift_down = (modifiers & KMOD_SHIFT) != 0;
    if (!initial_press || !(modifiers & KMOD_CTRL)) return;
    if (sym == SDLK_a) events->select_all = true;
    else if (sym == SDLK_c) events->copy = true;
    else if (sym == SDLK_v) paste_clipboard(events);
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

// Lee los eventos de SDL del frame. false si se cerró la ventana.
static bool poll_events(TramaApp *app) {
    bool running = true;
    if (app->pointer.release_next && !app->events.mouse_pressed) {
        // El clic hecho con el dedo se suelta un frame después de pulsarlo.
        app->events.mouse_released = true;
        app->pointer.holding = false;
        app->pointer.release_next = false;
    }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        bool ui_free = !app->context_menu.visible && !app->menu_blocks_ui;
        if (app->pointer.active && (pointer_touch(app, &event) || pointer_mouse(app, &event))) continue;
        switch (event.type) {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                    event.window.event == SDL_WINDOWEVENT_RESIZED) {
                    app->events.window_resized = true;
                }
                break;
            case SDL_MOUSEWHEEL:
                if (!app->context_menu.visible) {
                    app->scroll_delta = (Clay_Vector2){ (float)event.wheel.x, (float)event.wheel.y };
                    app->events.wheel_moved = true;
                    app->events.wheel_delta = app->scroll_delta;
                }
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (event.button.button == SDL_BUTTON_LEFT) on_left_button_down(app, &event.button);
                else if (event.button.button == SDL_BUTTON_RIGHT) open_context_menu(app, &event.button);
                break;
            case SDL_MOUSEBUTTONUP:
                if (event.button.button == SDL_BUTTON_LEFT) on_left_button_up(app);
                break;
            case SDL_KEYDOWN:
                if (app->fullscreen && event.key.keysym.sym == SDLK_q && (event.key.keysym.mod & KMOD_CTRL)) {
                    running = false;   // a pantalla completa no hay botón de cerrar
                } else if (event.key.keysym.sym == SDLK_ESCAPE && app->context_menu.visible) {
                    app->context_menu.visible = false;
                    app->menu_blocks_ui = true;
                } else if (ui_free) {
                    on_key_down(&app->events, &event.key);
                }
                break;
            case SDL_KEYUP:
                if (ui_free) {
                    app->events.key_released = true;
                    snprintf(app->events.key_name, sizeof(app->events.key_name), "%s",
                             SDL_GetKeyName(event.key.keysym.sym));
                }
                break;
            case SDL_TEXTINPUT:
                if (ui_free) on_text_input(&app->events, event.text.text);
                break;
            default:
                break;
        }
    }
    return running;
}

// ---------------------------------------------------------------- frame

// Ajusta el renderer si cambió el tamaño de la ventana o la escala (HiDPI).
static bool follow_window_size(TramaApp *app) {
    SDL_GetWindowSize(app->window, &app->window_width, &app->window_height);
    float scale = display_scale(app->window, app->sdl_renderer);
    if (app->window_width == app->renderer.width && app->window_height == app->renderer.height &&
        fabsf(scale - app->renderer.scale) <= 0.001f) {
        return true;
    }
    if (trama_renderer_resize(&app->renderer, app->window_width, app->window_height, scale)) return true;
    fprintf(stderr, "Could not adapt rendering to the window size.\n");
    return false;
}

// Ratón, menú contextual, barras de desplazamiento y rueda.
static void update_pointer(TramaApp *app, int *mouse_x, int *mouse_y) {
    TramaEventState *events = &app->events;
    TramaContextMenu *menu = &app->context_menu;
    Uint32 mouse_state = SDL_GetMouseState(mouse_x, mouse_y);
    if (app->pointer.active) {   // la posición la lleva el puntero propio
        *mouse_x = (int)app->pointer.x;
        *mouse_y = (int)app->pointer.y;
        if (app->pointer.holding) mouse_state |= SDL_BUTTON_LMASK;
    }
    events->mouse_down = !menu->visible && !app->menu_blocks_ui && (mouse_state & SDL_BUTTON_LMASK) != 0;
    trama_ui_filter_pointer_after_navigation(events);
    events->inspector_enabled = menu->inspector_enabled;
    events->mouse_position = (Clay_Vector2){ (float)*mouse_x, (float)*mouse_y };
    position_context_menu(menu, menu->x, menu->y, app->window_width, app->window_height);
    menu->mouse_x = *mouse_x;
    menu->mouse_y = *mouse_y;
    Clay_Vector2 pointer = menu->visible || app->menu_blocks_ui
        ? (Clay_Vector2){ -1.0f, -1.0f }
        : events->mouse_position;
    Clay_SetPointerState(pointer, events->mouse_down);
    bool scrollbar_captured = trama_ui_handle_scrollbar_input(events);
    if (scrollbar_captured) {
        events->mouse_pressed = false;
        events->mouse_released = false;
        events->mouse_clicked = false;
    }
    trama_ui_update_scroll_containers(!scrollbar_captured,
                                      menu->visible ? (Clay_Vector2){ 0.0f, 0.0f } : app->scroll_delta,
                                      1.0f / 60.0f);
    app->scroll_delta = (Clay_Vector2){ 0.0f, 0.0f };
}

static void update_inspector(TramaApp *app) {
    if (app->events.mouse_clicked && app->context_menu.inspector_enabled) {
        app->inspector_panel.visible = trama_ui_get_inspection_info(app->inspection_info,
                                                                    sizeof(app->inspection_info));
        app->inspector_panel.text = app->inspection_info;
    } else if (!app->context_menu.inspector_enabled) {
        app->inspector_panel.visible = false;
    }
}

static void copy_selection(const TramaDocumentSource *source) {
    char selected_text[MARKUP_MAX_VALUE_LENGTH];
    if (trama_ui_copy_selection(source->scope(source->self), selected_text, sizeof(selected_text)) &&
        SDL_SetClipboardText(selected_text) != 0) {
        fprintf(stderr, "Could not copy to the clipboard: %s\n", SDL_GetError());
    }
}

typedef enum { FRAME_DRAWN, FRAME_SKIPPED, FRAME_FAILED } FrameResult;

// Construye la interfaz, deja que el documento se actualice y dibuja.
static FrameResult run_frame(TramaApp *app, const TramaDocumentSource *source) {
    if (!follow_window_size(app)) return FRAME_FAILED;
    int mouse_x = 0, mouse_y = 0;
    update_pointer(app, &mouse_x, &mouse_y);

    trama_ui_begin_frame(app->window_width, app->window_height);
    char error[192] = { 0 };
    if (!trama_ui_build(source->program(source->self), &app->events, source->scope(source->self),
                        error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    update_inspector(app);
    if (app->events.copy) copy_selection(source);
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    if (app->renderer.text_measure_failed) {
        fprintf(stderr, "ThorVG could not measure text.\n");
        return FRAME_FAILED;
    }
    TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
    if (!source->update(source->self, &change, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    if (change == TRAMA_DOCUMENT_REPLACED) {   // otra página: se dibuja en el frame siguiente
        trama_ui_reset_page_state();
        app->inspector_panel.visible = false;
        return FRAME_SKIPPED;
    }
    if (change == TRAMA_DOCUMENT_REBUILT) {
        trama_ui_forget_nodes();
        app->inspector_panel.visible = false;
    }
    app->context_menu.mouse_x = mouse_x;
    app->context_menu.mouse_y = mouse_y;
    trama_videos_update();
    ensure_audio(&app->audio);
    if (!trama_renderer_draw(&app->renderer, commands, &app->context_menu, &app->inspector_panel)) {
        fprintf(stderr, "Could not render the frame: %s\n", SDL_GetError());
        return FRAME_FAILED;
    }
    return FRAME_DRAWN;
}

// PNG, BMP o QOI según la extensión, con los píxeles reales (HiDPI).
static bool save_capture(const TramaApp *app, const char *path) {
    if (trama_write_image(path, app->renderer.pixels, app->renderer.pixel_width,
                          app->renderer.pixel_height, (size_t)app->renderer.pixel_width)) {
        return true;
    }
    fprintf(stderr, "Could not save the capture to %s\n", path);
    return false;
}

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
) {
    TramaApp app = { 0 };
    if (!app_open(&app, window_options, font_path)) return 1;

    SDL_StartTextInput();
    unsigned long frame_count = 0;
    Uint32 theme_checked = SDL_GetTicks();
    while (!window_options->max_frames || frame_count++ < window_options->max_frames) {
        reset_frame_events(&app.events);
        SDL_GetWindowSize(app.window, &app.window_width, &app.window_height);
        app.menu_blocks_ui = false;
        if (!poll_events(&app)) break;
        // Si el usuario cambia ~/.config/trama/theme.conf, se ve al momento.
        Uint32 now = SDL_GetTicks();
        if (now - theme_checked >= 500) {
            theme_checked = now;
            trama_theme_reload_if_changed();
        }
        if (run_frame(&app, source) == FRAME_FAILED) break;
    }
    SDL_StopTextInput();
    close_audio(&app.audio);

    int status = 0;
    if (window_options->capture_path && !save_capture(&app, window_options->capture_path)) status = 1;
    app_close(&app);
    return status;
}
