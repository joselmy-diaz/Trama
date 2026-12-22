#ifndef TK_COMPONENTS_H
#define TK_COMPONENTS_H

// Documentos .trama dentro de los programas:
//
//   trama.window("app.trama");                     // el programa abre una página
//   var page = trama.load("pages/home.trama");     // una página como parte de la vista
//   var ui = trama.components("ui/cards.trama");   // {Card, Badge}: etiquetas
//   function App() { return <ui.Card title="Hi">{page}</ui.Card>; }
//
// En esas páginas, bind, onClick y las etiquetas que no definen (<Clock/>,
// <ui.Card>) son variables, funciones y componentes del programa.
//
// `source` es la ruta de un .trama (relativa al script) o el marcado mismo
// (si empieza por '<').

#include <stdbool.h>
#include <stddef.h>
#include "DataCore.h"
#include "markup.h"

struct VM;

/** Un nodo del marcado como objeto de Trama (los textos, strings). Con
 *  `vm`, una etiqueta con mayúscula que quedó sin expandir es una función
 *  componente del programa (global). KV_NULL con `error` si falla. */
KValue tk_markup_value(struct VM* vm, const MarkupNode* node, char* error, size_t error_size);

/** trama.load: la página con sus <component> e <import> ya expandidos; su
 *  <ui> pasa a ser un <column> (se usa dentro de otra vista) y su <context>
 *  se quita (el estado es del programa: bind y onClick nombran variables y
 *  funciones suyas). Con `values` (un objeto), {nombre} en sus textos y
 *  atributos es su valor, como las props de un componente. KV_NULL con `error` (y *line) si no se puede leer. */
KValue tk_load(struct VM* vm, KValue source, KValue values, const char* script_path,
               char* error, size_t error_size, unsigned* line);

/** trama.window("app.trama") y trama.screen: la página como vista, un
 *  objeto llamable que la vuelve a cargar (tk_load) en cada reconstrucción.
 *  KV_NULL con `error` si no se puede leer. */
KValue tk_page_view(KValue source, KValue values, const char* script_path, char* error, size_t error_size);

/** trama.components: un objeto {Nombre: componente} con las <component> del
 *  documento (y de sus <import>), que se usan como etiquetas en el código. */
KValue tk_components(struct VM* vm, KValue source, const char* script_path,
                     char* error, size_t error_size, unsigned* line);

#endif
