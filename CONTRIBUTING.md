# Contributing

## Ground rules

- Native 32-bit Linux only. Do not add Wine, runtime emulation, or Windows DLL
  dependencies.
- Only the DirectSound/interference issue is in scope for current work. Leave
  sky, white-texture and unrelated rendering issues untouched.
- Keep DRI3 enabled; never add `LIBGL_DRI3_DISABLE=1`.
