/* Kit11 host overlay (ce_host_menu.cpp): a host-only panel drawn on MCC's own
   D3D11 swapchain, behind a C interface (ce_host_menu.h) the C runtime drives
   from its worker thread. Normal flavor: diagnostics only, as in 0.6.0.
   Dev flavor (0.6.1): the panel is the Dev menu. Its buttons and the F5..F8
   keys QUEUE a Dev command through the runtime bridge (dev_request); nothing in
   this file applies a command, calls the engine or reads engine memory. The
   list below still holds for both flavors, with that one addition.

   What this module is allowed to do:
     - hook IDXGISwapChain::Present and ::ResizeBuffers through the same
       MinHook the runtime already uses, after verifying both vtable slots
       resolve inside the system dxgi.dll, and forward both calls exactly;
     - filter to this process's top-level windows (the DLL only activates in
       the hash-verified MCC process, so a top-level in-process swapchain is
       MCC's render window);
     - subclass the window procedure, preserve the original one and restore it
       only while it is still ours;
     - read published C4AuthSnapshot copies and render disabled placeholder
       rows with their exact refusal reason.

   What it must never do (and does not):
     - no world mutation, no engine function call, no packet, no command
       submission; every widget is disabled and there is no code path from a
       widget to anything but local ImGui state;
     - no DllMain work: installation happens on the worker thread;
     - no chasing of raw engine pointers from the render thread: the only
       engine-derived data is the published snapshot copy;
     - no memset/zeroing of gameplay actions: while the menu is open the local
       window's keyboard/mouse messages are consumed by the menu (pure policy
       C4MenuConsumeMessage), and WM_INPUT raw input is swallowed too except
       release-only packets (see "raw input while the menu is open"). XInput
       (controllers) still bypasses the window procedure and is NOT neutralized.

   ImGui is the pinned upstream copy in third_party/imgui (see its
   PROVENANCE.md); AlphaRing was used as a reference for the approach only,
   none of its code, managers or dependency stack is copied. */

#include <windows.h>
#include <d3d11.h>
#include <d3dcommon.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#define DIRECTINPUT_VERSION 0x0800
#include "MinHook.h"
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"
#include "ce_host_menu.h"

/* imgui_impl_win32.h keeps its WndProcHandler prototype behind an #if 0
   (upstream: "you should COPY the line below"); declared here as documented,
   with the backend's own (C++) linkage. */
IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

/* ---------------- shared state ---------------- */
static C4OverlayHost g_host;
static volatile LONG g_installed;     /* hooks are in */
static volatile LONG g_dead;          /* quiesce: everything becomes pass-through */
static volatile LONG g_render_failed; /* one render failure disables drawing forever */

/* g_state_lock guards device/render state AND every ImGui call (frame on the
   render thread, WndProcHandler on the window thread). g_menu_lock guards the
   C4MenuState; it is only ever taken while holding g_state_lock, or alone. */
static SRWLOCK g_state_lock = SRWLOCK_INIT;
static SRWLOCK g_menu_lock = SRWLOCK_INIT;
static bool g_imgui_ready;

/* WndProc must NEVER wait for render state. Win32 capture APIs synchronously
   reenter WndProc, and DXGI may wait for the window thread. Keep backend calls
   on the window thread, deferring scalar input until it can TRY the state lock.
   No backend callback executes while the queue lock is held. */
struct C4WindowInput { HWND window; UINT message; WPARAM w; LPARAM l; };
static SRWLOCK g_input_lock = SRWLOCK_INIT;
static C4WindowInput g_input[128];
static unsigned g_input_count;
static bool g_input_reset;
static UINT g_input_message;
static volatile LONG g_input_posted;

static bool c4_is_window_input(UINT m) {
    return (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) ||
           (m >= WM_KEYFIRST && m <= WM_KEYLAST) ||
           m == WM_NCMOUSEMOVE || m == WM_MOUSELEAVE || m == WM_NCMOUSELEAVE ||
           m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_INPUTLANGCHANGE ||
           m == WM_SETCURSOR || m == WM_DEVICECHANGE;
}
static void c4_input_post(HWND window) {
    AcquireSRWLockShared(&g_input_lock);
    bool pending = g_input_count != 0 || g_input_reset;
    ReleaseSRWLockShared(&g_input_lock);
    if (pending && g_input_message && !g_dead &&
        InterlockedCompareExchange(&g_input_posted, 1, 0) == 0) {
        if (!PostMessageW(window, g_input_message, 0, 0)) InterlockedExchange(&g_input_posted, 0);
    }
}
static void c4_input_clear(HWND window) {
    AcquireSRWLockExclusive(&g_input_lock);
    g_input_count = 0; g_input_reset = true;
    ReleaseSRWLockExclusive(&g_input_lock);
    c4_input_post(window);
}
static void c4_input_enqueue(HWND h, UINT m, WPARAM w, LPARAM l) {
    AcquireSRWLockExclusive(&g_input_lock);
    if (g_input_count && m == WM_MOUSEMOVE && g_input[g_input_count - 1].message == m)
        g_input[g_input_count - 1] = {h, m, w, l};
    else {
        if (g_input_count == sizeof g_input / sizeof g_input[0]) {
            /* Do not silently lose a key/button release: reset local input. */
            g_input_count = 0; g_input_reset = true;
        }
        g_input[g_input_count++] = {h, m, w, l};
    }
    ReleaseSRWLockExclusive(&g_input_lock);
}
/* ---------------- raw input while the menu is open ----------------
   MCC reads mouse and keyboard through Raw Input (WM_INPUT) and keeps the OS
   cursor locked in place during gameplay. So while the menu is open:
     - every WM_INPUT is swallowed (the game never sees it), except a packet
       that only RELEASES buttons/keys, which is forwarded so nothing held
       when the menu opened stays stuck down in the game;
     - the menu pointer is a virtual cursor driven by the raw mouse deltas,
       translated into ordinary window messages for the ImGui backend (same
       deferred, window-thread pipeline as all other menu input);
     - once raw mouse input is seen, the locked legacy cursor position is
       ignored for the menu. Without raw mouse the legacy messages still drive
       the menu as before. */
