#ifndef TRAMA_PAGE_H
#define TRAMA_PAGE_H

#include "actions.h"
#include "layout_bytecode.h"

#define TRAMA_PAGE_PATH_LENGTH 4096

typedef struct TramaPageImage TramaPageImage;
typedef struct TramaPageView TramaPageView;
typedef struct TramaPage TramaPage;

struct TramaPage {
    char *source;
    MarkupDocument document;
    TramaContext context;
    TramaBytecode program;
    TramaPageImage *images;
    TramaPageView *views;
    TramaPage *parent_page;
    TramaPage *cache_next;
    unsigned depth;
    char path[TRAMA_PAGE_PATH_LENGTH];
};

struct TramaPageView {
    char id[MARKUP_MAX_NAME_LENGTH];
    TramaPage *pages;
    TramaPage *active_page;
    TramaPageView *next;
};

bool trama_page_load(
    TramaPage *page,
    const char *path,
    char *error,
    size_t error_size
);
bool trama_page_load_relative(
    TramaPage *page,
    const char *path,
    char *error,
    size_t error_size
);
bool trama_page_process_view_requests(
    TramaPage *page,
    bool *changed,
    char *error,
    size_t error_size
);
bool trama_page_take_render_request(
    TramaPage *page,
    char *path,
    size_t path_size,
    bool *requested,
    char *error,
    size_t error_size
);
void trama_page_destroy(TramaPage *page);

#endif
