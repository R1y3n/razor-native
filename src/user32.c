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
#define WM_DESTROY       0x0002
#define WM_MOVE          0x0003
#define WM_SIZE          0x0005
#define WM_ACTIVATE      0x0006
#define WM_SETFOCUS      0x0007
#define WM_KILLFOCUS     0x0008
#define WM_SETTEXT       0x000c
#define WM_GETTEXT       0x000d
#define WM_GETTEXTLENGTH 0x000e
#define WM_PAINT         0x000f
#define WM_CLOSE         0x0010
#define WM_QUIT          0x0012
#define WM_ERASEBKGND    0x0014
#define WM_ACTIVATEAPP   0x001c
#define WM_NCACTIVATE    0x0086
#define WM_NCCREATE      0x0081
#define WM_KEYDOWN       0x0100
#define WM_KEYUP         0x0101
#define WM_CHAR          0x0102
#define WM_COMMAND       0x0111
#define WM_TIMER         0x0113
#define WM_MOUSEMOVE     0x0200
#define WM_LBUTTONDOWN   0x0201
#define WM_LBUTTONUP     0x0202
#define WM_RBUTTONDOWN   0x0204
#define WM_RBUTTONUP     0x0205
#define WM_MBUTTONDOWN   0x0207
#define WM_MBUTTONUP     0x0208
#define WM_MOUSEWHEEL    0x020a
#define WAIT_TIMEOUT     0x0102

/* The game re-centres the pointer with SetCursorPos() every frame.  SDL
 * reports that warp as a synthetic SDL_MOUSEMOTION with a huge xrel/yrel,
 * which used to be fed into DirectInput and made the menu cursor jump
 * around.  Remember warp targets and swallow their delta while still
 * delivering the absolute WM_MOUSEMOVE. */
static int g_warp_pending = 0, g_warp_x = 0, g_warp_y = 0, g_warp_events = 0;

typedef struct wnd_class {
    const char *name;
    WNDPROC proc;
    struct wnd_class *next;
} wnd_class;
static wnd_class *classes = NULL;

typedef struct win_obj {
    HWND self;
    SDL_Window *sdl;
    char title[256];
    char classname[128];
    WNDPROC proc;
    LONG_PTR user;
    DWORD style;
    int x, y, w, h;
    int visible;
    struct win_obj *next;
} win_obj;
static win_obj *windows_list = NULL;

typedef struct msg_node {
    HWND hwnd;
    DWORD message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD time;
    POINT pt;
    struct msg_node *next;
} msg_node;
static msg_node *msg_head = NULL, *msg_tail = NULL;
static int g_quit = 0;

static void post_message(HWND hwnd, DWORD msg, WPARAM wp, LPARAM lp);

static void post_quit_message(int code)
{
    g_quit = 1;
    post_message(NULL, WM_QUIT, (WPARAM)code, 0);
}

/* ---------------- helpers ---------------- */
static win_obj *win_from_handle(HWND h)
{
    for (win_obj *w = windows_list; w; w = w->next) if ((HWND)w == h) return w;
    return NULL;
}

static win_obj *win_from_sdl(SDL_Window *sdl)
{
    for (win_obj *w = windows_list; w; w = w->next) if (w->sdl == sdl) return w;
    return NULL;
}

static void post_message(HWND hwnd, DWORD msg, WPARAM wp, LPARAM lp)
{
    msg_node *n = calloc(1, sizeof(*n));
    n->hwnd = hwnd; n->message = msg; n->wParam = wp; n->lParam = lp;
    n->time = shim_tick_count();
    int mx, my; SDL_GetMouseState(&mx, &my); n->pt.x = mx; n->pt.y = my;
    if (msg_tail) msg_tail->next = n; else msg_head = n;
    msg_tail = n;
}

/* Under SDL the game can miss the activation message Windows normally sends
 * when a window is shown; that message starts the frame loop. */
static void post_activation_messages(win_obj *w)
{
    /* Windows normally sends WM_ACTIVATEAPP before WM_ACTIVATE and then
     * WM_SETFOCUS.  The game's window procedure uses these to leave its
     * startup/splash state; keep them behind a flag until the crash from the
     * early null input-manager global is fully understood. */
    if (getenv("RAZOR_SHIM_FOCUS_MSGS")) {
        post_message(w->self, WM_ACTIVATEAPP, 1, 0);
        post_message(w->self, WM_ACTIVATE, 1, 0);
        return;
    }
    post_message(w->self, WM_ACTIVATE, 1, 0);
}

