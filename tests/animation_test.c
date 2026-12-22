// Motor de animaciones (animation.c): curvas, transiciones de color y de
// número con un reloj de prueba, interrupciones, olvido y límite de fps.

#include "animation.h"
#include "markup.h"
#include "ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static double fake_time;
static double fake_clock(void) { return fake_time; }

static bool near(float a, float b, float tolerance) { return fabsf(a - b) <= tolerance; }

// Un fotograma a la hora `t` que pide la opacidad del elemento 1.
static float opacity_at(double t, const TramaTransition *transition, float target) {
    fake_time = t;
    trama_animation_begin_frame();
    return trama_animation_number(1, TRAMA_ANIMATED_OPACITY, transition, target);
}

static void test_parsing(void) {
    unsigned properties = 99;
    assert(trama_transition_parse_properties("all", &properties) && properties == TRAMA_TRANSITION_ALL);
    assert(trama_transition_parse_properties("true", &properties) && properties == TRAMA_TRANSITION_ALL);
    assert(trama_transition_parse_properties("colors", &properties) && properties == TRAMA_TRANSITION_COLORS);
    assert(trama_transition_parse_properties("opacity", &properties) && properties == TRAMA_TRANSITION_OPACITY);
    assert(trama_transition_parse_properties("none", &properties) && properties == TRAMA_TRANSITION_NONE);
    assert(trama_transition_parse_properties("transform", &properties) && properties == TRAMA_TRANSITION_TRANSFORM);
    assert(TRAMA_TRANSITION_ALL & TRAMA_TRANSITION_TRANSFORM);
    assert(!trama_transition_parse_properties("size", &properties));
    assert(!trama_transition_parse_properties(NULL, &properties));

    TramaEase ease;
    assert(trama_ease_parse("linear", &ease) && ease == TRAMA_EASE_LINEAR);
    assert(trama_ease_parse("in", &ease) && ease == TRAMA_EASE_IN);
    assert(trama_ease_parse("out", &ease) && ease == TRAMA_EASE_OUT);
    assert(trama_ease_parse("in-out", &ease) && ease == TRAMA_EASE_IN_OUT);
    assert(trama_ease_parse("emphasized", &ease) && ease == TRAMA_EASE_EMPHASIZED);
    assert(trama_ease_parse("spring", &ease) && ease == TRAMA_EASE_SPRING && trama_ease_is_spring(ease));
    assert(trama_ease_parse("snappy", &ease) && ease == TRAMA_EASE_SNAPPY && trama_ease_bounce(ease) > 0.0f);
    assert(trama_ease_parse("bouncy", &ease) && ease == TRAMA_EASE_BOUNCY);
    assert(!trama_ease_is_spring(TRAMA_EASE_OUT) && trama_ease_bounce(TRAMA_EASE_SPRING) == 0.0f);
    assert(!trama_ease_parse("bounce", &ease));
    assert(!trama_ease_parse(NULL, &ease));
}

static void test_curves(void) {
    for (int e = TRAMA_EASE_LINEAR; e <= TRAMA_EASE_IN_OUT; e++) {
        assert(trama_ease_apply((TramaEase)e, -1.0f) == 0.0f);
        assert(trama_ease_apply((TramaEase)e, 0.0f) == 0.0f);
        assert(trama_ease_apply((TramaEase)e, 1.0f) == 1.0f);
        assert(trama_ease_apply((TramaEase)e, 2.0f) == 1.0f);
        // Siempre crecen.
        float last = 0.0f;
        for (int i = 1; i <= 100; i++) {
            float y = trama_ease_apply((TramaEase)e, (float)i / 100.0f);
            assert(y >= last - 1e-4f);
            last = y;
        }
    }
    assert(near(trama_ease_apply(TRAMA_EASE_LINEAR, 0.3f), 0.3f, 1e-6f));
    // Valores de las curvas de CSS (calculados aparte): in empieza
    // despacio, out deprisa e in-out despacio y acaba deprisa.
    assert(near(trama_ease_apply(TRAMA_EASE_IN, 0.5f), 0.3248f, 2e-3f));
    assert(near(trama_ease_apply(TRAMA_EASE_OUT, 0.5f), 0.8392f, 2e-3f));
    assert(near(trama_ease_apply(TRAMA_EASE_IN_OUT, 0.1f), 0.0259f, 2e-3f));
    assert(near(trama_ease_apply(TRAMA_EASE_IN_OUT, 0.5f), 0.7756f, 2e-3f));

    assert(strcmp(trama_ease_css(TRAMA_EASE_LINEAR), "linear") == 0);
    assert(strcmp(trama_ease_css(TRAMA_EASE_IN_OUT), "cubic-bezier(0.4,0,0.2,1)") == 0);
    assert(strcmp(trama_ease_css(TRAMA_EASE_OUT), "cubic-bezier(0,0,0.2,1)") == 0);
}

