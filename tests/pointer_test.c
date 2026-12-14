// Puntero propio de KMS/DRM (app.c): un touchpad mueve el cursor desde donde
// estaba, sin saltar a la posición absoluta del dedo; un toque corto es un
// clic; dos dedos desplazan; el "ratón" que SDL inventa con el tacto no
// mueve el cursor y un ratón de verdad sí. Con SDL_VIDEODRIVER=dummy y
// eventos de SDL_PushEvent. Incluye app.c para ver sus funciones static.
#include "../src/app.c"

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

static void frame(TramaApp *app) {
    reset_frame_events(&app->events);
    app->scroll_delta = (Clay_Vector2){ 0.0f, 0.0f };
    assert(poll_events(app));
}

static bool near(float a, float b) { return fabsf(a - b) < 0.5f; }

int main(void) {
    const char *font = trama_app_find_font();
    if (!font) {
        printf("pointer_test: no font, skipped\n");
        return 0;
    }
    TramaApp app = { 0 };
    TramaWindowOptions options = { .fullscreen = true };
    assert(app_open(&app, &options, font));
    pointer_start(&app);   // como con KMS/DRM
    SDL_GetWindowSize(app.window, &app.window_width, &app.window_height);
    float w = (float)app.window_width, h = (float)app.window_height;
    frame(&app);
    float x0 = app.pointer.x, y0 = app.pointer.y;
    assert(near(x0, w / 2) && near(y0, h / 2));

    // 1. Poner el dedo lejos no mueve el cursor (el fallo: saltaba allí).
    push_finger(SDL_FINGERDOWN, 1, 0.9f, 0.9f, 0, 0);
    frame(&app);
    assert(near(app.pointer.x, x0) && near(app.pointer.y, y0));

    // 2. Moverlo lo desplaza desde donde estaba.
    push_finger(SDL_FINGERMOTION, 1, 0.95f, 0.9f, 0.05f, 0.0f);
    frame(&app);
    assert(near(app.pointer.x, x0 + 0.05f * w) && near(app.pointer.y, y0));
    float x1 = app.pointer.x;

    // 3. Levantarlo tras moverse no es un clic.
    push_finger(SDL_FINGERUP, 1, 0.95f, 0.9f, 0, 0);
    frame(&app);
    assert(!app.events.mouse_clicked);

    // 4. Volver a ponerlo en otro sitio tampoco salta: hay estado anterior.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 2, 0.1f, 0.1f, 0, 0);
    push_finger(SDL_FINGERMOTION, 2, 0.1f, 0.12f, 0.0f, 0.02f);
    frame(&app);
    assert(near(app.pointer.x, x1) && near(app.pointer.y, y0 + 0.02f * h));
    push_finger(SDL_FINGERUP, 2, 0.1f, 0.12f, 0, 0);
    frame(&app);
    float y1 = app.pointer.y;

    // 5. Un toque corto sin moverse es un clic, y se suelta en el frame siguiente.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 3, 0.5f, 0.5f, 0, 0);
    push_finger(SDL_FINGERUP, 3, 0.5f, 0.5f, 0, 0);
    frame(&app);
    assert(app.events.mouse_clicked && app.events.mouse_pressed && app.pointer.holding);
    assert(near(app.pointer.x, x1) && near(app.pointer.y, y1));
    frame(&app);
    assert(app.events.mouse_released && !app.pointer.holding);

    // 6. Un toque largo no es un clic.
    push_finger(SDL_FINGERDOWN, 4, 0.5f, 0.5f, 0, 0);
    frame(&app);
    SDL_Delay(TAP_MS + 50);
    push_finger(SDL_FINGERUP, 4, 0.5f, 0.5f, 0, 0);
    frame(&app);
    assert(!app.events.mouse_clicked);

    // 7. Dos dedos desplazan y no mueven el cursor ni hacen clic.
    push_finger(SDL_FINGERDOWN, 5, 0.4f, 0.4f, 0, 0);
    push_finger(SDL_FINGERDOWN, 6, 0.6f, 0.4f, 0, 0);
    push_finger(SDL_FINGERMOTION, 5, 0.4f, 0.5f, 0.0f, 0.1f);
    frame(&app);
    assert(app.events.wheel_moved && app.scroll_delta.y > 0);
    assert(near(app.pointer.x, x1) && near(app.pointer.y, y1));
    push_finger(SDL_FINGERUP, 5, 0.4f, 0.5f, 0, 0);
    push_finger(SDL_FINGERUP, 6, 0.6f, 0.4f, 0, 0);
    frame(&app);
    assert(!app.events.mouse_clicked);

    // 8. El ratón que SDL inventa con el tacto no mueve el cursor.
    SDL_Delay(MOUSE_QUIET_MS + 20);
    push_motion(SDL_TOUCH_MOUSEID, 3, 3, -500, -300);
    frame(&app);
    assert(near(app.pointer.x, x1) && near(app.pointer.y, y1));

    // 9. Un ratón de verdad lo mueve con su desplazamiento (el primer paso
    //    tras una pausa empieza el contacto y no se suma).
    push_motion(1, 400, 300, 1, 0);
    push_motion(1, 410, 296, 10, -4);
    frame(&app);
    assert(near(app.pointer.x, x1 + 10) && near(app.pointer.y, y1 - 4));
    x1 = app.pointer.x;
    y1 = app.pointer.y;

    // 9b. El touchpad como ratón absoluto (el fallo en un portátil real): SDL
    //     da la posición del dedo y xrel es la diferencia con la anterior.
    //     Moverse suma; levantar el dedo y ponerlo lejos no salta.
    SDL_Delay(MOTION_GAP_MS + 30);
    push_motion(1, 50, 50, -360, -246);    // dedo puesto lejos: contacto nuevo
    push_motion(1, 58, 53, 8, 3);          // se mueve: suma
    frame(&app);
    assert(near(app.pointer.x, x1 + 8) && near(app.pointer.y, y1 + 3));
    SDL_Delay(MOTION_GAP_MS + 30);
    push_motion(1, 900, 700, 842, 647);    // levantado y puesto en la otra esquina
    push_motion(1, 895, 700, -5, 0);
    frame(&app);
    assert(near(app.pointer.x, x1 + 3) && near(app.pointer.y, y1 + 3));
    // ...y el cursor de SDL ya no se mueve con warps: lo dibuja Trama.
    assert(app.renderer.cursor_visible && near(app.renderer.cursor_x, app.pointer.x));
    x1 = app.pointer.x;
    y1 = app.pointer.y;

    // 10. El cursor no sale de la pantalla.
    SDL_Delay(100);
    push_finger(SDL_FINGERDOWN, 7, 0.5f, 0.5f, 0, 0);
    push_finger(SDL_FINGERMOTION, 7, 0.5f, 0.5f, 5.0f, 5.0f);
    frame(&app);
    assert(near(app.pointer.x, w - 1) && near(app.pointer.y, h - 1));
    push_finger(SDL_FINGERUP, 7, 0.5f, 0.5f, 0, 0);
    frame(&app);

    // 11. TRAMA_TOUCH=absolute: el dedo está donde toca (pantalla táctil).
    app.pointer.touch_mode = 1;
    push_finger(SDL_FINGERDOWN, 8, 0.25f, 0.5f, 0, 0);
    frame(&app);
    assert(near(app.pointer.x, 0.25f * w) && near(app.pointer.y, 0.5f * h) && app.events.mouse_pressed);
    push_finger(SDL_FINGERUP, 8, 0.25f, 0.5f, 0, 0);
    frame(&app);
    app.pointer.touch_mode = 0;
    push_finger(SDL_FINGERDOWN, 9, 0.9f, 0.9f, 0, 0);
    push_finger(SDL_FINGERMOTION, 9, 0.9f, 0.9f, 2.0f, 2.0f);
    frame(&app);
    push_finger(SDL_FINGERUP, 9, 0.9f, 0.9f, 0, 0);
    frame(&app);

    // update_pointer usa la posición del puntero propio.
    int mx = 0, my = 0;
    update_pointer(&app, &mx, &my);
    assert(mx == app.window_width - 1 && my == app.window_height - 1);

    app_close(&app);
    printf("pointer_test: ok\n");
    return 0;
}
