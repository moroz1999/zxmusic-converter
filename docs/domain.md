## Project Domain

PHP web application that converts ZX Spectrum native audio formats to MP3. Acts as an HTTP backend: receives a file upload with metadata, runs the appropriate converter binary, and returns a JSON response with the resulting MP3 file name and track metadata.

---

## Supported Formats

| Extension | Tracker / Tool     | Converter class       | Pipeline                           |
|-----------|--------------------|-----------------------|------------------------------------|
| `*` (default) | ZX Spectrum trackers (PT3, STC, AYC, PSG, NSF, VTX, etc.) | `ZxTuneConverter`   | file → zxtune123.exe → MP3         |
| `.aks` v1  | Arkos Tracker 1    | `Arkos1Converter`     | file → AKSToYM.exe → YM → zxtune123.exe → MP3 |
| `.aks` v2  | Arkos Tracker 2    | `Arkos2Converter`     | file → SongToWav.exe → WAV → ffmpeg → MP3 |
| `.fur`     | Furnace Tracker    | `FurnaceConverter`    | file → furnace.exe → WAV → ffmpeg → MP3 |
| `.chp`     | ChipNSfx           | `ChipNSfxConverter`   | file → CHIPNSFX.EXE → WAV → ffmpeg → MP3 |

**Version detection for `.aks`**: The file is a ZIP or GZIP archive wrapping an XML document.
- **Arkos 1** XML: no namespace, has `<Version>`, `<Name>`, `<Author>`, `<MasterFrequency>` elements.
- **Arkos 2** XML: has `aks:` XML namespace, with `aks:title` and `aks:author` elements.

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

All binaries are Windows `.exe` files located under `binaries/`:

| Path                                | Used by             |
|-------------------------------------|---------------------|
| `binaries/zxtune/zxtune123`         | `ZxTuneConverter`   |
| `binaries/arkos1/Tools/AKSToYM.exe` | `Arkos1Converter`   |
| `binaries/arkos2/tools/SongToWav.exe` | `Arkos2Converter` |
| `binaries/chipnsfx/CHIPNSFX.EXE`   | `ChipNSfxConverter` |
| `binaries/furnace/furnace.exe`      | `FurnaceConverter`  |
| `binaries/ffmpeg/bin/ffmpeg.exe`    | `FfmpegConverter`   |

`FfmpegConverter` is a shared dependency used by Arkos2, Furnace, and ChipNSfx to encode WAV → MP3 at 320 kbps stereo (`-ab 320k -joint_stereo 0 -ac 2`).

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