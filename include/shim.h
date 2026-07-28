/*
 * Razor native runtime -- shared declarations.
 *
 * The game binary is an unmodified PE32 image.  We map it at its preferred
 * base, rewrite its IAT to point at native 32-bit Linux shim functions and
 * run the x86 code directly in this process.  No Wine, no emulation.
 */
#ifndef SHIM_H
#define SHIM_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Game code follows the MSVC stack convention, which does not guarantee the
 * 16-byte alignment SDL/glibc expect.  force_align_arg_pointer realigns on
 * entry to every shim so native libraries can use aligned SSE operations. */
#define WINAPI __attribute__((stdcall,force_align_arg_pointer))
#define CALLBACK WINAPI

typedef uint8_t   BYTE;
typedef uint16_t  WORD;
typedef unsigned int UINT;
typedef uint32_t  DWORD;
typedef int32_t   LONG;
typedef int       BOOL;
typedef char      CHAR;
typedef unsigned short WCHAR;
typedef void     *HANDLE;
typedef HANDLE    HWND;
typedef HANDLE    HINSTANCE;
typedef HANDLE    HMODULE;
typedef HANDLE    HDC;
typedef HANDLE    HGDIOBJ;
typedef HANDLE    HICON;
typedef HANDLE    HCURSOR;
typedef HANDLE    HMENU;
typedef HANDLE    HKEY;
typedef DWORD     COLORREF;
typedef LONG      LRESULT;
typedef DWORD     WPARAM;
typedef LONG      LPARAM;

typedef struct tagRECT { LONG left, top, right, bottom; } RECT;
typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct tagSIZE { LONG cx, cy; } SIZE;

typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; } u;
    int64_t QuadPart;
} LARGE_INTEGER;

typedef struct _FILETIME { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define NULL_HANDLE ((HANDLE)0)

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */
extern int shim_verbose;
void shim_log_init(void);
void shim_log(const char *tag, const char *fmt, ...);
#define LOG(tag, ...) do { if (shim_verbose) shim_log(tag, __VA_ARGS__); } while (0)
#define TRACE(...) LOG("trace", __VA_ARGS__)
#define FIXME(...) shim_log("FIXME", __VA_ARGS__)

/* ------------------------------------------------------------------ */
/* Windows segment handling                                            */
/*                                                                     */
/* Game code expects fs:[0] (SEH), fs:[0x18] (TEB), fs:[0x30] (PEB).    *
 * glibc owns %fs for its own TLS, so shims switch %fs to the game TEB  *
 * selector on entry and restore the glibc selector on exit.           */
/* ------------------------------------------------------------------ */
void rtl_init_thread(void);          /* install a fresh TEB for this thread */
void rtl_set_game_fs(void);          /* switch %fs to the game TEB */
void rtl_set_glibc_fs(void);         /* switch %fs back to glibc TLS */
unsigned short rtl_current_fs(void);
void rtl_set_fs(unsigned short sel);
void *rtl_teb(void);
void *rtl_peb(void);
void rtl_set_stack(void *low, size_t size);
void rtl_set_last_error(DWORD e);
DWORD rtl_get_last_error(void);

/*
 * Shim bodies use libc and therefore need glibc's %fs.  The game's %fs is
 * saved on entry and restored on exit.  Before invoking a game callback use
 * GAME_FS_ON(), and GAME_FS_OFF() afterwards.
 */
#define SHIM_ENTER() \
    unsigned short __game_fs__ = rtl_current_fs(); \
    rtl_set_glibc_fs()
#define SHIM_LEAVE() rtl_set_fs(__game_fs__)
#define GAME_FS_ON() \
    unsigned short __saved_fs__ = rtl_current_fs(); \
    rtl_set_game_fs()
#define GAME_FS_OFF() rtl_set_fs(__saved_fs__)

/* ------------------------------------------------------------------ */
/* shim registry                                                        */
/* ------------------------------------------------------------------ */
typedef void (*shim_fn_t)(void);
void registry_init(void);
void registry_add(const char *dll, const char *name, shim_fn_t fn);
void registry_add_ordinal(const char *dll, DWORD ord, shim_fn_t fn);
shim_fn_t registry_find(const char *dll, const char *name);
shim_fn_t registry_find_ordinal(const char *dll, DWORD ord);
HMODULE registry_module(const char *dll);
const char *registry_module_name(HMODULE mod);

#define REGISTER(dll, name) \
    static void __reg_##dll##_##name(void) __attribute__((constructor(101))); \
    static void __reg_##dll##_##name(void) { registry_add(#dll, #name, (shim_fn_t)name); }

/* ------------------------------------------------------------------ */
/* helper functions                                                     */
/* ------------------------------------------------------------------ */
char *win_path(const char *path);     /* malloc'd host path */
void shim_sleep_ms(DWORD ms);
DWORD shim_tick_count(void);
LONG dsound_co_create_instance(const void *clsid, const void *iid, void **out);

/* global state shared between shim modules */
extern char g_bin_dir[4096];
extern char g_game_dir[4096];
extern HWND g_main_hwnd;

#endif
