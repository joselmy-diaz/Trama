#!/bin/sh
# kintsugictl check con las etiquetas de Trama: lo que dice de wrong.pz
# (wrong.expected) y que de right.pz no dice nada.
# uso: run.sh <kintsugictl> [--update]
cd "$(dirname "$0")" || exit 1
fails=0
out=$("$1" check wrong.pz 2>&1); code=$?
got=$(echo "$out" | grep '^❌')
[ "$2" = --update ] && echo "$got" > wrong.expected
if [ "$code" -ne 1 ] || [ "$got" != "$(cat wrong.expected)" ]; then
    echo "FAIL: wrong.pz (exit $code)"; echo "$got" | diff wrong.expected - ; fails=1
fi
out=$("$1" check right.pz 2>&1); code=$?
if [ "$code" -ne 0 ]; then echo "FAIL: right.pz has no errors, and check says:"; echo "$out"; fails=1; fi
# El mismo texto que al abrir la ventana.
for line in 'rect width="fill" height="10"' 'row colr="red"' 'row p-huge' 'text size="900"' 'row align="middle"'; do
    printf '!# import "trama"\nvar r = trama.validate(<%s/>);\nconsole.log(r.error);\n' "$line" > "${TMPDIR:-/tmp}/trama-check-$$.pz"
    window=$("$1" "${TMPDIR:-/tmp}/trama-check-$$.pz" 2>&1 | tail -1)
    check=$("$1" check "${TMPDIR:-/tmp}/trama-check-$$.pz" 2>&1 | sed -n 's/^❌ [^ ]*:2: //p')
    case "$window" in *"$check"*) [ -n "$check" ] || { echo "FAIL: check says nothing of <$line>"; fails=1; } ;;
        *) echo "FAIL: <$line>: the window says '$window' and check '$check'"; fails=1 ;; esac
done
rm -f "${TMPDIR:-/tmp}/trama-check-$$.pz"
[ $fails = 0 ] && echo "ok"
exit $fails
