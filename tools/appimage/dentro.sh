#!/bin/bash
# Corre dentro del contenedor que lanza construir.sh.
set -e
trap 'chown -R "$DUENO" /trabajo' EXIT
D=/trabajo/descargas P=/trabajo/prefijo L=/trabajo/registros B=/tmp/b
mkdir -p $P $L $B
export PKG_CONFIG_PATH=$P/lib/pkgconfig:$P/lib64/pkgconfig:$P/share/pkgconfig PATH=/opt/python/cp313-cp313/bin:$P/bin:$PATH
paso() { # nombre, comando: se salta si ya está hecho
    [ -f "$P/.$1" ] && return
    echo "== $1"
    ( set -e; "$1" ) > "$L/$1.log" 2>&1 &
    wait $! || { tail -40 "$L/$1.log"; echo "FALLO $1"; exit 1; }
    [ "$1" = paquetes ] || touch "$P/.$1"
}
sacar() { rm -rf "$B/$1"; mkdir -p "$B/$1"; tar xf "$D/$2" -C "$B/$1" --strip-components=1; }

paquetes() {
    dnf install -y --enablerepo=powertools clang lld llvm-devel llvm-static wayland-devel wayland-protocols-devel \
        libxkbcommon-devel pipewire-devel pulseaudio-libs-devel alsa-lib-devel libX11-devel libXext-devel \
        libXcursor-devel libXi-devel libXrandr-devel libXScrnSaver-devel libXfixes-devel libXtst-devel dbus-devel \
        ibus-devel libdrm-devel systemd-devel mesa-libEGL-devel mesa-libgbm-devel zlib-devel libzstd-devel \
        libxshmfence-devel libXxf86vm-devel libxcb-devel elfutils-libelf-devel expat-devel libxml2-devel bison flex file
    pip install meson ninja mako pyyaml packaging
}
sdl() {
    sacar sdl sdl.tar.gz
    cmake -S $B/sdl -B $B/sdl/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$P -DCMAKE_INSTALL_LIBDIR=lib \
        -DSDL_TESTS=OFF -DSDL_STATIC=OFF -DSDL_WAYLAND_LIBDECOR=OFF
    cmake --build $B/sdl/b && cmake --install $B/sdl/b
}
vulkan() {
    sacar vh vulkan-headers.tar.gz; sacar vl vulkan-loader.tar.gz
    cmake -S $B/vh -B $B/vh/b -G Ninja -DCMAKE_INSTALL_PREFIX=$P && cmake --install $B/vh/b
    cmake -S $B/vl -B $B/vl/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_INSTALL_SYSCONFDIR=/etc -DCMAKE_PREFIX_PATH=$P -DBUILD_TESTS=OFF
    cmake --build $B/vl/b
    cp -a $B/vl/b/loader/libvulkan.so* $P/lib/
    sed "s|^prefix=.*|prefix=$P|" $B/vl/b/loader/vulkan.pc > $P/lib/pkgconfig/vulkan.pc
}
glslang() {
    sacar gl glslang.tar.gz
    cmake -S $B/gl -B $B/gl/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$P -DENABLE_OPT=OFF
    cmake --build $B/gl/b && cmake --install $B/gl/b
}
lavapipe() {
    sacar mesa mesa.tar.xz
    cd $B/mesa
    meson setup b --prefix=$P --libdir=lib --buildtype=release -Dvulkan-drivers=swrast -Dgallium-drivers=llvmpipe \
        -Dllvm=enabled -Dshared-llvm=disabled -Dplatforms=x11,wayland -Dglx=disabled -Degl=disabled -Dgbm=disabled \
        -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dvalgrind=disabled -Dlibunwind=disabled \
        -Dc_link_args="-static-libgcc -static-libstdc++" -Dcpp_link_args="-static-libgcc -static-libstdc++"
    ninja -C b src/gallium/targets/lavapipe/libvulkan_lvp.so
    find b -name 'libvulkan_lvp.so' -exec cp {} $P/lib/ \;
    strip $P/lib/libvulkan_lvp.so
}
paso paquetes; paso sdl; paso vulkan; paso glslang; paso lavapipe

echo "== lanzador"
cmake -S /src/runtime -B /trabajo/lanzador -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DPS2_SPV_DIR=/trabajo/spv -DCMAKE_PREFIX_PATH=$P -DPython3_EXECUTABLE=/opt/python/cp313-cp313/bin/python3 \
    -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc -Wl,-rpath,'\$ORIGIN/../lib'" \
    -DCMAKE_SKIP_RPATH=ON > $L/lanzador.log 2>&1 && cmake --build /trabajo/lanzador >> $L/lanzador.log 2>&1 \
    || { tail -40 $L/lanzador.log; exit 1; }

