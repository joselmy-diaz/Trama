#!/bin/sh
# Un documento .trama se abre con kintsugictl, sin errores y sin arrancar la VM.
# uso: document.sh <kintsugictl> <documento.trama>
out=$("$1" -d --size 640x480 --frames 5 "$2" 2>&1) || { echo "$out"; exit 1; }
case "$out" in *Scheduler*|*❌*) echo "$out"; exit 1;; esac
