#!/bin/sh
# Variantes de plugin elegidas con el import (!# import "tramaweb").
# uso: run.sh <kintsugictl> <esta carpeta>
set -u
CTL=$1; SRC=$2
export ASAN_OPTIONS="${ASAN_OPTIONS:-}:detect_leaks=0" VM_LOG_LEVEL=ERROR
unset KINTSUGI_TRAMA
fails=0
ok()  { printf '  ok   %s\n' "$1"; }
bad() { printf '  MAL  %s\n' "$1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

# En la carpeta de compilación no hay libtramaweb.so: se dice qué falta.
out=$("$CTL" "$SRC/tramaweb.pz" 2>&1); r=$?
check "sin el plugin: error y código 1" '[ $r -eq 1 ] && echo "$out" | grep -q "libtramaweb.so does not exist"'
# --trama manda sobre el import: corre con la Trama de siempre.
out=$("$CTL" --trama trama "$SRC/tramaweb.pz" 2>&1); r=$?
check "--trama manda sobre el import" '[ $r -eq 0 ] && echo "$out" | grep -q "trama: true"'
# La variante va en el .kbc.
"$CTL" -i -o "$TMP/t.kbc" "$SRC/tramaweb.pz" > /dev/null 2>&1
out=$("$CTL" "$TMP/t.kbc" 2>&1); r=$?
check "el .kbc guarda la variante" '[ $r -eq 1 ] && echo "$out" | grep -q "libtramaweb.so"'
exit $fails