static DWORD dispatch(win_obj *w, DWORD msg, WPARAM wp, LPARAM lp)
{
    if (!w || !w->proc) return 0;
    WNDPROC p = w->proc;
    if (getenv("RAZOR_SHIM_INPUT_LOG") && msg < 0x200)
        LOG("user32", "dispatch to proc=%p msg=%#x wp=%#x lp=%#x", p, msg, wp, lp);
    if (getenv("RAZOR_SHIM_WND_LOG") && (msg == 1 || msg == 0x81 || msg == 2))
        LOG("user32", "dispatch hwnd=%p proc=%p msg=%#x user=%p", w, p, msg, (void *)(uintptr_t)w->user);
    GAME_FS_ON();
    DWORD r = p((HWND)w, msg, wp, lp);
    GAME_FS_OFF();
    if (getenv("RAZOR_SHIM_INPUT_LOG") && msg < 0x200)
        LOG("user32", "  proc returned %#x", r);
    return r;
}

static WORD vk_for_scancode(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
        return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
        return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return '0';
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 0x1b;
        case SDL_SCANCODE_SPACE: return 0x20;
        case SDL_SCANCODE_RETURN: return 0x0d;
        case SDL_SCANCODE_TAB: return 0x09;
        case SDL_SCANCODE_BACKSPACE: return 0x08;
        case SDL_SCANCODE_LSHIFT: return 0xa0;
        case SDL_SCANCODE_RSHIFT: return 0xa1;
        case SDL_SCANCODE_LCTRL: return 0xa2;
        case SDL_SCANCODE_RCTRL: return 0xa3;
        case SDL_SCANCODE_LALT: return 0xa4;
        case SDL_SCANCODE_RALT: return 0xa5;
        case SDL_SCANCODE_UP: return 0x26;
        case SDL_SCANCODE_DOWN: return 0x28;
        case SDL_SCANCODE_LEFT: return 0x25;
        case SDL_SCANCODE_RIGHT: return 0x27;
        case SDL_SCANCODE_HOME: return 0x24;
        case SDL_SCANCODE_END: return 0x23;
        case SDL_SCANCODE_PAGEUP: return 0x21;
        case SDL_SCANCODE_PAGEDOWN: return 0x22;
        case SDL_SCANCODE_INSERT: return 0x2d;
        case SDL_SCANCODE_DELETE: return 0x2e;
        case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI: return 0x5b;
        default: break;
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)
        return 0x70 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9)
        return 0x60 + (sc - SDL_SCANCODE_KP_1);
    if (sc == SDL_SCANCODE_KP_0) return 0x60;
    return 0;
}

extern unsigned int dinput8_mouse_buttons;
extern int dinput8_mouse_dx, dinput8_mouse_dy;
void dinput8_push_key(unsigned scancode, int down);
void dinput8_push_mouse_axis(int dx, int dy);
void dinput8_push_mouse_abs(int x, int y);
extern int dinput8_mouse_absolute;
void dinput8_push_mouse_button(int button, int down);

