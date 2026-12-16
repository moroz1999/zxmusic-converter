## Project Domain

PHP web application that converts ZX Spectrum native audio formats to MP3. Acts as an HTTP backend: receives a file upload with metadata, runs the appropriate converter binary, and returns a JSON response with the resulting MP3 file name and track metadata.

---

## Supported Formats

| Extension | Tracker / Tool     | Converter class       | Pipeline                           |
|-----------|--------------------|-----------------------|------------------------------------|
| `*` (default) | ZX Spectrum trackers (PT3, STC, AYC, PSG, NSF, VTX, etc.) | `ZxTuneConverter`   | file → zxtune123.exe → MP3         |
| `.aks` v1  | Arkos Tracker 1    | `Arkos1Converter`     | file → SongToYm → YM → zxtune123 → OGG |
| `.aks` v2/v3 | Arkos Tracker 2/3 | `Arkos2Converter`     | file → SongToWav → WAV → ffmpeg → MP3 |
| `.fur`     | Furnace Tracker    | `FurnaceConverter`    | file → furnace → WAV → ffmpeg → MP3 |
| `.chp`     | ChipNSfx           | `ChipNSfxConverter`   | file → chipnsfx → WAV → ffmpeg → MP3 |
| `.daw`, `.ndr` | NextDAW        | `NextDawConverter`    | file → nextdaw2wav → WAV → ffmpeg → MP3, see [nextdaw.md](nextdaw.md) |

**Version detection for `.aks`**: The file is a ZIP or GZIP archive wrapping an XML document.
- **Arkos 1** XML: no namespace, has `<Version>`, `<Name>`, `<Author>`, `<MasterFrequency>` elements.
- **Arkos 2** XML: has `aks:` XML namespace, with `aks:title` and `aks:author` elements.
- **Arkos 3** XML: declares the `aks:` namespace, but its elements are not prefixed. Handled as Arkos 2.

---

## AY/YM Chip Parameters (ZxTune)

These are passed via `ConversionConfig` and forwarded to `zxtune123.exe`:

| Parameter      | ZxTune option         | Default   | Description                                    |
|----------------|-----------------------|-----------|------------------------------------------------|
| `frequency`    | `aym.clockrate`       | 1770000   | Master clock in Hz (ZX Spectrum: 1.77 MHz)     |
| `chipType`     | `aym.type`            | 0         | Chip model: 0 = AY-3-8910, 1 = YM2149         |
| `channels`     | `aym.layout`          | 0         | Stereo layout (ABC, ACB, BAC, etc.)            |
| `frameDuration`| `--frameduration`     | 20000     | Frame duration in microseconds (50 Hz = 20000) |

For Arkos 1, `frequency` is overridden from the `<MasterFrequency>` field embedded in the `.aks` XML.

---

## Directory Layout (Runtime)

```
uploads/{id}/     — uploaded original file, kept after conversion
result/{id}/      — intermediate files (WAV, YM, MP3); deleted after conversion
public/music/     — final MP3 files, publicly accessible
```

All intermediate files in `result/{id}/` are cleaned up after the converted MP3 is moved to `public/music/`.

---

## ConversionResult Fields

Returned as JSON array to the caller:

| Field         | Description                                              |
|---------------|----------------------------------------------------------|
| `mp3Name`     | Final MP3 filename in `public/music/`                   |
| `title`       | Track title (from tracker metadata or empty)            |
| `author`      | Author name (from tracker metadata or empty)            |
| `time`        | Duration string (from ZxTune output or empty)           |
| `channels`    | Channel count string (from ZxTune or hardcoded `"3"`)   |
| `type`        | Format type identifier (e.g., `"AKS"`, `"FUR"`, `"CHP"`) |
| `container`   | Container type identifier (same as `type` for most)    |
| `program`     | Tracker/program that created the file                   |

ZxTune multi-subtune files produce multiple `ConversionResult` entries (one per subtune).

---

## Binaries

The hosting has no Docker, Wine or Mono, so every binary in use is a Linux x86_64 build under `binaries/`.
They must keep the executable bit (stored in git; restore with `chmod +x` after an FTP upload):

