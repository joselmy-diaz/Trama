// Motor de animaciones de Trama (ver animation.h).
//
// Dos tablas de transiciones: la del fotograma anterior y la del actual.
// Al pedir un valor se busca en la actual (si el mismo elemento se dibuja
// dos veces en un fotograma, la segunda es otra entrada) y si no, se trae
// de la anterior. Al empezar un fotograma la actual pasa a ser la anterior
// y se vacía la otra: lo que no se dibujó se olvida solo.
#include "animation.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// Las tablas crecen según lo que se anima (potencias de 2): un widget con
// pocas transiciones no reserva lo que necesitaría la página más grande.
#define TABLE_MIN 256u
#define TABLE_MAX 262144u    // una lista larga con transiciones, con holgura
#define MAX_PROBES 64u

typedef struct {
    uint64_t key;          // 0: libre
    // Color premultiplicado (r, g, b, a) o número en [0]. Con una curva,
    // from es de dónde salió; con un muelle, dónde está ahora (y vel, su
    // velocidad: se conserva si el destino cambia a medio camino).
    float from[4], to[4], vel[4];
    double start;          // cuándo empezó la transición (reloj del motor)
    double last;           // muelle: hasta cuándo se ha calculado
    float duration, delay;
    TramaEase ease;
    bool moving;
} Entry;

typedef struct {
    Entry *entries;              // capacity entradas (NULL hasta la primera)
    uint32_t *used;              // posiciones ocupadas (para vaciarla rápido)
    uint32_t used_count;
    uint32_t capacity;           // 0 o potencia de 2
} Table;

static Table tables[2];
static Table *current = &tables[0];
static Table *previous = &tables[1];
static double frame_now;
static double frame_before;   // la hora del fotograma anterior (0: ninguno)
static bool frame_running;
static double (*custom_clock)(void);
static double max_fps;
static double next_deadline;

// Reinicios pedidos (trama_animation_replay): se piden en un fotograma y
// valen en el siguiente. `replaying`: lo que se dibuja ahora se reinicia.
#define REPLAY_MAX 32u
static uint64_t replay_pending[REPLAY_MAX], replay_frame[REPLAY_MAX];
static unsigned replay_pending_count, replay_frame_count;
static bool replaying;
static pthread_mutex_t replay_lock = PTHREAD_MUTEX_INITIALIZER;   // un script puede pedirlo desde otro hilo

// ----------------------------------------------------------------- curvas

bool trama_transition_parse_properties(const char *text, unsigned *properties) {
    if (!text) return false;
    if (strcmp(text, "all") == 0 || strcmp(text, "true") == 0) *properties = TRAMA_TRANSITION_ALL;
    else if (strcmp(text, "colors") == 0) *properties = TRAMA_TRANSITION_COLORS;
    else if (strcmp(text, "opacity") == 0) *properties = TRAMA_TRANSITION_OPACITY;
    else if (strcmp(text, "transform") == 0) *properties = TRAMA_TRANSITION_TRANSFORM;
    else if (strcmp(text, "none") == 0 || strcmp(text, "false") == 0) *properties = TRAMA_TRANSITION_NONE;
    else return false;
    return true;
}

bool trama_ease_parse(const char *text, TramaEase *ease) {
    if (!text) return false;
    if (strcmp(text, "linear") == 0) *ease = TRAMA_EASE_LINEAR;
    else if (strcmp(text, "in") == 0) *ease = TRAMA_EASE_IN;
    else if (strcmp(text, "out") == 0) *ease = TRAMA_EASE_OUT;
    else if (strcmp(text, "in-out") == 0) *ease = TRAMA_EASE_IN_OUT;
    else if (strcmp(text, "emphasized") == 0) *ease = TRAMA_EASE_EMPHASIZED;
    else if (strcmp(text, "spring") == 0) *ease = TRAMA_EASE_SPRING;
    else if (strcmp(text, "snappy") == 0) *ease = TRAMA_EASE_SNAPPY;
    else if (strcmp(text, "bouncy") == 0) *ease = TRAMA_EASE_BOUNCY;
    else return false;
    return true;
}

bool trama_ease_is_spring(TramaEase ease) {
    return ease == TRAMA_EASE_SPRING || ease == TRAMA_EASE_SNAPPY || ease == TRAMA_EASE_BOUNCY;
}

float trama_ease_bounce(TramaEase ease) {
    return ease == TRAMA_EASE_SNAPPY ? 0.15f : ease == TRAMA_EASE_BOUNCY ? 0.3f : 0.0f;
}

// ----------------------------------------------------------------- muelles
//
// Muelle de masa 1 como el de SwiftUI: con `duration` (lo que tarda en
// llegar) y `bounce` (0: sin rebote; hasta 0.3 en Trama), rigidez
// (2π/duration)² y amortiguación relativa 1 - bounce. Cada paso usa la
// solución exacta desde la posición y la velocidad de ahora: el resultado
// no depende de cuántos fotogramas haya.

