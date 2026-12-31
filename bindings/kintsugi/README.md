# Trama en los scripts de Kintsugi

Las rutas `docs/` de esta página son de Kintsugi.

El plugin `trama` (`plugins/libtrama.so`) convierte a Trama en la forma de
diseñar interfaces desde un script `.pz`. El marcado se escribe dentro del
código, como una expresión más.

Ejemplos:
- `examples/interfaces/board.pz`:
  tablero de tareas con barra lateral, tarjetas, filtros y formulario
  (`kintsugictl examples/interfaces/board.pz`).
- `examples/interfaces/tasks.pz`: lista de tareas mínima.

## Marcado

```js
var saludo = <text size="24" color="accent">Hola, {nombre}!</text>;
```

- Una etiqueta empieza con `<` y una letra donde puede empezar una expresión
  (`a < b` sigue siendo una comparación).
- Los atributos son texto (`size="24"`) o código (`gap={espacio * 2}`). Un
  atributo sin valor vale `true` (`<text selectable>`).
- Dentro del contenido, `{expresión}` inserta un valor: texto, número, otro
  objeto de Trama o un arreglo de ellos. `null`, `true` y `false` no generan
  nada, como en React: `{done && <text>✓</text>}`, `{error || <Ok/>}`
  (`&&` y `||` dan uno de los operandos).
- El texto suelto en un contenedor (`<column>Total: {n}</column>`) va dentro
  de un `<text>`, como si se hubiera escrito. `<text>` y `<button>` solo
  llevan texto: los estilos van en ellos, no en un `<text>` de dentro.
- Un objeto o una función como hijo es un error que dice qué escribir
  (`{task.title}`, `<F/>`). Los errores del documento dicen dónde se
  escribió el elemento que falla (`app.pz:12 (in Card): ...`): cada objeto de
  Trama guarda ese sitio en su campo `at`.
  `{/* comentario */}` tampoco genera nada.
- El texto sigue las reglas de JSX: los saltos de línea y la sangría se
  juntan en un espacio, y las líneas vacías se descartan.
- `<!-- comentario -->` se ignora, y entre los atributos de una etiqueta
  `/* comentario */` y `// comentario` (como en JSX). Los `.trama` aceptan
  los mismos.

Cada elemento se compila a `trama.element(etiqueta, {atributos}, [hijos])`
y devuelve un **objeto de Trama**: un objeto normal del lenguaje que se puede
guardar en variables, pasar a funciones o devolver.

## Componentes y objetos como etiquetas

Una etiqueta que empieza con mayúscula (o lleva un punto, `<ui.Boton/>`) es
una variable:

- **Función componente**: como en React, el primer argumento es `props`, un
  objeto con los atributos de la etiqueta y `props.children`, que siempre es
  un arreglo (vacío si no hay hijos). Un atributo que no se puso vale `null`.

  ```js
  function Tarjeta(props) {
      return <column padding="12">
          <text size="18">{props.titulo}</text>
          {props.children}
      </column>;
  }
  <Tarjeta titulo="Hoy"><text>Sin pendientes</text></Tarjeta>
  ```

  `props` se puede desestructurar en los parámetros, con valores por defecto
  literales (texto, número, `true`/`false` o `[]`) que se usan si el atributo
  falta o vale `null`:

  ```js
  function Tarjeta({titulo = "Sin título", tam = 18, children}) {
      return <column>
          <text size={tam}>{titulo}</text>
          {children}
      </column>;
  }
  ```

  La vista raíz (`trama.window(App)`) también recibe `props`: `{children: []}`.

- **Objeto de Trama**: se usa como una etiqueta más. Los atributos que se le
  pongan reemplazan a los suyos y los hijos se agregan al final.

  ```js
  var Pie = <text color="muted">Hecho con Kintsugi</text>;
  <Pie color="accent"/>
  ```

Para listas, `lista.map(t => <text>{t}</text>)` (o
`trama.each(lista, componente)`, que llama a `componente(item, indice)` por
cada elemento). También se puede armar el arreglo con un bucle:

```js
var filas = [];
for (t in tareas) { filas = filas + [<text>{t}</text>]; }
return <column>{filas}</column>;
```

### Componentes en otros archivos

Los componentes pueden vivir en su propio archivo e importarse como módulo;
se usan como etiqueta con el nombre del módulo delante:

