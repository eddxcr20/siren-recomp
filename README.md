# Siren Recomp

A native Linux port of **Forbidden Siren** (PS2, 2003) by static recompilation:
the game's Emotion Engine executable is translated to C and runs on a runtime
that replaces the rest of the console (GS on Vulkan, VU1, VIF/DMA, IPU, SPU2
and IOP, CD-ROM, pad and memory card). The repository also holds the undub
tools the project started from.

Based on the PAL Spain release (SCES-52330); other releases are not supported
yet. No game data is included: you need your own copy of the game.

## Status

The PAL Spain release (SCES-52330) boots, plays its FMVs with sound, takes a
controller, saves to the memory card, and scenario 01 can be played from
start to end. It is not finished: expect graphical glitches, and use your own
judgement before trusting it with a long playthrough.

Roadmap:

- [x] **F0 Feasibility**: reference tools, recompiler coverage of the
  executable, census of the hardware the game uses.
- [x] **F1 Boot without graphics**: recompiled code on a high-level kernel
  reaches the title screen.
- [x] **F2 Image**: the emulated GS draws the title and the menus.
- [x] **F3 VU1**: the game's VU1 microprogram is interpreted, then recompiled
  to native code.
- [x] **F4 FMV, audio, input and memory card**.
- [x] **F5 Playable**: scenario 01 can be played from start to end.
- [ ] **Launcher and controls**
  - [ ] A launcher to change the graphics settings before starting
  - [ ] Keyboard and mouse play
  - [ ] Keyboard and controller rebinding from the launcher
  - [ ] GPU (Vulkan) or CPU (software) rendering, chosen in the launcher
- [ ] **F6 Japanese voices with subtitles** (the original goal)
  - [x] Japanese audio in FMVs, in-engine scenes and sight-jacking
  - [x] Spanish subtitles timed to the Japanese audio
  - [ ] 60 Hz and widescreen options
  - [ ] A full playthrough with Japanese voices and subtitles, with a list
    of known issues
- [ ] **F7 Distribution**: one tool that checks your ISOs and builds the port.
- [ ] **Native renderer** (optional): draw the geometry and the UI natively
  in Vulkan instead of through the emulated GS.

## Requirements

- Linux on x86-64
- A GPU with Vulkan 1.3
- CMake 3.20 or newer, a C23 compiler (GCC 14+ or Clang 18+) and a C++17 one
- Vulkan headers and loader, `glslc` (shaderc), SDL3 and `pkg-config`
- Python 3.10 or newer
- Your ISO of Forbidden Siren, PAL Spain (SCES-52330). Other releases are not
  supported yet: `config/` describes that one executable.
- Optional: PCSX2 (`pcsx2-qt`) for the comparison tools in `tools/pcsx2ref`

## Building

Everything generated from your copy of the game goes under `work/`, which is
ignored by git. Never publish it: it is derived from the game's code.

```sh
# 1. Take the EE executable out of your ISO
mkdir -p work
bsdtar -xOf "/path/to/Forbidden Siren (Spain).iso" SCES_523.30 > work/SCES_523.30

# 2. Recompile the EE code
cd tools
python3 -m ps2recomp ../work/SCES_523.30 -o ../work/generated \
    --game ../config/SCES_523.30.json \
    --symbols ../config/SCES_523.30.sdk_symbols.json \
    --symbols ../config/SCES_523.30.manual_symbols.json \
    --overrides ../config/SCES_523.30.overrides.json

# 3. Recompile the VU1 microprogram
python3 -m vumicro recomp ../work/SCES_523.30 --at 0x226400 \
    -o ../work/generated/ps2_vu1_siren_a.c --name siren_vu1_a \
    --entry 0x10 --entry 0x30 --entry 0x548 --entry 0x5C8
cd ..

# 4. Build the runtime and the game
cmake -S runtime -B work/runtime-build
cmake --build work/runtime-build -j
```

## Running

```sh
cd work/runtime-build
./siren --data ../generated --disc "/path/to/Forbidden Siren (Spain).iso"
```

### Japanese voices

