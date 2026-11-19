/* DirectSound shim.
 *
 * Razor imports DSOUND.dll!#2, which is DirectSoundEnumerateA (two stdcall
 * arguments).  Its enumeration callback calls CoCreateInstance on
 * CLSID_DirectSound8 and drives the returned COM interfaces.  The original
 * x86 code expects the real DirectX 8 vtable layouts, so every method here has
 * the exact stdcall arity (including the implicit `this` pointer).
 */
#include "shim.h"
#include <SDL2/SDL.h>
#include <pthread.h>
#include <math.h>
#include <time.h>

typedef enum { DSK_DEV, DSK_BUF, DSK_LISTENER, DSK_3DBUF, DSK_KS } ds_kind;

typedef struct ds_obj ds_obj;

typedef struct wfx {
    uint16_t tag, channels;
    uint32_t rate, bytes_per_sec;
    uint16_t block_align, bits, extra;
} wfx;

struct ds_obj {
    void **vtbl;
    int ref;
    ds_kind kind;
    ds_obj *owner;

    /* device state */
    SDL_AudioDeviceID audio;
    uint32_t out_rate;
    pthread_mutex_t lock;
    ds_obj *buffers;
    int primary;

    /* buffer state */
    wfx fmt;
    uint8_t *data;
    uint32_t size;
    uint32_t play_pos;
    uint32_t play_frac;
    uint32_t write_pos;
    uint32_t flags;
    int playing, looping;
    int volume;             /* DirectSound 0..-10000, hundredths of a dB */
    int pan;                /* -10000..10000 */
    double gain;            /* linear amplitude for volume */
    double noise_atten;     /* extra trim for full-scale white-noise SFX */
    uint32_t frequency;

    /* DirectSound 3D state supplied through IDirectSound3DBuffer slot 12.
     * Razor never calls SetPan; Windows uses this state for distance
     * attenuation and stereo placement. */
    float d3d_pos[3], d3d_vel[3];
    float d3d_min, d3d_max;
    uint32_t d3d_mode;
    int d3d_valid;

    int dumped;
    ds_obj *next;
};

/* Listener state (IDirectSound3DListener).  The game updates it every frame. */
static float lsn_pos[3] = { 0.0f, 0.0f, 0.0f };
static float lsn_front[3] = { 0.0f, 0.0f, 1.0f };
static float lsn_top[3] = { 0.0f, 1.0f, 0.0f };

static int ds_verbose = -1;
static unsigned long ds_log_seq = 0;
static int ds_log_on(void)
{
    if (ds_verbose < 0) ds_verbose = getenv("RAZOR_SHIM_DSOUND_LOG") != NULL;
    return ds_verbose;
}
/* Timestamps/sequence numbers make it possible to correlate a repeated
 * "chhhh" with the exact buffer/Play/SetVolume/3D calls that produced it. */
#define DSLOG(fmt, ...) do { if (ds_log_on()) { \
    struct timespec _dts; clock_gettime(CLOCK_MONOTONIC, &_dts); \
    unsigned long _dseq = __sync_fetch_and_add(&ds_log_seq, 1UL); \
    shim_log("dsound", "%lu.%06lu #%lu " fmt, \
             (unsigned long)_dts.tv_sec, \
             (unsigned long)(_dts.tv_nsec / 1000UL), _dseq, \
             ##__VA_ARGS__); \
} } while (0)

/* ---------------- GUIDs used by the game ---------------- */

static const unsigned char clsid_ds8[16] = {
    0x3f,0xcc,0x01,0x39,0xb5,0x84,0xa4,0x4f,
    0xba,0x35,0xaa,0x81,0x72,0xb8,0xa0,0x9b
};
static const unsigned char clsid_ds1[16] = {
    0x46,0xd9,0xd4,0x47,0xe8,0x62,0xcf,0x11,
    0x93,0xbc,0x44,0x45,0x53,0x54,0x00,0x00
};
static const unsigned char clsid_eax_a[16] = {
    0x81,0x3b,0xf5,0x4f,0xe0,0x1c,0xd3,0x11,
    0xaa,0xb8,0x00,0xa0,0xc9,0x59,0x49,0xd5
};
static const unsigned char clsid_eax_b[16] = {
    0x24,0x2c,0xfa,0x92,0x3c,0x25,0xd2,0x11,
    0x90,0xfb,0x00,0x60,0x08,0xa1,0xf4,0x41
};
static const unsigned char iid_ds8[16] = {
    0x93,0x7e,0x0a,0xc5,0x95,0xf3,0x34,0x48,
    0x9e,0xf6,0x7f,0xa9,0x9d,0xe5,0x09,0x66
};
static const unsigned char iid_ds1[16] = {
    0x83,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,
    0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60
};
static const unsigned char iid_3dbuf[16] = {
    0x86,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,
    0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60
};
static const unsigned char iid_listener[16] = {
    0x84,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,
    0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60
};
static const unsigned char iid_eax[16] = {
    0x21,0x72,0xe0,0x9a,0xc4,0x8a,0xd3,0x11,
    0xb6,0xaa,0x00,0x60,0x08,0x79,0xf3,0xee
};
static const unsigned char iid_iunknown[16] = {
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46
};
/* IID_IKsPropertySet {31efac30-515c-11d0-a9aa-00aa0061be93}.  Razor uses it
 * to probe EAX on every secondary buffer; Wine exposes it on DirectSound
 * buffers, and the game refuses the device when QueryInterface fails. */
static const unsigned char iid_ks[16] = {
    0x30,0xac,0xef,0x31,0x5c,0x51,0xd0,0x11,
    0xa9,0xaa,0x00,0xaa,0x00,0x61,0xbe,0x93
};

static int guid_is(const void *g, const unsigned char *want)
{
    return g && !memcmp(g, want, 16);
}

/* ---------------- exact-arity no-op stubs ---------------- */

static LONG WINAPI stub0(void *me)
{ (void)me; return 0; }
static LONG WINAPI stub1(void *me, LONG a1)
{ (void)me; (void)a1; return 0; }
static LONG WINAPI stub2(void *me, LONG a1, LONG a2)
{ (void)me; (void)a1; (void)a2; return 0; }
static LONG WINAPI stub3(void *me, LONG a1, LONG a2, LONG a3)
{ (void)me; (void)a1; (void)a2; (void)a3; return 0; }
static LONG WINAPI stub4(void *me, LONG a1, LONG a2, LONG a3, LONG a4)
{ (void)me; (void)a1; (void)a2; (void)a3; (void)a4; return 0; }
static LONG WINAPI stub6(void *me, LONG a1, LONG a2, LONG a3, LONG a4,
                         LONG a5, LONG a6)
{
    (void)me; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return 0;
}
/* Instrument the 3D/listener setters.  Until we know which ones Razor actually
 * calls, treating them all as silent no-ops hides the one piece of state that
 * Windows DirectSound uses to turn these raw noise buffers into real effects.
 * Every setter's final argument is dwApply (a DWORD), not a float. */