void user32_pump_events(void)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        SDL_Window *focus = NULL;
        if (ev.type == SDL_WINDOWEVENT)
            focus = SDL_GetWindowFromID(ev.window.windowID);
        else if (ev.type >= SDL_KEYDOWN && ev.type <= SDL_KEYUP)
            focus = SDL_GetKeyboardFocus();
        else if (ev.type >= SDL_MOUSEMOTION && ev.type <= SDL_MOUSEWHEEL)
            focus = SDL_GetMouseFocus();
        /* SDL_TEXTINPUT has no focus query; use the keyboard focus window. */
        if (!focus && ev.type == SDL_TEXTINPUT)
            focus = SDL_GetKeyboardFocus();
        win_obj *w = focus ? win_from_sdl(focus) : NULL;
        HWND hwnd = w ? (HWND)w : NULL;
        switch (ev.type) {
            case SDL_WINDOWEVENT:
                switch (ev.window.event) {
                    case SDL_WINDOWEVENT_CLOSE:
                        post_message(hwnd, WM_CLOSE, 0, 0); break;
                    case SDL_WINDOWEVENT_RESIZED:
                        if (w) { w->w = ev.window.data1; w->h = ev.window.data2; }
                        post_message(hwnd, WM_SIZE, 0,
                                     (LPARAM)((ev.window.data2 << 16) | ev.window.data1));
                        break;
                    case SDL_WINDOWEVENT_FOCUS_GAINED:
                        /* SDL drops the pointer grab when the window loses
                         * focus; re-acquire it so the cursor stays visible,
                         * confined, and Wine-compatible after alt-tab. */
                        if (w && !getenv("RAZOR_SHIM_MOUSE_GRAB_OFF")) {
                            SDL_SetWindowMouseGrab(focus, SDL_TRUE);
                            SDL_ShowCursor(SDL_ENABLE);
                        }
                        /* fall through */
                    case SDL_WINDOWEVENT_FOCUS_LOST:
                        /* The game crashes on WM_SETFOCUS/WM_ACTIVATEAPP
                         * (game global 0xc61298 is null at that point).
                         * WM_ACTIVATE is synthesized separately. */
                        break;
                    default: break;
                }
                break;
            case SDL_KEYDOWN: case SDL_KEYUP: {
                WORD vk = vk_for_scancode(ev.key.keysym.scancode);
                int down = ev.type == SDL_KEYDOWN;
                DWORD lp = 1 | ((DWORD)ev.key.keysym.scancode << 16);
                if (getenv("RAZOR_SHIM_INPUT_LOG"))
                    LOG("user32", "SDL key sc=%d vk=%#x down=%d", ev.key.keysym.scancode, vk, down);
                if (!ev.key.repeat) dinput8_push_key(ev.key.keysym.scancode, down);
                post_message(hwnd, down ? WM_KEYDOWN : WM_KEYUP, vk, lp);
                /* Text-entry dialogs in Razor read WM_CHAR, not DirectInput.
                 * SDL_TEXTINPUT is not started by the game, so synthesize the
                 * translated ASCII character from the key-down event. */
                if (down && !ev.key.repeat) {
                    SDL_Keycode sym = ev.key.keysym.sym;
                    if (sym >= 0x20 && sym <= 0x7e)
                        post_message(hwnd, WM_CHAR, (WPARAM)(unsigned)sym, 1);
                }
                break;
            }
            case SDL_TEXTINPUT:
                if (ev.text.text[0])
                    post_message(hwnd, WM_CHAR, (WPARAM)(unsigned char)ev.text.text[0], 1);
                break;
            case SDL_MOUSEMOTION: {
                int warp = 0;
                if (g_warp_pending) {
                    int ddx = ev.motion.x - g_warp_x;
                    int ddy = ev.motion.y - g_warp_y;
                    if ((ddx < 0 ? -ddx : ddx) <= 2 && (ddy < 0 ? -ddy : ddy) <= 2)
                        warp = 1;
                    else if (--g_warp_events <= 0)
                        warp = 1; /* stale warp, do not swallow real input */
                }
                if (warp) g_warp_pending = 0;
                else {
                    dinput8_mouse_dx += ev.motion.xrel;
                    dinput8_mouse_dy += ev.motion.yrel;
                    if (ev.motion.xrel || ev.motion.yrel) {
                        if (dinput8_mouse_absolute)
                            dinput8_push_mouse_abs(ev.motion.x, ev.motion.y);
                        else
                            dinput8_push_mouse_axis(ev.motion.xrel, ev.motion.yrel);
                    }
                }
                if (getenv("RAZOR_SHIM_MOUSE_LOG"))
                    LOG("user32", "motion %d,%d rel=%d,%d warp=%d", ev.motion.x,
                        ev.motion.y, ev.motion.xrel, ev.motion.yrel, warp);
                post_message(hwnd, WM_MOUSEMOVE,
                             (ev.motion.state & 1 ? 1 : 0) |
                             (ev.motion.state & 4 ? 2 : 0) |
                             (ev.motion.state & 2 ? 16 : 0),
                             (LPARAM)((ev.motion.y << 16) | (ev.motion.x & 0xffff)));
                break;
            }
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
                if (getenv("RAZOR_SHIM_INPUT_LOG"))
                    LOG("user32", "SDL mouse button=%d down=%d x=%d y=%d", ev.button.button, ev.type == SDL_MOUSEBUTTONDOWN, ev.button.x, ev.button.y);
                int down = ev.type == SDL_MOUSEBUTTONDOWN;
                if (ev.button.button >= 1 && ev.button.button <= 3) {
                    Uint32 bit = SDL_BUTTON(ev.button.button);
                    if (down) dinput8_mouse_buttons |= bit;
                    else dinput8_mouse_buttons &= ~bit;
                    dinput8_push_mouse_button(ev.button.button, down);
                }
                DWORD msg = 0, key = 0;
                if (ev.button.button == SDL_BUTTON_LEFT) { msg = down ? WM_LBUTTONDOWN : WM_LBUTTONUP; key = 1; }
                else if (ev.button.button == SDL_BUTTON_RIGHT) { msg = down ? WM_RBUTTONDOWN : WM_RBUTTONUP; key = 2; }
                else if (ev.button.button == SDL_BUTTON_MIDDLE) { msg = down ? WM_MBUTTONDOWN : WM_MBUTTONUP; key = 16; }
                if (msg) post_message(hwnd, msg, key,
                        (LPARAM)((ev.button.y << 16) | (ev.button.x & 0xffff)));
                break;
            }
            case SDL_MOUSEWHEEL:
                post_message(hwnd, WM_MOUSEWHEEL,
                             (WPARAM)(DWORD)(short)ev.wheel.y << 16, 0);
                break;
            default: break;
        }
    }
}

