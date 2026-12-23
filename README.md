# Siren Recomp

Port nativo para Linux de **Forbidden Siren** (PS2, 2003) por recompilación
estática: el ejecutable del Emotion Engine del juego se traduce a C y corre
sobre un runtime que reemplaza el resto de la consola (GS sobre Vulkan, VU1,
VIF/DMA, IPU, SPU2 e IOP, CD-ROM, control y tarjeta de memoria). El
repositorio también guarda las herramientas del undub con las que empezó el
proyecto.

Hecho a partir de la versión PAL España (SCES-52330), la única soportada: es
un proyecto para quienes juegan en español. No incluye datos del juego:
necesitas tu propia copia.

**[Descargar la beta](https://github.com/eddxcr20/siren-recomp/releases)**: un
AppImage que prepara el juego desde tu ISO, sin compilar ni instalar nada (ver
[AppImage](#appimage)).

## Estado

La versión PAL España (SCES-52330) arranca, reproduce sus películas con
sonido, acepta control, guarda en la tarjeta de memoria y el escenario 01 se
puede jugar de principio a fin. No está terminado: espera fallos gráficos y
usa tu criterio antes de confiarle una partida larga.

Solo se ha probado con una GPU NVIDIA (RTX 4060) y dibujando con la CPU
(lavapipe). En GPU AMD e Intel no se ha probado todavía: si tienes una, cuenta
cómo te va en un issue.

Hoja de ruta:

- [x] **F0 Viabilidad**: herramientas de referencia, cobertura del
  recompilador sobre el ejecutable, censo del hardware que usa el juego.
- [x] **F1 Arranque sin gráficos**: el código recompilado sobre un kernel de
  alto nivel llega a la pantalla de título.
- [x] **F2 Imagen**: el GS emulado dibuja el título y los menús.
- [x] **F3 VU1**: el microprograma VU1 del juego se interpreta y después se
  recompila a código nativo.
- [x] **F4 Películas, audio, controles y tarjeta de memoria**.
- [x] **F5 Jugable**: el escenario 01 se puede jugar de principio a fin.
- [ ] **Lanzador y controles**
  - [x] Un lanzador para cambiar los ajustes gráficos antes de empezar
  - [x] Subtítulos en el lanzador: tamaño y activar o desactivar
  - [x] Jugar con teclado y mouse
  - [x] Reasignar teclado y control desde el lanzador
  - [x] Dibujar con la GPU o con la CPU (Vulkan por procesador de Mesa), a
    elegir en el lanzador
  - [ ] Cámara moderna: girar la vista libremente con el mouse
- [ ] **F6 Voces japonesas con subtítulos** (el objetivo original)
  - [x] Audio japonés en películas, escenas del motor y vista ajena
  - [x] Subtítulos en español sincronizados con el audio japonés
  - [ ] Opciones de 60 Hz y pantalla ancha
  - [ ] Una partida completa con voces japonesas y subtítulos, con una lista
    de problemas conocidos
- [x] **F7 Distribución**
  - [x] Un solo comando que revisa tus ISOs y compila el port
  - [x] El lanzador prepara el juego desde tu ISO: el juego es una biblioteca
    aparte que se genera en tu equipo
  - [x] Un AppImage que no pide instalar nada, desde glibc 2.28 (Debian 10,
    Ubuntu 20.04)
  - [x] Publicar la descarga
- [ ] **Renderizador nativo** (opcional): dibujar la geometría y la interfaz
  directamente en Vulkan en vez de pasar por el GS emulado.

## Requisitos

Para compilar desde el código; el AppImage solo pide lo que dice
[su sección](#appimage).

- Linux en x86-64
- Una GPU con Vulkan 1.3, o lavapipe de Mesa para dibujar con la CPU
  (`vulkan-swrast` en Arch, `mesa-vulkan-drivers` en Debian y Ubuntu)
- CMake 3.20 o más nuevo, un compilador de C23 con `musttail` (GCC 15+ o
  Clang 19+) y uno de C++20; Ninja es opcional
- Cabeceras y cargador de Vulkan, `glslc` (shaderc), SDL3 y `pkg-config`
- Python 3.11 o más nuevo
- Tu ISO de Forbidden Siren, PAL España (SCES-52330). `config/` describe ese
  ejecutable y ningún otro.
- Opcional: `ffmpeg`, para que el lanzador muestre el logo y las demos del
  juego, y SIREN (Japón, SCPS-15053) para las voces japonesas
- Opcional: PCSX2 (`pcsx2-qt`) para las herramientas de comparación de
  `tools/pcsx2ref`

## Compilar

```sh
git clone https://github.com/eddxcr20/siren-recomp.git
cd siren-recomp
./compilar.sh "/ruta/a/Forbidden Siren (Spain).iso"
```

Si también tienes el disco japonés, agrégalo para jugar con sus voces:

```sh
./compilar.sh "/ruta/a/Forbidden Siren (Spain).iso" "/ruta/a/Siren (Japan).iso"
```

`compilar.sh` revisa que tengas lo necesario (si falta algo, dice qué
instalar), comprueba tus discos por hash, saca el ejecutable del juego, lo
traduce a C junto con el microprograma VU1, compila el lanzador y el juego y,
con el disco
japonés, prepara las voces. La primera vez tarda entre 3 y 10 minutos
según el procesador; al repetirlo, por ejemplo tras un `git pull`, solo rehace
lo que cambió. Las ISOs solo se
leen, no se copian ni se modifican: déjalas donde están.

Todo lo que se genera a partir de tu copia del juego va en `work/`, que git
ignora. Nunca lo publiques: se deriva del código del juego. Si algo falla, los
registros están en `work/compilar/`.

## Jugar

```sh
./jugar.sh
```

Se abre el lanzador con tus discos ya elegidos; en **Archivos del juego**
puedes cambiarlos. `jugar.sh` pasa sus argumentos al port (`./jugar.sh
--help`); si le das una ruta, que sea absoluta. En el resto de este documento,
`./siren` es el ejecutable, en `work/runtime-build/`.

### Voces japonesas

Por defecto el port juega la versión PAL España tal como salió. Si además
tienes SIREN (Japón, SCPS-15053), puede jugar con las voces japonesas y
conservar el texto en español. Ninguna ISO se modifica ni se copia:
`tools/overlay.py` escribe un overlay pequeño (unos 11 MB, tres minutos) que
dice qué bytes del undub vienen de cada disco, y el port lee los dos discos a
través de él.

`compilar.sh` lo prepara si le das los dos discos. Para agregarlo después, en
el lanzador abre **Archivos del juego**, elige **Japonés** en Voces, elige
el disco japonés y pulsa **Preparar voces**: corre esa preparación con
`python3` y guarda el overlay como `undub.ovl` junto al archivo de configuración. A mano, y para
arrancar sin el lanzador:

```sh
cd tools
python3 overlay.py build --es-iso "/ruta/a/Forbidden Siren (Spain).iso" \
    --jp-iso "/ruta/a/Siren (Japan).iso" -o ../work/undub.ovl
cd ../work/runtime-build
./siren --data ../generated --disc "/ruta/a/Forbidden Siren (Spain).iso" \
    --undub ../undub.ovl --jp-disc "/ruta/a/Siren (Japan).iso"
```

`overlay.py check` compara el disco con overlay contra los archivos que
escribe `build.py`, y `overlay.py extract` escribe un archivo de él.

### Subtítulos en español

Ninguna de las dos versiones tiene subtítulos de los diálogos. El port puede
dibujarlos sobre las voces japonesas: el texto se transcribe del doblaje
español y cada línea se sincroniza con el habla japonesa. Las líneas que la
versión española dejó en japonés (casi todas las voces genéricas de los
shibito) todavía no tienen subtítulo.

La tabla de subtítulos viene en el repositorio, `subs/es.tsv`, con las
correcciones de oído ya aplicadas, y el port la carga sin que se la pidas;
`--subs ARCHIVO` o la ruta `subtitles` del INI usan otra. Solo hace falta
generarla de nuevo para cambiar cómo se hace. Eso necesita los dos discos
extraídos, ffmpeg, Docker con una GPU NVIDIA, la imagen
`ghcr.io/ggml-org/whisper.cpp:main-cuda` y, en una misma carpeta, los modelos
de whisper.cpp `ggml-large-v3-turbo.bin` y `ggml-silero-v5.1.2.bin`. Los
contenedores corren sin acceso a la red, y todo lo intermedio se queda en
`work/`.

```sh
cd tools
python3 siren.py extract "/ruta/a/Forbidden Siren (Spain).iso" "*" ../work/es
python3 siren.py extract "/ruta/a/Siren (Japan).iso" "*" ../work/jp
python3 voices.py inventory
python3 voices.py extract
python3 voices.py extract --japanese --root ../work/jp -o ../work/subs/audio_jp --kinds demo,movie
python3 voices.py transcribe --models /ruta/a/modelos
python3 voices.py segments --models /ruta/a/modelos --audio ../work/subs/audio_es
python3 voices.py segments --models /ruta/a/modelos --audio ../work/subs/audio_jp
python3 subtitles.py chunks
python3 voices.py transcribe --models /ruta/a/modelos --audio ../work/subs/audio_es_chunks
python3 subtitles.py build
cd ../work/runtime-build
./siren --data ../generated --disc "/ruta/a/Forbidden Siren (Spain).iso" \
    --undub ../undub.ovl --jp-disc "/ruta/a/Siren (Japan).iso"
```

La transcripción tarda una media hora en una RTX 4060. `subtitles.py build`
escribe `subs/es.tsv` para el port y `work/subs/es.json` para revisar, con el
habla japonesa que se quedó sin línea en español. Cada línea es un segmento
de Whisper, cortado solo en finales de oración con pausa o cuando no cabe en
dos renglones, y un segmento que empieza en minúscula continúa la línea
anterior.

Whisper se equivoca, sobre todo con los nombres propios, así que las líneas
se revisan de oído mientras se juega, sin leer por adelantado. Corre el port
con `PS2_TRACE_SUBS=1` y guarda el registro de cada partida en
`work/dialogos/registro/` (con nombre `port-AAAAMMDD-HHMMSS.log`).
`subtitles.py review` escribe entonces, por cada registro,
`work/dialogos/partidas/<fecha hora>/` con lo que se oyó por primera vez en
esa partida, en el orden en que sonó: el audio español a la frecuencia del
juego (antes, `voices.py extract --rate 0 -o ../work/subs/audio_es_full`) y
`revision.csv` (UTF-8 con BOM), una fila por subtítulo con su archivo de
audio, el segundo en que empieza en él y el texto de Whisper. Lo que todavía
no se ha oído espera en `work/dialogos/.pendiente/`. En la columna
`corrección`, un texto reemplaza la línea, `-` la quita, `+` la une a la fila
de arriba, cuyo texto pasa a cubrir las dos, y `texto | texto` la parte en
dos. `build` aplica todas las hojas (`--review`) y lista las correcciones que
ya no coinciden con ninguna línea y todos los comentarios; `review` conserva
lo que ya tienen las hojas. Las variantes de una voz toman el texto de su
toma cercana (`c`), que es la que se corrige.

### Lanzador y dentro del juego

- El port abre un lanzador: **Jugar**, y páginas de gráficos, subtítulos
  (activar o desactivar, y su tamaño), asignación de teclado y control, zonas
  muertas, interfaz (idioma y tamaño del texto) y archivos del juego: los
  discos y las voces en español o en japonés. Los ajustes se aplican al
  momento y se guardan en `siren_settings.ini`, junto al ejecutable
  (`PS2_SETTINGS_FILE` lo guarda en otro lado); las rutas que se dan al
  arrancar mandan sobre las guardadas. Si `ffmpeg` está instalado, el
  lanzador muestra detrás el logo del título y las demos de tu disco; no se
  escribe nada a disco. `--no-launcher` arranca el juego directo, y las
  corridas con `--hidden`, `--vblanks`, `PS2_PAD_SCRIPT` o `PS2_PAD_PLAY`
  también se lo saltan.
- **Gráficos → Dibujar con** elige la GPU o la CPU. La CPU usa lavapipe, el
  Vulkan por procesador de Mesa: el mismo renderizador, mucho más lento, para
  equipos sin una GPU con Vulkan 1.3. Si no hay GPU con Vulkan 1.3, el port
  dibuja con la CPU por su cuenta. En la CPU, la resolución interna
  automática se queda en la nativa. Cambiarlo en el lanzador vuelve a abrir
  el juego al pulsar Jugar; en el menú F4 se aplica la próxima vez que lo
  abras. `--renderer gpu|cpu` lo elige al arrancar.
- El lanzador y el menú F4 están en español, el único idioma. Cada texto de
  la interfaz es un identificador en `runtime/include/ps2_i18n.h` con su
  texto en `runtime/src/ps2_lang_es.c`; otro idioma sería un catálogo más, y
  `./siren --i18n-test` comprueba que no falte ninguno. El código, sus
  comentarios y los registros siguen en inglés.
- Los controles se leen con SDL3 y se pueden conectar mientras corre.
- **Controles → Jugar con** elige qué mueve el juego: el teclado y el mouse,
  o uno de los controles conectados; los demás no hacen nada (si eliges un
  control y no hay ninguno, responden el teclado y el mouse). Los menús se
  manejan con cualquiera. Una acción admite teclas, botones del mouse o una
  dirección del mouse; por defecto la palanca derecha va en el mouse. El
  mouse mueve la palanca como si la sostuvieras: se queda donde la deja y
  vuelve al centro moviéndolo de regreso (en Siren esa palanca marca hacia
  dónde mira el personaje). Mientras juegas, el puntero queda atrapado en la
  ventana; F4 lo suelta. `./siren --input-test` comprueba cómo se combinan
  teclas, palancas y mouse.
- **F4** abre los mismos ajustes dentro del juego. **F11** o **Alt+Intro**
  alterna la pantalla completa. **Esc** es una tecla más del juego (por
  defecto, Start) y cierra el menú F4; el juego sale cerrando la ventana.
- La tarjeta de memoria es un archivo en `saves/`, dentro de la carpeta de
  trabajo; `PS2_SAVE_DIR` la guarda en otro lado.
- Para reportar fallos, **F8** escribe una instantánea completa de la máquina
  en `out/snap_NNN/` y **F7** registra cada dibujo del siguiente cuadro.

## AppImage

Se descarga de [Releases](https://github.com/eddxcr20/siren-recomp/releases).
Es el lanzador con todo lo que necesita para preparar el juego:
Zig (su compilador de C), Python, SDL3, el cargador de Vulkan y lavapipe para
dibujar con la CPU. No trae nada del juego. Se abre, se elige la ISO en
**Archivos del juego**, se pulsa **Preparar juego** y, al terminar, **Jugar**;
no pide instalar compiladores ni bibliotecas. Los ajustes, las partidas y el
juego preparado quedan en `~/.local/share/siren-recomp`, así que cambiar el
AppImage por uno más nuevo no los toca.

Pide glibc 2.28 (Debian 10, Ubuntu 20.04 y posteriores) y un escritorio con
X11 o Wayland. Con una GPU sin Vulkan 1.3 dibuja con la CPU.

```sh
tools/appimage/construir.sh   # escribe work/appimage/Siren-Recomp-x86_64.AppImage
tools/appimage/probar.sh "/ruta/a/Forbidden Siren (Spain).iso" debian:10 ubuntu:20.04
```

Los dos usan contenedores de Docker que se borran al terminar. `construir.sh`
necesita además `glslc` y las fuentes Noto; las versiones y los hashes de lo
que baja están en `tools/appimage/versiones.txt`. `probar.sh` prepara el juego
en cada distribución, corre las autopruebas y lo arranca sin ventana.

## Pruebas

```sh
# Recompiladores, lectores de formatos y herramientas de referencia
cd tools && python3 -B -m unittest discover -s . -t . -p "test_*.py"

# Autopruebas del runtime (desde work/runtime-build)
./siren --gs-test
./siren --vu-test
./siren --vif-test
./siren --vk-test
./siren --subs-test
./siren --i18n-test
./siren --data ../generated --disc "/ruta/a/la.iso" --hle-test
```

## Estructura

El ejecutable `siren` es el lanzador y el runtime, sin nada del juego. El
código recompilado va en `libsiren_juego.so`, que `tools/port.py` genera a
partir de tu disco y `siren` carga al jugar; si falta o es de otra versión, el
lanzador ofrece prepararlo.

- `config/`: lo que el recompilador necesita saber de SCES_523.30 (rangos de
  código, nombres de funciones, funciones que reemplaza el runtime).
- `tools/ps2recomp/`: el recompilador del EE (R5900), de ELF a C.
- `tools/vumicro/`: desensamblador, revisor de riesgos y recompilador del
  microcódigo VU1.
- `tools/pcsx2ref/`: corre PCSX2 como referencia (trazas, savestates y
  comparaciones de RAM y de cuadros por PINE).
- `tools/port.py`: lo que corren `compilar.sh` y el botón **Preparar juego**
  del lanzador.
- `tools/appimage/`: el constructor y las pruebas del AppImage.
- `tools/*.py`: lectores de los formatos del juego (SIREN.TBL, SLDI, PSS,
  ADPCM), las herramientas del undub y las de subtítulos (`voices.py`,
  `subtitles.py`).
- `runtime/`: el runtime de la consola. El IOP corre sobre ps2xIOP.
- `subs/es.tsv`: los subtítulos que carga el port, escritos por
  `subtitles.py build`.

## Herramientas del undub

Antes del port, el proyecto hizo un undub: la versión PAL España con las
voces japonesas, conservando el texto en español. Necesita las dos ISOs. Los
puntos de entrada son `tools/siren.py` (lista y extrae los archivos que indexa
SIREN.TBL), `tools/build.py` y `tools/verify.py`; todos aceptan `--help`.
`build.py` lee las dos ISOs directamente (`--jp-iso`) o árboles extraídos con
`siren.py extract`.

## Créditos y licencia

Con licencia GNU General Public License v3 (ver `LICENSE`).

- El runtime y el recompilador del EE se derivan de
  [Ace Combat 5 static recompilation](https://github.com/sal063/Ace-Combat-5-Static-recompilation)
  de sal063, con licencia Apache 2.0. `runtime/NOTICE` y
  `tools/ps2recomp/NOTICE` dicen qué cambió.
- La emulación del IOP es ps2xIOP, de [PS2Recomp](https://github.com/ran-j/PS2Recomp)
  de ran-j, GPL v3 (`runtime/third_party/ps2xIOP/NOTICE`).
- Dear ImGui, de Omar Cornut, con licencia MIT.

Este proyecto no está afiliado a Sony Interactive Entertainment ni cuenta con
su respaldo. Forbidden Siren y SIREN son marcas de sus respectivos dueños.
El texto de `subs/es.tsv` es una transcripción del doblaje español del juego:
no está bajo la GPL y sus derechos son de sus dueños.
