// Backend SDL2 (ver backend.h): ventanas en X11 y Wayland, y pantalla
// completa sin escritorio con KMS/DRM. Traduce los eventos de SDL a
// TramaInput y lleva el frame a la pantalla: en un escritorio, la ventana
// tiene un contexto de OpenGL y ThorVG pinta en ella con la GPU; si no (KMS/DRM,
// sin escritorio, capturas, TRAMA_RENDERER=cpu, o si OpenGL falla), copia los
// píxeles del renderer de CPU a una textura.
//
// Con KMS/DRM lleva además el puntero propio: SDL trata el touchpad como una
// pantalla táctil y mueve el ratón a la posición absoluta del dedo. Aquí el
// dedo mueve el cursor desde donde estaba (como en un escritorio), un toque
// corto es un clic y dos dedos desplazan. Una pantalla táctil de verdad
// (SDL_TOUCH_DEVICE_DIRECT) sigue siendo absoluta. El cursor lo dibuja este
// backend encima del frame (no sale en las capturas).
#include "backend.h"

#include <SDL2/SDL.h>
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// SDL_WINDOW_TRANSPARENT de SDL3: sdl2-compat la deja pasar. SDL2 no la
// conoce y la descarta; ese usa SDL_HINT_VIDEO_EGL_ALLOW_TRANSPARENCY.
#define WINDOW_TRANSPARENT 0x40000000u
#define SDL_QUEUE_SIZE 8   // eventos que un evento de SDL puede dejar pendientes

typedef struct {
    TramaBackend base;
    SDL_Window *window;
    SDL_Renderer *renderer;       // con la CPU
    SDL_Texture *texture;
    SDL_GLContext gl;             // con la GPU (entonces no hay renderer ni textura)
    int texture_width, texture_height;
    int width, height;            // tamaño lógico (para el puntero propio)
    // Eventos ya traducidos que esperan a next_input (un toque puede dar dos).
    TramaInput queue[SDL_QUEUE_SIZE];
    int queue_head, queue_count;
    bool frame_done;              // next_input ya dijo false: lo siguiente es otro frame
    bool no_vsync;
    bool texture_stale;           // la textura no tiene el frame entero (nueva o perdida)
    float shown_x, shown_y;       // dónde estaba el cursor propio en lo último mostrado
    char error[256];
    SDL_Cursor *cursors[TRAMA_CURSOR_COUNT];       // por TramaCursor (se crean la primera vez)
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
        bool holding;             // un clic hecho con el dedo (botón "pulsado")
        bool release_next;        // soltarlo en el frame siguiente
        bool debug;               // TRAMA_INPUT_DEBUG: escribe los eventos de entrada
    } pointer;
} SdlBackend;

static const TramaBackendOps sdl_ops;

static SdlBackend *sdl_of(TramaBackend *backend) { return (SdlBackend *)backend; }

const char *trama_app_screen_driver(void) {
    const char *forced = getenv("SDL_VIDEODRIVER");
    if (forced && *forced) return NULL;
    const char *x11 = getenv("DISPLAY"), *wayland = getenv("WAYLAND_DISPLAY");
    if ((x11 && *x11) || (wayland && *wayland)) return NULL;
    return "kmsdrm";
}

// ---------------------------------------------------------------- cola

static void push_input(SdlBackend *sdl, const TramaInput *input) {
    if (sdl->queue_count == SDL_QUEUE_SIZE) return;   // no pasa: cada evento deja como mucho uno
    sdl->queue[(sdl->queue_head + sdl->queue_count) % SDL_QUEUE_SIZE] = *input;
    sdl->queue_count++;
}

static bool pop_input(SdlBackend *sdl, TramaInput *input) {
    if (sdl->queue_count == 0) return false;
    *input = sdl->queue[sdl->queue_head];
    sdl->queue_head = (sdl->queue_head + 1) % SDL_QUEUE_SIZE;
    sdl->queue_count--;
    return true;
}

static void push_button(SdlBackend *sdl, TramaInputType type, int x, int y) {
    TramaInput input = { .type = type, .x = x, .y = y, .button = TRAMA_BUTTON_LEFT };
    push_input(sdl, &input);
}

static void push_wheel(SdlBackend *sdl, float dx, float dy, bool add) {
    TramaInput input = { .type = TRAMA_INPUT_WHEEL, .dx = dx, .dy = dy, .add = add };
    push_input(sdl, &input);
}

// ---------------------------------------------------------------- puntero propio

// Enciende el puntero propio. Trama dibuja el cursor: el de SDL no se mueve
// con warps (con un touchpad que SDL ve como ratón absoluto, cada warp hacía
// que el desplazamiento siguiente llevara el cursor a la posición del dedo).
static void pointer_start(SdlBackend *sdl) {
    sdl->pointer.active = true;
    SDL_ShowCursor(SDL_DISABLE);
}

