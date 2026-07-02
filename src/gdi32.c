/* GDI32 shims -- the game only asks for stock objects. */
#include "shim.h"

static HGDIOBJ WINAPI GetStockObject(int index)
{
    SHIM_ENTER();
    /* Windows stock object indices map neatly to small fake handles. */
    HGDIOBJ r = (HGDIOBJ)(uintptr_t)(index + 1);
    SHIM_LEAVE();
    return r;
}

void gdi32_init(void)
{
    registry_add("GDI32.dll", "GetStockObject", (shim_fn_t)GetStockObject);
}
