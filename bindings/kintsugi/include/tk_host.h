#ifndef TK_HOST_H
#define TK_HOST_H

#include "trama_host.h"

/** La capa que puso set_layer para esta ventana (o NULL); la olvida. */
const TramaLayer* tk_host_take_layer(void);

#endif
