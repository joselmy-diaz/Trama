#!/bin/sh
# Un proyecto recién creado (kintsugictl init) se abre sin errores ni avisos.
# uso: project.sh <kintsugictl>
set -u
CTL=$1
TMP=$(mktemp -d "${TMPDIR:-/tmp}/trama-project.XXXXXX"); trap 'rm -rf "$TMP"' EXIT
cd "$TMP" || exit 1
"$CTL" init app --module > init.log 2>&1 || { cat init.log; exit 1; }
for f in app/main.pz app/tools/list_data.pz; do
    out=$("$CTL" "$f" 2>&1) || { echo "$f: $out"; exit 1; }
    case "$out" in *❌*|*Warning*|*ERROR*) echo "$f: $out"; exit 1;; esac
done
echo "init: the app opens"
