#ifndef TRAMA_ANIMATION_H
#define TRAMA_ANIMATION_H

// Motor de animaciones de Trama: transiciones de color, de número y de
// transformación (mover, escalar, girar) entre fotogramas (transition,
// duration, ease, delay en el marcado), animaciones con fotogramas clave
// (animate="spin"...), con su propio reloj y un límite de fotogramas por
// segundo para la ventana.
//
// Funcionamiento: cada fotograma empieza con trama_animation_begin_frame().
// Al dibujar un elemento, ui.c pide el valor de cada propiedad con su
// clave (el elemento y la propiedad) y el valor que debería tener ahora
// (target). Si el target cambió, empieza una transición desde el valor
// que se ve en ese momento; el motor devuelve el valor intermedio. Lo que
// no se pide en un fotograma se olvida en el siguiente.
//
// No depende de SDL: lo usan la ventana (trama_app) y las pruebas.

#include "clay.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TRAMA_EASE_LINEAR,
    TRAMA_EASE_IN,       // cubic-bezier(0.4, 0, 1, 1), como Tailwind
    TRAMA_EASE_OUT,      // cubic-bezier(0, 0, 0.2, 1)
    TRAMA_EASE_IN_OUT,   // cubic-bezier(0.4, 0, 0.2, 1): la de por defecto
    TRAMA_EASE_EMPHASIZED,   // cubic-bezier(0.2, 0, 0, 1): sale rápido y frena largo (Material 3)
    // Muelles (física): siguen desde donde están y con la velocidad que
    // llevan si el destino cambia a medio camino, y no dependen de los
    // fotogramas por segundo. `duration` es lo que tarda en llegar (más o
    // menos: la cola se acaba sola). Por defecto, TRAMA_SPRING_DEFAULT_MS.
    TRAMA_EASE_SPRING,       // sin rebote
    TRAMA_EASE_SNAPPY,       // un poco de rebote (bounce 0.15)
    TRAMA_EASE_BOUNCY,       // rebote (bounce 0.3)
} TramaEase;

#define TRAMA_SPRING_DEFAULT_MS 450.0f

/** ¿Es un muelle (spring, snappy, bouncy)? */
bool trama_ease_is_spring(TramaEase ease);
/** Rebote del muelle: 0 (ninguno) a 0.3; 0 si no es un muelle. */
float trama_ease_bounce(TramaEase ease);
/** Un paso de un muelle hacia `target` (posición `*x`, velocidad `*v`) de
 *  `dt` segundos, con la solución exacta (igual a cualquier fps). */
void trama_spring_step(float *x, float *v, float target, float dt, float duration, float bounce);
/** Cuánto tarda el muelle en quedarse quieto (para CSS y las pruebas). */
float trama_spring_settle_time(float duration, float bounce);

// Qué propiedades se animan (transition="colors|opacity|transform|all|none").
enum {
    TRAMA_TRANSITION_NONE = 0,
    TRAMA_TRANSITION_COLORS = 1u << 0,      // background, color, border
    TRAMA_TRANSITION_OPACITY = 1u << 1,
    TRAMA_TRANSITION_TRANSFORM = 1u << 2,   // translate-x/y, scale, rotate
    TRAMA_TRANSITION_ALL = TRAMA_TRANSITION_COLORS | TRAMA_TRANSITION_OPACITY | TRAMA_TRANSITION_TRANSFORM,
};

#define TRAMA_TRANSITION_DEFAULT_MS 150.0f   // como Tailwind
#define TRAMA_TRANSITION_MAX_MS 60000.0f

typedef struct {
    unsigned properties;   // TRAMA_TRANSITION_*
    float duration;        // segundos
    float delay;           // segundos antes de empezar
    TramaEase ease;
} TramaTransition;

// Propiedades que se animan de un elemento (la clave es elemento + propiedad).
typedef enum {
    TRAMA_ANIMATED_BACKGROUND,
    TRAMA_ANIMATED_COLOR,
    TRAMA_ANIMATED_BORDER,
    TRAMA_ANIMATED_OPACITY,
    TRAMA_ANIMATED_TRANSFORM,   // los cuatro números de TramaTransform
    TRAMA_ANIMATED_KEYFRAMES,   // cuándo empezó su animate=
    TRAMA_ANIMATED_ENTER,       // cuánto le falta para llegar (enter=)
} TramaAnimatedProperty;