static void pointer_move_to(SdlBackend *sdl, float x, float y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > sdl->width - 1) x = (float)(sdl->width - 1);
    if (y > sdl->height - 1) y = (float)(sdl->height - 1);
    sdl->pointer.x = x;
    sdl->pointer.y = y;
}

// ¿Este dispositivo táctil es una pantalla (el dedo está donde toca) o un
// touchpad (movimiento relativo)? Algunos touchpads I2C tienen un segundo
// nodo "... Mouse" que el kernel marca como directo: si el nombre dice
// mouse o touchpad, es un touchpad. TRAMA_TOUCH=absolute|relative lo fuerza.
static bool touch_is_screen(SdlBackend *sdl, SDL_TouchID id) {
    if (sdl->pointer.touch_mode) return sdl->pointer.touch_mode == 1;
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

// Un clic en la posición del cursor: pulsado ahora, suelto en el frame siguiente.
static void pointer_click(SdlBackend *sdl) {
    push_button(sdl, TRAMA_INPUT_BUTTON_DOWN, (int)sdl->pointer.x, (int)sdl->pointer.y);
    sdl->pointer.holding = true;
    sdl->pointer.release_next = true;
}

static void pointer_debug(SdlBackend *sdl, const char *what, const SDL_Event *event) {
    if (!sdl->pointer.debug) return;
    if (event->type == SDL_FINGERDOWN || event->type == SDL_FINGERUP || event->type == SDL_FINGERMOTION) {
        fprintf(stderr, "[input] %s touch=%lld type=%d finger=%lld x=%.3f y=%.3f dx=%.4f dy=%.4f fingers=%d\n",
                what, (long long)event->tfinger.touchId, (int)SDL_GetTouchDeviceType(event->tfinger.touchId),
                (long long)event->tfinger.fingerId, event->tfinger.x, event->tfinger.y,
                event->tfinger.dx, event->tfinger.dy, sdl->pointer.fingers);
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
static bool pointer_touch(SdlBackend *sdl, const SDL_Event *event) {
    if (event->type != SDL_FINGERDOWN && event->type != SDL_FINGERUP && event->type != SDL_FINGERMOTION)
        return false;
    pointer_debug(sdl, "touch", event);
    const SDL_TouchFingerEvent *f = &event->tfinger;
    float w = (float)sdl->width, h = (float)sdl->height;
    if (touch_is_screen(sdl, f->touchId)) {
        // Pantalla táctil: el dedo está donde toca.
        pointer_move_to(sdl, f->x * w, f->y * h);
        if (event->type == SDL_FINGERDOWN) {
            push_button(sdl, TRAMA_INPUT_BUTTON_DOWN, (int)sdl->pointer.x, (int)sdl->pointer.y);
            sdl->pointer.holding = true;
        } else if (event->type == SDL_FINGERUP) {
            push_button(sdl, TRAMA_INPUT_BUTTON_UP, (int)sdl->pointer.x, (int)sdl->pointer.y);
            sdl->pointer.holding = false;
        }
        return true;
    }
    // Touchpad: movimiento relativo.
    sdl->pointer.last_touch = f->timestamp;
    switch (event->type) {
        case SDL_FINGERDOWN:
            if (sdl->pointer.fingers++ == 0) {
                sdl->pointer.touch_start = f->timestamp;
                sdl->pointer.touch_moved = 0;
                sdl->pointer.two_fingers = false;
            } else {
                sdl->pointer.two_fingers = true;
            }
            break;
        case SDL_FINGERMOTION:
            if (sdl->pointer.fingers >= 2) {
                // Dos dedos: desplazar (el contenido sigue a los dedos).
                push_wheel(sdl, f->dx * w / 25.0f, f->dy * h / 25.0f, true);
            } else {
                float mx = f->dx * w * sdl->pointer.speed, my = f->dy * h * sdl->pointer.speed;
                sdl->pointer.touch_moved += fabsf(mx) + fabsf(my);
                pointer_move_to(sdl, sdl->pointer.x + mx, sdl->pointer.y + my);
            }
            break;
        case SDL_FINGERUP:
            if (sdl->pointer.fingers > 0) sdl->pointer.fingers--;
            if (sdl->pointer.fingers == 0 && !sdl->pointer.two_fingers &&
                f->timestamp - sdl->pointer.touch_start <= TAP_MS && sdl->pointer.touch_moved < TAP_MOVE_PX) {
                pointer_click(sdl);
            }
            break;
    }
    return true;
}

// Ratón con el puntero propio: los eventos que SDL inventa a partir del tacto
// (o del touchpad como ratón absoluto) no mueven el cursor; un ratón de
// verdad lo mueve con su desplazamiento. Los botones de verdad (también los
// del touchpad) siguen su camino, en la posición del cursor propio.
static bool pointer_mouse(SdlBackend *sdl, SDL_Event *event) {
    if (event->type != SDL_MOUSEMOTION && event->type != SDL_MOUSEBUTTONDOWN && event->type != SDL_MOUSEBUTTONUP)
        return false;
    Uint32 which = event->type == SDL_MOUSEMOTION ? event->motion.which : event->button.which;
    Uint32 when = event->type == SDL_MOUSEMOTION ? event->motion.timestamp : event->button.timestamp;
    bool from_touch = which == SDL_TOUCH_MOUSEID;
    if (event->type != SDL_MOUSEMOTION) {
        pointer_debug(sdl, from_touch ? "mouse-from-touch (ignored)" : "mouse", event);
        event->button.x = (int)sdl->pointer.x;
        event->button.y = (int)sdl->pointer.y;
        return from_touch;
    }
    bool touchpad_busy = sdl->pointer.fingers > 0 ||
                         (sdl->pointer.last_touch && when - sdl->pointer.last_touch < MOUSE_QUIET_MS);
    if (from_touch || touchpad_busy) {
        pointer_debug(sdl, "mouse-from-touch (ignored)", event);
        return true;
    }
    // Un touchpad que SDL entrega como ratón absoluto: al levantar el dedo y
    // ponerlo en otro sitio, el primer desplazamiento es el salto entre las
    // dos posiciones. Tras una pausa (o un salto grande tras una pausa
    // corta) ese movimiento no se suma: es un contacto nuevo. A un ratón de
    // verdad solo le cuesta un paso pequeño al volver a moverse.
    Uint32 gap = sdl->pointer.last_motion ? when - sdl->pointer.last_motion : MOTION_GAP_MS + 1;
    sdl->pointer.last_motion = when ? when : 1;
    int jump = abs(event->motion.xrel) + abs(event->motion.yrel);
    if (gap > MOTION_GAP_MS || (gap > MOTION_JUMP_GAP_MS && jump > MOTION_JUMP_PX)) {
        pointer_debug(sdl, "mouse (new contact: not added)", event);
        return true;
    }
    pointer_debug(sdl, "mouse", event);
    pointer_move_to(sdl, sdl->pointer.x + (float)event->motion.xrel * sdl->pointer.speed,
                    sdl->pointer.y + (float)event->motion.yrel * sdl->pointer.speed);
    return true;
}

// ---------------------------------------------------------------- teclas

static TramaKey key_of(SDL_Keycode sym) {
    switch (sym) {
        case SDLK_BACKSPACE: return TRAMA_KEY_BACKSPACE;
        case SDLK_DELETE:    return TRAMA_KEY_DELETE;
        case SDLK_LEFT:      return TRAMA_KEY_LEFT;
        case SDLK_RIGHT:     return TRAMA_KEY_RIGHT;
        case SDLK_HOME:      return TRAMA_KEY_HOME;
        case SDLK_END:       return TRAMA_KEY_END;
        case SDLK_UP:        return TRAMA_KEY_UP;
        case SDLK_DOWN:      return TRAMA_KEY_DOWN;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:  return TRAMA_KEY_ENTER;
        case SDLK_TAB:       return TRAMA_KEY_TAB;
        case SDLK_ESCAPE:    return TRAMA_KEY_ESCAPE;
        case SDLK_F3:        return TRAMA_KEY_F3;
        case SDLK_a:         return TRAMA_KEY_A;
        case SDLK_c:         return TRAMA_KEY_C;
        case SDLK_q:         return TRAMA_KEY_Q;
        case SDLK_v:         return TRAMA_KEY_V;
        case SDLK_x:         return TRAMA_KEY_X;
        default:             return TRAMA_KEY_OTHER;
    }
}

static void push_key(SdlBackend *sdl, const SDL_KeyboardEvent *key, bool down) {
    TramaInput input = {
        .type = down ? TRAMA_INPUT_KEY_DOWN : TRAMA_INPUT_KEY_UP,
        .key = key_of(key->keysym.sym),
        .repeat = key->repeat != 0,
    };
    SDL_Keymod modifiers = SDL_GetModState();
    input.shift = (modifiers & KMOD_SHIFT) != 0;
    input.ctrl = (modifiers & KMOD_CTRL) != 0;
    input.alt = (modifiers & KMOD_ALT) != 0;
    snprintf(input.name, sizeof input.name, "%s", SDL_GetKeyName(key->keysym.sym));
    push_input(sdl, &input);
}

// ---------------------------------------------------------------- operaciones

// Traduce un evento de SDL a la cola (puede no dejar nada).
static void translate(SdlBackend *sdl, SDL_Event *event) {
    if (sdl->pointer.active && (pointer_touch(sdl, event) || pointer_mouse(sdl, event))) return;
    switch (event->type) {
        case SDL_QUIT: {
            TramaInput input = { .type = TRAMA_INPUT_QUIT };
            push_input(sdl, &input);
            break;
        }
        case SDL_WINDOWEVENT:
            if (event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                event->window.event == SDL_WINDOWEVENT_RESIZED) {
                TramaInput input = { .type = TRAMA_INPUT_RESIZED };
                push_input(sdl, &input);
            } else if (event->window.event == SDL_WINDOWEVENT_EXPOSED) {
                TramaInput input = { .type = TRAMA_INPUT_EXPOSED };
                push_input(sdl, &input);
            }
            break;
        case SDL_RENDER_TARGETS_RESET:
        case SDL_RENDER_DEVICE_RESET: {
            // Las texturas pueden haberse perdido: se sube todo otra vez.
            sdl->texture_stale = true;
            TramaInput input = { .type = TRAMA_INPUT_EXPOSED };
            push_input(sdl, &input);
            break;
        }
        case SDL_MOUSEWHEEL:
            push_wheel(sdl, (float)event->wheel.x, (float)event->wheel.y, false);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            TramaButton button = event->button.button == SDL_BUTTON_LEFT ? TRAMA_BUTTON_LEFT
                               : event->button.button == SDL_BUTTON_RIGHT ? TRAMA_BUTTON_RIGHT
                               : event->button.button == SDL_BUTTON_MIDDLE ? TRAMA_BUTTON_MIDDLE
                               : event->button.button == SDL_BUTTON_X1 ? TRAMA_BUTTON_BACK
                               : event->button.button == SDL_BUTTON_X2 ? TRAMA_BUTTON_FORWARD : 0;
            if (!button) break;
            TramaInput input = {
                .type = event->type == SDL_MOUSEBUTTONDOWN ? TRAMA_INPUT_BUTTON_DOWN : TRAMA_INPUT_BUTTON_UP,
                .x = event->button.x, .y = event->button.y, .button = button,
            };
            push_input(sdl, &input);
            break;
        }
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            push_key(sdl, &event->key, event->type == SDL_KEYDOWN);
            break;
        case SDL_TEXTINPUT: {
            TramaInput input = { .type = TRAMA_INPUT_TEXT };
            snprintf(input.text, sizeof input.text, "%s", event->text.text);
            push_input(sdl, &input);
            break;
        }
        default:
            break;
    }
}

static bool sdl_next_input(TramaBackend *backend, TramaInput *input) {
    SdlBackend *sdl = sdl_of(backend);
    if (sdl->frame_done) {
        sdl->frame_done = false;
        SDL_GetWindowSize(sdl->window, &sdl->width, &sdl->height);
        if (sdl->pointer.release_next) {
            // El clic hecho con el dedo se suelta un frame después de pulsarlo.
            sdl->pointer.holding = false;
            sdl->pointer.release_next = false;
            push_button(sdl, TRAMA_INPUT_BUTTON_UP, (int)sdl->pointer.x, (int)sdl->pointer.y);
        }
    }
    SDL_Event event;
    while (!pop_input(sdl, input)) {
        if (!SDL_PollEvent(&event)) {
            sdl->frame_done = true;
            return false;
        }
        translate(sdl, &event);
    }
    return true;
}

static void sdl_pointer(TramaBackend *backend, TramaPointerState *state) {
    SdlBackend *sdl = sdl_of(backend);
    Uint32 buttons = SDL_GetMouseState(&state->x, &state->y);
    if (sdl->pointer.active) {   // la posición la lleva el puntero propio
        state->x = (int)sdl->pointer.x;
        state->y = (int)sdl->pointer.y;
        if (sdl->pointer.holding) buttons |= SDL_BUTTON_LMASK;
    }
    state->left_down = (buttons & SDL_BUTTON_LMASK) != 0;
    SDL_Keymod mods = SDL_GetModState();
    state->shift = (mods & KMOD_SHIFT) != 0;
    state->ctrl = (mods & KMOD_CTRL) != 0;
    state->alt = (mods & KMOD_ALT) != 0;
}

static void sdl_size(TramaBackend *backend, int *width, int *height, float *scale) {
    SdlBackend *sdl = sdl_of(backend);
    SDL_GetWindowSize(sdl->window, width, height);
    sdl->width = *width;
    sdl->height = *height;
    int pixel_width = 0, pixel_height = 0;
    *scale = 1.0f;
    if (sdl->gl) SDL_GL_GetDrawableSize(sdl->window, &pixel_width, &pixel_height);
    if (*width > 0 && (sdl->gl || SDL_GetRendererOutputSize(sdl->renderer, &pixel_width, &pixel_height) == 0) &&
        pixel_width > 0) {
        float measured = (float)pixel_width / (float)*width;
        if (measured >= 0.5f && measured <= 4.0f) *scale = measured;
    }
}

static void sdl_geometry(TramaBackend *backend, TramaFrameInfo *info) {
    SdlBackend *sdl = sdl_of(backend);
    SDL_GetWindowPosition(sdl->window, &info->x, &info->y);
    info->focused = (SDL_GetWindowFlags(sdl->window) & SDL_WINDOW_INPUT_FOCUS) != 0;
    SDL_Rect bounds;
    int display = SDL_GetWindowDisplayIndex(sdl->window);
    if (display >= 0 && SDL_GetDisplayBounds(display, &bounds) == 0) {
        info->screen_x = bounds.x;
        info->screen_y = bounds.y;
        info->screen_width = bounds.w;
        info->screen_height = bounds.h;
    }
}

// Flecha del cursor propio: borde negro y relleno blanco, con la punta en
// la posición del puntero. La flecha (cóncava) son dos triángulos: la cabeza
// y el rabo.
static void render_cursor(SdlBackend *sdl) {
    int out_w = 0, out_h = 0;
    if (SDL_GetRendererOutputSize(sdl->renderer, &out_w, &out_h) != 0 || sdl->width <= 0 || sdl->height <= 0)
        return;
    float sx = (float)out_w / (float)sdl->width, sy = (float)out_h / (float)sdl->height;
    float px = sdl->pointer.x * sx, py = sdl->pointer.y * sy;
    float u = sx > 1.0f ? sx : 1.0f;   // tamaño en píxeles reales (más grande en HiDPI)
    // cabeza: punta, abajo, derecha; rabo: un cuadrilátero en dos triángulos
    static const float shape[] = {
        0, 0,  0, 17,  12, 12,
        4, 12,  7, 20,  10, 19,
        4, 12,  10, 19,  7, 11,
    };
    // Borde: la silueta en negro, desplazada un poco en cuatro direcciones;
    // encima, el relleno blanco.
    static const float offsets[5][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { 0, 0 } };
    SDL_Vertex v[9];
    for (int pass = 0; pass < 5; pass++) {
        SDL_Color color = pass < 4 ? (SDL_Color){ 0, 0, 0, 255 } : (SDL_Color){ 255, 255, 255, 255 };
        for (int i = 0; i < 9; i++) {
            v[i].position = (SDL_FPoint){ px + (shape[i * 2] + offsets[pass][0]) * u,
                                          py + (shape[i * 2 + 1] + offsets[pass][1]) * u };
            v[i].color = color;
            v[i].tex_coord = (SDL_FPoint){ 0, 0 };
        }
        SDL_RenderGeometry(sdl->renderer, NULL, v, 9, NULL, 0);
    }
}

static bool sdl_present(TramaBackend *backend, const uint32_t *pixels, int pixel_width, int pixel_height,
                        const TramaRegion *changed) {
    SdlBackend *sdl = sdl_of(backend);
    if (sdl->gl) {
        // ThorVG ya pintó en la ventana; sin cambios, se deja lo que se ve.
        if (changed && (changed->width <= 0 || changed->height <= 0)) return true;
        SDL_GL_SwapWindow(sdl->window);
        return true;
    }
    if (!sdl->texture || sdl->texture_width != pixel_width || sdl->texture_height != pixel_height) {
        SDL_Texture *texture = SDL_CreateTexture(sdl->renderer, SDL_PIXELFORMAT_ARGB8888,
                                                 SDL_TEXTUREACCESS_STREAMING, pixel_width, pixel_height);
        if (!texture) goto failed;
        if (sdl->texture) SDL_DestroyTexture(sdl->texture);
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);   // con su alfa, tal cual
        sdl->texture = texture;
        sdl->texture_width = pixel_width;
        sdl->texture_height = pixel_height;
        sdl->texture_stale = true;
    }
    // La textura guarda el frame anterior: se sube solo lo que cambió.
    SDL_Rect rect = { 0, 0, pixel_width, pixel_height };
    if (changed && !sdl->texture_stale) rect = (SDL_Rect){ changed->x, changed->y, changed->width, changed->height };
    bool upload = rect.w > 0 && rect.h > 0;
    bool cursor_moved = sdl->pointer.active && (sdl->pointer.x != sdl->shown_x || sdl->pointer.y != sdl->shown_y);
    if (!upload && !cursor_moved) return true;   // lo de la pantalla sigue valiendo
    const uint32_t *first = pixels + (size_t)rect.y * (size_t)pixel_width + (size_t)rect.x;
    if ((upload && SDL_UpdateTexture(sdl->texture, &rect, first, pixel_width * (int)sizeof(uint32_t)) != 0) ||
        SDL_RenderClear(sdl->renderer) != 0 ||
        SDL_RenderCopy(sdl->renderer, sdl->texture, NULL, NULL) != 0) {
        goto failed;
    }
    sdl->texture_stale = false;
    if (sdl->pointer.active) render_cursor(sdl);
    sdl->shown_x = sdl->pointer.x;
    sdl->shown_y = sdl->pointer.y;
    SDL_RenderPresent(sdl->renderer);
    return true;
failed:
    snprintf(sdl->error, sizeof sdl->error, "%s", SDL_GetError());
    return false;
}

static void sdl_wait(TramaBackend *backend, double seconds) {
    (void)backend;
    int ms = (int)(seconds * 1000.0);
    if (ms > 0) SDL_WaitEventTimeout(NULL, ms);   // no lo saca de la cola
}

static void *sdl_gl_context(TramaBackend *backend) {
    return sdl_of(backend)->gl;
}

static void *sdl_gl_proc(TramaBackend *backend, const char *name) {
    (void)backend;
    return SDL_GL_GetProcAddress(name);
}

static bool sdl_read_pixels(TramaBackend *backend, uint32_t *pixels, int pixel_width, int pixel_height) {
    SdlBackend *sdl = sdl_of(backend);
    if (!sdl->gl) return false;
    typedef void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *);
    typedef void (*BindFramebuffer)(unsigned, unsigned);
    ReadPixels read = (ReadPixels)SDL_GL_GetProcAddress("glReadPixels");
    BindFramebuffer bind = (BindFramebuffer)SDL_GL_GetProcAddress("glBindFramebuffer");
    if (!read || !bind) return false;
    bind(0x8CA8 /* GL_READ_FRAMEBUFFER */, 0);
    // GL_BGRA + GL_UNSIGNED_INT_8_8_8_8_REV: un uint32_t ARGB por píxel.
    read(0, 0, pixel_width, pixel_height, 0x80E1, 0x8367, pixels);
    // OpenGL da las filas de abajo arriba.
    for (int top = 0, bottom = pixel_height - 1; top < bottom; top++, bottom--) {
        uint32_t *a = pixels + (size_t)top * (size_t)pixel_width, *b = pixels + (size_t)bottom * (size_t)pixel_width;
        for (int x = 0; x < pixel_width; x++) {
            uint32_t t = a[x];
            a[x] = b[x];
            b[x] = t;
        }
    }
    return true;
}

