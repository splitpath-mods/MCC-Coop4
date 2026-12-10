/* An owned hidden Win32 window; no MCC launch/attach or engine execution. */
#define C4_OVERLAY_TEST 1
#include "../src/ce_host_menu.cpp"
#include <stdlib.h>

static HANDLE finished;
static volatile LONG captures;
static HANDLE state_held, release_state;
static DWORD WINAPI hold_render_state(void *) {
    AcquireSRWLockExclusive(&g_state_lock);
    SetEvent(state_held);
    WaitForSingleObject(release_state, 1000);
    ReleaseSRWLockExclusive(&g_state_lock);
    return 0;
}
static LRESULT CALLBACK original(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CAPTURECHANGED) InterlockedIncrement(&captures);
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI watchdog(void *) {
    if (WaitForSingleObject(finished, 3000) != WAIT_OBJECT_0) {
        puts("FAIL: synchronous capture-change reentry deadlocked the overlay input path");
        fflush(stdout); ExitProcess(86);
    }
    return 0;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    finished = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE timer = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    HINSTANCE module = GetModuleHandleW(NULL);
    WNDCLASSW wc = {}; wc.hInstance = module;
    wc.lpfnWndProc = c4_wndproc; wc.lpszClassName = L"Kit11OverlayReentryTest";
    if (!RegisterClassW(&wc)) return 2;
    HWND window = CreateWindowW(wc.lpszClassName, L"Kit11 hidden input test", WS_OVERLAPPEDWINDOW,
        0, 0, 200, 200, NULL, NULL, module, NULL);
    if (!window) return 3;
    ImGui::CreateContext();
    if (!ImGui_ImplWin32_Init(window)) return 4;
    g_hwnd = window; g_orig_wndproc = original; g_imgui_ready = true;
    g_menu.open = true; g_installed = 1;
    g_input_message = RegisterWindowMessageW(L"Kit11.Overlay.DeferredInput.v1");
    puts("Sending button down/up through the real overlay WndProc and ImGui backend");
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 20));
    if (GetCapture() != window) { puts("FAIL: fixture did not acquire capture"); return 5; }
    SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(20, 20));
    if (captures != 1 || GetCapture() != NULL) return 6;
    puts("PASS capture-change reentry returned without a render-state lock wait");
    state_held = CreateEventW(NULL, TRUE, FALSE, NULL);
    release_state = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE render = CreateThread(NULL, 0, hold_render_state, NULL, 0, NULL);
    if (WaitForSingleObject(state_held, 1000) != WAIT_OBJECT_0) return 7;
    SendMessageW(window, WM_KEYDOWN, 'A', 0);
    SendMessageW(window, WM_KEYUP, 'A', 0);
    if (g_input_count != 2) return 8;
    puts("PASS window input deferred without waiting for another thread's render lock");
    SetEvent(release_state); WaitForSingleObject(render, 1000);
    SendMessageW(window, g_input_message, 0, 0);
    if (g_input_count != 0 || g_input_reset) return 9;
    AcquireSRWLockExclusive(&g_state_lock);
    for (int i = 0; i < 140; i++) SendMessageW(window, WM_KEYDOWN, 'B', 0);
    if (!g_input_reset || g_input_count > 128) return 10;
    ReleaseSRWLockExclusive(&g_state_lock);
    SendMessageW(window, g_input_message, 0, 0);
    if (g_input_count != 0 || g_input_reset) return 11;
    puts("PASS deferred overflow resets input and drains without a lock cycle");

    /* raw-input virtual cursor (pure translation) */
    {
        C4VMouse vm = {};
        C4WindowInput out[12];
        unsigned n = c4_vmouse_step(&vm, MOUSE_MOVE_RELATIVE, 0, 0, 0, 0, 0, 0, 200, 100, out, window);
        if (n != 1 || out[0].message != WM_MOUSEMOVE || LOWORD(out[0].l) != 100 || HIWORD(out[0].l) != 50) return 20;
        n = c4_vmouse_step(&vm, MOUSE_MOVE_RELATIVE, 0, 0, 30, -20, 0, 0, 200, 100, out, window);
        if (n != 1 || LOWORD(out[0].l) != 130 || HIWORD(out[0].l) != 30) return 21;
        n = c4_vmouse_step(&vm, MOUSE_MOVE_RELATIVE, 0, 0, 5000, 5000, 0, 0, 200, 100, out, window);
        if (n != 1 || LOWORD(out[0].l) != 199 || HIWORD(out[0].l) != 99) return 22; /* clamped to client */
        n = c4_vmouse_step(&vm, MOUSE_MOVE_RELATIVE, RI_MOUSE_LEFT_BUTTON_DOWN, 0, 0, 0, 0, 0, 200, 100, out, window);
        if (n != 1 || out[0].message != WM_LBUTTONDOWN || LOWORD(out[0].l) != 199) return 23; /* no move, click at cursor */
        n = c4_vmouse_step(&vm, MOUSE_MOVE_RELATIVE, RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_WHEEL, (SHORT)-120, -9, 0, 0, 0, 200, 100, out, window);
        if (n != 3 || out[0].message != WM_MOUSEMOVE || out[1].message != WM_LBUTTONUP || out[2].message != WM_MOUSEWHEEL ||
            (SHORT)HIWORD(out[2].w) != -120) return 24;
        n = c4_vmouse_step(&vm, MOUSE_MOVE_ABSOLUTE, 0, 0, 0, 0, 12, 34, 200, 100, out, window);
        if (n != 1 || LOWORD(out[0].l) != 12 || HIWORD(out[0].l) != 34) return 25;
        if (!c4_raw_release_only(RI_MOUSE_LEFT_BUTTON_UP) || c4_raw_release_only(RI_MOUSE_LEFT_BUTTON_DOWN) ||
            c4_raw_release_only(RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_DOWN) || c4_raw_release_only(0)) return 26;
        puts("PASS raw mouse drives a clamped virtual cursor; only release-only packets reach the game");
    }
    /* once raw mouse drives the menu, legacy (game-locked) cursor positions are ignored */
    {
        AcquireSRWLockExclusive(&g_input_lock);
        g_input_count = 0; g_input_reset = false;
        g_vmouse.raw_seen = false; g_vmouse.valid = false; g_legacy_mouse = 0;
        ReleaseSRWLockExclusive(&g_input_lock);
        AcquireSRWLockExclusive(&g_state_lock); /* keep queued input visible: pump cannot drain */
        SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(7, 7));
        if (g_input_count != 1) return 27; /* fallback: legacy feeds the menu without raw input */
        AcquireSRWLockExclusive(&g_input_lock); g_vmouse.raw_seen = true; g_vmouse.valid = true; ReleaseSRWLockExclusive(&g_input_lock);
        SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(8, 8));
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(8, 8));
        if (g_input_count != 1 || g_legacy_mouse != 3) return 28;
        ReleaseSRWLockExclusive(&g_state_lock);
        SendMessageW(window, g_input_message, 0, 0);
        c4_raw_session_end();
        if (g_vmouse.raw_seen || g_legacy_mouse != 0) return 29;
        if (GetCapture() == window) ReleaseCapture();
        puts("PASS legacy mouse is consumed but ignored once raw input drives the menu");
    }
    /* Process-local cursor routing: fake OS calls, no desktop cursor mutation. */
    o_set_cursor = +[](int, int) -> BOOL { return FALSE; };
    o_clip_cursor = +[](const RECT *) -> BOOL { return FALSE; };
    RECT r = {0, 0, 20, 20};
    g_menu.open = true; g_test_game_caller = true;
    if (!hk_set_cursor(2, 3) || !hk_clip_cursor(&r)) return 30;
    if (hk_clip_cursor(NULL)) return 31; /* unclip always forwarded */
    g_test_game_caller = false;
    if (hk_set_cursor(2, 3) || hk_clip_cursor(&r)) return 32;
    g_test_game_caller = true; g_menu.open = false;
    if (hk_set_cursor(2, 3) || hk_clip_cursor(&r)) return 33;
    puts("PASS cursor warp/clip suppressed only for game callers while menu owns input");
    CloseHandle(render); CloseHandle(state_held); CloseHandle(release_state);
    SetEvent(finished); WaitForSingleObject(timer, 1000);
    g_installed = 0; g_imgui_ready = false;
    ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    DestroyWindow(window); CloseHandle(timer); CloseHandle(finished);
    return 0;
}
