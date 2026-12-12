#ifndef TRAMA_PAGE_H
#define TRAMA_PAGE_H

#include "actions.h"
#include "layout_bytecode.h"
#include "trama_document.h"

#define TRAMA_PAGE_PATH_LENGTH 4096

typedef struct TramaPageImage TramaPageImage;
typedef struct TramaPageView TramaPageView;
typedef struct TramaPage TramaPage;

struct TramaPage {
    char *source;
    MarkupDocument document;
    TramaContext context;
    TramaScope scope;   // usar trama_page_scope(): la página se copia al cargarse
    TramaBytecode program;
    TramaPageImage *images;
    TramaPageView *views;
    TramaPage *parent_page;
    TramaPage *cache_next;
    unsigned depth;
    // Los eventos y los bind los resuelve el anfitrión (p. ej. un script), no
    // el lenguaje de acciones de <context>: no se validan como acciones.
    bool host_events;
    char path[TRAMA_PAGE_PATH_LENGTH];
};

struct TramaPageView {
    char id[MARKUP_MAX_NAME_LENGTH];
    TramaPage *pages;
    TramaPage *active_page;
    TramaPageView *next;
};

struct TramaMediaLoader;
// Cómo se cargan los <image> y <video> de las páginas que se carguen desde
// ahora. NULL = el de serie (ThorVG y FFmpeg, media.h).
void trama_page_set_media_loader(const struct TramaMediaLoader *loader);

bool trama_page_load(
    TramaPage *page,
    const char *path,
    char *error,
    size_t error_size
);
// Prepara un documento ya parseado y validado (page->document) para mostrarse:
// vistas <outlet>, imágenes, estilos, contexto y bytecode. page->path es la
// ruta base para las rutas relativas. La usan trama_page_load y los lenguajes
// que construyen el documento desde código (markup_builder.h).
bool trama_page_prepare(TramaPage *page, char *error, size_t error_size);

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
// Interfaces del documento para ui.c (valores y eventos sobre page->context).
TramaScope *trama_page_scope(TramaPage *page);
void trama_page_destroy(TramaPage *page);
// La página como origen del documento de la ventana: procesa `navigate` y
// `render` después de cada frame. `page` debe vivir mientras se use `source`.
void trama_page_document_source(TramaPage *page, TramaDocumentSource *source);

#endif
