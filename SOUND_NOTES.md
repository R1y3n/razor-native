# Sound notes

## Mixer

The shim mixes every playing secondary buffer into a single SDL2 audio stream:

- output format: 44100 Hz, stereo, signed 16-bit
- master trim: linear `x * 0.8` with hard clamp at the s16 limits
- per-buffer volume: `pow(10, vol / 2000)`, where `vol` is DirectSound
  hundredths of a dB (0 = full scale, -10000 = silence)
- resampling: 8-tap Lanczos band-limited filter with a 16.16 fractional phase
- 22050 Hz effects use a lower cutoff to suppress images above Nyquist

Music and speech are 44100 Hz and are not low-passed. The quieter 11025 Hz
assets use a slightly wider cutoff.

## 3D state

Razor never calls `SetPan`. It supplies spatial information through COM:

- `IDirectSound3DBuffer` slot `0x30` is `SetAllParameters(DS3DBUFFER*, dwApply)`.
  The shim reads position, min/max distance and mode from that structure.
- `IDirectSound3DListener` receives `SetPosition` and `SetOrientation` every
  frame. The shim stores these for distance attenuation and stereo placement.
- `IKsPropertySet::QuerySupport` is used for EAX 2.0 listener/buffer property
  set probes; the shim currently reports `support = 0`.

## Known unresolved issue

Under native Linux and under Wine32, an intermittent loud high-pitched /
radio-like interference remains coupled with shooting bullet noise and walking
noise. It comes and goes in short bursts (subjectively "pcchht ... quarter
second silence ... pcchht"). The same game sounds correct under Windows.

Observations:

- The affected assets are 22050 Hz mono, full-scale white-noise buffers such as
  `sound\W\pb_s.wav`, `sound\W\pb_e_s.wav`, `sound\Shells\concrete_1.wav` and
  `sound\Steps\concrete_land.wav`. Explosions are also 22050 Hz noise but sound
  fine, so source rate/noise alone is not sufficient to explain it.
- The problem persists across resampler cutoff changes (0.24, 0.35, 0.475),
  white-noise attenuation, COM lifetime fixes, and under Wine32.
- Dumping the output shows no digital underruns; the 35 s silent region in early
  dumps corresponds to game idle time, not audio device failure.
- Applying the DirectSound 3D state (distance attenuation + placement) made the
  issue much better, but a residual remains.

## Debug workflow

```bash
cd "Bin" && RAZOR_SHIM_DSOUND_LOG=1 RAZOR_SHIM_DSOUND_DUMP=1 ../native/razor-native
```

Walk/shoot until the interference appears, then inspect `Bin/shim.log` for
`Buffer.Play`, `SetVolume`, `white-noise`, `3D.SetAllParameters`, `Listener.*`
and `IKsPropertySet.*`, and `/tmp/razor-ds-out.raw` for the mixed output.
