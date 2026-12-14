# Trama en los scripts de Kintsugi

El plugin `trama` (`plugins/libtrama.so`) convierte a Trama en la forma de
diseñar interfaces desde un script `.pt`. El marcado se escribe dentro del
código, como una expresión más.

Ejemplos:
- [`ejemplos/interfaces/tablero.pt`](../../../../ejemplos/interfaces/tablero.pt):
  tablero de tareas con barra lateral, tarjetas, filtros y formulario
  (`kintsugiCli ejemplos/interfaces/tablero.pt`).
- [`ejemplos/interfaces/tareas.pt`](../../../../ejemplos/interfaces/tareas.pt): lista de tareas mínima.

![Tablero de tareas](../../../../ejemplos/interfaces/tablero.png)

## Marcado

```js
var saludo = <text size="24" color="accent">Hola, {nombre}!</text>;
```

- Una etiqueta empieza con `<` y una letra donde puede empezar una expresión
  (`a < b` sigue siendo una comparación).
- Los atributos son texto (`size="24"`) o código (`gap={espacio * 2}`). Un
  atributo sin valor vale `true` (`<text selectable>`).
- Dentro del contenido, `{expresión}` inserta un valor: texto, número, otro
  objeto de Trama, un arreglo de ellos o `null` (no genera nada).
  `{/* comentario */}` tampoco genera nada.
- El texto sigue las reglas de JSX: los saltos de línea y la sangría se
  juntan en un espacio, y las líneas vacías se descartan.
- `<!-- comentario -->` se ignora.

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
// componentes.pt
function Tarjeta({titulo, children}) {
    return <column padding="12">
        <text size="18">{titulo}</text>
        {children}
    </column>;
}

// app.pt
!# import "./componentes.pt" in ui
function App() {
    return <ui.Tarjeta titulo="Hola"><text>dentro</text></ui.Tarjeta>;
}
```

Dentro del módulo, sus componentes se usan sin prefijo (`<Tarjeta/>`) y no
chocan con los del programa. Con `!# include` quedan globales. Si el archivo
tiene `!# export`, solo se pueden usar los componentes que exporta
(`<ui.Interno/>` es un error al compilar).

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

Eventos: `onclick={funcion}`, `onclick="nombreDeFuncion"` o una flecha que
recuerda los valores del componente: `onclick={() => global.borrar(indice)}`,
`onclick={() => { filtro = valor; }}` (un closure: ver
[docs/lenguaje.md](../../../../docs/lenguaje.md)). La función recibe
`{evento: "onclick", id: "..."}`, que puede ignorar.

`bind={variable}` enlaza con una **variable global**: `<text bind={x}/>` la
muestra y `<input bind={x}/>` la cambia (si era un número y se escribe un
número, sigue siendo un número). Aquí las llaves pasan la variable, no su
valor, así que solo admiten un nombre (`bind={a + 1}` es un error al
compilar). La forma antigua `bind="x"` se sigue aceptando; en los documentos
`.trama` es la única.

`trama.watch("variable", funcion)` llama a `funcion(nuevo, anterior)` cuando la
variable cambia. Los observadores se comprueban en cada frame, así que solo
se ejecutan mientras hay una ventana abierta.

Opciones de `trama.window`: `titulo`, `ancho`, `alto`, `tema` (ruta a un
archivo de tema de Trama), `frames` (cierra después de N frames; útil en
pruebas con `SDL_VIDEODRIVER=dummy`) y `captura` (guarda el último frame en
un PNG). Si el script no las indica, `TRAMA_FRAMES` y `TRAMA_CAPTURE` del
entorno hacen lo mismo:

```sh
SDL_VIDEODRIVER=dummy TRAMA_FRAMES=3 TRAMA_CAPTURE=tablero.png kintsugiCli ejemplos/interfaces/tablero.pt
```

Las rutas relativas (`<image src="...">`, `<outlet src="...">`) se resuelven
desde la carpeta del script.

### Sin escritorio: `trama.screen`

`trama.screen(vista, opciones)` hace lo mismo que `trama.window`, pero a
pantalla completa. Si no hay escritorio (ni `DISPLAY` ni `WAYLAND_DISPLAY`),
dibuja directo en la tarjeta gráfica con **KMS/DRM**, sin X ni Wayland: la
misma interfaz, con ratón y teclado, desde una consola de texto (Ctrl+Alt+F3),
en un kiosco o en un instalador.

```js
function App() { return <ui padding="24"><text size="32">Instalando…</text></ui>; }
trama.screen(App, {title: "Instalador"});   // Ctrl+Q la cierra
```

- Opciones: `title`, `theme` (un preset como `"nord"` o un archivo; el tema
  del usuario, `kintsugiCli theme`, manda sobre él), `frames`, `capture` y `driver` (`"auto"` por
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
    cerrarla), salvo con `frames`;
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
`kit/Trama/tests/pointer_test.c` (`TramaPointerTests`).

## Otras funciones

| Función | Devuelve |
|---|---|
| `trama.markup(vista)` | El documento como texto `.trama` (útil para depurar y en pruebas). |
| `trama.check(vista)` | `true` si es un documento válido; si no, `false` y el motivo en stderr. |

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
| `tk_view` | `TramaDocumentSource` reactivo (reconstruye al cambiar `VM.state_version`). |
| `trama_plugin.c` | Las funciones `kfn_trama_*` del plugin. |

La ventana (`trama_app_run`) solo conoce `TramaDocumentSource`, así que el
ejecutable `Trama` (archivos `.trama`) y los scripts comparten el mismo bucle.

Pruebas (en `tests/trama-scripts` de la raíz, porque usan la VM): `TramaScriptView` (clics y
escritura simulados sobre una vista reactiva), `TramaScripts` (scripts `.pt`
comparados con su `.esperado`), `TramaEjemplos` (abre los ejemplos sin
pantalla) y `TramaDocumento` (un `.trama` sin la VM).
