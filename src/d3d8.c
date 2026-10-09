/*
 * D3D8 shim.  COM vtables have the same layout as the real Direct3D 8
 * objects; unimplemented methods log through the generated stdcall-safe
 * stubs, while the methods the game actually uses are implemented here.
 * Rendering backend: OpenGL through SDL.
 */
#define _GNU_SOURCE
#include "shim.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#include "d3d8_vtable.inc"

typedef struct {
    DWORD type;
    float diffuse[4], specular[4], ambient[4];
    float position[3], direction[3];
    float range, falloff, att0, att1, att2, theta, phi;
} light8;

typedef struct {
    void **vtbl;
    int ref;
    void *d3d;
    SDL_Window *window;
    SDL_GLContext gl;
    int width, height;
    DWORD fvf;
    void *cur_texture[8];
    DWORD render_states[256];
    DWORD stage_state[8][32];
    float world[16], view[16], proj[16]; /* D3D row-major matrices */
    float texmat[8][16];
    light8 lights[8];
    int light_on[8];
    float ambient[4];
    float mat_diffuse[4], mat_ambient[4], mat_specular[4], mat_emissive[4];
    float mat_power;
    int vp_logo;
} dev_obj;

/* Texture and surface objects.  Both expose small COM vtables with the exact
 * stdcall arities of IDirect3DTexture8 / IDirect3DSurface8. */
typedef struct {
    void **vtbl;
    int ref;
    dev_obj *dev;
    GLuint gltex;
    DWORD width, height;
    DWORD format;
    DWORD levels;
    DWORD pitch;
    void *bits;
} tex_obj;

typedef struct {
    void **vtbl;
    int ref;
    tex_obj *tex;
} surf_obj;

static const char *g_com_kind = "d3d8";

static LONG com_generic_stub(int idx, int nargs, ...)
{
    SHIM_ENTER();
    int is_dev = (g_com_kind[1] == 'e');
    const char *const *names = is_dev ? dev8_names : d3d8_names;
    int count = is_dev ? DEV8_VTABLE_SIZE : D3D8_VTABLE_SIZE;
    const char *name = (idx >= 0 && idx < count) ? names[idx] : "unknown";
    LOG("d3d8", "%s method %d (%s)", g_com_kind, idx, name);
    (void)nargs;
    SHIM_LEAVE();
    return 0;
}

/* ---------------- D3D8 object ---------------- */
typedef struct { void **vtbl; int ref; } d3d_obj;

static LONG WINAPI d3d_query_interface(d3d_obj *me, void *iid, void **out)
{
    SHIM_ENTER(); if (out) *out = me; SHIM_LEAVE(); return 0;
}
static DWORD WINAPI d3d_addref(d3d_obj *me) { return ++me->ref; }
static DWORD WINAPI d3d_release(d3d_obj *me) { return --me->ref; }
static DWORD WINAPI d3d_get_adapter_count(d3d_obj *me) { return 1; }
static LONG WINAPI d3d_get_display_mode(d3d_obj *me, DWORD adapter, void *mode)
{
    SHIM_ENTER();
    if (mode) {
        DWORD *m = mode;
        /* D3DDISPLAYMODE: Width, Height, RefreshRate, Format. */
        m[0] = 640; m[1] = 480; m[2] = 60; m[3] = 22; /* X8R8G8B8 */
    }
    SHIM_LEAVE(); return 0;
}
static DWORD WINAPI d3d_get_adapter_mode_count(d3d_obj *me, DWORD adapter)
{
    SHIM_ENTER(); SHIM_LEAVE(); return adapter == 0 ? 1 : 0;
}
static LONG WINAPI d3d_enum_adapter_modes(d3d_obj *me, DWORD adapter, DWORD index, void *mode)
{
    SHIM_ENTER();
    if (adapter == 0 && index == 0 && mode) {
        DWORD *m = mode;
        m[0] = 640; m[1] = 480; m[2] = 60; m[3] = 22;
    }
    SHIM_LEAVE();
    return (adapter == 0 && index == 0) ? 0 : -1;
}
/* Fill a D3DCAPS8 with the same capability set Wine/wined3d reports on this
 * machine.  The game inspects MaxTextureBlendStages / MaxSimultaneousTextures
 * and GetAvailableTextureMem to decide whether to load textures at all, so a
 * zeroed caps struct makes it silently fall back to an untextured renderer. */
static void fill_caps8(unsigned char *c)
{
    memset(c, 0, 212);
    *(DWORD *)(c + 0)   = 1;            /* DeviceType = D3DDEVTYPE_HAL */
    *(DWORD *)(c + 4)   = 0;            /* AdapterOrdinal */
    *(DWORD *)(c + 8)   = 0x00000000;   /* Caps */
    *(DWORD *)(c + 12)  = 0x200a0000;   /* Caps2 */
    *(DWORD *)(c + 16)  = 0x00000020;   /* Caps3 */
    *(DWORD *)(c + 20)  = 0x80000001;   /* PresentationIntervals */
    *(DWORD *)(c + 24)  = 0x00000003;   /* CursorCaps */
    *(DWORD *)(c + 28)  = 0x0019aff1;   /* DevCaps */
    *(DWORD *)(c + 32)  = 0x00000ff2;   /* PrimitiveMiscCaps */
    *(DWORD *)(c + 36)  = 0x00336199;   /* RasterCaps */
    *(DWORD *)(c + 40)  = 0x000000ff;   /* ZCmpCaps */
    *(DWORD *)(c + 44)  = 0x00001fff;   /* SrcBlendCaps */
    *(DWORD *)(c + 48)  = 0x000007ff;   /* DestBlendCaps */
    *(DWORD *)(c + 52)  = 0x000000ff;   /* AlphaCmpCaps */
    *(DWORD *)(c + 56)  = 0x000c528a;   /* ShadeCaps */
    *(DWORD *)(c + 60)  = 0x0001ec85;   /* TextureCaps */
    *(DWORD *)(c + 64)  = 0x07030700;   /* TextureFilterCaps */
    *(DWORD *)(c + 68)  = 0x07030700;   /* CubeTextureFilterCaps */
    *(DWORD *)(c + 72)  = 0x03030300;   /* VolumeTextureFilterCaps */
    *(DWORD *)(c + 76)  = 0x0000003f;   /* TextureAddressCaps */
    *(DWORD *)(c + 80)  = 0x0000003f;   /* VolumeTextureAddressCaps */
    *(DWORD *)(c + 84)  = 0x0000001f;   /* LineCaps */
    *(DWORD *)(c + 88)  = 16384;        /* MaxTextureWidth */
    *(DWORD *)(c + 92)  = 16384;        /* MaxTextureHeight */
    *(DWORD *)(c + 96)  = 2048;         /* MaxVolumeExtent */
    *(DWORD *)(c + 100) = 32768;        /* MaxTextureRepeat */
    *(DWORD *)(c + 104) = 16384;        /* MaxTextureAspectRatio */
    *(DWORD *)(c + 108) = 16;           /* MaxAnisotropy */
    *(float  *)(c + 112) = 1.0e10f;     /* MaxVertexW */
    *(float  *)(c + 116) = -32768.0f;   /* GuardBandLeft */
    *(float  *)(c + 120) = -32768.0f;   /* GuardBandTop */
    *(float  *)(c + 124) =  32768.0f;   /* GuardBandRight */
    *(float  *)(c + 128) =  32768.0f;   /* GuardBandBottom */
    *(float  *)(c + 132) =  0.0f;       /* ExtentsAdjust */
    *(DWORD *)(c + 136) = 0x000000ff;   /* StencilCaps */
    *(DWORD *)(c + 140) = 0x00100008;   /* FVFCaps */
    *(DWORD *)(c + 144) = 0x03feffff;   /* TextureOpCaps */
    *(DWORD *)(c + 148) = 8;            /* MaxTextureBlendStages */
    *(DWORD *)(c + 152) = 8;            /* MaxSimultaneousTextures */
    *(DWORD *)(c + 156) = 0x0000003b;   /* VertexProcessingCaps */
    *(DWORD *)(c + 160) = 8;            /* MaxActiveLights */
    *(DWORD *)(c + 164) = 8;            /* MaxUserClipPlanes */
    *(DWORD *)(c + 168) = 4;            /* MaxVertexBlendMatrices */
    *(DWORD *)(c + 172) = 0;            /* MaxVertexBlendMatrixIndex */
    *(float  *)(c + 176) = 255.0f;      /* MaxPointSize */
    *(DWORD *)(c + 180) = 0x00555555;   /* MaxPrimitiveCount */
    *(DWORD *)(c + 184) = 0x00ffffff;   /* MaxVertexIndex */
    *(DWORD *)(c + 188) = 16;           /* MaxStreams */
    *(DWORD *)(c + 192) = 1024;         /* MaxStreamStride */
    *(DWORD *)(c + 196) = 0xfffe0101;   /* VertexShaderVersion 1.1 */
    *(DWORD *)(c + 200) = 256;          /* MaxVertexShaderConst */
    *(DWORD *)(c + 204) = 0xffff0104;   /* PixelShaderVersion 1.4 */
    *(float  *)(c + 208) = 1.0f;        /* MaxPixelShaderValue */
}

