/* WINMM shims: mixer queries and MCI commands.  Audio itself is handled by
 * the DirectSound shim, so the mixer reports no devices and MCI is a no-op. */
#include "shim.h"

#define MMSYSERR_NOERROR 0

static UINT WINAPI mixerGetNumDevs(void) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static UINT WINAPI mixerOpen(void *phmx, UINT idx, HWND hwnd, DWORD flags, DWORD cb, void *param)
{
    SHIM_ENTER(); if (phmx) *(void **)phmx = NULL; SHIM_LEAVE(); return MMSYSERR_NOERROR;
}
static UINT WINAPI mixerClose(void *h) { SHIM_ENTER(); SHIM_LEAVE(); return MMSYSERR_NOERROR; }
static UINT WINAPI mixerGetDevCapsA(uintptr_t h, void *caps, UINT size)
{
    SHIM_ENTER(); if (caps) memset(caps, 0, size); SHIM_LEAVE(); return MMSYSERR_NOERROR;
}
static UINT WINAPI mixerGetLineInfoA(void *h, void *line, DWORD flags)
{
    SHIM_ENTER(); if (line) memset(line, 0, 100); SHIM_LEAVE(); return 2; /* MMSYSERR_NOTSUPPORTED */
}
static UINT WINAPI mixerGetLineControlsA(void *h, void *ctrl, DWORD flags)
{
    SHIM_ENTER(); if (ctrl) memset(ctrl, 0, 100); SHIM_LEAVE(); return 2;
}
static UINT WINAPI mixerGetControlDetailsA(void *h, void *detail, DWORD flags)
{
    SHIM_ENTER(); if (detail) memset(detail, 0, 64); SHIM_LEAVE(); return 2;
}
static DWORD WINAPI mciSendCommandA(UINT device, UINT msg, DWORD flags, uintptr_t param)
{
    SHIM_ENTER();
    TRACE("mciSendCommandA(dev=%u,msg=%#x,flags=%#x,param=%p)", device, msg, flags,
          (void *)param);
    if (getenv("RAZOR_SHIM_MCI_LOG") && param) {
        const uint32_t *w = (const uint32_t *)param;
        LOG("mci", "  param[0..5]=%08x %08x %08x %08x %08x %08x",
            w[0], w[1], w[2], w[3], w[4], w[5]);
        /* MCI_OPEN_PARMS carries element-name and alias string pointers. */
        if (msg == 0x803) {
            for (int i = 2; i <= 4; i++) {
                uint32_t p = w[i];
                if (p > 0x10000 && p < 0xffff0000)
                    LOG("mci", "  str[%d]=%p '%s'", i, (void *)p, (const char *)p);
            }
        }
    }
    SHIM_LEAVE(); return MMSYSERR_NOERROR;
}

void winmm_init(void)
{
    registry_add("WINMM.dll", "mixerGetNumDevs", (shim_fn_t)mixerGetNumDevs);
    registry_add("WINMM.dll", "mixerOpen", (shim_fn_t)mixerOpen);
    registry_add("WINMM.dll", "mixerClose", (shim_fn_t)mixerClose);
    registry_add("WINMM.dll", "mixerGetDevCapsA", (shim_fn_t)mixerGetDevCapsA);
    registry_add("WINMM.dll", "mixerGetLineInfoA", (shim_fn_t)mixerGetLineInfoA);
    registry_add("WINMM.dll", "mixerGetLineControlsA", (shim_fn_t)mixerGetLineControlsA);
    registry_add("WINMM.dll", "mixerGetControlDetailsA", (shim_fn_t)mixerGetControlDetailsA);
    registry_add("WINMM.dll", "mciSendCommandA", (shim_fn_t)mciSendCommandA);
}
