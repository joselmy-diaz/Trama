#ifndef TRAMA_FONT_FALLBACK_H
#define TRAMA_FONT_FALLBACK_H

// Los caracteres que una fuente no tiene (iconos de Nerd Fonts, símbolos) se
// buscan en otras. Aquí, qué caracteres tiene un archivo de fuente (su tabla
// cmap) y en qué archivos buscar; cargarlos y dibujar, en renderer_thorvg.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct TramaFontMap TramaFontMap;

/** La tabla de caracteres de un .ttf u .otf. NULL si no se puede leer. */
TramaFontMap *trama_font_map_open(const char *path);
/** Lo mismo con el archivo ya en memoria, que tiene que seguir viva. */
TramaFontMap *trama_font_map_from(const uint8_t *data, size_t size);
bool trama_font_map_has(const TramaFontMap *map, uint32_t codepoint);
void trama_font_map_close(TramaFontMap *map);

/** El archivo número `index` donde buscar, en orden: TRAMA_FONT_ICONS, el
 *  font_icons del tema y las del sistema (las que haya). false: no hay más. */
#define TRAMA_FONT_FALLBACK_MAX 16
bool trama_font_fallback_path(size_t index, char *path, size_t size);

/** El carácter UTF-8 en `*text` (que avanza). 0xFFFD si está mal escrito. */
static inline uint32_t trama_utf8_next(const char **text) {
    const unsigned char *s = (const unsigned char *)*text;
    int length = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3
        : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    uint32_t code = length == 1 ? s[0] : length ? s[0] & (0x7Fu >> length) : 0xFFFD;
    int read = 1;
    for (; read < length; read++) {
        if ((s[read] & 0xC0) != 0x80) {
            code = 0xFFFD;
            break;
        }
        code = code << 6 | (s[read] & 0x3F);
    }
    *text += read;
    return code;
}

#endif