```js
// componentes.pz
function Tarjeta({titulo, children}) {
    return <column padding="12">
        <text size="18">{titulo}</text>
        {children}
    </column>;
}

// app.pz
!# import "./componentes.pz" in ui
function App() {
    return <ui.Tarjeta titulo="Hola"><text>dentro</text></ui.Tarjeta>;
}
```

Dentro del módulo, sus componentes se usan sin prefijo (`<Tarjeta/>`) y no
chocan con los del programa. Con `!# include` quedan globales. Si el archivo
tiene `!# export`, solo se pueden usar los componentes que exporta
(`<ui.Interno/>` es un error al compilar).

### Un programa que ejecuta archivos `.trama`

La interfaz puede estar en archivos `.trama` y el programa poner el estado y
lo que hace:

```js
// app.pz
!# import "trama"
var ui = trama.components("parts/ui.trama");   // {Card, Badge, ...}
var user = "Ana";
var page = "home";
function save() { ... }
function Page() { return trama.load("pages/" + page + ".trama", {count: 3}); }
trama.window("app.trama");
```

```xml
<!-- app.trama -->
<ui p-4 gap-2>
  <ui.Card title="Hola"><text bind="user"/></ui.Card>
  <button onClick="save">Save</button>
  <Page/>
</ui>
```

- `trama.window(ruta, opciones)` y `trama.screen(ruta, opciones)` abren la
  página. En ella `bind` y `onClick` nombran variables y funciones del
  programa, una etiqueta con mayúscula que la página no define (`<Page/>`)
  es una función suya y `<ui.Card>` un campo de una global suya (las piezas
  de `trama.components`). Se vuelve a leer cada vez que cambia una global,
  así que lo que dan esas funciones va al día. Su `<context>` no se usa (el
  estado es del programa). La opción `values` cambia `{nombre}`.

- `trama.components(fuente)` da `{Nombre: componente}` con las definiciones
  del archivo. Se usan en el código (`<ui.Card/>`) y en las páginas que abre
  el programa (`<ui.Card>`). Al usarlo: `{prop}` dentro de un texto es
  su texto y como valor entero es el valor tal cual (una función, un número,
  otro elemento); `<slot/>` son los hijos; los atributos que no son props
  pasan a la raíz (también las utilidades); otra etiqueta con mayúscula es
  otro componente del archivo o una función del programa.
- `trama.load(fuente, valores)` carga una página como parte de la vista
  (así cada página va en su archivo). Su `<ui>` pasa a `<column>` (sin `onresize`) y su `<context>` no
  se usa: el estado es del programa, así que `bind="user"` y
  `onClick="save"` nombran variables y funciones suyas, como con
  `trama.window`.
  `valores` cambia `{nombre}` como las props de un componente. Con varios
  nodos arriba da un arreglo.
- `fuente` es una ruta relativa al script o el marcado mismo (si empieza por
  `<`). Si falla, `{error, line}`.
- Un programa que llama a `trama.load`, `trama.components` o
  `trama.window("...")` (con un texto) deja con nombre
  todas sus funciones (`piece_prescan`): la página las nombra sin que el
  código lo sepa.

`trama.watch("nombre", f)` vigila una variable global por su nombre: dentro
de un módulo importado sus variables tienen un nombre oculto, así que vigila
variables del programa principal o usa `include`.

## Estado y reactividad

`trama.window(vista, opciones)` abre una ventana y espera a que se cierre.

- Si `vista` es una **función**, la ventana está atenta al estado del script:
  cada vez que cambia una variable global (en un evento, en un `bind` o en un
  observador) la función se vuelve a llamar y el documento se reconstruye. El
  foco y el desplazamiento se conservan.
- Si `vista` es un objeto de Trama, el documento es fijo (los `bind` siguen
  mostrando el valor actual de su variable).

Eventos: `onClick={funcion}`, `onClick="nombreDeFuncion"` o una flecha que
recuerda los valores del componente: `onClick={() => global.borrar(indice)}`,
`onClick={() => { filtro = valor; }}` (un closure: ver
`docs/lenguaje.md`). La función recibe
`{event: "onClick", id: "..."}`, que puede ignorar.

Un manejador puede usar `await` (`await wait(1)`, `await open_file(...)`)
sin congelar la ventana: se llama con `vm_call_task`, que lo para en el
`await` y se lleva su parte de la pila; `tk_events_resume` (desde
`view_update`, fuera del layout) lo sigue cuando la espera termina, y la
vista se reconstruye si cambió el estado. Ejemplo:
`examples/interfaces/loading.pz`; prueba: `TramaExamples`.