// Muelles: la solución exacta no depende de los fotogramas; sin rebote no
// se pasa; con rebote, sí; y llega.
static void test_springs(void) {
    float x60 = 0.0f, v60 = 0.0f, x144 = 0.0f, v144 = 0.0f;
    for (int i = 0; i < 18; i++) trama_spring_step(&x60, &v60, 100.0f, 1.0f / 60.0f, 0.45f, 0.15f);
    for (int i = 0; i < 36; i++) trama_spring_step(&x144, &v144, 100.0f, 1.0f / 120.0f, 0.45f, 0.15f);
    assert(near(x60, x144, 0.05f) && near(v60, v144, 0.5f));
    // Una llamada larga da lo mismo que muchas cortas.
    float x1 = 0.0f, v1 = 0.0f;
    trama_spring_step(&x1, &v1, 100.0f, 0.3f, 0.45f, 0.15f);
    assert(near(x1, x60, 0.05f));

    float max_smooth = 0.0f, max_bouncy = 0.0f, x = 0.0f, v = 0.0f, y = 0.0f, w = 0.0f;
    for (int i = 0; i < 240; i++) {
        trama_spring_step(&x, &v, 1.0f, 1.0f / 120.0f, 0.45f, 0.0f);
        trama_spring_step(&y, &w, 1.0f, 1.0f / 120.0f, 0.45f, 0.3f);
        max_smooth = fmaxf(max_smooth, x);
        max_bouncy = fmaxf(max_bouncy, y);
    }
    assert(max_smooth <= 1.0f + 1e-4f && near(x, 1.0f, 1e-3f));
    assert(max_bouncy > 1.03f && near(y, 1.0f, 2e-3f));
    // Sin duración llega ya; se queda quieto en menos de un segundo.
    x = 0.0f; v = 5.0f;
    trama_spring_step(&x, &v, 3.0f, 0.016f, 0.0f, 0.0f);
    assert(x == 3.0f && v == 0.0f);
    float settle = trama_spring_settle_time(0.45f, 0.0f);
    assert(settle > 0.3f && settle < 1.0f);
    assert(trama_spring_settle_time(0.45f, 0.3f) > settle * 0.8f);

    // Como curva (CSS y trama_ease_apply): de 0 a 1; bouncy se pasa de 1.
    assert(trama_ease_apply(TRAMA_EASE_SPRING, 0.0f) == 0.0f && trama_ease_apply(TRAMA_EASE_SPRING, 1.0f) == 1.0f);
    float peak = 0.0f;
    for (int i = 1; i < 100; i++) peak = fmaxf(peak, trama_ease_apply(TRAMA_EASE_BOUNCY, (float)i / 100.0f));
    assert(peak > 1.02f);
    assert(strncmp(trama_ease_css(TRAMA_EASE_SPRING), "linear(0,", 9) == 0);
    const char *css = trama_ease_css(TRAMA_EASE_BOUNCY);
    assert(strstr(css, ",1)") && css[strlen(css) - 1] == ')');
    assert(strcmp(trama_ease_css(TRAMA_EASE_EMPHASIZED), "cubic-bezier(0.2,0,0,1)") == 0);

    // En el motor: interrumpido a medio camino, sigue desde donde va y con
    // su velocidad (sin saltos ni pararse).
    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    TramaTransition spring = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_SPRING, .duration = 0.4f };
    assert(opacity_at(50.0, &spring, 0.0f) == 0.0f);
    float a = opacity_at(50.1, &spring, 1.0f);      // empieza ahora: aún en 0
    assert(a == 0.0f && trama_animation_running());
    float b = opacity_at(50.2, &spring, 1.0f);
    float c = opacity_at(50.25, &spring, 1.0f);
    assert(b > 0.0f && c > b && c < 1.0f);
    float speed = (c - b) / 0.05f;
    // Ahora vuelve a 0: el primer paso aún sube (lleva inercia).
    float d = opacity_at(50.26, &spring, 0.0f);
    assert(d > c - 0.001f);
    assert(speed > 0.0f);
    for (double t = 50.27; t < 52.0; t += 1.0 / 60.0) d = opacity_at(t, &spring, 0.0f);
    assert(d == 0.0f && !trama_animation_running());

    // trama_motion (salidas, soltar lo arrastrado).
    TramaMotion motion = { 0 };
    trama_motion_to(&motion, 1.0f, 10.0);
    TramaTransition linear = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_LINEAR, .duration = 0.2f };
    assert(trama_motion_step(&motion, &linear, 10.1) && near(motion.value, 0.5f, 1e-4f));
    assert(!trama_motion_step(&motion, &linear, 10.3) && motion.value == 1.0f);
    motion = (TramaMotion){ .value = 0.0f, .velocity = 10.0f, .moving = true };
    trama_motion_to(&motion, 0.0f, 20.0);   // ya está en el destino, pero con velocidad: se pasa y vuelve
    assert(trama_motion_step(&motion, &spring, 20.05) && motion.value > 0.0f);
    double t = 20.05;
    while (trama_motion_step(&motion, &spring, t += 1.0 / 60.0) && t < 25.0) {}
    assert(motion.value == 0.0f && t < 22.0);
    trama_animation_set_clock(NULL);
}

