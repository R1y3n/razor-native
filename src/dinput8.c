/* DirectInput8 shim: keyboard and mouse through SDL. */
#define _GNU_SOURCE
#include "shim.h"
#include <SDL2/SDL.h>
#include <string.h>

typedef struct { void **vtbl; int ref; int is_mouse; int is_keyboard; } di_obj;

static LONG WINAPI di_stub(void *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI di_query(di_obj *me, void *iid, void **out)
{
    SHIM_ENTER(); if (out) *out = me; SHIM_LEAVE(); return 0;
}
static DWORD WINAPI di_addref(di_obj *me) { return ++me->ref; }
static DWORD WINAPI di_release(di_obj *me) { return --me->ref; }
static LONG WINAPI di_set_data_format(di_obj *me, const void *fmt)
{
    SHIM_ENTER(); SHIM_LEAVE(); return 0;
}
static LONG WINAPI di_set_coop(di_obj *me, HWND hwnd, DWORD flags)
{
    SHIM_ENTER();
    if (getenv("RAZOR_SHIM_INPUT_LOG"))
        LOG("dinput8", "SetCooperativeLevel mouse=%d flags=%#x", me->is_mouse, flags);
    /* Wine keeps the Windows cursor visible and confines it to the game
     * window while DInput receives XMotionEvent deltas (accelerated screen
     * pixels).  SDL relative mode instead uses XI2 raw device counts, which
     * on a touchpad are much larger than Wine's pixel deltas, so the game
     * cursor flies across the menu.  Grab the pointer in absolute mode:
     * the cursor stays visible, cannot leave the window, and xrel/yrel stay
     * in the same units Wine reports. */
    if (me->is_mouse && !getenv("RAZOR_SHIM_MOUSE_GRAB_OFF")) {
        extern void *user32_get_sdl_window(HWND hwnd);
        SDL_Window *window = (SDL_Window *)user32_get_sdl_window(hwnd);
        if (window) SDL_SetWindowMouseGrab(window, SDL_TRUE);
        SDL_ShowCursor(SDL_ENABLE);
    }
    SHIM_LEAVE(); return 0;
}
static LONG WINAPI di_acquire(di_obj *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI di_unacquire(di_obj *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI di_poll(di_obj *me) { SHIM_ENTER(); SHIM_LEAVE(); return 0; }
static LONG WINAPI di_set_property(di_obj *me, void *guid, DWORD what, void *data)
{
    SHIM_ENTER();
    if (getenv("RAZOR_SHIM_INPUT_LOG"))
        LOG("dinput8", "SetProperty mouse=%d a2=%#x a3=%#x a4=%#x",
            me->is_mouse, (unsigned)(uintptr_t)guid, (unsigned)(uintptr_t)what,
            (unsigned)(uintptr_t)data);
    SHIM_LEAVE(); return 0;
}
/* DIDEVICEOBJECTDATA is 20 bytes on 32-bit Windows.  The game consumes
 * buffered press/release events through GetDeviceData; GetDeviceState alone
 * only updates its held-key flags. */
typedef struct {
    DWORD dwOfs;
    DWORD dwData;
    DWORD dwTimeStamp;
    DWORD dwSequence;
    DWORD uAppData;
} di_event;

#define DI_KEY_EVENTS 64
#define DI_MOUSE_EVENTS 64
static di_event di_key_events[DI_KEY_EVENTS], di_mouse_events[DI_MOUSE_EVENTS];
static int di_key_event_count = 0, di_mouse_event_count = 0;
static DWORD di_event_seq = 1;

static unsigned char dik_code(SDL_Scancode sc);

static void di_queue_event(di_event *q, int *count, int cap, DWORD ofs, DWORD data)
{
    if (*count >= cap) {
        memmove(q, q + 1, sizeof(*q) * (cap - 1));
        *count = cap - 1;
    }
    q[*count].dwOfs = ofs;
    q[*count].dwData = data;
    q[*count].dwTimeStamp = SDL_GetTicks();
    q[*count].dwSequence = di_event_seq++;
    q[*count].uAppData = 0;
    (*count)++;
}

/* Called from the SDL event pump in user32.c. */
void dinput8_push_key(unsigned scancode, int down)
{
    unsigned char dik = dik_code((SDL_Scancode)scancode);
    if (!dik) return;
    if (getenv("RAZOR_SHIM_KEYMAP_LOG"))
        LOG("dinput8", "key sc=%u -> DIK %#x down=%d", scancode, dik, down);
    di_queue_event(di_key_events, &di_key_event_count, DI_KEY_EVENTS, dik, down ? 0x80 : 0);
}

int dinput8_mouse_absolute = 0;

void dinput8_push_mouse_axis(int dx, int dy)
{
    if (getenv("RAZOR_SHIM_MOUSE_LOG"))
        LOG("dinput8", "queue axis dx=%d dy=%d depth=%d", dx, dy, di_mouse_event_count);
    if (dx) di_queue_event(di_mouse_events, &di_mouse_event_count, DI_MOUSE_EVENTS, 0, (DWORD)dx);
    if (dy) di_queue_event(di_mouse_events, &di_mouse_event_count, DI_MOUSE_EVENTS, 4, (DWORD)dy);
}

/* In absolute axis mode the game treats DIMOFS_X/Y as screen coordinates. */
void dinput8_push_mouse_abs(int x, int y)
{
    di_queue_event(di_mouse_events, &di_mouse_event_count, DI_MOUSE_EVENTS, 0, (DWORD)x);
    di_queue_event(di_mouse_events, &di_mouse_event_count, DI_MOUSE_EVENTS, 4, (DWORD)y);
}

void dinput8_push_mouse_button(int button, int down)
{
    DWORD ofs = 0x0c + (button >= 1 && button <= 3 ? button - 1 : 0);
    di_queue_event(di_mouse_events, &di_mouse_event_count, DI_MOUSE_EVENTS, ofs, down ? 0x80 : 0);
}

/* SDL scancode -> DirectInput DIK_* scan code (for the common subset). */
/* SDL mouse button state is unreliable with XTest synthetic events; track
 * it from the events user32_pump_events() already receives. */
unsigned int dinput8_mouse_buttons = 0;
int dinput8_mouse_dx = 0, dinput8_mouse_dy = 0;

/* SDL letter scancodes are ordered alphabetically; DIK_* codes follow the
 * physical QWERTY layout (A,S,D,... then Z,X,C,...).  Use the real physical
 * positions so gameplay reads the same flags a Win32 DirectInput client gets. */
static const unsigned char dik_letters[26] = {
    0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d,
    0x15, 0x2c
};

static unsigned char dik_code(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
        return dik_letters[sc - SDL_SCANCODE_A];
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return 0x02 + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return 0x0b;
    switch (sc) {
        case SDL_SCANCODE_RETURN: return 0x1c;
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_BACKSPACE: return 0x0e;
        case SDL_SCANCODE_TAB: return 0x0f;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_MINUS: return 0x0c;
        case SDL_SCANCODE_EQUALS: return 0x0d;
        case SDL_SCANCODE_LEFTBRACKET: return 0x1a;
        case SDL_SCANCODE_RIGHTBRACKET: return 0x1b;
        case SDL_SCANCODE_BACKSLASH: return 0x2b;
        case SDL_SCANCODE_SEMICOLON: return 0x27;
        case SDL_SCANCODE_APOSTROPHE: return 0x28;
        case SDL_SCANCODE_GRAVE: return 0x29;
        case SDL_SCANCODE_COMMA: return 0x33;
        case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_SLASH: return 0x35;
        case SDL_SCANCODE_CAPSLOCK: return 0x3a;
        case SDL_SCANCODE_LSHIFT: return 0x2a;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_LCTRL: return 0x1d;
        case SDL_SCANCODE_RCTRL: return 0x9d;
        case SDL_SCANCODE_LALT: return 0x38;
        case SDL_SCANCODE_RALT: return 0xb8;
        case SDL_SCANCODE_UP: return 0xc8;
        case SDL_SCANCODE_DOWN: return 0xd0;
        case SDL_SCANCODE_LEFT: return 0xcb;
        case SDL_SCANCODE_RIGHT: return 0xcd;
        default: break;
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return 0x3b + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return 0x4f + (sc - SDL_SCANCODE_KP_1);
    if (sc == SDL_SCANCODE_KP_0) return 0x52;
    return 0;
}

/* Razor converts DIK offsets to characters through a fixed US keyboard table
 * in its writable .data section.  The shim sends physical SDL scancodes as
 * DIK offsets, so patch that table to the live host layout once at startup.
 * Gameplay reads DIK offsets directly and is unaffected. */
#define RAZOR_KEYMAP_TABLE ((unsigned char *)0x7eab20)

static char sym_ascii(SDL_Keycode sym)
{
    if (sym >= 'a' && sym <= 'z') return (char)sym;
    if (sym >= 'A' && sym <= 'Z') return (char)(sym + ('a' - 'A'));
    switch (sym) {
        case SDLK_RETURN: case SDLK_KP_ENTER: return '\r';
        case SDLK_BACKSPACE: return '\b';
        case SDLK_TAB: return '\t';
        case SDLK_SPACE: return ' ';
        default: break;
    }
    if (sym > 0 && sym < 128) return (char)sym;
    return 0;
}

void dinput8_patch_keymap(void)
{
    unsigned char *tab = RAZOR_KEYMAP_TABLE;
    for (int sc = 1; sc < SDL_NUM_SCANCODES; sc++) {
        unsigned char dik = dik_code((SDL_Scancode)sc);
        SDL_Keycode sym;
        char ch;
        if (!dik || dik >= 256) continue;
        sym = SDL_GetKeyFromScancode((SDL_Scancode)sc);
        ch = sym_ascii(sym);
        if (ch) tab[dik] = (unsigned char)ch;
    }
    if (getenv("RAZOR_SHIM_KEYMAP_LOG"))
        LOG("dinput8", "patched keymap: sc20 DIK %#x -> '%c', sc5 DIK %#x -> '%c', sc6 DIK %#x -> '%c', sc26 DIK %#x -> '%c', sc29 DIK %#x -> '%c'",
            dik_code(SDL_SCANCODE_Q), (char)tab[dik_code(SDL_SCANCODE_Q)],
            dik_code(SDL_SCANCODE_B), (char)tab[dik_code(SDL_SCANCODE_B)],
            dik_code(SDL_SCANCODE_C), (char)tab[dik_code(SDL_SCANCODE_C)],
            dik_code(SDL_SCANCODE_W), (char)tab[dik_code(SDL_SCANCODE_W)],
            dik_code(SDL_SCANCODE_Z), (char)tab[dik_code(SDL_SCANCODE_Z)]);
}

static LONG WINAPI di_get_device_state(di_obj *me, DWORD size, void *data)
{
    SHIM_ENTER();
    static int dbg_calls = 0;
    if (getenv("RAZOR_SHIM_INPUT_LOG") && ++dbg_calls <= 30)
        LOG("dinput8", "GetDeviceState calls=%d size=%u mouse=%d caller=%p", dbg_calls, size, me->is_mouse, __builtin_return_address(0));
    if (me->is_mouse) {
        int dx = 0, dy = 0;
        int mx, my;
        Uint32 abs_buttons = SDL_GetMouseState(&mx, &my);
        Uint32 buttons = SDL_GetRelativeMouseState(&dx, &dy) | abs_buttons | dinput8_mouse_buttons;
        dx = dinput8_mouse_dx; dy = dinput8_mouse_dy;
        dinput8_mouse_dx = dinput8_mouse_dy = 0;
        static int dbg_mouse = 0;
        if (getenv("RAZOR_SHIM_MOUSE_LOG") && dbg_mouse++ < 1000)
            LOG("dinput8", "GetDeviceState mouse t=%u dx=%d dy=%d buttons=%#x abs=%#x pos=%d,%d size=%u caller=%p",
                SDL_GetTicks(), dx, dy, buttons, abs_buttons, mx, my, size, __builtin_return_address(0));
        unsigned char *p = data;
        if (size >= 8) {
            *(int *)p = dx; *(int *)(p + 4) = dy;
            if (size >= 12) *(int *)(p + 8) = 0;
            if (size >= 16) {
                p[12] = (buttons & SDL_BUTTON(1)) ? 0x80 : 0;
                p[13] = (buttons & SDL_BUTTON(3)) ? 0x80 : 0;
                p[14] = (buttons & SDL_BUTTON(2)) ? 0x80 : 0;
            }
        }
    } else {
        const Uint8 *keys = SDL_GetKeyboardState(NULL);
        unsigned char *out = data;
        DWORD n = size < 256 ? size : 256;
        memset(out, 0, n);
        for (int sc = 1; sc < SDL_NUM_SCANCODES; sc++) {
            unsigned char dik = dik_code((SDL_Scancode)sc);
            if (dik && dik < n && keys[sc]) out[dik] = 0x80;
        }
        static int dbg_input = 0;
        if (getenv("RAZOR_SHIM_INPUT_LOG") && dbg_input < 20) {
            int found = 0;
            for (DWORD i = 0; i < n; i++) if (out[i]) {
                if (!found) { LOG("dinput8", "keys:"); found = 1; dbg_input++; }
                LOG("dinput8", "  %#x", i);
            }
            if (!found) {
                int raw = 0;
                for (int sc = 1; sc < SDL_NUM_SCANCODES; sc++) if (keys[sc]) raw++;
                if (raw) { LOG("dinput8", "raw SDL keys=%d (no DIK mapping)", raw); dbg_input++; }
            }
        }
    }
    SHIM_LEAVE(); return 0;
}

/* The game polls buffered press/release/axis events with GetDeviceData. */
static LONG WINAPI di_get_device_data(di_obj *me, DWORD size, void *data, DWORD *got)
{
    SHIM_ENTER();
    DWORD n = 0;
    di_event *src = NULL;
    int *count = NULL;
    if (me->is_mouse) { src = di_mouse_events; count = &di_mouse_event_count; }
    else if (me->is_keyboard) { src = di_key_events; count = &di_key_event_count; }
    /* DInput passes cbObjectData in `size` (20) and the requested event
     * count in *got (the game asks for 32).  Using size/sizeof here drained
     * only one event per frame, so touchpad motion queued up and the cursor
     * lagged/jerked. */
    DWORD cap = got ? *got : 0;
    if (cap > DI_MOUSE_EVENTS) cap = DI_MOUSE_EVENTS;
    if (src && count && data) {
        while (n < cap && *count > 0) {
            memcpy((char *)data + n * sizeof(di_event), &src[0], sizeof(di_event));
            memmove(src, src + 1, sizeof(di_event) * (*count - 1));
            (*count)--;
            n++;
        }
    }
    if (got) *got = n;
    if (getenv("RAZOR_SHIM_FPS_LOG")) {
        static DWORD last = 0;
        static int calls = 0, events = 0;
        DWORD now = SDL_GetTicks();
        calls++; events += n;
        if (now - last >= 1000) {
            LOG("dinput8", "FPS data_calls=%d events=%d elapsed=%u", calls, events, now - last);
            last = now; calls = events = 0;
        }
    }
    if (getenv("RAZOR_SHIM_INPUT_LOG") && n) {
        static int dbg_data = 0;
        LOG("dinput8", "GetDeviceData mouse=%d size=%u got=%u first_ofs=%u data=%u caller=%p",
            me->is_mouse, size, n, n ? ((di_event *)data)[0].dwOfs : 0,
            n ? ((di_event *)data)[0].dwData : 0, __builtin_return_address(0));
        (void)dbg_data;
    }
    SHIM_LEAVE(); return 0;
}

static void *di_dev_vtable[32];
static void *di_vtable[16];

static LONG WINAPI di_create_device(di_obj *me, const void *guid, void **out, void *outer)
{
    SHIM_ENTER();
    /* GUID_SysKeyboard has first DWORD 0x6F1D2B61; GUID_SysMouse 0x6F1D2B60. */
    DWORD g = guid ? *(const DWORD *)guid : 0;
    di_obj *dev = calloc(1, sizeof(*dev));
    dev->vtbl = di_dev_vtable; dev->ref = 1;
    dev->is_mouse = (g == 0x6F1D2B60);
    dev->is_keyboard = (g == 0x6F1D2B61);
    if (out) *out = dev;
    LOG("dinput8", "CreateDevice(%08x) mouse=%d", g, dev->is_mouse);
    SHIM_LEAVE(); return 0;
}

static LONG WINAPI DirectInput8Create(HINSTANCE inst, DWORD version, const void *iid,
                                      void **out, void *outer)
{
    SHIM_ENTER();
    di_obj *me = calloc(1, sizeof(*me));
    me->vtbl = di_vtable; me->ref = 1;
    if (out) *out = me;
    LOG("dinput8", "DirectInput8Create(version=%u)", version);
    SHIM_LEAVE(); return 0;
}

void dinput8_init(void)
{
    dinput8_mouse_absolute = getenv("RAZOR_SHIM_MOUSE_ABS") ? 1 : 0;
    for (int i = 0; i < 16; i++) di_vtable[i] = (void *)di_stub;
    di_vtable[0] = (void *)di_query;
    di_vtable[1] = (void *)di_addref;
    di_vtable[2] = (void *)di_release;
    di_vtable[3] = (void *)di_create_device;

    for (int i = 0; i < 32; i++) di_dev_vtable[i] = (void *)di_stub;
    di_dev_vtable[0] = (void *)di_query;
    di_dev_vtable[1] = (void *)di_addref;
    di_dev_vtable[2] = (void *)di_release;
    di_dev_vtable[6] = (void *)di_set_property;
    di_dev_vtable[7] = (void *)di_acquire;
    di_dev_vtable[8] = (void *)di_unacquire;
    di_dev_vtable[9] = (void *)di_get_device_state;
    di_dev_vtable[10] = (void *)di_get_device_data;
    di_dev_vtable[11] = (void *)di_set_data_format;
    di_dev_vtable[13] = (void *)di_set_coop;
    di_dev_vtable[25] = (void *)di_poll;

    registry_add("DINPUT8.dll", "DirectInput8Create", (shim_fn_t)DirectInput8Create);
}