void trama_spring_step(float *x, float *v, float target, float dt, float duration, float bounce) {
    if (!(dt > 0.0f)) return;
    if (!(duration > 0.0f)) {   // sin duración: llega ya
        *x = target;
        *v = 0.0f;
        return;
    }
    double omega = 2.0 * 3.14159265358979 / duration;
    double zeta = 1.0 - (bounce < 0.0f ? 0.0f : bounce > 0.9f ? 0.9f : bounce);
    double x0 = *x - target, v0 = *v, t = dt;
    double xt, vt;
    if (zeta >= 0.9999) {   // amortiguación crítica: llega sin pasarse
        double a = x0, b = v0 + omega * x0, e = exp(-omega * t);
        xt = (a + b * t) * e;
        vt = (b - omega * (a + b * t)) * e;
    } else {
        double wd = omega * sqrt(1.0 - zeta * zeta);
        double a = x0, b = (v0 + zeta * omega * x0) / wd;
        double e = exp(-zeta * omega * t), c = cos(wd * t), sn = sin(wd * t);
        xt = e * (a * c + b * sn);
        vt = e * ((-zeta * omega * a + wd * b) * c + (-zeta * omega * b - wd * a) * sn);
    }
    *x = (float)(target + xt);
    *v = (float)vt;
}

float trama_spring_settle_time(float duration, float bounce) {
    // Hasta que se queda a menos del 0,1 % del recorrido (con un paso de
    // 1/240 s, como mucho 10 s).
    float x = 0.0f, v = 0.0f;
    const float dt = 1.0f / 240.0f;
    for (int i = 1; i <= 2400; i++) {
        trama_spring_step(&x, &v, 1.0f, dt, duration, bounce);
        if (fabsf(1.0f - x) < 1e-3f && fabsf(v) < 1e-2f) return (float)i * dt;
    }
    return 10.0f;
}

// ¿Quieto? `scale`: lo que mide el recorrido (para no cortar uno corto).
static bool spring_settled(float x, float v, float target, float scale) {
    float tolerance = fmaxf(1e-3f, fminf(0.05f, scale * 1e-3f));
    return fabsf(x - target) < tolerance && fabsf(v) < tolerance * 10.0f;
}

static float spring_duration(const TramaTransition *transition) {
    return transition->duration > 0.0f ? transition->duration : TRAMA_SPRING_DEFAULT_MS / 1000.0f;
}

static const float bezier_points[][4] = {
    [TRAMA_EASE_LINEAR] = { 0.0f, 0.0f, 1.0f, 1.0f },
    [TRAMA_EASE_IN] = { 0.4f, 0.0f, 1.0f, 1.0f },
    [TRAMA_EASE_OUT] = { 0.0f, 0.0f, 0.2f, 1.0f },
    [TRAMA_EASE_IN_OUT] = { 0.4f, 0.0f, 0.2f, 1.0f },
    [TRAMA_EASE_EMPHASIZED] = { 0.2f, 0.0f, 0.0f, 1.0f },
};

// El recorrido de un muelle (de 0 a 1, en su tiempo hasta quedarse quieto)
// como linear() de CSS, con 32 puntos.
static const char *spring_css(TramaEase ease) {
    static char texts[3][640];
    int index = ease - TRAMA_EASE_SPRING;
    char *text = texts[index];
    if (text[0]) return text;
    float duration = TRAMA_SPRING_DEFAULT_MS / 1000.0f, bounce = trama_ease_bounce(ease);
    float total = trama_spring_settle_time(duration, bounce);
    size_t used = (size_t)snprintf(text, sizeof texts[0], "linear(0");
    float x = 0.0f, v = 0.0f;
    for (int i = 1; i <= 32; i++) {
        trama_spring_step(&x, &v, 1.0f, total / 32.0f, duration, bounce);
        if (used < sizeof texts[0]) {
            used += (size_t)snprintf(text + used, sizeof texts[0] - used, i == 32 ? ",1)" : ",%.3f", x);
        }
    }
    return text;
}

const char *trama_ease_css(TramaEase ease) {
    switch (ease) {
        case TRAMA_EASE_LINEAR: return "linear";
        case TRAMA_EASE_IN: return "cubic-bezier(0.4,0,1,1)";
        case TRAMA_EASE_OUT: return "cubic-bezier(0,0,0.2,1)";
        case TRAMA_EASE_EMPHASIZED: return "cubic-bezier(0.2,0,0,1)";
        case TRAMA_EASE_SPRING:
        case TRAMA_EASE_SNAPPY:
        case TRAMA_EASE_BOUNCY: return spring_css(ease);
        case TRAMA_EASE_IN_OUT: break;
    }
    return "cubic-bezier(0.4,0,0.2,1)";
}

// Una coordenada de la curva de Bézier cúbica (0, p1, p2, 1) en s.
static float bezier(float p1, float p2, float s) {
    float r = 1.0f - s;
    return 3.0f * r * r * s * p1 + 3.0f * r * s * s * p2 + s * s * s;
}

