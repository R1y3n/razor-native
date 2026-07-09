/* ADVAPI32 registry shims: a small text-backed registry under native/. */
#define _GNU_SOURCE
#include "shim.h"
#include <ctype.h>

#define HKEY_CLASSES_ROOT        ((HKEY)(uintptr_t)0x80000000)
#define HKEY_CURRENT_USER        ((HKEY)(uintptr_t)0x80000001)
#define HKEY_LOCAL_MACHINE       ((HKEY)(uintptr_t)0x80000002)
#define HKEY_USERS               ((HKEY)(uintptr_t)0x80000003)
#define REG_SZ 1
#define REG_DWORD 4
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2

typedef struct reg_key {
    char path[512];
    struct reg_key *next;
} reg_key;
static reg_key *keys = NULL;

typedef struct reg_value {
    char path[512];
    char name[256];
    DWORD type;
    DWORD size;
    unsigned char data[1024];
    struct reg_value *next;
} reg_value;
static reg_value *values = NULL;
static char g_regfile[4096] = "registry.ini";

static const char *root_name(HKEY root)
{
    uintptr_t h = (uintptr_t)root;
    if (h == (uintptr_t)HKEY_CLASSES_ROOT) return "ClassesRoot";
    if (h == (uintptr_t)HKEY_CURRENT_USER) return "CurrentUser";
    if (h == (uintptr_t)HKEY_LOCAL_MACHINE) return "LocalMachine";
    if (h == (uintptr_t)HKEY_USERS) return "Users";
    return "Unknown";
}

static void reg_load(void)
{
    static int loaded = 0;
    if (loaded) return;
    loaded = 1;
    FILE *f = fopen(g_regfile, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        char *a = strtok(line, "\t"), *b = strtok(NULL, "\t");
        char *c = strtok(NULL, "\t"), *d = strtok(NULL, "\t");
        char *e = strtok(NULL, "\n");
        if (!a || !b || !c || !d || !e) continue;
        reg_value *v = calloc(1, sizeof(*v));
        snprintf(v->path, sizeof(v->path), "%s", a);
        snprintf(v->name, sizeof(v->name), "%s", b);
        v->type = strtoul(c, NULL, 16);
        v->size = strtoul(d, NULL, 16);
        if (v->size > sizeof(v->data)) v->size = sizeof(v->data);
        for (DWORD i = 0; i < v->size; i++) {
            unsigned int x;
            if (sscanf(e + i * 2, "%2x", &x) == 1) v->data[i] = (unsigned char)x;
        }
        v->next = values; values = v;
    }
    fclose(f);
}

static void reg_save(void)
{
    FILE *f = fopen(g_regfile, "w");
    if (!f) return;
    for (reg_value *v = values; v; v = v->next) {
        fprintf(f, "%s\t%s\t%x\t%x\t", v->path, v->name, v->type, v->size);
        for (DWORD i = 0; i < v->size; i++) fprintf(f, "%02x", v->data[i]);
        fputc('\n', f);
    }
    fclose(f);
}

static reg_value *find_value(const char *path, const char *name)
{
    for (reg_value *v = values; v; v = v->next)
        if (!strcasecmp(v->path, path) && !strcasecmp(v->name, name)) return v;
    return NULL;
}

static LONG WINAPI RegOpenKeyExA(HKEY root, const char *sub, DWORD options, DWORD access, HKEY *out)
{
    SHIM_ENTER();
    reg_load();
    char path[600];
    snprintf(path, sizeof(path), "%s\\%s", root_name(root), sub ? sub : "");
    reg_key *k = calloc(1, sizeof(*k));
    snprintf(k->path, sizeof(k->path), "%s", path);
    k->next = keys; keys = k;
    if (out) *out = (HKEY)k;
    SHIM_LEAVE(); return ERROR_SUCCESS;
}

static LONG WINAPI RegCreateKeyExA(HKEY root, const char *sub, DWORD reserved,
                                   char *class, DWORD options, DWORD access,
                                   void *security, HKEY *out, DWORD *disposition)
{
    SHIM_ENTER();
    reg_load();
    char path[600];
    snprintf(path, sizeof(path), "%s\\%s", root_name(root), sub ? sub : "");
    reg_key *k = NULL;
    for (reg_key *it = keys; it; it = it->next)
        if (!strcasecmp(it->path, path)) { k = it; break; }
    if (!k) {
        k = calloc(1, sizeof(*k));
        snprintf(k->path, sizeof(k->path), "%s", path);
        k->next = keys; keys = k;
    }
    if (out) *out = (HKEY)k;
    if (disposition) *disposition = 1;
    SHIM_LEAVE(); return ERROR_SUCCESS;
}

static LONG WINAPI RegCloseKey(HKEY key)
{
    SHIM_ENTER(); SHIM_LEAVE(); return ERROR_SUCCESS;
}

static LONG WINAPI RegQueryValueExA(HKEY key, const char *name, DWORD *reserved,
                                    DWORD *type, unsigned char *data, DWORD *size)
{
    SHIM_ENTER();
    reg_key *k = (reg_key *)key;
    LONG r = ERROR_FILE_NOT_FOUND;
    if (k) {
        reg_value *v = find_value(k->path, name ? name : "");
        if (v) {
            if (type) *type = v->type;
            if (size) {
                if (data && *size >= v->size) { memcpy(data, v->data, v->size); r = ERROR_SUCCESS; }
                else *size = v->size;
            } else r = ERROR_SUCCESS;
        }
    }
    SHIM_LEAVE(); return r;
}

static LONG WINAPI RegSetValueExA(HKEY key, const char *name, DWORD reserved,
                                  DWORD type, const unsigned char *data, DWORD size)
{
    SHIM_ENTER();
    LONG r = ERROR_FILE_NOT_FOUND;
    reg_key *k = (reg_key *)key;
    if (k) {
        reg_value *v = find_value(k->path, name ? name : "");
        if (!v) {
            v = calloc(1, sizeof(*v));
            snprintf(v->path, sizeof(v->path), "%s", k->path);
            snprintf(v->name, sizeof(v->name), "%s", name ? name : "");
            v->next = values; values = v;
        }
        if (size > sizeof(v->data)) size = sizeof(v->data);
        v->type = type; v->size = size;
        memcpy(v->data, data, size);
        reg_save();
        r = ERROR_SUCCESS;
    }
    SHIM_LEAVE(); return r;
}

void advapi32_init(void)
{
    registry_add("ADVAPI32.dll", "RegOpenKeyExA", (shim_fn_t)RegOpenKeyExA);
    registry_add("ADVAPI32.dll", "RegCreateKeyExA", (shim_fn_t)RegCreateKeyExA);
    registry_add("ADVAPI32.dll", "RegCloseKey", (shim_fn_t)RegCloseKey);
    registry_add("ADVAPI32.dll", "RegQueryValueExA", (shim_fn_t)RegQueryValueExA);
    registry_add("ADVAPI32.dll", "RegSetValueExA", (shim_fn_t)RegSetValueExA);
}