/* ---------------- shims ---------------- */
static ATOM WINAPI RegisterClassA(const void *wc)
{
    SHIM_ENTER();
    /* WNDCLASSA.lpszClassName is at offset 36, not 40. */
    const char *name = *(const char *const *)((const char *)wc + 36);
    WNDPROC proc = *(WNDPROC *)((const char *)wc + 4);
    wnd_class *c = classes;
    while (c && strcmp(c->name, name ? name : "")) c = c->next;
    if (!c) {
        c = calloc(1, sizeof(*c));
        c->name = strdup(name ? name : "");
        c->proc = proc;
        c->next = classes; classes = c;
    } else c->proc = proc;
    SHIM_LEAVE();
    return (ATOM)(uintptr_t)c;
}

/* The game keeps its own cursor at the client centre and moves it with
 * relative DirectInput deltas.  Centre the real SDL pointer once at startup so
 * absolute pointer positions and the game's virtual cursor start aligned. */
static void center_mouse_once(win_obj *w)
{
    static int centered = 0;
    if (centered || !w || !w->sdl) return;
    centered = 1;
    int cx = w->w / 2, cy = w->h / 2;
    SDL_WarpMouseInWindow(w->sdl, cx, cy);
    int mx, my;
    SDL_GetMouseState(&mx, &my);
    if (mx == cx && my == cy) return;
    g_warp_pending = 1;
    g_warp_x = cx; g_warp_y = cy;
    g_warp_events = 2;
}

static HWND WINAPI CreateWindowExA(DWORD exstyle, const char *classname,
        const char *title, DWORD style, int x, int y, int w, int h,
        HWND parent, HMENU menu, HINSTANCE inst, void *param)
{
    SHIM_ENTER();
    TRACE("CreateWindowExA(%s, %s, %dx%d @ %d,%d) fs=%04x", classname ? classname : "?",
          title ? title : "?", w, h, x, y, rtl_current_fs());
    wnd_class *c = classes;
    while (c && strcmp(c->name, classname ? classname : "")) c = c->next;

    if (x == 0x80000000 /* CW_USEDEFAULT */) x = 100;
    if (y == 0x80000000) y = 100;
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;

    win_obj *win = calloc(1, sizeof(*win));
    win->sdl = SDL_CreateWindow(title ? title : "Razor", x, y, w, h,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win->sdl) {
        FIXME("SDL_CreateWindow failed: %s", SDL_GetError());
        free(win); SHIM_LEAVE(); return NULL;
    }
    win->self = (HWND)win;
    win->x = x; win->y = y; win->w = w; win->h = h;
    win->style = style;
    snprintf(win->title, sizeof(win->title), "%s", title ? title : "");
    snprintf(win->classname, sizeof(win->classname), "%s", classname ? classname : "");
    win->proc = c ? c->proc : NULL;
    if (getenv("RAZOR_SHIM_WND_LOG"))
        LOG("user32", "CreateWindowExA hwnd=%p proc=%p param=%p style=%#x",
            win->self, (void *)(uintptr_t)win->proc, param, style);
    win->next = windows_list; windows_list = win;
    g_main_hwnd = win->self;

    if (style & 0x10000000 /* WS_VISIBLE */) {
        SDL_ShowWindow(win->sdl);
        win->visible = 1;
        center_mouse_once(win);
    }
    if (win->proc) {
        /* WM_NCCREATE/WM_CREATE receive a CREATESTRUCT*, not the raw
         * lpCreateParams value.  The game reads lpCreateParams out of it to
         * set GWLP_USERDATA. */
        struct create_struct {
            void *lpCreateParams;
            void *hInstance;
            void *hMenu;
            HWND hwndParent;
            int cy, cx, y, x;
            LONG style;
            const char *lpszName;
            const char *lpszClass;
            DWORD dwExStyle;
        } cs;
        memset(&cs, 0, sizeof(cs));
        cs.lpCreateParams = param;
        cs.hInstance = inst;
        cs.hMenu = menu;
        cs.hwndParent = parent;
        cs.cx = w; cs.cy = h; cs.x = x; cs.y = y;
        cs.style = style;
        cs.lpszName = title;
        cs.lpszClass = classname;
        cs.dwExStyle = exstyle;
        dispatch(win, WM_NCCREATE, 0, (LPARAM)&cs);
        dispatch(win, WM_CREATE, 0, (LPARAM)&cs);
        post_activation_messages(win);
    }
    SHIM_LEAVE();
    return win->self;
}