#define TRACE_OWNER(me) (((ds_obj *)(me)) && ((ds_obj *)(me))->owner)
#define TRACE_PTR(me) (TRACE_OWNER(me) ? ((ds_obj *)(me))->owner : NULL)
#define TRACE_F2(f, bits) do { float _tf; memcpy(&_tf, &(bits), 4); f = _tf; } while (0)

#define TRACE_VAL_APPLY_FN(fname, label)                                      \
static LONG WINAPI fname(void *me, LONG val, LONG apply)                       \
{                                                                              \
    float f; TRACE_F2(f, val);                                                 \
    DSLOG("%s(%p owner=%p, %#x/%g, apply=%u)", label, me, TRACE_PTR(me),        \
          (unsigned)val, f, (unsigned)apply);                                  \
    return 0;                                                                  \
}
#define TRACE_DW_APPLY_FN(fname, label)                                       \
static LONG WINAPI fname(void *me, LONG val, LONG apply)                       \
{                                                                              \
    DSLOG("%s(%p owner=%p, %#x, apply=%u)", label, me, TRACE_PTR(me),           \
          (unsigned)val, (unsigned)apply);                                     \
    return 0;                                                                  \
}
#define TRACE_VEC_APPLY_FN(fname, label)                                      \
static LONG WINAPI fname(void *me, LONG x, LONG y, LONG z, LONG apply)         \
{                                                                              \
    float fx, fy, fz; TRACE_F2(fx, x); TRACE_F2(fy, y); TRACE_F2(fz, z);       \
    DSLOG("%s(%p owner=%p, (%g,%g,%g) raw=%#x,%#x,%#x, apply=%u)", label, me,   \
          TRACE_PTR(me), fx, fy, fz, (unsigned)x, (unsigned)y, (unsigned)z,     \
          (unsigned)apply);                                                    \
    return 0;                                                                  \
}
#define TRACE_ORIENT_FN(fname, label)                                         \
static LONG WINAPI fname(void *me, LONG a1, LONG a2, LONG a3, LONG a4,         \
                         LONG a5, LONG a6, LONG apply)                         \
{                                                                              \
    float f[6];                                                                \
    TRACE_F2(f[0], a1); TRACE_F2(f[1], a2); TRACE_F2(f[2], a3);                 \
    TRACE_F2(f[3], a4); TRACE_F2(f[4], a5); TRACE_F2(f[5], a6);                 \
    DSLOG("%s(%p owner=%p, (%g,%g,%g)-(%g,%g,%g) raw=%#x,%#x,%#x,%#x,%#x,%#x,"  \
          " apply=%u)", label, me, TRACE_PTR(me),                              \
          f[0], f[1], f[2], f[3], f[4], f[5],                                   \
          (unsigned)a1, (unsigned)a2, (unsigned)a3,                            \
          (unsigned)a4, (unsigned)a5, (unsigned)a6, (unsigned)apply);          \
    return 0;                                                                  \
}

/* Razor expects the DirectX 5 IDirectSound3DBuffer layout, where slot 12 is
 * SetAllParameters(ptr, apply).  Its DS3DBUFFER is:
 *   dwSize, position[3], velocity[3], inside/outside cone, cone[3],
 *   coneOutsideVolume, minDistance, maxDistance, mode. */
static LONG WINAPI tr_buf_set_all(void *me, LONG ptr, LONG apply)
{
    ds_obj *owner = TRACE_PTR(me);
    if (ptr && owner) {
        const unsigned char *d = (const unsigned char *)(uintptr_t)ptr;
        DWORD size = 0, mode = 0;
        float f[14] = { 0 };
        memcpy(&size, d, 4);
        if (size < 28 || size > 256) return 0;
        for (int i = 0; i < 14; i++) memcpy(&f[i], d + 4 + i * 4, 4);
        memcpy(&mode, d + 60, 4);
        for (int i = 0; i < 3; i++) {
            owner->d3d_pos[i] = f[i];
            owner->d3d_vel[i] = f[3 + i];
        }
        owner->d3d_min = size >= 64 ? f[12] : 1.0f;
        owner->d3d_max = size >= 64 ? f[13] : 0.0f;
        owner->d3d_mode = size >= 64 ? mode : 0u;
        owner->d3d_valid = size >= 28;
        DSLOG("3D.SetAllParameters(%p owner=%p size=%u) pos=(%g,%g,%g)"
              " vel=(%g,%g,%g) cone=(%g,%g,%g) in=%g out=%g coneVol=%g"
              " min=%g max=%g mode=%u apply=%u",
              me, owner, (unsigned)size,
              f[0], f[1], f[2], f[3], f[4], f[5],
              f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13],
              (unsigned)mode, (unsigned)apply);
    }
    return 0;
}

/* DS3DLISTENER: dwSize, position[3], velocity[3], front[3], top[3],
 * distance factor, rolloff factor, doppler factor. */
static LONG WINAPI tr_lsn_set_all(void *me, LONG ptr, LONG apply)
{
    DSLOG("Listener.SetAllParameters(%p owner=%p, struct=%p, apply=%u)",
          me, TRACE_PTR(me), (void *)(uintptr_t)ptr, (unsigned)apply);
    if (ptr) {
        const unsigned char *d = (const unsigned char *)(uintptr_t)ptr;
        DWORD size;
        float f[14];
        for (int i = 0; i < 14; i++) memcpy(&f[i], d + 4 + i * 4, 4);
        memcpy(&size, d, 4);
        for (int i = 0; i < 3; i++) {
            lsn_pos[i] = f[i];
            lsn_front[i] = f[6 + i];
            lsn_top[i] = f[9 + i];
        }
        DSLOG("Listener.SetAllParameters.data size=%u pos=(%g,%g,%g)"
              " vel=(%g,%g,%g) front=(%g,%g,%g) top=(%g,%g,%g)"
              " dist=%g roll=%g dop=%g",
              (unsigned)size, f[0], f[1], f[2], f[3], f[4], f[5],
              f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13]);
    }
    return 0;
}

