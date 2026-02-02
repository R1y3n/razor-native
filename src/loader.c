/*
 * Razor native runtime entry point.
 *
 * Maps Razor.exe at its preferred image base, rewrites its import address
 * table with pointers to the native shims, and transfers control to the
 * original x86 entry point.  The game code itself is unmodified.
 */
#define _GNU_SOURCE
#include "shim.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <ucontext.h>
#include <unistd.h>
#include <limits.h>
#include <ctype.h>
#include <errno.h>
#include <SDL2/SDL.h>

void kernel32_init(void);
void user32_init(void);
void gdi32_init(void);
void advapi32_init(void);
void ole32_init(void);
void winmm_init(void);
void ws2_32_init(void);
void ddraw_init(void);
void d3d8_init(void);
void dinput8_init(void);
void dinput8_patch_keymap(void);
void dsound_init(void);
void rtl_init_process(void);
void kernel32_set_command_line(const char *s);
void user32_pump_events(void);

static uint8_t *g_image;
static DWORD g_entry_rva;
static const char *g_missing_name = NULL;

static DWORD WINAPI unimplemented_shim(void)
{
    SHIM_ENTER();
    FIXME("unimplemented shim called (%s)", g_missing_name ? g_missing_name : "?");
    SHIM_LEAVE();
    return 0;
}

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }

