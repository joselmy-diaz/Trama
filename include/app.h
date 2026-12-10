#ifndef TRAMA_APP_H
#define TRAMA_APP_H

#include "page.h"

#include <stdbool.h>

typedef struct {
    bool size_provided;
    int width;
    int height;
} TramaWindowOptions;

int trama_app_run(
    TramaPage *page,
    const TramaWindowOptions *window_options,
    const char *font_path
);

#endif
