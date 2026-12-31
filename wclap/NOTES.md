# INTERSECT

A WCLAP port of [INTERSECT](https://github.com/tucktuckg00se/INTERSECT) by tucktuckg00se (GPL-3.0, release v0.20.2). It is not an official build.

Build: `scripts/build-port.sh ../intersect` in `circuit-forge`. Submodules needed: `signalsmith-stretch`, `signalsmith-linear`, `bungee`
and in it `submodules/pffft` and `submodules/eigen`.

## What is different

- Samples are opened with FILES, "+ ADD SAMPLE" on a group, Open Files or Open Folder. The page can't take dropped files, and it can't see the computer's folders: what was
  opened is in "Samples" until the page closes.
- The samples are part of the session and of every preset, because their paths mean nothing here. A long sample makes large sessions.
- Sessions of the original open with their slices and settings. Their samples have to be relinked, as after a move to another computer.
- Presets, themes and settings are kept if the host gives the plugin a folder for presets. Otherwise they last as long as the plugin is loaded.
- What the original writes to a folder or lets you drag into the DAW (slices, MIDI, kits) comes as a download, several files as a ZIP.
- WAV, AIFF, FLAC and MP3. A kit holds 32 million frames, about 11 minutes at 48 kHz; what doesn't fit is shown as missing.

## What was left out

- Stem separation: it needs ONNX Runtime and models that are downloaded.
- Import from URL: it needs yt-dlp and ffmpeg as programs.
- REX2 and Ogg Vorbis files, and the update check.
- The themes studio98 and bitwig-default: their colours are those of other programs, without a licence we know of.

## How it works

`module.wasm` has the original's processor, `ui.wasm` its editor on a second processor that makes no sound. `sync.h` lists what the two exchange.
Samples lie at `/kit/<checksum>/<name>` in both, so a path means the same sound in every session. A session is what the original writes, then the
samples. `left_out.cpp` stands in for what was left out, `host_folder.cpp` keeps the user's files in the host's folder, and `neon/arm_neon.h` has the few
vector functions PFFFT asks for on WebAssembly. `check-state.bin` is made by `make-check-state.py`.