`bind={variable}` enlaza con una **variable global**: `<text bind={x}/>` la
muestra y `<input bind={x}/>` la cambia (si era un número y se escribe un
número, sigue siendo un número). Aquí las llaves pasan la variable, no su
valor, así que solo admiten un nombre o un campo (`bind={a + 1}` es un error al
compilar), y tampoco una variable local o una prop: al dibujar ya no existe.
`bind={form.name}` escribe en el campo del objeto; si el objeto es
una local (`tasks.map(t => <input bind={t.title}/>)`), el compilador pasa
`{object, field}` y el foco sigue al objeto aunque la lista cambie
(`tk_values.h`). Si el programa rehace los objetos (`tasks = tasks.map(...)`),
el campo necesita un `id` propio (`id={t.key}`): con él, el foco va por el `id`. En un script, `bind="x"` también es un error al compilar (`bind
expects a variable or a field: bind={name} or bind={form.name}`); en los documentos `.trama` (y en las
páginas que abren `trama.window` y `trama.load`) es la única forma.

`trama.watch("variable", funcion)` llama a `funcion(nuevo, anterior)` cuando la
variable cambia. Los observadores se comprueban en cada frame, así que solo
se ejecutan mientras hay una ventana abierta.

Opciones de `trama.window`: `titulo`, `ancho`, `alto`, `tema` (ruta a un
archivo de tema de Trama), `frames` (cierra después de N frames; útil en
pruebas con `SDL_VIDEODRIVER=dummy`) y `captura` (guarda el último frame en
un PNG). Si el script no las indica, `TRAMA_FRAMES` y `TRAMA_CAPTURE` del
entorno hacen lo mismo:

```sh
SDL_VIDEODRIVER=dummy TRAMA_FRAMES=3 TRAMA_CAPTURE=board.png kintsugictl examples/interfaces/board.pz
```

Más opciones: `x` e `y` (dónde abrir la ventana en el escritorio) y
`onframe`, una función a la que se llama en cada frame, antes de construirlo,
con `{time, dt, frame, x, y, width, height, screen_x, screen_y, screen_width,
screen_height, focused}` (`focused`: si la ventana tiene el teclado). `x`/`y` es la posición de la ventana en el escritorio. En
Wayland una ventana no puede saberla (SDL da 0, 0): con `onframe` o `x`/`y`,
Trama abre la ventana con X11 (XWayland) si lo hay y no se eligió otro driver
(`SDL_VIDEODRIVER`); si no, avisa y sigue con Wayland. `time` es `CLOCK_MONOTONIC`, el
mismo reloj en todos los procesos (`now()`): varias ventanas pueden
animarse a la vez. Lo que cambie del estado se ve en ese mismo frame o el
siguiente. No uses `await` dentro de `onframe`. `font_mono` es la fuente
(TTF u OTF, desde la carpeta del script) de `font="mono"` en esa ventana, en
lugar de la del tema; `TRAMA_FONT_MONO` manda sobre ella.

**Eventos del ratón**: `onmousedown`, `onmouseup` y `onmousemove`, en `<ui>` y en
cualquier elemento, traen `{x, y, button, ctrl, shift, alt}`: el sitio en la
ventana y `button`, `"left"`, `"middle"` o `"right"` (`""` al mover sin ninguno).
Pulsar y soltar llegan solo con el izquierdo, salvo si el elemento tiene también
`onmousemove`: entonces con los tres, y `e.button` dice cuál.
`onmousemove` llega solo si el ratón cambió de sitio. Al arrastrar, mover y
soltar llegan a quien se pulsó aunque el ratón salga de él. `onwheel` trae `{dx,
dy, x, y, ctrl, shift, alt}`.

**Menú del clic derecho**: `menu` en `trama.window` (el de la ventana) o
`menu={...}` en cualquier etiqueta (el de lo que hay dentro). Es una lista
de `{label, onselect, enabled}`, con `"-"` para una línea, o una función
que la devuelve. La función se llama al abrir el menú con `{id}` (el de la
etiqueta), así las opciones dependen del estado de ese momento. Gana la
etiqueta más interior bajo el ratón; si no hay opciones, no se abre nada.
`onselect` recibe `{label, id}` y puede hacer `await`. Una opción mal
escrita se avisa con ❌ y ese menú no se abre.

