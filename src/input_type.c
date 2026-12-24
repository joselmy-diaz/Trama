#include "input_type.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const type_names[] = {
    [TRAMA_INPUT_TYPE_TEXT] = "text",
    [TRAMA_INPUT_TYPE_PASSWORD] = "password",
    [TRAMA_INPUT_TYPE_EMAIL] = "email",
    [TRAMA_INPUT_TYPE_URL] = "url",
    [TRAMA_INPUT_TYPE_TEL] = "tel",
    [TRAMA_INPUT_TYPE_NUMBER] = "number",
    [TRAMA_INPUT_TYPE_INTEGER] = "integer",
    [TRAMA_INPUT_TYPE_DATE] = "date",
    [TRAMA_INPUT_TYPE_TIME] = "time",
    [TRAMA_INPUT_TYPE_COLOR] = "color",
    [TRAMA_INPUT_TYPE_CHECKBOX] = "checkbox",
    [TRAMA_INPUT_TYPE_RANGE] = "range",
};

static bool parse_type(const char *name, TramaInputType *type) {
    for (size_t i = 0; i < sizeof type_names / sizeof type_names[0]; i++) {
        if (strcmp(name, type_names[i]) == 0) {
            *type = (TramaInputType)i;
            return true;
        }
    }
    return false;
}

bool trama_input_is_numeric(TramaInputType type) {
    return type == TRAMA_INPUT_TYPE_NUMBER || type == TRAMA_INPUT_TYPE_INTEGER || type == TRAMA_INPUT_TYPE_RANGE;
}

bool trama_input_is_control(TramaInputType type) {
    return type == TRAMA_INPUT_TYPE_CHECKBOX || type == TRAMA_INPUT_TYPE_RANGE;
}

static bool is_moment(TramaInputType type) {
    return type == TRAMA_INPUT_TYPE_DATE || type == TRAMA_INPUT_TYPE_TIME;
}

TramaInputSpec trama_input_spec(const MarkupNode *node) {
    TramaInputSpec spec = { .type = TRAMA_INPUT_TYPE_TEXT, .min = -INFINITY, .max = INFINITY, .step = 1.0 };
    const char *type = markup_get_attribute(node, "type");
    if (!type || !parse_type(type, &spec.type)) return spec;
    const char *min = markup_get_attribute(node, "min");
    const char *max = markup_get_attribute(node, "max");
    if (is_moment(spec.type)) {
        spec.min_text = min;
        spec.max_text = max;
    } else if (trama_input_is_numeric(spec.type)) {
        if (spec.type == TRAMA_INPUT_TYPE_RANGE) {
            spec.min = 0.0;
            spec.max = 100.0;
        }
        const char *step = markup_get_attribute(node, "step");
        if (min) (void)trama_input_number(min, &spec.min);
        if (max) (void)trama_input_number(max, &spec.max);
        if (step) (void)trama_input_number(step, &spec.step);
    }
    return spec;
}

