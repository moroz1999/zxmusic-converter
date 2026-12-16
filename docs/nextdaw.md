# NextDAW (ZX Spectrum Next)

`tools/nextdaw2wav` renders songs of Gari Biasillo's NextDAW to WAV. It is a C++ reimplementation:
its behaviour and lookup tables were recovered from the original Z80 player and editor, but it ships none of their
binaries. The NextDAW license forbids redistribution, so never commit the original player, editor or demo songs.

## Formats

| File   | Content                       | Detection               |
|--------|-------------------------------|-------------------------|
| `.daw` | Editable project              | starts with `NextDAW `  |
| `.ndr` | Song exported for the runtime | starts with `45 01`     |
| `.nfx` | Sound effect bank             | not supported (no song) |

Pipeline of a project: `project_compiler` (the same output as EXPORT in the editor) → `player` → `renderer`.
`nextdaw2wav --ndr in.daw out.ndr` stops after the first step.

### `.daw`

`"NextDAW "`, version `u16` (latest `0x0146`), then sections. All numbers are little-endian.

- `PATC`: count `u8`, 91-byte patches (older versions lack some fields, see `ProjectReader`).
- `SEQ `: count `u16`; each: name[8], bars - 1, default patch, note count, notes {pitch, time `u16`, duration, velocity, patch}.
- `TRAC` x 9: name[12], unused byte, clip count, clips {bar, transpose, color, sequence `u16`}.
- `PRJS`: view `u16` x 2, tempo, loop flag, AY config, `u16` x 2, loop start and loop end `u16` in 1/16 notes.
- `END `

### `.ndr`

8 KiB blocks. Block 0: header (song offset at 6), patches with their tables, tracks, song. Blocks 1-7: sequences,
which consist of time bytes followed by a note (`< 0x80`) or a command: `80` end, `81` wait for the next time byte,
`82` set patch, `83` advance 192 ticks, `84` go to another block.

## Playback

- 96 ticks per bar, `tempo * 256 / 125` (50 Hz) or `/ 150` (60 Hz) 1/256 ticks per frame.
- 9 channels on three AY chips. AY config bits 0-2 switch a chip to mono, bits 3-5 turn a chip off.
- An exported song is rendered up to its loop end. A project is rendered up to the end of the arrangement, because its
  loop region may be just a work in progress. Then notes are released and their tails are played.
- The output is normalized by its peak level.

## Verification

The compiler output was compared with songs exported by the editor, and the AY registers of every frame with
`NextDAW_RuntimePlayer_E000.bin` running in a Z80 emulator (demo songs and randomized patches, 50 and 60 Hz).
Known deliberate differences, both being undefined behaviour of the original:
- notes above the tone table are clamped to its last note;
- echo is audible on a channel which has not played any note yet (the original reads a patch from address 0).

## Build

`make` in `tools/nextdaw2wav` (Debian 13 container, `build-essential`), then copy the static `nextdaw2wav` binary to
`music_back/binaries/nextdaw/`. AY emulation is [ayumi](https://github.com/true-grue/ayumi) (MIT).