**Widgets de escritorio**: `widget: true` o `widget: {anchor: "top right",
margin: 20}` (`anchor`: `top`, `bottom`, `left`, `right` o `center`,
combinadas). Por ahora solo en Hyprland 0.55 o posterior con su configuración
en Lua (`src/hyprland.c`): antes de abrir la ventana Trama añade por el socket de
Hyprland una regla para su clase (`hyprctl eval 'hl.window_rule({...})'`: flotante,
fija, sin borde, sombra, foco ni animación, con su tamaño y su posición, así nace
en su sitio). Cuando la ventana aparece (la busca por el PID en
`j/clients`), la hace flotante, le da su tamaño, la ancla en su monitor
(fuera de las barras) y la fija en todos los escritorios, con los
dispatchers `hl.dsp.window.*`. La regla lleva nombre (no se repite) y vive
hasta que se recarga Hyprland.
Probado contra un Hyprland falso; la posición final con 0.57, pendiente. En otro
escritorio avisa y abre una ventana normal. `class` fija la clase de la
ventana (`app_id`/`WM_CLASS`; con `widget`, `kintsugi-widget`; en una app
instalada, `kintsugi-NOMBRE`, que llega en `KINTSUGI_WINDOW_CLASS` y le da su icono). Ejemplo:
`examples/interfaces/system-widget.pz`. El plan para widgets de verdad
(layer-shell, fondo transparente): `docs/implementation/widgets-wayland.md`.

**Medir texto**: `trama.measure(texto, {size: 15, font: "mono"})` da
`{width, height}` de una línea con la ventana abierta (en `onframe` o en un
evento); sin ventana, `null`. Lo usa `examples/interfaces/terminal-tabs.pz` para
saber cuántas columnas caben.

**Mover un `<scroll>`**: `trama.scroll("id", "top")`, `"bottom"` o un número de
píxeles desde arriba. Vale tras el siguiente dibujo, así que cuenta lo que añada
el mismo evento, y también se puede pedir antes de abrir la ventana:

```js
function send() {
    messages.push(text);
    trama.scroll("chat", "bottom");
}
```

Da `false` y lo dice si los argumentos no valen; si no hay ningún `<scroll>` con ese
`id`, lo dice al dibujar. Para que siga siempre al final, sin llamar a nada,
`<scroll stick="bottom">`: no salta si la persona subió a leer.

**El ratón y el portapapeles**: `trama.mouse()` da `{x, y, down, shift}` (en la
ventana; `down`, el botón izquierdo; `shift`, la tecla) o `null` sin ventana: para
arrastrar, se mira en `onframe`. `trama.copy(texto)` lo pone en el portapapeles y da
`true` si pudo. Lo que pega el usuario llega en `onkey` (`e.paste`).

**Rutas**: qué se está viendo, como en un navegador. La vista decide con ellas:

```js
function App() {
    var note = trama.match("/notes/:id");          // {id: "3"}, o null si es otra
    return note != null ? <Note id={note.id}/> : <List/>;
}
trama.window(App, {route: "/notes", onroute: r => { load(r); }});
```

| Función | Hace |
|---|---|
| `trama.go(ruta, {query, replace})` | Va a `"/notes/3?tab=all"` o `["notes", 3]` (cada parte se codifica: vale cualquier nombre). `""`: el mismo sitio con otra `query`. `replace: true` no añade al historial. Da `true` si cambió |
| `trama.back()`, `trama.forward()` | Por el historial (200 rutas); `false` si no hay. También Alt+Izquierda, Alt+Derecha y los botones laterales del ratón |
| `trama.route()` | `{path, parts, query, text, back, forward}`; `text` es como se escribe en un enlace |
| `trama.match("/files/*")` | `{rest}`; con `:nombre`, `{nombre}`; `null` si la ruta es otra |

- `route`: por dónde empieza si no se da otra desde fuera: `kintsugictl 'app.pz#/notes/3'`,
  `kintsugictl run 'app#/notes/3'` o `KINTSUGI_ROUTE=/notes/3`.
- `onroute(r)`: antes del primer fotograma y en cada cambio. Puede llevar a otra (`trama.go(..., {replace: true})`).
- En la web (KintsugiWed) la ruta va tras `#` en la dirección: recargar, atrás y copiar el enlace funcionan.
- Una ruta viene de fuera: trátala como un dato cualquiera, que puede no existir.
- `src/tk_route.c` y `trama/src/routes.js` de KintsugiWed siguen las mismas reglas; las dos pasan
  `tests/scripts/language/routes.pz`.