static void c4_diag(const char *fmt, ...);
static bool c4_menu_open(void);
struct C4VMouse { float x, y; bool valid; bool raw_seen; };
static C4VMouse g_vmouse;                         /* under g_input_lock */
static unsigned g_raw_mouse, g_raw_kbd, g_raw_forwarded, g_legacy_mouse; /* under g_input_lock */

/* Pure translation of one relative/absolute raw mouse packet into window
   messages for the menu (client coordinates). abs_x/abs_y are only used when
   the packet is absolute, already converted to client coordinates by the
   caller. Returns the number of messages written to out (max 12). */
static unsigned c4_vmouse_step(C4VMouse *vm, USHORT flags, USHORT buttons, SHORT wheel,
                               LONG dx, LONG dy, float abs_x, float abs_y, int cw, int ch,
                               C4WindowInput *out, HWND h) {
    unsigned n = 0;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    if (!vm->valid) { vm->x = cw * 0.5f; vm->y = ch * 0.5f; vm->valid = true; }
    float ox = vm->x, oy = vm->y;
    if (flags & MOUSE_MOVE_ABSOLUTE) { vm->x = abs_x; vm->y = abs_y; }
    else { vm->x += (float)dx; vm->y += (float)dy; }
    if (vm->x < 0) vm->x = 0;
    if (vm->y < 0) vm->y = 0;
    if (vm->x > (float)(cw - 1)) vm->x = (float)(cw - 1);
    if (vm->y > (float)(ch - 1)) vm->y = (float)(ch - 1);
    LPARAM at = MAKELPARAM((int)vm->x, (int)vm->y);
    if (vm->x != ox || vm->y != oy || !vm->raw_seen) out[n++] = {h, WM_MOUSEMOVE, 0, at};
    vm->raw_seen = true;
    static const struct { USHORT bit; UINT msg; WPARAM w; } map[] = {
        {RI_MOUSE_LEFT_BUTTON_DOWN, WM_LBUTTONDOWN, MK_LBUTTON}, {RI_MOUSE_LEFT_BUTTON_UP, WM_LBUTTONUP, 0},
        {RI_MOUSE_RIGHT_BUTTON_DOWN, WM_RBUTTONDOWN, MK_RBUTTON}, {RI_MOUSE_RIGHT_BUTTON_UP, WM_RBUTTONUP, 0},
        {RI_MOUSE_MIDDLE_BUTTON_DOWN, WM_MBUTTONDOWN, MK_MBUTTON}, {RI_MOUSE_MIDDLE_BUTTON_UP, WM_MBUTTONUP, 0},
        {RI_MOUSE_BUTTON_4_DOWN, WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1)}, {RI_MOUSE_BUTTON_4_UP, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1)},
        {RI_MOUSE_BUTTON_5_DOWN, WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON2)}, {RI_MOUSE_BUTTON_5_UP, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2)},
    };
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (buttons & map[i].bit) out[n++] = {h, map[i].msg, map[i].w, at};
    if ((buttons & RI_MOUSE_WHEEL) && wheel) out[n++] = {h, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)wheel), at};
    return n;
}
static bool c4_raw_release_only(USHORT buttons) {
    const USHORT downs = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN |
                         RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    const USHORT ups = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP |
                       RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
    return (buttons & ups) && !(buttons & downs);
}
/* Window thread, menu open, msg == WM_INPUT. Returns true when the packet must
   still reach the game (release-only), false when it is swallowed. */
static bool c4_raw_input(HWND h, WPARAM w, LPARAM l) {
    if (GET_RAWINPUT_CODE_WPARAM(w) != RIM_INPUT) return false; /* background sink: never ours to forward */
    alignas(8) BYTE buf[256];
    UINT size = 0;
    if (GetRawInputData((HRAWINPUT)l, RID_INPUT, NULL, &size, sizeof(RAWINPUTHEADER)) != 0 || size > sizeof buf)
        return false;
    if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return false;
    const RAWINPUT *ri = (const RAWINPUT *)buf;
    if (ri->header.dwType == RIM_TYPEKEYBOARD) {
        bool release = (ri->data.keyboard.Flags & RI_KEY_BREAK) != 0;
        AcquireSRWLockExclusive(&g_input_lock);
        g_raw_kbd++;
        if (release) g_raw_forwarded++;
        ReleaseSRWLockExclusive(&g_input_lock);
        return release;
    }
    if (ri->header.dwType != RIM_TYPEMOUSE) return false;
    const RAWMOUSE &m = ri->data.mouse;
    RECT rc = {0, 0, 1, 1};
    GetClientRect(h, &rc);
    float ax = 0, ay = 0;
    if (m.usFlags & MOUSE_MOVE_ABSOLUTE) {
        bool vd = (m.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        int sx = vd ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0, sy = vd ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0;
        int sw = GetSystemMetrics(vd ? SM_CXVIRTUALSCREEN : SM_CXSCREEN), sh = GetSystemMetrics(vd ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
        POINT p = {sx + MulDiv(m.lLastX, sw, 65535), sy + MulDiv(m.lLastY, sh, 65535)};
        ScreenToClient(h, &p);
        ax = (float)p.x; ay = (float)p.y;
    }
    C4WindowInput msgs[12];
    AcquireSRWLockExclusive(&g_input_lock);
    unsigned n = c4_vmouse_step(&g_vmouse, m.usFlags, m.usButtonFlags, (SHORT)m.usButtonData, m.lLastX, m.lLastY,
                                ax, ay, rc.right - rc.left, rc.bottom - rc.top, msgs, h);
    g_raw_mouse++;
    bool forward = c4_raw_release_only(m.usButtonFlags);
    if (forward) g_raw_forwarded++;
    ReleaseSRWLockExclusive(&g_input_lock);
    for (unsigned i = 0; i < n; i++) c4_input_enqueue(h, msgs[i].message, msgs[i].w, msgs[i].l);
    return forward;
}
/* Gameplay capture happens at the native local-action collector in ce_coop4.c.
   These process-local hooks only stop MCC from recentering/clipping the OS
   pointer while the host menu owns it. Other modules and menu-closed calls pass. */
typedef BOOL (WINAPI *SetCursorFn)(int, int);
typedef BOOL (WINAPI *ClipCursorFn)(const RECT *);
static SetCursorFn o_set_cursor;
static ClipCursorFn o_clip_cursor;
static volatile LONG g_block_cursor, g_block_clip;
static RECT g_saved_clip;
static bool g_have_clip;
#ifdef C4_OVERLAY_TEST
static bool g_test_game_caller;
#endif
static bool c4_game_caller(const void *address) {
#ifdef C4_OVERLAY_TEST
    (void)address; return g_test_game_caller;
#else
    HMODULE from = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)address, &from)) return false;
    return from == GetModuleHandleW(NULL) || from == GetModuleHandleW(L"halo1.dll");
