// El programa `trama`: abre documentos .trama y cambia el tema del usuario,
// sin Kintsugi. Las opciones se llaman igual que en kintsugictl.
#include "document_run.h"
#include "theme_command.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TRAMA_VERSION
#define TRAMA_VERSION "0.0.0"
#endif

#define MAX_WINDOW_SIZE 16384

static void help(void) {
    printf("usage:\n"
           "  trama FILE.trama [options]\n"
           "  trama theme [set|unset|reset|path|list]\n\n"
           "options:\n"
           "  -h, --help             Show this help.\n"
           "  -v, --version          Show the version.\n"
           "  --theme <file|preset>  Color theme (nord, light, file.conf...).\n"
           "  --size <WIDTHxHEIGHT>  Initial window size (by default, maximized).\n"
           "  --frames <N>           Close the window after N frames.\n"
           "  --capture <file.png>   Save the last frame.\n"
           "  --max-fps <N>          Limit the window to N frames per second (animations too).\n"
           "  --check                Only validate the document.\n"
           "  --screen               Whole screen; without a desktop, drawn with KMS/DRM (Ctrl+Q closes).\n"
           "  --                     What follows is a file, even if it starts with \"-\".\n\n"
           "theme:\n"
           "  Show or change your color theme; open windows update at once (trama theme --help).\n");
}

// Entero positivo al principio de `text`; `end` queda detrás. strtoul solo
// no basta: acepta espacios y signos ("-1" sería un número enorme).
static bool positive_integer(const char *text, unsigned long *value, const char **end) {
    if (!isdigit((unsigned char)*text)) return false;
    char *after = NULL;
    errno = 0;
    *value = strtoul(text, &after, 10);
    *end = after;
    return errno == 0 && *value > 0;
}

static bool parse_frames(const char *text, unsigned long *frames) {
    const char *end = NULL;
    return positive_integer(text, frames, &end) && !*end;
}

static bool parse_size(const char *text, int *width, int *height) {
    unsigned long w = 0, h = 0;
    const char *end = NULL;
    if (!positive_integer(text, &w, &end) || *end != 'x') return false;
    if (!positive_integer(end + 1, &h, &end) || *end) return false;
    if (w > MAX_WINDOW_SIZE || h > MAX_WINDOW_SIZE) return false;
    *width = (int)w;
    *height = (int)h;
    return true;
}

static bool parse_fps(const char *text, double *fps) {
    // Solo cifras y punto: strtod también acepta "inf", "nan" y hexadecimal.
    if (!*text || text[strspn(text, "0123456789.")]) return false;
    char *end = NULL;
    *fps = strtod(text, &end);
    return !*end && isfinite(*fps) && *fps > 0;
}

static bool takes_value(const char *option) {
    static const char *const names[] = { "--theme", "--size", "--frames", "--capture", "--max-fps" };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (strcmp(option, names[i]) == 0) return true;
    }
    return false;
}

// Guarda el valor de una opción de takes_value; si no vale, dice por qué.
static bool set_value(TramaDocumentRunOptions *options, const char *option, const char *value) {
    const char *expected = NULL;
    if (strcmp(option, "--theme") == 0) {
        options->theme_path = value;
        if (!*value) expected = "a preset or a file (for example nord)";
    } else if (strcmp(option, "--capture") == 0) {
        options->capture_path = value;
        if (!*value) expected = "a file (for example window.png)";
    } else if (strcmp(option, "--size") == 0) {
        if (!parse_size(value, &options->width, &options->height)) {
            expected = "WIDTHxHEIGHT (for example 1280x720)";
        }
    } else if (strcmp(option, "--frames") == 0) {
        if (!parse_frames(value, &options->max_frames)) expected = "a positive integer (for example 3)";
    } else if (!parse_fps(value, &options->max_fps)) {
        expected = "a positive number (for example 30)";
    }
    if (expected) fprintf(stderr, "❌ %s expects %s\n", option, expected);
    return !expected;
}

int main(int argc, char *argv[]) {
    if (argc > 1 && strcmp(argv[1], "theme") == 0) {
        return trama_theme_command("trama", argc, (const char **)argv);
    }

    TramaDocumentRunOptions options = { 0 };
    const char *file = NULL;
    bool only_files = false;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (only_files || arg[0] != '-') {
            if (file) {
                fprintf(stderr, "❌ Only one file can be opened: \"%s\" is extra\n", arg);
                return 1;
            }
            file = arg;
        } else if (strcmp(arg, "--") == 0) {
            only_files = true;
        } else if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            help();
            return 0;
        } else if (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0) {
            printf("trama %s\n", TRAMA_VERSION);
            return 0;
        } else if (strcmp(arg, "--check") == 0) {
            options.check_only = true;
        } else if (strcmp(arg, "--screen") == 0) {
            options.screen = true;
        } else if (takes_value(arg)) {
            if (i + 1 >= argc) {
                fprintf(stderr, "❌ %s needs a value\n", arg);
                return 1;
            }
            if (!set_value(&options, arg, argv[++i])) return 1;
        } else {
            fprintf(stderr, "❌ Unknown option: \"%s\" (see trama --help)\n", arg);
            return 1;
        }
    }
    if (!file) {
        fprintf(stderr, "❌ No file to open. Usage: trama FILE.trama [options] (see trama --help)\n");
        return 1;
    }
    return trama_document_run(file, &options);
}
