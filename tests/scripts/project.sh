#!/bin/sh
# Lo que Trama añade a kintsugictl: un proyecto recién creado con su plantilla se abre sin
# errores ni avisos, y la orden theme.
# uso: project.sh <kintsugictl>
set -u
CTL=$1
TMP=$(mktemp -d "${TMPDIR:-/tmp}/trama-project.XXXXXX"); trap 'rm -rf "$TMP"' EXIT
cd "$TMP" || exit 1
"$CTL" init app --template window --module > init.log 2>&1 || { cat init.log; exit 1; }
for f in app/main.pz app/tools/list_data.pz; do
    out=$("$CTL" "$f" 2>&1) || { echo "$f: $out"; exit 1; }
    case "$out" in *❌*|*Warning*|*ERROR*) echo "$f: $out"; exit 1;; esac
done
echo "init: the app opens"
# El tema de la app se busca junto al programa, no en la carpeta desde la que se abre.
mkdir -p themed && echo "text=#ffffff" > themed/app.conf
echo '!# import "trama"
console.log(trama.window(() => <text>hi</text>, {theme: "app.conf"}));' > themed/main.pz
out=$("$CTL" themed/main.pz 2>&1); [ "$out" = "true" ] || { echo "theme of the app: $out"; exit 1; }
mv themed/app.conf .
"$CTL" themed/main.pz 2>&1 | grep -q "Could not open the theme" || { echo "theme of the app: found in another folder"; exit 1; }
export XDG_CONFIG_HOME="$TMP/config"
fail() { echo "theme: $1"; exit 1; }
"$CTL" theme set nord > theme.log 2>&1 && grep -qx "preset = nord" config/trama/theme.conf || { cat theme.log; fail "set"; }
[ "$("$CTL" theme path)" = "$TMP/config/trama/theme.conf" ] || fail "path"
"$CTL" theme --help | grep -qF "  kintsugictl theme set PRESET" || fail "--help"
! "$CTL" theme set no-such-preset > theme.log 2>&1 && grep -q "Unknown preset" theme.log || fail "a preset that does not exist"
"$CTL" theme reset > /dev/null && [ ! -e config/trama/theme.conf ] || fail "reset"
echo "theme: ok"