static float bezier_slope(float p1, float p2, float s) {
    float r = 1.0f - s;
    return 3.0f * r * r * p1 + 6.0f * r * s * (p2 - p1) + 3.0f * s * s * (1.0f - p2);
}

// Como CSS: la curva da x(s), y(s); se busca el s con x(s) = t (Newton y,
// si no converge, bisección) y se devuelve y(s). p = (x1, y1, x2, y2).
static float cubic_bezier(const float p[4], float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float s = t;
    for (int i = 0; i < 8; i++) {
        float error = bezier(p[0], p[2], s) - t;
        if (fabsf(error) < 1e-5f) return bezier(p[1], p[3], s);
        float slope = bezier_slope(p[0], p[2], s);
        if (fabsf(slope) < 1e-6f) break;
        s -= error / slope;
    }
    float low = 0.0f, high = 1.0f;
    s = t;
    for (int i = 0; i < 32; i++) {
        float x = bezier(p[0], p[2], s);
        if (fabsf(x - t) < 1e-5f) break;
        if (x < t) low = s;
        else high = s;
        s = (low + high) / 2.0f;
    }
    return bezier(p[1], p[3], s);
}

float trama_ease_apply(TramaEase ease, float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    if (trama_ease_is_spring(ease)) {
        // El muelle por defecto en su tiempo hasta quedarse quieto.
        float duration = TRAMA_SPRING_DEFAULT_MS / 1000.0f, bounce = trama_ease_bounce(ease);
        float x = 0.0f, v = 0.0f;
        trama_spring_step(&x, &v, 1.0f, t * trama_spring_settle_time(duration, bounce), duration, bounce);
        return x;
    }
    if (ease == TRAMA_EASE_LINEAR || (unsigned)ease > TRAMA_EASE_EMPHASIZED) return t;
    return cubic_bezier(bezier_points[ease], t);
}

// ----------------------------------------------------------------- fotogramas clave
// Las mismas que escribe TramaWeb en CSS (web_client.c y trama/, en KintsugiWed): si
// cambia una, cambia allí también.

static const struct {
    const char *name;
    float duration_ms;
    bool infinite;
    const char *css_ease;
} keyframes_info[TRAMA_KEYFRAMES_COUNT] = {
    [TRAMA_KEYFRAMES_NONE] = { "none", 0.0f, false, "linear" },
    [TRAMA_KEYFRAMES_SPIN] = { "spin", 1000.0f, true, "linear" },
    [TRAMA_KEYFRAMES_PING] = { "ping", 1000.0f, true, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_PULSE] = { "pulse", 2000.0f, true, "cubic-bezier(0.4,0,0.6,1)" },
    [TRAMA_KEYFRAMES_BOUNCE] = { "bounce", 1000.0f, true, "linear" },
    [TRAMA_KEYFRAMES_WIGGLE] = { "wiggle", 1000.0f, true, "ease-in-out" },
    [TRAMA_KEYFRAMES_FLOAT] = { "float", 3000.0f, true, "ease-in-out" },
    [TRAMA_KEYFRAMES_FADE_IN] = { "fade-in", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_SLIDE_UP] = { "slide-up", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_SLIDE_DOWN] = { "slide-down", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_SLIDE_LEFT] = { "slide-left", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_SLIDE_RIGHT] = { "slide-right", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_ZOOM_IN] = { "zoom-in", 300.0f, false, "cubic-bezier(0,0,0.2,1)" },
    [TRAMA_KEYFRAMES_SHAKE] = { "shake", 500.0f, false, "linear" },
};

bool trama_keyframes_parse(const char *text, TramaKeyframes *keyframes) {
    if (!text) return false;
    for (int i = 0; i < TRAMA_KEYFRAMES_COUNT; i++) {
        if (strcmp(text, keyframes_info[i].name) == 0) {
            *keyframes = (TramaKeyframes)i;
            return true;
        }
    }
    return false;
}

static bool keyframes_valid(TramaKeyframes keyframes) {
    return (unsigned)keyframes < TRAMA_KEYFRAMES_COUNT;
}

const char *trama_keyframes_name(TramaKeyframes keyframes) {
    return keyframes_valid(keyframes) ? keyframes_info[keyframes].name : "none";
}

float trama_keyframes_duration_ms(TramaKeyframes keyframes) {
    return keyframes_valid(keyframes) ? keyframes_info[keyframes].duration_ms : 0.0f;
}

bool trama_keyframes_infinite(TramaKeyframes keyframes) {
    return keyframes_valid(keyframes) && keyframes_info[keyframes].infinite;
}

const char *trama_keyframes_css_ease(TramaKeyframes keyframes) {
    return keyframes_valid(keyframes) ? keyframes_info[keyframes].css_ease : "linear";
}

static const float curve_out[4] = { 0.0f, 0.0f, 0.2f, 1.0f };          // Tailwind ease-out
static const float curve_pulse[4] = { 0.4f, 0.0f, 0.6f, 1.0f };
static const float curve_css_in_out[4] = { 0.42f, 0.0f, 0.58f, 1.0f };   // ease-in-out de CSS
static const float curve_bounce_up[4] = { 0.8f, 0.0f, 1.0f, 1.0f };

