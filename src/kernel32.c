/* Win32 KERNEL32 shims implemented on top of the native 32-bit C library. */
#define _GNU_SOURCE
#include "shim.h"
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <wchar.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>

#define STD_INPUT_HANDLE_V (-10)
typedef DWORD LCID;

static int wstrlen16(const WCHAR *s) { int n = 0; while (s[n]) n++; return n; }

/* ---------------- Win32 structures ---------------- */
typedef struct {
    DWORD dwLowDateTime, dwHighDateTime;
} FT;

typedef struct {
    DWORD dwFileAttributes;
    FT ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
    DWORD dwReserved0, dwReserved1;
    CHAR cFileName[260];
    CHAR cAlternateFileName[14];
} WIN32_FIND_DATAA;

typedef struct {
    DWORD dwSize, dwVersion, dwRevision;
    CHAR szCSDVersion[128];
} OSVERSIONINFOA;

typedef struct {
    DWORD dwLength, dwMemoryLoad;
    DWORD dwTotalPhys, dwAvailPhys, dwTotalPageFile, dwAvailPageFile;
    DWORD dwTotalVirtual, dwAvailVirtual;
} MEMORYSTATUS;

typedef struct {
    DWORD dwSize, dwTimeFormat, dwTimeZone;
    CHAR szTimeFormat[80];
} TIMEFORMATINFO;

typedef struct {
    LONG bias;
    WCHAR standardName[32], daylightName[32];
    SYSTEMTIME standardDate, daylightDate;
    LONG daylightBias;
} TIME_ZONE_INFORMATION;

typedef struct {
    DWORD cb;
    char *lpReserved, *lpDesktop, *lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
    WORD wShowWindow, cbReserved2;
    BYTE *lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOA;

#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_NO_MORE_FILES 18
#define ERROR_INVALID_PARAMETER 87
#define ERROR_ALREADY_EXISTS 183
#define ERROR_INSUFFICIENT_BUFFER 122

#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define FILE_TYPE_UNKNOWN 0
#define FILE_TYPE_DISK 1
#define FILE_TYPE_CHAR 2
#define FILE_TYPE_PIPE 3

#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 258
#define WAIT_FAILED ((DWORD)-1)

#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_RELEASE 0x8000
#define PAGE_READWRITE 0x04

#define CP_ACP 0
#define CP_OEMCP 1
#define CP_UTF8 65001

/* ---------------- state ---------------- */
static char g_cmdline[4096] = "Razor.exe";
static WCHAR g_unicode_cmdline[4096];
void kernel32_set_command_line(const char *s);

typedef struct { DWORD index; void *ptr; size_t size; } heap_block;
typedef struct valloc_block { void *base; size_t size; struct valloc_block *next; } valloc_block;
static heap_block *heaps = NULL;
static valloc_block *valocs = NULL;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    int fd;
    char *path;
} file_obj;
#define MAX_FILES 256
static file_obj *files[MAX_FILES];

typedef struct find_ctx {
    DIR *dir;
    char base[PATH_MAX];
    char pattern[PATH_MAX];
    char next_name[260];
    int has_next;
} find_ctx;

/* generic waitable objects */
enum obj_kind { OBJ_EVENT, OBJ_MUTEX, OBJ_THREAD };
typedef struct wait_obj {
    enum obj_kind kind;
    pthread_mutex_t m;
    pthread_cond_t cv;
    int signaled;
    int manual;
    int owner;              /* for mutexes: pthread_t-ish token */
    DWORD owner_tid;
    int recursion;
    pthread_t thread;       /* for threads */
    void *proc;             /* game thread entry point */
    void *param;            /* game thread parameter */
    DWORD exit_code;
    int joined;
    struct wait_obj *next;
} wait_obj;
static wait_obj *objects = NULL;

typedef struct { pthread_mutex_t m; int inited; } cs_obj;
typedef struct cs_map { void *key; cs_obj cs; struct cs_map *next; } cs_map;
static cs_map *css = NULL;

static DWORD volatile g_tls_next = 0;
static __thread DWORD g_tls_slots[64];
static DWORD (WINAPI *g_unhandled)(void *) = NULL;

static void *tid_token(void) { return (void *)(uintptr_t)pthread_self(); }

static wait_obj *obj_from_handle(HANDLE h)
{
    uintptr_t v = (uintptr_t)h;
    if (v < 0x10000) return NULL;
    return (wait_obj *)v;
}

static file_obj *file_from_handle(HANDLE h)
{
    intptr_t v = (intptr_t)h;
    if (v == -10) v = 0;
    else if (v == -11) v = 1;
    else if (v == -12) v = 2;
    else if (v >= 0 && v < MAX_FILES && files[v]) return files[v];
    else return NULL;
}

static int handle_to_fd(HANDLE h)
{
    intptr_t v = (intptr_t)h;
    if (v == -10) return 0;
    if (v == -11) return 1;
    if (v == -12) return 2;
    file_obj *f = file_from_handle(h);
    return f ? f->fd : -1;
}

