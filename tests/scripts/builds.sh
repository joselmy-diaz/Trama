#!/bin/sh
# Otra compilación de Trama (libtrama-lite.so) junto a la normal.
# uso: builds.sh <kintsugictl> <libtrama.so> <documento.trama>
set -u
CTL=$1; LIBRARY=$2; DOC=$3
export VM_LOG_LEVEL=ERROR
unset KINTSUGI_USE
fails=0
check() { if eval "$2"; then echo "  ok   $1"; else echo "  MAL  $1"; echo "$out"; fails=$((fails + 1)); fi; }
TMP=$(mktemp -d "${TMPDIR:-/tmp}/trama-builds.XXXXXX"); trap 'rm -rf "$TMP"' EXIT
export XDG_CONFIG_HOME="$TMP/config" KINTSUGI_PLUGIN_PATH="$TMP/plugins"
mkdir "$TMP/plugins"
cp "$LIBRARY" "$TMP/plugins/libtrama.so"; cp "$LIBRARY" "$TMP/plugins/libtrama-lite.so"
cp "$(dirname "$LIBRARY")/trama.plugin" "$TMP/plugins/"; cp "$TMP/plugins/trama.plugin" "$TMP/plugins/trama-lite.plugin"
printf '!# import "trama"\n!# import "fs"\nvar x = trama.parse("<ui/>");\nfor (l in fs.lines("/proc/self/maps")) { if (l.includes("libtrama") && l.includes("r-x")) { console.log(l.split("/").pop()); } }\n' > "$TMP/which.pz"

out=$("$CTL" "$TMP/which.pz" 2>&1);                         check "la de siempre" '[ "$out" = libtrama.so ]'
out=$("$CTL" --use trama=trama-lite "$TMP/which.pz" 2>&1);  check "--use" '[ "$out" = libtrama-lite.so ]'
out=$("$CTL" --use trama=trama-lite --check "$DOC" 2>&1);   check "también para un documento" 'echo "$out" | grep -q "Valid document"'
out=$("$CTL" plugin use trama trama-lite 2>&1);             check "se guarda" 'echo "$out" | grep -q "libtrama-lite.so"'
out=$("$CTL" "$TMP/which.pz" 2>&1);                         check "y es la que se usa" '[ "$out" = libtrama-lite.so ]'
out=$("$CTL" plugin trama 2>&1);                            check "dice cuál es y qué sabe hacer" 'echo "$out" | grep -q "window,screen,svg" && echo "$out" | grep -q "\* trama-lite"'
exit $fails