bool trama_input_validate(const MarkupNode *node, char *error, size_t error_size) {
    const char *name = markup_get_attribute(node, "type");
    TramaInputType type = TRAMA_INPUT_TYPE_TEXT;
    if (name && !parse_type(name, &type)) {
        snprintf(error, error_size, "'type' must be text, password, email, url, tel, number, integer, date, time, "
                                    "color, checkbox or range (line %u)", node->line);
        return false;
    }
    static const char *const limits[] = { "min", "max", "step" };
    for (size_t i = 0; i < sizeof limits / sizeof limits[0]; i++) {
        const char *value = markup_get_attribute(node, limits[i]);
        if (!value) continue;
        bool is_step = i == 2;
        double number;
        if (is_moment(type) && !is_step) {
            TramaInputSpec plain = { .type = type };
            if (value[0] && trama_input_valid(&plain, value)) continue;
            snprintf(error, error_size, "'%s' must be a %s like %s (line %u)", limits[i], type_names[type],
                     type == TRAMA_INPUT_TYPE_DATE ? "2026-01-31" : "18:30", node->line);
            return false;
        }
        if (!trama_input_is_numeric(type)) {
            snprintf(error, error_size, "'%s' is only for <input> with type number, integer%s range (line %u)",
                     limits[i], is_step ? " or" : ", date, time or", node->line);
            return false;
        }
        if (!trama_input_number(value, &number) || (is_step && number <= 0.0)) {
            snprintf(error, error_size, "invalid numeric value for '%s' (line %u)", limits[i], node->line);
            return false;
        }
    }
    TramaInputSpec spec = trama_input_spec(node);
    if (spec.min > spec.max || (spec.min_text && spec.max_text && strcmp(spec.min_text, spec.max_text) > 0)) {
        snprintf(error, error_size, "'min' cannot be greater than 'max' (line %u)", node->line);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- escribir

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_hex(char c) { return isxdigit((unsigned char)c) != 0; }
static bool is_not_space(char c) { return !isspace((unsigned char)c); }
static bool is_tel(char c) { return is_digit(c) || (c && strchr("+-() .#*", c)); }

// Quita lo que no pasa `keep` y corre el cursor con lo que queda.
static void keep_only(char *text, size_t *caret, bool (*keep)(char)) {
    size_t used = 0, moved = 0;
    for (size_t i = 0; text[i]; i++) {
        if (!keep(text[i])) continue;
        if (i < *caret) moved++;
        text[used++] = text[i];
    }
    text[used] = '\0';
    *caret = moved;
}

// ¿Es el principio de un número? ("-", "3." y "" también)
static bool partial_number(const TramaInputSpec *spec, const char *text) {
    if (strlen(text) >= TRAMA_INPUT_NUMBER_LENGTH) return false;
    if (*text == '-') {
        if (spec->min >= 0.0) return false;
        text++;
    }
    while (is_digit(*text)) text++;
    if (*text == '.' && spec->type != TRAMA_INPUT_TYPE_INTEGER) {
        text++;
        while (is_digit(*text)) text++;
    }
    return *text == '\0';
}

// Las cifras en sus grupos (4-2-2 o 2:2): el separador se pone solo, y escrito
// antes de tiempo completa el grupo con un cero (2026-1- es 2026-01-).
static void group_digits(char *text, size_t *caret, bool date) {
    static const size_t date_groups[] = { 4, 2, 2 }, time_groups[] = { 2, 2 };
    const size_t *groups = date ? date_groups : time_groups;
    size_t group_count = date ? 3 : 2;
    char separator = date ? '-' : ':';
    char out[TRAMA_INPUT_ACCEPT_EXTRA];
    size_t used = 0, group = 0, filled = 0, moved = 0;
    for (size_t i = 0;; i++) {
        if (i == *caret) moved = used;
        if (!text[i]) break;
        if (is_digit(text[i])) {
            if (filled == groups[group]) {
                if (group + 1 == group_count) continue;   // ya está completa
                out[used++] = separator;
                group++;
                filled = 0;
            }
            out[used++] = text[i];
            filled++;
        } else if (strchr("-/.: ", text[i]) && group + 1 < group_count && filled > 0) {
            if (filled < groups[group]) {
                if (groups[group] != 2) continue;         // un año a medias
                out[used] = out[used - 1];
                out[used - 1] = '0';
                used++;
            }
            out[used++] = separator;
            group++;
            filled = 0;
        }
    }
    out[used] = '\0';
    memcpy(text, out, used + 1);
    *caret = moved;
}

bool trama_input_accept(const TramaInputSpec *spec, char *text, size_t *caret) {
    switch (spec->type) {
        case TRAMA_INPUT_TYPE_EMAIL:
        case TRAMA_INPUT_TYPE_URL:
            keep_only(text, caret, is_not_space);
            return true;
        case TRAMA_INPUT_TYPE_TEL:
            keep_only(text, caret, is_tel);
            return true;
        case TRAMA_INPUT_TYPE_NUMBER:
        case TRAMA_INPUT_TYPE_INTEGER:
            keep_only(text, caret, is_not_space);
            for (char *c = text; *c; c++) {
                if (*c == ',') *c = '.';   // la coma del teclado numérico
            }
            return partial_number(spec, text);
        case TRAMA_INPUT_TYPE_DATE:
        case TRAMA_INPUT_TYPE_TIME:
            group_digits(text, caret, spec->type == TRAMA_INPUT_TYPE_DATE);
            return true;
        case TRAMA_INPUT_TYPE_COLOR: {
            keep_only(text, caret, is_hex);
            size_t length = strlen(text);
            if (length > 8) length = 8;
            memmove(text + 1, text, length);
            text[0] = '#';
            text[length + 1] = '\0';
            *caret = (*caret < length ? *caret : length) + 1;
            return true;
        }
        default:
            return true;
    }
}

// ---------------------------------------------------------------- validar

// Las cifras de `text` donde `pattern` tiene un 0 y sus separadores.
static bool matches(const char *text, const char *pattern) {
    for (; *pattern; text++, pattern++) {
        if (*pattern == '0' ? !is_digit(*text) : *text != *pattern) return false;
    }
    return *text == '\0';
}

static int two_digits(const char *text) { return (text[0] - '0') * 10 + (text[1] - '0'); }

static bool valid_date(const char *text) {
    if (!matches(text, "0000-00-00")) return false;
    int year = two_digits(text) * 100 + two_digits(text + 2);
    int month = two_digits(text + 5), day = two_digits(text + 8);
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12 || day < 1) return false;
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap);
}