**Ventana transparente**: `transparent: true` pide a SDL una ventana con alfa
y no pinta el fondo del tema (`TramaRenderer.transparent`): se ve el
escritorio donde la vista no pinta o pinta con opacidad (`<ui bg-canvas/60>`).
El desenfoque lo pone el compositor; con `widget`, la regla de Hyprland deja
de llevar `no_blur`. Ejemplo: `examples/interfaces/glass.pz`.

**Visor de fotogramas**: `fps: true` (o `TRAMA_FPS=1`, o **F3** en cualquier
ventana, también en un `.trama`) muestra arriba a la izquierda los fps, los
ms por frame, cuánto de eso trabajó (lo demás es esperar al vsync), el peor
frame y una barra por cada uno de los últimos 120 (verde: a tiempo para
60 Hz; amarilla: hasta 30 fps; roja: más lento; la parte clara es el
trabajo). Lo dibuja Trama en C (`frame_stats.c`, `render_frame_stats` en
`renderer_thorvg.c`): no cuesta nada al script, el texto cambia dos veces por
segundo y las barras son cuatro figuras.

`<canvas points={arr}/>` dibuja puntos: `arr` son grupos de 5 números
`x, y, radio, color 0xRRGGBB, opacidad 0..1` (posición dentro del lienzo, que
crece como un contenedor). Los números se pasan a C una vez por documento
(`tk_document_points`); los puntos del mismo color se dibujan como una sola
figura, así que conviene usar pocos niveles de opacidad. Ejemplo con
`onframe` y `math`: `examples/interfaces/particles.pz` (nubes de partículas
que comparten el escritorio entre ventanas a través del módulo `space.pz`
del demonio). `lines={arr}` dibuja líneas, debajo de los puntos, de la misma
manera: grupos de 7 números `x1, y1, x2, y2, grosor, color 0xRRGGBB, opacidad`.

Las rutas relativas (`<image src="...">`, `<outlet src="...">`) se resuelven
desde la carpeta del script.

### Sin escritorio: `trama.screen`

`trama.screen(vista, opciones)` hace lo mismo que `trama.window`, pero a
pantalla completa. Si no hay escritorio (ni `DISPLAY` ni `WAYLAND_DISPLAY`),
dibuja directo en la tarjeta gráfica con **KMS/DRM**, sin X ni Wayland: la
misma interfaz, con ratón y teclado, desde una consola de texto (Ctrl+Alt+F3),
en un kiosco o en un instalador.

```js
!# import "trama"
function App() { return <ui padding="24"><text size="32">Instalando…</text></ui>; }
trama.screen(App, {title: "Instalador"});   // Ctrl+Q la cierra
```

- Opciones: `title`, `theme` (un preset como `"nord"` o un archivo, `"theme.conf"`, relativo
  al programa; el tema del usuario, `kintsugictl theme`, manda sobre él), `frames`, `capture` y `driver` (`"auto"` por
  defecto; también `"kmsdrm"`, `"wayland"`, `"x11"`...). Con escritorio,
  `"auto"` abre la pantalla completa en el escritorio; `SDL_VIDEODRIVER`, si
  está, manda. `width` y `height` no se usan: ocupa toda la pantalla.
- Devuelve `true` si se mostró y `false` si no se pudo (con el motivo).
- `Ctrl+Q` la cierra: a pantalla completa no hay botón de cerrar.
- KMS/DRM necesita:
  - acceso a `/dev/dri/card*`: el grupo `video`, o una sesión en una consola
    de texto (elogind/systemd-logind lo da a la sesión activa);
  - leer el teclado y el ratón de `/dev/input/*`: el grupo `input` (o root).
    Si no se puede leer ningún teclado, no se abre (no habría forma de
    cerrarla), salvo con `frames` o con `keyboard: false`, para una pantalla
    que nadie toca y que cierra quien la abrió;
  - el controlador de la tarjeta cargado y ninguna otra sesión gráfica
    usando esa pantalla.
- Antes de que haya controlador gráfico (las primeras fases del arranque,
  sin `/dev/dri`) KMS/DRM no está disponible.

**El cursor con KMS/DRM.** Sin escritorio no hay nadie que convierta el
touchpad en un ratón: según el equipo, SDL lo entrega como pantalla táctil
o como ratón con posición absoluta, y el cursor saltaría a la posición del
dedo. Por eso Trama lleva su propio puntero (`app.c`) y dibuja el cursor
(una flecha; el de SDL queda oculto y nunca se mueve con warps):