| Path                                | Used by             |
|-------------------------------------|---------------------|
| `binaries/zxtune/zxtune123`         | `ZxTuneConverter`   |
| `binaries/arkos2/tools/SongToYm`    | `Arkos1Converter`   |
| `binaries/arkos2/tools/SongToWav`   | `Arkos2Converter`   |
| `binaries/chipnsfx/chipnsfx`        | `ChipNSfxConverter` |
| `binaries/furnace/furnace`          | `FurnaceConverter`  |
| `binaries/nextdaw/nextdaw2wav`      | `NextDawConverter`  |
| `binaries/ffmpeg/ffmpeg`            | `FfmpegConverter`   |

`FfmpegConverter` is a shared dependency used by Arkos2, Furnace, ChipNSfx and NextDAW to encode WAV → MP3 at 320 kbps stereo (`-ab 320k -joint_stereo 0 -ac 2`).

### Static builds

`chipnsfx`, `furnace`, `ffmpeg` and `nextdaw2wav` (built from `tools/nextdaw2wav`) are fully static and need no system libraries. `SongToYm` and `SongToWav` are
upstream Arkos Tracker 3 builds and need glibc 2.29 or newer. Build recipe (Debian 13 container):

```sh
apt-get install -y --no-install-recommends build-essential cmake git ca-certificates nasm pkg-config libmp3lame-dev python3-minimal

# chipnsfx: DEBUG drops the tracker UI and SDL2, leaving the command line converter
gcc -DDEBUG -O2 -static -s -xc CHIPNSFX.C -o chipnsfx

# furnace v0.6.8.3 (clone with submodules): no GUI, no audio output
cmake -S furnace -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_GUI=OFF -DUSE_SDL2=OFF -DUSE_RTMIDI=OFF -DWITH_JACK=OFF \
    -DWITH_PORTAUDIO=OFF -DWITH_LOCALE=OFF -DUSE_BACKWARD=OFF -DWITH_RENDER_OPENGL=OFF -DWITH_RENDER_OPENGL1=OFF \
    -DWITH_RENDER_SDL=OFF -DCMAKE_EXE_LINKER_FLAGS=-static
cmake --build build -j"$(nproc)"

# ffmpeg n7.1.1: WAV to MP3 only
./configure --disable-everything --disable-autodetect --disable-doc --disable-network --disable-ffplay --disable-ffprobe \
    --enable-libmp3lame --enable-demuxer=wav --enable-decoder=pcm_u8,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le \
    --enable-encoder=libmp3lame --enable-muxer=mp3 --enable-protocol=file --enable-filter=aresample,aformat,anull \
    --enable-swresample --extra-ldflags=-static --extra-libs=-lm
make -j"$(nproc)"
```

### ZxTune build

`binaries/zxtune/zxtune123` is a Linux x86_64 build (for the Docker image) of ZXTune `develop` at commit
`1db05e31` (`--version`: `r5112-77-g1db05e312`), built from https://github.com/vitamin-caig/zxtune.

Why this exact commit:
- Release r5112 removed `--frameduration`; it was restored in `develop` by merge `12dc5c2` (after r5112, not released yet).
- The 2026-12-04 module opening rework (somewhere between `1db05e31`, good, and `2dfd3aeb`, bad; not bisected) breaks output paths: the `Playing:` line
  shows `0` instead of `file?subpath`, and `[Subpath]` becomes `0`, so multi-track files overwrite each other and
  `ZxTuneConverter::parseInfo()` finds nothing. Re-check this before moving to a newer build.

Output differences vs older builds (r4950 and earlier): no `Channels:` line (replaced by `Loop duration:`), so
`channels` is empty for ZxTune results; `Program:` no longer has the trailing `compilation of`.

Build recipe (Debian 13 container, same base as `php:8.5-apache`; boost linked statically):

```sh
apt-get install -y --no-install-recommends build-essential git libboost-program-options-dev zlib1g-dev \
    libasound2-dev libpulse-dev zip python3-minimal ca-certificates
git checkout 1db05e31   # git describe needs tags, so do not use a shallow clone
make platform=linux arch=x86_64 distro=trixie system.zlib=1 boost.force_static=1 tools.python=python3 \
    -j"$(nproc)" -C apps/zxtune123
# result: bin/linux_x86_64/release/zxtune123
```

The OGG/MP3 backends are loaded at runtime: the image needs `libogg0`, `libvorbis0a`, `libvorbisenc2` for `--ogg`
(and `libmp3lame0` for `--mp3`), otherwise zxtune123 reports `unrecognised option '--ogg'`.