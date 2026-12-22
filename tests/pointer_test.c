// Puntero propio de KMS/DRM (backend_sdl.c): un touchpad mueve el cursor
// desde donde estaba, sin saltar a la posición absoluta del dedo; un toque
// corto es un clic; dos dedos desplazan; el "ratón" que SDL inventa con el
// tacto no mueve el cursor y un ratón de verdad sí. Con SDL_VIDEODRIVER=dummy
// y eventos de SDL_PushEvent; se comprueba lo que el backend entrega
// (TramaInput). Incluye backend_sdl.c para ver sus funciones static.
#include "../src/backend_sdl.c"

#include <assert.h>

static void push_finger(Uint32 type, SDL_FingerID finger, float x, float y, float dx, float dy) {
    SDL_Event e = { 0 };
    e.type = type;
    e.tfinger.touchId = 77;   // un dispositivo que SDL no conoce: no es DIRECT, es un touchpad
    e.tfinger.fingerId = finger;
    e.tfinger.x = x;
    e.tfinger.y = y;
    e.tfinger.dx = dx;
    e.tfinger.dy = dy;
    e.tfinger.timestamp = SDL_GetTicks();
    SDL_PushEvent(&e);
}

static void push_motion(Uint32 which, int x, int y, int xrel, int yrel) {
    SDL_Event e = { 0 };
    e.type = SDL_MOUSEMOTION;
    e.motion.which = which;
    e.motion.x = x;
    e.motion.y = y;
    e.motion.xrel = xrel;
    e.motion.yrel = yrel;
    e.motion.timestamp = SDL_GetTicks();
    SDL_PushEvent(&e);
}

// Lo que la interfaz recibió en un frame.
typedef struct {
    bool pressed, released, wheel_moved;
    float wheel_x, wheel_y;
    int down_x, down_y;
} Frame;

static Frame frame(SdlBackend *sdl) {
    Frame f = { 0 };
    TramaInput input;
    while (sdl->base.ops->next_input(&sdl->base, &input)) {
        if (input.type == TRAMA_INPUT_BUTTON_DOWN && input.button == TRAMA_BUTTON_LEFT) {
            f.pressed = true;
            f.down_x = input.x;
            f.down_y = input.y;
        } else if (input.type == TRAMA_INPUT_BUTTON_UP && input.button == TRAMA_BUTTON_LEFT) {
            f.released = true;
        } else if (input.type == TRAMA_INPUT_WHEEL) {
            f.wheel_moved = true;
            f.wheel_x = input.add ? f.wheel_x + input.dx : input.dx;
            f.wheel_y = input.add ? f.wheel_y + input.dy : input.dy;
        }
    }
    return f;
}

static bool near(float a, float b) { return fabsf(a - b) < 0.5f; }

