/* Core runtime: TEB/PEB, %fs handling, logging, path translation. */
#define _GNU_SOURCE
#include "shim.h"
#include <stdarg.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>
#include <limits.h>

int shim_verbose = 0;
char g_bin_dir[PATH_MAX] = ".";
char g_game_dir[PATH_MAX] = ".";
HWND g_main_hwnd = NULL;

/* ---------------- logging ---------------- */
void shim_log_init(void)
{
    const char *v = getenv("RAZOR_SHIM_LOG");
    shim_verbose = v && strcmp(v, "0") && strcmp(v, "");
    if (shim_verbose) {
        char logpath[PATH_MAX + 16];
        snprintf(logpath, sizeof(logpath), "%s/shim.log", g_bin_dir);
        FILE *f = fopen(logpath, "w");
        if (f) fclose(f);
    }
}

void shim_log(const char *tag, const char *fmt, ...)
{
    va_list ap;
    char buf[4096];
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    char logpath[PATH_MAX + 16];
    snprintf(logpath, sizeof(logpath), "%s/shim.log", g_bin_dir);
    FILE *f = fopen(logpath, "a");
    if (f) {
        fprintf(f, "[%-7s] %s\n", tag, buf);
        fclose(f);
    }
}

/* ---------------- %fs / TEB ---------------- */
struct user_desc_x86 {
    unsigned int entry_number;
    unsigned int base_addr;
    unsigned int limit;
    unsigned int seg_32bit : 1;
    unsigned int contents : 2;
    unsigned int read_exec_only : 1;
    unsigned int limit_in_pages : 1;
    unsigned int seg_not_present : 1;
    unsigned int useable : 1;
};

/*
 * The saved selectors must not live in TLS accessed through %fs: shims run
 * while %fs points at the game TEB, so __thread reads would hit the wrong
 * base.  Keep a small table keyed by Linux TID instead.
 */
#define MAX_SHIM_THREADS 128

typedef struct {
    int tid;
    unsigned short glibc_fs;
    unsigned short game_fs;
    void *teb;
} shim_thread_state;

static shim_thread_state g_threads[MAX_SHIM_THREADS];
static void *g_peb = NULL;
static DWORD g_pid = 0;

static int shim_tid(void) { return (int)syscall(SYS_gettid); }

static shim_thread_state *shim_thread_find(int tid)
{
    for (int i = 0; i < MAX_SHIM_THREADS; i++)
        if (g_threads[i].tid == tid) return &g_threads[i];
    return NULL;
}

static shim_thread_state *shim_thread_current(void)
{
    shim_thread_state *st = shim_thread_find(shim_tid());
    return st;
}

static inline unsigned short get_fs(void)
{
    unsigned short s;
    __asm__ volatile("mov %%fs,%0" : "=r"(s));
    return s;
}

static inline void set_fs(unsigned short s)
{
    __asm__ volatile("mov %0,%%fs" :: "r"(s));
}

unsigned short rtl_current_fs(void) { return get_fs(); }
void rtl_set_fs(unsigned short sel) { set_fs(sel); }
void rtl_set_game_fs(void)
{
    shim_thread_state *st = shim_thread_current();
    if (st && st->game_fs) set_fs(st->game_fs);
}
void rtl_set_glibc_fs(void)
{
    shim_thread_state *st = shim_thread_current();
    if (st && st->glibc_fs) set_fs(st->glibc_fs);
}
void *rtl_teb(void)
{
    shim_thread_state *st = shim_thread_current();
    return st ? st->teb : NULL;
}
void *rtl_peb(void) { return g_peb; }

static DWORD *teb_dword(int off)
{
    void *teb = rtl_teb();
    return teb ? (DWORD *)((char *)teb + off) : NULL;
}

void rtl_set_stack(void *low, size_t size)
{
    DWORD *p = teb_dword(0x04);
    if (!p) return;
    p[0] = (DWORD)(uintptr_t)low + (DWORD)size; /* StackBase */
    p[1] = (DWORD)(uintptr_t)low;               /* StackLimit */
}

void rtl_set_last_error(DWORD e)
{
    DWORD *p = teb_dword(0x34);
    if (p) *p = e;
}
DWORD rtl_get_last_error(void)
{
    DWORD *p = teb_dword(0x34);
    return p ? *p : 0;
}

