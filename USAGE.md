# Running and debugging

## Expected layout

The original game directory is expected to contain:

```
game/
  Bin/Razor.exe
  Data/
  native/razor-native     <- this binary, or a symlink/copy of it
```

Run from `Bin/` so the shim resolves `Data/`, `Save/` and the registry paths the
same way the original executable does:

```bash
cd "Bin" && ../native/razor-native
```

Only one game process/window should exist at a time. If stale processes need to
be removed, use the exact process names:

```bash
pkill -9 -x razor-native
pkill -9 -x Razor.exe
pkill -9 -x wineserver64
pkill -9 -x winedevice.exe
```

Wine is not required and should not be started.

## Graphics

Keep DRI3 enabled. Do **not** set `LIBGL_DRI3_DISABLE=1`.

## DirectSound diagnostics

```bash
cd "Bin" && RAZOR_SHIM_DSOUND_LOG=1 RAZOR_SHIM_DSOUND_DUMP=1 ../native/razor-native
```

- `RAZOR_SHIM_DSOUND_LOG=1` writes timestamped, sequenced DirectSound calls to
  `Bin/shim.log` (or the current directory's `shim.log`).
- `RAZOR_SHIM_DSOUND_DUMP=1` writes the mixed output to `/tmp/razor-ds-out.raw`
  and each played source buffer to `/tmp/razor-ds-src-N.raw`.
- `RAZOR_SHIM_DSOUND_NOAUDIO=1` opens no SDL audio device.

The log is the primary way to correlate a sound glitch with the exact
`Buffer.Play`, `SetVolume`, `3D.SetAllParameters`, `Listener.*` and
`IKsPropertySet.*` calls that produced it.

## Other debug flags

Common switches (all optional):

| Variable | Effect |
| --- | --- |
| `RAZOR_SHIM_LOG=1` | general shim logging |
| `RAZOR_SHIM_INPUT_LOG=1`, `RAZOR_SHIM_MOUSE_LOG=1` | input diagnostics |
| `RAZOR_SHIM_WND_LOG=1` | window/message diagnostics |
| `RAZOR_SHIM_FPS_LOG=1` | frame-rate diagnostics |
| `RAZOR_SHIM_TEX_LOG=1`, `RAZOR_SHIM_DRAW_LOG=1` | rendering diagnostics |
| `RAZOR_SHIM_LIGHT_LOG=1` | lighting diagnostics |
| `RAZOR_SHIM_MCI_LOG=1` | WinMM/MCI diagnostics |
| `RAZOR_SHIM_IDENTITY=1` | identity/debug overlay behaviour |
| `RAZOR_SHIM_MOUSE_GRAB_OFF=1` | disable pointer grab |
| `RAZOR_SHIM_MOUSE_ABS=1` | use absolute mouse coordinates |

`log-mouse.sh` is an optional helper that waits for the game window and logs
XI2 mouse events to `/tmp/razor-mouse.log`. It starts the game if needed; use it
only when mouse diagnostics are required.
