#ifndef TRAMA_LAYER_H
#define TRAMA_LAYER_H

// Una capa: otro programa que pinta con OpenGL en la ventana de Trama,
// debajo de la interfaz (un juego: Karakuri). Trama no sabe qué pinta.
//
// Con una capa, la interfaz va a una textura transparente que solo se vuelve
// a pintar cuando cambia, y cada frame se muestra: capa y encima interfaz.
// Quien la pone no enlaza Trama: usa set_layer de trama_host.h, así que esta
// cabecera no incluye nada de Trama. Los campos nuevos, siempre al final
// (`size` dice hasta dónde llega cada estructura).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Lo que cambia en cada frame. */
typedef struct {
    uint32_t size;               // sizeof(TramaLayerFrame) de Trama
    double   time;               // segundos, CLOCK_MONOTONIC
    double   dt;                 // segundos desde el frame anterior (0 en el primero)
    int      width, height;      // la ventana, en unidades lógicas (las de la interfaz)
    int      pixel_width, pixel_height;   // en píxeles reales
    int      mouse_x, mouse_y;   // en unidades lógicas
    bool     mouse_down;         // botón izquierdo
    bool     mouse_pressed;      // se pulsó en este frame
} TramaLayerFrame;

/** Una función de OpenGL por su nombre, o NULL. */
typedef void* (*TramaGlProc)(void* host, const char* name);

/** Manda un trozo de lo que hay que pintar (copia los bytes). */
typedef void (*TramaLayerSend)(void* host, const void* data, size_t length);

typedef struct {
    uint32_t size;               // sizeof(TramaLayer) de quien la pone
    void*    self;
    /** Con el contexto (OpenGL 3.3 core) activo. `proc` es NULL si la ventana
     *  se dibuja con la CPU: entonces no se llama a draw. false (con el
     *  motivo en `error`): la ventana no se abre. */
    bool (*open)(void* self, TramaGlProc proc, void* host, char* error, size_t error_size);
    /** Tras leer la entrada y antes de construir la interfaz: aquí avanza. */
    void (*frame)(void* self, const TramaLayerFrame* frame);
    /** Pinta en el framebuffer activo (el de la ventana, sin borrar). El
     *  estado de OpenGL que toque lo recoge Trama. */
    void (*draw)(void* self, const TramaLayerFrame* frame);
    /** Una tecla (el nombre de SDL: "Left", "Space", "A"). Sin repeticiones. */
    void (*key)(void* self, const char* name, bool down);
    /** Con el contexto todavía activo, si open fue bien. */
    void (*close)(void* self);
    /** Opcional. La interfaz se enseña en otro sitio (una página del navegador):
     *  en vez de open, draw y close, tras frame se llama a esta, que manda lo
     *  que se pintaría a su otra mitad de allí. Trama no mira qué es. `all`:
     *  allí no hay nada de antes (imágenes incluidas). */
    void (*stream)(void* self, const TramaLayerFrame* frame, bool all, TramaLayerSend send, void* host);
} TramaLayer;

#endif
