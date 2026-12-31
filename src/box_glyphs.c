// Líneas y bloques de terminal dibujados como formas (box_glyphs.h).
#include "box_glyphs.h"

#include <math.h>

enum { NONE, LIGHT, HEAVY, DOUBLE };
enum { LEFT, RIGHT, UP, DOWN };

// U+2500 a U+257F: el trazo de cada brazo, 2 bits por cada uno (izquierda,
// derecha, arriba, abajo), sacado de sus nombres en Unicode. 0: no son brazos
// (rayas, esquinas redondas y diagonales).
static const uint8_t ARMS[128] = {
    0x05, 0x0A, 0x50, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x44, 0x48, 0x84, 0x88,
    0x41, 0x42, 0x81, 0x82, 0x14, 0x18, 0x24, 0x28, 0x11, 0x12, 0x21, 0x22, 0x54, 0x58, 0x64, 0x94,
    0xA4, 0x68, 0x98, 0xA8, 0x51, 0x52, 0x61, 0x91, 0xA1, 0x62, 0x92, 0xA2, 0x45, 0x46, 0x49, 0x4A,
    0x85, 0x86, 0x89, 0x8A, 0x15, 0x16, 0x19, 0x1A, 0x25, 0x26, 0x29, 0x2A, 0x55, 0x56, 0x59, 0x5A,
    0x65, 0x95, 0xA5, 0x66, 0x69, 0x96, 0x99, 0x6A, 0x9A, 0xA6, 0xA9, 0xAA, 0x00, 0x00, 0x00, 0x00,
    0x0F, 0xF0, 0x4C, 0xC4, 0xCC, 0x43, 0xC1, 0xC3, 0x1C, 0x34, 0x3C, 0x13, 0x31, 0x33, 0x5C, 0xF4,
    0xFC, 0x53, 0xF1, 0xF3, 0x4F, 0xC5, 0xCF, 0x1F, 0x35, 0x3F, 0x5F, 0xF5, 0xFF, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x10, 0x04, 0x40, 0x02, 0x20, 0x08, 0x80, 0x09, 0x90, 0x06, 0x60,
};

int box_line(float width) {
    int line = (int)lroundf(width / 8.0f);
    return line > 1 ? line : 1;
}

float box_shade(uint32_t code) {
    return code >= 0x2591 && code <= 0x2593 ? 0.25f * (float)(code - 0x2590) : 1.0f;
}

// ---------------------------------------------------------------- a la figura

static void emit(BoxPath *path, BoxCell r) {
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
    float s = path->scale;
    tvg_shape_append_rect(path->shape, (float)r.x0 / s, (float)r.y0 / s, (float)(r.x1 - r.x0) / s,
                          (float)(r.y1 - r.y0) / s, 0.0f, 0.0f, true);
}

void box_finish(BoxPath *path) {
    emit(path, path->pending);
    path->pending = (BoxCell){ 0 };
}

// Un rectángulo; el que sigue al anterior en la misma línea lo alarga (──────).
static void rect(BoxPath *path, int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0) return;
    BoxCell *last = &path->pending;
    if (last->y0 == y0 && last->y1 == y1 && last->x1 == x0) {
        last->x1 = x1;
        return;
    }
    emit(path, *last);
    *last = (BoxCell){ x0, y0, x1, y1 };
}

// Una figura de cuatro puntos, en el sentido de las agujas del reloj, como
// los rectángulos: donde se pisan se rellena igual.
static void quad(BoxPath *path, const float p[8]) {
    float s = path->scale;
    tvg_shape_move_to(path->shape, p[0] / s, p[1] / s);
    for (int i = 2; i < 8; i += 2) tvg_shape_line_to(path->shape, p[i] / s, p[i + 1] / s);
    tvg_shape_close(path->shape);
}

// ---------------------------------------------------------------- líneas

static int thickness(int line, int weight) {
    return weight == NONE ? 0 : weight == LIGHT ? line : weight == HEAVY ? 2 * line : 3 * line;
}

// Dónde empieza una franja de `size` centrada entre lo y hi.
static int centered(int lo, int hi, int size) {
    return lo + (hi - lo - size) / 2;
}

// Un brazo horizontal (vertical: lo mismo con los ejes cambiados). `before` y
// `after` son los trazos que lo cruzan: hacia arriba y hacia abajo.
typedef struct {
    bool vertical;
    int lo, hi;             // la celda a lo largo del brazo
    int across_lo, across_hi;
} Axis;

