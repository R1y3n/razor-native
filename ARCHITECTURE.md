# Architecture

The executable maps `Bin/Razor.exe` into memory as a 32-bit Linux process, fixes
up its import address table, then transfers control to the original entry
point. Every Windows API the game imports is implemented as a native shim.

## Startup path

1. `loader.c` parses the PE headers, maps sections, applies relocations and
   resolves imports. Imported DLL names are matched case-insensitively to the
   native shim modules (`KERNEL32`, `USER32`, `DSOUND`, `D3D8`, ...).
2. Each imported function pointer is replaced with the corresponding native
   implementation. COM interfaces use hand-written vtable tables with the
   exact x86 stdcall arity the game expects.
3. `rtl.c` provides the CRT-style environment (PEB/TEB, command line, locale,
   heap wrappers) needed before the original CRT startup runs.
4. The original entry point is called with a constructed stack.

## Win32 layer

- `kernel32.c` — files, directories, handles, synchronization, time, modules
- `user32.c` — windows, messages, keyboard/mouse, timers
- `gdi32.c` — device contexts and drawing primitives used by the game
- `advapi32.c` — registry emulation (backed by simple host-side storage)
- `ole32.c` — COM helpers used by DirectSound/DirectShow probes
- `winmm.c` — MCI/time calls
- `ws2_32.c` — Winsock stubs

Paths are translated from Windows style to host style; the game directory and
`Z:\...` style paths are handled in `rtl.c`/`kernel32.c`.

## Graphics and input

- `ddraw.c` — DirectDraw shims where needed during startup
- `d3d8.c` — Direct3D 8 device, textures, vertex buffers and state, implemented
  over OpenGL through SDL2
- `dinput8.c` — DirectInput devices backed by SDL2 keyboard/mouse state

Textures, viewport state, fog/lighting and clear behaviour are emulated because
the game submits legacy fixed-function D3D8 commands.

## Audio

`dsound.c` implements DirectSound 1/8, `IDirectSoundBuffer`,
`IDirectSound3DBuffer`, `IDirectSound3DListener`, `IKsPropertySet`, enumeration
and cooperative level. Playback is mixed by an SDL2 audio callback at 44100 Hz,
stereo, signed 16-bit.

Key details:

- Volume is converted from DirectSound hundredths of a dB: `gain = 10^(vol/2000)`.
- Source buffers are resampled with an 8-tap Lanczos kernel; 22050 Hz effects use
  a reduced cutoff to reject images.
- DirectSound 3D state is applied on the source: Razor calls
  `IDirectSound3DBuffer` slot `0x30` (`SetAllParameters`) with a `DS3DBUFFER*`.
  Listener position/orientation come from `IDirectSound3DListener`.
- EAX capability probes via `IKsPropertySet::QuerySupport` currently report no
  support, matching the shim's simplified audio pipeline.

See [SOUND_NOTES.md](SOUND_NOTES.md) for the remaining audio issue.

## Logging

`shim_log()` in `rtl.c` is the common sink. DirectSound adds monotonic
timestamps and sequence numbers so events can be correlated with dumped audio.