echo "== paquete"
A=/tmp/AppDir; U=$A/usr; S=$U/share/siren
mkdir -p $U/bin $U/lib $U/zig $U/python $S/runtime $S/fonts
cp /src/tools/appimage/AppRun /src/tools/appimage/siren.desktop /src/tools/appimage/siren.svg $A/
cp /src/tools/appimage/siren-cc $U/bin/; cp /trabajo/lanzador/siren $U/bin/; cp -r /trabajo/lanzador/shaders $U/bin/
chmod +x $A/AppRun $U/bin/*
strip --strip-unneeded $U/bin/siren
cp -L $P/lib/libSDL3.so.0 $P/lib/libvulkan.so.1 $U/lib/
mkdir $U/lib/lvp && cp $P/lib/libvulkan_lvp.so $U/lib/lvp/
for l in libz.so.1 libzstd.so.1 libdrm.so.2 libexpat.so.1 libxcb-randr.so.0 libxcb-dri3.so.0 libxcb-present.so.0 \
        libxcb-xfixes.so.0 libxcb-sync.so.1 libxcb-shm.so.0 libxshmfence.so.1; do cp -L /usr/lib64/$l $U/lib/lvp/; done
patchelf --set-rpath '$ORIGIN' $U/lib/lvp/*.so*
echo '{"file_format_version":"1.0.0","ICD":{"library_path":"./libvulkan_lvp.so","api_version":"1.4.0"}}' > $U/lib/lvp/lvp_icd.json
tar xf $D/zig-x86_64-linux-0.17.1.tar.xz -C $U/zig --strip-components=1
rm -rf $U/zig/doc $U/zig/lib/libc/include/*-windows-* $U/zig/lib/libc/{mingw,darwin,wasi,freebsd,netbsd,openbsd}
tar xf $D/python.tar.gz -C $U/python --strip-components=1
rm -rf $U/python/{include,share} $U/python/lib/{tcl*,tk*,itcl*,thread*,libtcl*,libtk*} \
    $U/python/lib/python3.13/{test,idlelib,tkinter,turtledemo,ensurepip,site-packages,lib2to3}
cp -r /src/config /src/subs $S/; cp /src/LICENSE $S/
mkdir -p $S/tools; cp -r /src/tools/ps2recomp /src/tools/vumicro /src/tools/*.py $S/tools/
rm -rf $S/tools/*/tests $S/tools/test_*.py; find $S -name __pycache__ -prune -exec rm -rf {} +
cp -r /src/runtime/include /src/runtime/game $S/runtime/; cp /src/runtime/NOTICE $S/runtime/
cp /trabajo/spv/*.ttf $S/fonts/
mkdir -p $S/licencias
cp $U/python/lib/python3.13/LICENSE.txt $S/licencias/python.txt; cp $U/zig/LICENSE $S/licencias/zig.txt
cp /src/runtime/third_party/imgui/LICENSE.txt $S/licencias/imgui.txt; cp /src/runtime/LICENSE $S/licencias/runtime-apache.txt
cp $D/OFL.txt $S/licencias/noto-ofl.txt
tar xOf $D/sdl.tar.gz SDL3-3.4.22/LICENSE.txt > $S/licencias/sdl.txt
tar xOf $D/vulkan-loader.tar.gz --wildcards '*/LICENSES/Apache-2.0.txt' > $S/licencias/vulkan-loader.txt
tar xOf $D/mesa.tar.xz --wildcards '*/licenses/*' > $S/licencias/mesa.txt
cp $D/llvm-libs.txt $D/libxcb.txt $D/libxshmfence.txt $D/libdrm.txt $S/licencias/
cat /usr/share/licenses/zlib/README > $S/licencias/zlib.txt; cat /usr/share/licenses/expat/COPYING > $S/licencias/expat.txt
cat /usr/share/licenses/libzstd/LICENSE > $S/licencias/libzstd.txt
find $S/licencias -empty | grep . && { echo "FALTA una licencia"; exit 1; }
for f in $U/bin/siren $U/lib/*.so* $U/lib/lvp/*lvp.so; do
    echo "$(basename $f): $(objdump -T $f | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1); $(objdump -p $f | awk '/NEEDED/{printf "%s ", $2}')"
done
du -sh $U/* | sort -h
cp $D/appimagetool /tmp/at; chmod +x /tmp/at
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 /tmp/at --no-appstream --runtime-file $D/runtime $A \
    /trabajo/nuevo.AppImage > $L/appimagetool.log 2>&1 || { tail -20 $L/appimagetool.log; exit 1; }
mv /trabajo/nuevo.AppImage /trabajo/Siren-Recomp-x86_64.AppImage
ls -la /trabajo/*.AppImage
