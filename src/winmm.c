/* WINMM shims: mixer queries and MCI commands.  Audio itself is handled by
 * the DirectSound shim, so the mixer reports no devices and MCI is a no-op. */
#include "shim.h"

#define MMSYSERR_NOERROR 0

