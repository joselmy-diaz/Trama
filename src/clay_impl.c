#define CLAY_IMPLEMENTATION
// Trama no usa la vista de depuración de Clay: parche en libs/clay/clay.h
// (dos #ifndef alrededor de Clay__RenderDebugView), ver README.md.
#define CLAY_DISABLE_DEBUG_VIEW
#include "clay.h"

#include "ui_internal.h"

// Cierra el elemento abierto. Por donde es UiFree puede quedar más pequeño que lo que
// tiene dentro (min-w-0, min-h-0): Clay solo sabe subir ese mínimo.
void ui_close_element(UiFree width, UiFree height) {
    Clay_LayoutElement *element = Clay__GetOpenLayoutElement();
    Clay_Padding padding = element->config.layout.padding;
    Clay__CloseElement();
    if (width) element->minDimensions.width = (float)(padding.left + padding.right);
    if (height) element->minDimensions.height = (float)(padding.top + padding.bottom);
    if (width == UI_FREE_ALL) element->dimensions.width = element->minDimensions.width;
    if (height == UI_FREE_ALL) element->dimensions.height = element->minDimensions.height;
}
