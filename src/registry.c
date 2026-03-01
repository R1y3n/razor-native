/* IAT shim registry: maps "DLL!function" (or ordinal) to native functions. */
#include "shim.h"
#include <ctype.h>

typedef struct entry {
    char dll[64];
    char name[128];
    DWORD ordinal;
    int by_ordinal;
    shim_fn_t fn;
    struct entry *next;
} entry_t;

static entry_t *head = NULL;

typedef struct module {
    char name[64];
    HMODULE handle;
    struct module *next;
} module_t;
static module_t *modules = NULL;
static HMODULE next_handle = (HMODULE)(uintptr_t)0x1000;

static void lower(char *s)
{
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

void registry_init(void)
{
    /* dll names used by the game; handles are stable fake module handles */
    const char *names[] = {
        "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll",
        "ole32.dll", "winmm.dll", "ws2_32.dll", "ddraw.dll",
        "d3d8.dll", "dinput8.dll", "dsound.dll"
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        module_t *m = calloc(1, sizeof(*m));
        strcpy(m->name, names[i]);
        m->handle = next_handle;
        next_handle = (HMODULE)((uintptr_t)next_handle + 0x10);
        m->next = modules;
        modules = m;
    }
}

void registry_add(const char *dll, const char *name, shim_fn_t fn)
{
    entry_t *e = calloc(1, sizeof(*e));
    snprintf(e->dll, sizeof(e->dll), "%s", dll);
    snprintf(e->name, sizeof(e->name), "%s", name);
    lower(e->dll); lower(e->name);
    e->fn = fn;
    e->next = head;
    head = e;
}

void registry_add_ordinal(const char *dll, DWORD ord, shim_fn_t fn)
{
    entry_t *e = calloc(1, sizeof(*e));
    snprintf(e->dll, sizeof(e->dll), "%s", dll);
    lower(e->dll);
    e->ordinal = ord;
    e->by_ordinal = 1;
    e->fn = fn;
    e->next = head;
    head = e;
}

shim_fn_t registry_find(const char *dll, const char *name)
{
    char d[64], n[128];
    snprintf(d, sizeof(d), "%s", dll ? dll : "");
    snprintf(n, sizeof(n), "%s", name ? name : "");
    lower(d); lower(n);
    for (entry_t *e = head; e; e = e->next)
        if (!e->by_ordinal && !strcmp(e->dll, d) && !strcmp(e->name, n))
            return e->fn;
    return NULL;
}

shim_fn_t registry_find_ordinal(const char *dll, DWORD ord)
{
    char d[64];
    snprintf(d, sizeof(d), "%s", dll ? dll : "");
    lower(d);
    for (entry_t *e = head; e; e = e->next)
        if (e->by_ordinal && e->ordinal == ord && !strcmp(e->dll, d))
            return e->fn;
    return NULL;
}

HMODULE registry_module(const char *dll)
{
    char d[64];
    snprintf(d, sizeof(d), "%s", dll ? dll : "");
    lower(d);
    for (module_t *m = modules; m; m = m->next)
        if (!strcmp(m->name, d)) return m->handle;
    return NULL;
}

const char *registry_module_name(HMODULE mod)
{
    for (module_t *m = modules; m; m = m->next)
        if (m->handle == mod) return m->name;
    return NULL;
}
