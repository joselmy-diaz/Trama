#ifndef TRAMA_INPUT_TYPE_H
#define TRAMA_INPUT_TYPE_H

// Los tipos de <input> (type="number", "date", "checkbox"...): qué se puede
// escribir en cada uno, cuándo vale lo escrito y cómo se enseña. Solo trata
// textos: el foco, el dibujo y la variable enlazada son cosa de ui_field.c y ui_input.c.

#include "markup.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    TRAMA_INPUT_TYPE_TEXT,
    TRAMA_INPUT_TYPE_PASSWORD,
    TRAMA_INPUT_TYPE_EMAIL,
    TRAMA_INPUT_TYPE_URL,
    TRAMA_INPUT_TYPE_TEL,
    TRAMA_INPUT_TYPE_NUMBER,
    TRAMA_INPUT_TYPE_INTEGER,
    TRAMA_INPUT_TYPE_DATE,       // YYYY-MM-DD
    TRAMA_INPUT_TYPE_TIME,       // HH:MM
    TRAMA_INPUT_TYPE_COLOR,      // #RRGGBB o #RRGGBBAA
    TRAMA_INPUT_TYPE_CHECKBOX,
    TRAMA_INPUT_TYPE_RANGE
} TramaInputType;

typedef struct {
    TramaInputType type;
    double min, max, step;                // number, integer y range (sin límite: ±INFINITY)
    const char *min_text, *max_text;      // date y time (NULL: sin límite); son del nodo
} TramaInputSpec;

/** Lo más que ocupa el texto de un número (con el cero final). */
#define TRAMA_INPUT_NUMBER_LENGTH 64
/** Lo que trama_input_accept puede alargar el texto (los separadores de una fecha). */
#define TRAMA_INPUT_ACCEPT_EXTRA 16

/** El tipo de un <input> con sus min, max y step. Un type desconocido es text. */
TramaInputSpec trama_input_spec(const MarkupNode *node);
/** ¿Valen type, min, max y step del nodo? Si no, false y el motivo. */
bool trama_input_validate(const MarkupNode *node, char *error, size_t error_size);

/** number, integer y range: la variable guarda un número. */
bool trama_input_is_numeric(TramaInputType type);
/** checkbox y range: no se escribe en ellos. */
bool trama_input_is_control(TramaInputType type);

/** El texto que quedaría tras escribir o pegar, ajustado al tipo (y el cursor
 *  con él). `text` tiene TRAMA_INPUT_ACCEPT_EXTRA bytes de más. false si lo
 *  escrito no vale y el campo se queda como estaba. */
bool trama_input_accept(const TramaInputSpec *spec, char *text, size_t *caret);
/** ¿Está completo y dentro de sus límites? Vacío siempre vale. */
bool trama_input_valid(const TramaInputSpec *spec, const char *text);

/** El número que es el texto entero. false si está vacío o a medias ("-"). */
bool trama_input_number(const char *text, double *value);
/** Dentro de min y max. */
double trama_input_clamp(const TramaInputSpec *spec, double value);
/** Sin decimales de más (0.3, no 0.30000000000000004) ni exponente si cabe. */
void trama_input_format(double value, char *out, size_t size);
/** El siguiente (`up`) o el anterior múltiplo de step, desde lo escrito. */
double trama_input_step(const TramaInputSpec *spec, const char *text, bool up);
/** range: el múltiplo de step más cerca de `fraction` (0 a 1) del recorrido, y al revés. */
double trama_input_at_fraction(const TramaInputSpec *spec, double fraction);
double trama_input_fraction(const TramaInputSpec *spec, const char *text);

/** password: un punto por carácter (hasta 256). Válido siempre: no se libera. */
const char *trama_input_mask(const char *text);
/** De una posición en el texto a la suya en los puntos, y al revés. */
size_t trama_input_mask_offset(const char *text, size_t offset);
size_t trama_input_unmask_offset(const char *text, size_t masked);

#endif