static bool valid_time(const char *text) {
    return matches(text, "00:00") && two_digits(text) < 24 && two_digits(text + 3) < 60;
}

// Algo@algo.algo: solo lo que seguro que está mal (la dirección la confirma el correo).
static bool valid_email(const char *text) {
    const char *at = strchr(text, '@');
    if (!at || at == text || strchr(at + 1, '@')) return false;
    const char *dot = strrchr(at, '.');
    return dot && dot > at + 1 && dot[1] && at[1] != '.';
}

static bool valid_url(const char *text) {
    const char *mark = strstr(text, "://");
    if (!mark || !isalpha((unsigned char)text[0])) return false;
    for (const char *c = text; c < mark; c++) {
        if (!isalnum((unsigned char)*c) && !strchr("+-.", *c)) return false;
    }
    return mark[3] && mark[3] != '/';
}

static bool valid_color(const char *text) {
    size_t length = strlen(text);
    if (text[0] != '#' || (length != 7 && length != 9)) return false;
    for (const char *c = text + 1; *c; c++) {
        if (!is_hex(*c)) return false;
    }
    return true;
}

static bool valid_tel(const char *text) {
    size_t digits = 0;
    for (; *text; text++) {
        if (!is_tel(*text)) return false;
        digits += is_digit(*text);
    }
    return digits >= 3;
}

bool trama_input_valid(const TramaInputSpec *spec, const char *text) {
    if (!text[0]) return true;
    switch (spec->type) {
        case TRAMA_INPUT_TYPE_EMAIL: return valid_email(text);
        case TRAMA_INPUT_TYPE_URL:   return valid_url(text);
        case TRAMA_INPUT_TYPE_TEL:   return valid_tel(text);
        case TRAMA_INPUT_TYPE_COLOR: return valid_color(text);
        case TRAMA_INPUT_TYPE_DATE:
        case TRAMA_INPUT_TYPE_TIME:
            // Escritas así, el orden del texto es el del tiempo.
            return (spec->type == TRAMA_INPUT_TYPE_DATE ? valid_date(text) : valid_time(text)) &&
                   (!spec->min_text || strcmp(text, spec->min_text) >= 0) &&
                   (!spec->max_text || strcmp(text, spec->max_text) <= 0);
        case TRAMA_INPUT_TYPE_NUMBER:
        case TRAMA_INPUT_TYPE_INTEGER:
        case TRAMA_INPUT_TYPE_RANGE: {
            double number;
            return trama_input_number(text, &number) && number >= spec->min && number <= spec->max &&
                   (spec->type != TRAMA_INPUT_TYPE_INTEGER || number == floor(number));
        }
        default: return true;
    }
}