#endif
}
static BOOL WINAPI hk_set_cursor(int x, int y) {
    if (c4_menu_open() && c4_game_caller(__builtin_return_address(0))) {
        InterlockedIncrement(&g_block_cursor); return TRUE;
    }
    return o_set_cursor(x, y);
}
static BOOL WINAPI hk_clip_cursor(const RECT *rect) {
    if (rect && c4_menu_open() && c4_game_caller(__builtin_return_address(0))) {
        InterlockedIncrement(&g_block_clip); return TRUE;
    }
    return o_clip_cursor(rect);
}
static void c4_cursor_begin(void) {
    RECT previous = {};
    bool valid = GetClipCursor(&previous) != FALSE;
    AcquireSRWLockExclusive(&g_input_lock);
    g_saved_clip = previous; g_have_clip = valid;
    ReleaseSRWLockExclusive(&g_input_lock);
    if (o_clip_cursor) o_clip_cursor(NULL); else ClipCursor(NULL);
}
static void c4_cursor_end(HWND window) {
    RECT previous; bool valid;
    AcquireSRWLockExclusive(&g_input_lock);
    previous = g_saved_clip; valid = g_have_clip; g_have_clip = false;
    ReleaseSRWLockExclusive(&g_input_lock);
    /* Focus loss must leave the desktop pointer free. MCC handles reacquisition. */
    const RECT *restore = valid && GetForegroundWindow() == window ? &previous : NULL;
    if (o_clip_cursor) o_clip_cursor(restore); else ClipCursor(restore);
}
static void c4_input_hooks_install(void) {
    HMODULE user = GetModuleHandleW(L"user32.dll");
    void *warp = user ? (void *)GetProcAddress(user, "SetCursorPos") : NULL;
    void *clip = user ? (void *)GetProcAddress(user, "ClipCursor") : NULL;
    bool warp_ok = warp && MH_CreateHook(warp, (void *)hk_set_cursor, (void **)&o_set_cursor) == MH_OK && MH_EnableHook(warp) == MH_OK;
    bool clip_ok = clip && MH_CreateHook(clip, (void *)hk_clip_cursor, (void **)&o_clip_cursor) == MH_OK && MH_EnableHook(clip) == MH_OK;
    c4_diag("\"event\":\"overlay_input_hooks\",\"source_filter\":true,\"cursor_warp\":%s,\"cursor_clip\":%s", warp_ok ? "true" : "false", clip_ok ? "true" : "false");
}

/* menu closed: forget the virtual cursor and report what the menu saw */
static void c4_raw_session_end(void) {
    AcquireSRWLockExclusive(&g_input_lock);
    unsigned rm = g_raw_mouse, rk = g_raw_kbd, rf = g_raw_forwarded, lm = g_legacy_mouse;
    g_raw_mouse = g_raw_kbd = g_raw_forwarded = g_legacy_mouse = 0;
    g_vmouse = C4VMouse{};
    ReleaseSRWLockExclusive(&g_input_lock);
    long warps = InterlockedExchange(&g_block_cursor, 0), clips = InterlockedExchange(&g_block_clip, 0);
    c4_diag("\"event\":\"menu_input\",\"raw_mouse\":%u,\"raw_kbd\":%u,\"raw_forwarded_release\":%u,\"legacy_mouse\":%u,"
            "\"cursor_warps_blocked\":%ld,\"cursor_clips_blocked\":%ld",
            rm, rk, rf, lm, warps, clips);
}
static bool c4_vmouse_pos(float *x, float *y) {
    AcquireSRWLockShared(&g_input_lock);
    bool ok = g_vmouse.raw_seen && g_vmouse.valid;
    *x = g_vmouse.x; *y = g_vmouse.y;
    ReleaseSRWLockShared(&g_input_lock);
    return ok;
}

static void c4_input_pump(HWND window) {
    if (!TryAcquireSRWLockExclusive(&g_state_lock)) return;
    C4WindowInput input[128]; unsigned count; bool reset;
    AcquireSRWLockExclusive(&g_input_lock);
    count = g_input_count; reset = g_input_reset;
    memcpy(input, g_input, count * sizeof input[0]);
    g_input_count = 0; g_input_reset = false;
    ReleaseSRWLockExclusive(&g_input_lock);
    if (g_imgui_ready && !g_dead) {
        if (reset) {
            /* Reset backend capture bookkeeping too, on its owning thread. */
            const UINT up[] = {WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP, WM_XBUTTONUP, WM_XBUTTONUP};
            for (unsigned i = 0; i < 5; i++)
                ImGui_ImplWin32_WndProcHandler(window, up[i], i >= 3 ? MAKEWPARAM(0, i == 3 ? XBUTTON1 : XBUTTON2) : 0, 0);
            ImGuiIO &io = ImGui::GetIO();
            io.ClearEventsQueue(); io.ClearInputKeys(); io.ClearInputMouse();
        }
        for (unsigned i = 0; i < count; i++)
            ImGui_ImplWin32_WndProcHandler(input[i].window, input[i].message, input[i].w, input[i].l);
    }
    ReleaseSRWLockExclusive(&g_state_lock);
    c4_input_post(window); /* callback reentry can have added more input */
}

