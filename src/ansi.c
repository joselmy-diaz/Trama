// Texto con secuencias de la terminal: colores SGR y texto virtual (ansi.h).

#include "ansi.h"

#include "theme.h"

#include <stdlib.h>
#include <string.h>

#define ESC 0x1b
#define MAX_PARAMS 16

void trama_ansi_begin(TramaAnsiReader *reader, const char *text, size_t length) {
    *reader = (TramaAnsiReader){ .text = text ? text : "", .length = text ? length : 0 };
}

// Lo que sí se dibuja: el texto, el tabulador y los bytes de UTF-8. El resto
// de controles (\r, \a...) cuenta como texto, pero no se dibuja.
static bool drawable(unsigned char c) {
    return c >= 0x20 || c == '\t';
}

// Los números de una secuencia CSI ("1;31", "38:2:255:0:0"); uno vacío es 0.
// `parts` (o NULL): un bit por cada uno que va tras ':', parte del de antes.
static size_t read_params(const char *p, const char *end, unsigned *params, uint32_t *parts) {
    if (parts) *parts = 0;
    size_t count = 0;
    unsigned value = 0;
    bool any = false;
    for (; p < end; p++) {
        if (*p >= '0' && *p <= '9') {
            if (value < 100000) value = value * 10 + (unsigned)(*p - '0');
            any = true;
        } else if (*p == ';' || *p == ':') {
            if (count < MAX_PARAMS) params[count++] = value;
            if (*p == ':' && parts && count < MAX_PARAMS) *parts |= 1u << count;
            value = 0;
            any = true;
        }
    }
    if ((any || count == 0) && count < MAX_PARAMS) params[count++] = value;
    return count;
}

// El color extendido desde params[i] (5;N o 2;R;G;B); avanza i. false si
// está incompleto.
static bool extended_color(const unsigned *params, size_t count, size_t *i, uint32_t parts, TramaAnsiColor *color) {
    if (*i + 2 < count && params[*i + 1] == 5) {
        *color = (TramaAnsiColor){ .kind = TRAMA_ANSI_COLOR_INDEX, .index = (uint8_t)(params[*i + 2] & 0xFF) };
        *i += 2;
        return true;
    }
    // 38:2::R:G:B lleva delante un espacio de color, que no se usa.
    size_t rgb = *i + 2 + (*i + 5 < count && (parts >> (*i + 1) & 31) == 31);
    if (rgb + 2 < count && params[*i + 1] == 2) {
        *color = (TramaAnsiColor){
            .kind = TRAMA_ANSI_COLOR_RGB,
            .r = (uint8_t)(params[rgb] > 255 ? 255 : params[rgb]),
            .g = (uint8_t)(params[rgb + 1] > 255 ? 255 : params[rgb + 1]),
            .b = (uint8_t)(params[rgb + 2] > 255 ? 255 : params[rgb + 2]),
        };
        *i = rgb + 2;
        return true;
    }
    return false;
}

static TramaAnsiColor index_color(unsigned index) {
    return (TramaAnsiColor){ .kind = TRAMA_ANSI_COLOR_INDEX, .index = (uint8_t)index };
}

