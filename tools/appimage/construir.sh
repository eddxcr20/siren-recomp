#!/bin/sh
# DOCKER_FLAGS agrega opciones a docker run, por ejemplo límites de CPU.
# Arma work/appimage/Siren-Recomp-x86_64.AppImage dentro de un contenedor desechable con glibc 2.28.
set -e
raiz="$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)"
trabajo="$raiz/work/appimage"
mkdir -p "$trabajo/descargas" "$trabajo/spv"
while read -r nombre url hash; do
    archivo="$trabajo/descargas/$nombre"
    [ -f "$archivo" ] || { curl -fL -o "$archivo.part" "$url" && mv "$archivo.part" "$archivo"; }
    echo "$hash  $archivo" | sha256sum -c --quiet
done < "$raiz/tools/appimage/versiones.txt"
for s in "$raiz"/runtime/shaders/*; do glslc -O "$s" -o "$trabajo/spv/$(basename "$s").spv"; done
for f in NotoSans-Regular NotoSans-Bold NotoSerif-Regular; do
    cp "${FUENTES:-/usr/share/fonts/noto}/$f.ttf" "$trabajo/spv/"
done
exec docker run --rm --name siren-appimage ${DOCKER_FLAGS:-} -v "$raiz:/src:ro" -v "$trabajo:/trabajo" \
    -e DUENO="$(id -u):$(id -g)" quay.io/pypa/manylinux_2_28_x86_64 bash /src/tools/appimage/dentro.sh