static LONG WINAPI d3d_get_device_caps(d3d_obj *me, DWORD adapter, DWORD type, void *caps)
{
    SHIM_ENTER();
    if (caps) fill_caps8(caps);
    LOG("d3d8", "GetDeviceCaps adapter=%u type=%u", adapter, type);
    SHIM_LEAVE(); return 0;
}

static LONG WINAPI d3d_get_adapter_identifier(d3d_obj *me, DWORD adapter,
                                              DWORD flags, void *id)
{
    SHIM_ENTER();
    if (id) {
        unsigned char *p = id;
        memset(p, 0, 1068); /* sizeof(D3DADAPTER_IDENTIFIER8) */
        strncpy((char *)p, "igdumdim32.dll", 511);
        strncpy((char *)p + 512, "Intel(R) HD Graphics 4000", 511);
        *(DWORD *)(p + 1024) = 0;          /* DriverVersionLowPart */
        *(DWORD *)(p + 1028) = 0;          /* DriverVersionHighPart */
        *(DWORD *)(p + 1032) = 0x8086;     /* VendorId */
        *(DWORD *)(p + 1036) = 0x0166;     /* DeviceId */
        *(DWORD *)(p + 1040) = 0;          /* SubSysId */
        *(DWORD *)(p + 1044) = 0;          /* Revision */
        *(DWORD *)(p + 1064) = 0;          /* WHQLLevel */
    }
    LOG("d3d8", "GetAdapterIdentifier adapter=%u flags=%u", adapter, flags);
    SHIM_LEAVE(); return 0;
}

static void *WINAPI d3d_get_adapter_monitor(d3d_obj *me, DWORD adapter)
{
    SHIM_ENTER(); SHIM_LEAVE();
    return (void *)(uintptr_t)1;
}
static LONG WINAPI d3d_check_device(void *me, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e)
{
    return 0; /* S_OK */
}
static LONG WINAPI d3d_check_format(void *me, DWORD a, DWORD b, DWORD c, DWORD d,
                                    DWORD e, DWORD f)
{
    return 0;
}
static LONG WINAPI d3d_create_device(d3d_obj *me, DWORD adapter, DWORD type, HWND hwnd,
                                     DWORD behavior, void *pp, void **out);

static void *d3d_vtable[16];

/* ---------------- device ---------------- */
static LONG WINAPI dev_query_interface(dev_obj *me, void *iid, void **out)
{
    SHIM_ENTER(); if (out) *out = me; SHIM_LEAVE(); return 0;
}
static DWORD WINAPI dev_addref(dev_obj *me) { return ++me->ref; }
static DWORD WINAPI dev_release(dev_obj *me) { return --me->ref; }
static LONG WINAPI dev_get_display_mode(dev_obj *me, void *mode)
{
    return d3d_get_display_mode(NULL, 0, mode);
}
/* Wine reports 0x60000000 bytes of available texture memory on this machine.
 * A zero here makes the game think it cannot afford any texture and skip
 * CreateTexture/LockRect entirely. */
static DWORD WINAPI dev_get_available_texture_mem(dev_obj *me)
{
    SHIM_ENTER(); SHIM_LEAVE();
    return 0x60000000;
}
static LONG WINAPI dev_get_device_caps(dev_obj *me, void *caps)
{
    SHIM_ENTER(); if (caps) fill_caps8(caps); SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_get_texture(dev_obj *me, DWORD stage, void **out)
{
    SHIM_ENTER();
    if (out) *out = (stage < 8) ? me->cur_texture[stage] : NULL;
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_get_texture_stage_state(dev_obj *me, DWORD stage, DWORD type,
                                               DWORD *value)
{
    SHIM_ENTER();
    if (value) *value = (stage < 8 && type < 32) ? me->stage_state[stage][type] : 0;
    SHIM_LEAVE(); return 0;
}
static GLenum tex_wrap(DWORD a)
{
    if (a == 2) return GL_CLAMP_TO_EDGE;
    if (a == 3) return GL_MIRRORED_REPEAT;
    if (a == 4) return GL_CLAMP_TO_BORDER;
    return GL_REPEAT;
}
static void apply_tex_params(dev_obj *me, DWORD stage)
{
    if (!me->gl || stage >= 8 || getenv("RAZOR_SHIM_TEX_PARAMS_OFF")) return;
    tex_obj *t = (tex_obj *)me->cur_texture[stage];
    DWORD *st = me->stage_state[stage];
    glActiveTexture(GL_TEXTURE0 + stage);
    if (t) glBindTexture(GL_TEXTURE_2D, t->gltex);
    if (t) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                        tex_wrap(st[13] ? st[13] : 1));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
                        tex_wrap(st[14] ? st[14] : 1));
        /* Only level 0 is uploaded; mipmap filters would make the texture
         * incomplete and render it black. */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                        st[16] == 1 ? GL_NEAREST : GL_LINEAR);
    }
    glActiveTexture(GL_TEXTURE0);
}
static LONG WINAPI dev_set_texture_stage_state(dev_obj *me, DWORD stage, DWORD type,
                                               DWORD value)
{
    SHIM_ENTER();
    if (getenv("RAZOR_SHIM_TEX_LOG") || type == 11 || type == 24)
        LOG("d3d8", "SetTextureStageState stage=%u type=%u value=%#x", stage, type, value);
    if (stage < 8 && type < 32) {
        me->stage_state[stage][type] = value;
        if (type == 13 || type == 14 || type == 16) apply_tex_params(me, stage);
    }
    SHIM_LEAVE(); return 0;
}
/* D3D8 texture-stage constants (d3d8types.h). */
#define D3DTOP_DISABLE_D8        1
#define D3DTOP_SELECTARG1_D8     2
#define D3DTOP_SELECTARG2_D8     3
#define D3DTOP_MODULATE_D8       4
#define D3DTOP_MODULATE2X_D8     5
#define D3DTOP_MODULATE4X_D8     6
#define D3DTOP_ADD_D8            7
#define D3DTA_CURRENT_D8         1
#define D3DTA_TEXTURE_D8         2

static int stage_active(const dev_obj *me, int i)
{
    if (i >= 8) return 0;
    DWORD op = me->stage_state[i][1]; /* D3DTSS_COLOROP */
    if (op == D3DTOP_DISABLE_D8) return 0;
    /* D3D's default is SELECTARG1 on stage 0 and DISABLE on stages 1-7. */
    if (i != 0 && op == 0) return 0;
    return 1;
}

static int stage_uses_texture(const dev_obj *me, int i)
{
    const DWORD *st = me->stage_state[i];
    DWORD op = st[1], a1 = st[2], a2 = st[3];
    if (!stage_active(me, i)) return 0;
    if (op == D3DTOP_SELECTARG1_D8) return a1 == D3DTA_TEXTURE_D8;
    if (op == D3DTOP_SELECTARG2_D8) return a2 == D3DTA_TEXTURE_D8;
    return a1 == D3DTA_TEXTURE_D8 || a2 == D3DTA_TEXTURE_D8;
}

static void sync_texenv(dev_obj *me, int i)
{
    const DWORD *st = me->stage_state[i];
    DWORD op = st[1];
    GLenum env = GL_MODULATE;
    if (!stage_active(me, i)) {
        env = GL_REPLACE;
    } else if (op == D3DTOP_SELECTARG1_D8 || op == D3DTOP_SELECTARG2_D8) {
        /* With a texture argument, D3D SELECTARG passes the sample through
         * unmodified; GL_REPLACE is the matching operation. */
        env = GL_REPLACE;
    } else if (op == D3DTOP_ADD_D8) {
        env = GL_ADD;
    }
    glActiveTexture(GL_TEXTURE0 + i);
    glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, env);
}
/* D3DCOLORVALUE in D3DRS_AMBIENT is a packed A8R8G8B8 DWORD. */
static void color_from_dword(DWORD c, float out[4])
{
    out[0] = ((c >> 16) & 0xff) / 255.0f;
    out[1] = ((c >> 8) & 0xff) / 255.0f;
    out[2] = (c & 0xff) / 255.0f;
    out[3] = ((c >> 24) & 0xff) / 255.0f;
}
static void copy_color(float dst[4], const float *src)
{
    for (int i = 0; i < 4; i++) dst[i] = src[i];
}