TRACE_VAL_APPLY_FN(tr_buf_dist,    "3D.SetDistanceFactor")
TRACE_VAL_APPLY_FN(tr_buf_max,     "3D.SetMaxDistance")
TRACE_DW_APPLY_FN(tr_buf_mode,     "3D.SetMode")
TRACE_VAL_APPLY_FN(tr_buf_roll,    "3D.SetRolloffFactor")
TRACE_VAL_APPLY_FN(tr_lsn_dist,    "Listener.SetDistanceFactor")
TRACE_VAL_APPLY_FN(tr_lsn_roll,    "Listener.SetRolloffFactor")
TRACE_VAL_APPLY_FN(tr_lsn_dop,     "Listener.SetDopplerFactor")
TRACE_VEC_APPLY_FN(tr_buf_pos,     "3D.SetPosition")
TRACE_VEC_APPLY_FN(tr_buf_vel,     "3D.SetVelocity")
TRACE_VEC_APPLY_FN(tr_lsn_vel,     "Listener.SetVelocity")
TRACE_ORIENT_FN(tr_buf_orient,     "3D.SetOrientation")

/* The listener setters carry the numbers the mixer needs for 3D placement. */
static LONG WINAPI tr_lsn_pos(void *me, LONG x, LONG y, LONG z, LONG apply)
{
    float fx, fy, fz;
    TRACE_F2(fx, x); TRACE_F2(fy, y); TRACE_F2(fz, z);
    lsn_pos[0] = fx; lsn_pos[1] = fy; lsn_pos[2] = fz;
    DSLOG("Listener.SetPosition(%p owner=%p, (%g,%g,%g) raw=%#x,%#x,%#x, apply=%u)",
          me, TRACE_PTR(me), fx, fy, fz, (unsigned)x, (unsigned)y, (unsigned)z,
          (unsigned)apply);
    return 0;
}
static LONG WINAPI tr_lsn_orient(void *me, LONG a1, LONG a2, LONG a3,
                                 LONG a4, LONG a5, LONG a6, LONG apply)
{
    float f[6];
    TRACE_F2(f[0], a1); TRACE_F2(f[1], a2); TRACE_F2(f[2], a3);
    TRACE_F2(f[3], a4); TRACE_F2(f[4], a5); TRACE_F2(f[5], a6);
    for (int i = 0; i < 3; i++) {
        lsn_front[i] = f[i];
        lsn_top[i] = f[3 + i];
    }
    DSLOG("Listener.SetOrientation(%p owner=%p, (%g,%g,%g)-(%g,%g,%g)"
          " raw=%#x,%#x,%#x,%#x,%#x,%#x, apply=%u)",
          me, TRACE_PTR(me), f[0], f[1], f[2], f[3], f[4], f[5],
          (unsigned)a1, (unsigned)a2, (unsigned)a3,
          (unsigned)a4, (unsigned)a5, (unsigned)a6, (unsigned)apply);
    return 0;
}

/* ---------------- audio mixing ---------------- */

static int16_t read_sample(const ds_obj *b, uint32_t byte_pos)
{
    if (!b->data || byte_pos + 1 >= b->size) return 0;
    int bits = b->fmt.bits;
    if (bits == 0) bits = (b->fmt.block_align == b->fmt.channels) ? 8 : 16;
    if (bits == 8)
        return (int16_t)(((int)b->data[byte_pos] - 128) << 8);
    int v = (int16_t)(b->data[byte_pos] | (b->data[byte_pos + 1] << 8));
    return (int16_t)v;
}

/* Band-limited resampling.  Plain linear interpolation of 22050 Hz noise
 * effects still leaves strong images around 11-22 kHz, which is heard as a
 * loud high-pitched interference layer.  A short Lanczos kernel low-passes
 * those images while keeping in-band audio intact. */
#define RES_TAPS 4
#define PI 3.14159265358979323846

static double sinc_k(double x)
{
    if (fabs(x) < 1e-9) return 1.0;
    return sin(x * PI) / (x * PI);
}

static int16_t frame_chan(const ds_obj *b, int32_t frame, uint32_t step,
                          uint32_t chan_off, uint32_t frames)
{
    if (!frames) return 0;
    if (b->looping) {
        frame %= (int32_t)frames;
        if (frame < 0) frame += (int32_t)frames;
    } else {
        if (frame < 0) frame = 0;
        else if (frame >= (int32_t)frames) frame = (int32_t)frames - 1;
    }
    return read_sample(b, (uint32_t)frame * step + chan_off);
}

static int16_t resample_chan(const ds_obj *b, uint32_t pos, uint32_t step,
                             uint32_t chan_off, uint32_t frac, uint32_t frames,
                             double cutoff)
{
    if (!frames || !step) return 0;
    double center = (double)(pos / step) + (double)frac / 65536.0;
    int base = (int)floor(center);
    double acc = 0.0, wsum = 0.0;
    for (int k = -RES_TAPS + 1; k <= RES_TAPS; k++) {
        int f = base + k;
        double d = center - (double)f;
        double t = 2.0 * cutoff * d;
        double w = sinc_k(t) * sinc_k(t / (double)RES_TAPS);
        acc += (double)frame_chan(b, f, step, chan_off, frames) * w;
        wsum += w;
    }
    double v = fabs(wsum) > 1e-9 ? acc / wsum
               : (double)frame_chan(b, base, step, chan_off, frames);
    if (v > 32767.0) v = 32767.0;
    else if (v < -32768.0) v = -32768.0;
    return (int16_t)(int)v;
}

/* Linear master trim.  A smooth tanh limiter adds its own high-frequency
 * distortion on loud noise effects, so keep the sum linear and only clamp at
 * the actual s16 limit. */
static int16_t output_sample(double x)
{
    double y = x * 0.8;
    if (y > 32767.0) y = 32767.0;
    else if (y < -32768.0) y = -32768.0;
    return (int16_t)(int)y;
}