static void apply_sgr(TramaAnsiReader *reader, const unsigned *params, size_t count, uint32_t parts) {
    static const TramaAnsiColor none = { .kind = TRAMA_ANSI_COLOR_DEFAULT };
    for (size_t i = 0; i < count; i++) {
        unsigned n = params[i];
        if (n == 0) {
            reader->color = reader->background = none;
            reader->inverse = false;
            reader->style = 0;
        } else if (n == 1) reader->style |= TRAMA_ANSI_BOLD;
        else if (n == 2) reader->style |= TRAMA_ANSI_DIM;
        else if (n == 3) reader->style |= TRAMA_ANSI_ITALIC;
        else if (n == 4) {
            // 4:0 lo quita; 4:3 (ondulado) y los demás, como el normal.
            bool off = i + 1 < count && (parts >> (i + 1) & 1) && params[i + 1] == 0;
            if (off) reader->style &= (uint8_t)~TRAMA_ANSI_UNDERLINE;
            else reader->style |= TRAMA_ANSI_UNDERLINE;
        } else if (n == 9) reader->style |= TRAMA_ANSI_STRIKE;
        else if (n == 22) reader->style &= (uint8_t)~(TRAMA_ANSI_BOLD | TRAMA_ANSI_DIM);
        else if (n == 23) reader->style &= (uint8_t)~TRAMA_ANSI_ITALIC;
        else if (n == 24) reader->style &= (uint8_t)~TRAMA_ANSI_UNDERLINE;
        else if (n == 29) reader->style &= (uint8_t)~TRAMA_ANSI_STRIKE;
        else if (n == 7) reader->inverse = true;
        else if (n == 27) reader->inverse = false;
        else if (n >= 30 && n <= 37) reader->color = index_color(n - 30);
        else if (n == 39) reader->color = none;
        else if (n >= 40 && n <= 47) reader->background = index_color(n - 40);
        else if (n == 49) reader->background = none;
        else if (n >= 90 && n <= 97) reader->color = index_color(n - 90 + 8);
        else if (n >= 100 && n <= 107) reader->background = index_color(n - 100 + 8);
        else if (n == 38 || n == 48 || n == 58) {
            // El de subrayado (58) se lee y no se usa.
            TramaAnsiColor color;
            if (!extended_color(params, count, &i, parts, &color)) {
                i = count;   // incompleta: el resto no se entiende
            } else if (n == 38) {
                reader->color = color;
            } else if (n == 48) {
                reader->background = color;
            }
        }
        while (i + 1 < count && (parts >> (i + 1) & 1)) i++;   // las partes que sobran no son estilos
    }
}

static void set_virtual(TramaAnsiReader *reader, bool on) {
    if (on && !reader->in_virtual) {
        reader->saved = reader->color;
        reader->saved_background = reader->background;
        reader->saved_inverse = reader->inverse;
        reader->saved_style = reader->style;
        reader->in_virtual = true;
    } else if (!on && reader->in_virtual) {
        reader->color = reader->saved;
        reader->background = reader->saved_background;
        reader->inverse = reader->saved_inverse;
        reader->style = reader->saved_style;
        reader->in_virtual = false;
    }
}

// Salta la secuencia que empieza en reader->position (un ESC) y la aplica.
static void consume_escape(TramaAnsiReader *reader) {
    const char *text = reader->text;
    size_t length = reader->length;
    size_t p = reader->position + 1;
    if (p >= length) {
        reader->position = length;
        return;
    }
    char kind = text[p++];
    if (kind == '[') {
        size_t params_start = p;
        while (p < length && (unsigned char)text[p] >= 0x30 && (unsigned char)text[p] <= 0x3F) p++;
        size_t params_end = p;
        while (p < length && (unsigned char)text[p] >= 0x20 && (unsigned char)text[p] <= 0x2F) p++;
        if (p >= length || (unsigned char)text[p] < 0x40 || (unsigned char)text[p] > 0x7E) {
            reader->position = p;   // sin terminar o rota: se salta hasta ahí
            return;
        }
        char final = text[p++];
        reader->position = p;
        bool private_mode = params_start < params_end && text[params_start] == '?';
        unsigned params[MAX_PARAMS];
        if (final == 'm' && !private_mode && (params_start == params_end ||
                                              (text[params_start] >= '0' && text[params_start] <= ';'))) {
            uint32_t parts;
            size_t count = read_params(text + params_start, text + params_end, params, &parts);
            apply_sgr(reader, params, count, parts);
        } else if (private_mode && (final == 'h' || final == 'l')) {
            size_t count = read_params(text + params_start + 1, text + params_end, params, NULL);
            if (params[0] == TRAMA_ANSI_CURSOR_MODE) {
                unsigned shape = count > 1 ? params[1] : TRAMA_ANSI_CURSOR_BLOCK;
                if (shape < TRAMA_ANSI_CURSOR_BLOCK || shape > TRAMA_ANSI_CURSOR_HOLLOW) shape = TRAMA_ANSI_CURSOR_BLOCK;
                reader->cursor = final == 'h' ? (uint8_t)shape : TRAMA_ANSI_CURSOR_NONE;
                return;
            }
            for (size_t i = 0; i < count; i++) {
                if (params[i] == TRAMA_ANSI_VIRTUAL_MODE) set_virtual(reader, final == 'h');
            }
        }
        return;
    }
    if (kind == ']' || kind == 'P' || kind == '_' || kind == '^' || kind == 'X') {
        // Cadena (OSC, DCS...): hasta BEL (solo OSC) o ESC \.
        while (p < length) {
            if (kind == ']' && text[p] == '\a') {
                p++;
                break;
            }
            if (text[p] == ESC && p + 1 < length && text[p + 1] == '\\') {
                p += 2;
                break;
            }
            p++;
        }
        reader->position = p;
        return;
    }
    reader->position = p;   // ESC y una letra
}

