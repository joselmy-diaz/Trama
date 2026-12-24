// El marcado de Trama (.trama): parsear y validar. Llega de archivos que
// cualquiera puede compartir y de TramaWeb.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "markup.h"

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    MarkupDocument doc;
    memset(&doc, 0, sizeof doc);
    if (markup_parse(&doc, (const char*)data, size)) markup_validate(&doc);
    markup_free(&doc);
    return 0;
}