// 0 → 1 → 0 en una vuelta.
static float there_and_back(float p) { return p < 0.5f ? p * 2.0f : (1.0f - p) * 2.0f; }

void trama_keyframes_sample(TramaKeyframes keyframes, float p, TramaTransform *t, float *opacity) {
    *t = TRAMA_TRANSFORM_IDENTITY;
    *opacity = 1.0f;
    if (!(p > 0.0f)) p = 0.0f;   // también NaN
    if (p > 1.0f) p = 1.0f;
    float k;
    switch (keyframes) {
        case TRAMA_KEYFRAMES_SPIN:
            t->rotate = 360.0f * p;
            break;
        case TRAMA_KEYFRAMES_PING:   // 75 %, 100 %: scale(2), opacity 0
            k = p < 0.75f ? cubic_bezier(curve_out, p / 0.75f) : 1.0f;
            t->scale = 1.0f + k;
            *opacity = 1.0f - k;
            break;
        case TRAMA_KEYFRAMES_PULSE:   // 50 %: opacity .5
            k = p < 0.5f ? cubic_bezier(curve_pulse, p * 2.0f) : 1.0f - cubic_bezier(curve_pulse, p * 2.0f - 1.0f);
            *opacity = 1.0f - 0.5f * k;
            break;
        case TRAMA_KEYFRAMES_BOUNCE:   // 0 %, 100 %: -25 % (sube despacio y cae); 50 %: 0
            if (p < 0.5f) t->rel_y = -0.25f * (1.0f - cubic_bezier(curve_bounce_up, p * 2.0f));
            else t->rel_y = -0.25f * cubic_bezier(curve_out, p * 2.0f - 1.0f);
            break;
        case TRAMA_KEYFRAMES_WIGGLE:   // 0 %, 100 %: -3°; 50 %: 3°
            t->rotate = -3.0f + 6.0f * cubic_bezier(curve_css_in_out, there_and_back(p));
            break;
        case TRAMA_KEYFRAMES_FLOAT:   // 50 %: -6 px
            t->y = -6.0f * cubic_bezier(curve_css_in_out, there_and_back(p));
            break;
        case TRAMA_KEYFRAMES_FADE_IN:
            *opacity = cubic_bezier(curve_out, p);
            break;
        case TRAMA_KEYFRAMES_SLIDE_UP:
        case TRAMA_KEYFRAMES_SLIDE_DOWN:
        case TRAMA_KEYFRAMES_SLIDE_LEFT:
        case TRAMA_KEYFRAMES_SLIDE_RIGHT: {
            k = cubic_bezier(curve_out, p);
            float away = 16.0f * (1.0f - k);
            if (keyframes == TRAMA_KEYFRAMES_SLIDE_UP) t->y = away;
            else if (keyframes == TRAMA_KEYFRAMES_SLIDE_DOWN) t->y = -away;
            else if (keyframes == TRAMA_KEYFRAMES_SLIDE_LEFT) t->x = away;
            else t->x = -away;
            *opacity = k;
            break;
        }
        case TRAMA_KEYFRAMES_ZOOM_IN:
            k = cubic_bezier(curve_out, p);
            t->scale = 0.9f + 0.1f * k;
            *opacity = k;
            break;
        case TRAMA_KEYFRAMES_SHAKE: {   // 10 %…90 %: ±6 px, cada vez menos
            static const float steps[] = { 0, -6, 6, -6, 6, -4, 4, -2, 2, -1, 0 };
            float at = p * 10.0f;
            int i = (int)at;
            if (i >= 10) break;
            t->x = steps[i] + (steps[i + 1] - steps[i]) * (at - (float)i);
            break;
        }
        default:
            break;
    }
}

// ----------------------------------------------------------------- reloj