bool trama_ansi_next(TramaAnsiReader *reader, TramaAnsiPiece *piece) {
    const char *text = reader->text;
    while (reader->position < reader->length) {
        unsigned char c = (unsigned char)text[reader->position];
        if (c == ESC) {
            consume_escape(reader);
            continue;
        }
        if (c == '\n') {
            *piece = (TramaAnsiPiece){
                .type = TRAMA_ANSI_NEWLINE,
                .chars = text + reader->position,
                .length = 1,
                .raw_offset = reader->position,
                .visible_offset = reader->visible,
                .is_virtual = reader->in_virtual,
                .color = reader->color,
            };
            reader->position++;
            if (!reader->in_virtual) reader->visible++;
            return true;
        }
        if (!drawable(c)) {
            reader->position++;
            if (!reader->in_virtual) reader->visible++;
            continue;
        }
        size_t start = reader->position;
        while (reader->position < reader->length) {
            unsigned char d = (unsigned char)text[reader->position];
            if (d == ESC || d == '\n' || !drawable(d)) break;
            reader->position++;
        }
        size_t length = reader->position - start;
        *piece = (TramaAnsiPiece){
            .type = TRAMA_ANSI_RUN,
            .chars = text + start,
            .length = length,
            .raw_offset = start,
            .visible_offset = reader->visible,
            .is_virtual = reader->in_virtual,
            .color = reader->color,
            .background = reader->background,
            .inverse = reader->inverse,
            .style = reader->style,
            .cursor = reader->cursor,
        };
        if (!reader->in_virtual) reader->visible += length;
        return true;
    }
    return false;
}

// Los 8 colores básicos, del tema.
static Clay_Color theme_color(const TramaTheme *theme, unsigned index) {
    switch (index) {
    case 0: return theme->muted;
    case 1: return theme->danger;
    case 2: return theme->success;
    case 3: return theme->warning;
    case 4: return theme->primary;
    case 5: return theme->secondary;
    case 6: return theme->accent;
    default: return theme->text;
    }
}

Clay_Color trama_ansi_resolve(TramaAnsiColor color, Clay_Color fallback) {
    Clay_Color result = fallback;
    if (color.kind == TRAMA_ANSI_COLOR_RGB) {
        result = (Clay_Color){ color.r, color.g, color.b, 255 };
    } else if (color.kind == TRAMA_ANSI_COLOR_INDEX && color.index < 16) {
        const TramaTheme *theme = trama_theme_get();
        result = theme_color(theme, color.index % 8);
        if (color.index >= 8) {
            // Los "brillantes": se alejan del fondo.
            Clay_Color canvas = theme->canvas;
            bool dark = canvas.r * 0.299f + canvas.g * 0.587f + canvas.b * 0.114f < 128.0f;
            result = trama_color_adjust(result, dark ? 0.3f : -0.3f);
        }
    } else if (color.kind == TRAMA_ANSI_COLOR_INDEX && color.index < 232) {
        static const uint8_t steps[6] = { 0, 95, 135, 175, 215, 255 };
        unsigned i = color.index - 16u;
        result = (Clay_Color){ steps[i / 36], steps[(i / 6) % 6], steps[i % 6], 255 };
    } else if (color.kind == TRAMA_ANSI_COLOR_INDEX) {
        float gray = 8.0f + 10.0f * (float)(color.index - 232);
        result = (Clay_Color){ gray, gray, gray, 255 };
    }
    result.a = fallback.a;   // la opacidad del elemento
    return result;
}

