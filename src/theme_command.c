// La orden `theme`: ver y cambiar el tema del usuario
// (~/.config/trama/theme.conf). Las ventanas abiertas lo recargan solas.
#include "theme_command.h"

#include "theme.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LINE_MAX_LENGTH 256
#define LINES_MAX 256

typedef struct {
    char lines[LINES_MAX][LINE_MAX_LENGTH];
    size_t count;
} ThemeFile;

// Una línea de la ayuda, con las descripciones en la columna 40 (con
// tabuladores) sea cual sea el largo del nombre del programa.
static void help_line(const char *program, const char *order, const char *description) {
    int width = printf("  %s %s ", program, order);
    do {
        putchar('\t');
        width += 8;
    } while (width < 40);
    printf(" %s\n", description);
}

static void help(const char *program) {
    printf("usage:\n");
    help_line(program, "theme", "Show the user theme and the presets.");
    help_line(program, "theme set PRESET", "Use a preset (nord, light...).");
    help_line(program, "theme set KEY VALUE", "Change one color or size (primary \"#ff8800\").");
    help_line(program, "theme unset KEY", "Back to the value of the preset.");
    help_line(program, "theme reset", "Remove the user theme.");
    help_line(program, "theme path", "Path of the theme file.");
    printf("\nOpen windows apply the changes at once.\n");
}

// Clave de una línea "clave = valor" (en `key`); false si es comentario o vacía.
static bool line_key(const char *line, char *key, size_t size) {
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#' || *line == ';' || *line == '\n') return false;
    const char *equals = strchr(line, '=');
    if (!equals) return false;
    size_t length = (size_t)(equals - line);
    while (length && (line[length - 1] == ' ' || line[length - 1] == '\t')) length--;
    if (length >= size) return false;
    memcpy(key, line, length);
    key[length] = '\0';
    return true;
}

static bool read_file(const char *path, ThemeFile *file) {
    file->count = 0;
    FILE *in = fopen(path, "r");
    if (!in) return errno == ENOENT;
    while (file->count < LINES_MAX && fgets(file->lines[file->count], LINE_MAX_LENGTH, in)) {
        file->count++;
    }
    fclose(in);
    return true;
}