static ID3D11Device* g_device;
static ID3D11DeviceContext* g_context;
static ID3D11RenderTargetView* g_rtv;
static IDXGISwapChain* g_chain;   /* the swapchain the render state was built for */
static HWND g_hwnd;               /* the MCC window we subclassed */
static WNDPROC g_orig_wndproc;    /* its previous procedure */
static C4MenuState g_menu;

typedef HRESULT (STDMETHODCALLTYPE *PresentFn)(IDXGISwapChain*, UINT, UINT);
/* ResizeBuffers(BufferCount, Width, Height, NewFormat, SwapChainFlags) */
typedef HRESULT (STDMETHODCALLTYPE *ResizeFn)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
static PresentFn o_present;
static ResizeFn o_resize;
#if C4_KIT11_DEV
static void c4_dev_hotkey(WPARAM key);
#endif

/* ---------------- bounded diagnostics ---------------- */
/* The body is a complete set of JSON members WITHOUT the outer braces: the
   runtime wraps it with c4_event("{%s}", body). */
static void c4_diag(const char *fmt, ...) {
    if (!g_host.event) return;
    char body[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    g_host.event(body);
}

/* ---------------- window filter ---------------- */
/* The proxy only activates inside the hash-verified MCC process, so a
   top-level window of this process carrying a swapchain is MCC's render
   window; child windows and other processes' swapchains are forwarded. */
static bool c4_window_is_mcc(HWND w) {
    if (!w || !IsWindow(w)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId() && (GetWindowLongW(w, GWL_STYLE) & WS_CHILD) == 0;
}

/* ---------------- menu state helpers ---------------- */
static bool c4_menu_open(void) {
    AcquireSRWLockShared(&g_menu_lock);
    bool open = g_menu.open;
    ReleaseSRWLockShared(&g_menu_lock);
    return open;
}

/* Runs on the window thread for key edges and on the render thread once per
   frame. Returns 1 while the menu is open, -1 when it just closed, 0 closed. */
static int c4_menu_step(bool toggle_edge, bool escape_edge, HWND window) {
    C4AuthSnapshot snap;
    bool have = g_host.snapshot && g_host.snapshot(&snap);
    bool host = have && snap.host_authorized != 0 && C4AuthHostAuthorized(&snap);
    bool transition = have && snap.loading != 0;
    bool focused = GetForegroundWindow() == window;
    AcquireSRWLockExclusive(&g_menu_lock);
    bool was = g_menu.open;
    int closed = C4MenuUpdate(&g_menu, toggle_edge, escape_edge, focused, host, transition,
                              have ? snap.generation : 0, have ? snap.map_gen : 0);
    bool open = g_menu.open;
    ReleaseSRWLockExclusive(&g_menu_lock);
    if (!was && open) c4_cursor_begin();
    if (was && !open) c4_cursor_end(window);
    if (!was && open)
        c4_diag("\"event\":\"menu_state\",\"open\":true,\"generation\":%u", have ? snap.generation : 0);
    if (was && !open) {
        static const char *const why[] = {"none", "escape", "focus_lost", "authority_lost", "transition", "toggle"};
        c4_diag("\"event\":\"menu_state\",\"open\":false,\"reason\":\"%s\"", why[closed < 6 ? closed : 0]);
    }
    return open ? 1 : (closed != C4_MENU_CLOSE_NONE ? -1 : 0);
}

/* ---------------- window procedure ---------------- */
static LRESULT CALLBACK c4_wndproc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (!g_orig_wndproc) return DefWindowProcW(h, msg, w, l); /* message in flight during setup/teardown */
    if (!g_installed || g_dead) return CallWindowProcW(g_orig_wndproc, h, msg, w, l);
    if (g_input_message && msg == g_input_message) {
        InterlockedExchange(&g_input_posted, 0);
        c4_input_pump(h);
        return 0; /* render unlock will post again if state is still busy */
    }

    /* fresh key-down edges only (auto-repeat filtered); Alt+F4 always passes */
    bool escape_closed_menu = false;
    bool was_open = c4_menu_open();
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (C4FreshKeyDown((l & (1u << 30)) != 0)) {
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (w == VK_F4 && !alt) c4_menu_step(true, false, h);
            else if (w == VK_ESCAPE && !alt) escape_closed_menu = c4_menu_step(false, true, h) < 0;
#if C4_KIT11_DEV
            else if (!alt && w >= VK_F5 && w <= VK_F8 && c4_menu_open()) { c4_dev_hotkey(w); return 0; }
#endif
        }
    }
    if (was_open && !c4_menu_open()) { c4_input_clear(h); c4_input_pump(h); c4_raw_session_end(); }
    if (escape_closed_menu) return 0; /* the Escape that closed the menu is ours, not MCC's */

    if (c4_menu_open()) {
        if (msg == WM_INPUT) {
            bool forward = c4_raw_input(h, w, l);
            c4_input_pump(h);
            c4_input_post(h);
            if (!forward) return DefWindowProcW(h, msg, w, l); /* swallowed: the game never sees it */
            return CallWindowProcW(g_orig_wndproc, h, msg, w, l);
        }
        /* Alt+F4 always reaches the engine, menu or not */
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        bool alt_f4 = alt && w == VK_F4 && (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP);
        if (!alt_f4) {
            bool legacy_mouse = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_MOUSELEAVE;
            bool raw_driven = false;
            if (legacy_mouse) {
                AcquireSRWLockExclusive(&g_input_lock);
                g_legacy_mouse++;
                raw_driven = g_vmouse.raw_seen;
                ReleaseSRWLockExclusive(&g_input_lock);
            }
            /* the OS cursor is locked by the game: once raw mouse drives the
               menu, legacy mouse positions are consumed but not fed to ImGui */
            if (c4_is_window_input(msg) && !(legacy_mouse && raw_driven)) {
                c4_input_enqueue(h, msg, w, l);
                c4_input_pump(h); /* never waits; backend stays on window thread */
                c4_input_post(h);
            }
            if (C4MenuConsumeMessage(true, msg)) return 0; /* consumed locally; nothing remote is touched */
        }
    }
    return CallWindowProcW(g_orig_wndproc, h, msg, w, l);
}

