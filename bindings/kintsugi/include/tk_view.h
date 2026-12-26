#ifndef TK_VIEW_H
#define TK_VIEW_H

// Vista de un script: el TramaDocumentSource que muestra la ventana.
//
// La vista puede ser un objeto de Trama (fijo) o una función componente que
// devuelve uno. Con una función, la vista está atenta al estado del script:
// cuando cambia una variable global (en un evento, en un bind de <input> o en
// un observador) la función se vuelve a llamar y el documento se reconstruye.

#include <stdbool.h>
#include <stddef.h>
#include "DataCore.h"
#include "trama_document.h"

struct VM;
typedef struct TkView TkView;

/** Construye la vista y su primer documento. NULL con `error` si falla.
 *  onroute (función o null): se llama con la ruta (tk_route.h) antes de ese
 *  primer documento y cada vez que cambia. */
TkView* tk_view_new(struct VM* vm, KValue view, KValue onroute, const char* base_path, char* error, size_t error_size);
void    tk_view_destroy(TkView* view);
void    tk_view_source(TkView* view, TramaDocumentSource* source);
/** Menú del clic derecho de la ventana (lista u función que la devuelve; null: ninguno).
 *  Una etiqueta con menu={...} bajo el ratón lo reemplaza. */
void    tk_view_set_menu(TkView* view, KValue menu);

#endif