static BOOL WINAPI ShowWindow(HWND hwnd, int cmd)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd); BOOL r = FALSE;
    if (w) {
        switch (cmd) {
            case 0 /* SW_HIDE */: SDL_HideWindow(w->sdl); w->visible = 0; break;
            case 5: case 3: case 9: SDL_ShowWindow(w->sdl); w->visible = 1; break;
            case 2: case 6: SDL_MinimizeWindow(w->sdl); break;
            case 11: SDL_RestoreWindow(w->sdl); break;
            default: SDL_ShowWindow(w->sdl); w->visible = 1; break;
        }
        if (w->visible) {
            center_mouse_once(w);
            post_activation_messages(w);
        }
        r = TRUE;
    }
    SHIM_LEAVE(); return r;
}

static BOOL WINAPI UpdateWindow(HWND hwnd)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd);
    if (w && w->proc) { dispatch(w, WM_PAINT, 0, 0); SHIM_LEAVE(); return TRUE; }
    SHIM_LEAVE(); return FALSE;
}

static BOOL WINAPI DestroyWindow(HWND hwnd)
{
    SHIM_ENTER();
    win_obj **pp = &windows_list;
    while (*pp && (HWND)*pp != hwnd) pp = &(*pp)->next;
    BOOL r = FALSE;
    if (*pp) {
        win_obj *w = *pp;
        /* Keep the window reachable while the game handles WM_DESTROY: its
         * subclass WndProc reads GWLP_USERDATA from this window.  Unlinking
         * first made that lookup return 0 and crashed on the object vtable. */
        dispatch(w, WM_DESTROY, 0, 0);
        pp = &windows_list;
        while (*pp && *pp != w) pp = &(*pp)->next;
        if (*pp == w) *pp = w->next;
        SDL_DestroyWindow(w->sdl);
        free(w);
        SHIM_LEAVE(); return TRUE;
    }
    SHIM_LEAVE(); return r;
}

static LRESULT WINAPI DefWindowProcA(HWND hwnd, DWORD msg, WPARAM wp, LPARAM lp)
{
    SHIM_ENTER();
    LRESULT r = 0;
    win_obj *w = win_from_handle(hwnd);
    switch (msg) {
        case WM_NCCREATE: case WM_NCACTIVATE: r = TRUE; break;
        case WM_ERASEBKGND: r = TRUE; break;
        case WM_DESTROY: case WM_CLOSE: post_quit_message(0); r = 0; break;
        case WM_GETTEXT:
            if (w && wp && w->title[0]) {
                size_t n = strlen(w->title);
                if (n > wp - 1) n = wp - 1;
                memcpy((char *)lp, w->title, n); ((char *)lp)[n] = 0; r = n;
            }
            break;
        case WM_GETTEXTLENGTH: r = w ? strlen(w->title) : 0; break;
        case WM_SIZE: case WM_MOVE: case WM_SETTEXT: case WM_PAINT:
        case WM_SETFOCUS: case WM_KILLFOCUS: r = 0; break;
        default: r = 0; break;
    }
    SHIM_LEAVE(); return r;
}

static void WINAPI PostQuitMessage(int code)
{
    SHIM_ENTER(); post_quit_message(code); SHIM_LEAVE();
}

static BOOL WINAPI PeekMessageA(void *msg, HWND hwnd, UINT min, UINT max, UINT remove)
{
    SHIM_ENTER();
    user32_pump_events();
    BOOL r = FALSE;
    /* Win32 treats (0, 0) as "no message range filter", not as range [0,0]. */
    BOOL any_message = (min == 0 && max == 0);
    msg_node *prev = NULL;
    msg_node **pp = &msg_head;
    while (*pp) {
        msg_node *n = *pp;
        if ((!hwnd || n->hwnd == hwnd || (hwnd == (HWND)-1 && n->hwnd == NULL)) &&
            (any_message || (n->message >= min && n->message <= max))) {
            if (msg) {
                void *m = msg;
                *(HWND *)((char *)m + 0) = n->hwnd;
                *(DWORD *)((char *)m + 4) = n->message;
                *(WPARAM *)((char *)m + 8) = n->wParam;
                *(LPARAM *)((char *)m + 12) = n->lParam;
                *(DWORD *)((char *)m + 16) = n->time;
                *(POINT *)((char *)m + 20) = n->pt;
            }
            if (remove & 1) {
                if (prev) prev->next = n->next; else msg_head = n->next;
                if (msg_tail == n) msg_tail = prev;
                free(n);
            }
            r = TRUE; break;
        }
        prev = n;
        pp = &n->next;
    }
    SHIM_LEAVE();
    return r;
}