void rtl_init_thread(void)
{
    struct user_desc_x86 ud;
    int tid = shim_tid();
    shim_thread_state *st = shim_thread_find(tid);
    if (!st) {
        for (int i = 0; i < MAX_SHIM_THREADS; i++) {
            if (!g_threads[i].tid) { st = &g_threads[i]; break; }
        }
    }
    if (!st) abort();

    st->glibc_fs = get_fs();
    void *teb = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (teb == MAP_FAILED) abort();
    memset(teb, 0, 4096);

    memset(&ud, 0, sizeof(ud));
    ud.entry_number = (unsigned int)-1; /* let the kernel allocate an entry */
    ud.base_addr = (unsigned int)(uintptr_t)teb;
    ud.limit = 0xfff;
    ud.seg_32bit = 1;
    ud.limit_in_pages = 1;
    ud.useable = 1;
    if (syscall(SYS_set_thread_area, &ud) < 0) {
        fprintf(stderr, "set_thread_area failed: %s\n", strerror(errno));
        abort();
    }
    st->game_fs = (unsigned short)((ud.entry_number << 3) | 3);
    st->teb = teb;
    st->tid = tid;

    /* TEB fields the MSVC CRT looks at */
    DWORD *teb32 = (DWORD *)teb;
    teb32[0x00 / 4] = 0xffffffff;                       /* SEH chain end */
    teb32[0x18 / 4] = (DWORD)(uintptr_t)teb;            /* Self */
    teb32[0x20 / 4] = g_pid ? g_pid : getpid();         /* process id */
    teb32[0x24 / 4] = (DWORD)tid;                       /* thread id */
    teb32[0x30 / 4] = (DWORD)(uintptr_t)g_peb;          /* PEB */

    set_fs(st->game_fs);
}

void rtl_init_process(void)
{
    g_pid = getpid();
    g_peb = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_peb == MAP_FAILED) abort();
    memset(g_peb, 0, 4096);
    /* PEB */
    ((BYTE *)g_peb)[0x02] = 0;                                     /* BeingDebugged */
    *(DWORD *)((char *)g_peb + 0x08) = 0x400000;                   /* ImageBaseAddress */
    *(DWORD *)((char *)g_peb + 0x0c) = 0;                          /* Ldr */
    *(DWORD *)((char *)g_peb + 0xa4) = 5;                          /* OSMajorVersion */
    *(DWORD *)((char *)g_peb + 0xa8) = 1;                          /* OSMinorVersion */
    rtl_init_thread();
}

/* ---------------- path translation ---------------- */
static int ci_equal(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* Find a directory entry matching 'name' case-insensitively. */
static char *match_component(const char *dir, const char *name)
{
    DIR *d = opendir(dir);
    if (!d) return NULL;
    struct dirent *de;
    char *result = NULL;
    while ((de = readdir(d)) != NULL) {
        if (ci_equal(de->d_name, name)) {
            result = strdup(de->d_name);
            break;
        }
    }
    closedir(d);
    return result;
}

/*
 * Convert a Windows path into a host path.  Wine-style "Z:\mnt\..." paths are
 * absolute host paths; "C:\..." is redirected into a sandbox directory;
 * everything else is relative to the process CWD (the Bin directory).
 */
char *win_path(const char *path)
{
    if (!path) return NULL;
    char *in = strdup(path);
    for (char *p = in; *p; p++) if (*p == '\\') *p = '/';

    char *out;
    if (isalpha((unsigned char)in[0]) && in[1] == ':') {
        char drive = tolower((unsigned char)in[0]);
        const char *rest = in + 2;
        while (*rest == '/') rest++;
        if (drive == 'z') {
            /* Z: is the host filesystem root (Wine convention) */
            asprintf(&out, "/%s", rest);
        } else if (drive == 'c') {
            asprintf(&out, "%s/sandbox/c/%s", g_game_dir, rest);
        } else {
            asprintf(&out, "%s/%s", g_bin_dir, rest);
        }
    } else {
        out = strdup(in);
    }
    free(in);

    /* The sound and config code uses paths relative to the data directory
     * ("Cfg\sound.cfg", "Music\menu101.wav") while the process CWD is Bin.
     * Other assets already arrive with an explicit "..\Data\" prefix, so only
     * fall back when the Bin-relative path does not exist. */
    if (out && out[0] != '/' && access(out, F_OK) != 0) {
        char *alt;
        if (asprintf(&alt, "%s/Data/%s", g_game_dir, out) >= 0) {
            if (access(alt, F_OK) == 0) {
                free(out);
                out = alt;
            } else {
                free(alt);
            }
        }
    }

    /* Resolve every component case-insensitively; the game's data files are
     * referenced with mixed case from inside the .fun archives. */
    if (!strchr(out, '/') || access(out, F_OK) == 0) return out;

    char *resolved = malloc(strlen(out) + 2);
    strcpy(resolved, out[0] == '/' ? "/" : ".");
    char *cur = out;
    if (out[0] == '/') cur++;
    while (*cur) {
        char *slash = strchr(cur, '/');
        size_t n = slash ? (size_t)(slash - cur) : strlen(cur);
        if (n == 0 || (n == 1 && cur[0] == '.')) {
            /* nothing to do */
        } else if (n == 2 && cur[0] == '.' && cur[1] == '.') {
            strcat(resolved, "/..");
        } else {
            char comp[PATH_MAX], next[PATH_MAX];
            snprintf(comp, sizeof(comp), "%.*s", (int)n, cur);
            snprintf(next, sizeof(next), "%s/%s", resolved, comp);
            if (access(next, F_OK) != 0) {
                char *m = match_component(resolved, comp);
                if (m) {
                    snprintf(next, sizeof(next), "%s/%s", resolved, m);
                    free(m);
                }
            }
            strcpy(resolved, next);
        }
        if (!slash) break;
        cur = slash + 1;
    }
    free(out);
    return resolved;
}

/* ---------------- clock helpers ---------------- */
DWORD shim_tick_count(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void shim_sleep_ms(DWORD ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