static bool create_cpu_renderer(SdlBackend *sdl) {
    sdl->renderer = SDL_CreateRenderer(sdl->window, -1,
                                       SDL_RENDERER_ACCELERATED | (sdl->no_vsync ? 0 : SDL_RENDERER_PRESENTVSYNC));
    if (!sdl->renderer) sdl->renderer = SDL_CreateRenderer(sdl->window, -1, SDL_RENDERER_SOFTWARE);
    if (!sdl->renderer) {
        snprintf(sdl->error, sizeof sdl->error, "%s", SDL_GetError());
        return false;
    }
    return true;
}

static bool sdl_gl_fallback(TramaBackend *backend) {
    SdlBackend *sdl = sdl_of(backend);
    if (sdl->gl) {
        SDL_GL_DeleteContext(sdl->gl);
        sdl->gl = NULL;
    }
    SDL_GL_ResetAttributes();   // el renderer de SDL pide su propio contexto
    return sdl->renderer || create_cpu_renderer(sdl);
}

static char *sdl_clipboard_get(TramaBackend *backend) {
    SdlBackend *sdl = sdl_of(backend);
    char *text = SDL_GetClipboardText();
    if (!text) {
        snprintf(sdl->error, sizeof sdl->error, "%s", SDL_GetError());
        return NULL;
    }
    char *copy = strdup(text);
    SDL_free(text);
    if (!copy) snprintf(sdl->error, sizeof sdl->error, "out of memory");
    return copy;
}