static void mix_audio(void *userdata, Uint8 *stream, int len)
{
    ds_obj *dev = userdata;
    int16_t *out = (int16_t *)stream;
    int frames = len / 4;
    static int logged_playing = 0;
    static int dump = -1;
    static FILE *dumpf;
    if (!dev || !out) return;

    if (dump < 0) {
        dump = getenv("RAZOR_SHIM_DSOUND_DUMP") != NULL;
        if (dump) dumpf = fopen("/tmp/razor-ds-out.raw", "wb");
    }
    if (dump && dumpf) fwrite(stream, 1, len, dumpf);

    pthread_mutex_lock(&dev->lock);
    for (int f = 0; f < frames; f++) {
        double l = 0.0, r = 0.0;
        for (ds_obj *b = dev->buffers; b; b = b->next) {
            if (b->primary || !b->playing || !b->data || b->size < 2) continue;
            if (b->fmt.tag != 1 && b->fmt.tag != 0) {
                static int logged_bad = 0;
                if (!logged_bad++) DSLOG("skip non-PCM buffer tag=%u bits=%u ch=%u rate=%u", b->fmt.tag, b->fmt.bits, b->fmt.channels, b->fmt.rate);
                continue;
            }
            int bits = b->fmt.bits;
            if (bits == 0) bits = (b->fmt.block_align <= b->fmt.channels) ? 8 : 16;
            uint32_t bytes = (bits == 8) ? 1u : 2u;
            uint32_t channels = b->fmt.channels ? b->fmt.channels : 1;
            uint32_t step = b->fmt.block_align ? b->fmt.block_align : channels * bytes;
            if (!step) step = channels * bytes;
            if (!step) step = 2;
            uint32_t aligned_size = b->size - (b->size % step);
            if (!aligned_size) aligned_size = b->size;
            uint32_t freq = b->frequency ? b->frequency : (b->fmt.rate ? b->fmt.rate : 44100);
            if (!logged_playing) {
                logged_playing = 1;
                DSLOG("mix_audio: playing buffer size=%u rate=%u freq=%u ch=%u bits=%u pos=%u sample=%d",
                      b->size, b->fmt.rate, freq, b->fmt.channels, b->fmt.bits,
                      b->play_pos, read_sample(b, b->play_pos));
            }
            uint32_t pos = b->play_pos;
            if (pos >= aligned_size) {
                if (b->looping) pos %= aligned_size;
                else { b->playing = 0; b->play_pos = b->size; continue; }
            }
            uint32_t frac = b->play_frac & 0xffffu;
            uint32_t src_frames = aligned_size / step;
            /* The 22050 Hz bullet/footstep SFX in Razor are full-scale white
             * noise.  Even after image rejection, their 4-8 kHz energy still
             * dominates the mix and is heard as a continuous "chhhh/radio"
             * layer over those effects.  Roll them off gently while leaving
             * 44100 Hz music/speech and the quiet 11025 Hz assets untouched.
             * Restore the accepted 0.35 setting; 0.24 was too dark. */
            double cutoff = 0.475;
            if (b->fmt.rate && b->fmt.rate <= 11025)
                cutoff = 0.45;
            else if (b->fmt.rate && b->fmt.rate <= 22050)
                cutoff = 0.35;
            else if (b->fmt.rate && freq < b->fmt.rate)
                cutoff *= (double)freq / (double)b->fmt.rate;
            int mono = channels == 1;
            int16_t s = resample_chan(b, pos, step, 0, frac, src_frames, cutoff);
            int16_t s2 = mono ? s : resample_chan(b, pos, step, bytes, frac,
                                                 src_frames, cutoff);

            /* DirectSound volumes are hundredths of a decibel.  Treating them
             * as linear attenuation made quiet SFX tens of times too loud;
             * the summed buffers then clipped into high-pitched static. */
            double g = b->gain * b->noise_atten;

            /* Apply the 3D state the game sends to slot 12 of the buffer's
             * IDirectSound3DBuffer.  Windows attenuates and pans these noise
             * effects; ignoring the state left every footstep and bullet at
             * full center volume, which is heard as a loud "chhhh/radio"
             * layer.  The game already folds config gain into SetVolume, so
             * this is only the distance/spatial part DirectSound adds. */
            double pan3d = 0.0;
            if (b->d3d_valid && !(b->d3d_mode & 2)) {
                double sx = b->d3d_pos[0] - lsn_pos[0];
                double sy = b->d3d_pos[1] - lsn_pos[1];
                double sz = b->d3d_pos[2] - lsn_pos[2];
                double dist = sqrt(sx * sx + sy * sy + sz * sz);
                double min_d = b->d3d_min > 0.0f ? b->d3d_min : 1.0;
                double max_d = b->d3d_max;
                if (dist > min_d && max_d > min_d) {
                    double att = min_d / (min_d + (dist - min_d));
                    if (att < 0.0) att = 0.0;
                    else if (att > 1.0) att = 1.0;
                    g *= att;
                }
                if (dist > 1e-6) {
                    /* right = front x top */
                    double rx = (double)lsn_front[1] * lsn_top[2] -
                                (double)lsn_front[2] * lsn_top[1];
                    double ry = (double)lsn_front[2] * lsn_top[0] -
                                (double)lsn_front[0] * lsn_top[2];
                    double rz = (double)lsn_front[0] * lsn_top[1] -
                                (double)lsn_front[1] * lsn_top[0];
                    double rlen = sqrt(rx * rx + ry * ry + rz * rz);
                    if (rlen > 1e-6) {
                        pan3d = (sx * rx + sy * ry + sz * rz) / (dist * rlen);
                        if (pan3d < -1.0) pan3d = -1.0;
                        else if (pan3d > 1.0) pan3d = 1.0;
                    }
                }
            }

            int pan = b->pan;
            if (pan < -10000) pan = -10000;
            if (pan > 10000) pan = 10000;
            double lv = g, rv = g;
            if (pan < 0) rv = g * (10000.0 + pan) / 10000.0;
            else if (pan > 0) lv = g * (10000.0 - pan) / 10000.0;
            lv *= sqrt(0.5 * (1.0 - pan3d));
            rv *= sqrt(0.5 * (1.0 + pan3d));

            l += (double)s * lv;
            r += (double)s2 * rv;

            /* Advance by freq/44100 buffer frames (16.16 fixed point).  Keep
             * the fractional phase across loop wraps so interpolation stays
             * continuous instead of clicking at the seam. */
            uint32_t inc = (uint32_t)((uint64_t)freq * 65536u / 44100u);
            if (inc == 0) inc = 1;
            uint32_t phase = b->play_frac + inc;
            b->play_frac = phase & 0xffffu;
            uint32_t adv = phase >> 16;
            if (adv > 0) {
                pos += adv * step;
                if (pos >= aligned_size) {
                    if (b->looping) pos %= aligned_size;
                    else { b->playing = 0; pos = b->size; }
                }
            }
            b->play_pos = pos;
        }
        out[f * 2] = output_sample(l);
        out[f * 2 + 1] = output_sample(r);
    }
    pthread_mutex_unlock(&dev->lock);
}

/* ---------------- COM helpers ---------------- */

static void *ds_vtable[];
static void *dsbuf_vtable[];
static void *ds_listener_vtable[];
static void *ds_3dbuf_vtable[];
static void *ds_ks_vtable[];

static void ds_destroy(ds_obj *me);

static ds_obj *ds_make_aux(ds_obj *owner, ds_kind kind, void **vtbl)
{
    ds_obj *o = calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->vtbl = vtbl;
    /* ds_query() below performs the one QueryInterface AddRef.  Keep the
     * owning buffer alive for as long as this interface exists. */
    o->ref = 0;
    o->kind = kind;
    o->owner = owner;
    if (owner) owner->ref++;
    return o;
}