static int map_pe(const char *exe_path)
{
    FILE *f = fopen(exe_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", exe_path); return -1; }
    fseek(f, 0, SEEK_END); long fsize = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *raw = malloc(fsize);
    if (fread(raw, 1, fsize, f) != (size_t)fsize) { fclose(f); return -1; }
    fclose(f);

    uint32_t lfanew = rd32(raw + 0x3c);
    if (memcmp(raw + lfanew, "PE\0\0", 4)) { fprintf(stderr, "not a PE file\n"); return -1; }
    uint8_t *fh = raw + lfanew + 4;
    int nsections = rd16(fh + 2);
    int optsize = rd16(fh + 16);
    uint8_t *opt = fh + 20;
    uint32_t imagebase = rd32(opt + 28);
    uint32_t sizeofimage = rd32(opt + 56);
    uint32_t sizeofheaders = rd32(opt + 60);
    g_entry_rva = rd32(opt + 16);
    uint32_t importrva = rd32(opt + 96 + 8);
    uint8_t *sections = opt + optsize;

    g_image = mmap((void *)(uintptr_t)imagebase, sizeofimage,
                   PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (g_image == MAP_FAILED || g_image != (void *)(uintptr_t)imagebase) {
        fprintf(stderr, "failed to map PE at %08x: %s\n", imagebase, strerror(errno));
        return -1;
    }
    memset(g_image, 0, sizeofimage);
    memcpy(g_image, raw, sizeofheaders < (size_t)fsize ? sizeofheaders : fsize);
    for (int i = 0; i < nsections; i++) {
        uint8_t *sh = sections + i * 40;
        uint32_t vsize = rd32(sh + 8), va = rd32(sh + 12);
        uint32_t rawsize = rd32(sh + 16), rawptr = rd32(sh + 20);
        uint32_t n = rawsize < vsize ? rawsize : vsize;
        if (va + n <= sizeofimage && rawptr + n <= (size_t)fsize)
            memcpy(g_image + va, raw + rawptr, n);
    }

    /* Rewrite the first thunk table. */
    if (importrva) {
        uint8_t *desc = g_image + importrva;
        for (; rd32(desc) || rd32(desc + 12) || rd32(desc + 16); desc += 20) {
            uint32_t oft = rd32(desc), ft = rd32(desc + 16);
            const char *dll = (const char *)(g_image + rd32(desc + 12));
            uint32_t *thunk = (uint32_t *)(g_image + (oft ? oft : ft));
            uint32_t *iat = (uint32_t *)(g_image + ft);
            LOG("pe", "imports from %s", dll);
            for (; *thunk; thunk++, iat++) {
                uint32_t v = *thunk;
                shim_fn_t fn = NULL;
                if (v & 0x80000000) {
                    DWORD ord = v & 0xffff;
                    fn = registry_find_ordinal(dll, ord);
                    if (!fn) {
                        asprintf((char **)&g_missing_name, "%s!#%u", dll, ord);
                        fn = (shim_fn_t)unimplemented_shim;
                    }
                } else {
                    const char *name = (const char *)(g_image + v + 2);
                    fn = registry_find(dll, name);
                    if (!fn) {
                        g_missing_name = name;
                        FIXME("missing import %s!%s", dll, name);
                        fn = (shim_fn_t)unimplemented_shim;
                    }
                }
                *iat = (uint32_t)(uintptr_t)fn;
            }
        }
    }

    /* Protect code sections now that the IAT has been patched. */
    for (int i = 0; i < nsections; i++) {
        uint8_t *sh = sections + i * 40;
        uint32_t va = rd32(sh + 12), vsize = rd32(sh + 8);
        uint32_t chars = rd32(sh + 36);
        if ((chars & 0x20000000) && !(chars & 0x80000000)) {
            uintptr_t start = ((uintptr_t)(g_image + va)) & ~0xfffu;
            uintptr_t end = ((uintptr_t)(g_image + va + vsize) + 0xfffu) & ~0xfffu;
            mprotect((void *)start, end - start, PROT_READ | PROT_EXEC);
        }
    }
    free(raw);
    return 0;
}

static ucontext_t g_main_uc;

static void game_entry_trampoline(void)
{
    /* The game's TEB is installed; enter the original CRT startup. */
    rtl_set_game_fs();
    void (*entry)(void) = (void (*)(void))(uintptr_t)(g_image + g_entry_rva);
    entry();
    /* The original executable is not supposed to return from its entry. */
    fprintf(stderr, "Razor entry point returned\n");
}

int main(int argc, char **argv)
{
    shim_log_init();
    /* Keep a single game process (and therefore a single game window).  A
     * repeated launcher/double-click must not pile up Razor windows. */
    int lock_fd = open("/tmp/razor-native.lock", O_CREAT | O_RDWR, 0666);
    if (lock_fd >= 0 && flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        fprintf(stderr, "razor-native is already running\n");
        return 1;
    }
    char exe[PATH_MAX];
    if (!getcwd(g_bin_dir, sizeof(g_bin_dir))) strcpy(g_bin_dir, ".");
    snprintf(exe, sizeof(exe), "%s/Razor.exe", g_bin_dir);
    snprintf(g_game_dir, sizeof(g_game_dir), "%s/..", g_bin_dir);
    setenv("SDL_VIDEODRIVER", "x11", 0);
    /* Do not disable DRI3.  Without it Mesa cannot load the real crocus/i915
     * DRI driver in a 32-bit process and silently falls back to llvmpipe,
     * which turns the 3D scene into a single-digit-fps software render.
     * (Users can still opt into software rendering with
     * LIBGL_DRI3_DISABLE=1 in the environment.) */

    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    registry_init();
    kernel32_init(); user32_init(); gdi32_init(); advapi32_init();
    ole32_init(); winmm_init(); ws2_32_init();
    ddraw_init(); d3d8_init(); dinput8_init(); dsound_init();

    rtl_init_process();

    char cmdline[8192];
    snprintf(cmdline, sizeof(cmdline), "Z:%s", exe);
    for (char *p = cmdline; *p; p++) if (*p == '/') *p = '\\';
    kernel32_set_command_line(cmdline);

    if (map_pe(exe) != 0) return 1;
    LOG("pe", "image mapped at %p, entry %08x", g_image, g_entry_rva);
    dinput8_patch_keymap();

    size_t stack_size = 16 * 1024 * 1024;
    void *stack = mmap(NULL, stack_size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED) return 1;
    rtl_set_stack(stack, stack_size);

    ucontext_t game_uc;
    getcontext(&game_uc);
    game_uc.uc_stack.ss_sp = stack;
    game_uc.uc_stack.ss_size = stack_size;
    game_uc.uc_link = &g_main_uc;
    makecontext(&game_uc, game_entry_trampoline, 0);
    swapcontext(&g_main_uc, &game_uc);
    SDL_Quit();
    return 0;
}