static bool sdl_clipboard_set(TramaBackend *backend, const char *text) {
    SdlBackend *sdl = sdl_of(backend);
    if (SDL_SetClipboardText(text) == 0) return true;
    snprintf(sdl->error, sizeof sdl->error, "%s", SDL_GetError());
    return false;
}

static const char *sdl_error(TramaBackend *backend) {
    return sdl_of(backend)->error;
}

static void sdl_cursor(TramaBackend *backend, TramaCursor cursor) {
    SdlBackend *sdl = sdl_of(backend);
    static const SDL_SystemCursor shapes[] = {
        [TRAMA_CURSOR_DEFAULT] = SDL_SYSTEM_CURSOR_ARROW,
        [TRAMA_CURSOR_RESIZE_NWSE] = SDL_SYSTEM_CURSOR_SIZENWSE,
        [TRAMA_CURSOR_RESIZE_EW] = SDL_SYSTEM_CURSOR_SIZEWE,
        [TRAMA_CURSOR_RESIZE_NS] = SDL_SYSTEM_CURSOR_SIZENS,
        [TRAMA_CURSOR_POINTER] = SDL_SYSTEM_CURSOR_HAND,
        [TRAMA_CURSOR_TEXT] = SDL_SYSTEM_CURSOR_IBEAM,
        [TRAMA_CURSOR_MOVE] = SDL_SYSTEM_CURSOR_SIZEALL,
        [TRAMA_CURSOR_WAIT] = SDL_SYSTEM_CURSOR_WAIT,
        [TRAMA_CURSOR_NOT_ALLOWED] = SDL_SYSTEM_CURSOR_NO,
    };
    if (!sdl || (unsigned)cursor >= sizeof shapes / sizeof shapes[0]) return;
    if (!sdl->cursors[cursor]) sdl->cursors[cursor] = SDL_CreateSystemCursor(shapes[cursor]);
    if (sdl->cursors[cursor]) SDL_SetCursor(sdl->cursors[cursor]);   // sin cursor del sistema (dummy): nada
}