// Transformación de un elemento y de todo lo que lleva dentro, alrededor de
// su centro: primero escala, luego gira y luego se mueve. No cambia el sitio
// que ocupa en el layout (ni dónde recibe el ratón), como transform en CSS.
typedef struct {
    float x, y;            // px
    float scale;           // 1: su tamaño
    float rotate;          // grados, en el sentido de las agujas del reloj
    float rel_x, rel_y;    // más movimiento, en fracciones de su tamaño (animate-bounce)
} TramaTransform;

#define TRAMA_TRANSFORM_IDENTITY ((TramaTransform){ 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f })

// Animaciones con fotogramas clave (animate="..."), como las de Tailwind y
// algunas más. Las de entrada se ven una vez, al aparecer el elemento; las
// demás se repiten sin parar.
typedef enum {
    TRAMA_KEYFRAMES_NONE,
    TRAMA_KEYFRAMES_SPIN,         // gira sin parar (1 s)
    TRAMA_KEYFRAMES_PING,         // crece y se desvanece, como un radar (1 s)
    TRAMA_KEYFRAMES_PULSE,        // late: baja la opacidad a la mitad y vuelve (2 s)
    TRAMA_KEYFRAMES_BOUNCE,       // bota: sube un 25 % de su alto y cae (1 s)
    TRAMA_KEYFRAMES_WIGGLE,       // se balancea ±3° (1 s)
    TRAMA_KEYFRAMES_FLOAT,        // flota: sube 6 px y baja, despacio (3 s)
    TRAMA_KEYFRAMES_FADE_IN,      // entrada: aparece (300 ms)
    TRAMA_KEYFRAMES_SLIDE_UP,     // entrada: sube 16 px mientras aparece
    TRAMA_KEYFRAMES_SLIDE_DOWN,
    TRAMA_KEYFRAMES_SLIDE_LEFT,
    TRAMA_KEYFRAMES_SLIDE_RIGHT,
    TRAMA_KEYFRAMES_ZOOM_IN,      // entrada: de 90 % a su tamaño mientras aparece
    TRAMA_KEYFRAMES_SHAKE,        // entrada: tiembla de lado a lado (500 ms)
    TRAMA_KEYFRAMES_COUNT,
} TramaKeyframes;

// Las mismas animaciones en CSS (TramaWeb y trama/src/render.js, en KintsugiWed): con
// animation-timing-function, la curva de trama_keyframes_css_ease; los
// fotogramas de cada una, los de trama_keyframes_sample.
#define TRAMA_KEYFRAMES_CSS \
    "@keyframes trama-spin{to{transform:rotate(360deg)}}\n" \
    "@keyframes trama-ping{75%,100%{transform:scale(2);opacity:0}}\n" \
    "@keyframes trama-pulse{50%{opacity:.5}}\n" \
    "@keyframes trama-bounce{0%,100%{transform:translateY(-25%);animation-timing-function:cubic-bezier(.8,0,1,1)}" \
    "50%{transform:none;animation-timing-function:cubic-bezier(0,0,.2,1)}}\n" \
    "@keyframes trama-wiggle{0%,100%{transform:rotate(-3deg)}50%{transform:rotate(3deg)}}\n" \
    "@keyframes trama-float{0%,100%{transform:none}50%{transform:translateY(-6px)}}\n" \
    "@keyframes trama-fade-in{from{opacity:0}}\n" \
    "@keyframes trama-slide-up{from{opacity:0;transform:translateY(16px)}}\n" \
    "@keyframes trama-slide-down{from{opacity:0;transform:translateY(-16px)}}\n" \
    "@keyframes trama-slide-left{from{opacity:0;transform:translateX(16px)}}\n" \
    "@keyframes trama-slide-right{from{opacity:0;transform:translateX(-16px)}}\n" \
    "@keyframes trama-zoom-in{from{opacity:0;transform:scale(.9)}}\n" \
    "@keyframes trama-shake{0%,100%{transform:none}10%{transform:translateX(-6px)}20%{transform:translateX(6px)}" \
    "30%{transform:translateX(-6px)}40%{transform:translateX(6px)}50%{transform:translateX(-4px)}" \
    "60%{transform:translateX(4px)}70%{transform:translateX(-2px)}80%{transform:translateX(2px)}" \
    "90%{transform:translateX(-1px)}}\n"