// Crea la carpeta del archivo (~/.config/trama) si falta.
static bool make_parent(const char *path) {
    char directory[4096];
    snprintf(directory, sizeof directory, "%s", path);
    for (char *p = directory + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(directory, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    return true;
}

static bool write_file(const char *path, const ThemeFile *file) {
    if (!make_parent(path)) return false;
    char temporary[4200];
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    FILE *out = fopen(temporary, "w");
    if (!out) return false;
    for (size_t i = 0; i < file->count; i++) {
        fputs(file->lines[i], out);
        size_t length = strlen(file->lines[i]);
        if (length && file->lines[i][length - 1] != '\n') fputc('\n', out);
    }
    // rename: las ventanas abiertas nunca leen el archivo a medias.
    bool ok = fclose(out) == 0 && rename(temporary, path) == 0;
    if (!ok) remove(temporary);
    return ok;
}

// Quita las líneas de `key`; si `value`, deja una (donde estaba la primera).
static void put_key(ThemeFile *file, const char *key, const char *value) {
    bool placed = false;
    size_t kept = 0;
    for (size_t i = 0; i < file->count; i++) {
        char current[64];
        if (line_key(file->lines[i], current, sizeof current) && strcmp(current, key) == 0) {
            if (!value || placed) continue;
            snprintf(file->lines[i], LINE_MAX_LENGTH, "%s = %s\n", key, value);
            placed = true;
        }
        if (kept != i) memcpy(file->lines[kept], file->lines[i], LINE_MAX_LENGTH);
        kept++;
    }
    file->count = kept;
    if (value && !placed && file->count < LINES_MAX) {
        // El preset va primero: se lee antes que el resto.
        size_t at = strcmp(key, "preset") == 0 ? 0 : file->count;
        memmove(file->lines[at + 1], file->lines[at], (file->count - at) * LINE_MAX_LENGTH);
        snprintf(file->lines[at], LINE_MAX_LENGTH, "%s = %s\n", key, value);
        file->count++;
    }
}

static int show(const char *path) {
    ThemeFile *file = calloc(1, sizeof *file);
    if (!file) return 1;
    bool exists = access(path, F_OK) == 0;
    read_file(path, file);
    char preset[64] = "default";
    printf("Theme file: %s%s\n", path, exists ? "" : " (not created: using the app's theme)");
    for (size_t i = 0; i < file->count; i++) {
        char key[64];
        if (!line_key(file->lines[i], key, sizeof key)) continue;
        const char *value = strchr(file->lines[i], '=') + 1;
        while (*value == ' ' || *value == '\t') value++;
        if (strcmp(key, "preset") == 0) {
            snprintf(preset, sizeof preset, "%.*s", (int)strcspn(value, " \t\r\n"), value);
        } else {
            printf("  %s = %.*s\n", key, (int)strcspn(value, "\r\n"), value);
        }
    }
    printf("\nPresets:\n");
    for (size_t i = 0; i < trama_theme_preset_count(); i++) {
        const char *name = trama_theme_preset_name(i);
        printf("  %s %s\n", exists && strcmp(name, preset) == 0 ? "*" : " ", name);
    }
    const char *env = getenv("TRAMA_THEME");
    if (env && env[0]) printf("\nTRAMA_THEME is set (%s): it is used instead of this file.\n", env);
    free(file);
    return 0;
}

int trama_theme_command(const char *program, int argc, const char *argv[]) {
    char path[4096];
    if (!trama_theme_user_path(path, sizeof path)) {
        fprintf(stderr, "❌ No HOME or XDG_CONFIG_HOME: there is no place for the theme.\n");
        return 1;
    }
    const char *order = argc > 2 ? argv[2] : NULL;
    if (!order) return show(path);
    if (strcmp(order, "path") == 0) {
        printf("%s\n", path);
        return 0;
    }
    if (strcmp(order, "list") == 0) {
        for (size_t i = 0; i < trama_theme_preset_count(); i++) printf("%s\n", trama_theme_preset_name(i));
        return 0;
    }
    if (strcmp(order, "reset") == 0) {
        if (remove(path) != 0 && errno != ENOENT) {
            fprintf(stderr, "❌ Could not remove %s\n", path);
            return 1;
        }
        printf("Theme reset: apps use their own theme again.\n");
        return 0;
    }
    bool set = strcmp(order, "set") == 0;
    bool unset = strcmp(order, "unset") == 0;
    if ((!set && !unset) || argc < 4 || (set && argc > 5) || (unset && argc > 4)) {
        help(program);
        return strcmp(order, "help") == 0 || strcmp(order, "--help") == 0 ? 0 : 1;
    }
    // "theme set nord" es "theme set preset nord".
    const char *key = set && argc == 4 ? "preset" : argv[3];
    const char *value = set ? (argc == 4 ? argv[3] : argv[4]) : NULL;
    if (set && !trama_theme_check_setting(key, value)) {
        if (strcmp(key, "preset") == 0) {
            fprintf(stderr, "❌ Unknown preset '%s'. Presets:", value);
            for (size_t i = 0; i < trama_theme_preset_count(); i++) fprintf(stderr, " %s", trama_theme_preset_name(i));
            fprintf(stderr, "\n");
        } else {
            fprintf(stderr, "❌ Invalid theme setting: %s = %s (colors are \"#rrggbb\" or \"#rrggbbaa\")\n", key, value);
        }
        return 1;
    }
    ThemeFile *file = calloc(1, sizeof *file);
    if (!file || !read_file(path, file)) {
        fprintf(stderr, "❌ Could not read %s\n", path);
        free(file);
        return 1;
    }
    put_key(file, key, value);
    bool ok = write_file(path, file);
    free(file);
    if (!ok) {
        fprintf(stderr, "❌ Could not write %s\n", path);
        return 1;
    }
    if (set) printf("%s = %s (%s)\n", key, value, path);
    else printf("%s removed (%s)\n", key, path);
    return 0;
}
