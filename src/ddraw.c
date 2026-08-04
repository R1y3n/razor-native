/* DirectDraw shims.  D3D8 is the renderer; DirectDraw is used by the game for
 * adapter enumeration, a primary surface and capability checks.
 *
 * Every vtable entry must be a stdcall function with exactly the argument
 * count the game pushes.  A wrong count leaves (or eats) stack words and
 * corrupts the caller's frame, which is much worse than a stubbed result.
 */
#include "shim.h"

/* Generic stubs with fixed arities.  A is the COM `this` pointer.  The unique
 * volatile store keeps -fipa-icf from merging these differently-sized stubs. */
static volatile LONG dd_stub_mark;
#define DD_STUB(n, args) \
    static LONG WINAPI dd_stub##n args \
    { SHIM_ENTER(); dd_stub_mark = (n); SHIM_LEAVE(); return 0; }

DD_STUB(0, (void *a))
DD_STUB(1, (void *a, DWORD b))
DD_STUB(2, (void *a, DWORD b, DWORD c))
DD_STUB(3, (void *a, DWORD b, DWORD c, DWORD d))
DD_STUB(4, (void *a, DWORD b, DWORD c, DWORD d, DWORD e))
DD_STUB(5, (void *a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f))
DD_STUB(6, (void *a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g))
DD_STUB(7, (void *a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h))
DD_STUB(8, (void *a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h, DWORD i))

static void *stub_by_arity(unsigned n)
{
    switch (n) {
    case 0: return (void *)dd_stub0;
    case 1: return (void *)dd_stub1;
    case 2: return (void *)dd_stub2;
    case 3: return (void *)dd_stub3;
    case 4: return (void *)dd_stub4;
    case 5: return (void *)dd_stub5;
    case 6: return (void *)dd_stub6;
    case 7: return (void *)dd_stub7;
    default: return (void *)dd_stub8;
    }
}

static LONG WINAPI dd_query(void *me, void *iid, void **out)
{
    SHIM_ENTER(); if (out) *out = me; SHIM_LEAVE(); return 0; /* S_OK */
}
static DWORD WINAPI dd_addref(void *me) { (void)me; return 1; }
static DWORD WINAPI dd_release(void *me) { (void)me; return 0; }

/* IDirectDraw vtable: method -> explicit argument count (this excluded). */
static const unsigned dd_arity[23] = {
    2, /* 00 QueryInterface */
    0, /* 01 AddRef */
    0, /* 02 Release */
    0, /* 03 Compact */
    2, /* 04 CreateClipper */
    3, /* 05 CreatePalette */
    3, /* 06 CreateSurface */
    2, /* 07 DuplicateSurface */
    4, /* 08 EnumDisplayModes */
    4, /* 09 EnumSurfaces */
    0, /* 10 FlipToGDISurface */
    2, /* 11 GetCaps */
    1, /* 12 GetDisplayMode */
    2, /* 13 GetFourCCCodes */
    1, /* 14 GetGDISurface */
    1, /* 15 GetMonitorFrequency */
    1, /* 16 GetScanLine */
    1, /* 17 GetVerticalBlankStatus */
    1, /* 18 Initialize */
    0, /* 19 RestoreDisplayMode */
    2, /* 20 SetCooperativeLevel */
    3, /* 21 SetDisplayMode */
    2, /* 22 WaitForVerticalBlank */
};

/* IDirectDrawSurface vtable (DirectDraw 1/2). */
static const unsigned dds_arity[36] = {
    2, 0, 0, 1, 1, 5, 2, 5, 1, 2, 3, 2, 2, 1, 1, 1, 2, 1, 1,
    2, 1, 2, 1, 2, 1, 5, 1, 1, 2, 2, 2, 1, 2, 8, 1, 2
};

typedef struct { void **vtbl; } dd_obj;

static void *dd_vtbl[23];
static void *dds_vtbl[36];
static void *ddc_vtbl[9];       /* clipper/palette are only released */

static dd_obj *make_obj(void **vtbl)
{
    dd_obj *o = calloc(1, sizeof(*o));
    o->vtbl = vtbl;
    return o;
}

static LONG WINAPI dd_create_clipper(void *me, DWORD flags, void **out, void *outer)
{
    (void)me; (void)flags; (void)outer;
    SHIM_ENTER();
    if (out) *out = make_obj(ddc_vtbl);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dd_create_palette(void *me, DWORD flags, void *table,
                                     void **out, void *outer)
{
    (void)me; (void)flags; (void)table; (void)outer;
    SHIM_ENTER();
    if (out) *out = make_obj(ddc_vtbl);
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI dd_create_surface(void *me, void *desc, void **out, void *outer)
{
    (void)me; (void)desc; (void)outer;
    SHIM_ENTER();
    if (out) *out = make_obj(dds_vtbl);
    SHIM_LEAVE(); return 0;
}

static void make_vtables(void)
{
    for (unsigned i = 0; i < 23; i++)
        dd_vtbl[i] = stub_by_arity(dd_arity[i]);
    dd_vtbl[0] = (void *)dd_query;
    dd_vtbl[1] = (void *)dd_addref;
    dd_vtbl[2] = (void *)dd_release;
    dd_vtbl[4] = (void *)dd_create_clipper;
    dd_vtbl[5] = (void *)dd_create_palette;
    dd_vtbl[6] = (void *)dd_create_surface;

    for (unsigned i = 0; i < 36; i++)
        dds_vtbl[i] = stub_by_arity(dds_arity[i]);
    dds_vtbl[0] = (void *)dd_query;
    dds_vtbl[1] = (void *)dd_addref;
    dds_vtbl[2] = (void *)dd_release;

    for (unsigned i = 0; i < 9; i++)
        ddc_vtbl[i] = stub_by_arity(i == 3 ? 0 : 1);
    ddc_vtbl[0] = (void *)dd_query;
    ddc_vtbl[1] = (void *)dd_addref;
    ddc_vtbl[2] = (void *)dd_release;
}

static LONG WINAPI DirectDrawCreate(void *guid, void **out, void *outer)
{
    (void)guid; (void)outer;
    SHIM_ENTER();
    if (out) *out = make_obj(dd_vtbl);
    LOG("ddraw", "DirectDrawCreate");
    SHIM_LEAVE(); return 0; /* DD_OK */
}
static LONG WINAPI DirectDrawCreateEx(void *guid, void **out, void *iid, void *outer)
{
    return DirectDrawCreate(guid, out, outer);
}
static LONG WINAPI DirectDrawEnumerateA(void *cb, void *ctx)
{
    (void)cb; (void)ctx;
    SHIM_ENTER(); SHIM_LEAVE(); return 0;
}

void ddraw_init(void)
{
    make_vtables();
    registry_add("DDRAW.dll", "DirectDrawCreate", (shim_fn_t)DirectDrawCreate);
    registry_add("DDRAW.dll", "DirectDrawCreateEx", (shim_fn_t)DirectDrawCreateEx);
    registry_add("DDRAW.dll", "DirectDrawEnumerateA", (shim_fn_t)DirectDrawEnumerateA);
}
