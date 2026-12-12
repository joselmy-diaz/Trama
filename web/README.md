# TramaWeb

TramaWeb sirve un documento `.trama` como página web. Es un programa aparte
(`trama-web`) que no usa SDL, ThorVG para dibujar ni la VM: el navegador dibuja
con HTML y CSS, y el servidor ejecuta Trama (contexto, acciones, `render`,
`navigate`, `<outlet>`, atributos responsive).

```sh
trama-web ejemplos/trama/basic.trama                 # http://127.0.0.1:8080/
trama-web --port 3000 --theme kit/Trama/themes/nord.conf app.trama
trama-web --host 0.0.0.0 app.trama                   # visible desde otras máquinas
trama-web --check app.trama                          # solo valida
```

Opciones: `--host`, `--port` (`0` elige uno libre), `--theme`,
`--max-sessions N` (visitantes en memoria, 200 por defecto),
`--idle-timeout SEG` (30 minutos por defecto), `--check`, `-q` (sin registro
de peticiones) y `-h`.

## Cómo funciona

- Cada visitante tiene su propia sesión (cookie `trama_session`, `HttpOnly`,
  `SameSite=Strict`) con su copia del documento y su contexto. Si se llena,
  se olvida la sesión que lleva más tiempo sin usarse; una página con la
  sesión vencida se recarga sola.
- El servidor convierte el árbol a HTML con cajas flex que imitan el layout de
  Clay (`fill` crece, `auto` se ajusta, un número es fijo).
- Los eventos (`onclick`, `onhover`, `onmousedown`, `onmouseup`, `onwheel`,
  `onkeydown`, `onkeyup`, `onresize` y lo que se escribe en `<input>`) se
  envían con `POST /_trama/event`. El servidor ejecuta la acción y responde
  con el HTML nuevo; el cliente solo cambia lo que difiere, así que no se
  pierden el foco, el texto que se está escribiendo, el desplazamiento de los
  `<scroll>` ni la reproducción de los `<video>`.
- Cada respuesta lleva una versión (`X-Trama-Render`). Un evento que viene de
  un HTML viejo (otra pestaña con la misma sesión) no se ejecuta: el cliente
  recibe la página actual.
- Los atributos `sm:`, `md:`... usan el ancho de la ventana del navegador.
- `<image>` y `<video>` los carga el navegador desde `/_trama/file/...` (con
  rangos de bytes, para poder adelantar los videos). Si el navegador no deja
  reproducir con sonido sin un clic, el video empieza silenciado.

## Seguridad

- Por defecto solo escucha en `127.0.0.1`. Para publicarlo en Internet, ponlo
  detrás de un proxy con HTTPS (nginx, Caddy): TramaWeb habla HTTP sin cifrar.
- Solo se sirven archivos multimedia y fuentes de la carpeta del documento (y
  sus subcarpetas), nunca el `.trama` ni nada fuera de ella, aunque haya
  enlaces simbólicos.
- Los eventos exigen la cabecera `X-Trama: 1`; con la cookie `SameSite` y la
  comprobación CORS del navegador, otra web no puede mandarlos en nombre de un
  visitante.
- Todo el texto del documento y del contexto se escapa en el HTML. La página
  lleva `Content-Security-Policy` sin scripts en línea.
- Límites: cabeceras de 16 KB, cuerpo de 64 KB, 128 conexiones a la vez,
  15 s de espera por conexión y 64 elementos por evento.

## Diferencias con la ventana

- Las fuentes son las del navegador (o la del tema si el navegador la tiene).
- No hay menú contextual ni inspector: usa las herramientas del navegador.
- Las barras de `<scroll>` y los controles de `<video>` son los del navegador.

## Código

- `src/web_app.c`: sesiones, conversión a HTML y eventos.
- `src/web_server.c`: HTTP/1.1, un hilo por conexión.
- `src/web_client.c`: el CSS y el JavaScript del navegador.
- `src/web_buffer.c`: texto que crece y escapes de HTML y URL.
- `src/main.c`: el programa `trama-web`.
- `tests/web_test.c` (`TramaWebTests`): HTML, eventos, sesiones y el servidor
  real por sockets. Usa los documentos `web_app.trama` y `web_page2.trama` de
  `kit/Trama/tests/`.

La API en C está en `include/trama_web.h`: se puede incrustar el servidor en
otro programa (`trama_web_app_create` + `trama_web_server_start`).