static void sdl_close(TramaBackend *backend) {
    SdlBackend *sdl = sdl_of(backend);
    if (!sdl) return;
    for (size_t i = 0; i < sizeof sdl->cursors / sizeof sdl->cursors[0]; i++) {
        if (sdl->cursors[i]) SDL_FreeCursor(sdl->cursors[i]);
    }
    if (sdl->window) SDL_StopTextInput();
    if (sdl->texture) SDL_DestroyTexture(sdl->texture);
    if (sdl->renderer) SDL_DestroyRenderer(sdl->renderer);
    if (sdl->gl) SDL_GL_DeleteContext(sdl->gl);
    if (sdl->window) SDL_DestroyWindow(sdl->window);
    SDL_Quit();
    free(sdl);
}

static const TramaBackendOps sdl_ops = {
    .next_input = sdl_next_input,
    .pointer = sdl_pointer,
    .size = sdl_size,
    .geometry = sdl_geometry,
    .present = sdl_present,
    .wait = sdl_wait,
    .gl_context = sdl_gl_context,
    .gl_fallback = sdl_gl_fallback,
    .read_pixels = sdl_read_pixels,
    .cursor = sdl_cursor,
    .gl_proc = sdl_gl_proc,
    .clipboard_get = sdl_clipboard_get,
    .clipboard_set = sdl_clipboard_set,
    .error = sdl_error,
    .close = sdl_close,
};