static LONG WINAPI dev_validate_device(dev_obj *me, DWORD *passes)
{
    SHIM_ENTER(); if (passes) *passes = 1; SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_reset(dev_obj *me, void *pp)
{
    SHIM_ENTER(); LOG("d3d8", "Reset"); SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_present(dev_obj *me, const void *src, const void *dst,
                               HWND override, const void *dirty)
{
    SHIM_ENTER();
    static int present_count = 0;
    int pc = ++present_count;
    int capture = 0;
    FILE *trig = fopen("/tmp/razor-capture-now", "rb");
    if (trig) { fclose(trig); remove("/tmp/razor-capture-now"); capture = 1; }
    if (me->gl && capture) {
        int w = me->width > 0 ? me->width : 640;
        int h = me->height > 0 ? me->height : 480;
        unsigned char *bits = calloc(1, w * h * 4);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, bits);
        FILE *f = fopen("/tmp/razor-frame.ppm", "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int y = h - 1; y >= 0; y--)
                for (int x = 0; x < w; x++) {
                    unsigned char *p = bits + (y * w + x) * 4;
                    fwrite(p, 1, 3, f);
                }
            fclose(f);
        }
        free(bits);
        LOG("d3d8", "Captured frame %d to /tmp/razor-frame.ppm glerr=%#x", pc, glGetError());
    }
    if (getenv("RAZOR_SHIM_FPS_LOG")) {
        static Uint32 last;
        static int frames;
        Uint32 now = SDL_GetTicks();
        frames++;
        if (!last) last = now;
        else if (now - last >= 1000) {
            fprintf(stderr, "[d3d8] FPS presents=%d elapsed=%u\n", frames, now - last);
            fflush(stderr);
            last = now;
            frames = 0;
        }
    }
    LOG("d3d8", "Present gl=%p window=%p", me->gl, me->window);
    if (me->gl) SDL_GL_SwapWindow(me->window);
    else if (me->window) SDL_UpdateWindowSurface(me->window);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_begin_scene(dev_obj *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI dev_end_scene(dev_obj *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI dev_clear(dev_obj *me, DWORD n, const void *rects, DWORD flags,
                             DWORD color, float z, DWORD stencil)
{
    SHIM_ENTER();
    LOG("d3d8", "Clear flags=%#x color=%#lx z=%f", flags, (unsigned long)color, z);
    if (me->gl) {
        int r = getenv("RAZOR_SHIM_REDCLEAR") ? 255 : (color >> 16) & 0xff;
        int g = (color >> 8) & 0xff, b = color & 0xff;
        /* D3D Clear ignores depth/color/scissor write masks; GL clear does not. */
        glPushAttrib(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT | GL_SCISSOR_BIT | GL_STENCIL_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(~0u);
        glClearColor(r / 255.0f, g / 255.0f, b / 255.0f, ((color >> 24) & 0xff) / 255.0f);
        /* Keep the fixed OpenGL clear value: the game's D3D viewport minZ/maxZ
           (see SetViewport) is not a glClearDepth value, and passing it through
           made small-viewport geometry (the rotating logo) disappear. */
        glClearDepth(1.0f);
        (void)z;
        GLbitfield bits = 0;
        if (flags & 1) bits |= GL_COLOR_BUFFER_BIT;
        if (flags & 2) bits |= GL_DEPTH_BUFFER_BIT;
        if (flags & 4) bits |= GL_STENCIL_BUFFER_BIT;
        glClear(bits);
        glPopAttrib();
    }
    SHIM_LEAVE(); return 0;
}
static void mat_identity(float m[16])
{
    memset(m, 0, sizeof(float) * 16);
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}
static void mat_copy(float dst[16], const void *src)
{
    if (src) memcpy(dst, src, sizeof(float) * 16);
    else mat_identity(dst);
}
/* D3D uses row vectors with row-major storage; OpenGL uses column vectors
 * with column-major storage.  Copying the 16 floats verbatim gives the same
 * mathematical transform: D3D v*M == GL M^T*v. */
static void mat_gl(const float src[16], float dst[16])
{
    memcpy(dst, src, sizeof(float) * 16);
}

static void apply_matrices(dev_obj *me, int screen_space)
{
    float tmp[16];
    if (screen_space) {
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0, me->width > 0 ? me->width : 640,
                me->height > 0 ? me->height : 480, 0, -1, 1);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        return;
    }
    /* D3D clip-space Z is [0,1]; OpenGL wants [-1,1].  Transform the
     * projection matrix rows: z' = 2*z - w. */
    mat_gl(me->proj, tmp);
    for (int col = 0; col < 4; col++)
        tmp[col * 4 + 2] = 2.0f * tmp[col * 4 + 2] - tmp[col * 4 + 3];
    glMatrixMode(GL_PROJECTION);
    if (getenv("RAZOR_SHIM_IDENTITY")) glLoadIdentity(); else glLoadMatrixf(tmp);
    glMatrixMode(GL_MODELVIEW);
    if (getenv("RAZOR_SHIM_IDENTITY")) glLoadIdentity();
    else {
        mat_gl(me->view, tmp); glLoadMatrixf(tmp);
        mat_gl(me->world, tmp); glMultMatrixf(tmp);
    }
}
static LONG WINAPI dev_set_transform(dev_obj *me, DWORD state, const void *matrix)
{
    SHIM_ENTER();
    static int dbg_proj = 0, dbg_view = 0;
    if (state == 3 && dbg_proj++ < 2 && matrix)
        LOG("d3d8", "PROJ %f %f %f %f / %f %f %f %f / %f %f %f %f / %f %f %f %f",
            ((float *)matrix)[0], ((float *)matrix)[1], ((float *)matrix)[2], ((float *)matrix)[3],
            ((float *)matrix)[4], ((float *)matrix)[5], ((float *)matrix)[6], ((float *)matrix)[7],
            ((float *)matrix)[8], ((float *)matrix)[9], ((float *)matrix)[10], ((float *)matrix)[11],
            ((float *)matrix)[12], ((float *)matrix)[13], ((float *)matrix)[14], ((float *)matrix)[15]);
    if (state == 2 && dbg_view++ < 2 && matrix)
        LOG("d3d8", "VIEW %f %f %f %f / %f %f %f %f / %f %f %f %f / %f %f %f %f",
            ((float *)matrix)[0], ((float *)matrix)[1], ((float *)matrix)[2], ((float *)matrix)[3],
            ((float *)matrix)[4], ((float *)matrix)[5], ((float *)matrix)[6], ((float *)matrix)[7],
            ((float *)matrix)[8], ((float *)matrix)[9], ((float *)matrix)[10], ((float *)matrix)[11],
            ((float *)matrix)[12], ((float *)matrix)[13], ((float *)matrix)[14], ((float *)matrix)[15]);
    if (state == 2) mat_copy(me->view, matrix);
    else if (state == 3) mat_copy(me->proj, matrix);
    else if (state >= 16 && state < 24) {
        mat_copy(me->texmat[state - 16], matrix);
        if (getenv("RAZOR_SHIM_TEX_LOG"))
            LOG("d3d8", "SetTransform D3DTS_TEXTURE%u %f %f %f %f / %f %f %f %f",
                state - 16,
                ((float *)matrix)[0], ((float *)matrix)[1],
                ((float *)matrix)[4], ((float *)matrix)[5],
                ((float *)matrix)[8], ((float *)matrix)[9],
                ((float *)matrix)[12], ((float *)matrix)[13]);
    }
    else if (state >= 256 && state < 264) mat_copy(me->world, matrix);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_set_viewport(dev_obj *me, const DWORD *vp)
{
    SHIM_ENTER();
    if (me->gl && vp) {
        glViewport(vp[0], vp[1], vp[2], vp[3]);
        /* The rotating 3D logo is the only geometry drawn into this small
         * viewport.  Its layered passes rely on depth-test ALWAYS semantics;
         * forcing that for other small viewports (e.g. a viewmodel) would be
         * wrong, so scope it to the exact logo dimensions. */
        me->vp_logo = (vp[2] == 170 && vp[3] == 180);
        if (getenv("RAZOR_SHIM_VP_LOG"))
            LOG("d3d8", "SetViewport %u,%u %ux%u minZ=%f maxZ=%f", vp[0], vp[1],
                vp[2], vp[3], *(float *)(vp + 4), *(float *)(vp + 5));
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_set_material(dev_obj *me, const void *mat)
{
    SHIM_ENTER();
    if (mat) {
        const float *p = mat; /* Diffuse, Ambient, Specular, Emissive, Power */
        copy_color(me->mat_diffuse, p);
        copy_color(me->mat_ambient, p + 4);
        copy_color(me->mat_specular, p + 8);
        copy_color(me->mat_emissive, p + 12);
        me->mat_power = p[16];
        if (getenv("RAZOR_SHIM_LIGHT_LOG"))
            LOG("d3d8", "SetMaterial diff=%f,%f,%f amb=%f,%f,%f spec=%f,%f,%f emis=%f,%f,%f power=%f",
                me->mat_diffuse[0], me->mat_diffuse[1], me->mat_diffuse[2],
                me->mat_ambient[0], me->mat_ambient[1], me->mat_ambient[2],
                me->mat_specular[0], me->mat_specular[1], me->mat_specular[2],
                me->mat_emissive[0], me->mat_emissive[1], me->mat_emissive[2],
                me->mat_power);
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_set_light(dev_obj *me, DWORD index, const void *light)
{
    SHIM_ENTER();
    if (index < 8 && light) {
        memcpy(&me->lights[index], light, sizeof(light8));
        if (getenv("RAZOR_SHIM_LIGHT_LOG"))
            LOG("d3d8", "SetLight %u type=%u diff=%f,%f,%f dir=%f,%f,%f",
                index, me->lights[index].type,
                me->lights[index].diffuse[0], me->lights[index].diffuse[1],
                me->lights[index].diffuse[2],
                me->lights[index].direction[0], me->lights[index].direction[1],
                me->lights[index].direction[2]);
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_light_enable(dev_obj *me, DWORD index, BOOL enable)
{
    SHIM_ENTER();
    if (index < 8) {
        me->light_on[index] = enable ? 1 : 0;
        if (getenv("RAZOR_SHIM_LIGHT_LOG"))
            LOG("d3d8", "LightEnable %u %u", index, me->light_on[index]);
    }
    SHIM_LEAVE(); return 0;
}
static GLenum gl_compare(DWORD cmp)
{
    switch (cmp) {
        case 1: return GL_NEVER;
        case 2: return GL_LESS;
        case 3: return GL_EQUAL;
        case 4: return GL_LEQUAL;
        case 5: return GL_GREATER;
        case 6: return GL_NOTEQUAL;
        case 7: return GL_GEQUAL;
        default: return GL_ALWAYS; /* 8 = D3DCMP_ALWAYS */
    }
}
static GLenum gl_blend_factor(DWORD blend)
{
    switch (blend) {
        case 1: return GL_ZERO;
        case 2: return GL_ONE;
        case 3: return GL_SRC_COLOR;
        case 4: return GL_ONE_MINUS_SRC_COLOR;
        case 5: return GL_SRC_ALPHA;
        case 6: return GL_ONE_MINUS_SRC_ALPHA;
        case 7: return GL_DST_ALPHA;
        case 8: return GL_ONE_MINUS_DST_ALPHA;
        case 9: return GL_DST_COLOR;
        case 10: return GL_ONE_MINUS_DST_COLOR;
        case 11: return GL_SRC_ALPHA_SATURATE;
        case 14: return GL_CONSTANT_COLOR;
        case 15: return GL_ONE_MINUS_CONSTANT_COLOR;
        default: return GL_SRC_ALPHA;
    }
}
static void apply_blend(dev_obj *me)
{
    GLenum src = me->render_states[19] ? gl_blend_factor(me->render_states[19]) : GL_ONE;
    GLenum dst = me->render_states[20] ? gl_blend_factor(me->render_states[20]) : GL_ZERO;
    glBlendFunc(src, dst);
}
static LONG WINAPI dev_set_render_state(dev_obj *me, DWORD state, DWORD value)
{
    SHIM_ENTER();
    if (state < 256) me->render_states[state] = value;
    if (me->gl) {
        switch (state) {
            case 7:  /* D3DRS_ZENABLE */
                if (value) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
                break;
            case 8:  /* D3DRS_FILLMODE */
                glPolygonMode(GL_FRONT_AND_BACK,
                    value == 2 ? GL_LINE : (value == 3 ? GL_POINTS : GL_FILL));
                break;
            case 9:  /* D3DRS_SHADEMODE */
                glShadeModel(value == 1 ? GL_FLAT : GL_SMOOTH);
                break;
            case 14: /* D3DRS_ZWRITEENABLE */
                glDepthMask(value ? GL_TRUE : GL_FALSE);
                break;
            case 15: /* D3DRS_ALPHATESTENABLE */
                if (value) glEnable(GL_ALPHA_TEST); else glDisable(GL_ALPHA_TEST);
                break;
            case 19: /* D3DRS_SRCBLEND */
            case 20: /* D3DRS_DESTBLEND */
                apply_blend(me);
                break;
            case 22: /* D3DRS_CULLMODE */
                if (value == 1 || getenv("RAZOR_SHIM_NOCULL")) glDisable(GL_CULL_FACE);
                else {
                    glEnable(GL_CULL_FACE);
                    /* D3D screen-space Y is inverted relative to GL, so the
                     * visible winding is reversed. */
                    glCullFace(value == 2 ? GL_BACK : GL_FRONT);
                }
                break;
            case 23: /* D3DRS_ZFUNC */
                glDepthFunc(gl_compare(value));
                break;
            case 24: /* D3DRS_ALPHAREF */
            case 25: /* D3DRS_ALPHAFUNC */
                glAlphaFunc(gl_compare(me->render_states[25] ? me->render_states[25] : 8),
                            me->render_states[24] / 255.0f);
                break;
            case 27: /* D3DRS_ALPHABLENDENABLE */
                if (value) { apply_blend(me); glEnable(GL_BLEND); }
                else glDisable(GL_BLEND);
                break;
            case 28: /* D3DRS_FOGENABLE */
                /* Keep GL fog off until D3D fog parameters are translated. */
                glDisable(GL_FOG);
                break;
            case 143: /* D3DRS_NORMALIZENORMALS */
                if (value) glEnable(GL_NORMALIZE); else glDisable(GL_NORMALIZE);
                break;
            case 52: /* D3DRS_STENCILENABLE */
                if (value) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
                break;
            case 137: /* D3DRS_LIGHTING */
                if (getenv("RAZOR_SHIM_LIGHT_LOG"))
                    LOG("d3d8", "SetRenderState lighting=%u", value);
                if (!value) { glDisable(GL_LIGHTING); glDisable(GL_COLOR_MATERIAL); }
                break;
            case 139: /* D3DRS_AMBIENT */
                color_from_dword(value, me->ambient);
                if (getenv("RAZOR_SHIM_LIGHT_LOG"))
                    LOG("d3d8", "SetRenderState ambient=%f,%f,%f,%f",
                        me->ambient[0], me->ambient[1], me->ambient[2], me->ambient[3]);
                glLightModelfv(GL_LIGHT_MODEL_AMBIENT, me->ambient);
                break;
        }
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_set_vertex_shader(dev_obj *me, DWORD handle)
{
    SHIM_ENTER();
    me->fvf = handle;
    LOG("d3d8", "SetVertexShader fvf=%#x", handle);
    SHIM_LEAVE(); return 0;
}
/* ---------------- texture / surface objects ---------------- */
static LONG WINAPI tex_query(tex_obj *me, void *iid, void **out)
{
    (void)iid; if (out) *out = me; return 0;
}
static DWORD WINAPI tex_addref(tex_obj *me) { return ++me->ref; }
static DWORD WINAPI tex_release(tex_obj *me) { return --me->ref; }
static LONG WINAPI tex_get_device(tex_obj *me, void **out)
{
    if (out) *out = me->dev; return 0;
}
static LONG WINAPI tex_stub0(void *me) { (void)me; return 0; }
static LONG WINAPI tex_stub1(void *me, LONG a1) { (void)me; (void)a1; return 0; }
static LONG WINAPI tex_stub2(void *me, LONG a1, LONG a2) { (void)me; (void)a1; (void)a2; return 0; }
static LONG WINAPI tex_stub3(void *me, LONG a1, LONG a2, LONG a3)
{
    (void)me; (void)a1; (void)a2; (void)a3; return 0;
}
static LONG WINAPI tex_stub4(void *me, LONG a1, LONG a2, LONG a3, LONG a4)
{
    (void)me; (void)a1; (void)a2; (void)a3; (void)a4; return 0;
}
static LONG WINAPI tex_get_level_desc(tex_obj *me, DWORD level, void *desc)
{
    (void)level;
    if (desc) {
        memset(desc, 0, 32);
        ((DWORD *)desc)[0] = me->format;   /* Format */
        ((DWORD *)desc)[1] = 3;            /* Type = D3DRTYPE_TEXTURE */
        ((DWORD *)desc)[3] = 1;            /* Pool = MANAGED */
        ((DWORD *)desc)[4] = me->width * me->height * 4; /* Size */
        ((DWORD *)desc)[6] = me->width;    /* Width */
        ((DWORD *)desc)[7] = me->height;   /* Height */
    }
    return 0;
}
static int fmt_bytes(DWORD format)
{
    switch (format) {
        case 20: return 3;                       /* R8G8B8 */
        case 21: case 22: return 4;              /* A8R8G8B8 / X8R8G8B8 */
        case 23: case 24: case 25: case 26: case 27:
            return 2;                            /* 16-bit formats */
        case 40: case 41: return 1;              /* A8P8 / P8 */
        case 50: return 1;                       /* L8 */
        case 51: return 2;                       /* A8L8 */
        default: return 4;
    }
}
/* Expand the game's texture data to 8-bit RGBA for OpenGL. */
static void expand_rgba(const tex_obj *me, unsigned char *dst)
{
    const unsigned char *src = me->bits;
    DWORD f = me->format;
    int bpp = fmt_bytes(f);
    int n = (int)(me->width * me->height);
    for (int i = 0; i < n; i++, src += bpp, dst += 4) {
        unsigned v;
        switch (f) {
            case 21: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3]; break;
            case 22: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255; break;
            case 20: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255; break;
            case 26:
                v = src[0] | (src[1] << 8);
                dst[3] = ((v >> 12) & 0xf) * 17;
                dst[0] = ((v >> 8) & 0xf) * 17;
                dst[1] = ((v >> 4) & 0xf) * 17;
                dst[2] = (v & 0xf) * 17;
                break;
            case 27:
                v = src[0] | (src[1] << 8);
                dst[3] = 255;
                dst[0] = ((v >> 8) & 0xf) * 17;
                dst[1] = ((v >> 4) & 0xf) * 17;
                dst[2] = (v & 0xf) * 17;
                break;
            case 23:
                v = src[0] | (src[1] << 8);
                dst[0] = ((v >> 11) & 0x1f) * 255 / 31;
                dst[1] = ((v >> 5) & 0x3f) * 255 / 63;
                dst[2] = (v & 0x1f) * 255 / 31;
                dst[3] = 255;
                break;
            case 25:
                v = src[0] | (src[1] << 8);
                dst[3] = ((v >> 15) & 1) ? 255 : 0;
                dst[0] = ((v >> 10) & 0x1f) * 255 / 31;
                dst[1] = ((v >> 5) & 0x1f) * 255 / 31;
                dst[2] = (v & 0x1f) * 255 / 31;
                break;
            case 24:
                v = src[0] | (src[1] << 8);
                dst[3] = 255;
                dst[0] = ((v >> 10) & 0x1f) * 255 / 31;
                dst[1] = ((v >> 5) & 0x1f) * 255 / 31;
                dst[2] = (v & 0x1f) * 255 / 31;
                break;
            case 50: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = 255; break;
            case 51: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = src[1]; break;
            default: memcpy(dst, src, 4); break;
        }
    }
}
static LONG tex_lock_bits(tex_obj *me, void *locked)
{
    if (!me->bits) me->bits = calloc(1, me->pitch * me->height);
    if (locked) {
        ((DWORD *)locked)[0] = me->pitch;
        ((void **)locked)[1] = me->bits;
    }
    return 0;
}
static LONG tex_upload(tex_obj *me)
{
    if (!me->dev || !me->dev->gl || !me->bits) return 0;
    glBindTexture(GL_TEXTURE_2D, me->gltex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    unsigned char *rgba = malloc(me->width * me->height * 4);
    if (!rgba) return 0;
    expand_rgba(me, rgba);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, me->width, me->height,
                    GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    free(rgba);
    return 0;
}
static LONG WINAPI tex_lock_rect(tex_obj *me, DWORD level, void *locked,
                                 void *rect, DWORD flags)
{
    (void)level; (void)rect; (void)flags;
    return tex_lock_bits(me, locked);
}
static LONG WINAPI tex_unlock_rect(tex_obj *me, DWORD level)
{
    (void)level; return tex_upload(me);
}
static DWORD WINAPI tex_get_level_count(tex_obj *me)
{
    return me->levels ? me->levels : 1;
}

static LONG WINAPI surf_query(surf_obj *me, void *iid, void **out)
{
    (void)iid; if (out) *out = me; return 0;
}
static DWORD WINAPI surf_addref(surf_obj *me) { return ++me->ref; }
static DWORD WINAPI surf_release(surf_obj *me) { return --me->ref; }
static LONG WINAPI surf_get_device(surf_obj *me, void **out)
{
    if (out) *out = me->tex->dev; return 0;
}
static LONG WINAPI surf_get_desc(surf_obj *me, void *desc)
{
    if (desc) {
        memset(desc, 0, 32);
        ((DWORD *)desc)[0] = me->tex->format; /* Format */
        ((DWORD *)desc)[1] = 1;               /* Type = D3DRTYPE_SURFACE */
        ((DWORD *)desc)[3] = 1;               /* Pool = MANAGED */
        ((DWORD *)desc)[4] = me->tex->width * me->tex->height * 4;
        ((DWORD *)desc)[6] = me->tex->width;
        ((DWORD *)desc)[7] = me->tex->height;
    }
    return 0;
}
static LONG WINAPI surf_lock_rect(surf_obj *me, void *locked, void *rect, DWORD flags)
{
    (void)rect; (void)flags; return tex_lock_bits(me->tex, locked);
}
static LONG WINAPI surf_unlock_rect(surf_obj *me)
{
    return tex_upload(me->tex);
}
static void *tex_vtable[21];
static void *surf_vtable[11];

static LONG WINAPI tex_get_surface_level(tex_obj *me, DWORD level, void **out)
{
    (void)level;
    if (!out) return 0;
    surf_obj *s = calloc(1, sizeof(*s));
    if (!s) return 0x8007000EL;
    s->vtbl = surf_vtable;
    s->ref = 1;
    s->tex = me;
    *out = s;
    return 0;
}

static LONG WINAPI dev_set_texture(dev_obj *me, DWORD stage, void *tex)
{
    SHIM_ENTER();
    if (stage < 8) {
        me->cur_texture[stage] = tex;
        if (getenv("RAZOR_SHIM_TEX_LOG")) {
            tex_obj *t = (tex_obj *)tex;
            LOG("d3d8", "SetTexture stage=%u tex=%p gltex=%u", stage, tex,
                t ? t->gltex : 0);
        }
        if (me->gl) {
            tex_obj *t = (tex_obj *)tex;
            glActiveTexture(GL_TEXTURE0 + stage);
            glBindTexture(GL_TEXTURE_2D, t ? t->gltex : 0);
            glActiveTexture(GL_TEXTURE0);
        }
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_create_texture(dev_obj *me, DWORD w, DWORD h, DWORD levels,
                                      DWORD usage, DWORD format, DWORD pool, void **out)
{
    SHIM_ENTER();
    (void)levels; (void)usage; (void)format; (void)pool;
    tex_obj *t = calloc(1, sizeof(*t));
    if (!t) { SHIM_LEAVE(); return 0x8007000EL; }
    t->vtbl = tex_vtable;
    t->ref = 1;
    t->dev = me;
    t->width = w ? w : 1;
    t->height = h ? h : 1;
    t->format = format;
    t->levels = levels;
    t->pitch = t->width * fmt_bytes(format);
    if (me->gl) {
        glGenTextures(1, &t->gltex);
        glBindTexture(GL_TEXTURE_2D, t->gltex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t->width, t->height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    if (out) *out = t;
    LOG("d3d8", "CreateTexture %ux%u lv=%u fmt=%u gltex=%u", w, h, levels, format, t->gltex);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_create_image_surface(dev_obj *me, DWORD w, DWORD h,
                                            DWORD format, void **out)
{
    return dev_create_texture(me, w, h, 1, 0, format, 0, out);
}
typedef struct {
    int rhw, nweights, normal, diffuse, specular, ntex, size;
    int texsz[8];
    int off_pos, off_norm, off_diff, off_spec, off_tex[8];
} fvf_info;

static void fvf_parse(DWORD fvf, fvf_info *o)
{
    memset(o, 0, sizeof(*o));
    int weights = 0;
    switch (fvf & 0x00e) {
        case 6:  weights = 1; break; /* XYZB1 */
        case 8:  weights = 2; break; /* XYZB2 */
        case 10: weights = 3; break;
        case 12: weights = 4; break;
        case 14: weights = 5; break;
        default: break;
    }
    o->rhw = (fvf & 0x004) ? 1 : 0;
    o->nweights = weights;
    int off = 0;
    o->off_pos = off;
    off += (o->rhw ? 4 : 3) * 4 + weights * 4;
    o->normal = (fvf & 0x010) ? 1 : 0;
    if (o->normal) { o->off_norm = off; off += 12; }
    o->diffuse = (fvf & 0x040) ? 1 : 0;
    if (o->diffuse) { o->off_diff = off; off += 4; }
    o->specular = (fvf & 0x080) ? 1 : 0;
    if (o->specular) { o->off_spec = off; off += 4; }
    o->ntex = (fvf >> 8) & 7;
    for (int i = 0; i < o->ntex; i++) {
        /* D3DFVF_TEXCOORDSIZE bits: 0 = default 2D coords, 1..4 = explicit. */
        int sz = (int)((fvf >> (16 + 2 * i)) & 3);
        o->texsz[i] = sz ? sz : 2;
        o->off_tex[i] = off;
        off += o->texsz[i] * 4;
    }
    o->size = off;
}
/* Translate D3D8 fixed-function lighting to GL.  Lit D3D vertices always have
 * normals; screen-space/UI vertices do not, so leave GL_LIGHTING off for them
 * instead of letting a missing normal turn the geometry black. */
static void apply_lighting(dev_obj *me, const fvf_info *fi)
{
    if (!me->gl) return;
    int lit = fi->normal && me->render_states[137] &&
              !getenv("RAZOR_SHIM_LIGHT_OFF");
    int any = 0;
    for (int i = 0; i < 8; i++) if (me->light_on[i]) any = 1;
    if (!lit || !any) {
        glDisable(GL_LIGHTING);
        glDisable(GL_COLOR_MATERIAL);
        return;
    }
    glEnable(GL_LIGHTING);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, me->ambient);
    glLightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, GL_TRUE);
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, me->mat_diffuse);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, me->mat_ambient);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, me->mat_specular);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, me->mat_emissive);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, me->mat_power);
    if (fi->diffuse) {
        glColorMaterial(GL_FRONT_AND_BACK, GL_DIFFUSE);
        glEnable(GL_COLOR_MATERIAL);
    } else {
        glDisable(GL_COLOR_MATERIAL);
    }
    /* D3D lights are in world space.  GL transforms light position/direction
     * by current modelview at glLightfv time, so set view-only matrix. */
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    {
        float tmp[16];
        mat_gl(me->view, tmp);
        if (getenv("RAZOR_SHIM_IDENTITY")) glLoadIdentity(); else glLoadMatrixf(tmp);
    }
    for (int i = 0; i < 8; i++) {
        GLenum li = GL_LIGHT0 + i;
        if (!me->light_on[i]) { glDisable(li); continue; }
        light8 *l = &me->lights[i];
        glLightfv(li, GL_DIFFUSE, l->diffuse);
        glLightfv(li, GL_SPECULAR, l->specular);
        glLightfv(li, GL_AMBIENT, l->ambient);
        if (l->type == 3) {
            /* D3D DIRECTIONAL Direction is the ray direction; GL's w=0
             * position is the direction from the fragment to the light. */
            float pos[4] = {-l->direction[0], -l->direction[1], -l->direction[2], 0};
            glLightfv(li, GL_POSITION, pos);
        } else if (l->type == 2) {
            float pos[4] = {l->position[0], l->position[1], l->position[2], 1};
            float dir[3] = {l->direction[0], l->direction[1], l->direction[2]};
            glLightfv(li, GL_POSITION, pos);
            glLightfv(li, GL_SPOT_DIRECTION, dir);
            glLightf(li, GL_SPOT_CUTOFF, l->phi * 180.0f / 3.14159265f);
            glLightf(li, GL_SPOT_EXPONENT, l->falloff);
        } else {
            float pos[4] = {l->position[0], l->position[1], l->position[2], 1};
            glLightfv(li, GL_POSITION, pos);
        }
        glLightf(li, GL_CONSTANT_ATTENUATION, l->att0);
        glLightf(li, GL_LINEAR_ATTENUATION, l->att1);
        glLightf(li, GL_QUADRATIC_ATTENUATION, l->att2);
        glEnable(li);
    }
    glPopMatrix();
}
static GLenum gl_primitive(DWORD type)
{
    switch (type) {
        case 1: return GL_POINTS;
        case 2: return GL_LINES;
        case 3: return GL_LINE_STRIP;
        case 5: return GL_TRIANGLE_STRIP;
        case 6: return GL_TRIANGLE_FAN;
        default: return GL_TRIANGLES;
    }
}
static DWORD primitive_vertices(DWORD type, DWORD count)
{
    switch (type) {
        case 1: return count;
        case 2: return count * 2;
        case 3: return count + 1;
        case 5: case 6: return count + 2;
        default: return count * 3;
    }
}
static void bind_textures(dev_obj *me)
{
    if (!me->gl) return;
    for (int i = 0; i < 8; i++) {
        tex_obj *t = (tex_obj *)me->cur_texture[i];
        sync_texenv(me, i);
        glActiveTexture(GL_TEXTURE0 + i);
        /* A stage with COLOROP=DISABLE must not sample its last texture.
         * Razor uses this for the sky while reusing stage 1's reflection
         * texgen/texture for the following draw, so leaving it enabled made
         * the sky change texture every frame. */
        if (t && stage_uses_texture(me, i)) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, t->gltex);
        } else {
            glDisable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        /* D3DTS_TEXTUREi + D3DTSS_TEXTURETRANSFORMFLAGS drive the fixed
         * texture-coordinate transform.  GL stores it per texture unit. */
        glMatrixMode(GL_TEXTURE);
        {
            DWORD ttf = me->stage_state[i][24];
            DWORD count = ttf & 7;
            if (!getenv("RAZOR_SHIM_TEX_MATRIX_OFF") && count) {
                float src[16], m[16];
                mat_copy(src, me->texmat[i]);
                /* D3D COUNT2/3 return 2/3 components with no projective divide;
                 * GL always divides by q.  Keep the D3D fourth-row translation
                 * (elements 12..14) or scrolling sky/water textures freeze;
                 * only force the fourth column to produce q=1. */
                if (!(ttf & 0x100)) {
                    if (count <= 2) { src[8] = src[9] = src[10] = src[11] = 0; }
                    src[3] = src[7] = src[11] = 0;
                    src[15] = 1;
                }
                mat_gl(src, m);
                glLoadMatrixf(m);
            } else {
                glLoadIdentity();
            }
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glMatrixMode(GL_MODELVIEW);
}
static void setup_arrays(const unsigned char *base, DWORD stride, const fvf_info *fi,
                         const DWORD tex_index[8], const DWORD tex_ttf[8],
                         const int tex_active[8])
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(fi->rhw ? 4 : 3, GL_FLOAT, stride, base + fi->off_pos);
    if (fi->normal) {
        glEnableClientState(GL_NORMAL_ARRAY);
        glNormalPointer(GL_FLOAT, stride, base + fi->off_norm);
    }
    if (fi->diffuse) {
        glEnableClientState(GL_COLOR_ARRAY);
        glColorPointer(4, GL_UNSIGNED_BYTE, stride, base + fi->off_diff);
    }
    /* D3DTSS_TEXCOORDINDEX can select generated coordinates, not just one of
     * the FVF coordinate sets.  0x20000 is camera-space position; 0x10000 is
     * camera-space normal and 0x30000 is a reflection vector. */
    static const float eye_s[4] = {1, 0, 0, 0};
    static const float eye_t[4] = {0, 1, 0, 0};
    static const float eye_r[4] = {0, 0, 1, 0};
    static const float eye_q[4] = {0, 0, 0, 1};
    int old_mode = !!getenv("RAZOR_SHIM_TEX_INDEX_OFF");
    for (int i = 0; i < 8; i++) {
        glClientActiveTexture(GL_TEXTURE0 + i);
        glActiveTexture(GL_TEXTURE0 + i);
        glDisable(GL_TEXTURE_GEN_S);
        glDisable(GL_TEXTURE_GEN_T);
        glDisable(GL_TEXTURE_GEN_R);
        glDisable(GL_TEXTURE_GEN_Q);
        if (!tex_active[i]) {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            continue;
        }
        DWORD raw = old_mode ? 0 : tex_index[i];
        DWORD gen = raw & 0xffff0000u;
        if (gen) {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            DWORD count = tex_ttf ? (tex_ttf[i] & 7) : 0;
            if (count == 0) count = 2;
            if (gen == 0x20000u) {
                /* EYE_LINEAR planes are transformed by inverse modelview at
                 * specification time.  Set modelview to identity so the plane
                 * is in eye/camera space, giving camera-space position. */
                glMatrixMode(GL_MODELVIEW);
                glPushMatrix();
                glLoadIdentity();
                glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
                glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
                glTexGenfv(GL_S, GL_EYE_PLANE, eye_s);
                glTexGenfv(GL_T, GL_EYE_PLANE, eye_t);
                glEnable(GL_TEXTURE_GEN_S);
                glEnable(GL_TEXTURE_GEN_T);
                if (count >= 3) {
                    glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
                    glTexGenfv(GL_R, GL_EYE_PLANE, eye_r);
                    glEnable(GL_TEXTURE_GEN_R);
                }
                if (count >= 4) {
                    glTexGeni(GL_Q, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
                    glTexGenfv(GL_Q, GL_EYE_PLANE, eye_q);
                    glEnable(GL_TEXTURE_GEN_Q);
                }
                glPopMatrix();
            } else if (gen == 0x10000u || gen == 0x30000u) {
                GLenum mode = gen == 0x10000u ? GL_NORMAL_MAP : GL_REFLECTION_MAP;
                glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, mode);
                glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, mode);
                glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, mode);
                glEnable(GL_TEXTURE_GEN_S);
                glEnable(GL_TEXTURE_GEN_T);
                glEnable(GL_TEXTURE_GEN_R);
            } else {
                /* Unknown gen mode (SPHEREMAP 0x40000 etc): fall back to FVF
                 * texcoords so we don't render with no coordinates. */
                int idx = (int)(raw & 7);
                if (idx < fi->ntex) {
                    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                    glTexCoordPointer(fi->texsz[idx], GL_FLOAT, stride, base + fi->off_tex[idx]);
                }
            }
            continue;
        }
        int idx = old_mode ? i : (int)(raw & 7);
        if (idx < fi->ntex) {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(fi->texsz[idx], GL_FLOAT, stride, base + fi->off_tex[idx]);
        } else {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, stride, base);
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glClientActiveTexture(GL_TEXTURE0);
}
static void disable_arrays(const fvf_info *fi)
{
    glDisableClientState(GL_VERTEX_ARRAY);
    if (fi->normal) glDisableClientState(GL_NORMAL_ARRAY);
    if (fi->diffuse) glDisableClientState(GL_COLOR_ARRAY);
    for (int i = 0; i < 8; i++) {
        glClientActiveTexture(GL_TEXTURE0 + i);
        glActiveTexture(GL_TEXTURE0 + i);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisable(GL_TEXTURE_GEN_S);
        glDisable(GL_TEXTURE_GEN_T);
        glDisable(GL_TEXTURE_GEN_R);
        glDisable(GL_TEXTURE_GEN_Q);
    }
    glActiveTexture(GL_TEXTURE0);
    glClientActiveTexture(GL_TEXTURE0);
}
static LONG WINAPI dev_draw_primitive_up(dev_obj *me, DWORD type, DWORD count,
                                         const void *verts, DWORD stride)
{
    SHIM_ENTER();
    if (!me->gl || !verts || !count) {
        LOG("d3d8", "DrawPrimitiveUP skipped type=%u count=%u gl=%p", type, count, me->gl);
        SHIM_LEAVE(); return 0;
    }
    fvf_info fi;
    fvf_parse(me->fvf, &fi);
    if (!stride) stride = fi.size;
    DWORD tex_index[8], tex_ttf[8];
    int tex_active[8];
    for (int i = 0; i < 8; i++) {
        tex_index[i] = me->stage_state[i][11];
        tex_ttf[i] = me->stage_state[i][24];
        tex_active[i] = stage_active(me, i);
    }
    apply_matrices(me, fi.rhw);
    bind_textures(me);
    apply_lighting(me, &fi);
    setup_arrays((const unsigned char *)verts, stride, &fi, tex_index, tex_ttf, tex_active);
    int force_always = me->vp_logo && fi.normal && !getenv("RAZOR_SHIM_LOGO_DEPTH_OFF");
    if (force_always) glDepthFunc(GL_ALWAYS);
    glDrawArrays(gl_primitive(type), 0, primitive_vertices(type, count));
    if (force_always) glDepthFunc(gl_compare(me->render_states[23]));
    disable_arrays(&fi);
    LOG("d3d8", "DrawPrimitiveUP type=%u count=%u fvf=%#x stride=%u",
        type, count, me->fvf, stride);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_draw_indexed_up(dev_obj *me, DWORD type, DWORD minidx,
                                       DWORD nverts, DWORD count, const void *idx,
                                       DWORD idxfmt, const void *verts, DWORD stride)
{
    SHIM_ENTER();
    (void)minidx; (void)nverts;
    if (!me->gl || !verts || !idx || !count) {
        LOG("d3d8", "DrawIndexedPrimitiveUP skipped type=%u count=%u gl=%p", type, count, me->gl);
        SHIM_LEAVE(); return 0;
    }
    fvf_info fi;
    fvf_parse(me->fvf, &fi);
    if (!stride) stride = fi.size;
    static int dbg_draw = 0;
    if (dbg_draw++ < 2) {
        const unsigned char *v = (const unsigned char *)verts;
        LOG("d3d8", "DRAW fvf=%#x size=%d stride=%u nverts=%u count=%u type=%u idxfmt=%u",
            me->fvf, fi.size, stride, nverts, count, type, idxfmt);
        for (int i = 0; i < 3 && i < (int)nverts; i++) {
            const float *p = (const float *)(v + i * stride + fi.off_pos);
            LOG("d3d8", "  v%d pos=(%f,%f,%f%s) diff=%#x", i, p[0], p[1], p[2],
                fi.rhw ? ",rhw" : "", fi.diffuse ? *(DWORD *)(v + i * stride + fi.off_diff) : 0);
        }
        if (idx) {
            const unsigned short *ix = (const unsigned short *)idx;
            LOG("d3d8", "  idx0=%u idx1=%u idx2=%u", ix[0], ix[1], ix[2]);
        }
    }
    if (getenv("RAZOR_SHIM_DRAW_LOG"))
        LOG("d3d8", "DRAWSEQ fvf=%#x count=%u Z=%u ZW=%u ZF=%u CULL=%u BLEND=%u tex0=%p",
            me->fvf, count, me->render_states[7], me->render_states[14],
            me->render_states[23], me->render_states[22], me->render_states[27],
            me->cur_texture[0]);
    int logo_dbg = fi.normal && !fi.rhw && getenv("RAZOR_SHIM_LOGO_LOG");
    if (logo_dbg) {
        tex_obj *lt = (tex_obj *)me->cur_texture[0];
        LOG("d3d8", "LOGO draw count=%u stride=%u tex0=%p tex=%ux%u fmt=%u gl=%u rs Z=%u ZW=%u ZF=%u CULL=%u BLEND=%u LIT=%u AMB=%#x stage colorop=%u arg1=%u texidx=%u tf=%u",
            count, stride, me->cur_texture[0], lt ? lt->width : 0, lt ? lt->height : 0,
            lt ? lt->format : 0, lt ? lt->gltex : 0, me->render_states[7],
            me->render_states[14], me->render_states[23], me->render_states[22],
            me->render_states[27], me->render_states[137], me->render_states[139],
            me->stage_state[0][1], me->stage_state[0][2], me->stage_state[0][11],
            me->stage_state[0][24]);
        for (int i = 0; i < 4; i++)
            LOG("d3d8", "LOGO m%d %f %f %f %f", i, me->world[i*4], me->world[i*4+1],
                me->world[i*4+2], me->world[i*4+3]);
        const unsigned char *v = (const unsigned char *)verts;
        for (int i = 0; i < 3 && i < (int)nverts; i++) {
            const float *p = (const float *)(v + i * stride + fi.off_pos);
            const float *nn = (const float *)(v + i * stride + fi.off_norm);
            const float *tc = (const float *)(v + i * stride + fi.off_tex[0]);
            LOG("d3d8", "LOGO v%d pos=%f,%f,%f n=%f,%f,%f uv=%f,%f", i,
                p[0], p[1], p[2], nn[0], nn[1], nn[2], tc[0], tc[1]);
        }
    }
    DWORD tex_index[8], tex_ttf[8];
    int tex_active[8];
    for (int i = 0; i < 8; i++) {
        tex_index[i] = me->stage_state[i][11];
        tex_ttf[i] = me->stage_state[i][24];
        tex_active[i] = stage_active(me, i);
    }
    apply_matrices(me, fi.rhw);
    bind_textures(me);
    apply_lighting(me, &fi);
    setup_arrays((const unsigned char *)verts, stride, &fi, tex_index, tex_ttf, tex_active);
    GLenum itype = idxfmt == 102 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
    if (logo_dbg && getenv("RAZOR_SHIM_LOGO_ALWAYS")) glDepthFunc(GL_ALWAYS);
    if (logo_dbg && getenv("RAZOR_SHIM_LOGO_NOZ")) glDisable(GL_DEPTH_TEST);
    if (logo_dbg && getenv("RAZOR_SHIM_LOGO_FLAT")) {
        glDisable(GL_TEXTURE_2D);
        glColor4f(1, 1, 1, 1);
    }
    int force_always = me->vp_logo && fi.normal && !getenv("RAZOR_SHIM_LOGO_DEPTH_OFF");
    if (force_always) glDepthFunc(GL_ALWAYS);
    glDrawElements(gl_primitive(type), primitive_vertices(type, count),
                   itype, idx);
    if (force_always) glDepthFunc(gl_compare(me->render_states[23]));
    if (logo_dbg) {
        int dfunc = 0, dbits = 0, denab = 0, dmask = 0;
        float dclear = -1;
        glGetIntegerv(GL_DEPTH_FUNC, &dfunc);
        glGetIntegerv(GL_DEPTH_BITS, &dbits);
        glGetIntegerv(GL_DEPTH_WRITEMASK, &dmask);
        glGetBooleanv(GL_DEPTH_TEST, (GLboolean *)&denab);
        glGetFloatv(GL_DEPTH_CLEAR_VALUE, &dclear);
        LOG("d3d8", "LOGO glerr=%#x GL depth func=%#x bits=%d test=%d mask=%d clear=%f",
            glGetError(), dfunc, dbits, denab, dmask, dclear);
        if (getenv("RAZOR_SHIM_LOGO_DEPTH")) {
            int vp[4] = {0}, sc[4] = {0}, sc_on = 0;
            float dr[2] = {-1, -1}, zpx = -2;
            glGetIntegerv(GL_VIEWPORT, vp);
            glGetIntegerv(GL_SCISSOR_BOX, sc);
            glGetBooleanv(GL_SCISSOR_TEST, (GLboolean *)&sc_on);
            glGetFloatv(GL_DEPTH_RANGE, dr);
            glReadPixels(100, 200, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &zpx);
            unsigned char cpx[4] = {0};
            glReadPixels(100, 200, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, cpx);
            LOG("d3d8", "LOGO vp=%d,%d,%d,%d scissor=%d,%d,%d,%d on=%d range=%f,%f z=%f rgba=%u,%u,%u,%u",
                vp[0], vp[1], vp[2], vp[3], sc[0], sc[1], sc[2], sc[3], sc_on,
                dr[0], dr[1], zpx, cpx[0], cpx[1], cpx[2], cpx[3]);
        }
    }
    if (logo_dbg && getenv("RAZOR_SHIM_LOGO_NOZ")) glEnable(GL_DEPTH_TEST);
    if (logo_dbg && getenv("RAZOR_SHIM_LOGO_ALWAYS")) glDepthFunc(GL_LEQUAL);
    disable_arrays(&fi);
    LOG("d3d8", "DrawIndexedPrimitiveUP type=%u count=%u fvf=%#x stride=%u idx=%u",
        type, count, me->fvf, stride, idxfmt);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_get_front_buffer(dev_obj *me, void *surface)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_get_render_target(dev_obj *me, void **out)
{
    SHIM_ENTER(); if (out) *out = NULL; SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_get_depth_stencil(dev_obj *me, void **out)
{
    SHIM_ENTER(); if (out) *out = NULL; SHIM_LEAVE(); return 0;
}
static LONG WINAPI dev_set_render_target(dev_obj *me, void *target, void *z)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0;
}

static void *dev_vtable[DEV8_VTABLE_SIZE];

static LONG WINAPI d3d_create_device(d3d_obj *me, DWORD adapter, DWORD type, HWND hwnd,
                                     DWORD behavior, void *pp, void **out)
{
    SHIM_ENTER();
    extern void *user32_get_sdl_window(HWND hwnd);
    g_com_kind = "device";
    dev_obj *dev = calloc(1, sizeof(*dev));
    mat_identity(dev->world);
    mat_identity(dev->view);
    mat_identity(dev->proj);
    for (int i = 0; i < 8; i++) mat_identity(dev->texmat[i]);
    /* D3D8 defaults: stage 0 selects the texture; stages 1-7 are disabled. */
    dev->stage_state[0][1] = D3DTOP_SELECTARG1_D8;
    dev->stage_state[0][2] = D3DTA_TEXTURE_D8;
    dev->stage_state[0][3] = D3DTA_CURRENT_D8;
    dev->stage_state[0][4] = D3DTOP_SELECTARG1_D8;
    dev->stage_state[0][5] = D3DTA_TEXTURE_D8;
    for (int i = 1; i < 8; i++) dev->stage_state[i][1] = D3DTOP_DISABLE_D8;
    /* D3D8 leaves fixed-function lighting enabled by default.  Without this
     * Razor's sun light was ignored and only the baked texture/emissive
     * shading remained.  The default material also has a white ambient
     * component. */
    dev->render_states[137] = TRUE; /* D3DRS_LIGHTING */
    color_from_dword(0x00000000, dev->ambient);
    color_from_dword(0xffffffff, dev->mat_diffuse);
    color_from_dword(0xffffffff, dev->mat_ambient);
    color_from_dword(0x00000000, dev->mat_specular);
    color_from_dword(0x00000000, dev->mat_emissive);
    dev->vtbl = malloc(sizeof(void *) * DEV8_VTABLE_SIZE);
    memcpy(dev->vtbl, dev_vtable, sizeof(void *) * DEV8_VTABLE_SIZE);
    dev->ref = 1;
    dev->d3d = me;
    /* D3DPRESENT_PARAMETERS: BackBufferWidth @0, BackBufferHeight @4. */
    if (pp) {
        dev->width = ((DWORD *)pp)[0];
        dev->height = ((DWORD *)pp)[1];
    }
    if (!dev->width) dev->width = 640;
    if (!dev->height) dev->height = 480;
    dev->window = (SDL_Window *)user32_get_sdl_window(hwnd);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    if (dev->window) dev->gl = SDL_GL_CreateContext(dev->window);
    if (!dev->gl) LOG("d3d8", "SDL_GL_CreateContext failed: %s", SDL_GetError());
    else {
        glViewport(0, 0, dev->width, dev->height);
        glEnable(GL_DEPTH_TEST);
        glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glClearColor(0, 0, 0, 1);
        if (getenv("RAZOR_SHIM_FPS_LOG")) {
            fprintf(stderr, "[d3d8] GL_RENDERER=%s GL_VERSION=%s\n",
                    (const char *)glGetString(GL_RENDERER),
                    (const char *)glGetString(GL_VERSION));
            fflush(stderr);
        }
    }
    if (out) *out = dev;
    LOG("d3d8", "CreateDevice hwnd=%p gl=%p", hwnd, dev->gl);
    SHIM_LEAVE();
    return 0;
}

/* ---------------- entry point ---------------- */
static void *WINAPI Direct3DCreate8(DWORD sdk)
{
    SHIM_ENTER();
    d3d_obj *me = calloc(1, sizeof(*me));
    me->vtbl = d3d_vtable;
    me->ref = 1;
    LOG("d3d8", "Direct3DCreate8(sdk=%u)", sdk);
    SHIM_LEAVE();
    return me;
}

void d3d8_init(void)
{
    memcpy(d3d_vtable, d3d8_vtbl, sizeof(d3d_vtable));
    d3d_vtable[0] = (void *)d3d_query_interface;
    d3d_vtable[1] = (void *)d3d_addref;
    d3d_vtable[2] = (void *)d3d_release;
    d3d_vtable[4] = (void *)d3d_get_adapter_count;
    d3d_vtable[5] = (void *)d3d_get_adapter_identifier;
    d3d_vtable[6] = (void *)d3d_get_adapter_mode_count;
    d3d_vtable[7] = (void *)d3d_enum_adapter_modes;
    d3d_vtable[8] = (void *)d3d_get_display_mode;
    d3d_vtable[9] = (void *)d3d_check_device;
    d3d_vtable[10] = (void *)d3d_check_format;
    d3d_vtable[13] = (void *)d3d_get_device_caps;
    d3d_vtable[14] = (void *)d3d_get_adapter_monitor;
    d3d_vtable[15] = (void *)d3d_create_device;

    memcpy(dev_vtable, dev8_vtbl, sizeof(dev_vtable));
    dev_vtable[0] = (void *)dev_query_interface;
    dev_vtable[1] = (void *)dev_addref;
    dev_vtable[2] = (void *)dev_release;
    dev_vtable[4] = (void *)dev_get_available_texture_mem;
    dev_vtable[7] = (void *)dev_get_device_caps;
    dev_vtable[8] = (void *)dev_get_display_mode;
    dev_vtable[14] = (void *)dev_reset;
    dev_vtable[15] = (void *)dev_present;
    dev_vtable[20] = (void *)dev_create_texture;
    dev_vtable[27] = (void *)dev_create_image_surface;
    dev_vtable[30] = (void *)dev_get_front_buffer;
    dev_vtable[31] = (void *)dev_set_render_target;
    dev_vtable[32] = (void *)dev_get_render_target;
    dev_vtable[33] = (void *)dev_get_depth_stencil;
    dev_vtable[34] = (void *)dev_begin_scene;
    dev_vtable[35] = (void *)dev_end_scene;
    dev_vtable[36] = (void *)dev_clear;
    dev_vtable[37] = (void *)dev_set_transform;
    dev_vtable[40] = (void *)dev_set_viewport;
    dev_vtable[42] = (void *)dev_set_material;
    dev_vtable[44] = (void *)dev_set_light;
    dev_vtable[46] = (void *)dev_light_enable;
    dev_vtable[50] = (void *)dev_set_render_state;
    dev_vtable[60] = (void *)dev_get_texture;
    dev_vtable[61] = (void *)dev_set_texture;
    dev_vtable[62] = (void *)dev_get_texture_stage_state;
    dev_vtable[63] = (void *)dev_set_texture_stage_state;
    dev_vtable[64] = (void *)dev_validate_device;
    dev_vtable[72] = (void *)dev_draw_primitive_up;
    dev_vtable[73] = (void *)dev_draw_indexed_up;
    dev_vtable[76] = (void *)dev_set_vertex_shader;

    memset(tex_vtable, 0, sizeof(tex_vtable));
    tex_vtable[0] = (void *)tex_query;
    tex_vtable[1] = (void *)tex_addref;
    tex_vtable[2] = (void *)tex_release;
    tex_vtable[3] = (void *)tex_get_device;
    tex_vtable[4] = (void *)tex_stub4;
    tex_vtable[5] = (void *)tex_stub3;
    tex_vtable[6] = (void *)tex_stub1;
    tex_vtable[7] = (void *)tex_stub1;
    tex_vtable[8] = (void *)tex_stub0;
    tex_vtable[9] = (void *)tex_stub0;
    tex_vtable[10] = (void *)tex_stub0;
    tex_vtable[11] = (void *)tex_stub1;  /* SetLOD */
    tex_vtable[12] = (void *)tex_stub0;  /* GetLOD */
    tex_vtable[13] = (void *)tex_get_level_count;
    tex_vtable[14] = (void *)tex_get_level_desc;
    tex_vtable[15] = (void *)tex_get_surface_level;
    tex_vtable[16] = (void *)tex_lock_rect;
    tex_vtable[17] = (void *)tex_unlock_rect;
    tex_vtable[18] = (void *)tex_stub1;  /* AddDirtyRect */

    memset(surf_vtable, 0, sizeof(surf_vtable));
    surf_vtable[0] = (void *)surf_query;
    surf_vtable[1] = (void *)surf_addref;
    surf_vtable[2] = (void *)surf_release;
    surf_vtable[3] = (void *)surf_get_device;
    surf_vtable[4] = (void *)tex_stub4;
    surf_vtable[5] = (void *)tex_stub3;
    surf_vtable[6] = (void *)tex_stub1;
    surf_vtable[7] = (void *)tex_stub2;
    surf_vtable[8] = (void *)surf_get_desc;
    surf_vtable[9] = (void *)surf_lock_rect;
    surf_vtable[10] = (void *)surf_unlock_rect;

    registry_add("D3D8.dll", "Direct3DCreate8", (shim_fn_t)Direct3DCreate8);
}