/* ---------------- render state ---------------- */
/* called with g_state_lock held */
static bool c4_subclass_locked(HWND window) {
    if (g_hwnd == window && g_orig_wndproc) return true;
    WNDPROC current = (WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC);
    if (!current) return false;
    g_orig_wndproc = current; /* visible to c4_wndproc before the swap below */
    LONG_PTR prev = SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)c4_wndproc);
    if (!prev) { g_orig_wndproc = NULL; return false; }
    g_orig_wndproc = (WNDPROC)prev; /* if someone raced us, forward to the real previous */
    g_hwnd = window;
    wchar_t cls[48] = L"";
    GetClassNameW(window, cls, 48);
    char name[48];
    name[0] = 0;
    for (int i = 0; i < 47 && cls[i]; i++) {
        name[i] = (char)(cls[i] < 0x80 ? cls[i] : '?');
        name[i + 1] = 0;
    }
    c4_diag("\"event\":\"overlay_window\",\"class\":\"%s\",\"hwnd\":%lu", name, (unsigned long)(uintptr_t)window);
    return true;
}

/* called with g_state_lock held */
static void c4_unsubclass_locked(void) {
    if (!g_hwnd || !g_orig_wndproc) return;
    /* restore only if the procedure is still ours */
    if ((WNDPROC)GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC) == c4_wndproc)
        SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)g_orig_wndproc);
    g_hwnd = NULL;
    g_orig_wndproc = NULL;
}

/* called with g_state_lock held */
static bool c4_init_render_locked(IDXGISwapChain *sc, HWND window) {
    ID3D11Device *dev = NULL;
    sc->GetDevice(__uuidof(ID3D11Device), (void **)&dev);
    if (!dev) return false;
    ID3D11DeviceContext *ctx = NULL;
    dev->GetImmediateContext(&ctx);
    if (!ctx) { dev->Release(); return false; }
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back)) || !back) {
        if (back) back->Release();
        ctx->Release();
        dev->Release();
        return false;
    }
    dev->CreateRenderTargetView(back, NULL, &rtv);
    back->Release();
    if (!rtv) { ctx->Release(); dev->Release(); return false; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL; /* no file writes from the overlay */
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.MouseDrawCursor = true; /* the game hides its cursor; the menu draws its own (virtual) cursor while open */
    ImGui::StyleColorsDark();
    bool win_ok = ImGui_ImplWin32_Init(window);
    bool dx_ok = win_ok && ImGui_ImplDX11_Init(dev, ctx);
    bool sub_ok = dx_ok && c4_subclass_locked(window);
    if (!sub_ok) { /* shut down only what initialized: the backends assert otherwise */
        if (dx_ok) ImGui_ImplDX11_Shutdown();
        if (win_ok) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        rtv->Release();
        ctx->Release();
        dev->Release();
        return false;
    }
    g_device = dev;
    g_context = ctx;
    g_rtv = rtv;
    g_chain = sc;
    g_imgui_ready = true;
    return true;
}

/* called with g_state_lock held */
static void c4_release_render_locked(void) {
    if (g_rtv) { g_rtv->Release(); g_rtv = NULL; }
    if (g_imgui_ready) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_imgui_ready = false;
    }
    c4_unsubclass_locked();
    g_chain = NULL;
    if (g_context) { g_context->Release(); g_context = NULL; }
    if (g_device) { g_device->Release(); g_device = NULL; }
}

/* ---------------- Dev commands (Dev flavor only) ---------------- */
#if C4_KIT11_DEV
/* A button or hotkey only QUEUES a request through the runtime bridge; the game
   thread binds it to a tick record and every PC applies it in that tick. The
   outcome line is local UI state. */
static volatile LONG g_flag_pick;      /* selected cutscene flag (index) */
static SRWLOCK g_note_lock = SRWLOCK_INIT;
static char g_note[160];               /* what the last button/hotkey did */
static void c4_dev_fire(int opcode, uint32_t arg) {
    if (!g_host.dev_request) return;
    int gate = g_host.dev_request(opcode, arg);
    AcquireSRWLockExclusive(&g_note_lock);
    if (gate == C4_DEV_GATE_OK) snprintf(g_note, sizeof g_note, "%s queued", C4DevOpcodeName(opcode));
    else snprintf(g_note, sizeof g_note, "%s not sent: %s", C4DevOpcodeName(opcode), C4DevGateText(gate));
    ReleaseSRWLockExclusive(&g_note_lock);
}
/* arg encodings match c4_dev_apply (ce_coop4_transport.inc) */
static uint32_t c4_arg_flag(int flag, bool party, int slot) {
    return ((uint32_t)flag & 0xffffu) | (party ? 1u << 16 : 0u) | ((uint32_t)slot << 24);
}
/* F5..F8 while the menu is open (window thread). Mouse clicks also work, but the
   game reads raw input, so a click on a button can fire the weapon too. */
