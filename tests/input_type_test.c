// Los tipos de <input>: qué deja escribir cada uno, cuándo vale y los números.

#include "input_type.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static TramaInputSpec spec(TramaInputType type) {
    return (TramaInputSpec){ .type = type, .min = -INFINITY, .max = INFINITY, .step = 1.0 };
}

// Escribir `typed` al final, carácter a carácter, da `expected`.
static void typing(TramaInputSpec s, const char *typed, const char *expected) {
    char text[128] = "";
    size_t caret = 0;
    for (const char *c = typed; *c; c++) {
        char next[128];
        snprintf(next, sizeof next, "%.*s%c%s", (int)caret, text, *c, text + caret);
        size_t moved = caret + 1;
        if (!trama_input_accept(&s, next, &moved)) continue;
        strcpy(text, next);
        caret = moved;
        assert(caret <= strlen(text));
    }
    if (strcmp(text, expected) != 0) fprintf(stderr, "'%s' -> '%s', not '%s'\n", typed, text, expected);
    assert(strcmp(text, expected) == 0);
    assert(caret == strlen(text));
}

static bool valid(TramaInputType type, const char *text) {
    TramaInputSpec s = spec(type);
    return trama_input_valid(&s, text);
}

static void check_typing(void) {
    TramaInputSpec positive = spec(TRAMA_INPUT_TYPE_NUMBER);
    positive.min = 0.0;
    typing(spec(TRAMA_INPUT_TYPE_NUMBER), "-1a2,5.7e", "-12.57");
    typing(positive, "-3.5", "3.5");
    typing(spec(TRAMA_INPUT_TYPE_INTEGER), "1.5x", "15");
    typing(spec(TRAMA_INPUT_TYPE_DATE), "20261224", "2026-12-24");
    typing(spec(TRAMA_INPUT_TYPE_DATE), "2026-1-5", "2026-01-5");
    typing(spec(TRAMA_INPUT_TYPE_DATE), "202-6/12/24999", "2026-12-24");
    typing(spec(TRAMA_INPUT_TYPE_TIME), "9:30", "09:30");
    typing(spec(TRAMA_INPUT_TYPE_TIME), "18305", "18:30");
    typing(spec(TRAMA_INPUT_TYPE_COLOR), "ff88zz00", "#ff8800");
    typing(spec(TRAMA_INPUT_TYPE_COLOR), "#1234567890", "#12345678");
    typing(spec(TRAMA_INPUT_TYPE_TEL), "+34 600a-11", "+34 600-11");
    typing(spec(TRAMA_INPUT_TYPE_EMAIL), "a b@c.d", "ab@c.d");
    typing(spec(TRAMA_INPUT_TYPE_TEXT), "a b", "a b");

    // En medio, el cursor sigue detrás de lo escrito; pegar mucho no desborda.
    TramaInputSpec date = spec(TRAMA_INPUT_TYPE_DATE);
    char middle[64] = "20926-12-24";
    size_t caret = 3;
    assert(trama_input_accept(&date, middle, &caret));
    assert(strcmp(middle, "2092-06-12") == 0 && caret == 3);
    char pasted[256];
    memset(pasted, '/', sizeof pasted);
    for (size_t i = 0; i < 200; i += 2) pasted[i] = '1';
    pasted[200] = '\0';
    caret = 200;
    assert(trama_input_accept(&date, pasted, &caret) && strlen(pasted) <= 10 && caret == strlen(pasted));
}

