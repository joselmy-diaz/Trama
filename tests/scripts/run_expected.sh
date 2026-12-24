#!/bin/bash
# Compila y ejecuta cada .pz de este directorio con el ctl y compara su salida
# con el .esperado del mismo nombre. Falla también si el log tiene errores.
# Las subcarpetas (módulos que usan los .pz) se copian pero no se ejecutan.
# uso: run_expected.sh <kintsugictl> <carpeta con los .pz>
set -u
ctl="$1"; SRC="$2"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
export ASAN_OPTIONS="${ASAN_OPTIONS:-}:detect_leaks=0"
export VM_LOG_LEVEL=WARN
# Quita los colores y los mensajes propios del ctl (no las líneas con sangría
# del programa, que pueden empezar con espacios).
limpiar() {
    sed 's/\x1b\[[0-9;]*m//g' |
    grep -vE '^\s*$|^(=|🚀|✅|📦|  ✓|Stack|   (Buffer size|Stack capacity|PC:|\(stack vacio\)|\[[0-9]+\]:|\.\.\.))'
}
for dir in "$SRC"/*/; do [ -d "$dir" ] && cp -r "$dir" "$WORK/"; done
fallos=0
for pz in "$SRC"/*.pz; do
    nombre="$(basename "$pz" .pz)"
    cp "$pz" "$WORK/"
    (cd "$WORK" && timeout 60 "$ctl" "$nombre.pz" > "$nombre.out" 2> "$nombre.err")
    salida=$?
    limpiar < "$WORK/$nombre.out" > "$WORK/$nombre.txt"
    if ! diff -u "$SRC/$nombre.esperado" "$WORK/$nombre.txt"; then
        echo "FALLO: $nombre"; fallos=$((fallos + 1))
    elif [ $salida -ne 0 ] || grep -qE "Sanitizer|runtime error:" "$WORK/$nombre.err" "$WORK/$nombre.out"; then
        echo "FALLO: $nombre salió con $salida"; tail -n 40 "$WORK/$nombre.err"
        fallos=$((fallos + 1))
    elif grep -q "ERROR" "$WORK/$nombre.err" "$WORK/$nombre.out"; then
        echo "FALLO: $nombre tiene errores en el log"; grep ERROR "$WORK/$nombre.err" "$WORK/$nombre.out"
        fallos=$((fallos + 1))
    else
        echo "ok: $nombre"
    fi
done
exit $fallos