static void c4_dev_hotkey(WPARAM key) {
    C4DevStatus st;
    if (!g_host.dev_status || !g_host.dev_status(&st)) return;
    int slot = st.local_slot < 0 ? 0 : st.local_slot;
    if (key == VK_F5) c4_dev_fire(C4_DEV_OP_REGROUP, (uint32_t)slot);
    else if (key == VK_F6) c4_dev_fire(C4_DEV_OP_SAVE, 0);
    else if (key == VK_F7) c4_dev_fire(C4_DEV_OP_REVERT, 0);
    else if (key == VK_F8 && st.flag_total > 0) c4_dev_fire(C4_DEV_OP_TELEPORT_FLAG, c4_arg_flag((int)g_flag_pick, true, slot));
}
static const char *c4_ack_text(int ack) {
    switch (ack) {
    case C4_DEV_ACK_WAIT: return "waiting";
    case C4_DEV_ACK_OK: return "OK";
    case C4_DEV_ACK_MISMATCH: return "MISMATCH";
    case C4_DEV_ACK_TIMEOUT: return "NO ANSWER";
    default: return "-";
    }
}
/* one command row: enabled button (queues on click) or disabled button + reason */
static bool c4_dev_button(const char *label, bool enabled, const char *why) {
    ImGui::BeginDisabled(!enabled);
    bool hit = ImGui::Button(label);
    ImGui::EndDisabled();
    if (!enabled && why) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", why);
        ImGui::PopStyleColor();
    }
    return hit && enabled;
}
/* called with g_state_lock held */
static void c4_build_dev_locked(void) {
    C4DevStatus st;
    if (!g_host.dev_status || !g_host.dev_status(&st)) { ImGui::TextDisabled("Dev commands: bridge unavailable"); return; }
    bool ready = st.gate == C4_DEV_GATE_OK;
    const char *why = C4DevGateText(st.gate);
    int slot = st.local_slot < 0 ? 0 : st.local_slot;

    ImGui::TextUnformatted("Dev controls");
    ImGui::TextWrapped("World controls are disabled: an all-PC commit or abort is not proven.");
    if (ready) ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "status: READY");
    else if (st.gate == C4_DEV_GATE_UNPROVEN && st.who)
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "status: disabled - P%d: %s", st.who + 1, C4K11PeerReason(st.peer_state[st.who & 3]));
    else ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "status: disabled - %s", why);
    if (st.available) {
        for (int i = 1; i < C4_MAX_PLAYERS; i++)
            if (st.live[i]) { ImGui::Text("  P%d build check: %s", i + 1, C4K11PeerReason(st.peer_state[i])); }
    }

    if (c4_dev_button("Regroup party to me  [F5]", ready, why)) c4_dev_fire(C4_DEV_OP_REGROUP, (uint32_t)slot);
    if (ready) { ImGui::SameLine(); ImGui::TextDisabled("players on foot land next to you; be on foot yourself"); }
    if (c4_dev_button("Request checkpoint save  [F6]", ready, why)) c4_dev_fire(C4_DEV_OP_SAVE, 0);
    if (ready) { ImGui::SameLine(); ImGui::TextDisabled("native game_save; the engine saves when it is safe"); }
    if (c4_dev_button("Revert to last checkpoint  [F7]", ready, why)) c4_dev_fire(C4_DEV_OP_REVERT, 0);
    if (ready) { ImGui::SameLine(); ImGui::TextDisabled("native game_revert; restarts the level if no checkpoint"); }

    /* cutscene flags of this level as stage anchors */
    int total = st.flag_total > C4_DEV_FLAGS ? C4_DEV_FLAGS : st.flag_total;
    int pick = (int)g_flag_pick;
    if (pick >= total) pick = 0;
    if (total > 0) {
        char current[48];
        snprintf(current, sizeof current, "%d: %s", pick, st.flag_name[pick]);
        ImGui::SetNextItemWidth(240.0f);
        if (ImGui::BeginCombo("stage anchor (cutscene flag)", current)) {
            for (int i = 0; i < total; i++) {
                char row[48];
                snprintf(row, sizeof row, "%d: %s", i, st.flag_name[i]);
                if (ImGui::Selectable(row, i == pick)) pick = i;
            }
            ImGui::EndCombo();
        }
        InterlockedExchange(&g_flag_pick, pick);
    }
    bool flag_ok = ready && total > 0;
    const char *flag_why = total > 0 ? why : "this level has no cutscene flags published yet";
    if (c4_dev_button("Teleport party to anchor  [F8]", flag_ok, flag_why)) c4_dev_fire(C4_DEV_OP_TELEPORT_FLAG, c4_arg_flag(pick, true, slot));
    if (c4_dev_button("Teleport me to anchor", flag_ok, flag_why)) c4_dev_fire(C4_DEV_OP_TELEPORT_FLAG, c4_arg_flag(pick, false, slot));

    c4_dev_button("Host invulnerability", false, "disabled: no verified engine entry point, cannot be proven in sync offline");
    c4_dev_button("Noclip", false, "disabled: mechanism unverified (out of scope)");
    c4_dev_button("Spawn vehicle", false, "disabled: not implemented in this build");

    ImGui::Separator();
    AcquireSRWLockShared(&g_note_lock);
    char note[160];
    snprintf(note, sizeof note, "%s", g_note);
    ReleaseSRWLockShared(&g_note_lock);
    if (note[0]) ImGui::Text("menu: %s", note);
    const C4DevTx &tx = st.tx;
    if (tx.state == C4_DEV_TX_QUEUED) ImGui::Text("last command: %s - queued, waiting for the next tick", C4DevOpcodeName(tx.opcode));
    else if (tx.dropped && tx.state == C4_DEV_TX_IDLE && tx.record < 0) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "last command: %s - DROPPED (could not be sent safely)", C4DevOpcodeName(tx.opcode));
    else if (tx.issued) {
        ImGui::Text("last command: #%u %s  tick %u  record %d", tx.seq, C4DevOpcodeName(tx.opcode), tx.tick, tx.record);
        ImGui::Text("  host: %s", C4DevResultText(tx.result));
        bool bad = false;
        for (int i = 1; i < C4_MAX_PLAYERS; i++) {
            if (tx.ack[i] == C4_DEV_ACK_NONE) continue;
            bad = bad || tx.ack[i] == C4_DEV_ACK_MISMATCH || tx.ack[i] == C4_DEV_ACK_TIMEOUT;
            ImGui::SameLine();
            ImGui::Text("| P%d: %s", i + 1, c4_ack_text(tx.ack[i]));
        }
        if (bad) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "  a PC did not apply the same result: treat the session as desynced");
    } else ImGui::TextDisabled("last command: none yet");
}
#endif /* C4_KIT11_DEV */

