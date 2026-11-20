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
