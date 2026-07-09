/* OLE32 shims (COM initialisation only). */
#include "shim.h"

static LONG WINAPI CoInitialize(void *reserved)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0; /* S_OK */
}
static void WINAPI CoUninitialize(void) { }
static LONG WINAPI CoCreateInstance(const void *clsid, void *outer, DWORD ctx,
                                    const void *iid, void **out)
{
    SHIM_ENTER();
    (void)outer; (void)ctx;
    LONG r;
    if (out) *out = NULL;
    r = dsound_co_create_instance(clsid, iid, out);
    SHIM_LEAVE(); return r;
}

void ole32_init(void)
{
    registry_add("OLE32.dll", "CoInitialize", (shim_fn_t)CoInitialize);
    registry_add("OLE32.dll", "CoUninitialize", (shim_fn_t)CoUninitialize);
    registry_add("OLE32.dll", "CoCreateInstance", (shim_fn_t)CoCreateInstance);
}
