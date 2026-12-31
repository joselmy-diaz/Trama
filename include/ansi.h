#ifndef TRAMA_ANSI_H
#define TRAMA_ANSI_H

// Texto con secuencias de la terminal: colores (SGR, `ESC [ ... m`) y texto
// virtual (`ESC [ ? 8800 h` ... `ESC [ ? 8800 l`), que se ve pero no es del
// texto (pistas de un plugin, errores al final de la línea...).
//
// Lo usan <text ansi> (salida de una terminal) y <textarea colors={x}> (el
// texto del campo, sin secuencias, y aparte el mismo con colores).
//
// Los colores son los del tema: 30-37 y 90-97 son muted, danger, success,
// warning, primary, secondary, accent y text (los 9x, más claros en un tema
// oscuro y más oscuros en uno claro); 39 y 0 vuelven al color del elemento.
// También 38;5;N (256 colores) y 38;2;R;G;B. Los fondos igual (40-47,
// 100-107, 48;5;N, 48;2;R;G;B; 49 lo quita) y 7 cambia el texto por el fondo
// (inverso). Los estilos: 1 negrita, 2 tenue, 3 cursiva, 4 subrayado y 9
// tachado (22 quita los dos primeros; 23, 24 y 29, el suyo). El cursor de la
// terminal va entre `ESC [ ? 8801 ; N h` y `ESC [ ? 8801 l` (TramaAnsiCursor).
// Lo demás (movimientos del cursor, OSC...) se salta sin mostrarse.

#include "clay.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Número de la secuencia privada del texto virtual.
#define TRAMA_ANSI_VIRTUAL_MODE 8800
// Y la del cursor.
#define TRAMA_ANSI_CURSOR_MODE 8801

// Los estilos de un trozo, sumados.
enum {
    TRAMA_ANSI_BOLD = 1,
    TRAMA_ANSI_DIM = 2,
    TRAMA_ANSI_ITALIC = 4,
    TRAMA_ANSI_UNDERLINE = 8,
    TRAMA_ANSI_STRIKE = 16
};

// La forma del cursor (la N de su secuencia); NONE: aquí no está.
typedef enum {
    TRAMA_ANSI_CURSOR_NONE,
    TRAMA_ANSI_CURSOR_BLOCK,       // como el inverso
    TRAMA_ANSI_CURSOR_UNDERLINE,
    TRAMA_ANSI_CURSOR_BAR,
    TRAMA_ANSI_CURSOR_HOLLOW       // solo el borde: la ventana no tiene el foco
} TramaAnsiCursor;

typedef enum {
    TRAMA_ANSI_COLOR_DEFAULT,   // el del elemento
    TRAMA_ANSI_COLOR_INDEX,     // 0-255 (0-15 son colores del tema)
    TRAMA_ANSI_COLOR_RGB
} TramaAnsiColorKind;

typedef struct {
    uint8_t kind;
    uint8_t index;
    uint8_t r, g, b;
} TramaAnsiColor;

typedef enum {
    TRAMA_ANSI_RUN,       // un trozo de texto de un color, sin '\n'
    TRAMA_ANSI_NEWLINE    // un salto de línea
} TramaAnsiPieceType;

typedef struct {
    TramaAnsiPieceType type;
    const char *chars;       // RUN: los bytes (dentro del búfer)
    size_t length;
    size_t raw_offset;       // dónde empieza en el búfer (con secuencias)
    size_t visible_offset;   // posición en el texto sin secuencias ni virtual;
                             // en lo virtual, el sitio donde se muestra
    bool is_virtual;
    TramaAnsiColor color;
    TramaAnsiColor background;   // DEFAULT: sin fondo
    bool inverse;                // 7: texto y fondo cambiados
    uint8_t style;               // TRAMA_ANSI_BOLD...
    uint8_t cursor;              // TramaAnsiCursor
} TramaAnsiPiece;

typedef struct {
    const char *text;
    size_t length;
    size_t position;          // byte del búfer
    size_t visible;           // bytes reales leídos
    TramaAnsiColor color, background;
    bool inverse;
    TramaAnsiColor saved, saved_background;   // los de antes de entrar en lo virtual
    bool saved_inverse;
    bool in_virtual;
    uint8_t style, saved_style, cursor;
} TramaAnsiReader;

void trama_ansi_begin(TramaAnsiReader *reader, const char *text, size_t length);

/** El siguiente trozo; false al acabar. */
bool trama_ansi_next(TramaAnsiReader *reader, TramaAnsiPiece *piece);

/** El color con el tema; `fallback` es el del elemento. */
Clay_Color trama_ansi_resolve(TramaAnsiColor color, Clay_Color fallback);

/** true si `colored` sin secuencias ni texto virtual es igual a `plain`. */
bool trama_ansi_matches(const char *colored, const char *plain);

/** Quita las secuencias y el texto virtual en el sitio; da la longitud nueva. */
size_t trama_ansi_strip(char *text);

// El texto con colores sobre un texto que puede ser algo más nuevo: al
// escribir, el campo cambia un fotograma antes de que el programa recalcule
// los colores. Lo que no cambió (el principio y el final comunes) conserva
// sus colores y su texto virtual; lo nuevo sale con el color del trozo donde
// se escribe. Así no hay un fotograma sin colores (ni saltos si había líneas
// virtuales). Las posiciones de los trozos son las de `plain`.
typedef struct {
    TramaAnsiReader reader;
    const char *plain;        // NULL: el texto con colores tal cual
    size_t plain_length;
    size_t prefix;            // bytes comunes al principio
    size_t old_suffix;        // dónde empieza el final común en el texto viejo
    size_t new_suffix;        // y en `plain`
    int stage;                // 0 antes de lo nuevo, 1 lo nuevo, 2 después
    size_t middle;            // por dónde va lo nuevo
    TramaAnsiColor middle_color;
    TramaAnsiPiece pending;
    bool has_pending;
    size_t last_real_end;     // el último trozo real visto y su color
    TramaAnsiColor last_color;
    uint8_t middle_style, last_style;
} TramaAnsiMerge;

/** `plain` NULL: solo leer `colored`. Puede pedir memoria un momento: false si no hay. */
bool trama_ansi_merge_begin(TramaAnsiMerge *merge, const char *colored, const char *plain);

bool trama_ansi_merge_next(TramaAnsiMerge *merge, TramaAnsiPiece *piece);

/** La posición al acabar (para la última línea vacía). */
size_t trama_ansi_merge_end(const TramaAnsiMerge *merge);

#endif