/** El nombre ("spin", "slide-up"...) o "none". */
bool trama_keyframes_parse(const char *text, TramaKeyframes *keyframes);
/** Nombre de la animación (el de @keyframes trama-NOMBRE en CSS). */
const char *trama_keyframes_name(TramaKeyframes keyframes);
/** Duración por defecto en ms. */
float trama_keyframes_duration_ms(TramaKeyframes keyframes);
/** ¿Se repite sin parar (o se ve una vez al aparecer)? */
bool trama_keyframes_infinite(TramaKeyframes keyframes);
/** La curva en CSS, como animation-timing-function. */
const char *trama_keyframes_css_ease(TramaKeyframes keyframes);
/** Cómo está la animación en `progress` (0 a 1 de una vuelta): la
 *  transformación y la opacidad (que multiplica la del elemento). */
void trama_keyframes_sample(TramaKeyframes keyframes, float progress, TramaTransform *transform, float *opacity);

// Entrada y salida (enter= y exit=): cómo está el elemento mientras
// aparece o se va. La entrada empieza el primer fotograma en que se dibuja;
// la salida la dibuja el renderer con lo último que se vio del elemento
// (renderer_thorvg.c). EXPAND y EXPAND_X no son una transformación: crecen
// de verdad desde alto (o ancho) 0, y lo de alrededor se aparta (ui.c, con
// las transiciones de Clay).
typedef enum {
    TRAMA_PRESENCE_NONE,
    TRAMA_PRESENCE_FADE,          // aparece / se desvanece
    TRAMA_PRESENCE_ZOOM,          // de 92 % a su tamaño mientras aparece
    TRAMA_PRESENCE_POP,           // de 50 %: con ease-bouncy salta
    TRAMA_PRESENCE_SLIDE_UP,      // sube 24 px mientras aparece (al irse, baja)
    TRAMA_PRESENCE_SLIDE_DOWN,
    TRAMA_PRESENCE_SLIDE_LEFT,
    TRAMA_PRESENCE_SLIDE_RIGHT,
    TRAMA_PRESENCE_EXPAND,        // solo enter: crece desde alto 0
    TRAMA_PRESENCE_EXPAND_X,      // solo enter: crece desde ancho 0
    TRAMA_PRESENCE_COUNT,
} TramaPresence;

/** "fade", "zoom", "pop", "slide-up"..., "expand", "expand-x" o "none". */
bool trama_presence_parse(const char *text, TramaPresence *presence);
const char *trama_presence_name(TramaPresence presence);
/** Cómo se ve a `hidden` de estar oculto (0: en su sitio, 1: oculto; un
 *  muelle con rebote puede pasarse de 0). Compone sobre `transform` y
 *  multiplica `opacity`. Una salida usa la misma, en el otro sentido. */
void trama_presence_sample(TramaPresence presence, float hidden, TramaTransform *transform, float *opacity);
/** La curva de la entrada o de la salida de un elemento: la de su
 *  transition si la tiene; si no, un muelle (entrada, 450 ms) o ease-in de
 *  200 ms (salida: irse tiene que ser rápido). */
TramaTransition trama_presence_transition(const TramaTransition *element, bool exit);

/** enter=: la primera vez que se dibuja el elemento empieza oculto y va a
 *  su sitio con `transition` (la de trama_presence_transition). */
void trama_animation_enter(uint64_t element, TramaPresence presence, const TramaTransition *transition,
                           TramaTransform *transform, float *opacity);

/** Un número que va de un valor a otro con una curva o un muelle, fuera de
 *  las tablas del motor (la salida de un elemento, soltar algo arrastrado). */
typedef struct {
    float value, velocity, from, target;
    double start, last;
    bool moving;
} TramaMotion;
/** Empieza a ir hacia `target` desde donde está (con su velocidad). */
void trama_motion_to(TramaMotion *motion, float target, double now);
/** Avanza hasta `now`. false cuando ya llegó. */
bool trama_motion_step(TramaMotion *motion, const TramaTransition *transition, double now);