The port plays the PAL Spain release as it is by default. With your copy of
SIREN (Japan, SCPS-15053) as well, it can play with the Japanese voices and
keep the Spanish text. Neither ISO is changed or copied: `tools/overlay.py`
writes a small overlay (about 11 MB, three minutes) that says which bytes of
the undub come from each disc, and the port reads both discs through it.

In the launcher, open **Game files**, pick **Japanese** under Voices, choose
the Japanese disc and press **Prepare the Japanese voices** (or **Prepare
voices** where Play was): it runs that build with `python3` and keeps the
overlay as `undub.ovl` next to the settings file. By hand, and to start
without the launcher:

```sh
cd tools
python3 overlay.py build --es-iso "/path/to/Forbidden Siren (Spain).iso" \
    --jp-iso "/path/to/Siren (Japan).iso" -o ../work/undub.ovl
cd ../work/runtime-build
./siren --data ../generated --disc "/path/to/Forbidden Siren (Spain).iso" \
    --undub ../undub.ovl --jp-disc "/path/to/Siren (Japan).iso"
```

`overlay.py check` compares the overlaid disc with the files `build.py`
writes, and `overlay.py extract` writes one file of it.

### Spanish subtitles

Neither release has dialogue subtitles. The port can draw them over the
Japanese voices: the text is transcribed from the Spanish dub and each line
is timed to the Japanese speech. The lines the Spanish release left in
Japanese (most generic shibito voices) have no subtitles yet.

The text is made from your copy of the game, on your machine, and stays under
`work/`. Making it needs both discs extracted, ffmpeg, Docker with an NVIDIA
GPU, the `ghcr.io/ggml-org/whisper.cpp:main-cuda` image and, in one folder,
the whisper.cpp models `ggml-large-v3-turbo.bin` and `ggml-silero-v5.1.2.bin`.
The containers run without network access.

```sh
cd tools
python3 siren.py extract "/path/to/Forbidden Siren (Spain).iso" "*" ../work/es
python3 siren.py extract "/path/to/Siren (Japan).iso" "*" ../work/jp
python3 voices.py inventory
python3 voices.py extract
python3 voices.py extract --japanese --root ../work/jp -o ../work/subs/audio_jp --kinds demo,movie
python3 voices.py transcribe --models /path/to/models
python3 voices.py segments --models /path/to/models --audio ../work/subs/audio_es
python3 voices.py segments --models /path/to/models --audio ../work/subs/audio_jp
python3 subtitles.py chunks
python3 voices.py transcribe --models /path/to/models --audio ../work/subs/audio_es_chunks
python3 subtitles.py build
cd ../work/runtime-build
./siren --data ../generated --disc "/path/to/Forbidden Siren (Spain).iso" \
    --undub ../undub.ovl --jp-disc "/path/to/Siren (Japan).iso" --subs ../subs/es.tsv
```

The transcription takes about half an hour on an RTX 4060. `subtitles.py
build` writes `es.tsv` for the port and `es.json` to review, with the
Japanese speech that got no Spanish line. Each line is one of Whisper's
segments, cut only at sentence ends with a pause or when it is too long for
two rows, and a segment that starts in lowercase continues the line before.

Whisper makes mistakes, proper names above all, so the lines are checked by
ear while playing, without reading ahead. Run the port with `--subs` and
`PS2_TRACE_SUBS=1`, keeping each run's log in `work/dialogos/registro/`
(named `port-YYYYMMDD-HHMMSS.log`). `subtitles.py review` then writes, for
each log, `work/dialogos/partidas/<date time>/` with what was heard in that
run for the first time, in the order it played: the Spanish audio at the
game's rate (`voices.py extract --rate 0 -o ../work/subs/audio_es_full`
first) and `revision.csv` (UTF-8 with BOM), one row per subtitle with its
audio file, the second it starts in it and Whisper's text. What has not been
heard yet waits in `work/dialogos/.pendiente/`. In the `corrección` column a
text replaces the line, `-` drops it, `+` joins it to the row above, whose
text then covers both, and `text | text` splits it in two. `build` applies
every sheet (`--review`) and lists the corrections that no longer match any
line and every comment; `review` keeps what the sheets already have. The
variants of a voice take the text of its close (`c`) take, which is the one
corrected.

