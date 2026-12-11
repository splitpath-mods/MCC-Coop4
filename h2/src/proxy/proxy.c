/* dsound.dll proxy for H2 Co-op 4.
   Copyright (C) 2026 H2 Co-op 4 contributors. Licensed under GPL-3.0 (see
   LICENSE).

   MCC has a normal (non-delay) import of DSOUND.dll, so Windows resolves this
   file from the exe folder before any MCC code runs. Every one of the 12
   dsound exports forwards to the real System32\dsound.dll (see
   dsound_forward.S and dsound.def); a worker thread then loads h2_coop4.dll
   from this same folder.

   The proxy stays deliberately dumb: no game logic, no engine addresses, no
   engine policy. The proxy gates loading on the anti-cheat launch state. Nothing calls
   LoadLibrary from DllMain (loader lock); the worker does it. */
#include <windows.h>
#include <wchar.h>

/* dsound_forward.S */
extern const char *const h2_ds_names[];
extern const unsigned h2_ds_count;
void *h2_ds_targets[16];

/* The resolver never loads modules: a loader-locked first call receives the
   typed failure until the worker publishes the complete table. */
#include "common/launch_policy.h"
static HRESULT WINAPI missing_create(const void *id,void **out,void *outer) {
    (void)id;(void)outer;if(out) *out=NULL;return (HRESULT)0x88780078L; /* DSERR_NODRIVER */
}
static HRESULT WINAPI missing_enum(void *callback,void *context) {(void)callback;(void)context;return E_FAIL;}
static HRESULT WINAPI missing_unload(void) {return S_FALSE;}
static HRESULT WINAPI missing_class(const void *cls,const void *iid,void **out) {
    (void)cls;(void)iid;if(out) *out=NULL;return CLASS_E_CLASSNOTAVAILABLE;
}
static HRESULT WINAPI missing_device(const void *source,void *out) {
    (void)source;if(out) ZeroMemory(out,16);return E_FAIL;
}
static HRESULT WINAPI missing_duplex(const void *a,const void *b,const void *c,const void *d,
    HWND window,DWORD level,void **duplex,void **capture,void **render,void *outer) {
    (void)a;(void)b;(void)c;(void)d;(void)window;(void)level;(void)outer;
    if(duplex) *duplex=NULL;
    if(capture) *capture=NULL;
    if(render) *render=NULL;
    return (HRESULT)0x88780078L;
}
static void *const failures[]={
    missing_create,missing_enum,missing_enum,missing_unload,missing_class,
    missing_create,missing_enum,missing_enum,missing_device,missing_duplex,missing_create,missing_create
};
void *h2_ds_resolve(unsigned index) {
    if(index>=h2_ds_count) return (void *)missing_unload;
    void *target=InterlockedCompareExchangePointer(&h2_ds_targets[index],NULL,NULL);
    return target?target:failures[index];
}
static void h2_ds_load(void) {
    wchar_t path[MAX_PATH];UINT n=GetSystemDirectoryW(path,MAX_PATH);
    HMODULE real=NULL;
#ifndef H2_PROXY_MISSING_TEST
    if(n && n<MAX_PATH-12 && swprintf(path+n,MAX_PATH-n,L"\\dsound.dll")>0)
        real=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    (void)n;
    real=LoadLibraryW(L"h2-intentionally-missing-real-dsound.dll");
#endif
    for(unsigned i=0;i<h2_ds_count;i++) {
        FARPROC f=real?GetProcAddress(real,h2_ds_names[i]):NULL;
        InterlockedExchangePointer(&h2_ds_targets[i],f?(void *)f:failures[i]);
    }
}

static HINSTANCE g_instance;

static DWORD WINAPI h2_proxy_worker(void *unused) {
    (void)unused;
    bool allowed=h2_launch_allowed();
    h2_ds_load();
    if(!allowed) {
        OutputDebugStringW(L"H2 Co-op 4: refused anti-cheat launch; mod not loaded\n");
        return 0;
    }
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_instance, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return 0;
    wchar_t *slash = wcsrchr(path, L'\\');
    if (!slash) return 0;
    if (swprintf(slash + 1, MAX_PATH - (size_t)(slash + 1 - path), L"h2_coop4.dll") < 0) return 0;
    HMODULE mod = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!mod) OutputDebugStringW(L"H2 Co-op 4: h2_coop4.dll is missing next to dsound.dll\n");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_instance = instance;
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(NULL, 0, h2_proxy_worker, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
