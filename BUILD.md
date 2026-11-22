# Building

The runtime is a 32-bit Linux executable. A 32-bit toolchain and 32-bit SDL2 /
OpenGL development libraries are required.

## Dependencies

On a Debian/Ubuntu-style system:

```bash
sudo dpkg --add-architecture i386
sudo apt install gcc-multilib libc6-dev-i386 \
    libsdl2-dev:i386 libgl1-mesa-dev:i386 pkg-config
```

`pkg-config --cflags sdl2` and `pkg-config --libs sdl2` must work for the
32-bit architecture; the Makefile uses them automatically.

## Build

From the repository root:

```bash
make clean
make -j2
```

This produces `./razor-native`. The checked-in binary is the last known good
32-bit build and can be used directly, but rebuilding from source is preferred
after any change.

## Compiler flags

The Makefile uses:

- `-m32` — 32-bit code generation and linking
- `-mstackrealign`, `-fno-stack-protector` — compatibility with the original PE calling conventions
- `-fPIC`, `-Wl,-z,relro` — hardening
- SDL2 and OpenGL headers/libraries from `pkg-config`

No Wine headers or Windows runtime libraries are used.

## Troubleshooting

- **`gcc: error: unrecognized command-line option '-m32'`** — the 32-bit compiler
  multilib support is missing.
- **`Cannot find -lSDL2`** — the 32-bit SDL2 development package is missing
  (often installed as `libsdl2-dev:i386`).
- **Link errors involving `-lGL`** — install the 32-bit OpenGL development
  package.
- **Game starts without 3D acceleration** — make sure DRI3 is enabled. Do not
  work around rendering problems with `LIBGL_DRI3_DISABLE=1`.