static void strip(BoxPath *path, const Axis *axis, int from, int to, int at, int size) {
    if (axis->vertical) rect(path, at, from, at + size, to);
    else rect(path, from, at, to, at + size);
}

// `forward`: hacia la derecha (o abajo). Llega hasta el cruce sin dejar
// esquinas huecas ni tapar el hueco de una línea doble.
static void arm(BoxPath *path, const Axis *axis, bool forward, int weight, bool through, int before, int after) {
    if (weight == NONE) return;
    int line = path->line;
    int cross = before > after ? before : after;      // el más ancho de los que cruzan
    int cross_size = thickness(line, cross);
    int cross_lo = centered(axis->lo, axis->hi, cross_size), cross_hi = cross_lo + cross_size;
    int size = thickness(line, weight);
    int at = centered(axis->across_lo, axis->across_hi, size);
    // Hasta el borde de fuera del cruce, o solo hasta el de dentro.
    int outer = forward ? cross_lo : cross_hi, inner = forward ? cross_hi - line : cross_lo + line;
    if (weight != DOUBLE) {
        bool passes = cross == DOUBLE && before == DOUBLE && after == DOUBLE && !through;
        int end = passes ? inner : outer;
        if (forward) strip(path, axis, end, axis->hi, at, size);
        else strip(path, axis, axis->lo, end, at, size);
        return;
    }
    // Las dos líneas: cada una se para en la línea doble que sale por su lado.
    int first = before == DOUBLE ? inner : outer, second = after == DOUBLE ? inner : outer;
    if (forward) {
        strip(path, axis, first, axis->hi, at, line);
        strip(path, axis, second, axis->hi, at + 2 * line, line);
    } else {
        strip(path, axis, axis->lo, first, at, line);
        strip(path, axis, axis->lo, second, at + 2 * line, line);
    }
}

static void lines(BoxPath *path, unsigned arms, BoxCell c) {
    int w[4];
    for (int i = 0; i < 4; i++) w[i] = (int)(arms >> (2 * i) & 3);
    Axis across = { false, c.x0, c.x1, c.y0, c.y1 }, down = { true, c.y0, c.y1, c.x0, c.x1 };
    arm(path, &down, false, w[UP], w[DOWN] != NONE, w[LEFT], w[RIGHT]);
    arm(path, &down, true, w[DOWN], w[UP] != NONE, w[LEFT], w[RIGHT]);
    arm(path, &across, false, w[LEFT], w[RIGHT] != NONE, w[UP], w[DOWN]);
    arm(path, &across, true, w[RIGHT], w[LEFT] != NONE, w[UP], w[DOWN]);   // el último: lo alarga el de al lado
}

// Rayas: `count` trozos con su hueco (┄ ┆ ╌).
static void dashes(BoxPath *path, bool vertical, int weight, int count, BoxCell c) {
    Axis axis = vertical ? (Axis){ true, c.y0, c.y1, c.x0, c.x1 } : (Axis){ false, c.x0, c.x1, c.y0, c.y1 };
    int size = thickness(path->line, weight), at = centered(axis.across_lo, axis.across_hi, size);
    int length = axis.hi - axis.lo;
    for (int i = 0; i < count; i++) {
        int from = axis.lo + length * i / count, to = axis.lo + length * (i + 1) / count;
        int gap = (to - from) / 3 > 1 ? (to - from) / 3 : 1;
        strip(path, &axis, from, to - gap, at, size);
    }
}

// Las esquinas redondas: un cuarto de aro y el resto recto.
static void rounded(BoxPath *path, bool right, bool down, BoxCell c) {
    int line = path->line;
    int x = centered(c.x0, c.x1, line), y = centered(c.y0, c.y1, line);
    int room_x = right ? c.x1 - x : x + line - c.x0, room_y = down ? c.y1 - y : y + line - c.y0;
    int radius = room_x < room_y ? room_x : room_y;   // el de fuera
    int cx = right ? x + radius : x + line - radius, cy = down ? y + radius : y + line - radius;
    if (right) rect(path, cx, y, c.x1, y + line);
    else rect(path, c.x0, y, cx, y + line);
    if (down) rect(path, x, cy, x + line, c.y1);
    else rect(path, x, c.y0, x + line, cy);
    const float k = 0.5522848f, s = path->scale;
    float sx = right ? -1.0f : 1.0f, sy = down ? -1.0f : 1.0f;   // del centro hacia la esquina
    float out = (float)radius, in = (float)(radius - line), px = (float)cx, py = (float)cy;
    Tvg_Paint shape = path->shape;
    // De (cx ± out, cy) a (cx, cy ± out), y de vuelta por dentro.
    tvg_shape_move_to(shape, (px + sx * out) / s, py / s);
    tvg_shape_cubic_to(shape, (px + sx * out) / s, (py + sy * k * out) / s, (px + sx * k * out) / s,
                       (py + sy * out) / s, px / s, (py + sy * out) / s);
    tvg_shape_line_to(shape, px / s, (py + sy * in) / s);
    tvg_shape_cubic_to(shape, (px + sx * k * in) / s, (py + sy * in) / s, (px + sx * in) / s,
                       (py + sy * k * in) / s, (px + sx * in) / s, py / s);
    tvg_shape_close(shape);
}

