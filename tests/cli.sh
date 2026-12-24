#!/usr/bin/env bash
# Prueba del programa `trama` (src/cli.c), sin escritorio.
# Uso: tests/cli.sh PROGRAMA CARPETA_DE_TRAMA
set -u

trama=$1
root=$2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy XDG_CONFIG_HOME="$tmp/config"
unset TRAMA_THEME
failures=0

fail() {
    echo "FALLO: $1"
    sed 's/^/    /' "$tmp/out" "$tmp/err"
    failures=$((failures + 1))
}

# run CÓDIGO ARGS...: lo ejecuta y comprueba el código de salida.
run() {
    local expected=$1 status=0
    shift
    timeout 60 "$trama" "$@" >"$tmp/out" 2>"$tmp/err" || status=$?
    [ "$status" -eq "$expected" ] || fail "trama $* salió con $status (se esperaba $expected)"
}

# has out|err TEXTO: la última ejecución lo escribió ahí.
has() {
    grep -qF -- "$2" "$tmp/$1" || fail "falta en std$1: $2"
}

# rejects TEXTO ARGS...: sale con 1 y lo explica en stderr, sin nada en stdout.
rejects() {
    local text=$1
    shift
    run 1 "$@"
    has err "$text"
    [ ! -s "$tmp/out" ] || fail "trama $* escribió el error en stdout"
}

basic="$root/examples/basic.trama"

# Ayuda y versión
run 0 --help; has out "usage:"; has out "--max-fps"
run 0 -h; has out "usage:"
run 0 --version; has out "trama "

# Todos los ejemplos
examples=0
while IFS= read -r -d '' file; do
    run 0 "$file" --size 640x480 --frames 3
    run 0 "$file" --check; has out "Valid document"
    examples=$((examples + 1))
done < <(find "$root/examples" -name '*.trama' -print0)
[ "$examples" -gt 0 ] || { echo "FALLO: no hay ejemplos en $root/examples"; failures=$((failures + 1)); }

# Documentos que no valen
echo '<ui><text>sin cerrar</ui>' >"$tmp/bad.trama"
rejects "bad.trama" "$tmp/bad.trama" --check
rejects "could not read the file" "$tmp/missing.trama"

# Captura (con las demás opciones de ventana)
run 0 --theme nord --size 320x200 --max-fps 120.5 --screen --frames 2 --capture "$tmp/x.png" -- "$basic"
[ "$(head -c 4 "$tmp/x.png" 2>/dev/null | tail -c 3)" = PNG ] || fail "--capture no creó un PNG"

# Tema del usuario
conf="$XDG_CONFIG_HOME/trama/theme.conf"
run 0 theme path; has out "$conf"
run 0 theme list; has out "nord"
run 0 theme; has out "not created"
run 0 theme set nord; grep -qx "preset = nord" "$conf" || fail "theme set no guardó el preset"
run 0 theme set primary "#ff8800"; grep -qx "primary = #ff8800" "$conf" || fail "theme set no guardó el color"
run 0 theme; has out "* nord"
run 0 theme unset primary; ! grep -q primary "$conf" || fail "theme unset no quitó el color"
rejects "Unknown preset" theme set no-such-preset
run 0 theme --help; has out "  trama theme set PRESET"
! grep -q kintsugictl "$tmp/out" || fail "la ayuda de theme nombra kintsugictl"
run 0 theme reset; [ ! -e "$conf" ] || fail "theme reset no borró el archivo"

# Errores de las opciones
rejects "No file to open"
rejects "No file to open" --check
rejects "Unknown option" "$basic" --chek
rejects "Only one file" "$basic" "$basic"
for option in --theme --size --frames --capture --max-fps; do
    rejects "$option needs a value" "$basic" "$option"
    rejects "$option expects" "$basic" "$option" ""
done
for value in 640 640x 0x480 -1x480 640x480x2 640X480 99999x480 abc; do
    rejects "--size expects" "$basic" --size "$value"
done
for value in 0 -1 3.5 3a " 3" 99999999999999999999999; do
    rejects "--frames expects" "$basic" --frames "$value"
done
for value in 0 -30 nan inf 0x10 30fps 1.2.3 .; do
    rejects "--max-fps expects" "$basic" --max-fps "$value"
done
rejects "no-such-theme" "$basic" --theme no-such-theme --check

# Sin Kintsugi
if ! ldd "$trama" >"$tmp/out" 2>"$tmp/err"; then
    fail "ldd no pudo leer el programa"
elif grep -qi 'libkintsugi\|datacore' "$tmp/out"; then
    fail "trama depende de Kintsugi"
fi

[ "$failures" -eq 0 ] || { echo "$failures fallos"; exit 1; }
echo "trama: todo bien ($examples ejemplos)"