static void FILETIME_from_time(FT *ft, time_t t)
{
    int64_t v = (int64_t)t * 10000000LL + 116444736000000000LL;
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

/* ---------------- command line / startup ---------------- */
void kernel32_set_command_line(const char *s)
{
    snprintf(g_cmdline, sizeof(g_cmdline), "%s", s);
    size_t n = 0;
    for (const char *p = s; *p && n + 2 < sizeof(g_unicode_cmdline); p++)
        g_unicode_cmdline[n++] = (WCHAR)(unsigned char)*p;
    g_unicode_cmdline[n++] = 0;
    g_unicode_cmdline[n] = 0;
}

/* ---------------- heap / virtual memory ---------------- */
static HANDLE WINAPI HeapCreate(DWORD flags, size_t initial, size_t max)
{
    SHIM_ENTER();
    heap_block *h = calloc(1, sizeof(*h));
    h->index = 0xbadbad00;
    SHIM_LEAVE();
    return (HANDLE)h;
}

static BOOL WINAPI HeapDestroy(HANDLE h)
{
    SHIM_ENTER();
    SHIM_LEAVE();
    return TRUE;
}

static void *WINAPI HeapAlloc(HANDLE h, DWORD flags, size_t size)
{
    SHIM_ENTER();
    void *p = NULL;
    if (size == 0) size = 1;
    size_t total = (size + 15) & ~15u;
    DWORD *hdr = malloc(total + 16);
    if (hdr) {
        hdr[0] = 0xcafebabe;
        hdr[1] = (DWORD)total;
        p = hdr + 4;
        /* The game's small allocator asks for zeroed control blocks; leaving
         * malloc garbage in them corrupts its free lists and eventually
         * sends a virtual call through a bogus pointer. */
        if (flags & 0x8 /* HEAP_ZERO_MEMORY */) memset(p, 0, size);
    } else rtl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    SHIM_LEAVE();
    return p;
}

static void *WINAPI HeapReAlloc(HANDLE h, DWORD flags, void *ptr, size_t size)
{
    SHIM_ENTER();
    void *out = NULL;
    if (!ptr) { SHIM_LEAVE(); return HeapAlloc(h, flags, size); }
    DWORD *hdr = (DWORD *)ptr - 4;
    if (hdr[0] != 0xcafebabe) { SHIM_LEAVE(); return NULL; }
    size_t old = hdr[1];
    size_t n = (size + 15) & ~15u;
    if (n <= old) {
        out = ptr;
        if ((flags & 0x8) && size < old) memset((char *)ptr + size, 0, old - size);
    } else {
        DWORD *nh = malloc(n + 16);
        if (nh) {
            nh[0] = 0xcafebabe; nh[1] = (DWORD)n;
            memcpy(nh + 4, ptr, old);
            if (flags & 0x8) memset((char *)(nh + 4) + old, 0, n - old);
            free(hdr);
            out = nh + 4;
        }
    }
    SHIM_LEAVE();
    return out;
}

static BOOL WINAPI HeapFree(HANDLE h, DWORD flags, void *ptr)
{
    SHIM_ENTER();
    if (ptr) {
        DWORD *hdr = (DWORD *)ptr - 4;
        if (hdr[0] == 0xcafebabe) free(hdr);
    }
    SHIM_LEAVE();
    return TRUE;
}

static size_t WINAPI HeapSize(HANDLE h, DWORD flags, const void *ptr)
{
    SHIM_ENTER();
    size_t n = 0;
    if (ptr) {
        DWORD *hdr = (DWORD *)ptr - 4;
        if (hdr[0] == 0xcafebabe) n = hdr[1];
    }
    SHIM_LEAVE();
    return n;
}

static void *WINAPI VirtualAlloc(void *addr, size_t size, DWORD type, DWORD prot)
{
    SHIM_ENTER();
    void *p = NULL;
    if (type & MEM_RELEASE) { SHIM_LEAVE(); return NULL; }
    p = mmap(addr, size, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | (addr ? MAP_FIXED_NOREPLACE : 0), -1, 0);
    if (p != MAP_FAILED) {
        pthread_mutex_lock(&g_lock);
        valloc_block *b = malloc(sizeof(*b));
        b->base = p; b->size = size; b->next = NULL;
        if (!valocs) valocs = b;
        else { valloc_block *last = valocs; while (last->next) last = last->next; last->next = b; }
        pthread_mutex_unlock(&g_lock);
    } else p = NULL;
    SHIM_LEAVE();
    return p;
}

static BOOL WINAPI VirtualFree(void *addr, size_t size, DWORD type)
{
    SHIM_ENTER();
    BOOL ok = FALSE;
    if (type & MEM_RELEASE) {
        pthread_mutex_lock(&g_lock);
        valloc_block **pp = &valocs;
        while (*pp && (*pp)->base != addr) pp = &(*pp)->next;
        if (*pp) {
            size = (*pp)->size;
            valloc_block *b = *pp; *pp = b->next; free(b);
            ok = munmap(addr, size) == 0;
        }
        pthread_mutex_unlock(&g_lock);
    } else ok = munmap(addr, size) == 0;
    SHIM_LEAVE();
    return ok;
}

/* ---------------- errors / misc ---------------- */
static DWORD WINAPI GetLastError(void) { SHIM_ENTER(); DWORD e = rtl_get_last_error(); SHIM_LEAVE(); return e; }
static void WINAPI SetLastError(DWORD e) { SHIM_ENTER(); rtl_set_last_error(e); SHIM_LEAVE(); }
static DWORD WINAPI GetTickCount(void) { SHIM_ENTER(); DWORD t = shim_tick_count(); SHIM_LEAVE(); return t; }
static void WINAPI Sleep(DWORD ms) { SHIM_ENTER(); shim_sleep_ms(ms); SHIM_LEAVE(); }

static BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER *f)
{
    SHIM_ENTER();
    f->QuadPart = 1000000;
    SHIM_LEAVE();
    return TRUE;
}

static BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER *c)
{
    SHIM_ENTER();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    c->QuadPart = (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
    SHIM_LEAVE();
    return TRUE;
}

static DWORD WINAPI GetCurrentProcessId(void) { SHIM_ENTER(); DWORD x = getpid(); SHIM_LEAVE(); return x; }
static DWORD WINAPI GetCurrentThreadId(void)
{
    SHIM_ENTER();
    DWORD x = (DWORD)(uintptr_t)syscall(SYS_gettid);
    SHIM_LEAVE();
    return x;
}
static HANDLE WINAPI GetCurrentProcess(void) { SHIM_ENTER(); SHIM_LEAVE(); return (HANDLE)(intptr_t)-1; }
static HANDLE WINAPI GetCurrentThread(void) { SHIM_ENTER(); SHIM_LEAVE(); return (HANDLE)(intptr_t)-2; }

static DWORD WINAPI GetVersion(void)
{
    SHIM_ENTER();
    DWORD v = 0x0a280105; /* Windows XP, 5.1 build 2600 */
    SHIM_LEAVE();
    return v;
}

static BOOL WINAPI GetVersionExA(OSVERSIONINFOA *info)
{
    SHIM_ENTER();
    if (!info || info->dwSize < sizeof(OSVERSIONINFOA)) { SHIM_LEAVE(); return FALSE; }
    info->dwVersion = 5;
    info->dwRevision = 1;
    info->dwSize = sizeof(OSVERSIONINFOA);
    strcpy(info->szCSDVersion, "Service Pack 3");
    SHIM_LEAVE();
    return TRUE;
}

static DWORD WINAPI GetACP(void) { SHIM_ENTER(); SHIM_LEAVE(); return 1252; }
static DWORD WINAPI GetOEMCP(void) { SHIM_ENTER(); SHIM_LEAVE(); return 437; }
static UINT WINAPI GetUserDefaultLCID(void) { SHIM_ENTER(); SHIM_LEAVE(); return 0x0409; }

static void WINAPI GetSystemTime(SYSTEMTIME *st)
{
    SHIM_ENTER();
    time_t t = time(NULL);
    struct tm tm; gmtime_r(&t, &tm);
    st->wYear = tm.tm_year + 1900; st->wMonth = tm.tm_mon + 1;
    st->wDayOfWeek = tm.tm_wday; st->wDay = tm.tm_mday;
    st->wHour = tm.tm_hour; st->wMinute = tm.tm_min;
    st->wSecond = tm.tm_sec; st->wMilliseconds = 0;
    SHIM_LEAVE();
}

static void WINAPI GetLocalTime(SYSTEMTIME *st)
{
    SHIM_ENTER();
    time_t t = time(NULL);
    struct tm tm; localtime_r(&t, &tm);
    st->wYear = tm.tm_year + 1900; st->wMonth = tm.tm_mon + 1;
    st->wDayOfWeek = tm.tm_wday; st->wDay = tm.tm_mday;
    st->wHour = tm.tm_hour; st->wMinute = tm.tm_min;
    st->wSecond = tm.tm_sec; st->wMilliseconds = 0;
    SHIM_LEAVE();
}

static void WINAPI GetSystemTimeAsFileTime(FT *ft)
{
    SHIM_ENTER();
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    FILETIME_from_time(ft, ts.tv_sec);
    ft->dwLowDateTime += (DWORD)(ts.tv_nsec / 100);
    SHIM_LEAVE();
}

static BOOL WINAPI FileTimeToLocalFileTime(const FT *in, FT *out)
{
    SHIM_ENTER();
    *out = *in;
    SHIM_LEAVE();
    return TRUE;
}

static BOOL WINAPI FileTimeToSystemTime(const FT *in, SYSTEMTIME *st)
{
    SHIM_ENTER();
    int64_t v = ((int64_t)in->dwHighDateTime << 32) | in->dwLowDateTime;
    time_t t = (time_t)((v - 116444736000000000LL) / 10000000LL);
    struct tm tm; gmtime_r(&t, &tm);
    st->wYear = tm.tm_year + 1900; st->wMonth = tm.tm_mon + 1;
    st->wDayOfWeek = tm.tm_wday; st->wDay = tm.tm_mday;
    st->wHour = tm.tm_hour; st->wMinute = tm.tm_min;
    st->wSecond = tm.tm_sec; st->wMilliseconds = (WORD)((v / 10000) % 1000);
    SHIM_LEAVE();
    return TRUE;
}

static DWORD WINAPI GetTimeZoneInformation(TIME_ZONE_INFORMATION *tz)
{
    SHIM_ENTER();
    if (tz) { memset(tz, 0, sizeof(*tz)); tz->bias = 0; }
    SHIM_LEAVE();
    return 0; /* TIME_ZONE_ID_UNKNOWN */
}

static int WINAPI GetTimeFormatA(DWORD lcid, DWORD flags, const SYSTEMTIME *st,
                                 const char *format, char *buf, int cch)
{
    SHIM_ENTER();
    struct tm tm = {0};
    if (st) {
        tm.tm_hour = st->wHour; tm.tm_min = st->wMinute; tm.tm_sec = st->wSecond;
    } else { time_t t = time(NULL); localtime_r(&t, &tm); }
    if (!format) format = "%H:%M:%S";
    size_t n = strftime(buf, cch, format, &tm);
    SHIM_LEAVE();
    return (int)n;
}

static int WINAPI GetDateFormatA(DWORD lcid, DWORD flags, const SYSTEMTIME *st,
                                 const char *format, char *buf, int cch)
{
    SHIM_ENTER();
    struct tm tm = {0};
    if (st) {
        tm.tm_year = st->wYear - 1900; tm.tm_mon = st->wMonth - 1;
        tm.tm_mday = st->wDay; tm.tm_wday = st->wDayOfWeek;
    } else { time_t t = time(NULL); localtime_r(&t, &tm); }
    if (!format) format = "%d/%m/%Y";
    size_t n = strftime(buf, cch, format, &tm);
    SHIM_LEAVE();
    return (int)n;
}

/* ---------------- strings / locale ---------------- */
static int WINAPI MultiByteToWideChar(DWORD cp, DWORD flags, const char *src, int len,
                                     WCHAR *dst, int dstlen)
{
    SHIM_ENTER();
    if (len < 0) len = strlen(src);
    int need = 0;
    if (cp == CP_UTF8) {
        for (int i = 0; i < len; ) {
            unsigned char c = src[i];
            int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            if (i + n > len) n = 1;
            i += n; need++;
        }
    } else need = len;
    if (!dst || dstlen <= 0) { SHIM_LEAVE(); return need; }
    int out = 0;
    if (cp == CP_UTF8) {
        for (int i = 0; i < len && out < dstlen; ) {
            unsigned char c = src[i];
            int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            unsigned int cpv = c & (0x7f >> n);
            for (int k = 1; k < n && i + k < len; k++) cpv = (cpv << 6) | (src[i + k] & 0x3f);
            i += n;
            if (cpv > 0xffff && out + 1 < dstlen) {
                cpv -= 0x10000;
                dst[out++] = 0xd800 + (cpv >> 10);
                dst[out++] = 0xdc00 + (cpv & 0x3ff);
            } else dst[out++] = (WCHAR)cpv;
        }
    } else {
        for (int i = 0; i < len && out < dstlen; i++) dst[out++] = (WCHAR)(unsigned char)src[i];
    }
    SHIM_LEAVE();
    return out;
}

static int WINAPI WideCharToMultiByte(DWORD cp, DWORD flags, const WCHAR *src, int len,
                                     char *dst, int dstlen, const char *def, int *used)
{
    SHIM_ENTER();
    if (len < 0) len = wstrlen16(src);
    if (!dst || dstlen <= 0) { SHIM_LEAVE(); return len; }
    int out = 0;
    if (cp == CP_UTF8) {
        for (int i = 0; i < len && out < dstlen; i++) {
            unsigned int c = src[i];
            if (c < 0x80) dst[out++] = c;
            else if (c < 0x800) { dst[out++] = 0xc0 | (c >> 6); if (out < dstlen) dst[out++] = 0x80 | (c & 0x3f); }
            else { dst[out++] = 0xe0 | (c >> 12); if (out < dstlen) dst[out++] = 0x80 | ((c >> 6) & 0x3f); if (out < dstlen) dst[out++] = 0x80 | (c & 0x3f); }
        }
    } else {
        for (int i = 0; i < len && out < dstlen; i++) dst[out++] = (char)(src[i] & 0xff);
    }
    if (used) *used = 0;
    SHIM_LEAVE();
    return out;
}

static int WINAPI lstrcmpA(const char *a, const char *b) { SHIM_ENTER(); int r = strcmp(a, b); SHIM_LEAVE(); return r; }
static DWORD WINAPI lstrlenA(const char *s) { SHIM_ENTER(); DWORD r = (DWORD)strlen(s); SHIM_LEAVE(); return r; }

static int WINAPI CompareStringA(DWORD lcid, DWORD flags, const char *a, int la,
                                 const char *b, int lb)
{
    SHIM_ENTER();
    if (la < 0) la = strlen(a);
    if (lb < 0) lb = strlen(b);
    int n = la < lb ? la : lb;
    int r = 0;
    for (int i = 0; i < n; i++) {
        unsigned char ca = a[i], cb = b[i];
        if (flags & 1) { ca = toupper(ca); cb = toupper(cb); }
        if (ca != cb) { r = ca < cb ? -1 : 1; break; }
    }
    if (!r && la != lb) r = la < lb ? -1 : 1;
    int out = r < 0 ? 1 : r > 0 ? 3 : 2;
    SHIM_LEAVE();
    return out;
}

static int WINAPI CompareStringW(DWORD lcid, DWORD flags, const WCHAR *a, int la,
                                 const WCHAR *b, int lb)
{
    SHIM_ENTER();
    if (la < 0) la = wstrlen16(a);
    if (lb < 0) lb = wstrlen16(b);
    int n = la < lb ? la : lb, r = 0;
    for (int i = 0; i < n; i++) if (a[i] != b[i]) { r = a[i] < b[i] ? -1 : 1; break; }
    if (!r && la != lb) r = la < lb ? -1 : 1;
    int out = r < 0 ? 1 : r > 0 ? 3 : 2;
    SHIM_LEAVE();
    return out;
}

static BOOL WINAPI GetCPInfo(DWORD cp, void *info)
{
    SHIM_ENTER();
    if (info) memset(info, 0, 12);
    SHIM_LEAVE();
    return TRUE;
}
static BOOL WINAPI IsValidCodePage(DWORD cp)
{
    SHIM_ENTER();
    BOOL r = cp == 0 || cp == 1252 || cp == 437 || cp == 65001;
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI IsValidLocale(DWORD lcid, DWORD flags)
{
    SHIM_ENTER(); SHIM_LEAVE(); return lcid == 0x0409;
}
static BOOL WINAPI EnumSystemLocalesA(void *cb, DWORD flags)
{
    SHIM_ENTER();
    if (cb) {
        GAME_FS_ON();
        ((BOOL(WINAPI *)(char *))cb)("en-US");
        GAME_FS_OFF();
    }
    SHIM_LEAVE(); return TRUE;
}
static BOOL WINAPI GetStringTypeA(DWORD lcid, DWORD type, const char *src, int len, WORD *out)
{
    SHIM_ENTER();
    if (len < 0) len = strlen(src);
    for (int i = 0; i < len; i++) out[i] = isalpha((unsigned char)src[i]) ? 0x4000 :
                                          isdigit((unsigned char)src[i]) ? 0x8000 : 0x1000;
    SHIM_LEAVE(); return TRUE;
}
static BOOL WINAPI GetStringTypeW(DWORD type, const WCHAR *src, int len, WORD *out)
{
    SHIM_ENTER();
    if (len < 0) len = wstrlen16(src);
    for (int i = 0; i < len; i++) out[i] = 0x4000;
    SHIM_LEAVE(); return TRUE;
}
static int WINAPI LCMapStringA(DWORD lcid, DWORD flags, const char *src, int len,
                               char *dst, int dstlen)
{
    SHIM_ENTER();
    if (len < 0) len = strlen(src);
    if (dst && dstlen > len) { memcpy(dst, src, len); dst[len] = 0; }
    SHIM_LEAVE(); return len;
}
static int WINAPI LCMapStringW(DWORD lcid, DWORD flags, const WCHAR *src, int len,
                               WCHAR *dst, int dstlen)
{
    SHIM_ENTER();
    if (len < 0) len = wstrlen16(src);
    if (dst && dstlen > len) { memcpy(dst, src, len * 2); dst[len] = 0; }
    SHIM_LEAVE(); return len;
}
static int WINAPI GetLocaleInfoA(DWORD lcid, DWORD lctype, char *buf, int len)
{
    SHIM_ENTER();
    const char *s = "en-US";
    switch (lctype) {
        case 0x1002: s = "en"; break;       /* LOCALE_SISO639LANGNAME */
        case 0x100c: s = "US"; break;       /* LOCALE_SISO3166CTRYNAME */
        case 0x0009: s = ","; break;        /* LOCALE_SLIST */
        case 0x001d: s = "."; break;        /* LOCALE_SDECIMAL */
        case 0x000d: s = "English"; break;
    }
    if (buf && len > 0) { strncpy(buf, s, len); buf[len - 1] = 0; }
    int r = strlen(s) + 1;
    SHIM_LEAVE(); return r;
}
static int WINAPI GetLocaleInfoW(DWORD lcid, DWORD lctype, WCHAR *buf, int len)
{
    SHIM_ENTER();
    char tmp[128]; int n = GetLocaleInfoA(lcid, lctype, tmp, sizeof(tmp));
    if (buf && len > 0) {
        int k = n - 1 < len - 1 ? n - 1 : len - 1;
        for (int i = 0; i < k; i++) buf[i] = (WCHAR)tmp[i];
        buf[k] = 0;
    }
    SHIM_LEAVE(); return n;
}

static DWORD WINAPI FormatMessageA(DWORD flags, const void *src, DWORD msgid, DWORD lang,
                                   char *buf, DWORD size, void *args)
{
    SHIM_ENTER();
    char msg[1024];
    if (flags & 0x1000) /* FROM_SYSTEM */
        snprintf(msg, sizeof(msg), "Windows error %u", msgid);
    else if (flags & 0x2000 && src) /* FROM_STRING */
        snprintf(msg, sizeof(msg), "%s", (const char *)src);
    else msg[0] = 0;
    DWORD n = strlen(msg);
    if (flags & 0x100) { /* FORMAT_MESSAGE_ALLOCATE_BUFFER: buf is char ** */
        char *p = malloc(n + 1);
        if (p) memcpy(p, msg, n + 1);
        if (buf) *(char **)buf = p;
    } else if (buf && size) {
        if (n >= size) n = size - 1;
        memcpy(buf, msg, n);
        buf[n] = 0;
    }
    SHIM_LEAVE(); return n;
}

static void WINAPI LocalFree(void *p) { SHIM_ENTER(); free(p); SHIM_LEAVE(); }

static char *WINAPI lstrcpyA(char *dst, const char *src)
{
    SHIM_ENTER();
    char *r = dst;
    if (dst && src) strcpy(dst, src);
    SHIM_LEAVE(); return r;
}

static void WINAPI GlobalMemoryStatus(void *ms)
{
    SHIM_ENTER();
    if (ms) {
        struct sysinfo si;
        memset(ms, 0, 32);
        *(DWORD *)ms = 32;
        if (sysinfo(&si) == 0) {
            uint64_t total = (uint64_t)si.totalram * si.mem_unit;
            uint64_t avail = (uint64_t)si.freeram * si.mem_unit;
            DWORD *d = ms;
            d[1] = total ? (DWORD)((total - avail) * 100 / total) : 0;
            d[2] = (DWORD)(total >> 10);
            d[3] = (DWORD)(avail >> 10);
            d[4] = d[2]; d[5] = d[3];
            d[6] = 0x7fffffff; d[7] = 0x7ff00000;
        }
    }
    SHIM_LEAVE();
}

static void WINAPI OutputDebugStringA(const char *s) { TRACE("dbg: %s", s ? s : ""); }

/* ---------------- files ---------------- */
static DWORD WINAPI GetFileAttributesA(const char *path)
{
    SHIM_ENTER();
    DWORD r = (DWORD)-1;
    char *p = win_path(path);
    struct stat st;
    if (p && stat(p, &st) == 0) {
        r = S_ISDIR(st.st_mode) ? 0x10 : 0x20;
        if (!(st.st_mode & 0222)) r |= 1;
    }
    TRACE("GetFileAttributesA('%s') -> '%s' = %#lx", path ? path : "(null)",
          p ? p : "(null)", (unsigned long)r);
    free(p);
    SHIM_LEAVE();
    return r;
}

static HANDLE WINAPI CreateFileA(const char *path, DWORD access, DWORD share,
                                 void *security, DWORD disposition, DWORD flags, HANDLE tmpl)
{
    SHIM_ENTER();
    int fd = -1;
    char *p = win_path(path);
    int oflag = 0;
    /* Win32 GENERIC_READ is 0x80000000 and GENERIC_WRITE is 0x40000000;
     * they were reversed here, which opened every .fun archive write-only
     * and made all PAK reads fail even with valid data files present. */
    if (access == 0) oflag = O_RDONLY;
    else if ((access & 0x80000000) && (access & 0x40000000)) oflag = O_RDWR;
    else if (access & 0x80000000) oflag = O_RDONLY;   /* GENERIC_READ */
    else if (access & 0x40000000) oflag = O_WRONLY;   /* GENERIC_WRITE */
    else oflag = O_RDONLY;
    /* CREATE_NEW=1, CREATE_ALWAYS=2, OPEN_EXISTING=3, OPEN_ALWAYS=4,
     * TRUNCATE_EXISTING=5.  The old mapping was off by one and truncated
     * every .fun archive opened with OPEN_EXISTING. */
    switch (disposition) {
        case 1: oflag |= O_CREAT | O_EXCL; break;      /* CREATE_NEW */
        case 2: oflag |= O_CREAT | O_TRUNC; break;     /* CREATE_ALWAYS */
        case 3: break;                                 /* OPEN_EXISTING */
        case 4: oflag |= O_CREAT; break;               /* OPEN_ALWAYS */
        case 5: oflag |= O_TRUNC; break;               /* TRUNCATE_EXISTING */
        default: break;
    }
    if (p) fd = open(p, oflag, 0666);
    free(p);
    if (fd < 0) {
        rtl_set_last_error(errno == ENOENT ? ERROR_FILE_NOT_FOUND : ERROR_ACCESS_DENIED);
        SHIM_LEAVE(); return INVALID_HANDLE_VALUE;
    }
    int slot;
    for (slot = 0; slot < MAX_FILES && files[slot]; slot++) {}
    if (slot == MAX_FILES) { close(fd); SHIM_LEAVE(); return INVALID_HANDLE_VALUE; }
    file_obj *f = calloc(1, sizeof(*f));
    f->fd = fd; f->path = strdup(path ? path : "");
    files[slot] = f;
    HANDLE h = (HANDLE)(intptr_t)slot;
    SHIM_LEAVE();
    return h;
}

static BOOL WINAPI ReadFile(HANDLE h, void *buf, DWORD len, DWORD *got, void *ovl)
{
    SHIM_ENTER();
    int fd = handle_to_fd(h);
    ssize_t n = fd < 0 ? -1 : read(fd, buf, len);
    if (got) *got = n > 0 ? (DWORD)n : 0;
    if (n < 0) rtl_set_last_error(ERROR_INVALID_HANDLE);
    SHIM_LEAVE();
    return n >= 0;
}

static BOOL WINAPI WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *wrote, void *ovl)
{
    SHIM_ENTER();
    int fd = handle_to_fd(h);
    ssize_t n = fd < 0 ? -1 : write(fd, buf, len);
    if (wrote) *wrote = n > 0 ? (DWORD)n : 0;
    SHIM_LEAVE();
    return n >= 0;
}

static DWORD WINAPI SetFilePointer(HANDLE h, LONG dist, LONG *dist_high, DWORD whence)
{
    SHIM_ENTER();
    int fd = handle_to_fd(h);
    int w = whence == FILE_BEGIN ? SEEK_SET : whence == FILE_END ? SEEK_END : SEEK_CUR;
    off_t n = fd < 0 ? (off_t)-1 : lseek(fd, dist, w);
    SHIM_LEAVE();
    return n == (off_t)-1 ? INVALID_SET_FILE_POINTER : (DWORD)n;
}

static BOOL WINAPI SetEndOfFile(HANDLE h)
{
    SHIM_ENTER();
    int fd = handle_to_fd(h);
    off_t pos = fd < 0 ? -1 : lseek(fd, 0, SEEK_CUR);
    BOOL r = pos >= 0 && ftruncate(fd, pos) == 0;
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI FlushFileBuffers(HANDLE h)
{
    SHIM_ENTER(); int fd = handle_to_fd(h); BOOL r = fd >= 0 && fsync(fd) == 0;
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI CloseHandle(HANDLE h)
{
    SHIM_ENTER();
    intptr_t v = (intptr_t)h;
    BOOL r = TRUE;
    if (v >= 0 && v < MAX_FILES && files[v]) {
        close(files[v]->fd); free(files[v]->path); free(files[v]); files[v] = NULL;
    } else {
        wait_obj *o = obj_from_handle(h);
        if (o) { /* objects are kept until explicitly closed */ }
    }
    SHIM_LEAVE(); return r;
}

static DWORD WINAPI GetFileType(HANDLE h)
{
    SHIM_ENTER();
    DWORD r = FILE_TYPE_DISK;
    intptr_t v = (intptr_t)h;
    if (v == -10 || v == -11 || v == -12) r = FILE_TYPE_CHAR;
    SHIM_LEAVE(); return r;
}

static BOOL WINAPI DeleteFileA(const char *path)
{
    SHIM_ENTER(); char *p = win_path(path); BOOL r = p && unlink(p) == 0; free(p);
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI MoveFileA(const char *src, const char *dst)
{
    SHIM_ENTER();
    char *a = win_path(src), *b = win_path(dst);
    BOOL r = a && b && rename(a, b) == 0;
    free(a); free(b); SHIM_LEAVE(); return r;
}
static BOOL WINAPI CreateDirectoryA(const char *path, void *sec)
{
    SHIM_ENTER();
    char *p = win_path(path);
    BOOL r = FALSE;
    if (p) {
        int e = 0;
        if (mkdir(p, 0777) == 0) r = TRUE;
        else { e = errno; if (e == EEXIST) { r = TRUE; rtl_set_last_error(ERROR_ALREADY_EXISTS); }
               else rtl_set_last_error(ERROR_ACCESS_DENIED); }
        char cwd[PATH_MAX]; if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "?");
        TRACE("CreateDirectoryA(%s) -> %s [cwd=%s] = %d errno=%d", path ? path : "?", p, cwd, r, e);
    }
    free(p);
    SHIM_LEAVE(); return r;
}
static DWORD WINAPI GetDriveTypeA(const char *path) { SHIM_ENTER(); SHIM_LEAVE(); return 3; }

/* Convert an absolute host path into the Wine-style Windows path the game
 * expects.  The host root is Z:; only the small C: sandbox is mapped to C:. */
static void host_to_win_path(const char *host, char *out, size_t len)
{
    char cprefix[PATH_MAX];
    const char *rest = host;
    char drive = 'Z';

    snprintf(cprefix, sizeof(cprefix), "%s/sandbox/c", g_game_dir);
    size_t clen = strlen(cprefix);
    if (!strncmp(host, cprefix, clen) && (!host[clen] || host[clen] == '/')) {
        drive = 'C';
        rest = host + clen;
    }
    while (*rest == '/') rest++;

    size_t pos = 0;
    if (pos + 3 < len) { out[pos++] = drive; out[pos++] = ':'; out[pos++] = '\\'; }
    for (const char *p = rest; *p && pos + 1 < len; p++)
        out[pos++] = (*p == '/') ? '\\' : *p;
    out[pos] = 0;
}

static BOOL WINAPI GetCurrentDirectoryA(DWORD len, char *buf)
{
    SHIM_ENTER();
    char host[PATH_MAX];
    if (!getcwd(host, sizeof(host))) {
        TRACE("GetCurrentDirectoryA(%u) failed errno=%d", len, errno);
        SHIM_LEAVE(); return FALSE;
    }
    host_to_win_path(host, buf, len);
    TRACE("GetCurrentDirectoryA(%u) -> %s", len, buf);
    SHIM_LEAVE(); return TRUE;
}
static BOOL WINAPI SetCurrentDirectoryA(const char *path)
{
    SHIM_ENTER();
    char *p = win_path(path);
    BOOL r = p && chdir(p) == 0;
    TRACE("SetCurrentDirectoryA(%s) -> %s = %d errno=%d",
          path ? path : "?", p ? p : "(null)", r, errno);
    free(p);
    SHIM_LEAVE(); return r;
}
static DWORD WINAPI GetFullPathNameA(const char *path, DWORD len, char *buf, char **filepart)
{
    SHIM_ENTER();
    char *p = win_path(path);
    char host[PATH_MAX], abs[PATH_MAX];
    if (p && p[0] == '/') snprintf(host, sizeof(host), "%s", p);
    else {
        char cwd[PATH_MAX]; getcwd(cwd, sizeof(cwd));
        snprintf(host, sizeof(host), "%s/%s", cwd, p ? p : "");
    }
    free(p);
    host_to_win_path(host, abs, sizeof(abs));
    size_t n = strlen(abs);
    if (buf && len) { size_t k = n < len ? n : len - 1; memcpy(buf, abs, k); buf[k] = 0; }
    if (filepart && buf) {
        char *slash = strrchr(abs, '\\');
        *filepart = buf + (slash ? (size_t)(slash - abs) + 1 : 0);
    }
    SHIM_LEAVE(); return (DWORD)n;
}

static DWORD WINAPI GetModuleFileNameA(HMODULE mod, char *buf, DWORD len)
{
    SHIM_ENTER();
    char host[PATH_MAX], exe[PATH_MAX];
    snprintf(host, sizeof(host), "%s/Razor.exe", g_bin_dir);
    host_to_win_path(host, exe, sizeof(exe));
    size_t n = strlen(exe);
    if (buf && len) { size_t k = n < len ? n : len - 1; memcpy(buf, exe, k); buf[k] = 0; }
    SHIM_LEAVE(); return (DWORD)(len && n >= len ? len : n);
}

static HMODULE WINAPI GetModuleHandleA(const char *name)
{
    SHIM_ENTER();
    HMODULE r = NULL;
    if (!name || !*name) r = (HMODULE)(uintptr_t)0x400000;
    else r = registry_module(name);
    if (!r) rtl_set_last_error(ERROR_FILE_NOT_FOUND);
    SHIM_LEAVE(); return r;
}

static void *WINAPI GetProcAddress(HMODULE mod, const char *name)
{
    SHIM_ENTER();
    const char *dll = registry_module_name(mod);
    void *r = NULL;
    if (dll) r = (void *)registry_find(dll, name);
    if (!r && name && name[0] == '#') r = (void *)registry_find_ordinal(dll, strtoul(name + 1, NULL, 10));
    TRACE("GetProcAddress(%p '%s', '%s') = %p", mod, dll ? dll : "?", name ? name : "?", r);
    SHIM_LEAVE(); return r;
}

static HMODULE WINAPI LoadLibraryA(const char *name)
{
    SHIM_ENTER();
    HMODULE r = registry_module(name);
    if (!r) {
        /* strip path */
        const char *slash = strrchr(name, '\\');
        if (slash) r = registry_module(slash + 1);
    }
    if (!r) rtl_set_last_error(ERROR_FILE_NOT_FOUND);
    TRACE("LoadLibraryA(%s) = %p", name, r);
    SHIM_LEAVE(); return r;
}

static char *WINAPI GetCommandLineA(void) { SHIM_ENTER(); char *s = g_cmdline; SHIM_LEAVE(); return s; }
static WCHAR *WINAPI GetCommandLineW(void) { SHIM_ENTER(); WCHAR *s = g_unicode_cmdline; SHIM_LEAVE(); return s; }

static BOOL WINAPI GetStartupInfoA(STARTUPINFOA *si)
{
    SHIM_ENTER();
    if (si) {
        memset(si, 0, sizeof(*si));
        si->dwFlags = 0;
        si->hStdInput = (HANDLE)(intptr_t)-10;
        si->hStdOutput = (HANDLE)(intptr_t)-11;
        si->hStdError = (HANDLE)(intptr_t)-12;
    }
    SHIM_LEAVE(); return TRUE;
}

static HANDLE WINAPI GetStdHandle(DWORD which)
{
    SHIM_ENTER();
    HANDLE h = (HANDLE)(intptr_t)(which == STD_INPUT_HANDLE_V ? -10 : which == -11 ? -11 : -12);
    SHIM_LEAVE(); return h;
}
static BOOL WINAPI SetStdHandle(DWORD which, HANDLE h) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI SetHandleCount(DWORD n) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI SetConsoleScreenBufferSize(HANDLE h, void *size) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI AllocConsole(void) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI FreeConsole(void) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static DWORD WINAPI GetConsoleTitleA(char *buf, DWORD n)
{
    SHIM_ENTER(); if (buf && n) buf[0] = 0; SHIM_LEAVE(); return 0;
}

/* environment */
static char **g_env = NULL;
static char *WINAPI GetEnvironmentStrings(void)
{
    SHIM_ENTER();
    if (!g_env) {
        extern char **environ;
        int count = 0; while (environ[count]) count++;
        g_env = calloc(count + 2, sizeof(char *));
        for (int i = 0; i < count; i++) g_env[i] = strdup(environ[i]);
    }
    SHIM_LEAVE(); return *g_env;
}
static WCHAR *WINAPI GetEnvironmentStringsW(void)
{
    SHIM_ENTER();
    char *e = GetEnvironmentStrings();
    static WCHAR buf[16384];
    int n = 0;
    for (char *p = e; p && *p; p += strlen(p) + 1) {
        for (char *q = p; *q && n < 16380; q++) buf[n++] = (WCHAR)(unsigned char)*q;
        if (n < 16380) buf[n++] = 0;
    }
    if (n < 16382) buf[n++] = 0;
    buf[n] = 0;
    SHIM_LEAVE(); return buf;
}
static BOOL WINAPI FreeEnvironmentStringsA(char *e) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI FreeEnvironmentStringsW(WCHAR *e) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static DWORD WINAPI GetEnvironmentVariableA(const char *name, char *buf, DWORD len)
{
    SHIM_ENTER();
    const char *v = getenv(name);
    DWORD n = 0;
    if (v) {
        n = strlen(v);
        if (buf && len) { DWORD k = n < len ? n : len - 1; memcpy(buf, v, k); buf[k] = 0; }
    } else rtl_set_last_error(ERROR_FILE_NOT_FOUND);
    SHIM_LEAVE(); return n;
}
static BOOL WINAPI SetEnvironmentVariableA(const char *name, const char *val)
{
    SHIM_ENTER();
    /* Windows allows hidden drive-current-directory variables such as "=Z:";
     * POSIX setenv rejects names containing '='.  The game only needs the
     * call to succeed, so track these in a tiny table instead. */
    BOOL r = TRUE;
    if (name && name[0] == '=') {
        TRACE("SetEnvironmentVariableA(%s) = %s (hidden drive var)", name, val ? val : "(null)");
    } else {
        r = (val ? setenv(name, val, 1) : unsetenv(name)) == 0;
    }
    SHIM_LEAVE(); return r;
}

/* ---------------- directory enumeration ---------------- */
static BOOL WINAPI FindNextFileA(HANDLE h, WIN32_FIND_DATAA *out);
static BOOL WINAPI FindClose(HANDLE h);

static HANDLE WINAPI FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *out)
{
    SHIM_ENTER();
    char *p = win_path(pattern);
    char *slash = strrchr(p, '/');
    find_ctx *ctx = calloc(1, sizeof(*ctx));
    if (slash) {
        *slash = 0;
        snprintf(ctx->pattern, sizeof(ctx->pattern), "%s", slash + 1);
    } else snprintf(ctx->pattern, sizeof(ctx->pattern), "*");
    /* Win32's canonical "*.*" means "all entries", including names without
     * a dot (directories such as Cfg/Music, README, etc).  POSIX fnmatch
     * treats the dot literally, so normalise it here. */
    if (!strcmp(ctx->pattern, "*.*")) snprintf(ctx->pattern, sizeof(ctx->pattern), "*");
    snprintf(ctx->base, sizeof(ctx->base), "%s", p[0] ? p : ".");
    free(p);
    ctx->dir = opendir(ctx->base);
    if (!ctx->dir) { free(ctx); rtl_set_last_error(ERROR_FILE_NOT_FOUND); SHIM_LEAVE(); return INVALID_HANDLE_VALUE; }
    SHIM_LEAVE();
    HANDLE h = (HANDLE)ctx;
    if (!FindNextFileA(h, out)) { FindClose(h); rtl_set_last_error(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    return h;
}

static BOOL WINAPI FindNextFileA(HANDLE h, WIN32_FIND_DATAA *out)
{
    SHIM_ENTER();
    find_ctx *ctx = (find_ctx *)h;
    BOOL r = FALSE;
    if (!ctx) { SHIM_LEAVE(); return FALSE; }
    struct dirent *de;
    while ((de = readdir(ctx->dir)) != NULL) {
        if (fnmatch(ctx->pattern, de->d_name, FNM_CASEFOLD) != 0) continue;
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", ctx->base, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        memset(out, 0, sizeof(*out));
        out->dwFileAttributes = S_ISDIR(st.st_mode) ? 0x10 : 0x20;
        FILETIME_from_time(&out->ftCreationTime, st.st_mtime);
        out->ftLastAccessTime = out->ftCreationTime;
        out->ftLastWriteTime = out->ftCreationTime;
        out->nFileSizeHigh = (DWORD)(((uint64_t)st.st_size) >> 32);
        out->nFileSizeLow = (DWORD)st.st_size;
        snprintf(out->cFileName, sizeof(out->cFileName), "%s", de->d_name);
        r = TRUE;
        break;
    }
    if (!r) rtl_set_last_error(ERROR_NO_MORE_FILES);
    SHIM_LEAVE(); return r;
}

static BOOL WINAPI FindClose(HANDLE h)
{
    SHIM_ENTER();
    if (h && h != INVALID_HANDLE_VALUE) {
        find_ctx *ctx = (find_ctx *)h;
        if (ctx->dir) closedir(ctx->dir);
        free(ctx);
    }
    SHIM_LEAVE(); return TRUE;
}

/* ---------------- critical sections, TLS, interlocked ---------------- */
static cs_obj *get_cs(void *key)
{
    pthread_mutex_lock(&g_lock);
    cs_map *m = css;
    while (m && m->key != key) m = m->next;
    if (!m) {
        m = calloc(1, sizeof(*m));
        m->key = key;
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&m->cs.m, &attr);
        m->cs.inited = 1;
        m->next = css; css = m;
    }
    pthread_mutex_unlock(&g_lock);
    return &m->cs;
}

static void WINAPI InitializeCriticalSection(void *cs) { get_cs(cs); }
static void WINAPI DeleteCriticalSection(void *cs)
{
    SHIM_ENTER();
    pthread_mutex_lock(&g_lock);
    cs_map **pp = &css;
    while (*pp && (*pp)->key != cs) pp = &(*pp)->next;
    if (*pp) { cs_map *m = *pp; *pp = m->next; pthread_mutex_destroy(&m->cs.m); free(m); }
    pthread_mutex_unlock(&g_lock);
    SHIM_LEAVE();
}
static void WINAPI EnterCriticalSection(void *cs) { SHIM_ENTER(); pthread_mutex_lock(&get_cs(cs)->m); SHIM_LEAVE(); }
static void WINAPI LeaveCriticalSection(void *cs) { SHIM_ENTER(); pthread_mutex_unlock(&get_cs(cs)->m); SHIM_LEAVE(); }

static DWORD WINAPI TlsAlloc(void)
{
    SHIM_ENTER();
    DWORD r = __sync_fetch_and_add(&g_tls_next, 1);
    if (r >= 64) r = (DWORD)-1;
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI TlsSetValue(DWORD idx, void *val)
{
    SHIM_ENTER(); if (idx < 64) g_tls_slots[idx] = (DWORD)(uintptr_t)val; SHIM_LEAVE(); return TRUE;
}
static void *WINAPI TlsGetValue(DWORD idx)
{
    SHIM_ENTER(); void *r = idx < 64 ? (void *)(uintptr_t)g_tls_slots[idx] : NULL;
    SHIM_LEAVE(); return r;
}

static LONG WINAPI InterlockedIncrement(LONG *p) { return __sync_add_and_fetch(p, 1); }
static LONG WINAPI InterlockedDecrement(LONG *p) { return __sync_sub_and_fetch(p, 1); }
static LONG WINAPI InterlockedExchange(LONG *p, LONG v) { return __sync_lock_test_and_set(p, v); }

/* ---------------- objects / threads ---------------- */
static HANDLE WINAPI CreateEventA(void *sec, BOOL manual, BOOL initial, const char *name)
{
    SHIM_ENTER();
    wait_obj *o = calloc(1, sizeof(*o));
    o->kind = OBJ_EVENT; o->manual = manual; o->signaled = initial;
    pthread_mutex_init(&o->m, NULL); pthread_cond_init(&o->cv, NULL);
    SHIM_LEAVE(); return (HANDLE)o;
}
static HANDLE WINAPI CreateMutexA(void *sec, BOOL initial, const char *name)
{
    SHIM_ENTER();
    wait_obj *o = calloc(1, sizeof(*o));
    o->kind = OBJ_MUTEX;
    pthread_mutex_init(&o->m, NULL); pthread_cond_init(&o->cv, NULL);
    if (initial) { o->signaled = 1; o->owner_tid = GetCurrentThreadId(); o->recursion = 1; }
    SHIM_LEAVE(); return (HANDLE)o;
}
static BOOL WINAPI SetEvent(HANDLE h)
{
    SHIM_ENTER();
    wait_obj *o = obj_from_handle(h); BOOL r = FALSE;
    if (o && o->kind == OBJ_EVENT) {
        pthread_mutex_lock(&o->m);
        o->signaled = 1; pthread_cond_broadcast(&o->cv);
        pthread_mutex_unlock(&o->m); r = TRUE;
    }
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI ResetEvent(HANDLE h)
{
    SHIM_ENTER();
    wait_obj *o = obj_from_handle(h); BOOL r = FALSE;
    if (o && o->kind == OBJ_EVENT) {
        pthread_mutex_lock(&o->m); o->signaled = 0; pthread_mutex_unlock(&o->m); r = TRUE;
    }
    SHIM_LEAVE(); return r;
}
static BOOL WINAPI ReleaseMutex(HANDLE h)
{
    SHIM_ENTER();
    wait_obj *o = obj_from_handle(h); BOOL r = FALSE;
    if (o && o->kind == OBJ_MUTEX) {
        pthread_mutex_lock(&o->m);
        if (o->owner_tid == GetCurrentThreadId() && o->recursion > 0) {
            if (--o->recursion == 0) { o->signaled = 0; o->owner_tid = 0; pthread_cond_broadcast(&o->cv); }
            r = TRUE;
        }
        pthread_mutex_unlock(&o->m);
    }
    SHIM_LEAVE(); return r;
}

typedef DWORD (WINAPI *thread_proc)(void *);
static void *thread_trampoline(void *arg)
{
    wait_obj *o = arg;
    rtl_init_thread();
    DWORD r = ((thread_proc)o->proc)(o->param);
    rtl_set_glibc_fs();
    pthread_mutex_lock(&o->m);
    o->exit_code = r; o->signaled = 1; o->joined = 1;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->m);
    return NULL;
}

static HANDLE WINAPI CreateThread(void *sec, size_t stack, thread_proc proc, void *param,
                                  DWORD flags, DWORD *tid)
{
    SHIM_ENTER();
    wait_obj *o = calloc(1, sizeof(*o));
    o->kind = OBJ_THREAD;
    pthread_mutex_init(&o->m, NULL); pthread_cond_init(&o->cv, NULL);
    o->proc = (void *)proc;
    o->param = param;
    pthread_attr_t attr; pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, stack ? stack : 1024 * 1024);
    if (tid) *tid = 0;
    if (pthread_create(&o->thread, NULL, thread_trampoline, o) != 0) {
        free(o); SHIM_LEAVE(); return NULL;
    }
    if (tid) *tid = GetCurrentThreadId();
    SHIM_LEAVE(); return (HANDLE)o;
}

static DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD ms)
{
    SHIM_ENTER();
    wait_obj *o = obj_from_handle(h);
    DWORD r = WAIT_FAILED;
    if (o) {
        if (o->kind == OBJ_THREAD) {
            intptr_t rc = pthread_join(o->thread, NULL);
            r = rc == 0 ? WAIT_OBJECT_0 : WAIT_FAILED;
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += ms / 1000;
            ts.tv_nsec += (ms % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_mutex_lock(&o->m);
            if (ms == 0xFFFFFFFF) {
                while (!o->signaled) pthread_cond_wait(&o->cv, &o->m);
                r = WAIT_OBJECT_0;
            } else {
                while (!o->signaled && pthread_cond_timedwait(&o->cv, &o->m, &ts) == 0) {}
                r = o->signaled ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
            }
            if (o->signaled && !o->manual && o->kind == OBJ_EVENT) o->signaled = 0;
            if (o->kind == OBJ_MUTEX && o->signaled) {
                o->owner_tid = GetCurrentThreadId(); o->recursion++;
            }
            pthread_mutex_unlock(&o->m);
        }
    }
    SHIM_LEAVE(); return r;
}

static DWORD WINAPI WaitForMultipleObjects(DWORD count, HANDLE *handles, BOOL all, DWORD ms)
{
    SHIM_ENTER();
    DWORD r = WAIT_FAILED;
    for (DWORD i = 0; i < count; i++) {
        r = WaitForSingleObject(handles[i], ms);
        if (r != WAIT_OBJECT_0 && !all) continue;
        if (r != WAIT_OBJECT_0) break;
        if (!all) { r = WAIT_OBJECT_0 + i; break; }
    }
    SHIM_LEAVE(); return r;
}

static BOOL WINAPI SetThreadPriority(HANDLE h, int p) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static int WINAPI GetThreadPriority(HANDLE h) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static DWORD WINAPI GetPriorityClass(HANDLE h) { SHIM_ENTER(); SHIM_LEAVE(); return 0x20; }
static BOOL WINAPI SetPriorityClass(HANDLE h, DWORD p) { SHIM_ENTER(); SHIM_LEAVE(); return TRUE; }
static BOOL WINAPI GetExitCodeProcess(HANDLE h, DWORD *code) { SHIM_ENTER(); if (code) *code = 0; SHIM_LEAVE(); return TRUE; }

static BOOL WINAPI CreateProcessA(const char *app, char *cmd, void *pa, void *ta,
                                  BOOL inherit, DWORD flags, void *env, const char *dir,
                                  void *si, void *pi)
{
    SHIM_ENTER();
    FIXME("CreateProcessA(%s) not implemented", app ? app : cmd);
    rtl_set_last_error(ERROR_FILE_NOT_FOUND);
    SHIM_LEAVE(); return FALSE;
}

static void WINAPI ExitProcess(DWORD code)
{
    fflush(NULL);
    exit(code);
}

static void WINAPI TerminateProcess(HANDLE h, DWORD code) { exit(code); }

typedef struct _EXCEPTION_RECORD {
    DWORD ExceptionCode, ExceptionFlags; void *ExceptionRecord;
    void *ExceptionAddress; DWORD NumberParameters; uintptr_t ExceptionInformation[15];
} EXCEPTION_RECORD;

typedef struct _CONTEXT {
    DWORD ContextFlags;
    DWORD Dr0, Dr1, Dr2, Dr3, Dr6, Dr7;
    DWORD FloatSave[28];
    DWORD SegGs, SegFs, SegEs, SegDs;
    DWORD Edi, Esi, Ebx, Edx, Ecx, Eax;
    DWORD Ebp, Eip, SegCs, EFlags, Esp, SegSs;
} CONTEXT;

typedef struct _EXCEPTION_POINTERS { EXCEPTION_RECORD *ExceptionRecord; CONTEXT *ContextRecord; } EXCEPTION_POINTERS;

typedef void *PEXCEPTION_HANDLER;

static DWORD WINAPI RaiseException(DWORD code, DWORD flags, DWORD n, const uintptr_t *args)
{
    SHIM_ENTER();
    FIXME("RaiseException(%08x) no SEH dispatch yet", code);
    if (g_unhandled) {
        EXCEPTION_POINTERS ep = {0};
        EXCEPTION_RECORD er = {0};
        CONTEXT cx = {0};
        er.ExceptionCode = code; er.ExceptionFlags = flags; er.NumberParameters = n;
        if (n > 15) n = 15;
        for (DWORD i = 0; i < n; i++) er.ExceptionInformation[i] = args[i];
        ep.ExceptionRecord = &er; ep.ContextRecord = &cx;
        GAME_FS_ON();
        ((DWORD(WINAPI *)(EXCEPTION_POINTERS *))g_unhandled)(&ep);
        GAME_FS_OFF();
    }
    SHIM_LEAVE();
    return 0;
}

static void WINAPI RtlUnwind(void *frame, void *target, void *record, void *retval)
{
    SHIM_ENTER();
    FIXME("RtlUnwind called");
    SHIM_LEAVE();
}

static DWORD WINAPI UnhandledExceptionFilter(EXCEPTION_POINTERS *ep)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0; /* EXCEPTION_EXECUTE_HANDLER */
}
static void *WINAPI SetUnhandledExceptionFilter(void *fn)
{
    SHIM_ENTER(); void *old = g_unhandled; g_unhandled = fn; SHIM_LEAVE(); return old;
}

static BOOL WINAPI IsBadReadPtr(const void *p, uintptr_t n) { SHIM_ENTER(); SHIM_LEAVE(); return p == NULL; }
static BOOL WINAPI IsBadWritePtr(void *p, uintptr_t n) { SHIM_ENTER(); SHIM_LEAVE(); return p == NULL; }
static BOOL WINAPI IsBadCodePtr(void *p) { SHIM_ENTER(); SHIM_LEAVE(); return p == NULL; }

/* ---------------- registration ---------------- */
#define K(f) registry_add("KERNEL32.dll", #f, (shim_fn_t)f)

void kernel32_init(void)
{
    K(GetLastError); K(SetLastError); K(GetTickCount); K(Sleep);
    K(QueryPerformanceCounter); K(QueryPerformanceFrequency);
    K(GetCurrentProcessId); K(GetCurrentThreadId); K(GetCurrentProcess); K(GetCurrentThread);
    K(GetVersion); K(GetVersionExA); K(GetACP); K(GetOEMCP); K(GetUserDefaultLCID);
    K(GetSystemTime); K(GetLocalTime); K(GetSystemTimeAsFileTime);
    K(FileTimeToLocalFileTime); K(FileTimeToSystemTime); K(GetTimeZoneInformation);
    K(GetTimeFormatA); K(GetDateFormatA);
    K(MultiByteToWideChar); K(WideCharToMultiByte); K(lstrcmpA); K(lstrlenA);
    K(CompareStringA); K(CompareStringW); K(GetCPInfo); K(IsValidCodePage);
    K(IsValidLocale); K(EnumSystemLocalesA); K(GetStringTypeA); K(GetStringTypeW);
    K(LCMapStringA); K(LCMapStringW); K(GetLocaleInfoA); K(GetLocaleInfoW);
    K(FormatMessageA); K(OutputDebugStringA); K(LocalFree);
    K(lstrcpyA); K(GlobalMemoryStatus);
    K(GetFileAttributesA); K(CreateFileA); K(ReadFile); K(WriteFile);
    K(SetFilePointer); K(SetEndOfFile); K(FlushFileBuffers); K(CloseHandle);
    K(GetFileType); K(DeleteFileA); K(MoveFileA); K(CreateDirectoryA); K(GetDriveTypeA);
    K(GetCurrentDirectoryA); K(SetCurrentDirectoryA); K(GetFullPathNameA);
    K(GetModuleFileNameA); K(GetModuleHandleA); K(GetProcAddress); K(LoadLibraryA);
    K(GetCommandLineA); K(GetCommandLineW); K(GetStartupInfoA);
    K(GetStdHandle); K(SetStdHandle); K(SetHandleCount); K(SetConsoleScreenBufferSize);
    K(AllocConsole); K(FreeConsole); K(GetConsoleTitleA);
    K(GetEnvironmentStrings); K(GetEnvironmentStringsW);
    K(FreeEnvironmentStringsA); K(FreeEnvironmentStringsW);
    K(GetEnvironmentVariableA); K(SetEnvironmentVariableA);
    K(FindFirstFileA); K(FindNextFileA); K(FindClose);
    K(HeapCreate); K(HeapDestroy); K(HeapAlloc); K(HeapReAlloc); K(HeapFree); K(HeapSize);
    K(VirtualAlloc); K(VirtualFree);
    K(InitializeCriticalSection); K(DeleteCriticalSection);
    K(EnterCriticalSection); K(LeaveCriticalSection);
    K(TlsAlloc); K(TlsSetValue); K(TlsGetValue);
    K(InterlockedIncrement); K(InterlockedDecrement); K(InterlockedExchange);
    K(CreateEventA); K(CreateMutexA); K(SetEvent); K(ResetEvent); K(ReleaseMutex);
    K(CreateThread); K(WaitForSingleObject); K(WaitForMultipleObjects);
    K(SetThreadPriority); K(GetThreadPriority); K(GetPriorityClass); K(SetPriorityClass);
    K(GetExitCodeProcess); K(CreateProcessA); K(ExitProcess); K(TerminateProcess);
    K(RaiseException); K(RtlUnwind); K(UnhandledExceptionFilter); K(SetUnhandledExceptionFilter);
    K(IsBadReadPtr); K(IsBadWritePtr); K(IsBadCodePtr);
}
