#!/bin/sh
# Formularios (bind a campos, tabulador, disabled, onChange) y ventanas grandes.
# uso: run.sh <kintsugictl> <esta carpeta>
set -u
CTL=$1; SRC=$2
export ASAN_OPTIONS="${ASAN_OPTIONS:-}:detect_leaks=0" VM_LOG_LEVEL=ERROR SDL_VIDEODRIVER=dummy
fails=0
check() { if eval "$2"; then printf '  ok   %s\n' "$1"; else printf '  MAL  %s\n' "$1"; fails=$((fails + 1)); fi; }
out=$(TRAMA_INPUT="$SRC/keys.txt" TRAMA_FRAMES=32 "$CTL" "$SRC/form.pz" 2>&1)
echo "$out"
check "tabulador, Intro, onChange y onSubmit" 'echo "$out" | grep -qx "close; change Bob; submit Bob; save Bob"'
check "bind escribe en los objetos" 'echo "$out" | grep -qxF "{address: {city: Lima}, name: Bob} [{title: first}, {title: X}]"'
printf '!# import "trama"\ntrama.window(() => <ui/>, {titulo: "a", title: "b", frames: 1});\n' > "${TMPDIR:-/tmp}/options.$$.pz"
out=$("$CTL" "${TMPDIR:-/tmp}/options.$$.pz" 2>&1); rm -f "${TMPDIR:-/tmp}/options.$$.pz"
check "una opción que no existe se dice" '[ "$(echo "$out" | grep -c "unknown option")" = 1 ] && echo "$out" | grep -q "trama.window: unknown option \"titulo\""'
out=$("$CTL" "$SRC/many.pz" 2>&1)
check "9000 elementos" '[ "$out" = "shown 3000" ]'
out=$("$CTL" "$SRC/many-clips.pz" 2>&1)
echo "$out" | head -3
check "800 elementos que recortan" '[ "$out" = "clipped 400" ]'
out=$("$CTL" "$SRC/overrides.pz" 2>&1)
echo "$out"
check "gana la última utilidad, como en un .trama" '[ "$(echo "$out" | grep -c " same$")" = 9 ] && [ "$(echo "$out" | grep -c " ok$")" = 10 ]'
check "un componente recibe sus props" 'echo "$out" | grep -q "border true, class p-1"'
out=$(TRAMA_INPUT="$SRC/modal.txt" TRAMA_FRAMES=58 "$CTL" "$SRC/modal.pz" 2>&1)
echo "$out"
check "un modal retiene el foco y lo devuelve" \
    'echo "$out" | grep -qx "open; inner; deep; close inner; inner; close inner; close; last"'
check "el campo del modal recibe el foco al abrirse" 'echo "$out" | grep -qx "name Ana"'
out=$(TRAMA_INPUT="$SRC/events.txt" TRAMA_FRAMES=16 "$CTL" "$SRC/events.pz" 2>&1)
echo "$out"
check "onwheel y onkey dicen cuánto y qué se pegó" 'echo "$out" | grep -qx "wheel 0 -2; paste copied true"'
check "trama.measure mide con la ventana abierta" 'echo "$out" | grep -qx "measure true true true true"'
check "trama.mouse y trama.copy, solo con la ventana abierta" 'echo "$out" | grep -qx "mouse 60 14 false true true"'
out=$(TRAMA_INPUT="$SRC/mouse.txt" TRAMA_FRAMES=20 "$CTL" "$SRC/mouse.pz" 2>&1)
check "sin onmousemove, solo el botón izquierdo" \
    '[ "$(echo "$out" | grep -E "^left mouse(down|up) 50,120 \[left\]")" = "$(echo "$out" | grep "^left ")" ] && [ "$(echo "$out" | grep -c "^left ")" = 2 ]'
echo "$out"
check "arrastrar: mover y soltar llegan a quien se pulsó, aunque el ratón esté fuera" \
    '[ "$(echo "$out" | grep -cxE "a (mousedown 11,10|mousemove 12,70|mousemove 13,75|mouseup 13,75) \[left\] ")" = 4 ]'
check "el ratón dice su botón y las teclas; la rueda, dónde" \
    'echo "$out" | grep -qxF "a mousedown 20,20 [right] ctrl" && echo "$out" | grep -qxF "a mouseup 20,20 [middle] " && echo "$out" | grep -qxF "a wheel 20,20 shiftalt"'
check "frame.focused" 'echo "$out" | grep -qx "focused true"'
out=$(TRAMA_INPUT="$SRC/routes.txt" TRAMA_FRAMES=36 "$CTL" "$SRC/routes.pz" 2>&1)
echo "$out"
check "rutas: onroute, redirección y Alt con las flechas" \
    '[ "$out" = "/start /notes/7 note 7 /start /notes/7 /old /new /notes/7" ]'
