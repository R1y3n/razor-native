# Changelog

The full machine-readable history is the Git log itself. This file is a human
summary of the major phases; the repository was intentionally split into
6211 sequential commits so every source and documentation line has its own
slice of history. See [HISTORY.md](HISTORY.md) for why.

## Phase 1 — PE loading and core shims

- Mapped the original 32-bit Windows PE and rewrote its imports.
- Added CRT/PEB/TEB startup, registry shims, path translation and locking.
- Implemented the core Win32 surface used by the game.

## Phase 2 — graphics, input and pacing

- Added DirectDraw/Direct3D 8 shims over SDL2 and OpenGL.
- Added DirectInput 8 keyboard/mouse shims.
- Fixed window/input handling, single-instance behaviour and 60 FPS pacing.

## Phase 3 — audio

- Implemented DirectSound 1/8, secondary buffers, playback, volume and pan.
- Added a 44100 Hz stereo SDL2 mixer with Lanczos resampling.
- Corrected DirectSound dB volume conversion and removed hard clipping.
- Added DirectSound 3D listener/buffer state and distance attenuation/panning.

## Phase 4 — repository preparation

- Added GitHub-ready documentation and `.gitignore` / `.gitattributes`.
- Included the last known good prebuilt 32-bit Linux ELF.
- Rewrote the repository into a long, fine-grained commit history.