static BOOL WINAPI GetMessageA(void *msg, HWND hwnd, UINT min, UINT max)
{
    SHIM_ENTER();
    for (;;) {
        if (PeekMessageA(msg, hwnd, min, max, 1)) {
            BOOL r = *(DWORD *)((char *)msg + 4) != WM_QUIT;
            SHIM_LEAVE(); return r;
        }
        SDL_WaitEventTimeout(NULL, 10);
    }
}

static BOOL WINAPI TranslateMessage(const void *msg)
{
    SHIM_ENTER();
    DWORD m = *(DWORD *)((const char *)msg + 4);
    WPARAM wp = *(WPARAM *)((const char *)msg + 8);
    BOOL r = FALSE;
    if (m == WM_KEYDOWN) {
        int ch = 0;
        if (wp >= 'A' && wp <= 'Z') ch = (int)wp + 32;
        else if (wp >= '0' && wp <= '9' || wp == ' ' || wp == 0x0d) ch = (int)wp;
        if (ch) { post_message(*(HWND *)((const char *)msg + 0), WM_CHAR, ch, 1); r = TRUE; }
    }
    SHIM_LEAVE(); return r;
}

static LRESULT WINAPI DispatchMessageA(const void *msg)
{
    SHIM_ENTER();
    HWND hwnd = *(HWND *)((const char *)msg + 0);
    DWORD m = *(DWORD *)((const char *)msg + 4);
    WPARAM wp = *(WPARAM *)((const char *)msg + 8);
    LPARAM lp = *(LPARAM *)((const char *)msg + 12);
    win_obj *w = win_from_handle(hwnd);
    LRESULT r = 0;
    if (getenv("RAZOR_SHIM_INPUT_LOG") && (m == WM_KEYDOWN || m == WM_KEYUP ||
        m == WM_CHAR || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP))
        LOG("user32", "Dispatch msg=%#x hwnd=%p wp=%#x", m, hwnd, wp);
    if (w && w->proc) {
        GAME_FS_ON();
        r = w->proc(hwnd, m, wp, lp);
        GAME_FS_OFF();
        if (getenv("RAZOR_SHIM_INPUT_LOG") && (m == WM_KEYDOWN || m == WM_KEYUP ||
            m == WM_CHAR || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP))
            LOG("user32", "  Dispatch ret=%#x", r);
    } else if (m == WM_QUIT) g_quit = 1;
    SHIM_LEAVE(); return r;
}

static LRESULT WINAPI SendMessageA(HWND hwnd, DWORD msg, WPARAM wp, LPARAM lp)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd);
    LRESULT r = 0;
    if (w && w->proc) {
        GAME_FS_ON();
        r = w->proc(hwnd, msg, wp, lp);
        GAME_FS_OFF();
    }
    SHIM_LEAVE(); return r;
}

static DWORD WINAPI MsgWaitForMultipleObjects(DWORD count, HANDLE *handles,
                                              BOOL all, DWORD ms)
{
    SHIM_ENTER();
    (void)count; (void)handles; (void)all; /* handle waits are still ignored */
    DWORD r = WAIT_TIMEOUT;
    DWORD start = shim_tick_count();
    for (;;) {
        user32_pump_events();
        if (msg_head) { r = 0x7ff; break; } /* WAIT_OBJECT_0 + 1 */
        if (ms != 0xffffffff &&
            (DWORD)(shim_tick_count() - start) >= ms) break;
        SDL_Delay(10);
    }
    SHIM_LEAVE(); return r;
}

static LONG WINAPI GetWindowLongA(HWND hwnd, int idx)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd); LONG r = 0;
    if (w) {
        switch (idx) {
            case -4: r = (LONG)(uintptr_t)w->proc; break;
            case -21: r = (LONG)w->user; break;
            case -16: r = (LONG)w->style; break;
            case -12: r = 0; break;
        }
    }
    if (getenv("RAZOR_SHIM_WND_LOG") && idx == -21)
        LOG("user32", "GetWindowLongA(%p,-21) = %p", hwnd, (void *)(uintptr_t)r);
    SHIM_LEAVE(); return r;
}

static LONG WINAPI SetWindowLongA(HWND hwnd, int idx, LONG val)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd); LONG old = 0;
    if (w) {
        switch (idx) {
            case -4: old = (LONG)(uintptr_t)w->proc; w->proc = (WNDPROC)(uintptr_t)val; break;
            case -21: old = (LONG)w->user; w->user = (LONG_PTR)val; break;
            case -16: old = (LONG)w->style; w->style = (DWORD)val; break;
        }
    }
    if (getenv("RAZOR_SHIM_WND_LOG") && idx == -21)
        LOG("user32", "SetWindowLongA(%p,-21,%p) old=%p", hwnd, (void *)(uintptr_t)val,
            (void *)(uintptr_t)old);
    SHIM_LEAVE(); return old;
}

