# Razor Native (Linux x86)

Native 32-bit Linux runtime for **Shadow Force: Razor Unit** (`Bin/Razor.exe`).

This project loads the original Windows PE directly, rewrites its imports to
native shims, and runs the original x86 machine code on Linux. There is no Wine,
no runtime emulation layer, and no Windows dependency: every imported DLL call
is redirected to a native implementation in this repository.

The original game assets and `Razor.exe` are **not** included here. See
[LICENSE-NOTE.md](LICENSE-NOTE.md).

## What is here

| Path | Purpose |
| --- | --- |
| `src/loader.c` | PE mapping, IAT rewriting, CRT/entry startup |
| `src/rtl.c`, `src/registry.c` | CRT runtime, paths, registry emulation |
| `src/kernel32.c`, `src/user32.c`, `src/gdi32.c` | Core Win32 shims, window/input |
| `src/advapi32.c`, `src/ole32.c`, `src/winmm.c`, `src/ws2_32.c` | Remaining Win32 imports |
| `src/ddraw.c`, `src/d3d8.c`, `src/dinput8.c` | Graphics/input shims over SDL2 + OpenGL |
| `src/dsound.c` | DirectSound shim and 44.1 kHz stereo SDL2 mixer |
| `include/shim.h` | Shared declarations |
| `tools/gen_vtable.py` | Helper for generating COM vtable tables |
| `razor-native` | Prebuilt 32-bit Linux ELF (can be rebuilt from source) |
| `log-mouse.sh` | Optional diagnostic helper for mouse/input logging |

## Documentation

- [BUILD.md](BUILD.md) — dependencies and build commands
- [USAGE.md](USAGE.md) — how to run, debug flags, log files
- [ARCHITECTURE.md](ARCHITECTURE.md) — how the shim is structured
- [SOUND_NOTES.md](SOUND_NOTES.md) — DirectSound and the known audio issue
- [STATUS.md](STATUS.md) — working features and known limitations
- [CONTRIBUTING.md](CONTRIBUTING.md) — testing protocol and change guidelines
- [CHANGELOG.md](CHANGELOG.md) — generated commit history entries
- [HISTORY.md](HISTORY.md) — why the repository has 6211 commits
- [LICENSE-NOTE.md](LICENSE-NOTE.md) — what is and is not included
- [SECURITY.md](SECURITY.md) — private reporting notes

## Quick start

```bash
make clean && make -j2
```

Run the game from its original `Bin/` directory, pointing at this build:

```bash
cd "Bin" && ../native/razor-native
```

Do not set `LIBGL_DRI3_DISABLE`; DRI3 must stay enabled.

## Current status

The port runs the game natively on 32-bit Linux. Menu sound, speech, music,
input, rendering, single-instance locking and exit are working. One unresolved
loud, intermittent high-pitched/radio-like interference remains coupled with
shooting and walking noise under native Linux and Wine32; it is correct under
Windows. See [SOUND_NOTES.md](SOUND_NOTES.md) for details.