static LONG WINAPI ds_query(ds_obj *me, void *iid, void **out)
{
    SHIM_ENTER();
    ds_obj *r = NULL;
    if (out) *out = NULL;
    if (guid_is(iid, iid_iunknown)) {
        r = me;
    } else if (me->kind == DSK_DEV) {
        if (guid_is(iid, iid_ds8) || guid_is(iid, iid_ds1) ||
            guid_is(iid, iid_eax)) r = me;
    } else if (me->kind == DSK_BUF) {
        if (guid_is(iid, iid_listener))
            r = ds_make_aux(me, DSK_LISTENER, ds_listener_vtable);
        else if (guid_is(iid, iid_3dbuf))
            r = ds_make_aux(me, DSK_3DBUF, ds_3dbuf_vtable);
        else if (guid_is(iid, iid_ks))
            r = ds_make_aux(me, DSK_KS, ds_ks_vtable);
        else if (guid_is(iid, iid_ds8) || guid_is(iid, iid_ds1)) r = me;
    } else if ((me->kind == DSK_LISTENER && guid_is(iid, iid_listener)) ||
               (me->kind == DSK_3DBUF && guid_is(iid, iid_3dbuf)) ||
               (me->kind == DSK_KS && guid_is(iid, iid_ks))) {
        r = me;
    }
    if (r) {
        r->ref++;
        if (out) *out = r;
        DSLOG("QueryInterface(%p,%p) -> %p", me, iid, r);
        SHIM_LEAVE();
        return 0;
    }
    DSLOG("QueryInterface(%p,%p) -> E_NOINTERFACE", me, iid);
    SHIM_LEAVE();
    return (LONG)0x80004002L;
}

static DWORD WINAPI ds_addref(ds_obj *me)
{
    SHIM_ENTER();
    DWORD r = ++me->ref;
    DSLOG("AddRef(%p) -> %u", me, r);
    SHIM_LEAVE(); return r;
}

static DWORD WINAPI ds_release(ds_obj *me)
{
    SHIM_ENTER();
    int r = --me->ref;
    DSLOG("Release(%p) kind=%d -> %d", me, (int)me->kind, r);
    if (r <= 0) ds_destroy(me);
    SHIM_LEAVE(); return r < 0 ? 0 : (DWORD)r;
}

/* COM destruction matters for audio: a secondary buffer that the game has
 * released must stop immediately.  If it stays in dev->buffers with playing=1
 * it keeps mixing its sample forever, which piles up ghost copies of every
 * short noise effect. */
static void ds_destroy(ds_obj *me)
{
    if (!me) return;
    DSLOG("Destroy(%p) kind=%d playing=%d", me, (int)me->kind, me->playing);
    if (me->kind == DSK_BUF) {
        me->playing = 0;
        if (me->owner) {
            ds_obj *dev = me->owner;
            pthread_mutex_lock(&dev->lock);
            ds_obj **pp = &dev->buffers;
            while (*pp && *pp != me) pp = &(*pp)->next;
            if (*pp == me) *pp = me->next;
            pthread_mutex_unlock(&dev->lock);
        }
        free(me->data);
        me->data = NULL;
    } else if (me->owner) {
        /* Auxiliary interfaces hold one reference on their owner. */
        if (--me->owner->ref <= 0) ds_destroy(me->owner);
    }

    if (me->kind == DSK_DEV) {
        if (me->audio) {
            SDL_CloseAudioDevice(me->audio);
            me->audio = 0;
        }
        /* No COM references remain; any leftovers are pure leaks from the
         * game and must not keep making noise. */
        ds_obj *b = me->buffers;
        while (b) {
            ds_obj *next = b->next;
            b->playing = 0;
            free(b->data);
            free(b);
            b = next;
        }
        me->buffers = NULL;
        pthread_mutex_destroy(&me->lock);
    }
    free(me);
}

/* ---------------- IDirectSound8 ---------------- */

static LONG WINAPI ds_create_buffer(ds_obj *me, void *desc, void **out, void *outer);