// Entrada y salida: nombres, cómo se ven y que la entrada llega a su sitio.
static void test_presence(void) {
    TramaPresence presence;
    assert(trama_presence_parse("zoom", &presence) && presence == TRAMA_PRESENCE_ZOOM);
    assert(trama_presence_parse("slide-up", &presence) && presence == TRAMA_PRESENCE_SLIDE_UP);
    assert(trama_presence_parse("expand-x", &presence) && presence == TRAMA_PRESENCE_EXPAND_X);
    assert(!trama_presence_parse("explode", &presence) && !trama_presence_parse(NULL, &presence));
    assert(strcmp(trama_presence_name(TRAMA_PRESENCE_POP), "pop") == 0);

    TramaTransform t = TRAMA_TRANSFORM_IDENTITY;
    float opacity = 1.0f;
    trama_presence_sample(TRAMA_PRESENCE_ZOOM, 1.0f, &t, &opacity);
    assert(opacity == 0.0f && near(t.scale, 0.92f, 1e-5f));
    t = TRAMA_TRANSFORM_IDENTITY;
    opacity = 1.0f;
    trama_presence_sample(TRAMA_PRESENCE_SLIDE_UP, 0.5f, &t, &opacity);
    assert(near(opacity, 0.5f, 1e-5f) && near(t.y, 12.0f, 1e-5f));
    t = TRAMA_TRANSFORM_IDENTITY;
    opacity = 1.0f;
    trama_presence_sample(TRAMA_PRESENCE_POP, -0.1f, &t, &opacity);   // un muelle que se pasa
    assert(opacity == 1.0f && t.scale > 1.0f);
    t = TRAMA_TRANSFORM_IDENTITY;
    trama_presence_sample(TRAMA_PRESENCE_EXPAND, 1.0f, &t, &opacity);   // no es una transformación
    assert(t.scale == 1.0f && opacity == 1.0f);

    // Sin transition: entrada con muelle, salida rápida; con ella, la suya.
    TramaTransition enter = trama_presence_transition(NULL, false), leave = trama_presence_transition(NULL, true);
    assert(trama_ease_is_spring(enter.ease) && enter.duration > 0.0f);
    assert(leave.ease == TRAMA_EASE_IN && leave.duration <= 0.25f);
    TramaTransition own = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_OUT, .duration = 0.3f, .delay = 0.1f };
    assert(trama_presence_transition(&own, false).delay == 0.1f && trama_presence_transition(&own, true).delay == 0.0f);

    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    TramaTransition curve = { .properties = TRAMA_TRANSITION_ALL, .ease = TRAMA_EASE_LINEAR, .duration = 0.2f };
    float alpha[3];
    double times[3] = { 70.0, 70.1, 70.3 };
    for (int i = 0; i < 3; i++) {
        fake_time = times[i];
        trama_animation_begin_frame();
        t = TRAMA_TRANSFORM_IDENTITY;
        alpha[i] = 1.0f;
        trama_animation_enter(5, TRAMA_PRESENCE_FADE, &curve, &t, &alpha[i]);
    }
    assert(alpha[0] == 0.0f && near(alpha[1], 0.5f, 1e-3f) && alpha[2] == 1.0f);
    trama_animation_set_clock(NULL);
}

