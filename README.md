# Trama

![Trama](docs/preview.png)

Trama es el lenguaje de interfaces de Kintsugi. Usa una sintaxis inspirada en HTML, Lemon para analizarla, Clay para calcular layouts y [ThorVG](https://www.thorvg.org) para dibujar (formas, texto, SVG). Se usa de tres formas:

- **En los scripts `.pz`**, con el marcado escrito dentro del código y estado del script (ver [bindings/kintsugi/README.md](bindings/kintsugi/README.md)).
- **Documentos `.trama` sueltos**, que abre el programa [`trama`](#el-programa-trama) sin Kintsugi (`trama archivo.trama`), y también `kintsugictl` con las mismas opciones. Las acciones de los eventos (`set`, `inc`, `render`...) las ejecuta Trama.
- **En el navegador**, con la versión en JavaScript de KintsugiWed (`trama/`), que sirve `kintsugi-web`.

## Organización del código

El código se agrupa en capas, cada una compilada como una biblioteca de CMake, más el programa `trama` y el puente con Kintsugi:

| Capa | Objetivo | Archivos | Dependencias |
|------|----------|----------|--------------|
| Lenguaje | `trama_core` | `markup.c`, `markup_parser.c`, `actions.c`, `layout_bytecode.c`, `theme.c` | ninguna (solo libc) |
| Interfaz | `trama_ui` | `page.c`, `ui.c` y `ui_*.c`, `clay_impl.c`, `media.c`, `video.c` | `trama_core`, Clay, ThorVG, FFmpeg (opcional) |
| Aplicación | `trama_app` | `app.c`, `backend_sdl.c`, `audio_sdl.c`, `renderer_thorvg.c`, `box_glyphs.c`, `glyph_layer.c`, `png_writer.c` | `trama_ui`, SDL2 |
| Documentos | `trama_document` | `document_run.c`, `theme_command.c` | `trama_app` |
| Programa | `trama_cli` (binario `trama`) | `cli.c` | `trama_document` |
| Kintsugi | `trama_kintsugi`, plugin `trama` | `bindings/kintsugi/` | `trama_document`, VM |

- `src/markup.c` y `src/markup_parser.c`: lexer, árbol de nodos y parser Lemon (generado desde `parser/markup_parser.y`).
- `src/actions.c`: contexto de variables y lenguaje de acciones de los eventos.
- `src/layout_bytecode.c`: compila el árbol validado a instrucciones compactas para el layout.
- `src/theme.c`: carga y mantiene la personalización global de colores.
- `src/page.c`: carga, validación y cambio entre documentos `.trama`.
- `src/ui.c`: construir un fotograma (el programa de layout, elemento a elemento) y abrir, cerrar y vaciar la interfaz. El resto, por asuntos (qué comparten y quién lleva cada parte del estado, en `src/ui_internal.h`):
  - `ui_element.c`: tipo, estilo, tamaño y declaración de Clay de cada etiqueta; `<text>` y `<button>`. Los atributos los lee `ui_style.c`.
  - `ui_input.c`: `<input>` (también casilla y range) y `<textarea>`. `ui_field.c`: editar el que tiene el foco. `ui_wrap.c`: las líneas que parte un `<textarea>`.
  - `ui_text.c`: medir y emitir texto y el cursor con el ratón. `ui_text_selection.c`: seleccionarlo y copiarlo. `ui_colored.c`: texto con colores de la terminal.
  - `ui_events.c`: eventos, foco con el tabulador, modales, menú y cursor del ratón.
  - `ui_motion.c`: `hover:`, `focus:`..., transiciones, borde, transformaciones y sombra. `ui_layer.c`: `position`, `layout` y `clip`.
  - `ui_drag.c`: `drag`, `draggable` y `resize`. `ui_select.c`: `<selection>`. `ui_scroll.c`: los `<scroll>`, sus barras, `stick` y `trama_ui_scroll_to`.
  - `ui_frame.c`: la pila de elementos abiertos, sus claves y lo que se apunta para el renderer.
- `src/clay_impl.c`: única unidad que compila la implementación de Clay, y `ui_close_element` (cerrar un elemento con `min-w-0` o `min-h-0`).
- `src/app.c`: ciclo de eventos y coordinación de frames, sin depender del sistema de ventanas.
- `src/backend.h`, `src/backend_sdl.c`: el backend de ventanas (eventos, tamaño, presentar los píxeles, portapapeles); hoy SDL2, también con KMS/DRM y su puntero propio.
- `src/audio_sdl.c`: el sonido de los videos, con el audio de SDL.
- `src/media.c`: carga de imágenes (PNG, SVG y, si se compilaron, JPEG y WebP) y videos; la web usa su propio cargador.
- `src/video.c`: reproductor con FFmpeg (un hilo de decodificación por video, audio mezclado a 48 kHz).
- `src/renderer_thorvg.c`: medición de texto y renderizado de Clay con ThorVG, escalado para pantallas HiDPI.
- `src/document_run.c`: abre, valida o captura un documento `.trama` suelto (`trama_document_run`).
- `src/theme_command.c`: la orden `theme` (`trama_theme_command`), de `trama` y de `kintsugictl`.
- `src/cli.c`: el programa `trama` (opciones y ayuda). `src/theme_main.c`: el de `kintsugictl theme`.
- `src/png_writer.c`: capturas en PNG, BMP o QOI.
- `cmake/ThorVG.cmake`: usa ThorVG del sistema (`thorvg-1`) o descarga la versión 1.1.4 y la compila.
- `include/`: encabezados públicos e interfaces entre módulos.
- `tests/`: pruebas de las bibliotecas (`ctest`). Los ejemplos están en `examples/` y las pruebas con scripts `.pz` en `tests/scripts/` (`TramaExamples`, `TramaForms`, `TramaBuilds`...).
- `libs/clay/`: copia de Clay (`clay.h` y su licencia). Un solo parche, para que pese menos: dos `#ifndef CLAY_DISABLE_DEBUG_VIEW` alrededor de las llamadas a `Clay__RenderDebugView` en `Clay_EndLayout` (`clay_impl.c` lo define). Al actualizar Clay hay que volver a ponerlos (busca `Trama:` en `clay.h`).

Los archivos `.trama` siguen siendo el formato editable. Antes de renderizar, Trama los compila a un bytecode interno de operaciones de apertura, dibujo y cierre de elementos; el intérprete consume ese programa para construir el layout.

## Sintaxis inicial

Comentarios: `<!-- ... -->` entre etiquetas (también antes y después de
`<ui>`), `{/* ... */}` dentro de un texto y `/* ... */` o `// ...` entre los
atributos. En un texto, `//` es texto; `&lbrace;` y `&rbrace;` escriben `{` y
`}` (para un `{/*` que no sea comentario).

```html
<ui background="#121417" padding="36" gap="20">
  <context contador="0" nombre="Trama"/>
  <text size="32" color="#F0F3F7">Hola, Trama</text>
  <button onClick="inc contador">Sumar</button>
  <text bind="contador" underline="true" selectable="true"/>
  <input bind="nombre" placeholder="Escribe tu nombre" width="fill"/>
  <text bind="nombre" selectable="true"/>
  <separator color="#344155" thickness="2"/>
  <row gap="12">
    <text>Elemento inicial</text>
    <spacer width="fill" height="0"/>
    <text>Elemento final</text>
  </row>
  <grid columns="3" gap="12" width="fill">
    <rect width="100" height="64" color="#2E8BFF"/>
    <rect width="100" height="64" color="#8B5CF6"/>
    <rect width="100" height="64" color="#22C55E"/>
  </grid>
  <image src="images/trama.png" width="160" height="90" fit="cover"/>
  <column gap="12" padding="16" background="#202833">
    <rect width="180" height="80" radius="12" color="#2E8BFF"/>
  </column>
  <scroll width="fill" height="240" radius="16" padding="12" gap="12" background="#202833">
    <text size="18" color="#F0F3F7">Contenido desplazable</text>
  </scroll>
</ui>
```

Etiquetas: `ui`, `column`, `row`, `grid`, `scroll`, `selection`, `spacer`, `separator`, `text`, `button`, `input`, `textarea`, `context`, `rect`, `image`, `video` y `canvas` (puntos que da quien aloja el documento: en un script, `points={arr}` y, para líneas, `lines={arr}`; en un `.trama` queda vacío). Los colores aceptan `#RRGGBB` o `#RRGGBBAA`; las dimensiones de contenedores aceptan números, `fill` o `auto`, mientras que `rect` e `image` usan dimensiones numéricas. `<image>` lee PNG, JPEG, WebP y SVG (el SVG se dibuja como vectores, nítido a cualquier escala) desde una ruta relativa al documento `.trama`; cambia `images/trama.png` del fragmento por una imagen existente. Si omites el ancho o el alto, conserva la proporción original. `fit="contain|cover|fill"` controla el ajuste dentro de las dimensiones indicadas. `<grid columns="N">` distribuye sus hijos por filas (de 1 a 64 columnas); `gap` controla el espacio entre filas y elementos. `<spacer>` acepta `width` y `height` para reservar o expandir espacio. `<separator>` admite `orientation="horizontal|vertical"`, `thickness` y `color`. Cada contenedor `<scroll>` permite desplazamiento vertical con rueda o arrastre y muestra una barra proporcional cuando su contenido desborda. `<context>` declara variables compartidas; `bind` las conecta con texto o campos de entrada. `underline` y `selectable` habilitan subrayado y selección/copia de texto. Para seleccionar una parte de un `<text selectable="true">`, arrastra sobre el contenido, también hasta otro `<text>` seleccionable del mismo `<scroll>`; doble clic selecciona la palabra, triple la línea y `Shift` + clic extiende hasta ahí (también en los campos). `Ctrl+A` selecciona todo el texto activo y `Ctrl+C` lo copia. En `<input>` se puede escribir, borrar, seleccionar todo, copiar y pegar; al hacer clic, el borde y el cursor indican que el campo está enfocado.

Toda caja (`column`, `row`, `grid`, `scroll`, `button`, `text`, `input`, `textarea`, `outlet`) admite `background`, `padding` (y `padding-top/right/bottom/left`), `radius`, `border="color"` (borde que sigue las esquinas), `border-width` (1 px por defecto; `0` lo quita), `shadow` (`sm`, `base`, `md`, `lg`, `xl`, `2xl`, `none`) y `shadow-color`. `rect` lleva también borde y sombra; `image`, `video` y `canvas`, borde. `align="left|center|right"` y `valign="top|center|bottom"` colocan los hijos dentro de `ui`, `column`, `row`, `scroll` y `button` (por ejemplo, el texto centrado de un botón). Un contenedor sin `width`/`height` ocupa todo el espacio disponible (`fill`); usa `height="auto"` para que se ajuste a su contenido, como una tarjeta o una etiqueta.

```html
<column height="auto" padding="18" gap="10" radius="14" background="surface" border="border">
  <row height="auto" gap="12" valign="center">
    <rect width="6" height="36" radius="3" color="danger"/>
    <text>Tarea urgente</text>
  </row>
  <button width="110" radius="17" align="center" background="success">Hecha</button>
</column>
```

La barra de cada `<scroll>` también es interactiva: arrastra el thumb o haz clic en la pista para saltar a esa posición.

En contenedores `<scroll>` anidados, si el interior llega a su límite en la dirección de la rueda, el desplazamiento continúa en el contenedor padre.

`stick="bottom"` en un `<scroll>` (un chat, un registro): se abre por el final y lo sigue cuando crece lo de dentro o cambia el tamaño; si la persona sube, se queda donde está hasta que vuelva al final. `stick="none"` es lo mismo que no ponerlo. Desde un programa, `trama_ui_scroll_to(id, ...)` (`trama.scroll` en un script) lo lleva arriba, al final o a unos píxeles, tras el siguiente dibujo: cuenta lo que haya añadido el mismo evento que lo pide. Prueba: `TramaScrollToTests`.

`onend={f}` en un `<scroll>` avisa cuando queda menos de una ventana por ver: para traer lo siguiente de una lista larga. Una vez por cada alto de lo de dentro, y otra si la persona se aleja y vuelve; también si no llega a llenar la ventana. `lazy` en un `column`, `row`, `grid` o `scroll` deja sin colocar ni pintar a sus hijos que están lejos de la pantalla: solo hace falta en la web (la ventana ya no pinta lo que no se ve).

`<image>` lleva además `alt` (lo que dice de ella un lector de pantalla) y `srcset="a-400.webp 400w, a-800.webp 800w"` (copias y su ancho): son para la web, que baja la que le vale. En la ventana se comprueban y no hacen nada.

Un contenedor que crece (`fill`) no baja de lo que mide lo de dentro. No pasa con un `<scroll>` a lo alto ni con un campo a lo ancho, ni con `min-width="0"` o `min-height="0"` (`min-w-0`, `min-h-0`): esos pueden medir menos que su contenido, y dos `w-full min-w-0` en una fila miden lo mismo tengan lo que tengan. Lo que no cabe se sale: `clip` lo recorta. Dentro de algo que se ajusta a su contenido (`auto`), lo de dentro sigue contando. Prueba: `TramaShrinkTests`; los mismos casos en un navegador, `tests/dom/layout.pz` (KintsugiWed).

## Componentes: `<component>`

Un elemento propio se define una vez y se usa como cualquier etiqueta. Su
nombre empieza con mayúscula; sus otros atributos son las props (con su valor
por defecto). Dentro va un solo elemento raíz: `{prop}` se cambia por su valor
en textos y atributos, y `<slot/>` es donde van los hijos del uso.

```xml
<ui>
  <component name="Card" title="Untitled" tone="surface">
    <column p-4 gap-2 rounded-xl background="{tone}">
      <text text-lg>{title}</text>
      <slot/>
    </column>
  </component>
  <Card title="Hola" p-8><text>dentro</text></Card>
</ui>
```

- La definición no se dibuja y vale para todo el documento (cada nombre, una
  vez). Un componente puede usar otros, pero no a sí mismo (32 niveles).
- Los atributos del uso que no son props van a la raíz y le ganan a los suyos
  (también utilidades: `p-8`, `rounded-none`).
- Para compartir piezas entre varias páginas, las abre un programa: un `.pz`
  ejecuta el `.trama` (`trama.window("app.trama")`) y le da las piezas de otro
  archivo (`trama.components`), que la página usa como `<ui.Card>`. Una
  etiqueta así, o una con mayúscula que el documento no define, solo vale en
  una página abierta desde un programa.
- Se expanden al validar (`markup_expand_components`,
  `src/markup_components.c`), así que valen igual en la ventana, en
  `--check`, y en los `<outlet>`.
- En los scripts: `trama.window("app.trama")`, `trama.components("x.trama")`
  y `trama.load("pagina.trama", valores)` ([Trama en los scripts](bindings/kintsugi/README.md#un-programa-que-ejecuta-archivos-trama)).

Prueba: `TramaMarkupTests` (`test_components`) y los ejemplos de
`examples/` (`TramaExamples`).

## Editar texto: `<input>` y `<textarea>`

`<textarea bind="code"/>` es un campo de varias líneas, para código o notas.
Enter escribe un salto de línea con la sangría de la línea de arriba; Tab,
cuatro espacios; las flechas se mueven por líneas (arriba/abajo mantienen
la posición horizontal); Home/End van al principio y al final de la línea
(con Ctrl, del texto); Shift selecciona; Ctrl+A/C/X/V; un clic pone el
cursor en cualquier línea y arrastrar selecciona. Sin `height` crece con el
texto (al menos tres líneas); con un alto fijo se desplaza para que el
cursor siempre se vea. Las líneas que no caben a lo ancho se
parten por palabras (`ui_wrap.c`), sin tocar el texto: las flechas, Home/End, el
clic y el desplazamiento van por las líneas que se ven. `wrap="false"` no las
parte (se desplaza a lo ancho); con `colors` (un editor de código) no se parten
salvo con `wrap="true"`. Donde se parte una línea, el cursor está en la de
abajo. Prueba: `TramaWrapTests`. Atributos: `bind` (obligatorio), `placeholder`,
`wrap`, `size`, `background`, `color`, `width`, `height`, `padding`, `radius` y los
de movimiento. Cada línea es su propio texto en Clay (`emit_textarea_line`,
`ui_input.c`). En una página es el `<textarea>` del navegador (Tab también escribe
espacios).

El campo no tiene límite propio: lo pone quien guarda la variable. En un
script (`bind={code}`) no hay límite; en un `.trama`, las variables de
`<context>` guardan hasta 255 bytes. Lo que no cabe (en un `<input>` también) no
entra, ni un trozo: el campo sigue como estaba, con el borde de error hasta el
siguiente cambio, y el motivo sale una vez por stderr.

### Tipos de `<input>`

`type` cambia qué se puede escribir en un `<input>` y qué guarda su variable
(`include/input_type.h`, `src/input_type.c`; el foco, en `ui_field.c`, y el dibujo, en `ui_input.c`):

| `type` | Qué deja escribir | Qué guarda (en un script) |
|---|---|---|
| `text` | Todo (por defecto) | Texto |
| `password` | Todo; se ven puntos y no se copia ni se corta | Texto |
| `email`, `url` | Sin espacios | Texto |
| `tel` | Cifras y `+ - ( ) . # *` | Texto |
| `number`, `integer` | Un número (la coma es un punto); arriba y abajo suman y restan `step` | Un número |
| `date`, `time` | Cifras: los separadores salen solos (`2026-01-31`, `18:30`) | Texto |
| `color` | `#RRGGBB` o `#RRGGBBAA`, con una muestra | Texto |
| `checkbox` | Clic, espacio o Intro | `true` o `false` |
| `range` | Arrastrar, flechas, Home y End | Un número (de 0 a 100 sin `min` ni `max`) |

- `min`, `max` y `step` (1 por defecto) valen en `number`, `integer` y `range`;
  `min` y `max`, también en `date` y `time`. En otro tipo son un error.
- Un campo numérico solo escribe en la variable números dentro de `min` y
  `max`: lo que está a medias (`-`, `3.`, vacío) se queda en el campo y, al
  salir, se ve lo que guarda la variable. Si la variable empieza como texto
  (`""`), guarda texto y puede quedar vacía.
- Los demás guardan lo escrito aunque no esté completo: el borde es `danger` al
  salir del campo, y `onChange` y `onSubmit` traen `e.valid`. Vacío siempre vale.
- `checkbox` y `range` toman de `color` (`text-success`) el de lo marcado.
- En un `.trama`, las variables de `<context>` siempre son texto (`"true"`, `"5"`).

Pruebas: `TramaInputTypeTests` y `TramaForms` (`types.pz`, `types_mouse.pz`).

## Texto con colores: `<textarea colors>` y `<text ansi>`

Los colores van como en una terminal, con secuencias SGR (`\e[31m`), y se
toman del tema (`include/ansi.h`, `src/ansi.c`):

| SGR | Color | SGR | Color |
|---|---|---|---|
| 30 / 90 | `muted` | 34 / 94 | `primary` |
| 31 / 91 | `danger` | 35 / 95 | `secondary` |
| 32 / 92 | `success` | 36 / 96 | `accent` |
| 33 / 93 | `warning` | 37 / 97 | `text` |

`39` y `0` vuelven al color del elemento. `9x` es la versión clara (más clara
en un tema oscuro y más oscura en uno claro). `38;5;N` (256 colores) y
`38;2;R;G;B` dan un color exacto. Un color que no se lee sobre el fondo se
aclara u oscurece como el resto del texto. Los fondos van igual (`40`-`47`,
`100`-`107`, `48;5;N`, `48;2;R;G;B`; `49` lo quita) y `7` es inverso: texto
y fondo cambiados, como el cursor de una terminal (`27` lo quita). Un trozo
con fondo va en una caja de ese color, también si solo son espacios. Las
flechas de powerline y los bloques (`▀`, `█`...) llevan su color exacto: son
formas que se unen con el fondo de al lado. Lo demás (movimientos del cursor,
OSC) se salta sin dibujarse.

**Estilos**: `1` negrita, `2` tenue, `3` cursiva, `4` subrayado y `9` tachado
(`22` quita negrita y tenue; `23`, `24` y `29`, el suyo; `0`, todos). También
con dos puntos (`4:3`, `38:2::R:G:B`). La cursiva es el archivo `Italic` o
`BoldItalic` que está junto a la fuente; si no hay, la normal inclinada. En la
monoespaciada ningún estilo cambia el ancho ni el alto.

**El cursor** de una terminal es lo que va entre `\e[?8801;Nh` y `\e[?8801l`
(un carácter, o un espacio): `N` es 1 bloque (letra y fondo cambiados), 2 raya
debajo, 3 barra a la izquierda y 4 bloque hueco (ventana sin foco).

**Texto virtual**: lo que va entre `\e[?8800h` y `\e[?8800l` se ve, pero no
es del texto. Sirve para pistas de un plugin, errores al final de la línea o
una línea entera encima (si acaba en `\n`). El cursor no entra en él, no se
selecciona ni se copia, y lleva sus propios colores: al salir vuelve el color
de antes.

- `<textarea bind={code} colors={painted}>`: `code` es el texto del campo (el
  archivo, sin secuencias: se guarda tal cual) y `painted` el mismo texto con
  colores y texto virtual. Tras una tecla, `code` cambia un fotograma antes
  de que el programa recalcule `painted`. Mientras tanto, lo que no cambió (el
  principio y el final comunes) conserva sus colores y su texto virtual, y lo
  nuevo toma el color del trozo donde se escribe. Así no hay fotogramas sin
  colores ni saltos (`TramaAnsiMerge`). Como `bind`, `colors` es el nombre de
  una variable (el texto puede ser un archivo entero). Solo se dibujan las
  líneas que se ven (y dos más por cada lado); las demás son un hueco de su
  alto.
- `<text bind={out} ansi>` (o `ansi="true"`): la salida de una terminal.
  Con `select-text`, lo copiado sale sin secuencias.
- `font="mono"` (utilidad `font-mono`; `font-sans` la normal) en `<text>`,
  `<button>`, `<input>` y `<textarea>`: la fuente monoespaciada, para que las
  columnas cuadren. Se carga la primera vez que algo la usa (un programa sin
  ella no la lee): `TRAMA_FONT_MONO`, `font_mono` de la ventana
  (`TramaWindowOptions`, `trama.window`), `font_mono` en el tema o una del
  sistema (DejaVu Sans Mono, Liberation Mono, Adwaita Mono, Noto Sans
  Mono...); si no hay, avisa una vez y usa la normal.
- Los caracteres que no tiene la fuente del texto (iconos de Nerd Fonts,
  flechas de powerline, ✔) se buscan en otras: `TRAMA_FONT_ICONS`,
  `font_icons` en el tema y las del sistema (Symbols Nerd Font Mono, también la
  que trae kitty; Adwaita Mono, DejaVu Sans...). La lista y la lectura de la
  tabla de caracteres están en `src/font_fallback.c`; solo se carga la que hace
  falta. Los emojis en color no se dibujan (sale el cuadro de la fuente).
- Con `font="mono"` y una fuente de verdad de ancho fijo, el texto va en
  celdas: su ancho es la suma de las columnas de cada carácter
  (`src/cell_width.h`: 2 los anchos, como `日`; 0 los que van sobre la letra
  anterior) por el avance de la fuente, y no se mide con ThorVG. Medida, dibujo,
  selección y cursor usan la misma cuenta. Las cajas y los bloques (U+2500 a
  U+259F, `src/box_glyphs.c`) no salen de la fuente: son formas ajustadas a los
  píxeles de su celda, que se tocan entre filas y columnas a cualquier tamaño.
  Las letras se dibujan una vez y se guardan (`src/glyph_layer.c`, hasta 8 MB):
  un bloque de texto seguido va a la escena como una sola imagen, solo de la
  zona que cambia; por encima de 64 píxeles, o girado, van como figuras.
  Prueba: `TramaGridTextTests`.
- `onkey` en `<ui>`: cada tecla, también al mantenerla, y cada texto escrito.
  En un script el evento trae `{key, text, ctrl, shift, alt, field}` (como
  `onkeydown` y `onkeyup`): `key` es el nombre de SDL (`"Return"`, `"A"`,
  `"Up"`), `text` lo escrito y `field` si un campo tiene el foco.

Con el plugin `terminal` (proyecto KintsugiPlugins) se hace un emulador
de terminal: `terminal.screen` da la pantalla con estas secuencias y
`terminal.key` traduce el evento de `onkey` (`examples/interfaces/terminal.pz`).

Ejemplo: `examples/interfaces/code-colors.pz` (colores de sintaxis
recalculados con `trama.watch("code", ...)`, una pista y una línea virtual, y una salida con
colores).

En un script, `trama.parse(texto, ruta)` hace lo contrario de
`trama.markup`: convierte marcado `.trama` en un objeto de Trama (se
comprueba como un documento: etiquetas, utilidades, `<context>`, acciones)
o devuelve `{error, line}`. Con los dos se escribe una interfaz en un
`<textarea>` y se ve al momento.

## Utilidades de estilo (como Tailwind CSS)

Los estilos también se escriben como atributos sin valor, sin `class`:

```html
<row p-4 gap-2 bg-surface rounded-xl items-center border>
  <rect size-10 rounded-full bg-primary/>
  <text text-lg text-muted>Hola</text>
</row>
```

Cada utilidad se convierte, al crear el nodo, en el atributo de siempre (`p-4` es `padding="16"`): valen en `.trama`, en los scripts y en el navegador. Un atributo escrito con su nombre (`padding="8"`) gana a la utilidad; entre utilidades, gana la última (en un script, `tk_order.c` guarda el orden en que se escribieron, y con `{...props}` gana el tramo de después). En un script se aplican o no con un booleano: `<button bg-primary={activa} bg-surface={!activa}>`.

| Utilidad | Atributo |
|---|---|
| `p-N`, `gap-N` | `padding`, `gap`: N × 4 px (`p-2.5` = 10, `p-px` = 1, `p-[18]` = 18) |
| `px-N`, `py-N`, `pt-N`, `pr-N`, `pb-N`, `pl-N` | `padding-left`/`-right`, `-top`/`-bottom` o un lado (ganan a `p-N`) |
| `w-N`, `h-N`, `size-N` | `width`, `height` (o los dos): `full` = fill, `auto`/`fit` = auto, `[300]` |
| `bg-COLOR` | `background` (en `<rect>` y `<separator>`, `color`) |
| `text-COLOR`, `text-xs`…`text-9xl`, `text-[20]` | `color` o `size` (xs 12, sm 14, base 16, lg 18, xl 20, 2xl 24…) |
| `border`, `border-COLOR` | borde del color del tema o del dado |
| `border-N`, `border-[3px]`, `border-none` | `border-width` (`border-0`/`none` lo quita, también el de un `<input>`); en `<separator>`, `thickness` |
| `shadow`, `shadow-{sm,md,lg,xl,2xl,none}`, `shadow-COLOR` | `shadow` y `shadow-color` (sombra hacia abajo, como en Tailwind) |
| `placeholder-COLOR` | `placeholder-color` de `<input>` y `<textarea>` |
| `rounded`, `rounded-{none,sm,md,lg,xl,2xl,3xl,full}`, `rounded-[10]` | `radius` |
| `flex-row`, `flex-col` | `direction` |
| `items-{start,center,end}`, `justify-{start,center,end}` | `align`/`valign` según la dirección (items: eje cruzado; justify: el principal) |
| `justify-between` | `justify="between"`: huecos iguales entre los hijos (al menos `gap`) |
| `min-w-N`, `max-w-N`, `min-h-N`, `max-h-N` (`max-w-sm`…`7xl`, `none`) | `min-width`, `max-width`, `min-height`, `max-height` (`min-w-0`, `min-h-0`: puede medir menos que lo de dentro) |
| `font-bold`, `font-semibold`, `font-normal` | `bold="true"`/`"false"` |
| `cursor-{pointer,text,move,wait,not-allowed,default}` | `cursor` |
| `class="p-4 gap-2"` | Cada palabra, como si estuviera escrita en la etiqueta |
| `center` | `align="center" valign="center"` |
| `grid-cols-N`, `object-{contain,cover,fill}` | `columns`, `fit` |
| `underline`, `select-text`, `vertical` | `underline`, `selectable`, `orientation` |
| `opacity-N` (0 a 100), `opacity-[0.35]` | `opacity` (también para lo que tiene dentro) |
| `transition`, `transition-{colors,opacity,transform,none}` | `transition` (qué se anima; `all` por defecto) |
| `translate-x-N`, `translate-y-N`, `-translate-x-N`, `translate-x-[12]` | `translate-x`, `translate-y` (px, con signo) |
| `scale-N` (por ciento), `scale-[1.5]` | `scale` (factor) |
| `rotate-N`, `-rotate-N`, `rotate-[12.5]` | `rotate` (grados) |
| `animate-{spin,ping,pulse,bounce,wiggle,float,fade-in,slide-up,slide-down,slide-left,slide-right,zoom-in,shake,none}` | `animate` |
| `duration-N`, `delay-N`, `duration-[250ms]` | `duration`, `delay` en ms (hasta 60000; sin `duration`, 150) |
| `ease-{linear,in,out,in-out,emphasized}`, `ease-{spring,snappy,bouncy}` | `ease` (curvas de CSS o muelles; por defecto `in-out`) |
| `layout`, `layout-position`, `layout-size` | `layout` (el sitio y el tamaño en el layout cambian con un muelle) |
| `enter-{fade,zoom,pop,slide-up,slide-down,slide-left,slide-right,expand,expand-x}` | `enter` (cómo aparece) |
| `exit-{fade,zoom,pop,slide-up,slide-down,slide-left,slide-right}` | `exit` (cómo se va) |
| `absolute`, `fixed`, `static` | `position` (encima de lo demás, dentro del padre o de la ventana) |
| `top-N`, `right-N`, `bottom-N`, `left-N`, `inset-N`, `-top-N`, `top-[12]` | `top`, `right`, `bottom`, `left` (px, con signo) |
| `anchor-{center,top,bottom,left,right,top-left,top-right,bottom-left,bottom-right}` | `anchor` |
| `z-N` (0 a 1000) | `z` (quién va encima) |
| `drag`, `drag-x`, `drag-y`, `drag-handle` | `drag` (`true`, `x`, `y`), `drag-handle` |
| `resize`, `resize-x`, `resize-y`, `resize-none` | `resize` (`true`, `x`, `y`, `false`) |
| `clip`, `overflow-hidden` | `clip` (recorta lo de dentro, con las esquinas) |
| `draggable`, `drop-zone` | `draggable` (se coge y se suelta en otro sitio), `drop-zone` (zona sin eventos); con `drag-data`, `drag-type`, `drop-accept` |
| `selected:X` | estado: seleccionado en un `<selection>` (hace falta `select-data`) |
| `dragging:X`, `drop:X` | estados: mientras se lleva; zona con lo arrastrado encima (como `hover:`) |

COLOR es un color del tema (`primary`, `surface`, `muted`…), `white`, `black`, `transparent` o `[#ff8800]`, con opacidad opcional: `bg-primary/50`. Los colores del tema se resuelven al dibujar, así que cambian con el tema. Los prefijos `sm: md: lg: xl: 2xl:` funcionan igual que con los atributos (`md:flex-col`, `lg:p-8`). Una utilidad que no existe o que la etiqueta no acepta es un error con su nombre (`this utility does not apply to <separator>: 'p-4'`).

## Movimiento

`hover:` (el puntero encima), `focus:` (`<input>`, `<textarea>` y, con el tabulador, `<button>`; gana a `hover:`) y `active:` (encima y pulsado; gana a los dos) cambian `background`, `color`, `border`, `border-width`, `opacity`, `shadow`, `shadow-color`, `translate-x`, `translate-y`, `scale` y `rotate`, como atributos (`hover:background="primary"`) o utilidades (`hover:bg-primary active:opacity-50`). No se combinan con los prefijos responsivos. Con `transition`, el cambio (también el que hace un script: `bg-primary={activa}`) no es de golpe:

```html
<button bg-surface hover:bg-primary hover:text-white active:opacity-60 transition duration-300 ease-out>Save</button>
<input bind="q" border-0 bg-transparent focus:border-2 focus:border-primary/>
```

`disabled` en `<button>`, `<input>` y `<textarea>` los deja a media tinta y sin responder. `disabled:` cambia cómo se ven (`disabled:opacity-N`, en vez de la media tinta). `modal` en `<row>`, `<column>` o `<grid>` retiene el tabulador (`ui_open_modal` y `ui_update_modals` en `ui_events.c`), devuelve el foco al cerrarse y con Escape llama a `onClose`. `as`, `href`, `action` y el `type` de `<button>` (`button` o `submit`) son para la web (KintsugiWed: etiquetas HTML, enlaces y formularios sin JavaScript); aquí se comprueban igual (`validate_web` en `ui_style.c`), pero una ventana no hace nada con ellos. El tabulador recorre los campos, los botones y lo que tiene `onClick`, menos los contenedores vacíos (salvo si hay un `onkey`: las teclas son suyas) e Intro o el espacio pulsan el botón con el foco. Un campo tiene además `onChange` y `onSubmit` (Intro en un `<input>`).

Un campo lleva el borde del tema (`input_border`, 1 px) y, con el foco, `input_border_focused` de 2 px; `border-0` lo quita siempre y `focus:` cambia solo el del foco. Un botón con el foco lleva un anillo de 2 px por fuera (`render_focus_ring`), salvo que tenga `focus:border-*` (`focus:ring-N` y `focus:ring-COLOR` lo cambian): un borde del color del foco no se vería sobre un botón `primary`. Al recibir el foco con el tabulador, sus `<scroll>` se desplazan hasta que se vea (`reveal_focus`). Prueba: `TramaFocusTests`. Un borde que solo está en un estado (`hover:border-2`) no ocupa sitio fuera de él si no hay `border-width`.

En la ventana lo lleva el motor de animaciones (`src/animation.c`): cada elemento tiene una clave estable (la de su padre más su posición y etiqueta, o su `id`) y cada fotograma pide el valor de cada propiedad; si el destino cambió empieza una transición desde lo que se ve, y lo que no se dibuja en un fotograma se olvida. Los colores se mezclan premultiplicados (de transparente a un color no pasa por negro). En el navegador se convierte en `transition` de CSS y clases `:hover`/`:focus`/`:active`; el borde y la sombra son un `box-shadow` hecho con variables (`--bw`, `--bc`, `--sh`), que cada estado cambia. El motor también limita los fotogramas por segundo: `max_fps` en `trama.window`, `--max-fps` en `kintsugictl` o `TRAMA_MAX_FPS` (sin límite: lo marca el vsync). Pruebas: `TramaAnimationTests` y `render_motion` en `TramaRenderTests`.

Transformaciones (`translate-x`, `translate-y`, `scale`, `rotate`) y animaciones con fotogramas clave (`animate`): se aplican al elemento y a todo lo suyo, alrededor del centro de su caja, sin cambiar el layout ni dónde recibe el ratón (como `transform` en CSS). En la ventana, `ui_motion.c` (`apply_transform`) junta la del atributo o su estado, la transición (`transition-transform` o `all`) y la de `animate`, la apunta por id de Clay y pone al elemento un `overlayColor` casi transparente: así Clay rodea lo suyo con `OVERLAY_COLOR_START/END`, y el renderer (`push_transform`) lo dibuja en una escena de ThorVG con esa matriz. Las animaciones (`trama_keyframes_sample` en `animation.c`) empiezan el primer fotograma en que se dibuja el elemento; las de entrada (`fade-in`, `slide-*`, `zoom-in`, `shake`) se ven una vez y las demás se repiten; `duration` y `delay` también valen para ellas. Para verlas otra vez, `trama_animation_replay(id)` (la acción `replay id` de un `.trama`, `trama.replay("id")` en un script) pide que en el fotograma siguiente el elemento con ese id y todo lo de dentro (`replay` en `OpenFrame` y `Motion`) empiecen de nuevo sus `animate` y `enter` (`test_replay`). En el navegador son las propiedades `translate`, `rotate` y `scale` de CSS hechas de variables (`--tx`, `--ty`, `--rt`, `--sc`, clase `x`, y las de los estados: `--hx`, `--az`...) y `animation` con las `@keyframes trama-NOMBRE` de `TRAMA_KEYFRAMES_CSS` (`animation.h`; la copia de `trama/src/render.js`, en KintsugiWed, debe ser igual). Pruebas: `test_transform` y `test_keyframes` en `TramaAnimationTests`, `render_transforms` y `render_keyframes` en `TramaRenderTests`, y `motion` en `run_trama.js` (KintsugiWed). Ejemplo: `examples/motion.trama`.

### Muelles, layout, entrar y salir, ventanas

Ejemplo completo: `kintsugictl examples/interfaces/windows.pz`; página `Ventanas y capas` de la guía.

- **Muelles** (`ease-spring`, `ease-snappy`, `ease-bouncy`): `trama_spring_step` en `animation.c` es la solución exacta del muelle amortiguado (modelo de SwiftUI: ω = 2π/`duration`, amortiguamiento = 1 − rebote), así que da lo mismo a cualquier fps. Cada entrada guarda posición y velocidad; si el destino cambia a mitad, sigue con su velocidad. Como curva (`trama_ease_apply`, y en el navegador) es un `linear(...)` de CSS con 33 puntos. Sin `duration`, 450 ms.
- **`layout`**: usa las transiciones de Clay (`Clay_TransitionElementConfig`), que fijan el tamaño intermedio y vuelven a colocar lo de dentro en cada fotograma (los hermanos también se mueven). Los manejadores (`layout_handlers` en `ui_layer.c`) avanzan el muelle de Trama; la velocidad va en el `overlayColor` del estado de Clay. Clay admite hasta 200 a la vez.
- **`enter-*`**: `trama_animation_enter` empieza la primera vez que se dibuja la clave del elemento. `enter-expand`/`-x` es una transición de Clay desde alto (ancho) 0, recortando.
- **`exit-*`**: el renderer guarda, por id de Clay, la escena de ThorVG de cada elemento con salida (`capture_exit`); cuando deja de estar, dibuja una copia (`tvg_paint_duplicate`) encima con `trama_presence_sample` y un `TramaMotion` hasta que acaba (los «fantasmas», como mucho 32; se olvidan al cambiar de documento). El elemento ya no existe para el script ni para el ratón. Dar `id` a los de una lista.
- **Capas** (`absolute`, `fixed`): elementos flotantes de Clay, pegados al padre o a la raíz; con dos lados opuestos, el tamaño sale de la caja del padre del fotograma anterior (o de la ventana). `z` por defecto: la del padre + 1. `absolute` recorta con su padre; `fixed` no.
- **`drag`**: `drag_update` en `ui_drag.c`. Umbral de 3 px, luego 1:1 con el puntero (con resistencia fuera de los límites); la velocidad se suaviza por tiempo y se anula si se quedó quieto más de 80 ms. Al soltar se proyecta (v·0,15), se limita a la ventana (`fixed`) o al padre (`absolute`) y vuelve con `ease-snappy`. Lo movido se recuerda por clave (64, el más viejo se olvida) hasta cambiar de página. Pulsar un botón, un campo o un texto seleccionable no arrastra.

- **`resize`**: `apply_resize` en `ui_drag.c`, desde `ui_apply_drag` (antes de `drag` y `draggable`, que no empiezan mientras se agranda algo). Zona de agarre de 10 px en el borde derecho, el de abajo o la esquina (con la caja del fotograma anterior; el más interior gana); al pulsar se apunta el tamaño de partida y luego va 1:1 con el ratón, entre 24 px y el borde de la ventana. El tamaño (fijo en Clay) se recuerda por clave como lo de `drag`, y la transición `layout-size` no se aplica mientras se agranda. `trama_ui_cursor` dice qué cursor pide el fotograma y `app.c` se lo pasa al backend (`ops->cursor`, SDL: cursores del sistema). Al soltar, `onresize` en el elemento (`trama_ui_resize_info`: `width` y `height` en el evento de un script). Prueba: `test_resize` en `TramaLayersTests`.
- **`<selection>`** (ejemplo: `examples/interfaces/selection.pz`): `ui_select.c`. Un `column` en el que el botón derecho, pasados 3 px, dibuja un rectángulo; queda seleccionado lo que toca de lo que lleva `select-data`. `selected:` dice cómo se ve (sin ninguno, el color `selection` del tema; una imagen, un borde). `onselect` y `onunselect` van a cada elemento en cuanto cambia (`data`); `onselection`, al `<selection>` al soltar, si algo cambió (`items`: los `select-data`, en orden; con `select-data=""`, el `id`). Con `Shift` se añade a lo que había; un clic en un hueco lo quita. Pegado al borde de un `<scroll>`, lo desplaza. Un clic derecho sin moverse abre el `menu`, al soltar. Con `id`, un elemento sigue seleccionado aunque cambie de sitio.
- **Arrastrar y soltar** (`draggable`; ejemplo: `examples/interfaces/kanban.pz`): `dnd_*` en `ui_drag.c`. Pasados 3 px se levanta: sigue al ratón por donde se cogió y `trama_ui_lifted` le dice al renderer dónde va su esquina; el renderer lo dibuja en una escena encima de todo (sin los recortes ni transformaciones de fuera) y su sitio en el layout queda vacío. Zona: lo que tiene `ondrop`, `ondragenter`, `ondragleave` o `drop-zone` y acepta su `drag-type` (`drop-accept`, tipos separados por espacios); la más interior bajo el ratón recibe los eventos (un fotograma después, con el layout del anterior, como el hover) y `drop:` se ve en todas. Los eventos de un script llevan `data`, `source`, `type`, `target`, `dropped`, `x`, `y` (`trama_ui_drag_info`). Al soltar, el elemento sigue levantado ese fotograma (su salida, si el script lo quita, empieza ahí) y luego vuelve con `ease-snappy` a su sitio del fotograma anterior (el nuevo, si cambió; con `id`, también en otra lista).

Pruebas: `test_springs`, `test_presence` y la validación en `TramaAnimationTests`; `TramaLayersTests` (capas, arrastrar y `test_dnd`, con reloj falso); `render_exit` y `render_dnd` en `TramaRenderTests`. KintsugiWed (`trama/`) tiene que seguir estas utilidades.

## Video

`<video src="intro.mp4" width="640" height="360"/>` reproduce MP4, WebM, MKV, MOV y OGV (los códecs que tenga FFmpeg: H.264, VP8, VP9, AV1...), con sonido. `width` y `height` son obligatorios y numéricos (admiten variantes como `md:width`). Atributos:

- `autoplay="true|false"` (por defecto `true`): empieza solo. Con `false` se ve el primer cuadro.
- `loop="true"`: vuelve a empezar al terminar.
- `muted="true"`: sin sonido.
- `controls="true|false"` (por defecto `true`): un clic pausa o reanuda, y en pausa se ve un botón de reproducir. Al terminar, otro clic lo reinicia.
- `fit="contain|cover|fill"`, como en `<image>`, y los eventos de siempre (`onClick`...).

Ejemplo completo: `kintsugictl examples/media.trama`.

```html
<video src="media/intro.webm" width="640" md:width="960" height="360" fit="cover" loop="true" muted="true"/>
```

## Pantallas HiDPI y rendimiento

En pantallas de alta densidad la ventana dibuja con los píxeles reales (texto y SVG nítidos) y el layout sigue en puntos lógicos. `TRAMA_SCALE=2` fuerza una escala (de 0.5 a 4). ThorVG dibuja con varios hilos; `TRAMA_THREADS=N` cambia cuántos (por defecto, los núcleos menos uno, hasta 8; `0` dibuja en el hilo principal).

Motor y repintado: en un escritorio (X11, Wayland) ThorVG pinta con la GPU (OpenGL 3.3, `tvg_glcanvas`) directamente en la ventana; sin escritorio (KMS/DRM), con `TRAMA_CAPTURE`, con el puntero propio o si OpenGL falla, con la CPU (`tvg_swcanvas`). `TRAMA_RENDERER=gpu|cpu` lo fuerza. En cada frame el renderer compara lo que dibuja con el frame anterior (una huella por orden de Clay: caja, colores, texto, imagen, sombra, recorte y transformación): si nada cambió, no pinta ni presenta y la ventana espera eventos; con la CPU pinta solo las zonas que cambiaron (viewport de ThorVG, hasta 8 zonas) y sube solo esas a la textura. Con la GPU es todo o nada. `TRAMA_REDRAW=full` lo desactiva. El visor (`TRAMA_FPS`, F3) dice en qué se va cada frame: `layout`, `update` (scripts), `scene`, `raster` (ThorVG) y `present`.

## Diseño adaptable

Los atributos de estilo no se heredan automáticamente: cada elemento usa sus propios valores y el contenedor padre solo determina el espacio disponible. Para cambiar estilos según el ancho de la ventana, usa prefijos mobile-first como en Tailwind CSS: `sm:` desde 640 px, `md:` desde 768 px, `lg:` desde 1024 px, `xl:` desde 1280 px y `2xl:` desde 1536 px. Si hay varias variantes activas, gana la del breakpoint más alto; el atributo sin prefijo es el valor base.

```html
<ui padding="12" md:padding="24">
  <row direction="column" lg:direction="row" gap="12" lg:gap="20">
    <column width="fill"><text>Primera columna</text></column>
    <column width="fill"><text>Segunda columna</text></column>
  </row>
  <grid columns="1" sm:columns="2" lg:columns="3" gap="12">
    <rect width="80" height="40" color="primary"/>
    <rect width="80" height="40" color="accent"/>
    <rect width="80" height="40" color="success"/>
  </grid>
  <text size="16" md:size="22">Texto adaptable</text>
</ui>
```

Las variantes se admiten para atributos de estilo y layout como `width`, `height`, `padding`, `gap`, `direction`, `columns`, `size`, `color`, `background`, `radius`, `border`, `align` y `valign`, respetando las etiquetas que aceptan cada atributo. Al redimensionar la ventana, Trama aplica automáticamente la variante activa.

Los elementos visuales admiten `id` y eventos: `onClick`, `onhover`, `onwheel`, `onmousedown`, `onmouseup`, `onmousemove`, `onkeydown`, `onkeyup`, `onkey` (cada tecla, también al mantenerla) y `onresize` (en `<ui>`). `onmousedown` y `onmouseup` llegan con el botón izquierdo, y con los tres si el elemento tiene también `onmousemove`, que llega cuando el ratón cambia de sitio; quien recibió la pulsación sigue recibiendo `onmousemove` y `onmouseup` hasta que se suelta, aunque el ratón salga de él (`trama_ui_mouse_info`: dónde, qué botón y qué teclas). Los botones muestran estados de hover y presión definidos por el tema. Si no defines `color` en un botón, Trama elige entre `button_text` y `text` el color con mejor contraste respecto al fondo; un `color` explícito siempre tiene prioridad. Los campos aceptan movimiento del cursor con flechas, `Home`/`End`, selección con `Shift` + flechas, `Ctrl+A`, copiar, pegar, `Backspace` y `Delete`; el cursor también puede colocarse con un clic. Los atributos de evento ejecutan `set variable = expresion`, `toggle variable`, `inc variable`, `dec variable`, `emit texto_o_variable` y `render ruta.trama`. `render` carga otro documento en la misma ventana y resuelve la ruta relativa al archivo actual; por ejemplo, `<button onClick="render pages/about.trama">Acerca de</button>`. También admiten condicionales `if (condicion) { acciones } else { acciones }`, que pueden anidarse; las condiciones comparan expresiones numéricas con `==`, `!=`, `<`, `<=`, `>` o `>=`, y aceptan variables booleanas. Las acciones se encadenan con `;`; las expresiones numéricas aceptan `+`, `-`, `*`, `/` y paréntesis. Usa `--check` para validar también nombres de variables y acciones antes de abrir la ventana.

Para crear subpáginas dentro de una misma pantalla, declara `<outlet id="ajustes" src="settings/general.trama" width="fill" height="fill"/>` dentro de un contenedor. `src` y las rutas de navegación son relativas al documento que contiene el outlet. Usa `navigate ajustes settings/appearance.trama` en un evento para cambiar el contenido sin reemplazar la página principal; cada subpágina visitada conserva su propio contexto mientras siga abierta. `render` continúa reemplazando la página completa. El ejemplo `examples/pages/settings.trama`, enlazado desde `examples/basic.trama`, muestra un menú adaptable con paneles de ajustes embebidos.

En el texto de un documento `.trama`, `<` empieza una etiqueta: para escribirlo se usa `&lt;` (y `&gt;`, `&amp;`, `&quot;`), como en HTML. `trama.markup` los escribe así para que el resultado se pueda volver a leer. En los scripts no hace falta: `{"<"}`.

El clic derecho abre el menú contextual que pone la app, dibujado dentro de la ventana. Cualquier etiqueta acepta `menu`, y quien aloja el documento lo interpreta (`TramaMenuSource` en `trama_scope.h`). En Kintsugi es una lista de opciones o una función que la devuelve (ver `bindings/kintsugi/README.md`). Se usa el menú de la etiqueta más interior bajo el ratón o, si ninguna tiene, el de la ventana. Si no hay opciones, no se abre nada. En los `.trama` sin script, `menu` se acepta pero todavía no hace nada.

## Otras Tramas

Otro plugin puede dar el módulo `trama`: una versión más nueva, una sin video... El
programa no cambia (`!# import "trama"`); se elige con `kintsugictl plugin`, que está
en [Trama como plugin](#trama-como-plugin). Prueba: `TramaBuilds`.

**Contrato** que cumple una Trama distinta (`PLUGINS_DIR/libNOMBRE.so`):

1. Da el módulo `trama` con las mismas funciones que el plugin de aquí
   (`kfn_trama_*`, ver `bindings/kintsugi/src/trama_plugin.c`), con los
   mismos argumentos y lo mismo que devuelven. Lo que no pueda hacer (por
   ejemplo `trama.screen` en el navegador) da `null` y un error que lo dice.
2. Lleva un descriptor como `bindings/kintsugi/trama.plugin` y exporta
   `kfn_plugin_open` (`KFN_PLUGIN_OPEN`, del SDK), para que `kintsugictl` abra con ella
   los documentos `.trama`.
3. Las mismas utilidades, temas y animaciones que la ventana: usa
   `trama_core` y `trama_ui`.

## Compilar y ejecutar

Es un proyecto aparte de Kintsugi. Sola compila las bibliotecas y sus pruebas, sin la VM:

```sh
cmake --preset debug-asan && cmake --build --preset debug-asan && ctest --preset debug-asan
```

(también `debug-tsan` y `release`). Si está el [SDK de Kintsugi](bindings/kintsugi/README.md), compila además el plugin `trama` y prueba los scripts `.pz`. Los presets lo buscan en `~/Desktop/Kintsugi/out/build/<preset>`; otro, con `-DKintsugi_DIR=/ruta`, y sin él, con `-DTRAMA_WITH_KINTSUGI=OFF`. Para dejar el plugin en ese Kintsugi:

```sh
cmake --install out/build/release
```

El preset `system` compila para el Kintsugi instalado en `/usr/local`. Fuzzing: preset `fuzz` (`tests/fuzz`).

`include/trama_window.h` y `trama_layer.h` son el contrato con Karakuri, que las incluye desde esta carpeta.

Las rutas `docs/`, `tests/lenguaje` y `tests/rendimiento` que se citan aquí son de Kintsugi.

ThorVG se usa del sistema si está instalado y, si no, CMake lo descarga y lo compila. La ventana necesita SDL2 (sin SDL2 no se compila `trama_app`, el programa `trama` ni el plugin) y el video, FFmpeg (`libavformat`, `libavcodec`, `libswscale`, `libswresample`); sin FFmpeg Trama funciona igual, pero `<video>` da un error al abrir el documento (`-DTRAMA_WITH_VIDEO=OFF` lo desactiva a propósito).

Para que pese menos: `-DTRAMA_IMAGE_JPG=OFF` y `-DTRAMA_IMAGE_WEBP=OFF` quitan esos lectores de imágenes (unos 140 KB menos entre los dos; `<image>` los rechaza con un mensaje). Solo afectan cuando ThorVG se compila aquí. Con el ThorVG del sistema, `libtrama.so` pesa unos 400 KB menos y ThorVG se comparte: es la forma recomendada de empaquetar. En release, `KINTSUGI_SMALL` (activado) quita al enlazar lo que nadie usa. Para medir: `tests/rendimiento/tamano.sh`.

### El programa `trama`

Para usar Trama sin Kintsugi: abre documentos `.trama` y cambia el tema del usuario. Queda en
`out/build/<preset>/trama`, y `cmake --install` lo pone en `bin/` solo si se compila sin el plugin
de Kintsugi. Con él, las mismas opciones y la orden `theme` son de `kintsugictl`:

```sh
trama examples/basic.trama --size 1280x720
trama examples/basic.trama --theme themes/nord.conf
trama examples/basic.trama --check  # solo valida
trama examples/basic.trama --frames 3 --capture captura.png
trama examples/basic.trama --max-fps 30
trama examples/basic.trama --screen  # pantalla completa; sin escritorio, con KMS/DRM
trama theme set nord  # el tema del usuario (ver Personalización de colores)
trama --help
```

Con un
error (una opción que no existe, un valor que no vale, un documento mal
escrito) lo explica en stderr y sale con 1. Prueba: `TramaCli` (`tests/cli.sh`).

`--screen` (y `trama.screen` en los scripts) abre el documento a pantalla
completa. Si no hay escritorio (ni `DISPLAY` ni `WAYLAND_DISPLAY`), dibuja
directo en la tarjeta gráfica con KMS/DRM, sin X ni Wayland: desde una
consola de texto, un kiosco o un instalador. `Ctrl+Q` la cierra. Ver
[Trama en los scripts](bindings/kintsugi/README.md#sin-escritorio-tramascreen).

Sin `--size`, la ventana se abre maximizada y es redimensionable. `--capture archivo.png` guarda el último frame al cerrar la ventana (el formato sale de la extensión: PNG, BMP o QOI; la captura tiene los píxeles reales de la pantalla, el doble en una pantalla HiDPI con escala 2); junto con `--frames N` sirve para capturar una pantalla sin intervenir. Desde un script `.pz` se usa la opción `captura` de `trama.window` o las variables `TRAMA_FRAMES` y `TRAMA_CAPTURE`. Para probar con el ratón sin tener uno (pulsar, arrastrar, agrandar), `TRAMA_INPUT=archivo` lo reproduce desde un archivo, una línea por paso: `fotograma move|down|up|middledown|middleup|rightdown|rightup x y` o `fotograma wheel dx dy` (con `Shift+`, `Ctrl+` o `Alt+` delante si hacen falta: `Shift+down`), y el teclado con `fotograma key NOMBRE` (`Tab`, `Shift+Tab`, `Ctrl+Shift+V`, `Return`, `Space`...) o `fotograma type texto` (`#` empieza un comentario); mientras dura, el ratón de verdad no cuenta (`load_input_script` en `app.c`). `vm.run` no se lo pasa a los programas que lanza.

Los documentos `.trama` se leen al abrirlos: se pueden editar y volver a abrir sin recompilar. La ventana abierta no se recarga automáticamente.

### Trama como plugin

`kintsugictl` no enlaza ni conoce Trama: `trama.plugin` le dice que da el módulo
`trama`, que las etiquetas de los scripts son suyas (`markup`), que abre los documentos
`.trama` (`opens`) y qué funciones buscan otras del programa por su nombre (`by_name`);
ver `docs/vm/SDK.md` de Kintsugi. También añade `kintsugictl theme` (`src/theme_main.c`) y la
plantilla de `kintsugictl init --template window` (`bindings/kintsugi/template/`). El plugin se abre al primer uso.

- Los documentos los abre `KFN_PLUGIN_OPEN` (`bindings/kintsugi/src/tk_host.c`) con las
  opciones de la línea de órdenes.
- `trama_open_window` ([`include/trama_window.h`](include/trama_window.h)): otro plugin
  abre una ventana, con su vista y sus opciones, y pinta con OpenGL debajo de la interfaz
  (la capa, [`include/trama_layer.h`](include/trama_layer.h)). Lo usa Karakuri, los juegos 2D.
  Con `screen: true` en las opciones ocupa la pantalla entera, como `trama.screen`.
- El plugin solo exporta `kfn_*` y `trama_open_window` (`bindings/kintsugi/trama_plugin.map`):
  dos Tramas en el mismo proceso no se mezclan.

Qué Trama se usa, de más a menos prioridad:

```sh
kintsugictl --use trama=trama-lite doc.trama   # solo esta vez (cualquier orden)
KINTSUGI_USE=trama=trama-lite kintsugictl ...  # variable de entorno
kintsugictl plugin use trama trama-lite        # se guarda en ~/.config/kintsugi/plugins.conf
kintsugictl plugin use trama ~/dev/libtrama.so # o una ruta
kintsugictl plugin reset trama                 # la de siempre: plugins/libtrama.so
kintsugictl plugin trama                       # la que se usa y las instaladas
```

Un nombre es `plugins/lib<nombre>.so`. `plugin use` prueba la biblioteca
antes de guardarla. Para compilar otra variante, por ejemplo sin video:

```sh
cmake -B out/build/lite -DTRAMA_PLUGIN_NAME=trama-lite -DTRAMA_WITH_VIDEO=OFF \
      -DTRAMA_VERSION=1.0.0-lite
cmake --build out/build/lite --target trama
cp out/build/lite/plugins/*trama-lite* out/build/release/plugins/
```

El parser C (`src/markup_parser.c`) está generado desde `parser/markup_parser.y`; para regenerarlo, desde esta carpeta:

```sh
lemon -dsrc -T/ruta/a/lempar.c parser/markup_parser.y
```

## Personalización de colores

El tema se arma por capas; cada una cambia solo lo que dice:

1. El tema por defecto.
2. El de la app: `trama.window(App, {theme: "nord"})` (un preset o un archivo `.conf`).
3. El del usuario, que manda sobre la app: `--theme` (un preset o un archivo), si no `TRAMA_THEME`, si no `$XDG_CONFIG_HOME/trama/theme.conf` (o `~/.config/trama/theme.conf`).

El del usuario se cambia con `kintsugictl theme` (sin Kintsugi, `trama theme`), y **las ventanas abiertas lo aplican al momento** (revisan el archivo cada medio segundo; si a medio guardar no vale, se queda el de antes):

```sh
kintsugictl theme                       # el tema actual y los presets
kintsugictl theme set light             # un preset
kintsugictl theme set primary "#ff8800" # un color (o un tamaño: text_size 20)
kintsugictl theme unset primary         # vuelve al del preset
kintsugictl theme reset                 # borra el tema del usuario: cada app usa el suyo
```

El archivo es de líneas `clave=valor`. `preset` elige la base; el resto de las claves cambian un color (`#RRGGBB` o `#RRGGBBAA`) o un tamaño:

```conf
preset=nord
primary=#ff8800
```

Presets oscuros: `default`, `dracula`, `nord`, `tokyo-night`, `catppuccin-mocha` y `solarized-dark`. Claros: `light`, `catppuccin-latte` y `solarized-light`. Hay archivos listos en `themes/` (`trama examples/basic.trama --theme themes/nord.conf`).

Los colores base son `canvas`, `text`, `muted`, `surface`, `primary`, `secondary`, `accent`, `success`, `warning`, `danger` y `border`. Los de botones, campos, menús y el visor de fotogramas salen de ellos (al cambiar `primary` cambian también `button`, `button_hover`...; el texto de los botones es el claro o el oscuro del tema, el que más contraste; `input_border` es `border` acercado a `text` hasta que da 3:1 con `canvas` y `surface`). También se pueden cambiar uno a uno: `button_text`, `input_text`, `input_placeholder`, `context_header`, `context_text`, `context_text_hover`, `inspector_title`, `inspector_line`...

**Nitidez:** ThorVG no ajusta las letras a los píxeles; `add_text_font` pone la línea base en un píxel entero y, con letra pequeña, estira un poco lo alto (`crisp_stretch`) para que la «x» mida un número entero de píxeles. Las cajas, los bordes y los recortes van también en píxeles enteros (`snap_box`); las transformaciones no, para que se muevan sin saltos.

**Tamaño de un `<text>`:** el de su texto, o el de `width` y `height` (`w-full h-full`). Dentro se coloca con `align` y `valign` (`text-center`, `justify-center`).

**El texto siempre se lee.** Al dibujar, cada texto (también el de botones y campos) se compara con el fondo que tiene realmente detrás: el de su contenedor, mezclado con los de debajo si es transparente. Si el contraste es menor de 3:1 (por ejemplo `text-primary` sobre `bg-primary`, o el texto claro de un tema oscuro sobre `bg-warning`), se aclara u oscurece conservando su tono hasta llegar a 4,5:1. Lo hacen la ventana y el navegador (`trama_color_readable` en `theme.c`). La opacidad (`opacity`, `disabled`) se aplica después y no cuenta: un texto apagado a propósito puede quedar por debajo. Además, los presets cumplen unos mínimos que comprueba `TramaThemeTests`: texto sobre `canvas` y `surface` de 4,5:1, `muted` de 3:1 y `secondary` distinguible de `surface`.

El tema también puede definir la fuente y los tamaños predeterminados:

```conf
font=/ruta/a/MiFuente.ttf
text_size=24
button_text_size=16
input_text_size=16
context_header_size=13
context_item_size=13
inspector_title_size=15
inspector_line_size=12
```

`font` acepta una ruta a TTF u OTF (relativa al archivo del tema); `TRAMA_FONT` tiene prioridad. La fuente no cambia en una ventana ya abierta. Los tamaños admiten valores entre 1 y 256; `<text size="...">` gana a `text_size`.

## Categorías semánticas de color

Los documentos ya no necesitan códigos de color. Puede usar nombres como `primary`, `secondary`, `accent`, `success`, `warning`, `danger`, `surface`, `canvas`, `text`, `muted`, `border`, `button`, `button_hover`, `button_pressed`, `input`, `selection`, `separator` y `rect`.

```html
<ui background="canvas">
  <text color="text">Texto principal</text>
  <text color="muted">Texto secundario</text>
  <button background="primary">Acción principal</button>
  <rect color="success" width="120" height="64"/>
</ui>
```

Las categorías se personalizan en el tema:

```conf
canvas=#121417
text=#F0F3F7
muted=#AAB4C0
surface=#202833
primary=#2E8BFF
secondary=#344155
accent=#8B5CF6
success=#22C55E
warning=#F59E0B
danger=#EF4444
border=#344155
```

Los códigos `#RRGGBB` y `#RRGGBBAA` siguen disponibles para casos excepcionales, pero las categorías semánticas permiten cambiar toda la interfaz desde un único archivo.

## Licencia

Gratis para uso personal, estudio y organizaciones sin ánimo de lucro ([PolyForm Noncommercial 1.0.0](LICENSE)). Una
empresa, o cualquier uso comercial, necesita una [licencia de pago](COMMERCIAL-LICENSE.md).