out=$(TRAMA_FRAMES=3 "$CTL" "$SRC/routes.pz#/notes/a%20b?x=1" 2>&1; KINTSUGI_ROUTE=/old TRAMA_FRAMES=3 "$CTL" "$SRC/routes.pz" 2>&1; KINTSUGI_ROUTE=bad TRAMA_FRAMES=3 "$CTL" "$SRC/routes.pz" 2>&1)
echo "$out"
check "rutas: la que dan desde fuera gana a la de la ventana" 'echo "$out" | grep -qxF "/notes/a%20b?x=1" && echo "$out" | grep -qx "/old /new"'
check "rutas: una que no vale avisa y se abre la de siempre" 'echo "$out" | grep -q "KINTSUGI_ROUTE: a route starts" && echo "$out" | grep -qx "/start"'
out=$(TRAMA_INPUT="$SRC/long-text.txt" TRAMA_FRAMES=24 "$CTL" "$SRC/long-text.pz" 2>&1)
echo "$out"
check "un texto largo no se corta" 'echo "$out" | grep -qx "long 2293 true"'
out=$(TRAMA_INPUT="$SRC/live-scroll.txt" TRAMA_FRAMES=24 "$CTL" "$SRC/live-scroll.pz" 2>&1)
echo "$out"
check "la barra de un scroll sigue al cambiar el programa" 'echo "$out" | grep -qx "clicked \[2, end\]"'
out=$(TRAMA_INPUT="$SRC/clip-scroll.txt" TRAMA_FRAMES=30 "$CTL" "$SRC/clip-scroll.pz" 2>&1)
echo "$out"
check "un scroll dentro de clip mide lo que el clip" 'echo "$out" | grep -qx "clicked \[1, end, below, footer, 1\]"'
out=$(TRAMA_INPUT="$SRC/focus_id.txt" TRAMA_FRAMES=30 "$CTL" "$SRC/focus_id.pz" 2>&1)
echo "$out"
check "con id, el foco sigue al campo aunque se rehagan los objetos" 'echo "$out" | grep -qx "typed hola"'
check "si el campo se quita, lo que se escribe después no va a otro" 'echo "$out" | grep -qx "changes 4 left B"'
out=$(TRAMA_INPUT="$SRC/types.txt" TRAMA_FRAMES=48 "$CTL" "$SRC/types.pz" 2>&1)
echo "$out"
check "cada type guarda un valor de su tipo" \
    'echo "$out" | grep -qxF "{age: 99, day: 2026-01-24, mail: ana@mail, ok: true, pass: s3cret, price: 3.5, tint: #ff8800, volume: 0.5}"'
check "e.value lleva su tipo, y e.valid" \
    'echo "$out" | grep -qxF "age 99 number true; ok true boolean true; volume 10 number true; volume 0 number true; volume 0.5 number true; mail ana@mail string false"'
check "un type o un min que no vale se dice" \
    '[ "$(echo "$out" | grep -cE "must be text, password|is only for <input>|like 2026-01-31|greater than")" = 4 ]'
out=$(TRAMA_INPUT="$SRC/types_mouse.txt" TRAMA_FRAMES=24 "$CTL" "$SRC/types_mouse.pz" 2>&1)
echo "$out"
check "range, casilla y contraseña con el ratón" 'echo "$out" | grep -qx "volume 51 number 3 ok false pass ñandXú"'
check "e.field: el range con el foco también es un campo" 'echo "$out" | grep -qxF "fields [false, true, true]"'
out=$(TRAMA_INPUT="$SRC/selection.txt" TRAMA_FRAMES=28 "$CTL" "$SRC/selection.pz" 2>&1)
echo "$out"
check "<selection>: qué se selecciona y qué deja de estarlo" \
    'echo "$out" | grep -qx "on file b; on file c; items file b,file c; items ; off file b; off file c"'
check "la selección de texto pasa de un <text> a otro" 'echo "$out" | grep -qx "copied First line 0 Second"'
out=$(TRAMA_INPUT="$SRC/scroll-to.txt" TRAMA_FRAMES=26 "$CTL" "$SRC/scroll-to.pz" 2>&1)
echo "$out"
check "trama.scroll y stick=bottom, con lo que añade el mismo evento" \
    'echo "$out" | grep -qx "clicked list 5, chat 39, list 40, chat 40"'
check "trama.scroll dice un id que no está y un uso que no vale" \
    '[ "$(echo "$out" | grep -cF "trama.scroll: there is no <scroll> with id \"nobody\"")" = 1 ] &&
     [ "$(echo "$out" | grep -cF "trama.scroll: usage: trama.scroll(\"id\", \"top\" | \"bottom\" | pixels)")" = 2 ]'
# Con un tercer argumento no está el plugin terminal: esa parte se salta.
[ $# -lt 3 ] || exit $fails
TERMINAL_LOG=$(mktemp); export TERMINAL_LOG
out=$(SHELL=/bin/sh TRAMA_MAX_FPS=30 TRAMA_INPUT="$SRC/terminal.txt" TRAMA_FRAMES=125 "$CTL" "$SRC/terminal.pz" 2>&1)
echo "$out"; cat "$TERMINAL_LOG"
check "una terminal en una ventana: tamaño, pestañas y cerrar" \
    '[ -z "$out" ] && [ "$(cut -d" " -f1 "$TERMINAL_LOG" | tr "\n" " ")" = "first second third " ] && \
     [ "$(cut -d" " -f2 "$TERMINAL_LOG" | sort -u | grep -c .)" -ge 2 ]'
TRAMA_MAX_FPS=30 TRAMA_INPUT="$SRC/copy.txt" TRAMA_FRAMES=60 "$CTL" "$SRC/terminal.pz" \
    -- 'echo copyme; read line; echo "got $line" > "$TERMINAL_LOG"; sleep 9' 2>&1
cat "$TERMINAL_LOG"
check "una terminal en una ventana copia y pega" '[ "$(cat "$TERMINAL_LOG")" = "got copyme" ]'
rm -f "$TERMINAL_LOG"
exit $fails
