#ifndef TK_ERROR_H
#define TK_ERROR_H

// Errores del plugin trama con el sitio del programa que lo llamó
// ("❌ app.pz:12: trama.window: ..."), como LOG_ERROR en la VM (vm_log.h).
// Sin VM ejecutando (al pintar un cuadro, por ejemplo) sale sin sitio.

#include <stdio.h>
#include "vm_log.h"

#define TK_ERROR(fmt, ...) do { \
        char tk_sitio_[320]; \
        kvm_where_now(tk_sitio_, sizeof tk_sitio_); \
        fprintf(stderr, "❌ %s%s" fmt, tk_sitio_, tk_sitio_[0] ? " " : "", ##__VA_ARGS__); \
    } while (0)

#endif
