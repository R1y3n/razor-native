# Contributing

## Ground rules

- Native 32-bit Linux only. Do not add Wine, runtime emulation, or Windows DLL
  dependencies.
- Only the DirectSound/interference issue is in scope for current work. Leave
  sky, white-texture and unrelated rendering issues untouched.
- Keep DRI3 enabled; never add `LIBGL_DRI3_DISABLE=1`.
- Do not launch the game automatically from scripts or tooling. The user tests
  manually; provide the command and wait for results.
- Preserve exactly one game process/window. Kill extras only by exact name:
  `pkill -9 -x razor-native`, `pkill -9 -x Razor.exe`,
  `pkill -9 -x wineserver64`, `pkill -9 -x winedevice.exe`.

## Making changes

1. Edit the shim source under `src/` or `include/`.
2. Rebuild with `make clean && make -j2`.
3. Describe the expected audible change before asking for a test run.
4. Provide the exact test command; do not run the game yourself.

## Test command template

```bash
cd "Bin" && RAZOR_SHIM_DSOUND_LOG=1 RAZOR_SHIM_DSOUND_DUMP=1 ../native/razor-native
```

Ask for `Bin/shim.log` and `/tmp/razor-ds-out.raw` when sound behaviour changes.

## Style

- Match the existing C style (K&R braces, 4-space-ish indentation, small static functions).
- Keep COM vtable layouts and stdcall arities exact; the original x86 code calls
  through raw slot offsets.
- Prefer narrowly scoped, reversible changes and document them in
  [SOUND_NOTES.md](SOUND_NOTES.md) when they affect audio.
