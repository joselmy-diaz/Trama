#ifndef TRAMA_HOST_H
#define TRAMA_HOST_H

// Llamadas clave entre un programa anfitrión (kintsugictl) y una
// implementación de Trama cargada como biblioteca (libtrama.so u otra).
//
// El anfitrión no enlaza Trama: abre la biblioteca con dlopen, busca
// TRAMA_HOST_ENTRY y usa la tabla que devuelve. Cualquier biblioteca que
// exporte esa función con esta tabla puede reemplazar a Trama (una versión
// sin video, otra más nueva, una de pruebas...).
//
// Reglas de compatibilidad:
// - api_version cambia solo si una llamada existente cambia de forma
//   incompatible: el anfitrión rechaza una tabla con otra api_version.
// - Las llamadas nuevas se añaden AL FINAL; `size` dice hasta dónde llega la
//   tabla, así que un anfitrión nuevo con una Trama vieja sabe qué falta
//   (TRAMA_HOST_HAS).
// - Las opciones llevan también su `size`, por la misma razón.
// - Ninguna llamada se guarda punteros del anfitrión después de volver, menos
//   set_layer (hasta que se cierra la ventana o se quita la capa).

#include "trama_layer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TRAMA_HOST_API_VERSION 1
#define TRAMA_HOST_ENTRY "trama_host_api"

/** Opciones para abrir un documento .trama. */
typedef struct {
    uint32_t      size;          // sizeof(TramaHostOpenOptions) del anfitrión
    const char*   theme;         // preset o archivo; NULL: el del usuario
    bool          check_only;    // solo validar
    int           width, height; // 0: maximizada
    unsigned long max_frames;    // 0: hasta cerrar la ventana
    const char*   capture_path;  // NULL: sin captura
    bool          screen;        // pantalla completa (KMS/DRM sin escritorio)
    double        max_fps;       // límite de fotogramas por segundo; 0: sin límite
} TramaHostOpenOptions;

typedef struct TramaHostApi {
    uint32_t    api_version;     // TRAMA_HOST_API_VERSION con la que se compiló
    uint32_t    size;            // sizeof(TramaHostApi) con el que se compiló
    const char* name;            // "trama", "trama-lite"...
    const char* version;         // versión de esta Trama ("1.0.0")
    const char* features;        // separadas por comas: "window,screen,video,svg"

    /** Abre (o valida) un documento .trama. 0 si fue bien; si no, el error
     *  ya está en stderr y devuelve 1. */
    int (*open_file)(const char* path, const TramaHostOpenOptions* options);

    /** `trama theme ...` (kintsugictl ya no lo llama): argv[1] es "theme". Devuelve el código de salida. */
    int (*theme_command)(int argc, const char* argv[]);

    /** La siguiente ventana que abra este hilo (trama.window, trama.screen)
     *  lleva `layer` debajo de la interfaz; NULL la quita si no se usó.
     *  false si esta Trama no conoce ese tamaño de TramaLayer. */
    bool (*set_layer)(const TramaLayer* layer);
} TramaHostApi;

typedef const TramaHostApi* (*TramaHostEntry)(void);

/** true si la tabla `api` llega hasta el campo `field` (llamadas añadidas después). */
#define TRAMA_HOST_HAS(api, field) \
    ((api)->size >= offsetof(TramaHostApi, field) + sizeof((api)->field) && (api)->field != NULL)

#endif