static BOOL WINAPI SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd); BOOL r = FALSE;
    if (w) {
        if (!(flags & 0x0001)) SDL_SetWindowSize(w->sdl, cx, cy), w->w = cx, w->h = cy;
        if (!(flags & 0x0002)) SDL_SetWindowPosition(w->sdl, x, y), w->x = x, w->y = y;
        if (flags & 0x0040) { SDL_ShowWindow(w->sdl); w->visible = 1; }
        if (flags & 0x0080) { SDL_HideWindow(w->sdl); w->visible = 0; }
        if (flags & 0x0010) SDL_RaiseWindow(w->sdl);
        r = TRUE;
    }
    SHIM_LEAVE(); return r;
}

static BOOL WINAPI AdjustWindowRect(RECT *rect, DWORD style, BOOL menu)
{
    SHIM_ENTER();
    int dx = 4, dy = 4, top = 22;
    if (style & 0x00400000 /* WS_THICKFRAME */) { dx = 8; dy = 8; top = 26; }
    rect->left -= dx; rect->top -= top; rect->right += dx; rect->bottom += dy;
    SHIM_LEAVE(); return TRUE;
}

static BOOL WINAPI GetClientRect(HWND hwnd, RECT *rect)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd);
    if (w) { int x, y; SDL_GetWindowSize(w->sdl, &x, &y); rect->left = rect->top = 0; rect->right = x; rect->bottom = y; }
    else memset(rect, 0, sizeof(*rect));
    SHIM_LEAVE(); return TRUE;
}

static BOOL WINAPI SetForegroundWindow(HWND hwnd)
{
    SHIM_ENTER(); win_obj *w = win_from_handle(hwnd);
    if (w) SDL_RaiseWindow(w->sdl);
    SHIM_LEAVE(); return TRUE;
}
static HWND WINAPI SetFocus(HWND hwnd)
{
    SHIM_ENTER(); win_obj *w = win_from_handle(hwnd);
    if (w) SDL_RaiseWindow(w->sdl);
    SHIM_LEAVE(); return hwnd;
}

static BOOL WINAPI IsWindow(HWND hwnd)
{
    SHIM_ENTER(); BOOL r = win_from_handle(hwnd) != NULL; SHIM_LEAVE(); return r;
}
static HWND WINAPI GetDesktopWindow(void) { SHIM_ENTER(); SHIM_LEAVE(); return (HWND)(uintptr_t)0xdead; }

static BOOL WINAPI EnumWindows(BOOL (CALLBACK *cb)(HWND, LPARAM), LPARAM param)
{
    SHIM_ENTER();
    BOOL r = TRUE;
    GAME_FS_ON();
    for (win_obj *w = windows_list; w; w = w->next)
        if (!cb((HWND)w, param)) { r = FALSE; break; }
    GAME_FS_OFF();
    SHIM_LEAVE(); return r;
}

static HWND WINAPI FindWindowA(const char *classname, const char *title)
{
    SHIM_ENTER();
    HWND r = NULL;
    for (win_obj *w = windows_list; w; w = w->next) {
        if (classname && strcmp(classname, w->classname)) continue;
        if (title && strcmp(title, w->title)) continue;
        r = (HWND)w; break;
    }
    SHIM_LEAVE(); return r;
}

static int WINAPI GetWindowTextA(HWND hwnd, char *buf, int max)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(hwnd); int n = 0;
    if (w && buf && max > 0) {
        n = strlen(w->title); if (n > max - 1) n = max - 1;
        memcpy(buf, w->title, n); buf[n] = 0;
    }
    SHIM_LEAVE(); return n;
}

static int WINAPI MessageBoxA(HWND hwnd, const char *text, const char *caption, UINT type)
{
    SHIM_ENTER();
    (void)hwnd;
    /* Do not open a modal SDL dialog: automated runs must not block.  The
     * game's assertion handler uses MB_YESNO and treats IDNO as "abort", so
     * return a safe negative answer instead of IDOK (which would continue
     * with a null resource and crash). */
    LOG("user32", "MessageBoxA type=0x%x caption=%s text=%s",
        type, caption ? caption : "", text ? text : "");
    unsigned buttons = type & 0xf;
    int r = 1; /* IDOK */
    if (buttons == 3 || buttons == 4 || buttons == 5 || buttons == 6)
        r = 7; /* IDNO / IDCANCEL: abort rather than continue with bad data */
    SHIM_LEAVE();
    return r;
}

