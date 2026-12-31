#ifndef TRAMA_WINDOW_H
#define TRAMA_WINDOW_H

// Abrir una ventana de Trama desde otro plugin de Kintsugi, con algo suyo
// pintado debajo de la interfaz (Karakuri). Quien la abre no enlaza Trama:
//
//   TramaOpenWindow open = (TramaOpenWindow)plugin_autoload_symbol("trama", TRAMA_OPEN_WINDOW_SYMBOL);
//   return open ? open(ctx, view, options, &LAYER, "karakuri.window") : KV_FALSE;

#include "trama_layer.h"
#include "kintsugi_sdk.h"

/** Lo que hace trama.window(view, options), con `layer` debajo: vuelve al
 *  cerrarse la ventana, con true si fue bien. `view` null: sin interfaz. En
 *  `options` puede haber también las de quien la abre, y `screen: true` ocupa
 *  la pantalla entera, como trama.screen. `name` es la función
 *  del script que la pidió: sus errores salen con ese nombre. */
typedef KValue (*TramaOpenWindow)(KContext* ctx, KValue view, KValue options, const TramaLayer* layer, const char* name);
#define TRAMA_OPEN_WINDOW_SYMBOL "trama_open_window"

#endif
