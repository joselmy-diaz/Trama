#ifndef TK_REMOTE_H
#define TK_REMOTE_H

// La vista de un script como HTML en otro sitio (una página del navegador:
// KintsugiWed, screen/). En vez de pintar, manda el documento por el socket de
// TRAMA_REMOTE_FD; quien lo recibe lo dibuja con sus propios botones y campos
// y devuelve los eventos. Se pide con TRAMA_REMOTE_HTML=1. De una
// capa (un juego) va lo que ella manda (stream, trama_layer.h); si no sabe, va por
// backend_remote.c.
//
// Mensajes, como los de backend_remote.c (longitud, tipo y datos). J y E, JSON:
//   salen:   T título     empieza a verse una ventana: una nueva, o la de antes
//                         al cerrarse la que se abrió encima (y llega entera otra vez)
//            J {rev, seen, menu, nested, layer, doc, values, points, files, theme}
//              Un elemento: {t: etiqueta, a: [nombre, valor...], c: [hijos]}; un
//              hijo puede ser un texto. doc y theme, solo si cambian. seen: el
//              último evento atendido. No sale otro hasta que llega A.
//              rev no se repite en el programa. nested: se abrió encima de otra.
//              layer: debajo de la interfaz hay una capa.
//            L bytes    de la capa, para su otra mitad
//            l          fin de un fotograma de la capa: se contesta con l al pintarlo
//            O {seq, items: [{label, disabled} | {separator: true}]}   el menú que
//              pidió ese evento; siempre se contesta, aunque no haya ninguno
//            I longitud nombre bytes    una imagen del documento (sin bytes: no está)
//            R id                       repetir sus animaciones (trama.replay)
//            m número tamaño mono texto   ¿cuánto mide? (trama.measure)
//   entran:  A   Q (cerrar esta ventana)   S ancho alto escala   I nombre   m número ancho×1000 alto×1000
//            l   K M D U (tecla y ratón, para la capa: como en backend_remote.c)
//            E {name, rev, seq, nodes: [número del elemento en doc], value}

#include <stdbool.h>
#include <stddef.h>
#include "app.h"
#include "tk_view.h"

/** ¿Se puede enseñar esta capa (o ninguna: NULL) en otro sitio? */
bool tk_remote_shows(const TramaLayer* layer);
/** ¿Hay que mandar la vista en vez de abrir una ventana? */
bool tk_remote_wanted(void);
/** Como trama_app_run: vuelve al cerrarse. 0 si todo fue bien. */
int  tk_remote_run(struct VM* vm, TkView* view, const TramaWindowOptions* options);
/** Mientras corre una ventana de píxeles (backend_remote.c usa el mismo socket),
 *  la vista de debajo se aparta. leave da lo que hay que devolver a back. */
void* tk_remote_leave(void);
void  tk_remote_back(void* view);
/** trama.replay. false si no hay una vista remota: lo hace la ventana. */
bool tk_remote_replay(const char* id);
/** trama.measure: lo que mide en la página. false si no hay o no contesta. */
bool tk_remote_measure(const char* text, int size, bool mono, float* width, float* height);

#endif
