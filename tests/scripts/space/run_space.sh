#!/bin/sh
# Ventanas que se ven a través del módulo space.pz del demonio
# (examples/interfaces/space.pz, lo usa particles.pz): dos procesos se ven,
# una clave falsa no cambia nada, un script sin permiso no entra y
# particles.pz se abre sin errores.
# uso: run_space.sh <kintsugictl> <kintsugid> <kintsugi-installer> <Trama/examples/interfaces> <esta carpeta>
set -u
ctl=$1; DEMONIO=$2; INSTALADOR=$3; EJEMPLOS=$4; SRC=$5
# Las órdenes del demonio (install, status...): kintsugictl daemon ARGS.
d() { "$ctl" daemon "$@"; }
TMP=$(mktemp -d "${TMPDIR:-/tmp}/kintsugi-space.XXXXXX")
export KINTSUGI_DATA="$TMP/data" KINTSUGI_SOCKET="$TMP/data/kintsugi.sock"
export KINTSUGI_INSTALLER="$INSTALADOR"
export ASAN_OPTIONS="${ASAN_OPTIONS:-}:detect_leaks=0"
unset NO_COLOR
PID=
fallos=0
comprobar() { if eval "$2"; then echo "  ok   $1"; else echo "  MAL  $1"; fallos=$((fallos + 1)); fi; }
limpiar() {
    if [ -n "$PID" ]; then kill -TERM "$PID" 2>/dev/null; wait "$PID" 2>/dev/null; fi
    rm -rf "$TMP"
}
trap limpiar EXIT INT TERM

"$DEMONIO" --data "$TMP/data" --test-permissions yes >"$TMP/daemon.log" 2>&1 &
PID=$!
i=0; while [ ! -S "$KINTSUGI_SOCKET" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
# El demonio no contesta hasta cargar plugins y scripts (lento con TSan).
python3 - "$KINTSUGI_SOCKET" <<'PY' || { cat "$TMP/daemon.log"; exit 1; }
import socket, sys
s = socket.socket(socket.AF_UNIX); s.settimeout(60); s.connect(sys.argv[1])
s.sendall(b"hello\n"); s.recv(4096)
PY

cp "$EJEMPLOS/particles.pz" "$EJEMPLOS/space.pz" "$SRC/window.pz" "$SRC/stranger.pz" "$TMP/"
cd "$TMP" || exit 1

echo "Instalar particles.pz instala space.pz"
d install particles.pz --yes >"$TMP/install.log" 2>&1; r=$?
comprobar "install devuelve 0" '[ $r -eq 0 ]'
i=0; while [ $i -lt 100 ] && ! d status 2>/dev/null | grep -q "space.*serving"; do sleep 0.1; i=$((i + 1)); done
comprobar "space queda sirviendo" 'd status 2>/dev/null | grep -q "space.*serving"'

echo "Dos procesos se ven"
"$ctl" window.pz >"$TMP/a.out" 2>&1 &
PA=$!
"$ctl" window.pz >"$TMP/b.out" 2>&1
wait $PA
sed -i 's/\x1b\[[0-9;]*m//g' "$TMP/a.out" "$TMP/b.out"
comprobar "entran con id y clave" 'grep -q "joined: true" "$TMP/a.out" && grep -q "joined: true" "$TMP/b.out"'
comprobar "cada uno ve al otro" 'grep -q "sees: 2" "$TMP/a.out" && grep -q "sees: 2" "$TMP/b.out"'
comprobar "con otra clave no se publica" 'grep -q "wrong key update is null: true" "$TMP/a.out"'
comprobar "con otra clave no se deja el hueco" 'grep -q "wrong key leave: false" "$TMP/a.out"'
comprobar "leave con su clave" 'grep -q "leave: true" "$TMP/a.out" && grep -q "after leave is null: true" "$TMP/a.out"'
comprobar "sin errores" '! grep -q "❌" "$TMP/a.out" "$TMP/b.out"'

echo "Sin permiso no entra"
"$ctl" stranger.pz >"$TMP/stranger.out" 2>&1
comprobar "un script sin !# connect da null" 'grep -q "stranger is null: true" "$TMP/stranger.out"'

echo "particles.pz"
SDL_VIDEODRIVER=dummy TRAMA_FRAMES=3 "$ctl" particles.pz >"$TMP/particles.out" 2>&1; r=$?
comprobar "se abre y cierra" '[ $r -eq 0 ]'
comprobar "usa el módulo sin errores ni avisos" '! grep -q "❌\|was not loaded" "$TMP/particles.out"'

if [ $fallos -ne 0 ]; then
    for f in install.log a.out b.out stranger.out particles.out daemon.log; do echo "--- $f"; cat "$TMP/$f"; done
    exit 1
fi