static double monotonic(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

double trama_animation_now(void) { return custom_clock ? custom_clock() : monotonic(); }

void trama_animation_set_clock(double (*clock)(void)) { custom_clock = clock; }

// ----------------------------------------------------------------- tablas

static void table_clear(Table *table) {
    for (uint32_t i = 0; i < table->used_count; i++) table->entries[table->used[i]].key = 0;
    table->used_count = 0;
}

void trama_animation_free(void) {
    for (int i = 0; i < 2; i++) {
        free(tables[i].entries);
        free(tables[i].used);
        tables[i] = (Table){ 0 };
    }
    frame_running = false;
}

void trama_animation_begin_frame(void) {
    Table *swap = previous;
    previous = current;
    current = swap;
    table_clear(current);
    frame_before = frame_now;
    frame_now = trama_animation_now();
    pthread_mutex_lock(&replay_lock);
    memcpy(replay_frame, replay_pending, replay_pending_count * sizeof replay_pending[0]);
    replay_frame_count = replay_pending_count;
    replay_pending_count = 0;
    pthread_mutex_unlock(&replay_lock);
    frame_running = replay_frame_count > 0;
    replaying = false;
}

double trama_animation_frame_time(void) { return frame_now; }

float trama_animation_frame_delta(void) {
    double delta = frame_before > 0.0 ? frame_now - frame_before : 1.0 / 60.0;
    return delta < 0.0 ? 0.0f : delta > 0.1 ? 0.1f : (float)delta;
}

void trama_animation_keep_running(void) { frame_running = true; }

bool trama_animation_running(void) { return frame_running; }

static uint64_t mix(uint64_t x);

uint64_t trama_animation_id_key(const char *id) {
    uint64_t hash = 0xCBF29CE484222325ull;   // FNV-1a
    for (; *id; id++) hash = (hash ^ (unsigned char)*id) * 0x100000001B3ull;
    return mix(hash ^ 0x6964ull);
}

void trama_animation_replay(const char *id) {
    if (!id || !*id) return;
    uint64_t key = trama_animation_id_key(id);
    pthread_mutex_lock(&replay_lock);
    bool known = false;
    for (unsigned i = 0; i < replay_pending_count && !known; i++) known = replay_pending[i] == key;
    if (!known && replay_pending_count < REPLAY_MAX) replay_pending[replay_pending_count++] = key;
    pthread_mutex_unlock(&replay_lock);
}

bool trama_animation_replay_wanted(uint64_t element) {
    for (unsigned i = 0; i < replay_frame_count; i++) {
        if (replay_frame[i] == element) return true;
    }
    return false;
}

void trama_animation_set_replaying(bool value) { replaying = value; }

void trama_animation_reset(void) {
    table_clear(current);
    table_clear(previous);
    frame_running = false;
}

static uint64_t mix(uint64_t x) {   // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static uint64_t entry_key(uint64_t element, TramaAnimatedProperty property, unsigned occurrence) {
    uint64_t key = mix(element ^ mix(((uint64_t)property << 32) | occurrence));
    return key ? key : 1;
}

// La entrada con esa clave, o NULL. `slot` dice dónde iría si falta.
static Entry *table_find(Table *table, uint64_t key, uint32_t *slot) {
    if (!table->capacity) {
        if (slot) *slot = UINT32_MAX;
        return NULL;
    }
    uint32_t mask = table->capacity - 1;
    uint32_t index = (uint32_t)key & mask;
    for (uint32_t probe = 0; probe < MAX_PROBES; probe++) {
        uint32_t i = (index + probe) & mask;
        Entry *entry = &table->entries[i];
        if (entry->key == key) return entry;
        if (!entry->key) {
            if (slot) *slot = i;
            return NULL;
        }
    }
    if (slot) *slot = UINT32_MAX;   // llena por aquí
    return NULL;
}

// Pasa la tabla a `capacity` entradas, con lo que tenía. false si no hay
// memoria (la tabla se queda como estaba).
static bool table_grow(Table *table, uint32_t capacity) {
    Entry *entries = calloc(capacity, sizeof *entries);
    uint32_t *used = malloc(capacity * sizeof *used);
    if (!entries || !used) {
        free(entries);
        free(used);
        return false;
    }
    Table grown = { .entries = entries, .used = used, .capacity = capacity };
    for (uint32_t i = 0; i < table->used_count; i++) {
        const Entry *entry = &table->entries[table->used[i]];
        uint32_t slot;
        if (table_find(&grown, entry->key, &slot) || slot == UINT32_MAX) continue;   // no pasa: es más grande
        grown.entries[slot] = *entry;
        grown.used[grown.used_count++] = slot;
    }
    free(table->entries);
    free(table->used);
    *table = grown;
    return true;
}

// La entrada de este fotograma para (elemento, propiedad): nueva (con el
// estado del fotograma anterior, si lo había) o NULL si la tabla está llena.
static Entry *frame_entry(uint64_t element, TramaAnimatedProperty property, bool *fresh) {
    for (unsigned occurrence = 0; occurrence < 16; occurrence++) {
        uint64_t key = entry_key(element, property, occurrence);
        uint32_t slot;
        if (table_find(current, key, &slot)) continue;   // ya dibujado: es otra copia
        // Llena a la mitad (o sin sitio cerca): se dobla, hasta TABLE_MAX.
        if ((slot == UINT32_MAX || current->used_count >= current->capacity / 2) &&
            current->capacity < TABLE_MAX &&
            table_grow(current, current->capacity ? current->capacity * 2 : TABLE_MIN)) {
            table_find(current, key, &slot);
        }
        if (slot == UINT32_MAX) return NULL;
        Entry *entry = &current->entries[slot];
        const Entry *before = table_find(previous, key, NULL);
        if (before) *entry = *before;
        else memset(entry, 0, sizeof *entry);
        entry->key = key;
        current->used[current->used_count++] = slot;
        *fresh = before == NULL;
        return entry;
    }
    return NULL;
}

static bool same(const float a[4], const float b[4], int count) {
    for (int i = 0; i < count; i++) {
        if (fabsf(a[i] - b[i]) > 1e-3f) return false;
    }
    return true;
}

// Muelle: avanza hasta este fotograma (una vez por fotograma: si se pide
// dos veces, la segunda no hace nada). Durante el delay se queda quieto.
static void spring_value(Entry *entry, float out[4], int count) {
    double begin = entry->start + entry->delay;
    if (frame_now > begin) {
        double from = entry->last > begin ? entry->last : begin;
        float dt = (float)(frame_now - from);
        if (dt > 0.1f) dt = 0.1f;   // tras una pausa larga no salta
        bool settled = true;
        for (int i = 0; i < count; i++) {
            float scale = fabsf(entry->to[i] - entry->from[i]) + fabsf(entry->vel[i]) * 0.1f;
            trama_spring_step(&entry->from[i], &entry->vel[i], entry->to[i], dt, entry->duration,
                              trama_ease_bounce(entry->ease));
            settled = settled && spring_settled(entry->from[i], entry->vel[i], entry->to[i], fmaxf(scale, 1.0f));
        }
        entry->last = frame_now;
        if (settled) {
            entry->moving = false;
            memcpy(entry->from, entry->to, sizeof(float) * (size_t)count);
            memset(entry->vel, 0, sizeof entry->vel);
        }
    }
    if (entry->moving) frame_running = true;
    memcpy(out, entry->from, sizeof(float) * (size_t)count);
}

// El valor que se ve ahora (y si la transición terminó).
static void entry_value(Entry *entry, float out[4], int count) {
    if (entry->moving && trama_ease_is_spring(entry->ease)) {
        spring_value(entry, out, count);
        return;
    }
    float t = 1.0f;
    if (entry->moving) {
        double elapsed = frame_now - entry->start - entry->delay;
        if (elapsed < 0.0) t = 0.0f;
        else if (entry->duration > 0.0f && elapsed < entry->duration) t = (float)(elapsed / entry->duration);
    }
    if (t >= 1.0f) {
        entry->moving = false;
        memcpy(out, entry->to, sizeof(float) * (size_t)count);
        return;
    }
    frame_running = true;
    float k = trama_ease_apply(entry->ease, t);
    for (int i = 0; i < count; i++) out[i] = entry->from[i] + (entry->to[i] - entry->from[i]) * k;
}

static void animate(uint64_t element, TramaAnimatedProperty property, const TramaTransition *transition,
                    unsigned needed, const float target[4], float out[4], int count) {
    bool animated = transition && (transition->properties & needed) &&
        (transition->duration > 0.0f || transition->delay > 0.0f);
    bool fresh = false;
    Entry *entry = frame_entry(element, property, &fresh);
    if (!entry) {
        memcpy(out, target, sizeof(float) * (size_t)count);
        return;
    }
    if (fresh) {   // primera vez que se ve: sin transición
        memcpy(entry->from, target, sizeof(float) * (size_t)count);
        memcpy(entry->to, target, sizeof(float) * (size_t)count);
        memset(entry->vel, 0, sizeof entry->vel);
        entry->moving = false;
    } else if (!same(entry->to, target, count)) {
        if (animated) {
            float now[4] = { 0 };
            entry_value(entry, now, count);   // desde lo que se ve, aunque fuera a medias
            bool spring = trama_ease_is_spring(transition->ease);
            // Un muelle sigue con la velocidad que lleva (si ya era un
            // muelle); una curva sale parada.
            if (!spring || !entry->moving || !trama_ease_is_spring(entry->ease)) {
                memset(entry->vel, 0, sizeof entry->vel);
            }
            memcpy(entry->from, now, sizeof(float) * (size_t)count);
            memcpy(entry->to, target, sizeof(float) * (size_t)count);
            entry->start = frame_now;
            entry->last = frame_now;
            entry->duration = spring ? spring_duration(transition) : transition->duration;
            entry->delay = transition->delay;
            entry->ease = transition->ease;
            entry->moving = true;
        } else {
            memcpy(entry->to, target, sizeof(float) * (size_t)count);
            memset(entry->vel, 0, sizeof entry->vel);
            entry->moving = false;
        }
    }
    entry_value(entry, out, count);
}

// Los colores se mezclan premultiplicados (como CSS): ir de transparente a
// un color no pasa por negro.
Clay_Color trama_animation_color(uint64_t element, TramaAnimatedProperty property,
                                 const TramaTransition *transition, Clay_Color target) {
    float a = target.a / 255.0f;
    float in[4] = { target.r * a, target.g * a, target.b * a, target.a };
    float out[4];
    animate(element, property, transition, TRAMA_TRANSITION_COLORS, in, out, 4);
    if (out[3] <= 0.0f) return (Clay_Color){ 0, 0, 0, 0 };
    float k = 255.0f / out[3];
    return (Clay_Color){ fminf(255.0f, out[0] * k), fminf(255.0f, out[1] * k),
                         fminf(255.0f, out[2] * k), fminf(255.0f, out[3]) };
}

float trama_animation_number(uint64_t element, TramaAnimatedProperty property,
                             const TramaTransition *transition, float target) {
    float in[4] = { target, 0.0f, 0.0f, 0.0f };
    float out[4];
    unsigned needed = property == TRAMA_ANIMATED_OPACITY ? TRAMA_TRANSITION_OPACITY : TRAMA_TRANSITION_ALL;
    animate(element, property, transition, needed, in, out, 1);
    return out[0];
}

TramaTransform trama_animation_transform(uint64_t element, const TramaTransition *transition,
                                         TramaTransform target) {
    float in[4] = { target.x, target.y, target.scale, target.rotate };
    float out[4];
    animate(element, TRAMA_ANIMATED_TRANSFORM, transition, TRAMA_TRANSITION_TRANSFORM, in, out, 4);
    target.x = out[0];
    target.y = out[1];
    target.scale = out[2];
    target.rotate = out[3];
    return target;
}

// La entrada guarda la animación en from[0] y cuándo empezó en start.
void trama_animation_keyframes(uint64_t element, TramaKeyframes keyframes, float duration, float delay,
                               TramaTransform *transform, float *opacity) {
    if (!keyframes_valid(keyframes) || keyframes == TRAMA_KEYFRAMES_NONE) return;
    bool fresh = false;
    Entry *entry = frame_entry(element, TRAMA_ANIMATED_KEYFRAMES, &fresh);
    if (!entry) return;   // tabla llena: sin animación
    if (fresh || replaying || entry->from[0] != (float)keyframes) {
        entry->from[0] = (float)keyframes;
        entry->start = frame_now;
    }
    if (!(duration > 0.0f)) duration = trama_keyframes_duration_ms(keyframes) / 1000.0f;
    if (!(delay > 0.0f)) delay = 0.0f;
    double elapsed = frame_now - entry->start - delay;
    float progress;
    if (elapsed < 0.0) {
        progress = 0.0f;   // esperando: la animación en su primer fotograma
        frame_running = true;
    } else if (trama_keyframes_infinite(keyframes)) {
        progress = (float)(fmod(elapsed, duration) / duration);
        frame_running = true;
    } else if (elapsed < duration) {
        progress = (float)(elapsed / duration);
        frame_running = true;
    } else {
        progress = 1.0f;
    }
    TramaTransform frame;
    float alpha;
    trama_keyframes_sample(keyframes, progress, &frame, &alpha);
    transform->x += frame.x;
    transform->y += frame.y;
    transform->scale *= frame.scale;
    transform->rotate += frame.rotate;
    transform->rel_x += frame.rel_x;
    transform->rel_y += frame.rel_y;
    *opacity *= alpha;
}

// ----------------------------------------------------------------- entrada y salida

static const char *const presence_names[TRAMA_PRESENCE_COUNT] = {
    [TRAMA_PRESENCE_NONE] = "none", [TRAMA_PRESENCE_FADE] = "fade", [TRAMA_PRESENCE_ZOOM] = "zoom",
    [TRAMA_PRESENCE_POP] = "pop", [TRAMA_PRESENCE_SLIDE_UP] = "slide-up",
    [TRAMA_PRESENCE_SLIDE_DOWN] = "slide-down", [TRAMA_PRESENCE_SLIDE_LEFT] = "slide-left",
    [TRAMA_PRESENCE_SLIDE_RIGHT] = "slide-right", [TRAMA_PRESENCE_EXPAND] = "expand",
    [TRAMA_PRESENCE_EXPAND_X] = "expand-x",
};

bool trama_presence_parse(const char *text, TramaPresence *presence) {
    if (!text) return false;
    for (int i = 0; i < TRAMA_PRESENCE_COUNT; i++) {
        if (strcmp(text, presence_names[i]) == 0) {
            *presence = (TramaPresence)i;
            return true;
        }
    }
    return false;
}

const char *trama_presence_name(TramaPresence presence) {
    return (unsigned)presence < TRAMA_PRESENCE_COUNT ? presence_names[presence] : "none";
}

void trama_presence_sample(TramaPresence presence, float hidden, TramaTransform *t, float *opacity) {
    if (presence == TRAMA_PRESENCE_NONE || presence == TRAMA_PRESENCE_EXPAND ||
        presence == TRAMA_PRESENCE_EXPAND_X || (unsigned)presence >= TRAMA_PRESENCE_COUNT) {
        return;
    }
    // La opacidad no se pasa (un muelle que rebota no da más de 1 ni menos de 0).
    float faded = hidden < 0.0f ? 0.0f : hidden > 1.0f ? 1.0f : hidden;
    *opacity *= 1.0f - faded;
    const float distance = 24.0f;
    switch (presence) {
        case TRAMA_PRESENCE_ZOOM: t->scale *= 1.0f - 0.08f * hidden; break;
        case TRAMA_PRESENCE_POP: t->scale *= 1.0f - 0.5f * hidden; break;
        case TRAMA_PRESENCE_SLIDE_UP: t->y += distance * hidden; break;
        case TRAMA_PRESENCE_SLIDE_DOWN: t->y -= distance * hidden; break;
        case TRAMA_PRESENCE_SLIDE_LEFT: t->x += distance * hidden; break;
        case TRAMA_PRESENCE_SLIDE_RIGHT: t->x -= distance * hidden; break;
        default: break;
    }
}

TramaTransition trama_presence_transition(const TramaTransition *element, bool exit) {
    TramaTransition transition = { .properties = TRAMA_TRANSITION_ALL };
    if (element && element->properties) {
        transition.ease = element->ease;
        transition.duration = element->duration;
        transition.delay = exit ? 0.0f : element->delay;
    } else if (exit) {
        transition.ease = TRAMA_EASE_IN;
        transition.duration = 0.2f;
    } else {
        transition.ease = TRAMA_EASE_SPRING;
        transition.duration = TRAMA_SPRING_DEFAULT_MS / 1000.0f;
    }
    if (trama_ease_is_spring(transition.ease) && !(transition.duration > 0.0f)) {
        transition.duration = TRAMA_SPRING_DEFAULT_MS / 1000.0f;
    }
    return transition;
}

void trama_motion_to(TramaMotion *motion, float target, double now) {
    if (!motion->moving) motion->velocity = 0.0f;
    motion->from = motion->value;
    motion->target = target;
    motion->start = now;
    motion->last = now;
    motion->moving = true;
}

bool trama_motion_step(TramaMotion *motion, const TramaTransition *transition, double now) {
    if (!motion->moving) return false;
    double begin = motion->start + transition->delay;
    if (now <= begin) return true;
    if (trama_ease_is_spring(transition->ease)) {
        double from = motion->last > begin ? motion->last : begin;
        float dt = (float)(now - from);
        if (dt > 0.1f) dt = 0.1f;
        motion->last = now;
        trama_spring_step(&motion->value, &motion->velocity, motion->target, dt,
                          spring_duration(transition), trama_ease_bounce(transition->ease));
        float scale = fmaxf(fabsf(motion->target - motion->from), 1e-3f);
        if (spring_settled(motion->value, motion->velocity, motion->target, scale)) {
            motion->value = motion->target;
            motion->velocity = 0.0f;
            motion->moving = false;
        }
        return motion->moving;
    }
    double elapsed = now - begin;
    float t = transition->duration > 0.0f ? (float)(elapsed / transition->duration) : 1.0f;
    if (t >= 1.0f) {
        motion->value = motion->target;
        motion->moving = false;
        return false;
    }
    motion->value = motion->from + (motion->target - motion->from) * trama_ease_apply(transition->ease, t);
    return true;
}

// La entrada guarda en from[0] cuánto le falta (1: oculto, 0: en su sitio).
void trama_animation_enter(uint64_t element, TramaPresence presence, const TramaTransition *transition,
                           TramaTransform *transform, float *opacity) {
    if (presence == TRAMA_PRESENCE_NONE || presence == TRAMA_PRESENCE_EXPAND ||
        presence == TRAMA_PRESENCE_EXPAND_X || (unsigned)presence >= TRAMA_PRESENCE_COUNT) {
        return;
    }
    bool fresh = false;
    Entry *entry = frame_entry(element, TRAMA_ANIMATED_ENTER, &fresh);
    if (!entry) return;   // tabla llena: sin entrada
    if (fresh || replaying) {
        uint64_t key = entry->key;
        memset(entry, 0, sizeof *entry);
        entry->key = key;
        entry->from[0] = 1.0f;
        entry->to[0] = 0.0f;
        entry->start = frame_now;
        entry->last = frame_now;
        entry->ease = transition->ease;
        entry->duration = trama_ease_is_spring(transition->ease) ? spring_duration(transition) : transition->duration;
        entry->delay = transition->delay;
        entry->moving = true;
    }
    float hidden[4] = { 0 };
    entry_value(entry, hidden, 1);
    trama_presence_sample(presence, hidden[0], transform, opacity);
}

// ----------------------------------------------------------------- fps

void trama_animation_set_max_fps(double fps) {
    max_fps = isfinite(fps) && fps > 0.0 ? fps : 0.0;
    next_deadline = 0.0;
}

double trama_animation_max_fps(void) { return max_fps; }

double trama_animation_pace(void) {
    if (max_fps <= 0.0) return 0.0;
    double period = 1.0 / max_fps;
    double now = monotonic();
    // Primer fotograma, o muy atrasado: se cuenta desde ahora (sin correr
    // después para recuperar los fotogramas perdidos).
    if (next_deadline <= 0.0 || now - next_deadline > period) {
        next_deadline = now + period;
        return 0.0;
    }
    double wait = next_deadline - now;
    if (wait > 0.0) {
        struct timespec until = {
            .tv_sec = (time_t)next_deadline,
            .tv_nsec = (long)((next_deadline - floor(next_deadline)) * 1e9),
        };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL) == EINTR) {}
    }
    next_deadline += period;
    return wait > 0.0 ? wait : 0.0;
}