static int WINAPI GetSystemMetrics(int index)
{
    SHIM_ENTER();
    SDL_DisplayMode dm;
    int r = 0;
    if (SDL_GetDesktopDisplayMode(0, &dm) == 0) {
        switch (index) {
            case 0: case 16: r = dm.w; break;      /* CXSCREEN, CXFULLSCREEN */
            case 1: case 17: r = dm.h; break;      /* CYSCREEN, CYFULLSCREEN */
        }
    }
    switch (index) {
        case 2: r = 4; break;   /* CXBORDER */
        case 3: r = 4; break;   /* CYBORDER */
        case 5: r = 8; break;   /* CXSIZEFRAME */
        case 6: r = 8; break;   /* CYSIZEFRAME */
        case 8: r = 20; break;  /* CYCAPTION */
        case 32: r = 8; break;  /* CXFRAME */
        case 33: r = 8; break;  /* CYFRAME */
        case 23: r = 1; break;  /* CMOUSEBUTTONS */
        case 43: r = 1; break;  /* CMOUSEWHEELPRESENT */
    }
    SHIM_LEAVE(); return r;
}

static HCURSOR WINAPI LoadCursorA(HINSTANCE inst, const char *name)
{
    SHIM_ENTER();
    HCURSOR h = (HCURSOR)(uintptr_t)(name && ((uintptr_t)name) <= 65535 ? (uintptr_t)name : 1);
    SHIM_LEAVE(); return h;
}
static HICON WINAPI LoadIconA(HINSTANCE inst, const char *name)
{
    SHIM_ENTER(); SHIM_LEAVE(); return (HICON)(uintptr_t)1;
}
static HCURSOR WINAPI SetCursor(HCURSOR cursor)
{
    SHIM_ENTER(); SDL_ShowCursor(cursor ? 1 : 0); SHIM_LEAVE(); return cursor;
}
static void WINAPI SetRect(RECT *r, int x1, int y1, int x2, int y2)
{
    SHIM_ENTER(); r->left = x1; r->top = y1; r->right = x2; r->bottom = y2; SHIM_LEAVE();
}
static BOOL WINAPI ClipCursor(const RECT *rect)
{
    SHIM_ENTER();
    if (getenv("RAZOR_SHIM_INPUT_LOG"))
        LOG("user32", "ClipCursor %s", rect ? "set" : "clear");
    /* Clipping is not the same as relative mouse mode: the menu needs the
     * real pointer position to keep tracking correctly. */
    SHIM_LEAVE(); return TRUE;
}
static BOOL WINAPI GetClipCursor(RECT *rect)
{
    SHIM_ENTER();
    win_obj *w = win_from_handle(g_main_hwnd);
    if (w) { rect->left = 0; rect->top = 0; rect->right = w->w; rect->bottom = w->h; }
    else memset(rect, 0, sizeof(*rect));
    SHIM_LEAVE(); return TRUE;
}
static BOOL WINAPI SetCursorPos(int x, int y)
{
    SHIM_ENTER();
    if (getenv("RAZOR_SHIM_INPUT_LOG"))
        LOG("user32", "SetCursorPos %d,%d (ignored: game tracks a virtual cursor)", x, y);
    /* The game re-centres the pointer every frame but reads only DirectInput
     * relative deltas.  Warping the SDL pointer created a synthetic motion
     * event that was fed back as a huge delta, throwing off the virtual
     * cursor.  Keeping the real pointer where the user put it matches Wine. */
    g_warp_pending = 0;
    SHIM_LEAVE(); return TRUE;
}

/* Used by the Direct3D shim to obtain the SDL window behind an HWND. */
void *user32_get_sdl_window(HWND hwnd)
{
    win_obj *w = win_from_handle(hwnd);
    return w ? w->sdl : NULL;
}

/* ---------------- registration ---------------- */
#define U(f) registry_add("USER32.dll", #f, (shim_fn_t)f)
void user32_init(void)
{
    U(RegisterClassA); U(CreateWindowExA); U(ShowWindow); U(UpdateWindow);
    U(DestroyWindow); U(DefWindowProcA); U(PostQuitMessage);
    U(PeekMessageA); U(GetMessageA); U(TranslateMessage); U(DispatchMessageA);
    U(SendMessageA); U(MsgWaitForMultipleObjects);
    U(GetWindowLongA); U(SetWindowLongA); U(SetWindowPos); U(AdjustWindowRect);
    U(GetClientRect); U(SetForegroundWindow); U(SetFocus); U(IsWindow);
    U(GetDesktopWindow); U(EnumWindows); U(FindWindowA); U(GetWindowTextA);
    U(MessageBoxA); U(GetSystemMetrics); U(LoadCursorA); U(LoadIconA);
    U(SetCursor); U(SetRect); U(ClipCursor); U(GetClipCursor); U(SetCursorPos);
}