static LONG WINAPI ds_get_caps(ds_obj *me, void *caps)
{
    SHIM_ENTER();
    DSLOG("GetCaps(%p)", me);
    if (caps) {
        DWORD *d = caps;
        memset(d, 0, 96);
        d[0] = 96;
        /* Wine reports 0x00000f5f: primary/secondary mono+stereo, 8+16 bit,
         * continuous rate and certified.  Razor branches on these bits when
         * choosing the secondary buffer format during the EAX probe. */
        d[1] = 0x00000F5F;
        d[2] = 1000; d[3] = 100000;
        d[4] = 1;
        for (int i = 5; i <= 16; i++) d[i] = 16;
        d[17] = 16 * 1024 * 1024;
        d[18] = 16 * 1024 * 1024;
        d[19] = 16 * 1024 * 1024;
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI ds_duplicate_buffer(ds_obj *me, void *src, void **out)
{
    SHIM_ENTER();
    (void)me; (void)src;
    DSLOG("DuplicateSoundBuffer");
    if (out) *out = NULL;
    SHIM_LEAVE(); return 0x80004001L;
}
static LONG WINAPI ds_set_coop(ds_obj *me, void *hwnd, DWORD level)
{
    SHIM_ENTER();
    DSLOG("SetCooperativeLevel(%p,%#x)", me, level);
    (void)hwnd;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI ds_get_speaker(ds_obj *me, DWORD *out)
{
    SHIM_ENTER();
    DSLOG("GetSpeakerConfig(%p)", me);
    if (out) *out = 0;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI ds_set_speaker(ds_obj *me, DWORD config)
{
    SHIM_ENTER(); DSLOG("SetSpeakerConfig(%#x)", config); (void)me; SHIM_LEAVE(); return 0;
}
static LONG WINAPI ds_initialize(ds_obj *me, void *guid)
{
    SHIM_ENTER(); DSLOG("Initialize(%p,%p)", me, guid); SHIM_LEAVE(); return 0;
}
static LONG WINAPI ds_verify(ds_obj *me, DWORD *out)
{
    SHIM_ENTER();
    DSLOG("VerifyCertification(%p)", me);
    if (out) *out = 1;
    SHIM_LEAVE(); return 0;
}

static void *ds_vtable[] = {
    (void *)ds_query,
    (void *)ds_addref,
    (void *)ds_release,
    (void *)ds_create_buffer,
    (void *)ds_get_caps,
    (void *)ds_duplicate_buffer,
    (void *)ds_set_coop,
    (void *)ds_release,             /* Compact: no-op slot */
    (void *)ds_get_speaker,
    (void *)ds_set_speaker,
    (void *)ds_initialize,
    (void *)ds_verify,
    /* The EAX probe calls slot 15 (offset 0x3c) with three arguments. */
    (void *)stub0, (void *)stub1, (void *)stub2, (void *)stub3,
};

/* ---------------- IDirectSoundBuffer ----------------
 *
 * IDirectSoundBuffer vtable order (DirectX 8):
 *   GetCaps, GetCurrentPosition, GetFormat, GetVolume, GetPan, GetFrequency,
 *   GetStatus, Initialize, Lock, Play, SetCurrentPosition, SetFormat,
 *   SetVolume, SetPan, SetFrequency, Stop, Unlock, Reset.
 */

static LONG WINAPI buf_get_caps(ds_obj *me, void *caps)
{
    SHIM_ENTER();
    DSLOG("Buffer.GetCaps(%p)", me);
    if (caps) memset(caps, 0, 64);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_pos(ds_obj *me, DWORD *play, DWORD *write)
{
    SHIM_ENTER();
    if (play) *play = me->play_pos;
    if (write) *write = me->write_pos;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_format(ds_obj *me, void *fmt, DWORD size, DWORD *written)
{
    SHIM_ENTER();
    DSLOG("Buffer.GetFormat(%p,size=%u)", me, size);
    if (fmt && size >= sizeof(wfx)) memcpy(fmt, &me->fmt, sizeof(wfx));
    if (written) *written = sizeof(wfx);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_volume(ds_obj *me, int *out)
{
    SHIM_ENTER(); if (out) *out = me->volume; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_pan(ds_obj *me, int *out)
{
    SHIM_ENTER(); if (out) *out = me->pan; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_freq(ds_obj *me, DWORD *out)
{
    SHIM_ENTER(); if (out) *out = me->frequency; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_get_status(ds_obj *me, DWORD *out)
{
    SHIM_ENTER();
    DWORD s = 0;
    if (me->playing) s |= 1;
    if (me->looping) s |= 4;
    if (out) *out = s;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_initialize(ds_obj *me, void *desc, void *wave)
{
    SHIM_ENTER(); (void)me; (void)desc; (void)wave; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_lock(ds_obj *me, DWORD offset, DWORD bytes,
                            void **p1, DWORD *b1, void **p2, DWORD *b2, DWORD flags)
{
    SHIM_ENTER();
    if (flags & 0x2) offset = me->write_pos; /* DSBLOCK_FROMWRITECURSOR */
    if (flags & 0x1) { offset = 0; bytes = me->size; } /* DSBLOCK_ENTIREBUFFER */
    DWORD n = bytes ? bytes : (me->size > offset ? me->size - offset : 0);
    DSLOG("Buffer.Lock(off=%u,bytes=%u,flags=%#x)", offset, n, flags);
    if (!me->data) { SHIM_LEAVE(); return 0x8007000EL; }
    /* Support wraparound: return two regions if needed. */
    if (offset >= me->size) offset %= me->size;
    uint32_t first = me->size - offset;
    if (first > n) first = n;
    uint32_t second = n - first;
    if (p1) *p1 = me->data + offset;
    if (b1) *b1 = first;
    if (p2) *p2 = second ? me->data : NULL;
    if (b2) *b2 = second;
    me->write_pos = (offset + n) % (me->size ? me->size : 1);
    SHIM_LEAVE(); return 0;
}
/* Razor's bullet/footstep assets are full-scale 22050 Hz white noise.  The
 * game sometimes sets their DirectSound volume near 0 dB, which makes dozens
 * of overlapping hits much louder than every other effect and pushes the
 * s16 mixer into clipping.  Detect those buffers from their samples and trim
 * only them; speech/music/explosions keep their original gain. */
static void ds_detect_noise(ds_obj *b)
{
    b->noise_atten = 1.0;
    if (!b->data || b->size < 512 || !b->fmt.rate || b->fmt.rate > 22050)
        return;
    uint32_t step = b->fmt.block_align ? b->fmt.block_align
                                      : (b->fmt.channels ? b->fmt.channels * 2u : 2u);
    if (!step) return;
    uint32_t frames = b->size / step;
    if (!frames) return;
    uint32_t stride = frames > 4096 ? frames / 4096 : 1;
    double sum = 0.0;
    uint32_t n = 0, cross = 0;
    int prev = 0;
    for (uint32_t f = 0; f < frames; f += stride) {
        int v = (int)read_sample(b, f * step);
        sum += (double)v * v;
        if (n && ((v >= 0) != (prev >= 0))) cross++;
        prev = v;
        n++;
    }
    if (!n) return;
    double rms = sqrt(sum / n);
    double zcr = n > 1 ? (double)cross / (double)(n - 1) : 0.0;
    if (rms > 12000.0 && zcr > 0.35) {
        b->noise_atten = 0.5;
        DSLOG("white-noise buffer %p rms=%.0f zcr=%.3f atten=%.2f",
              b, rms, zcr, b->noise_atten);
    }
}

static LONG WINAPI buf_play(ds_obj *me, DWORD reserved, DWORD priority, DWORD flags)
{
    SHIM_ENTER();
    ds_detect_noise(me);
    int16_t s0 = me->data ? read_sample(me, 0) : 0;
    int16_t s1 = me->data && me->size > 4 ? read_sample(me, 2) : 0;
    DSLOG("Buffer.Play(%p,%u,%u,flags=%#x) tag=%u ch=%u rate=%u freq=%u bits=%u size=%u s0=%d s1=%d", me, reserved, priority, flags,
          me->fmt.tag, me->fmt.channels, me->fmt.rate, me->frequency, me->fmt.bits, me->size, (int)s0, (int)s1);
    (void)reserved; (void)priority;
    if (getenv("RAZOR_SHIM_DSOUND_DUMP") && me->data && me->size && !me->dumped) {
        static int src_id;
        char path[64];
        me->dumped = 1;
        snprintf(path, sizeof(path), "/tmp/razor-ds-src-%d.raw", src_id);
        FILE *f = fopen(path, "wb");
        if (f) { fwrite(me->data, 1, me->size, f); fclose(f); }
        DSLOG("SRCDUMP id=%d file=%s buffer=%p tag=%u ch=%u rate=%u bits=%u align=%u size=%u",
              src_id, path, me, me->fmt.tag, me->fmt.channels, me->fmt.rate,
              me->fmt.bits, me->fmt.block_align, me->size);
        src_id++;
    }
    if (!(flags & 1) && me->play_pos >= me->size) { me->play_pos = 0; me->play_frac = 0; }
    me->looping = (flags & 1) != 0;
    me->playing = 1;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_set_pos(ds_obj *me, DWORD pos)
{
    SHIM_ENTER(); DSLOG("Buffer.SetCurrentPosition(%p,%u)", me, pos); me->play_pos = pos; me->play_frac = 0; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_set_format(ds_obj *me, void *fmt)
{
    SHIM_ENTER();
    if (fmt) {
        memcpy(&me->fmt, fmt, sizeof(wfx));
        DSLOG("Buffer.SetFormat tag=%u ch=%u rate=%u bits=%u align=%u", me->fmt.tag, me->fmt.channels, me->fmt.rate, me->fmt.bits, me->fmt.block_align);
    } else {
        DSLOG("Buffer.SetFormat(NULL)");
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_set_volume(ds_obj *me, LONG vol)
{
    SHIM_ENTER();
    DSLOG("Buffer.SetVolume(%p,%d)", me, (int)vol);
    if (vol > 0) vol = 0;
    else if (vol < -10000) vol = -10000;
    me->volume = vol;
    me->gain = (vol == -10000) ? 0.0 : pow(10.0, (double)vol / 2000.0);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_set_pan(ds_obj *me, LONG pan)
{
    SHIM_ENTER(); DSLOG("Buffer.SetPan(%p,%d)", me, (int)pan); me->pan = pan; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_set_freq(ds_obj *me, DWORD freq)
{
    SHIM_ENTER(); DSLOG("Buffer.SetFrequency(%p,%u)", me, freq); me->frequency = freq; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_stop(ds_obj *me)
{
    SHIM_ENTER(); DSLOG("Buffer.Stop(%p)", me); me->playing = 0; me->play_frac = 0; SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_unlock(ds_obj *me, void *p1, DWORD b1, void *p2, DWORD b2)
{
    SHIM_ENTER();
    DSLOG("Buffer.UnLock(%p,%u,%p,%u)", p1, b1, p2, b2);
    (void)me; (void)p1; (void)b1; (void)p2; (void)b2;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI buf_reset(ds_obj *me)
{
    SHIM_ENTER(); me->playing = 0; me->play_pos = 0; me->play_frac = 0; SHIM_LEAVE(); return 0;
}

static void *dsbuf_vtable[] = {
    (void *)ds_query,
    (void *)ds_addref,
    (void *)ds_release,
    (void *)buf_get_caps,
    (void *)buf_get_pos,
    (void *)buf_get_format,
    (void *)buf_get_volume,
    (void *)buf_get_pan,
    (void *)buf_get_freq,
    (void *)buf_get_status,
    (void *)buf_initialize,
    (void *)buf_lock,
    (void *)buf_play,
    (void *)buf_set_pos,
    (void *)buf_set_format,
    (void *)buf_set_volume,
    (void *)buf_set_pan,
    (void *)buf_set_freq,
    (void *)buf_stop,
    (void *)buf_unlock,
    (void *)buf_reset,
};

/* ---------------- IDirectSound3DListener ----------------
 * Slot 14 is SetPosition(x,y,z,apply), which Razor calls right after the
 * buffer QueryInterface.  All other slots are exact-arity no-ops.
 */
static void *ds_listener_vtable[] = {
    (void *)ds_query,
    (void *)ds_addref,
    (void *)ds_release,
    (void *)stub4,  /* GetAllParameters */
    (void *)stub1,  /* GetDistanceFactor */
    (void *)stub1,  /* GetDopplerFactor */
    (void *)stub6,  /* GetOrientation */
    (void *)stub3,  /* GetPosition */
    (void *)stub1,  /* GetRolloffFactor */
    (void *)stub3,  /* GetVelocity */
    (void *)tr_lsn_set_all, /* SetAllParameters */
    (void *)tr_lsn_dist,    /* SetDistanceFactor */
    (void *)tr_lsn_dop,     /* SetDopplerFactor */
    (void *)tr_lsn_orient,  /* SetOrientation */
    (void *)tr_lsn_pos,     /* SetPosition */
    (void *)tr_lsn_roll,    /* SetRolloffFactor */
    (void *)tr_lsn_vel,     /* SetVelocity */
    (void *)stub0,          /* CommitDeferredSettings */
};

/* ---------------- IDirectSound3DBuffer ----------------
 * Razor was built against the DirectX 5 layout: slot 12 (0x30) is
 * SetAllParameters(DS3DBUFFER*, dwApply).  That is the only 3D method it
 * calls, and it is how it supplies min/max distance and source position.
 */
static void *ds_3dbuf_vtable[] = {
    (void *)ds_query,       /* 0  QueryInterface */
    (void *)ds_addref,      /* 1  AddRef */
    (void *)ds_release,     /* 2  Release */
    (void *)stub1,          /* 3  GetAllParameters */
    (void *)stub1,          /* 4  GetPosition */
    (void *)stub1,          /* 5  GetVelocity */
    (void *)stub1,          /* 6  GetConeOrientation */
    (void *)stub2,          /* 7  GetConeAngles */
    (void *)stub1,          /* 8  GetConeOutsideVolume */
    (void *)stub1,          /* 9  GetMinDistance */
    (void *)stub1,          /* 10 GetMaxDistance */
    (void *)stub1,          /* 11 GetMode */
    (void *)tr_buf_set_all, /* 12 SetAllParameters */
    (void *)stub4,          /* 13 SetPosition */
    (void *)stub4,          /* 14 SetVelocity */
    (void *)stub4,          /* 15 SetConeOrientation */
    (void *)stub3,          /* 16 SetConeAngles */
    (void *)stub2,          /* 17 SetConeOutsideVolume */
    (void *)stub2,          /* 18 SetMinDistance */
    (void *)stub2,          /* 19 SetMaxDistance */
    (void *)stub2,          /* 20 SetMode */
    (void *)stub0,          /* 21 CommitDeferredSettings */
};

/* ---------------- IKsPropertySet ----------------
 * DirectSound exposes this on secondary buffers.  Razor uses it for its EAX
 * capability probe; the probe only needs QueryInterface and the calls below
 * to succeed without corrupting the buffer object.
 */
static LONG WINAPI ks_get(void *me, void *pset, DWORD id, void *inst,
                          DWORD cinst, void *data, DWORD cdata, DWORD *ret)
{
    SHIM_ENTER();
    DSLOG("IKsPropertySet.Get(%p owner=%p,set=%p,id=%u,cb=%u)",
          me, TRACE_PTR(me), pset, id, cdata);
    (void)inst; (void)cinst; (void)data;
    if (ret) *ret = 0;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI ks_set(void *me, void *pset, DWORD id, void *inst,
                          DWORD cinst, void *data, DWORD cdata)
{
    SHIM_ENTER();
    DSLOG("IKsPropertySet.Set(%p owner=%p,set=%p,id=%u,cb=%u)",
          me, TRACE_PTR(me), pset, id, cdata);
    (void)inst; (void)cinst; (void)data;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI ks_query_support(void *me, void *pset, DWORD id, DWORD *support)
{
    SHIM_ENTER();
    if (support) *support = 0;
    DSLOG("IKsPropertySet.QuerySupport(%p owner=%p,set=%p,id=%u) -> support=%u",
          me, TRACE_PTR(me), pset, id, support ? (unsigned)*support : 0u);
    SHIM_LEAVE(); return 0;
}

static void *ds_ks_vtable[] = {
    (void *)ds_query,
    (void *)ds_addref,
    (void *)ds_release,
    (void *)ks_get,             /* Get:       this + 7 args */
    (void *)ks_set,             /* Set:       this + 6 args */
    (void *)ks_query_support,   /* QuerySupport: this + 3 args */
};

static LONG WINAPI ds_create_buffer(ds_obj *me, void *desc, void **out, void *outer)
{
    SHIM_ENTER();
    (void)outer;
    uint32_t flags = 0, bytes = 0;
    wfx fmt = {0};
    void *fmtp = NULL;
    if (desc) {
        uint32_t *d = desc;
        flags = d[1];
        bytes = d[2];
        fmtp = (void *)d[4];
        if (fmtp) memcpy(&fmt, fmtp, sizeof(fmt));
    }
    DSLOG("CreateSoundBuffer(flags=%#x,bytes=%u,fmt=%p tag=%u ch=%u rate=%u bits=%u align=%u)",
          flags, bytes, fmtp, fmt.tag, fmt.channels, fmt.rate, fmt.bits, fmt.block_align);

    ds_obj *b = calloc(1, sizeof(*b));
    if (!b) { if (out) *out = NULL; SHIM_LEAVE(); return 0x8007000EL; }
    b->vtbl = dsbuf_vtable;
    b->ref = 1;
    b->kind = DSK_BUF;
    b->owner = me;
    b->primary = (flags & 1) != 0;
    b->flags = flags;
    b->fmt = fmt;
    b->volume = 0;
    b->pan = 0;
    b->gain = 1.0;
    b->noise_atten = 1.0;
    b->frequency = fmt.rate;

    /* A primary buffer is created with dwBufferBytes == 0, but Razor still
     * locks it while configuring 3D sound.  Give every buffer a usable area. */
    b->size = bytes ? bytes : 176400;
    b->data = calloc(1, b->size);

    pthread_mutex_lock(&me->lock);
    b->next = me->buffers;
    me->buffers = b;
    pthread_mutex_unlock(&me->lock);
    if (out) *out = b;
    SHIM_LEAVE(); return 0;
}

/* ---------------- DirectSound creation / enumeration ---------------- */

static LONG WINAPI ds_create8_impl(void *guid, void **out, void *outer)
{
    SHIM_ENTER();
    DSLOG("DirectSoundCreate8(guid=%p,out=%p,outer=%p)", guid, out, outer);
    ds_obj *o = calloc(1, sizeof(*o));
    if (!o) { if (out) *out = NULL; SHIM_LEAVE(); return 0x8007000EL; }
    o->vtbl = ds_vtable;
    o->ref = 1;
    o->kind = DSK_DEV;
    pthread_mutex_init(&o->lock, NULL);

    SDL_AudioSpec want;
    memset(&want, 0, sizeof(want));
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = mix_audio;
    want.userdata = o;
    if (getenv("RAZOR_SHIM_DSOUND_NOAUDIO")) {
        DSLOG("SDL audio disabled by RAZOR_SHIM_DSOUND_NOAUDIO");
    } else {
        o->audio = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
        if (o->audio) {
            DSLOG("SDL_OpenAudioDevice %u opened (44100Hz stereo s16)", o->audio);
            SDL_PauseAudioDevice(o->audio, 0);
        } else DSLOG("SDL_OpenAudioDevice failed: %s", SDL_GetError());
    }

    if (out) *out = o;
    SHIM_LEAVE(); return 0;
}

static LONG WINAPI DirectSoundCreate8(void *guid, void **out, void *outer)
{
    return ds_create8_impl(guid, out, outer);
}
static LONG WINAPI DirectSoundCreate(void *guid, void **out, void *outer)
{
    return ds_create8_impl(guid, out, outer);
}

LONG dsound_co_create_instance(const void *clsid, const void *iid, void **out)
{
    static const unsigned char *const clsids[] = {
        clsid_ds8, clsid_ds1, clsid_eax_a, clsid_eax_b
    };
    static const unsigned char *const iids[] = {
        iid_ds8, iid_ds1, iid_3dbuf, iid_listener, iid_eax, iid_iunknown
    };
    int clsid_ok = 0, iid_ok = 0;
    for (size_t i = 0; i < sizeof(clsids) / sizeof(clsids[0]); i++)
        if (guid_is(clsid, clsids[i])) clsid_ok = 1;
    for (size_t i = 0; i < sizeof(iids) / sizeof(iids[0]); i++)
        if (guid_is(iid, iids[i])) iid_ok = 1;
    if (!clsid_ok || !iid_ok) {
        DSLOG("CoCreateInstance rejected clsid=%p iid=%p", clsid, iid);
        if (out) *out = NULL;
        return (LONG)0x80004002L;
    }
    DSLOG("CoCreateInstance(clsid=%p,iid=%p) -> IDirectSound8", clsid, iid);
    return ds_create8_impl(NULL, out, NULL);
}

typedef BOOL (WINAPI *ds_enum_cb)(void *guid, char *desc, char *driver, void *ctx);

static LONG WINAPI DirectSoundEnumerateA(ds_enum_cb cb, void *ctx)
{
    SHIM_ENTER();
    DSLOG("DirectSoundEnumerateA(cb=%p,ctx=%p)", (void *)cb, ctx);
    if (cb) {
        static const unsigned char guid[16] = {
            0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
            0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46
        }; /* DSDEVID_DefaultPlayback */
        static char primary_desc[] = "Primary Sound Driver";
        static char device_desc[] = "Native DirectSound Driver";
        static char driver[] = "dsound";
        BOOL more;
        GAME_FS_ON();
        more = cb(NULL, primary_desc, driver, ctx);
        DSLOG("DirectSoundEnumerateA primary callback returned %d", more);
        if (more) more = cb((void *)guid, device_desc, driver, ctx);
        DSLOG("DirectSoundEnumerateA device callback returned %d", more);
        GAME_FS_OFF();
        if (!more) { SHIM_LEAVE(); return 0; }
    }
    SHIM_LEAVE(); return 0;
}

static LONG WINAPI DirectSoundEnumerateW(void *cb, void *ctx)
{
    return DirectSoundEnumerateA((ds_enum_cb)cb, ctx);
}

void dsound_init(void)
{
    registry_add_ordinal("DSOUND.dll", 2, (shim_fn_t)DirectSoundEnumerateA);
    registry_add("DSOUND.dll", "DirectSoundCreate", (shim_fn_t)DirectSoundCreate);
    registry_add("DSOUND.dll", "DirectSoundCreate8", (shim_fn_t)DirectSoundCreate8);
    registry_add("DSOUND.dll", "DirectSoundEnumerateA", (shim_fn_t)DirectSoundEnumerateA);
    registry_add("DSOUND.dll", "DirectSoundEnumerateW", (shim_fn_t)DirectSoundEnumerateW);
}