/* ---------------- the panel ---------------- */
/* called with g_state_lock held; reads published copies only. Normal flavor:
   diagnostics and disabled placeholders, nothing can execute. Dev flavor: the
   rows of c4_build_dev_locked queue Dev commands through the runtime bridge. */
static void c4_build_panel_locked(void) {
    C4AuthSnapshot snap;
    if (!g_host.snapshot(&snap)) return;

#if C4_KIT11_DEV
    ImGui::SetNextWindowSize(ImVec2(640.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Kit11 Dev menu  (F4 open/close, Esc close)", NULL, ImGuiWindowFlags_NoCollapse);
    ImGui::Text("version %s   flavor %s   protocol %d   transport %s", C4_VERSION, C4_FLAVOR, C4_PROTOCOL_VERSION,
                C4_K11_TRANSPORT ? "experimental (tick+2actions+block)" : "default (tick+2actions)");
#else
    ImGui::SetNextWindowSize(ImVec2(430.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Kit11 host menu (diagnostics only)", NULL, ImGuiWindowFlags_NoCollapse);
    ImGui::Text("version %s   flavor %s   protocol %d (tick+2actions)", C4_VERSION, C4_FLAVOR, C4_PROTOCOL_VERSION);
#endif
    ImGui::Separator();

    ImGui::Text("local logical id: %d   (local channel %d)", snap.local_logical, snap.local_channel);
    ImGui::Text("members: %d   channels: %d   master channel: %d   generation: %u",
                snap.members, snap.channel_count, snap.master_channel, snap.generation);
    for (int i = 0; i < snap.members && i < C4_MAX_PLAYERS; i++) {
        ImGui::Text("  P%d  channel %3d  %s  %s%s", i, snap.member[i].channel,
                    snap.member[i].connected ? "connected" : "pending   ",
                    snap.member[i].channel == -1 ? "unmapped" : "mapped   ",
                    i == snap.local_logical ? "  <- local" : "");
    }

    uint32_t reasons = C4ValidateAuthSnapshot(&snap, NULL);
    if (snap.host_authorized)
        ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "authority: HOST (logical 0)");
    else {
        const char *names[12];
        int n = C4AuthReasons(reasons, names, 12);
        char joined[160];
        size_t len = 0;
        joined[0] = 0;
        for (int i = 0; i < n && len + 20 < sizeof joined; i++)
            len += (size_t)snprintf(joined + len, sizeof joined - len, "%s%s", i ? ", " : "", names[i]);
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "authority: not host (%s)",
                           joined[0] ? joined : "no session");
    }
    ImGui::Separator();

#if C4_KIT11_DEV
    c4_build_dev_locked();
    ImGui::Separator();
    ImGui::TextWrapped("F5-F8 report the refusal while this menu is open. While open, the game gets no mouse or keyboard input (releases only).");
#else
    /* Disabled-but-visible placeholder with the exact refusal reason. No
       command exists in a Normal build; the button can never fire. */
    for (int cmd = 0; cmd < C4_MENU_CMD_COUNT; cmd++) {
        if (!C4MenuCommandVisible(cmd, false)) continue;
        ImGui::BeginDisabled(true);
        ImGui::Button(cmd == C4_MENU_CMD_SPAWN ? "Spawn vehicle" : "");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(C4MenuRefusalText(C4MenuCommandAllowed(cmd, false, snap.host_authorized != 0)));
    }
    ImGui::TextDisabled("Normal flavor: no developer menu items exist in this build.");
    ImGui::Separator();
    ImGui::TextDisabled("no control in this build can execute anything");
    ImGui::TextDisabled("input: keyboard/mouse (incl. raw input) consumed while open; releases still reach the game");
#endif
    ImGui::End();
}

/* called with g_state_lock held; a full ImGui frame only while the menu is
   open, otherwise just the per-frame close checks (host loss, transition,
   focus loss) */
static void c4_frame_locked(void) {
    int state = c4_menu_step(false, false, g_hwnd);
    if (state < 0) { c4_input_clear(g_hwnd); c4_raw_session_end(); }
    if (state < 1) return;
    ImGui_ImplWin32_NewFrame();
    /* the backend falls back to the (game-locked) OS cursor when it has no
       tracked mouse; the raw-driven virtual cursor wins over that fallback */
    float vx, vy;
    if (c4_vmouse_pos(&vx, &vy)) ImGui::GetIO().AddMousePosEvent(vx, vy);
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    c4_build_panel_locked();
    ImGui::Render();
    ID3D11RenderTargetView *rtv = g_rtv; /* the DX11 backend does not bind targets itself */
    g_context->OMSetRenderTargets(1, &rtv, NULL);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

/* ---------------- hooks ---------------- */
static HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain *sc, UINT sync, UINT flags) {
    if (!g_installed || g_dead || g_render_failed) return o_present(sc, sync, flags);
    DXGI_SWAP_CHAIN_DESC desc;
    if (SUCCEEDED(sc->GetDesc(&desc)) && c4_window_is_mcc(desc.OutputWindow)) {
        AcquireSRWLockExclusive(&g_state_lock);
        bool ok = true;
        if (!g_imgui_ready)
            ok = c4_init_render_locked(sc, desc.OutputWindow);
        else if (g_chain != sc) { /* device recreated: rebuild on the new chain */
            c4_release_render_locked();
            ok = c4_init_render_locked(sc, desc.OutputWindow);
        } else if (!g_rtv) {     /* after ResizeBuffers: re-acquire the back buffer */
            ID3D11Texture2D *back = NULL;
            if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back)) && back) {
                g_device->CreateRenderTargetView(back, NULL, &g_rtv);
                back->Release();
            }
            ok = g_rtv != NULL; /* ImGui_ImplDX11_NewFrame recreates its objects */
        }
        if (ok) c4_frame_locked();
        if (!ok) {
            c4_release_render_locked();
            InterlockedExchange(&g_render_failed, 1);
            c4_diag("\"event\":\"overlay_render_failed\"");
        }
        ReleaseSRWLockExclusive(&g_state_lock);
        c4_input_post(desc.OutputWindow);
    }
    return o_present(sc, sync, flags); /* forwarded exactly */
}

static HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain *sc, UINT count, UINT w, UINT h, DXGI_FORMAT f, UINT flags) {
    if (!g_installed || g_dead) return o_resize(sc, count, w, h, f, flags);
    DXGI_SWAP_CHAIN_DESC desc;
    if (SUCCEEDED(sc->GetDesc(&desc)) && c4_window_is_mcc(desc.OutputWindow)) {
        AcquireSRWLockExclusive(&g_state_lock);
        if (g_chain == sc) {
            /* the back buffer must not stay referenced across ResizeBuffers */
            if (g_rtv) { g_rtv->Release(); g_rtv = NULL; }
            if (g_imgui_ready) ImGui_ImplDX11_InvalidateDeviceObjects();
        }
        ReleaseSRWLockExclusive(&g_state_lock);
        c4_input_post(desc.OutputWindow);
    }
    return o_resize(sc, count, w, h, f, flags); /* forwarded exactly */
}

/* ---------------- installation (worker thread) ---------------- */
static bool c4_in_system_dxgi(const void *fn) {
    HMODULE mod = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)fn, &mod) || !mod)
        return false;
    WCHAR path[MAX_PATH] = L"";
    if (!GetModuleFileNameW(mod, path, MAX_PATH)) return false;
    const WCHAR *base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    return _wcsicmp(base, L"dxgi.dll") == 0;
}

extern "C" bool c4_overlay_install(const C4OverlayHost *host) {
    if (g_installed) return false;
    if (!host || !host->snapshot || !host->event) return false;
    g_host = *host;
    g_input_message = RegisterWindowMessageW(L"Kit11.Overlay.DeferredInput.v1");
    if (!g_input_message) return false;

    /* a hidden scratch window of our own: never MCC's, never visible */
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"c4_kit11_probe";
    ATOM atom = RegisterClassW(&wc);
    HWND probe = atom ? CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, inst, NULL) : NULL;
    if (!probe) {
        if (atom) UnregisterClassW(wc.lpszClassName, inst);
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"probe_window\"");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SampleDesc.Count = 1;
    sd.OutputWindow = probe;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    IDXGISwapChain *chain = NULL;
    const D3D_DRIVER_TYPE try_types[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
    HRESULT hr = E_FAIL;
    for (int i = 0; i < 2 && FAILED(hr); i++)
        hr = D3D11CreateDeviceAndSwapChain(NULL, try_types[i], NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                           &sd, &chain, &dev, NULL, &ctx);
    DestroyWindow(probe);
    UnregisterClassW(wc.lpszClassName, inst);
    if (FAILED(hr) || !chain || !dev || !ctx) {
        if (chain) chain->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"create_device\"");
        return false;
    }
    void **vt = *(void ***)chain;
    PresentFn present = (PresentFn)vt[8]; /* IDXGISwapChain::Present */
    ResizeFn resize = (ResizeFn)vt[13];   /* IDXGISwapChain::ResizeBuffers */
    bool verified = present && resize && (const void *)present != (const void *)resize &&
                    c4_in_system_dxgi((const void *)present) && c4_in_system_dxgi((const void *)resize);
    chain->Release();
    ctx->Release();
    dev->Release();
    if (!verified) {
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"verify_vtable\"");
        return false;
    }

    /* nothing half-installed: every failure below undoes what went in */
    if (MH_CreateHook((void *)present, (void *)hk_present, (void **)&o_present) != MH_OK) {
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"hook_present\"");
        return false;
    }
    if (MH_CreateHook((void *)resize, (void *)hk_resize, (void **)&o_resize) != MH_OK ||
        MH_EnableHook((void *)present) != MH_OK) {
        MH_RemoveHook((void *)present);
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"hook_resize\"");
        return false;
    }
    if (MH_EnableHook((void *)resize) != MH_OK) {
        MH_DisableHook((void *)present);
        MH_RemoveHook((void *)present);
        MH_RemoveHook((void *)resize);
        c4_diag("\"event\":\"overlay_state\",\"ok\":false,\"reason\":\"enable\"");
        return false;
    }
    InterlockedExchange(&g_installed, 1);
    C4MenuReset(&g_menu);
    c4_diag("\"event\":\"overlay_state\",\"ok\":true,\"present\":\"dxgi\"");
    c4_input_hooks_install();
    return true;
}

extern "C" bool c4_overlay_capture_input(void) {
    return g_installed && !g_dead && !g_render_failed && c4_menu_open();
}

extern "C" void c4_overlay_quiesce(void) {
    InterlockedExchange(&g_dead, 1);
}
