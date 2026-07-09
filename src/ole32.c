/* OLE32 shims (COM initialisation only). */
#include "shim.h"

static LONG WINAPI CoInitialize(void *reserved)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0; /* S_OK */
}
static void WINAPI CoUninitialize(void) { }