### Launcher and in game

- The port opens on a launcher: **Play**, and pages for graphics, subtitles
  (on or off, and their size), keyboard and controller bindings, dead zones,
  and the game files: the discs (chosen with the system's file dialog and
  checked by their serial) and Spanish or Japanese voices. Command-line
  paths take the place of the saved ones. Settings apply as they change and are kept in
  `siren_settings.ini` next to the executable (`PS2_SETTINGS_FILE` keeps
  them elsewhere). If `ffmpeg` is installed, the launcher shows the title
  logo and the attract-mode demos from your disc behind it; nothing is
  written to disk. `--no-launcher` starts the game at once; runs with
  `--hidden`, `--vblanks`, `PS2_PAD_SCRIPT` or `PS2_PAD_PLAY` skip it as well.
- The launcher and the F4 menu are in Spanish, the only language: the port
  is for the PAL Spain release and its players. Every text of the interface
  is a string id in `runtime/include/ps2_i18n.h` with its Spanish text in
  `runtime/src/ps2_lang_es.c`; another language would be one more catalog,
  and `./siren --i18n-test` checks that none is missing.
- Controllers are read through SDL3 and can be plugged in while it runs.
- **F4** opens the same settings in game. **F11** or **Alt+Enter** toggles
  full screen; **Esc** quits.
- The memory card is a file in `saves/` under the working directory; set
  `PS2_SAVE_DIR` to keep it elsewhere.
- For bug reports, **F8** writes a full machine snapshot to `out/snap_NNN/`
  and **F7** logs every draw of the next frame.

## Tests

```sh
# Recompilers, format readers and reference tools
cd tools && python3 -B -m unittest discover -s . -t . -p "test_*.py"

# Runtime self-tests (from work/runtime-build)
./siren --gs-test
./siren --vu-test
./siren --vif-test
./siren --vk-test
./siren --subs-test
./siren --i18n-test
./siren --data ../generated --disc "/path/to/the.iso" --hle-test
```

## Layout

- `config/`: what the recompiler needs to know about SCES_523.30 (code
  ranges, function names, functions replaced by the runtime).
- `tools/ps2recomp/`: the EE (R5900) recompiler, ELF to C.
- `tools/vumicro/`: VU1 microcode disassembler, hazard checker and recompiler.
- `tools/pcsx2ref/`: runs PCSX2 as a reference (traces, savestates, RAM and
  frame comparisons over PINE).
- `tools/*.py`: readers for the game's formats (SIREN.TBL, SLDI, PSS, ADPCM),
  the undub tools, and the subtitle tools (`voices.py`, `subtitles.py`).
- `runtime/`: the console runtime. The IOP runs on ps2xIOP.

## Undub tools

Before the port, the project built an undub: the PAL Spain release with the
Japanese voices, keeping the Spanish text. It needs both ISOs. The entry points
are `tools/siren.py` (lists and extracts the files indexed by SIREN.TBL),
`tools/build.py` and `tools/verify.py`; each takes `--help`. `build.py` reads
both ISOs directly (`--jp-iso`) or trees extracted with `siren.py extract`.

## Credits and license

Licensed under the GNU General Public License v3 (see `LICENSE`).

- The runtime and the EE recompiler are derived from the
  [Ace Combat 5 static recompilation](https://github.com/sal063/Ace-Combat-5-Static-recompilation)
  by sal063, under the Apache License 2.0. See `runtime/NOTICE` and
  `tools/ps2recomp/NOTICE` for what changed.
- IOP emulation is ps2xIOP from [PS2Recomp](https://github.com/ran-j/PS2Recomp)
  by ran-j, GPL v3 (`runtime/third_party/ps2xIOP/NOTICE`).
- Dear ImGui by Omar Cornut, MIT License.

This project is not affiliated with or endorsed by Sony Interactive
Entertainment. Forbidden Siren and SIREN are trademarks of their respective
owners.