static void diagonal(BoxPath *path, bool rising, BoxCell c) {
    float x0 = (float)c.x0, y0 = (float)c.y0, x1 = (float)c.x1, y1 = (float)c.y1;
    float width = x1 - x0, height = y1 - y0;
    float half = (float)path->line * hypotf(width, height) / (2.0f * height);   // el grosor, medido a lo ancho
    float top = rising ? x1 : x0, bottom = rising ? x0 : x1;
    quad(path, (const float[]){ top - half, y0, top + half, y0, bottom + half, y1, bottom - half, y1 });
}

// ---------------------------------------------------------------- bloques

static int part(int size, unsigned eighths) {
    return (int)lroundf((float)size * (float)eighths / 8.0f);
}

static void block(BoxPath *path, uint32_t code, BoxCell c) {
    // ▖▗▘▙▚▛▜▝▞▟: 1 arriba a la izquierda, 2 arriba a la derecha, 4 y 8 abajo.
    static const uint8_t quadrants[10] = { 4, 8, 1, 13, 9, 7, 11, 2, 6, 14 };
    int width = c.x1 - c.x0, height = c.y1 - c.y0;
    int middle_x = c.x0 + part(width, 4), middle_y = c.y1 - part(height, 4);
    if (code == 0x2580) rect(path, c.x0, c.y0, c.x1, middle_y);                                 // ▀
    else if (code <= 0x2588) rect(path, c.x0, c.y1 - part(height, code - 0x2580), c.x1, c.y1);  // ▁ a █
    else if (code <= 0x258F) rect(path, c.x0, c.y0, c.x0 + part(width, 0x2590 - code), c.y1);   // ▉ a ▏
    else if (code == 0x2590) rect(path, middle_x, c.y0, c.x1, c.y1);                            // ▐
    else if (code <= 0x2593) rect(path, c.x0, c.y0, c.x1, c.y1);                                // ░▒▓
    else if (code == 0x2594) rect(path, c.x0, c.y0, c.x1, c.y0 + part(height, 1));              // ▔
    else if (code == 0x2595) rect(path, c.x1 - part(width, 1), c.y0, c.x1, c.y1);               // ▕
    else {
        unsigned set = quadrants[code - 0x2596];
        if (set & 1) rect(path, c.x0, c.y0, middle_x, middle_y);
        if (set & 2) rect(path, middle_x, c.y0, c.x1, middle_y);
        if (set & 4) rect(path, c.x0, middle_y, middle_x, c.y1);
        if (set & 8) rect(path, middle_x, middle_y, c.x1, c.y1);
    }
}

void box_add(BoxPath *path, uint32_t code, BoxCell c) {
    if (!box_glyph(code) || c.x1 <= c.x0 || c.y1 <= c.y0) return;
    if (code >= 0x2580) {
        block(path, code, c);
    } else if (ARMS[code - 0x2500]) {
        lines(path, ARMS[code - 0x2500], c);
    } else if (code >= 0x2571) {   // ╱╲╳
        if (code != 0x2572) diagonal(path, true, c);
        if (code != 0x2571) diagonal(path, false, c);
    } else if (code >= 0x256D) {   // ╭╮╯╰
        rounded(path, code == 0x256D || code == 0x2570, code <= 0x256E, c);
    } else {                       // ┄┅┆┇ (3), ┈┉┊┋ (4) y ╌╍╎╏ (2)
        int count = code >= 0x254C ? 2 : code >= 0x2508 ? 4 : 3;
        dashes(path, code & 2, code & 1 ? HEAVY : LIGHT, count, c);
    }
}
