// Qué caracteres tiene una fuente y dónde buscar los que faltan (ver
// font_fallback.h). El archivo puede ser cualquiera (lo elige un tema): cada
// lectura mira que no se salga.
#include "font_fallback.h"

#include "theme.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct TramaFontMap {
    const uint8_t *data;
    size_t size;
    bool mapped;       // de trama_font_map_open: hay que soltarla
    size_t table;      // la subtabla elegida
    int format;        // 4 o 12
};

static uint32_t u16(const TramaFontMap *map, size_t at) {
    if (at > map->size || map->size - at < 2) return 0;
    return (uint32_t)map->data[at] << 8 | map->data[at + 1];
}

static uint32_t u32(const TramaFontMap *map, size_t at) {
    return u16(map, at) << 16 | u16(map, at + 2);
}

static bool find_table(TramaFontMap *map) {
    size_t cmap = 0;
    uint32_t tables = u16(map, 4);
    for (uint32_t i = 0; i < tables && !cmap; i++) {
        size_t record = 12 + (size_t)i * 16;
        if (u32(map, record) == 0x636D6170u) cmap = u32(map, record + 8);   // "cmap"
    }
    if (!cmap) return false;
    // La 12 llega a todo Unicode; la 4, hasta U+FFFF.
    uint32_t count = u16(map, cmap + 2);
    for (uint32_t i = 0; i < count; i++) {
        size_t record = cmap + 4 + (size_t)i * 8;
        uint32_t platform = u16(map, record), encoding = u16(map, record + 2);
        if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10))) continue;
        size_t table = cmap + u32(map, record + 4);
        int format = (int)u16(map, table);
        if ((format == 4 || format == 12) && format > map->format) {
            map->format = format;
            map->table = table;
        }
    }
    return map->format != 0;
}

TramaFontMap *trama_font_map_from(const uint8_t *data, size_t size) {
    TramaFontMap *map = calloc(1, sizeof *map);
    if (!map) return NULL;
    map->data = data;
    map->size = size;
    if (find_table(map)) return map;
    free(map);
    return NULL;
}

TramaFontMap *trama_font_map_open(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat info;
    void *data = MAP_FAILED;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0) {
        data = mmap(NULL, (size_t)info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    close(fd);
    if (data == MAP_FAILED) return NULL;
    TramaFontMap *map = trama_font_map_from(data, (size_t)info.st_size);
    if (map) map->mapped = true;
    else munmap(data, (size_t)info.st_size);
    return map;
}

void trama_font_map_close(TramaFontMap *map) {
    if (!map) return;
    if (map->mapped) munmap((void *)map->data, map->size);
    free(map);
}

static bool has_format_12(const TramaFontMap *map, uint32_t codepoint) {
    size_t groups = map->table + 16;
    uint32_t low = 0, high = u32(map, map->table + 12);
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        size_t group = groups + (size_t)middle * 12;
        if (group >= map->size || codepoint < u32(map, group)) high = middle;
        else if (codepoint > u32(map, group + 4)) low = middle + 1;
        else return u32(map, group + 8) + (codepoint - u32(map, group)) != 0;
    }
    return false;
}

static bool has_format_4(const TramaFontMap *map, uint32_t codepoint) {
    if (codepoint > 0xFFFF) return false;
    uint32_t segments = u16(map, map->table + 6) / 2;
    size_t ends = map->table + 14, starts = ends + 2 * (size_t)segments + 2;
    size_t deltas = starts + 2 * (size_t)segments, offsets = deltas + 2 * (size_t)segments;
    uint32_t low = 0, high = segments;
    while (low < high) {   // el primero que acaba en él o después
        uint32_t middle = low + (high - low) / 2;
        if (u16(map, ends + 2 * (size_t)middle) < codepoint) low = middle + 1;
        else high = middle;
    }
    if (low == segments) return false;
    uint32_t start = u16(map, starts + 2 * (size_t)low);
    if (codepoint < start) return false;
    uint32_t delta = u16(map, deltas + 2 * (size_t)low), offset = u16(map, offsets + 2 * (size_t)low);
    if (offset == 0) return ((codepoint + delta) & 0xFFFF) != 0;
    return u16(map, offsets + 2 * (size_t)low + offset + 2 * (size_t)(codepoint - start)) != 0;
}

bool trama_font_map_has(const TramaFontMap *map, uint32_t codepoint) {
    return map->format == 12 ? has_format_12(map, codepoint) : has_format_4(map, codepoint);
}

bool trama_font_fallback_path(size_t index, char *path, size_t size) {
    // Primero las de solo iconos; luego, letras con muchos símbolos. "~": la
    // carpeta personal. Kitty trae la suya aunque no haya ninguna instalada.
    static const char *const candidates[] = {
        "~/.local/share/fonts/SymbolsNerdFontMono-Regular.ttf",
        "~/.fonts/SymbolsNerdFontMono-Regular.ttf",
        "/usr/share/fonts/TTF/SymbolsNerdFontMono-Regular.ttf",
        "/usr/share/fonts/nerd-fonts/SymbolsNerdFontMono-Regular.ttf",
        "/usr/lib/kitty/fonts/SymbolsNerdFontMono-Regular.ttf",
        "/usr/lib64/kitty/fonts/SymbolsNerdFontMono-Regular.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/noto/NotoSansSymbols2-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansSymbols2-Regular.ttf",
    };
    const char *found[TRAMA_FONT_FALLBACK_MAX];
    size_t count = 0;
    const char *configured = getenv("TRAMA_FONT_ICONS");
    if (configured && configured[0]) found[count++] = configured;
    if (trama_theme_get()->font_icons_path[0]) found[count++] = trama_theme_get()->font_icons_path;
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) found[count++] = candidates[i];
    if (index >= count) return false;
    const char *home = getenv("HOME");
    int written = found[index][0] == '~' ? snprintf(path, size, "%s%s", home ? home : "", found[index] + 1)
                                         : snprintf(path, size, "%s", found[index]);
    if (written < 0 || (size_t)written >= size) path[0] = '\0';
    return true;
}

uint32_t trama_utf8_next(const char **text) {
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
