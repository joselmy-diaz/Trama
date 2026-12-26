#ifndef TK_HOST_H
#define TK_HOST_H

#include "trama_layer.h"

/** La capa que puso trama_set_layer para esta ventana (o NULL); la olvida. */
const TramaLayer* tk_host_take_layer(void);

/** Lo que vm.run pide para la ventana del programa que lanza (sin pantalla, una
 *  captura): KINTSUGI_RUN_WINDOW y KINTSUGI_RUN_CAPTURE pasan a ser las
 *  variables de Trama, una vez. */
void tk_host_run_environment(void);

#endif
