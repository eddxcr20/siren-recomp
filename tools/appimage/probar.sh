#!/bin/sh
# Prueba el AppImage en contenedores desechables, sin compilador ni paquetes de desarrollo:
# prepara el juego desde la ISO y lo arranca dibujando con el lavapipe del paquete.
# DOCKER_FLAGS agrega opciones a docker run, por ejemplo límites de CPU.
# Uso: probar.sh ISO_ES imagen...
set -e
raiz="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
iso="$(readlink -f "$1")"; shift
mkdir -p "$raiz/work/appimage/pruebas"
for imagen; do
    nombre=$(echo "$imagen" | tr ':/' '--')
    docker run --rm --name "siren-prueba-$nombre" ${DOCKER_FLAGS:-} \
        -v "$raiz/work/appimage/Siren-Recomp-x86_64.AppImage:/siren.AppImage:ro" -v "$iso:/es.iso:ro" \
        -v "$raiz/tools/appimage/prueba-dentro.sh:/prueba.sh:ro" "$imagen" bash /prueba.sh \
        > "$raiz/work/appimage/pruebas/$nombre.log" 2>&1 &
done
wait
for imagen; do
    nombre=$(echo "$imagen" | tr ':/' '--')
    echo "== $imagen"; grep '^>' "$raiz/work/appimage/pruebas/$nombre.log" || tail -5 "$raiz/work/appimage/pruebas/$nombre.log"
done
