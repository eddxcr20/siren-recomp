#!/bin/bash
. /etc/os-release
echo "> $PRETTY_NAME, $(ldd --version 2>&1 | head -1)"
for h in gcc clang python3 cmake; do command -v $h >/dev/null && echo "> trae $h"; done
# Lo que trae cualquier escritorio y no un contenedor.
if command -v apt-get >/dev/null; then
    [ "$VERSION_CODENAME" = buster ] && sed -i 's|deb.debian.org|archive.debian.org|;s|security.debian.org|archive.debian.org|' /etc/apt/sources.list
    (apt-get update; apt-get install -y libx11-xcb1 libxcb1 libwayland-client0 libudev1) >/tmp/base.log 2>&1
elif command -v dnf >/dev/null; then dnf install -y libX11-xcb libxcb libwayland-client systemd-libs diffutils findutils >/tmp/base.log 2>&1
elif command -v zypper >/dev/null; then zypper -n install libX11-xcb1 libxcb1 libwayland-client0 libudev1 gawk >/tmp/base.log 2>&1
fi || tail -3 /tmp/base.log
cd /tmp && /siren.AppImage --appimage-extract >/dev/null 2>&1 && A=/tmp/squashfs-root
[ -x $A/AppRun ] || { echo "> FALLO: no se pudo abrir el AppImage"; exit 1; }
export HOME=/tmp/casa SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen} SDL_AUDIO_DRIVER=dummy
mkdir -p $HOME
faltan=$(ldd $A/usr/bin/siren $A/usr/lib/lvp/libvulkan_lvp.so 2>&1 | grep -E 'not found' | sort -u)
echo "> bibliotecas que faltan: ${faltan:-ninguna}"
corre() { nombre=$1; shift; timeout 600 $A/AppRun "$@" > /tmp/$nombre.log 2>&1; r=$?; echo "> $nombre: $([ $r = 0 ] && echo bien || echo "FALLO ($r)")"; [ $r = 0 ] || tail -8 /tmp/$nombre.log; }
corre i18n --i18n-test
corre vulkan --vk-test
grep -hiE 'drawing on|llvmpipe|vulkan device' /tmp/vulkan.log | head -3
s=$(date +%s)
sed 's|^exec .*siren" "$@"|exec "$PS2_PYTHON" -uB "$PS2_SHARE_DIR/tools/port.py" preparar --es /es.iso --salida "$datos/juego"|' $A/AppRun > $A/Preparar; chmod +x $A/Preparar
$A/Preparar > /tmp/preparar.log 2>&1; r=$?
echo "> preparar: $([ $r = 0 ] && echo bien || echo FALLO) en $(($(date +%s) - s)) s con $(nproc) núcleos"
[ $r = 0 ] || tail -20 /tmp/preparar.log
corre hle --disc /es.iso --hle-test
corre juego --disc /es.iso --renderer cpu --hidden --vblanks 3200
grep -hE "vk: (drawing on|.*API)|no video output" /tmp/juego.log | sed "s/^/> /"
grep -hE 'game:|drawing on|vk: .*API|no video output' /tmp/juego.log
du -sh $HOME/.local/share/siren-recomp | sed 's/^/> ocupa /'