/** "colors", "opacity", "transform", "all", "none" (o "true": all). */
bool trama_transition_parse_properties(const char *text, unsigned *properties);
/** "linear", "in", "out", "in-out", "emphasized", "spring", "snappy", "bouncy". */
bool trama_ease_parse(const char *text, TramaEase *ease);
/** La curva como la escribe CSS (TramaWeb): "cubic-bezier(0.4,0,0.2,1)";
 *  un muelle, como linear(...) de su recorrido (dura trama_spring_settle_time). */
const char *trama_ease_css(TramaEase ease);
/** Progreso con la curva: t entre 0 y 1 (un muelle, el de su recorrido). */
float trama_ease_apply(TramaEase ease, float t);

/** Segundos del reloj del motor (CLOCK_MONOTONIC, o el de trama_animation_set_clock). */
double trama_animation_now(void);
/** Pruebas: otro reloj. NULL vuelve a CLOCK_MONOTONIC. */
void trama_animation_set_clock(double (*clock)(void));

/** Empieza un fotograma: fija la hora de todas las transiciones de este fotograma. */
void trama_animation_begin_frame(void);
/** La hora del fotograma (la de trama_animation_begin_frame). */
double trama_animation_frame_time(void);
/** Segundos desde el fotograma anterior (1/60 el primero; como mucho 0.1:
 *  tras una pausa no salta). */
float trama_animation_frame_delta(void);
/** Algo fuera de las tablas sigue moviéndose (salidas, arrastres): hace
 *  falta otro fotograma. */
void trama_animation_keep_running(void);
/** ¿Alguna transición sigue en marcha (hace falta otro fotograma)? */
bool trama_animation_running(void);
/** Olvida todas las transiciones (otra página). */
void trama_animation_reset(void);
// Suelta la memoria de las transiciones (al cerrar la interfaz).
void trama_animation_free(void);

/** Valor de un color ahora. Sin transición (o sin propiedades), el target. */
Clay_Color trama_animation_color(uint64_t element, TramaAnimatedProperty property,
                                 const TramaTransition *transition, Clay_Color target);
/** Valor de un número ahora. */
float trama_animation_number(uint64_t element, TramaAnimatedProperty property,
                             const TramaTransition *transition, float target);
/** La transformación ahora (se anima con transition-transform o all; la
 *  parte rel_* no se anima). */
TramaTransform trama_animation_transform(uint64_t element, const TramaTransition *transition,
                                         TramaTransform target);
/** Cómo va la animación animate= del elemento: compone su transformación
 *  sobre `transform` y multiplica `opacity`. La cuenta empieza el primer
 *  fotograma en que se dibuja (o cuando cambia de animación); `duration` y
 *  `delay` en segundos (duration <= 0: la de la animación). */
void trama_animation_keyframes(uint64_t element, TramaKeyframes keyframes, float duration, float delay,
                               TramaTransform *transform, float *opacity);

/** La clave de animación de un elemento con id (la que usa ui.c). */
uint64_t trama_animation_id_key(const char *id);
/** Reinicia las animaciones animate= y enter= del elemento con ese id y de
 *  todo lo que tiene dentro, en el siguiente fotograma (como si apareciera
 *  otra vez). Hasta 32 por fotograma; un id que no se dibuja se olvida. */
void trama_animation_replay(const char *id);
/** ui.c: ¿pidió alguien reiniciar el elemento con esta clave en este fotograma? */
bool trama_animation_replay_wanted(uint64_t element);
/** ui.c: lo que se dibuja a continuación está dentro de algo que se
 *  reinicia (true) o no: sus animate= y enter= empiezan de nuevo. */
void trama_animation_set_replaying(bool replaying);

/** Límite de fotogramas por segundo (0: sin límite, solo el vsync). */
void trama_animation_set_max_fps(double fps);
double trama_animation_max_fps(void);
/** Espera hasta que toque el siguiente fotograma según el límite. Devuelve
 *  los segundos que esperó (0 sin límite o si ya iba tarde). */
double trama_animation_pace(void);

#endif