// ---------------------------------------------------------------- números

bool trama_input_number(const char *text, double *value) {
    if (!is_digit(text[0]) && !strchr("+-.", text[0])) return false;   // ni espacios, ni inf, ni nan
    if (!text[0]) return false;
    char *end = NULL;
    double number = strtod(text, &end);
    if (end == text || *end || !isfinite(number)) return false;
    *value = number;
    return true;
}

double trama_input_clamp(const TramaInputSpec *spec, double value) {
    return fmin(spec->max, fmax(spec->min, value));
}

void trama_input_format(double value, char *out, size_t size) {
    if (value == 0.0) snprintf(out, size, "0");   // también -0
    else if (value == floor(value) && fabs(value) < 1e15) snprintf(out, size, "%.0f", value);
    else snprintf(out, size, "%.10g", value);
}

// Desde dónde cuentan los pasos.
static double step_base(const TramaInputSpec *spec) { return isfinite(spec->min) ? spec->min : 0.0; }

double trama_input_step(const TramaInputSpec *spec, const char *text, bool up) {
    double base = step_base(spec), value = base;
    (void)trama_input_number(text, &value);
    double steps = (value - base) / spec->step;
    steps = up ? floor(steps + 1e-9) + 1.0 : ceil(steps - 1e-9) - 1.0;
    return trama_input_clamp(spec, base + steps * spec->step);
}

double trama_input_at_fraction(const TramaInputSpec *spec, double fraction) {
    double value = spec->min + fmin(1.0, fmax(0.0, fraction)) * (spec->max - spec->min);
    if (fraction >= 1.0) return spec->max;
    return trama_input_clamp(spec, spec->min + round((value - spec->min) / spec->step) * spec->step);
}

double trama_input_fraction(const TramaInputSpec *spec, const char *text) {
    double value = spec->min;
    (void)trama_input_number(text, &value);
    if (!(spec->max > spec->min)) return 0.0;
    return (trama_input_clamp(spec, value) - spec->min) / (spec->max - spec->min);
}

// ---------------------------------------------------------------- password

#define MASK_MAX 256
#define DOT "\xE2\x80\xA2"                       // •
#define DOT_LENGTH (sizeof DOT - 1)
#define DOTS_4 DOT DOT DOT DOT
#define DOTS_16 DOTS_4 DOTS_4 DOTS_4 DOTS_4
#define DOTS_64 DOTS_16 DOTS_16 DOTS_16 DOTS_16
static const char dots[] = DOTS_64 DOTS_64 DOTS_64 DOTS_64;

// Los caracteres UTF-8 que empiezan antes de `offset`.
static size_t characters_before(const char *text, size_t offset) {
    size_t count = 0;
    for (size_t i = 0; i < offset && text[i]; i++) count += ((unsigned char)text[i] & 0xC0) != 0x80;
    return count < MASK_MAX ? count : MASK_MAX;
}

size_t trama_input_mask_offset(const char *text, size_t offset) {
    return characters_before(text, offset) * DOT_LENGTH;
}

const char *trama_input_mask(const char *text) {
    return dots + sizeof dots - 1 - trama_input_mask_offset(text, strlen(text));
}

size_t trama_input_unmask_offset(const char *text, size_t masked) {
    size_t left = masked / DOT_LENGTH, offset = 0;
    while (left > 0 && text[offset]) {
        offset++;
        while (((unsigned char)text[offset] & 0xC0) == 0x80) offset++;
        left--;
    }
    return offset;
}
