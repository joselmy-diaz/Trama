#ifndef TRAMA_WEB_BUFFER_H
#define TRAMA_WEB_BUFFER_H

// Texto que crece (respuestas HTTP, HTML generado). Si una reserva falla, el
// búfer queda marcado (`failed`) y las escrituras siguientes no hacen nada.

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} WebBuffer;

void web_buffer_free(WebBuffer *buffer);
void web_buffer_append(WebBuffer *buffer, const char *data, size_t length);
void web_buffer_puts(WebBuffer *buffer, const char *text);
void web_buffer_printf(WebBuffer *buffer, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
// Texto dentro de un elemento o de un atributo entre comillas dobles.
void web_buffer_escape_html(WebBuffer *buffer, const char *text);
// Componente de URL (rutas de archivos): todo lo que no sea seguro va en %XX.
void web_buffer_escape_url_path(WebBuffer *buffer, const char *text);

#endif
