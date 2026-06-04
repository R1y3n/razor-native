/* USER32 shims: windows, messages and input events via SDL2. */
#define _GNU_SOURCE
#include "shim.h"
#include <SDL2/SDL.h>
#include <ctype.h>

typedef DWORD (CALLBACK *WNDPROC)(HWND, DWORD, WPARAM, LPARAM);
typedef unsigned short ATOM;
typedef unsigned int UINT;
typedef intptr_t LONG_PTR;

#define WM_CREATE        0x0001