bool trama_ansi_matches(const char *colored, const char *plain) {
    if (!colored || !plain) return false;
    TramaAnsiReader reader;
    trama_ansi_begin(&reader, colored, strlen(colored));
    size_t j = 0;
    while (reader.position < reader.length) {
        if (colored[reader.position] == ESC) {
            consume_escape(&reader);
        } else if (reader.in_virtual) {
            reader.position++;
        } else if (colored[reader.position++] != plain[j++]) {
            return false;
        }
    }
    return plain[j] == '\0';
}

size_t trama_ansi_strip(char *text) {
    if (!text) return 0;
    TramaAnsiReader reader;
    trama_ansi_begin(&reader, text, strlen(text));
    size_t out = 0;
    while (reader.position < reader.length) {
        if (text[reader.position] == ESC) {
            consume_escape(&reader);
        } else if (reader.in_virtual) {
            reader.position++;
        } else {
            text[out++] = text[reader.position++];
        }
    }
    text[out] = '\0';
    return out;
}

// ---------------------------------------------------------------- colores viejos sobre texto nuevo

static bool utf8_continuation(unsigned char c) {
    return (c & 0xC0) == 0x80;
}

bool trama_ansi_merge_begin(TramaAnsiMerge *merge, const char *colored, const char *plain) {
    if (!colored) colored = "";
    *merge = (TramaAnsiMerge){ .plain = plain };
    trama_ansi_begin(&merge->reader, colored, strlen(colored));
    if (!plain) return true;
    size_t new_length = strlen(plain);
    merge->plain_length = new_length;
    if (trama_ansi_matches(colored, plain)) {
        merge->prefix = merge->old_suffix = merge->new_suffix = new_length;
        return true;
    }
    // El texto viejo sin colores, solo para medir lo común.
    size_t colored_length = strlen(colored);
    char *old = malloc(colored_length + 1);
    if (!old) return false;
    memcpy(old, colored, colored_length + 1);
    size_t old_length = trama_ansi_strip(old);
    size_t shortest = old_length < new_length ? old_length : new_length;
    size_t prefix = 0;
    while (prefix < shortest && old[prefix] == plain[prefix]) prefix++;
    while (prefix > 0 && prefix < new_length && utf8_continuation((unsigned char)plain[prefix])) prefix--;
    size_t suffix = 0;
    while (suffix < shortest - prefix && old[old_length - 1 - suffix] == plain[new_length - 1 - suffix]) suffix++;
    while (suffix > 0 && utf8_continuation((unsigned char)plain[new_length - suffix])) suffix--;
    free(old);
    merge->prefix = prefix;
    merge->old_suffix = old_length - suffix;
    merge->new_suffix = new_length - suffix;
    return true;
}

// Pasa a lo nuevo: con el color del trozo donde se escribe.
static void merge_enter_middle(TramaAnsiMerge *merge, const TramaAnsiPiece *at) {
    merge->stage = 1;
    merge->middle = merge->prefix;
    if (merge->last_real_end == merge->prefix && merge->prefix > 0) {
        merge->middle_color = merge->last_color;
        merge->middle_style = merge->last_style;
    } else if (at && !at->is_virtual && at->type == TRAMA_ANSI_RUN) {
        merge->middle_color = at->color;
        merge->middle_style = at->style;
    } else {
        merge->middle_style = 0;
        merge->middle_color = (TramaAnsiColor){ .kind = TRAMA_ANSI_COLOR_DEFAULT };
    }
}

static void remember_real(TramaAnsiMerge *merge, const TramaAnsiPiece *piece) {
    if (piece->is_virtual || piece->type != TRAMA_ANSI_RUN) return;
    merge->last_real_end = piece->visible_offset + piece->length;
    merge->last_color = piece->color;
    merge->last_style = piece->style;
}

// ¿Este trozo virtual es parte de una línea virtual entera (acaba en un
// salto virtual antes de cualquier texto real)?
static bool merge_virtual_line(const TramaAnsiMerge *merge, const TramaAnsiPiece *piece) {
    if (piece->type == TRAMA_ANSI_NEWLINE) return true;
    TramaAnsiReader ahead = merge->reader;
    TramaAnsiPiece next;
    while (trama_ansi_next(&ahead, &next)) {
        if (!next.is_virtual) return false;
        if (next.type == TRAMA_ANSI_NEWLINE) return true;
    }
    return false;
}