// ---------------------------------------------------------------- abrir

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

// ¿Hay que pedir X11 para saber la posición de la ventana? En una sesión
// Wayland con XWayland, si nadie eligió driver. (SDL3, y SDL2 a través de
// sdl2-compat como en Arch, prefieren Wayland, donde la posición es 0, 0.)
static const char *desktop_position_driver(const TramaWindowOptions *options) {
    if (options->video_driver || options->fullscreen || !options->needs_desktop_position) return NULL;
    const char *wayland = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    if (!wayland || !*wayland || !x11 || !*x11) return NULL;
    if (getenv("SDL_VIDEODRIVER") || getenv("SDL_VIDEO_DRIVER")) return NULL;
    return "x11";
}

static void set_video_driver(const char *driver) {
    SDL_SetHint(SDL_HINT_VIDEODRIVER, driver);
    SDL_SetHint("SDL_VIDEO_DRIVER", driver);   // nombre de SDL3 (sdl2-compat)
}

// Inicia SDL con el driver que toca. false (con el motivo) si no se pudo.
static bool start_video(const TramaWindowOptions *options, bool *kmsdrm) {
    const char *driver = options->video_driver;
    const char *position_driver = desktop_position_driver(options);
    if (position_driver) {
        set_video_driver(position_driver);
        if (SDL_Init(SDL_INIT_VIDEO) == 0) {
            driver = position_driver;
        } else {
            // Sin XWayland: se sigue con Wayland (la posición será 0, 0).
            fprintf(stderr, "Trama: X11 is not available (%s); the window cannot know where it is on the desktop\n",
                    SDL_GetError());
            SDL_ResetHint(SDL_HINT_VIDEODRIVER);
            SDL_ResetHint("SDL_VIDEO_DRIVER");
        }
    }
    *kmsdrm = driver && strcmp(driver, "kmsdrm") == 0;
    if (*kmsdrm && !options->max_frames && !options->no_keyboard && !input_readable()) {
        fprintf(stderr, "Not opening the screen with KMS/DRM: no keyboard can be read (/dev/input), so it "
                        "could not be closed.\n"
                        "   Add your user to the input group (sudo usermod -aG input $USER, then log in again) "
                        "or run it as root.\n");
        return false;
    }
    if (driver && driver != position_driver) set_video_driver(driver);
    // Con KMS/DRM, los toques no se convierten en ratón (lo hace el puntero propio).
    if (*kmsdrm) SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    // (Si X11 para la posición ya se inició, no hace falta otra vez.)
    bool started = position_driver && driver == position_driver;
    if (!started && SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "Could not start SDL%s%s: %s\n", driver ? " with the video driver " : "",
                driver ? driver : "", SDL_GetError());
        if (*kmsdrm) explain_kmsdrm();
        return false;
    }
    return true;
}

