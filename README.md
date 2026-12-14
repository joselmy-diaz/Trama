# Trama

Trama es el lenguaje de interfaces de Kintsugi. Usa una sintaxis inspirada en HTML, Lemon para analizarla, Clay para calcular layouts y [ThorVG](https://www.thorvg.org) para dibujar (formas, texto, SVG). Funciona dentro de Kintsugi de tres formas:

- **En los scripts `.pt`**, con el marcado escrito dentro del código y estado del script (ver [bindings/kintsugi/README.md](bindings/kintsugi/README.md)).
- **Documentos `.trama` sueltos**, que abre `kintsugiCli` sin iniciar la VM (`kintsugiCli archivo.trama`). Las acciones de los eventos (`set`, `inc`, `render`...) las ejecuta Trama.
- **En el navegador**, con TramaWeb (`trama-web archivo.trama`): un servidor HTTP que sirve el documento como página web (ver [web/README.md](web/README.md)).

## Organización del código

El código se agrupa en tres capas, cada una compilada como una biblioteca de CMake, más TramaWeb y el puente con Kintsugi:

| Capa | Objetivo | Archivos | Dependencias |
|------|----------|----------|--------------|
| Lenguaje | `trama_core` | `markup.c`, `markup_parser.c`, `actions.c`, `layout_bytecode.c`, `theme.c` | ninguna (solo libc) |
| Interfaz | `trama_ui` | `page.c`, `ui.c`, `clay_impl.c`, `media.c`, `video.c` | `trama_core`, Clay, ThorVG, FFmpeg (opcional) |
| Aplicación | `trama_app` | `app.c`, `renderer_thorvg.c`, `png_writer.c` | `trama_ui`, SDL2 |
| Web | `trama_web`, `trama-web` | `web/` | `trama_ui` (sin SDL) |
| Kintsugi | `trama_documento`, `trama_kintsugi`, plugin `trama` | `bindings/kintsugi/` | `trama_app`, VM (solo el plugin) |

- `src/markup.c` y `src/markup_parser.c`: lexer, árbol de nodos y parser Lemon (generado desde `parser/markup_parser.y`).
- `src/actions.c`: contexto de variables y lenguaje de acciones de los eventos.
- `src/layout_bytecode.c`: compila el árbol validado a instrucciones compactas para el layout.
- `src/theme.c`: carga y mantiene la personalización global de colores.
- `src/page.c`: carga, validación y cambio entre documentos `.trama`.
- `src/ui.c`: estilos, eventos y conversión del árbol a comandos de Clay.
- `src/clay_impl.c`: única unidad que compila la implementación de Clay.
- `src/app.c`: ventana SDL, ciclo de eventos y coordinación de frames.
- `src/media.c`: carga de imágenes (PNG, JPEG, WebP, SVG) y videos; la web usa su propio cargador.
- `src/video.c`: reproductor con FFmpeg (un hilo de decodificación por video, audio mezclado a 48 kHz).
- `src/renderer_thorvg.c`: medición de texto y renderizado de Clay con ThorVG, escalado para pantallas HiDPI.
- `src/png_writer.c`: capturas en PNG, BMP o QOI.
- `cmake/ThorVG.cmake`: usa ThorVG del sistema (`thorvg-1`) o descarga la versión 1.1.4 y la compila.
- `web/`: TramaWeb, servidor web de documentos `.trama`.
- `include/`: encabezados públicos e interfaces entre módulos.
- `tests/`: pruebas de las bibliotecas (`ctest`). Los ejemplos están en `ejemplos/trama` y las pruebas con scripts `.pt` en `tests/trama-scripts` (en la raíz de Kintsugi).
- `libs/clay/`: copia de Clay (`clay.h` y su licencia); no se modifica.

Los archivos `.trama` siguen siendo el formato editable. Antes de renderizar, Trama los compila a un bytecode interno de operaciones de apertura, dibujo y cierre de elementos; el intérprete consume ese programa para construir el layout.

## Sintaxis inicial

```html
<ui background="#121417" padding="36" gap="20">
  <context contador="0" nombre="Trama"/>
  <text size="32" color="#F0F3F7">Hola, Trama</text>
  <button onclick="inc contador">Sumar</button>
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

Etiquetas: `ui`, `column`, `row`, `grid`, `scroll`, `spacer`, `separator`, `text`, `button`, `input`, `context`, `rect`, `image` y `video`. Los colores aceptan `#RRGGBB` o `#RRGGBBAA`; las dimensiones de contenedores aceptan números, `fill` o `auto`, mientras que `rect` e `image` usan dimensiones numéricas. `<image>` lee PNG, JPEG, WebP y SVG (el SVG se dibuja como vectores, nítido a cualquier escala) desde una ruta relativa al documento `.trama`; cambia `images/trama.png` del fragmento por una imagen existente. Si omites el ancho o el alto, conserva la proporción original. `fit="contain|cover|fill"` controla el ajuste dentro de las dimensiones indicadas. `<grid columns="N">` distribuye sus hijos por filas (de 1 a 64 columnas); `gap` controla el espacio entre filas y elementos. `<spacer>` acepta `width` y `height` para reservar o expandir espacio. `<separator>` admite `orientation="horizontal|vertical"`, `thickness` y `color`. Cada contenedor `<scroll>` permite desplazamiento vertical con rueda o arrastre y muestra una barra proporcional cuando su contenido desborda. `<context>` declara variables compartidas; `bind` las conecta con texto o campos de entrada. `underline` y `selectable` habilitan subrayado y selección/copia de texto. Para seleccionar una parte de un `<text selectable="true">`, arrastra sobre el contenido; `Ctrl+A` selecciona todo el texto activo y `Ctrl+C` lo copia. En `<input>` se puede escribir, borrar, seleccionar todo, copiar y pegar; al hacer clic, el borde y el cursor indican que el campo está enfocado.

Los contenedores (`column`, `row`, `grid`, `scroll`) y los botones admiten `radius` (esquinas redondeadas) y `border="color"` (borde de 1 px que sigue las esquinas). `align="left|center|right"` y `valign="top|center|bottom"` colocan los hijos dentro de `ui`, `column`, `row`, `scroll` y `button` (por ejemplo, el texto centrado de un botón). Un contenedor sin `width`/`height` ocupa todo el espacio disponible (`fill`); usa `height="auto"` para que se ajuste a su contenido, como una tarjeta o una etiqueta.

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

## Utilidades de estilo (como Tailwind CSS)

Los estilos también se escriben como atributos sin valor, sin `class`:

```html
<row p-4 gap-2 bg-surface rounded-xl items-center border>
  <rect size-10 rounded-full bg-primary/>
  <text text-lg text-muted>Hola</text>
</row>
```

Cada utilidad se convierte, al crear el nodo, en el atributo de siempre (`p-4` es `padding="16"`): valen en `.trama`, en los scripts y en TramaWeb. Un atributo escrito con su nombre (`padding="8"`) gana a la utilidad; entre utilidades, gana la última. En un script se aplican o no con un booleano: `<button bg-primary={activa} bg-surface={!activa}>`.

| Utilidad | Atributo |
|---|---|
| `p-N`, `gap-N` | `padding`, `gap`: N × 4 px (`p-2.5` = 10, `p-px` = 1, `p-[18]` = 18) |
| `w-N`, `h-N`, `size-N` | `width`, `height` (o los dos): `full` = fill, `auto`/`fit` = auto, `[300]` |
| `bg-COLOR` | `background` (en `<rect>` y `<separator>`, `color`) |
| `text-COLOR`, `text-xs`…`text-9xl`, `text-[20]` | `color` o `size` (xs 12, sm 14, base 16, lg 18, xl 20, 2xl 24…) |
| `border`, `border-COLOR` | borde de 1 px del color del tema o del dado; en `<separator>`, `border-2` es el grosor |
| `rounded`, `rounded-{none,sm,md,lg,xl,2xl,3xl,full}`, `rounded-[10]` | `radius` |
| `flex-row`, `flex-col` | `direction` |
| `items-{start,center,end}`, `justify-{start,center,end}` | `align`/`valign` según la dirección (items: eje cruzado; justify: el principal) |
| `center` | `align="center" valign="center"` |
| `grid-cols-N`, `object-{contain,cover,fill}` | `columns`, `fit` |
| `underline`, `select-text`, `vertical` | `underline`, `selectable`, `orientation` |

COLOR es un color del tema (`primary`, `surface`, `muted`…), `white`, `black`, `transparent` o `[#ff8800]`, con opacidad opcional: `bg-primary/50`. Los colores del tema se resuelven al dibujar, así que cambian con el tema. Los prefijos `sm: md: lg: xl: 2xl:` funcionan igual que con los atributos (`md:flex-col`, `lg:p-8`). Una utilidad que no existe o que la etiqueta no acepta es un error con su nombre (`this utility does not apply to <text>: 'p-4'`).

## Video

`<video src="intro.mp4" width="640" height="360"/>` reproduce MP4, WebM, MKV, MOV y OGV (los códecs que tenga FFmpeg: H.264, VP8, VP9, AV1...), con sonido. `width` y `height` son obligatorios y numéricos (admiten variantes como `md:width`). Atributos:

- `autoplay="true|false"` (por defecto `true`): empieza solo. Con `false` se ve el primer cuadro.
- `loop="true"`: vuelve a empezar al terminar.
- `muted="true"`: sin sonido.
- `controls="true|false"` (por defecto `true`): un clic pausa o reanuda, y en pausa se ve un botón de reproducir. Al terminar, otro clic lo reinicia.
- `fit="contain|cover|fill"`, como en `<image>`, y los eventos de siempre (`onclick`...).

Ejemplo completo: `kintsugiCli ejemplos/trama/media.trama` (o `trama-web ejemplos/trama/media.trama` para verlo en el navegador).

```html
<video src="media/intro.webm" width="640" md:width="960" height="360" fit="cover" loop="true" muted="true"/>
```

## Pantallas HiDPI y rendimiento

En pantallas de alta densidad la ventana dibuja con los píxeles reales (texto y SVG nítidos) y el layout sigue en puntos lógicos. `TRAMA_SCALE=2` fuerza una escala (de 0.5 a 4). ThorVG dibuja con varios hilos; `TRAMA_THREADS=N` cambia cuántos (por defecto, los núcleos menos uno, hasta 4; `0` dibuja en el hilo principal).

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

Los elementos visuales admiten `id` y eventos: `onclick`, `onhover`, `onwheel`, `onmousedown`, `onmouseup`, `onkeydown`, `onkeyup` y `onresize` (en `<ui>`). Los botones muestran estados de hover y presión definidos por el tema. Si no defines `color` en un botón, Trama elige entre `button_text` y `text` el color con mejor contraste respecto al fondo; un `color` explícito siempre tiene prioridad. Los campos aceptan movimiento del cursor con flechas, `Home`/`End`, selección con `Shift` + flechas, `Ctrl+A`, copiar, pegar, `Backspace` y `Delete`; el cursor también puede colocarse con un clic. Los atributos de evento ejecutan `set variable = expresion`, `toggle variable`, `inc variable`, `dec variable`, `emit texto_o_variable` y `render ruta.trama`. `render` carga otro documento en la misma ventana y resuelve la ruta relativa al archivo actual; por ejemplo, `<button onclick="render pages/about.trama">Acerca de</button>`. También admiten condicionales `if (condicion) { acciones } else { acciones }`, que pueden anidarse; las condiciones comparan expresiones numéricas con `==`, `!=`, `<`, `<=`, `>` o `>=`, y aceptan variables booleanas. Las acciones se encadenan con `;`; las expresiones numéricas aceptan `+`, `-`, `*`, `/` y paréntesis. Usa `--check` para validar también nombres de variables y acciones antes de abrir la ventana.

Para crear subpáginas dentro de una misma pantalla, declara `<outlet id="ajustes" src="settings/general.trama" width="fill" height="fill"/>` dentro de un contenedor. `src` y las rutas de navegación son relativas al documento que contiene el outlet. Usa `navigate ajustes settings/appearance.trama` en un evento para cambiar el contenido sin reemplazar la página principal; cada subpágina visitada conserva su propio contexto mientras siga abierta. `render` continúa reemplazando la página completa. El ejemplo `ejemplos/trama/pages/settings.trama`, enlazado desde `ejemplos/trama/basic.trama`, muestra un menú adaptable con paneles de ajustes embebidos.

En el texto de un documento `.trama`, `<` empieza una etiqueta: para escribirlo se usa `&lt;` (y `&gt;`, `&amp;`, `&quot;`), como en HTML. `trama.markup` los escribe así para que el resultado se pueda volver a leer. En los scripts no hace falta: `{"<"}`.

Haz clic derecho en la ventana para abrir un menú contextual dentro de la propia ventana: desde ahí puedes activar el inspector y ajustar o restablecer la opacidad. Con el inspector activo, haz clic en un elemento para ver su etiqueta, línea, id y atributos en un panel; ese clic inspecciona el elemento en vez de activar sus acciones.

## Compilar y ejecutar

Trama se compila con Kintsugi. ThorVG se usa del sistema si está instalado y, si no, CMake lo descarga y lo compila. La ventana necesita SDL2 (sin SDL2 solo se compila TramaWeb) y el video, FFmpeg (`libavformat`, `libavcodec`, `libswscale`, `libswresample`); sin FFmpeg Trama funciona igual, pero `<video>` da un error al abrir el documento (`-DTRAMA_WITH_VIDEO=OFF` lo desactiva a propósito). Desde la raíz de Kintsugi:

```sh
cmake --preset debug-asan && cmake --build --preset debug-asan
ctest --preset debug-asan

kintsugiCli ejemplos/trama/basic.trama --size 1280x720
kintsugiCli ejemplos/trama/basic.trama --theme kit/Trama/themes/nord.conf
kintsugiCli ejemplos/trama/basic.trama --check  # solo valida
kintsugiCli ejemplos/trama/basic.trama --frames 3 --capture captura.png
kintsugiCli ejemplos/trama/basic.trama --screen  # pantalla completa; sin escritorio, con KMS/DRM
```

`--screen` (y `trama.screen` en los scripts) abre el documento a pantalla
completa. Si no hay escritorio (ni `DISPLAY` ni `WAYLAND_DISPLAY`), dibuja
directo en la tarjeta gráfica con KMS/DRM, sin X ni Wayland: desde una
consola de texto, un kiosco o un instalador. `Ctrl+Q` la cierra. Ver
[Trama en los scripts](bindings/kintsugi/README.md#sin-escritorio-tramascreen).

`kintsugiCli archivo.trama` abre el documento sin iniciar la VM. Sin `--size`, la ventana se abre maximizada y es redimensionable. `--capture archivo.png` guarda el último frame al cerrar la ventana (el formato sale de la extensión: PNG, BMP o QOI; la captura tiene los píxeles reales de la pantalla, el doble en una pantalla HiDPI con escala 2); junto con `--frames N` sirve para capturar una pantalla sin intervenir. Desde un script `.pt` se usa la opción `captura` de `trama.window` o las variables `TRAMA_FRAMES` y `TRAMA_CAPTURE`.

Los documentos `.trama` se leen al abrirlos: se pueden editar y volver a abrir sin recompilar. La ventana abierta no se recarga automáticamente.

El parser C (`src/markup_parser.c`) está generado desde `parser/markup_parser.y`; para regenerarlo, desde `kit/Trama`:

```sh
lemon -dsrc -T/ruta/a/lempar.c parser/markup_parser.y
```

## Personalización de colores

El tema se arma por capas; cada una cambia solo lo que dice:

1. El tema por defecto.
2. El de la app: `trama.window(App, {theme: "nord"})` (un preset o un archivo `.conf`).
3. El del usuario, que manda sobre la app: `--theme` (un preset o un archivo), si no `TRAMA_THEME`, si no `$XDG_CONFIG_HOME/trama/theme.conf` (o `~/.config/trama/theme.conf`).

El del usuario se cambia con `kintsugiCli theme`, y **las ventanas abiertas lo aplican al momento** (revisan el archivo cada medio segundo; si a medio guardar no vale, se queda el de antes):

```sh
kintsugiCli theme                       # el tema actual y los presets
kintsugiCli theme set light             # un preset
kintsugiCli theme set primary "#ff8800" # un color (o un tamaño: text_size 20)
kintsugiCli theme unset primary         # vuelve al del preset
kintsugiCli theme reset                 # borra el tema del usuario: cada app usa el suyo
```

El archivo es de líneas `clave=valor`. `preset` elige la base; el resto de las claves cambian un color (`#RRGGBB` o `#RRGGBBAA`) o un tamaño:

```conf
preset=nord
primary=#ff8800
```

Presets oscuros: `default`, `dracula`, `nord`, `tokyo-night`, `catppuccin-mocha` y `solarized-dark`. Claros: `light`, `catppuccin-latte` y `solarized-light`. Hay archivos listos en `themes/` (`kintsugiCli ejemplos/trama/basic.trama --theme kit/Trama/themes/nord.conf`).

Los colores base son `canvas`, `text`, `muted`, `surface`, `primary`, `secondary`, `accent`, `success`, `warning`, `danger` y `border`. Los de botones, campos, menús e inspector salen de ellos (al cambiar `primary` cambian también `button`, `button_hover`...; el texto de los botones es el claro o el oscuro del tema, el que más contraste). También se pueden cambiar uno a uno: `button_text`, `input_text`, `input_placeholder`, `context_header`, `context_text`, `context_text_hover`, `inspector_title`, `inspector_line`...

**El texto siempre se lee.** Al dibujar, cada texto (también el de botones y campos) se compara con el fondo que tiene realmente detrás: el de su contenedor, mezclado con los de debajo si es transparente. Si el contraste es menor de 3:1 (por ejemplo `text-primary` sobre `bg-primary`, o el texto claro de un tema oscuro sobre `bg-warning`), se aclara u oscurece conservando su tono hasta llegar a 4,5:1. Lo hacen la ventana y TramaWeb (`trama_color_readable` en `theme.c`). Además, los presets cumplen unos mínimos que comprueba `TramaThemeTests`: texto sobre `canvas` y `surface` de 4,5:1, `muted` de 3:1 y `secondary` distinguible de `surface`.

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