static void check_valid(void) {
    assert(valid(TRAMA_INPUT_TYPE_DATE, "2024-02-29") && !valid(TRAMA_INPUT_TYPE_DATE, "2026-02-29"));
    assert(!valid(TRAMA_INPUT_TYPE_DATE, "2026-13-01") && !valid(TRAMA_INPUT_TYPE_DATE, "2026-1"));
    assert(valid(TRAMA_INPUT_TYPE_TIME, "23:59") && !valid(TRAMA_INPUT_TYPE_TIME, "24:00"));
    assert(valid(TRAMA_INPUT_TYPE_EMAIL, "ana@mail.com") && !valid(TRAMA_INPUT_TYPE_EMAIL, "ana@mail"));
    assert(!valid(TRAMA_INPUT_TYPE_EMAIL, "@a.b") && !valid(TRAMA_INPUT_TYPE_EMAIL, "a@@b.c"));
    assert(valid(TRAMA_INPUT_TYPE_URL, "https://a.b/c") && !valid(TRAMA_INPUT_TYPE_URL, "a.b"));
    assert(!valid(TRAMA_INPUT_TYPE_URL, "https://"));
    assert(valid(TRAMA_INPUT_TYPE_TEL, "+34 600") && !valid(TRAMA_INPUT_TYPE_TEL, "12"));
    assert(valid(TRAMA_INPUT_TYPE_COLOR, "#ff8800") && !valid(TRAMA_INPUT_TYPE_COLOR, "#ff88"));
    assert(valid(TRAMA_INPUT_TYPE_INTEGER, "3") && !valid(TRAMA_INPUT_TYPE_INTEGER, "3.5"));
    assert(!valid(TRAMA_INPUT_TYPE_NUMBER, "inf") && !valid(TRAMA_INPUT_TYPE_NUMBER, "-"));
    for (TramaInputType t = TRAMA_INPUT_TYPE_TEXT; t <= TRAMA_INPUT_TYPE_RANGE; t++) assert(valid(t, ""));
    TramaInputSpec date = spec(TRAMA_INPUT_TYPE_DATE);
    date.min_text = "2026-01-01";
    date.max_text = "2026-12-31";
    assert(trama_input_valid(&date, "2026-01-01") && !trama_input_valid(&date, "2025-12-31") &&
           !trama_input_valid(&date, "2027-01-01"));
}

static void check_numbers(void) {
    TramaInputSpec s = { .type = TRAMA_INPUT_TYPE_RANGE, .min = 0.0, .max = 1.0, .step = 0.1 };
    char text[TRAMA_INPUT_NUMBER_LENGTH];
    trama_input_format(trama_input_step(&s, "0.2", true), text, sizeof text);
    assert(strcmp(text, "0.3") == 0);
    trama_input_format(trama_input_step(&s, "0.25", false), text, sizeof text);
    assert(strcmp(text, "0.2") == 0);
    assert(trama_input_step(&s, "1", true) == 1.0 && trama_input_step(&s, "0", false) == 0.0);
    assert(trama_input_at_fraction(&s, -3.0) == 0.0 && trama_input_at_fraction(&s, 2.0) == 1.0);
    assert(fabs(trama_input_at_fraction(&s, 0.44) - 0.4) < 1e-9);
    assert(trama_input_fraction(&s, "0.5") == 0.5 && trama_input_fraction(&s, "x") == 0.0);
    trama_input_format(-0.0, text, sizeof text);
    assert(strcmp(text, "0") == 0);
    trama_input_format(12000000000.0, text, sizeof text);
    assert(strcmp(text, "12000000000") == 0);
}

static void check_mask(void) {
    const char *text = "añ€";   // 1, 2 y 3 bytes
    assert(strcmp(trama_input_mask(text), "•••") == 0 && strcmp(trama_input_mask(""), "") == 0);
    assert(trama_input_mask_offset(text, 3) == 6 && trama_input_unmask_offset(text, 6) == 3);
    assert(trama_input_unmask_offset(text, 900) == strlen(text));
    char longer[1000];
    memset(longer, 'x', sizeof longer - 1);
    longer[sizeof longer - 1] = '\0';
    assert(strlen(trama_input_mask(longer)) == 256 * 3 && trama_input_mask_offset(longer, 999) == 256 * 3);
}

int main(void) {
    check_typing();
    check_valid();
    check_numbers();
    check_mask();
    puts("input types ok");
    return 0;
}
