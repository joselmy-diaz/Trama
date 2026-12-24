# Ejemplos de Trama

Se ejecutan con `kintsugictl` desde la carpeta de Trama.

## `interfaces/` — scripts con Trama

Interfaces escritas dentro del script, con estado que se actualiza solo
([Trama en los scripts](../bindings/kintsugi/README.md)).

| Ejemplo | Qué muestra |
|---|---|
| `board.pz` | Tablero de tareas: barra lateral con filtros, tarjetas, formulario y lista ([captura](interfaces/board.png)). |
| `tasks.pz` | Lista de tareas mínima: componente, `trama.each`, `trama.watch` y `bind`. |
| `system-widget.pz` | Widget de escritorio: CPU, memoria, batería y tiempo encendido, leídos de `/proc` y `/sys` con `onframe`. Con `widget` en `trama.window`, en Hyprland sale como widget (flotante, en todos los escritorios, sin borde, en una esquina). |
| `glass.pz` | Ventana de cristal: `transparent` en `trama.window` y colores con opacidad; el escritorio (Hyprland) desenfoca lo de detrás. |
| `terminal.pz` | Emulador de terminal mínimo: la shell (o una orden) con el plugin `terminal` de KintsugiPlugins, su pantalla en `<text ansi font-mono>`, las teclas con `onkey` y el historial con Shift+RePág. |
| `terminal-tabs.pz` | Emulador de terminal con pestañas en una ventana transparente: la shell (o `-- orden`) con el plugin `terminal` de KintsugiPlugins, ajustada al tamaño de la ventana (`trama.measure`), copiar y pegar, historial con la rueda y tamaño de letra. Los atajos, al principio del archivo. |
| `code-colors.pz` | Editor con colores de sintaxis (`<textarea colors={...}>`, recalculados con `trama.watch`), pistas virtuales que no están en el archivo y salida de terminal con colores (`<text ansi>`). |
| `kanban.pz` | Tablero kanban con arrastrar y soltar (`draggable`, `ondrop`, `layout`). |
| `inputs.pz` | Un formulario con todos los `type` de `<input>`: números, fechas, contraseña, color, casillas y `range`. |
| `windows.pz` | Ventanas dentro de la ventana: se abren con un muelle, se arrastran, cambian de tamaño, y un diálogo con fondo oscuro. |
| `loading.pz` | Un botón que espera con `await` sin congelar la ventana. |
| `particles.pz` | Nubes de partículas en varias ventanas que se ven entre sí a través del módulo `space.pz` del demonio (hay que instalarlo: `kintsugictl install`). |

```sh
kintsugictl examples/interfaces/board.pz
```

## Documentos `.trama`

Se abren sin iniciar la VM; sus eventos usan las acciones de Trama (`set`,
`inc`, `render`, `navigate`...). `basic.trama` enlaza a las páginas de
`pages/`; `motion.trama` enseña el movimiento (`hover:`, `animate-*`) y
`media.trama`, imágenes y video.

```sh
kintsugictl examples/basic.trama --theme themes/nord.conf
```
