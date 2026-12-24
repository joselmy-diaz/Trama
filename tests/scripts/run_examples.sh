#!/bin/sh
# Ejecuta cada .pz de una carpeta: ninguno puede decir ❌, salir con error ni
# dar un aviso de un sanitizer. De 4 en 4 (no dependen entre sí).
# uso: run_examples.sh <carpeta> <kintsugictl> [ARCHIVO.pz que se salta...]
DIR=$1; CTL=$2; export CTL
shift 2
SKIP=" $* "; export SKIP
ls "$DIR"/*.pz > /dev/null || exit 1
printf '%s\0' "$DIR"/*.pz | xargs -0 -n 1 -P 4 sh -c '
    case "$SKIP" in *" ${1##*/} "*) exit 0;; esac
    out=$("$CTL" "$1" 2>&1); r=$?
    [ $r -eq 0 ] || { echo "$1 (exit $r): $out"; exit 1; }
    case "$out" in *❌*|*Sanitizer*|*"runtime error:"*) echo "$1: $out"; exit 1;; esac' sh