bool trama_ansi_merge_next(TramaAnsiMerge *merge, TramaAnsiPiece *piece) {
    if (!merge->plain) return trama_ansi_next(&merge->reader, piece);
    for (;;) {
        if (merge->stage == 1) {
            // Lo nuevo, de `plain`, línea a línea.
            if (merge->middle < merge->new_suffix) {
                const char *start = merge->plain + merge->middle;
                if (*start == '\n') {
                    *piece = (TramaAnsiPiece){
                        .type = TRAMA_ANSI_NEWLINE, .chars = start, .length = 1,
                        .visible_offset = merge->middle, .color = merge->middle_color,
                    };
                    merge->middle++;
                    return true;
                }
                const char *newline = memchr(start, '\n', merge->new_suffix - merge->middle);
                size_t length = newline ? (size_t)(newline - start) : merge->new_suffix - merge->middle;
                *piece = (TramaAnsiPiece){
                    .type = TRAMA_ANSI_RUN, .chars = start, .length = length,
                    .visible_offset = merge->middle, .color = merge->middle_color, .style = merge->middle_style,
                };
                merge->middle += length;
                return true;
            }
            merge->stage = 2;
        }
        TramaAnsiPiece p;
        if (merge->has_pending) {
            p = merge->pending;
            merge->has_pending = false;
        } else if (!trama_ansi_next(&merge->reader, &p)) {
            if (merge->stage == 0) {
                merge_enter_middle(merge, NULL);
                continue;
            }
            return false;
        }
        size_t start = p.visible_offset;
        size_t length = p.type == TRAMA_ANSI_RUN && !p.is_virtual ? p.length : 0;
        if (p.type == TRAMA_ANSI_NEWLINE && !p.is_virtual) length = 1;
        size_t end = start + length;
        if (merge->stage == 0) {
            // Antes de lo nuevo. Lo virtual justo donde se escribe va después
            // (una pista al final de la línea sigue al final), salvo una línea
            // virtual entera: es del principio de la línea y va antes.
            bool before = length ? end <= merge->prefix
                                 : start < merge->prefix ||
                                       (start == merge->prefix && !merge->has_pending && merge_virtual_line(merge, &p));
            if (before) {
                remember_real(merge, &p);
                *piece = p;
                return true;
            }
            if (length && p.type == TRAMA_ANSI_RUN && start < merge->prefix) {
                // Un trozo partido: su principio ahora, el resto después.
                size_t cut = merge->prefix - start;
                merge->pending = p;
                merge->pending.chars += cut;
                merge->pending.length -= cut;
                merge->pending.raw_offset += cut;
                merge->pending.visible_offset += cut;
                merge->has_pending = true;
                p.length = cut;
                remember_real(merge, &p);
                merge_enter_middle(merge, &p);
                *piece = p;
                return true;
            }
            merge->pending = p;
            merge->has_pending = true;
            merge_enter_middle(merge, &p);
            continue;
        }
        // Después de lo nuevo: solo el final común, en su sitio de `plain`.
        if (!length) {
            if (start > merge->prefix && start < merge->old_suffix) continue;   // dentro de lo cambiado
            if (start >= merge->old_suffix) p.visible_offset = start - merge->old_suffix + merge->new_suffix;
            else p.visible_offset = merge->new_suffix;
            *piece = p;
            return true;
        }
        if (end <= merge->old_suffix) continue;
        if (start < merge->old_suffix) {
            size_t cut = merge->old_suffix - start;
            p.chars += cut;
            p.length -= cut;
            p.raw_offset += cut;
            start = merge->old_suffix;
        }
        p.visible_offset = start - merge->old_suffix + merge->new_suffix;
        *piece = p;
        return true;
    }
}

size_t trama_ansi_merge_end(const TramaAnsiMerge *merge) {
    return merge->plain ? merge->plain_length : merge->reader.visible;
}
