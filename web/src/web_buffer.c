#include "web_buffer.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void web_buffer_free(WebBuffer *buffer) {
    free(buffer->data);
    *buffer = (WebBuffer){ 0 };
}

static bool reserve(WebBuffer *buffer, size_t extra) {
    if (buffer->failed) {
        return false;
    }
    if (extra > (size_t)-1 - buffer->length - 1) {
        buffer->failed = true;
        return false;
    }
    size_t needed = buffer->length + extra + 1;
    if (needed <= buffer->capacity) {
        return true;
    }
    size_t capacity = buffer->capacity ? buffer->capacity : 1024;
    while (capacity < needed) {
        capacity *= 2;
    }
    char *grown = realloc(buffer->data, capacity);
    if (!grown) {
        buffer->failed = true;
        return false;
    }
    buffer->data = grown;
    buffer->capacity = capacity;
    return true;
}

void web_buffer_append(WebBuffer *buffer, const char *data, size_t length) {
    if (!reserve(buffer, length)) {
        return;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
}

void web_buffer_puts(WebBuffer *buffer, const char *text) {
    web_buffer_append(buffer, text, strlen(text));
}

void web_buffer_printf(WebBuffer *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length >= 0 && reserve(buffer, (size_t)length)) {
        vsnprintf(buffer->data + buffer->length, (size_t)length + 1, format, arguments);
        buffer->length += (size_t)length;
    } else if (length < 0) {
        buffer->failed = true;
    }
    va_end(arguments);
}

void web_buffer_escape_html(WebBuffer *buffer, const char *text) {
    const char *start = text;
    for (const char *cursor = text; *cursor; cursor++) {
        const char *replacement = NULL;
        switch (*cursor) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '"': replacement = "&quot;"; break;
            case '\'': replacement = "&#39;"; break;
            default: break;
        }
        if (replacement) {
            web_buffer_append(buffer, start, (size_t)(cursor - start));
            web_buffer_puts(buffer, replacement);
            start = cursor + 1;
        }
    }
    web_buffer_puts(buffer, start);
}

void web_buffer_escape_url_path(WebBuffer *buffer, const char *text) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *cursor = (const unsigned char *)text; *cursor; cursor++) {
        unsigned char c = *cursor;
        bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
        if (safe) {
            web_buffer_append(buffer, (const char *)cursor, 1);
        } else {
            char encoded[3] = { '%', hex[c >> 4], hex[c & 15] };
            web_buffer_append(buffer, encoded, 3);
        }
    }
}