// ¿Se pinta con la GPU? TRAMA_RENDERER=cpu|gpu lo elige; si no, la GPU en
// un escritorio (X11, Wayland) y la CPU sin él (KMS/DRM, dummy) y para las
// capturas. Con el puntero propio, siempre la CPU (SDL lo dibuja encima de
// la textura).
static bool use_gpu(const TramaWindowOptions *options, const char *driver, bool own_pointer) {
    const char *choice = getenv("TRAMA_RENDERER");
    if (own_pointer || (choice && strcmp(choice, "cpu") == 0)) return false;
    if (choice && (strcmp(choice, "gpu") == 0 || strcmp(choice, "gl") == 0)) return true;
    // Una capa solo se puede pintar con la GPU, también en las capturas ("dummy" no tiene).
    if (options->layer) return !driver || strcmp(driver, "dummy") != 0;
    if (options->capture_path) return false;
    return driver && (strcmp(driver, "x11") == 0 || strcmp(driver, "wayland") == 0);
}

TramaBackend *trama_backend_sdl_open(const TramaWindowOptions *options) {
    // La clase de la ventana: SDL2 la lee de estas variables al crearla.
    if (options->window_class && *options->window_class) {
        setenv("SDL_VIDEO_X11_WMCLASS", options->window_class, 1);
        setenv("SDL_VIDEO_WAYLAND_WMCLASS", options->window_class, 1);
    }
    if (options->transparent) SDL_SetHint(SDL_HINT_VIDEO_EGL_ALLOW_TRANSPARENCY, "1");
    bool kmsdrm = false;
    if (!start_video(options, &kmsdrm)) return NULL;
    SdlBackend *sdl = calloc(1, sizeof *sdl);
    if (!sdl) {
        fprintf(stderr, "Could not open the window: out of memory\n");
        SDL_Quit();
        return NULL;
    }
    sdl->base.ops = &sdl_ops;
    const char *vsync = getenv("TRAMA_VSYNC");
    sdl->no_vsync = vsync && *vsync ? strcmp(vsync, "0") == 0 : options->no_vsync;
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
    // TRAMA_POINTER=relative|absolute fuerza el modo; por defecto, el puntero
    // propio solo con KMS/DRM (en un escritorio lo hace el sistema).
    const char *mode = getenv("TRAMA_POINTER");
    const char *current = SDL_GetCurrentVideoDriver();
    bool own_pointer = mode ? strcmp(mode, "relative") == 0 : (current && strcmp(current, "kmsdrm") == 0);
    int x = options->position_provided && !options->fullscreen ? options->x : (int)SDL_WINDOWPOS_CENTERED;
    int y = options->position_provided && !options->fullscreen ? options->y : (int)SDL_WINDOWPOS_CENTERED;
    const char *title = options->title ? options->title : "Trama";
    if (options->transparent) flags |= WINDOW_TRANSPARENT;
    if (use_gpu(options, current, own_pointer)) {
        // OpenGL 3.3 (lo que pide ThorVG), con stencil para los recortes.
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        if (options->transparent) SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
        sdl->window = SDL_CreateWindow(title, x, y, width, height, flags | SDL_WINDOW_OPENGL);
        if (sdl->window) sdl->gl = SDL_GL_CreateContext(sdl->window);
        if (sdl->gl && SDL_GL_MakeCurrent(sdl->window, sdl->gl) == 0) {
            SDL_GL_SetSwapInterval(sdl->no_vsync ? 0 : 1);
        } else {
            fprintf(stderr, "Trama: OpenGL 3.3 is not available (%s); drawing with the CPU\n", SDL_GetError());
            if (sdl->gl) SDL_GL_DeleteContext(sdl->gl);
            if (sdl->window) SDL_DestroyWindow(sdl->window);
            sdl->gl = NULL;
            sdl->window = NULL;
            SDL_GL_ResetAttributes();
        }
    }
    if (!sdl->window) sdl->window = SDL_CreateWindow(title, x, y, width, height, flags);
    if (!sdl->window) {
        if (kmsdrm) {
            fprintf(stderr, "Could not open the screen with KMS/DRM: %s\n", SDL_GetError());
            explain_kmsdrm();
        } else {
            fprintf(stderr, "Could not create the window. Check that there is a graphical session "
                            "(DISPLAY or WAYLAND_DISPLAY), or use trama.screen to draw without one: %s\n",
                    SDL_GetError());
        }
        sdl_close(&sdl->base);
        return NULL;
    }
    if (options->fullscreen) SDL_ShowCursor(SDL_ENABLE);
    const char *speed = getenv("TRAMA_POINTER_SPEED");
    sdl->pointer.speed = speed && atof(speed) > 0 ? (float)atof(speed) : 1.0f;
    const char *debug = getenv("TRAMA_INPUT_DEBUG");
    sdl->pointer.debug = debug && *debug && strcmp(debug, "0") != 0;
    const char *touch = getenv("TRAMA_TOUCH");
    sdl->pointer.touch_mode = !touch ? 0 : strcmp(touch, "absolute") == 0 ? 1 : strcmp(touch, "relative") == 0 ? 2 : 0;
    if (!sdl->gl && !create_cpu_renderer(sdl)) {
        fprintf(stderr, "Could not create the SDL renderer: %s\n", sdl->error);
        sdl_close(&sdl->base);
        return NULL;
    }
    SDL_GetWindowSize(sdl->window, &sdl->width, &sdl->height);
    sdl->pointer.x = sdl->width / 2.0f;
    sdl->pointer.y = sdl->height / 2.0f;
    if (own_pointer) pointer_start(sdl);
    SDL_StartTextInput();
    return &sdl->base;
}
