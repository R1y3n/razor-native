# Status

## Working

- Native 32-bit Linux execution of `Bin/Razor.exe` with no Wine or emulation layer
- PE loading, IAT rewriting, CRT startup, PEB/TEB and registry shims
- Path translation, single-instance lock, window creation and input
- 60 FPS frame pacing and clean exit
- DirectSound enumeration, buffer creation, playback, volume and pan
- Menu sound, speech/music playback and MCI shims
- Direct3D 8 / DirectDraw / DirectInput 8 shims over SDL2 and OpenGL

## Known limitations

- An intermittent loud high-pitched / radio-like interference remains on
  bullet and footstep noise under native Linux and Wine32; Windows is correct.
  See [SOUND_NOTES.md](SOUND_NOTES.md). The 3D attenuation/placement fix reduced
  it substantially but did not fully eliminate it.
- EAX 2.0 property sets are not implemented; capability probes report no support.
- Sky rendering / white-texture rendering issues are out of scope for this
  repository and were deliberately left untouched.

## Rendering requirement

DRI3 must remain enabled. Do not reintroduce `LIBGL_DRI3_DISABLE=1`.

## Scope of this repository

Only the native port is kept here. Original game binaries, archives, textures,
sounds and configuration files are not included.