- En un touchpad, el dedo mueve el cursor desde donde estaba, como en un
  escritorio; levantarlo y ponerlo en otro sitio no lo mueve. Si llega como
  ratón absoluto, el primer movimiento tras una pausa de 100 ms (o un salto
  grande tras una pausa corta) es un contacto nuevo y no se suma.
- Un toque corto (menos de 250 ms, casi sin moverse) es un clic; los botones
  físicos del touchpad también funcionan.
- Dos dedos desplazan el contenido.
- En una pantalla táctil de verdad, el toque va donde está el dedo. Algunos
  touchpads tienen un segundo nodo "... Mouse" que el kernel marca como
  directo: si el nombre dice mouse o touchpad, se trata como touchpad.
- Un ratón se mueve como siempre.

Variables de entorno: `TRAMA_POINTER_SPEED` (por defecto `1`: el ancho del
touchpad cruza la pantalla; `1.5` más rápido), `TRAMA_POINTER=relative|absolute`
(forzar el puntero propio o el de SDL), `TRAMA_TOUCH=absolute|relative`
(tratar el tacto como pantalla o como touchpad) y `TRAMA_INPUT_DEBUG=1` (escribe cada
evento de entrada en stderr, para ver qué manda un dispositivo). Prueba:
`tests/pointer_test.c` de Trama (`TramaPointerTests`).

## Otras funciones

| Función | Devuelve |
|---|---|
| `trama.markup(vista)` | El documento como texto `.trama` (útil para depurar y en pruebas). |
| `trama.check(vista)` | `true` si es un documento válido; si no, `false` y el motivo en stderr. |
| `trama.validate(vista)` | Lo mismo sin escribir nada: `{ok: true}` o `{ok: false, error}`; el error dice el archivo, la línea y el componente del elemento que falla. |
| `trama.components(fuente)` | Los `<component>` de un `.trama` (ruta o marcado) como etiquetas: `{Nombre: componente}`; si falla, `{error, line}`. |
| `trama.window("app.trama")` | Abre una página `.trama` que usa las variables, funciones y piezas del programa (ver arriba). |
| `trama.load(fuente, valores)` | Una página `.trama` como vista del programa (ver arriba); si falla, `{error, line}`. |
| `trama.parse(texto, ruta)` | Marcado `.trama` → objeto de Trama (sin `<ui>`, lo de dentro: uno o un arreglo), comprobado como un documento; si no vale, `{error, line}`. `ruta` (relativa al script) es la base de sus rutas relativas. |

## Diseño interno

Cada módulo cumple una interfaz pequeña de Trama (`trama_scope.h`,
`trama_document.h`) y nada más:

| Módulo | Responsabilidad |
|---|---|
| `tk_node` | El objeto de Trama como valor del lenguaje; `trama.element`. |
| `tk_document` | Objeto de Trama → documento validado (`markup_builder` + `trama_page_prepare`). |
| `tk_values` | `TramaValueStore` sobre las globales del script (`bind`). |
| `tk_events` | `TramaEventSink` que llama a funciones del script. |
| `tk_watch` | Observadores de variables. |
| `tk_components` | `trama.load` y `trama.components`: marcado → objetos de Trama, componentes llamables. |
| `tk_view` | `TramaDocumentSource` reactivo (reconstruye al cambiar `VM.state_version`). |
| `trama_plugin.c` | Las funciones `kfn_trama_*` del plugin. |

La ventana (`trama_app_run`) solo conoce `TramaDocumentSource`, así que el
ejecutable `Trama` (archivos `.trama`) y los scripts comparten el mismo bucle.

Pruebas (en `tests/scripts` de Trama, con el Kintsugi del SDK): `TramaLanguage`
(scripts comparados con su `.esperado`), `TramaForms` (formularios con el
teclado grabado), `TramaExamples` (abre los ejemplos sin pantalla) y
`TramaDocument` (un `.trama` con `kintsugictl`).

## Compilar el plugin

Se compila con el SDK de Kintsugi (`docs/vm/SDK.md` de Kintsugi): solo usa sus
cabeceras públicas (`kintsugi_sdk.h`). `trama.plugin`, que se instala junto a
`libtrama.so`, es lo que el compilador de Kintsugi sabe de Trama.