static void test_numbers(void) {
    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    TramaTransition linear = { TRAMA_TRANSITION_ALL, 1.0f, 0.0f, TRAMA_EASE_LINEAR };

    // La primera vez no hay transición.
    assert(opacity_at(10.0, &linear, 1.0f) == 1.0f);
    assert(!trama_animation_running());
    assert(opacity_at(10.1, &linear, 1.0f) == 1.0f);

    // Cambia el target: va de 1 a 0 en un segundo.
    assert(opacity_at(11.0, &linear, 0.0f) == 1.0f);
    assert(trama_animation_running());
    assert(near(opacity_at(11.25, &linear, 0.0f), 0.75f, 1e-4f));
    assert(near(opacity_at(11.5, &linear, 0.0f), 0.5f, 1e-4f));
    assert(trama_animation_running());

    // Se interrumpe a medias: la nueva empieza desde lo que se ve (0.5).
    assert(near(opacity_at(11.5, &linear, 1.0f), 0.5f, 1e-4f));
    assert(near(opacity_at(12.0, &linear, 1.0f), 0.75f, 1e-4f));
    assert(opacity_at(12.5, &linear, 1.0f) == 1.0f);
    assert(!trama_animation_running());
    assert(opacity_at(13.0, &linear, 1.0f) == 1.0f);

    // Sin transición (o sin esa propiedad) cambia de golpe.
    TramaTransition colors_only = { TRAMA_TRANSITION_COLORS, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    assert(opacity_at(14.0, &colors_only, 0.2f) == 0.2f);
    assert(opacity_at(14.1, NULL, 0.6f) == 0.6f);
    assert(!trama_animation_running());

    // Con retraso: espera sin moverse y luego anima.
    TramaTransition delayed = { TRAMA_TRANSITION_OPACITY, 1.0f, 0.5f, TRAMA_EASE_LINEAR };
    assert(opacity_at(20.0, &delayed, 0.6f) == 0.6f);
    assert(near(opacity_at(20.0, &delayed, 0.0f), 0.6f, 1e-4f));
    assert(near(opacity_at(20.4, &delayed, 0.0f), 0.6f, 1e-4f));
    assert(trama_animation_running());   // esperando también cuenta
    assert(near(opacity_at(21.0, &delayed, 0.0f), 0.3f, 1e-4f));
    assert(opacity_at(21.6, &delayed, 0.0f) == 0.0f);

    // Un fotograma sin dibujarlo: se olvida y vuelve sin transición.
    fake_time = 30.0;
    trama_animation_begin_frame();
    assert(opacity_at(30.1, &linear, 1.0f) == 1.0f);
    assert(!trama_animation_running());

    // Otra página: reset también olvida.
    assert(opacity_at(31.0, &linear, 0.0f) == 1.0f);
    trama_animation_reset();
    assert(opacity_at(31.5, &linear, 0.0f) == 0.0f);
}

static void test_colors(void) {
    trama_animation_reset();
    TramaTransition linear = { TRAMA_TRANSITION_COLORS, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    Clay_Color clear = { 0, 0, 0, 0 };
    Clay_Color red = { 255, 0, 0, 255 };
    Clay_Color blue = { 0, 0, 255, 255 };

    fake_time = 40.0;
    trama_animation_begin_frame();
    Clay_Color c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, clear);
    assert(c.a == 0.0f);

    // De transparente a rojo: se mezcla premultiplicado, sin pasar por negro.
    fake_time = 41.0;
    trama_animation_begin_frame();
    c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, red);
    assert(c.a == 0.0f);
    fake_time = 41.5;
    trama_animation_begin_frame();
    c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, red);
    assert(near(c.a, 127.5f, 0.5f) && near(c.r, 255.0f, 0.5f) && c.g == 0.0f && c.b == 0.0f);

    // Propiedades del mismo elemento son independientes, y elementos distintos también.
    Clay_Color text = trama_animation_color(7, TRAMA_ANIMATED_COLOR, &linear, blue);
    assert(text.b == 255.0f && text.a == 255.0f);
    Clay_Color other = trama_animation_color(8, TRAMA_ANIMATED_BACKGROUND, &linear, blue);
    assert(other.b == 255.0f);

    // De rojo a azul pasa por la mitad.
    fake_time = 43.0;
    trama_animation_begin_frame();
    c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, red);
    assert(c.r == 255.0f);
    fake_time = 44.0;
    trama_animation_begin_frame();
    c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, blue);
    fake_time = 44.5;
    trama_animation_begin_frame();
    c = trama_animation_color(7, TRAMA_ANIMATED_BACKGROUND, &linear, blue);
    assert(near(c.r, 127.5f, 0.5f) && near(c.b, 127.5f, 0.5f) && c.a == 255.0f);

    // El mismo elemento dibujado dos veces en un fotograma: cada copia
    // lleva su propia transición.
    fake_time = 50.0;
    trama_animation_begin_frame();
    Clay_Color first = trama_animation_color(9, TRAMA_ANIMATED_BORDER, &linear, red);
    Clay_Color second = trama_animation_color(9, TRAMA_ANIMATED_BORDER, &linear, blue);
    assert(first.r == 255.0f && second.b == 255.0f);
    fake_time = 51.0;
    trama_animation_begin_frame();
    first = trama_animation_color(9, TRAMA_ANIMATED_BORDER, &linear, red);
    second = trama_animation_color(9, TRAMA_ANIMATED_BORDER, &linear, blue);
    assert(first.r == 255.0f && second.b == 255.0f);
    assert(!trama_animation_running());
}