int main(void) {
    TramaWindowOptions options = { .fullscreen = true };
    TramaBackend *backend = trama_backend_sdl_open(&options);
    assert(backend);
    SdlBackend *sdl = sdl_of(backend);
    pointer_start(sdl);   // como con KMS/DRM
    int width = 0, height = 0;
    float scale = 0;
    backend->ops->size(backend, &width, &height, &scale);
    float w = (float)width, h = (float)height;
    Frame f = frame(sdl);
    float x0 = sdl->pointer.x, y0 = sdl->pointer.y;
    assert(near(x0, w / 2) && near(y0, h / 2));

    // 1. Poner el dedo lejos no mueve el cursor (el fallo: saltaba allí).
    push_finger(SDL_FINGERDOWN, 1, 0.9f, 0.9f, 0, 0);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x0) && near(sdl->pointer.y, y0));

    // 2. Moverlo lo desplaza desde donde estaba.
    push_finger(SDL_FINGERMOTION, 1, 0.95f, 0.9f, 0.05f, 0.0f);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x0 + 0.05f * w) && near(sdl->pointer.y, y0));
    float x1 = sdl->pointer.x;

    // 3. Levantarlo tras moverse no es un clic.
    push_finger(SDL_FINGERUP, 1, 0.95f, 0.9f, 0, 0);
    f = frame(sdl);
    assert(!f.pressed);

    // 4. Volver a ponerlo en otro sitio tampoco salta: hay estado anterior.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 2, 0.1f, 0.1f, 0, 0);
    push_finger(SDL_FINGERMOTION, 2, 0.1f, 0.12f, 0.0f, 0.02f);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x1) && near(sdl->pointer.y, y0 + 0.02f * h));
    push_finger(SDL_FINGERUP, 2, 0.1f, 0.12f, 0, 0);
    f = frame(sdl);
    float y1 = sdl->pointer.y;

    // 5. Un toque corto sin moverse es un clic, y se suelta en el frame siguiente.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 3, 0.5f, 0.5f, 0, 0);
    push_finger(SDL_FINGERUP, 3, 0.5f, 0.5f, 0, 0);
    f = frame(sdl);
    assert(f.pressed && sdl->pointer.holding);
    assert(near(sdl->pointer.x, x1) && near(sdl->pointer.y, y1));
    f = frame(sdl);
    assert(f.released && !sdl->pointer.holding);

    // 6. Un toque largo no es un clic.
    push_finger(SDL_FINGERDOWN, 4, 0.5f, 0.5f, 0, 0);
    f = frame(sdl);
    SDL_Delay(TAP_MS + 50);
    push_finger(SDL_FINGERUP, 4, 0.5f, 0.5f, 0, 0);
    f = frame(sdl);
    assert(!f.pressed);

    // 7. Dos dedos desplazan y no mueven el cursor ni hacen clic.
    push_finger(SDL_FINGERDOWN, 5, 0.4f, 0.4f, 0, 0);
    push_finger(SDL_FINGERDOWN, 6, 0.6f, 0.4f, 0, 0);
    push_finger(SDL_FINGERMOTION, 5, 0.4f, 0.5f, 0.0f, 0.1f);
    f = frame(sdl);
    assert(f.wheel_moved && f.wheel_y > 0);
    assert(near(sdl->pointer.x, x1) && near(sdl->pointer.y, y1));
    push_finger(SDL_FINGERUP, 5, 0.4f, 0.5f, 0, 0);
    push_finger(SDL_FINGERUP, 6, 0.6f, 0.4f, 0, 0);
    f = frame(sdl);
    assert(!f.pressed);

    // 8. El ratón que SDL inventa con el tacto no mueve el cursor.
    SDL_Delay(MOUSE_QUIET_MS + 20);
    push_motion(SDL_TOUCH_MOUSEID, 3, 3, -500, -300);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x1) && near(sdl->pointer.y, y1));

    // 9. Un ratón de verdad lo mueve con su desplazamiento (el primer paso
    //    tras una pausa empieza el contacto y no se suma).
    push_motion(1, 400, 300, 1, 0);
    push_motion(1, 410, 296, 10, -4);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x1 + 10) && near(sdl->pointer.y, y1 - 4));
    x1 = sdl->pointer.x;
    y1 = sdl->pointer.y;

    // 9b. El touchpad como ratón absoluto (el fallo en un portátil real): SDL
    //     da la posición del dedo y xrel es la diferencia con la anterior.
    //     Moverse suma; levantar el dedo y ponerlo lejos no salta.
    SDL_Delay(MOTION_GAP_MS + 30);
    push_motion(1, 50, 50, -360, -246);    // dedo puesto lejos: contacto nuevo
    push_motion(1, 58, 53, 8, 3);          // se mueve: suma
    f = frame(sdl);
    assert(near(sdl->pointer.x, x1 + 8) && near(sdl->pointer.y, y1 + 3));
    SDL_Delay(MOTION_GAP_MS + 30);
    push_motion(1, 900, 700, 842, 647);    // levantado y puesto en la otra esquina
    push_motion(1, 895, 700, -5, 0);
    f = frame(sdl);
    assert(near(sdl->pointer.x, x1 + 3) && near(sdl->pointer.y, y1 + 3));
    // ...y el cursor de SDL ya no se mueve con warps: lo dibuja el backend.
    assert(sdl->pointer.active);
    x1 = sdl->pointer.x;
    y1 = sdl->pointer.y;

    // 10. El cursor no sale de la pantalla.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 7, 0.5f, 0.5f, 0, 0);
    push_finger(SDL_FINGERMOTION, 7, 0.5f, 0.5f, 5.0f, 5.0f);
    f = frame(sdl);
    assert(near(sdl->pointer.x, w - 1) && near(sdl->pointer.y, h - 1));
    push_finger(SDL_FINGERUP, 7, 0.5f, 0.5f, 0, 0);
    f = frame(sdl);

    // 11. TRAMA_TOUCH=absolute: el dedo está donde toca (pantalla táctil).
    sdl->pointer.touch_mode = 1;
    push_finger(SDL_FINGERDOWN, 8, 0.25f, 0.5f, 0, 0);
    f = frame(sdl);
    assert(near(sdl->pointer.x, 0.25f * w) && near(sdl->pointer.y, 0.5f * h) && f.pressed);
    push_finger(SDL_FINGERUP, 8, 0.25f, 0.5f, 0, 0);
    f = frame(sdl);
    sdl->pointer.touch_mode = 0;
    push_finger(SDL_FINGERDOWN, 9, 0.9f, 0.9f, 0, 0);
    push_finger(SDL_FINGERMOTION, 9, 0.9f, 0.9f, 2.0f, 2.0f);
    f = frame(sdl);
    push_finger(SDL_FINGERUP, 9, 0.9f, 0.9f, 0, 0);
    f = frame(sdl);

    // El estado del puntero es la posición del puntero propio.
    TramaPointerState state = { 0 };
    backend->ops->pointer(backend, &state);
    assert(state.x == width - 1 && state.y == height - 1 && !state.left_down);

    // 12. Un botón de verdad llega en la posición del cursor propio, no en
    //     la que dice SDL.
    SDL_Event button = { 0 };
    button.type = SDL_MOUSEBUTTONDOWN;
    button.button.which = 1;
    button.button.button = SDL_BUTTON_LEFT;
    button.button.x = 5;
    button.button.y = 5;
    SDL_PushEvent(&button);
    f = frame(sdl);
    assert(f.pressed && f.down_x == width - 1 && f.down_y == height - 1);

    // 13. Teclas: las que la interfaz trata aparte, con su nombre y Ctrl.
    SDL_Event key = { 0 };
    key.type = SDL_KEYDOWN;
    key.key.keysym.sym = SDLK_RETURN;
    SDL_PushEvent(&key);
    key.key.keysym.sym = SDLK_v;
    SDL_PushEvent(&key);
    TramaInput input;
    assert(backend->ops->next_input(backend, &input));
    assert(input.type == TRAMA_INPUT_KEY_DOWN && input.key == TRAMA_KEY_ENTER && strcmp(input.name, "Return") == 0);
    assert(backend->ops->next_input(backend, &input));
    assert(input.key == TRAMA_KEY_V && strcmp(input.name, "V") == 0);
    assert(!backend->ops->next_input(backend, &input));

    backend->ops->close(backend);
    printf("pointer_test: ok\n");
    return 0;
}