// Muchos elementos a la vez: la tabla no se rompe (lo que no cabe, sin transición).
static void test_many(void) {
    trama_animation_reset();
    TramaTransition linear = { TRAMA_TRANSITION_OPACITY, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    for (int frame = 0; frame < 3; frame++) {
        fake_time = 60.0 + frame;
        trama_animation_begin_frame();
        for (uint64_t element = 1; element <= 6000; element++) {
            float value = trama_animation_number(element, TRAMA_ANIMATED_OPACITY, &linear, frame == 0 ? 1.0f : 0.0f);
            assert(value >= 0.0f && value <= 1.0f);
        }
    }
    trama_animation_reset();
}

// La tabla empieza pequeña y crece: las transiciones en curso siguen igual
// (1000 elementos la hacen crecer varias veces en el mismo fotograma).
static void test_growth(void) {
    trama_animation_free();
    TramaTransition linear = { TRAMA_TRANSITION_OPACITY, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    const double times[] = { 70.0, 71.0, 71.5 };
    const float targets[] = { 1.0f, 0.0f, 0.0f };
    for (int frame = 0; frame < 3; frame++) {
        fake_time = times[frame];
        trama_animation_begin_frame();
        for (uint64_t element = 1; element <= 1000; element++) {
            float value = trama_animation_number(element, TRAMA_ANIMATED_OPACITY, &linear, targets[frame]);
            if (frame < 2) assert(value == 1.0f);
            else assert(near(value, 0.5f, 1e-4f));   // a mitad del camino, todos
        }
    }
    trama_animation_free();   // y después de soltarla vuelve a funcionar
    fake_time = 80.0;
    trama_animation_begin_frame();
    assert(trama_animation_number(1, TRAMA_ANIMATED_OPACITY, &linear, 0.3f) == 0.3f);
    trama_animation_free();
}

static void test_fps(void) {
    trama_animation_set_max_fps(0.0);
    assert(trama_animation_max_fps() == 0.0);
    assert(trama_animation_pace() == 0.0);
    trama_animation_set_max_fps(-5.0);
    assert(trama_animation_max_fps() == 0.0);
    trama_animation_set_max_fps(NAN);
    assert(trama_animation_max_fps() == 0.0);

    // A 50 fps, 5 fotogramas sin trabajo tardan unos 80 ms (el primero no espera).
    trama_animation_set_max_fps(50.0);
    assert(trama_animation_max_fps() == 50.0);
    trama_animation_set_clock(NULL);
    double start = trama_animation_now();
    for (int i = 0; i < 5; i++) trama_animation_pace();
    double elapsed = trama_animation_now() - start;
    assert(elapsed >= 0.075 && elapsed < 0.5);
    trama_animation_set_max_fps(0.0);
}

// Transformación con transición: los cuatro números a la vez.
static void test_transform(void) {
    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    TramaTransition linear = { TRAMA_TRANSITION_TRANSFORM, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    TramaTransform rest = TRAMA_TRANSFORM_IDENTITY;
    TramaTransform moved = { 100.0f, -20.0f, 2.0f, 90.0f, 0.0f, 0.0f };
    fake_time = 30.0;
    trama_animation_begin_frame();
    TramaTransform t = trama_animation_transform(7, &linear, rest);
    assert(t.x == 0.0f && t.scale == 1.0f);
    fake_time = 31.0;
    trama_animation_begin_frame();
    t = trama_animation_transform(7, &linear, moved);
    assert(t.x == 0.0f && trama_animation_running());
    fake_time = 31.5;
    trama_animation_begin_frame();
    t = trama_animation_transform(7, &linear, moved);
    assert(near(t.x, 50.0f, 1e-3f) && near(t.y, -10.0f, 1e-3f) && near(t.scale, 1.5f, 1e-3f) &&
           near(t.rotate, 45.0f, 1e-3f));
    fake_time = 32.1;
    trama_animation_begin_frame();
    t = trama_animation_transform(7, &linear, moved);
    assert(t.x == 100.0f && t.rotate == 90.0f && !trama_animation_running());
    // transition-colors no mueve: salta.
    TramaTransition colors = { TRAMA_TRANSITION_COLORS, 1.0f, 0.0f, TRAMA_EASE_LINEAR };
    fake_time = 33.0;
    trama_animation_begin_frame();
    t = trama_animation_transform(7, &colors, rest);
    assert(t.x == 0.0f && !trama_animation_running());
    trama_animation_set_clock(NULL);
    trama_animation_reset();
}

static void test_keyframes(void) {
    TramaKeyframes k;
    assert(trama_keyframes_parse("spin", &k) && k == TRAMA_KEYFRAMES_SPIN);
    assert(trama_keyframes_parse("slide-up", &k) && k == TRAMA_KEYFRAMES_SLIDE_UP);
    assert(trama_keyframes_parse("none", &k) && k == TRAMA_KEYFRAMES_NONE);
    assert(!trama_keyframes_parse("spinning", &k) && !trama_keyframes_parse(NULL, &k));
    for (int i = 0; i < TRAMA_KEYFRAMES_COUNT; i++) {
        assert(trama_keyframes_parse(trama_keyframes_name((TramaKeyframes)i), &k) && k == (TramaKeyframes)i);
        TramaTransform t;
        float opacity;
        // Las de entrada terminan donde está el elemento, sin moverlo.
        if (i != TRAMA_KEYFRAMES_NONE && !trama_keyframes_infinite((TramaKeyframes)i)) {
            trama_keyframes_sample((TramaKeyframes)i, 1.0f, &t, &opacity);
            assert(opacity == 1.0f && t.x == 0.0f && t.y == 0.0f && t.scale == 1.0f && t.rotate == 0.0f);
        }
        // Las que se repiten empiezan y acaban igual (sin salto entre
        // vueltas), salvo ping, que vuelve de golpe como en CSS.
        if (trama_keyframes_infinite((TramaKeyframes)i) && i != TRAMA_KEYFRAMES_PING) {
            TramaTransform a, b;
            float oa, ob;
            trama_keyframes_sample((TramaKeyframes)i, 0.0f, &a, &oa);
            trama_keyframes_sample((TramaKeyframes)i, 1.0f, &b, &ob);
            assert(near(oa, ob, 1e-3f) && near(a.x, b.x, 1e-3f) && near(a.y, b.y, 1e-3f) &&
                   near(a.rel_y, b.rel_y, 1e-3f) && near(a.scale, b.scale, 1e-3f) &&
                   near(fmodf(a.rotate, 360.0f), fmodf(b.rotate, 360.0f), 1e-3f));
        }
    }
    TramaTransform t;
    float opacity;
    trama_keyframes_sample(TRAMA_KEYFRAMES_SPIN, 0.25f, &t, &opacity);
    assert(near(t.rotate, 90.0f, 1e-3f));
    trama_keyframes_sample(TRAMA_KEYFRAMES_BOUNCE, 0.0f, &t, &opacity);
    assert(near(t.rel_y, -0.25f, 1e-3f));
    trama_keyframes_sample(TRAMA_KEYFRAMES_BOUNCE, 0.5f, &t, &opacity);
    assert(near(t.rel_y, 0.0f, 1e-3f));
    trama_keyframes_sample(TRAMA_KEYFRAMES_PING, 0.75f, &t, &opacity);
    assert(near(t.scale, 2.0f, 1e-3f) && near(opacity, 0.0f, 1e-3f));
    trama_keyframes_sample(TRAMA_KEYFRAMES_PULSE, 0.5f, &t, &opacity);
    assert(near(opacity, 0.5f, 1e-3f));
    trama_keyframes_sample(TRAMA_KEYFRAMES_SLIDE_UP, 0.0f, &t, &opacity);
    assert(t.y == 16.0f && opacity == 0.0f);

    // Con el motor: empieza al dibujarse; delay espera en el primer fotograma.
    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    for (double now = 50.0; now <= 50.6; now += 0.3) {
        fake_time = now;
        trama_animation_begin_frame();
        TramaTransform at = TRAMA_TRANSFORM_IDENTITY;
        float alpha = 1.0f;
        trama_animation_keyframes(9, TRAMA_KEYFRAMES_FADE_IN, 0.2f, 0.2f, &at, &alpha);
        if (now < 50.2) assert(alpha == 0.0f && trama_animation_running());       // esperando
        else if (now < 50.4) assert(alpha > 0.0f && alpha < 1.0f && trama_animation_running());
        else assert(alpha == 1.0f && !trama_animation_running());
    }
    // Cambiar de animación vuelve a empezar.
    fake_time = 51.0;
    trama_animation_begin_frame();
    TramaTransform at = TRAMA_TRANSFORM_IDENTITY;
    float alpha = 1.0f;
    trama_animation_keyframes(9, TRAMA_KEYFRAMES_ZOOM_IN, 0.0f, 0.0f, &at, &alpha);
    assert(near(at.scale, 0.9f, 1e-3f) && alpha == 0.0f);
    trama_animation_set_clock(NULL);
    trama_animation_reset();
}

// trama_animation_replay: el elemento con ese id vuelve a empezar su
// animación en el fotograma siguiente (lo de dentro, con set_replaying).
static void test_replay(void) {
    trama_animation_set_clock(fake_clock);
    trama_animation_reset();
    uint64_t box = trama_animation_id_key("box");
    assert(box != trama_animation_id_key("other"));
    float alpha = 1.0f;
    TramaTransform at = TRAMA_TRANSFORM_IDENTITY;
    for (double now = 60.0; now <= 61.0; now += 0.5) {   // termina el fade-in
        fake_time = now;
        trama_animation_begin_frame();
        assert(!trama_animation_replay_wanted(box));
        alpha = 1.0f;
        at = TRAMA_TRANSFORM_IDENTITY;
        trama_animation_keyframes(box, TRAMA_KEYFRAMES_FADE_IN, 0.3f, 0.0f, &at, &alpha);
    }
    assert(alpha == 1.0f && !trama_animation_running());
    trama_animation_replay("box");
    trama_animation_replay("box");   // repetido: una vez
    trama_animation_replay("");      // vacío: nada
    trama_animation_replay(NULL);
    fake_time = 61.5;
    trama_animation_begin_frame();
    assert(trama_animation_running());   // hay que dibujarlo
    assert(trama_animation_replay_wanted(box) && !trama_animation_replay_wanted(trama_animation_id_key("other")));
    trama_animation_set_replaying(true);
    alpha = 1.0f;
    at = TRAMA_TRANSFORM_IDENTITY;
    trama_animation_keyframes(box, TRAMA_KEYFRAMES_FADE_IN, 0.3f, 0.0f, &at, &alpha);
    trama_animation_set_replaying(false);
    assert(alpha == 0.0f && trama_animation_running());   // empezó otra vez
    fake_time = 61.65;                                    // y sigue desde ahí
    trama_animation_begin_frame();
    assert(!trama_animation_replay_wanted(box));          // solo un fotograma
    alpha = 1.0f;
    at = TRAMA_TRANSFORM_IDENTITY;
    trama_animation_keyframes(box, TRAMA_KEYFRAMES_FADE_IN, 0.3f, 0.0f, &at, &alpha);
    assert(alpha > 0.0f && alpha < 1.0f);
    trama_animation_set_clock(NULL);
    trama_animation_reset();
}

// Los valores escritos a mano se comprueban al cargar el documento.
static void test_validation(void) {
    static const struct { const char *source; bool ok; } cases[] = {
        { "<ui><row animate=\"spin\" translate-x=\"-8\" rotate=\"-30\" scale=\"1.5\" transition=\"transform\"/></ui>", true },
        { "<ui><row animate=\"twirl\"/></ui>", false },
        { "<ui><row scale=\"-1\"/></ui>", false },
        { "<ui><row rotate=\"x\"/></ui>", false },
        { "<ui><row transition=\"size\"/></ui>", false },
        // Capas, layout, entrada y salida, arrastrar.
        { "<ui><column fixed inset-0 z-10 bg-black/40/><column absolute -top-2 right-[12] anchor-center drag "
          "layout enter-zoom exit-slide-down ease-snappy clip><row drag-handle/></column></ui>", true },
        { "<ui><row layout=\"size\" enter=\"expand\" exit=\"pop\" position=\"fixed\" left=\"-4\" drag=\"x\"/></ui>", true },
        { "<ui><row layout=\"grow\"/></ui>", false },
        { "<ui><row exit=\"expand\"/></ui>", false },
        { "<ui><row exit-expand/></ui>", false },
        { "<ui><row enter-explode/></ui>", false },
        { "<ui><row position=\"sticky\"/></ui>", false },
        { "<ui><row anchor=\"middle\"/></ui>", false },
        { "<ui><row drag=\"z\"/></ui>", false },
        { "<ui><row resize/><row resize-x/><row resize-y/><row resize-none/><row resize=\"x\"/></ui>", true },
        { "<ui><row resize=\"both\"/></ui>", false },
        { "<ui><row z-2000/></ui>", false },
        { "<ui><row top=\"x\"/></ui>", false },
        { "<ui><row ease=\"wobbly\"/></ui>", false },
        { "<ui absolute/>", false },   // la raíz no se saca del flujo
        // Arrastrar y soltar.
        { "<ui><row draggable drag-data=\"a b\" drag-type=\"card\" dragging:scale-105 dragging:shadow-xl/>"
          "<column drop-zone drop-accept=\"card file\" ondrop=\"x\" drop:bg-primary/20 drop:border-primary/></ui>", true },
        { "<ui><row draggable=\"maybe\"/></ui>", false },
        { "<ui><row dragging:p-4/></ui>", false },
        { "<ui><row drop:w-full/></ui>", false },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        MarkupDocument document;
        char error[256] = "";
        bool ok = markup_parse(&document, cases[i].source, strlen(cases[i].source)) &&
                  markup_validate(&document) &&
                  trama_ui_validate_styles(document.root, error, sizeof error);
        assert(ok == cases[i].ok);
        markup_free(&document);
    }
}

int main(void) {
    test_parsing();
    test_springs();
    test_presence();
    test_curves();
    test_numbers();
    test_colors();
    test_many();
    test_growth();
    test_fps();
    test_transform();
    test_keyframes();
    test_replay();
    test_validation();
    printf("animation: ok\n");
    return 0;
}
