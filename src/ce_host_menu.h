#ifndef CE_HOST_MENU_H
#define CE_HOST_MENU_H
/* C bridge between the C runtime (ce_coop4.c) and the C++ overlay
   (ce_host_menu.cpp). Only C types cross this boundary, and the overlay never
   receives engine pointers: it reads published copies from the runtime.
   0.6.0: a host-only, diagnostics-only panel.
   0.6.1: the Dev panel shows command controls and explicit refusal reasons.
   All world commands remain disabled because all-peer commit/abort is unproved.
   The candidate protocol helpers are retained for offline tests. The overlay never
   calls the engine, writes game memory or emits a packet. A Normal build passes
   NULL for both Dev callbacks and contains no command code. */
#include <stdbool.h>
#include <stdint.h>
#include "ce_coop4_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define C4_DEV_FLAGS 64
/* What the Dev menu shows, published by the host's game thread once per tick. */
typedef struct {
    uint8_t available;      /* a game-thread status publisher is available; gate still controls requests */
    uint8_t gate;           /* C4_DEV_GATE_*: 0 = a command may be queued now */
    uint8_t authorized, loading, proven, failed, any_live;
    uint8_t who;            /* first live client that has not proven this build (0 = none) */
    uint8_t live[C4_MAX_PLAYERS];       /* per logical id */
    uint8_t peer_state[C4_MAX_PLAYERS]; /* C4_K11_PEER_* per logical id */
    int32_t local_slot;     /* the host's own player slot (logical 0) */
    uint64_t published_ms;  /* GetTickCount64 of the publish; stale = simulation not running */
    C4DevTx tx;             /* the last command and its per-peer acks */
    int32_t flag_total;     /* cutscene flags in the loaded scenario */
    char flag_name[C4_DEV_FLAGS][32];
} C4DevStatus;

typedef struct {
    /* Copy the latest published authority snapshot into *out. Returns false
       while no snapshot has been published yet. Never chases engine pointers
       on behalf of the caller; safe from any thread. */
    bool (*snapshot)(C4AuthSnapshot *out);
    /* Diagnostics-only JSONL sink: `body` is a complete, bounded JSON object
       body (the members inside the outer braces, no braces themselves) built
       from fixed-size buffers. Never gameplay data or account identifiers. */
    void (*event)(const char *body);
    /* Dev flavor only (NULL otherwise). dev_status copies the published Dev
       status; dev_request queues one command and returns C4_DEV_GATE_OK or the
       reason it was not queued. Both only touch runtime state under its lock. */
    bool (*dev_status)(C4DevStatus *out);
    int (*dev_request)(int opcode, uint32_t arg);
} C4OverlayHost;

/* Installs the overlay on the mod worker thread after the engine hooks are
   enabled - never from DllMain. Acquires MCC's D3D11 swapchain through a
   verified Present/ResizeBuffers vtable hook path (both slots must resolve
   inside the system dxgi.dll), filters to this process's top-level windows,
   and leaves nothing half-installed on failure. Returns true when the hooks
   went in; the runtime keeps working either way. */
bool c4_overlay_install(const C4OverlayHost *host);
/* Snapshot only: the game-thread local-action collector uses this to hand
   control to the menu before native lockstep input is assembled. */
bool c4_overlay_capture_input(void);

/* Makes the Present/ResizeBuffers/window hooks pass-through as soon as they
   observe it (an atomic flag: safe to call from DllMain at detach).
   Deliberately not a teardown: removing MinHook hooks or restoring the window
   procedure needs thread suspension, which can deadlock under the loader lock,
   and the hooked code lives in this image. So the detour addresses must stay
   mapped: this DLL may only leave when the process does. Never FreeLibrary it
   while any thread can still call Present. */
void c4_overlay_quiesce(void);

#ifdef __cplusplus
}
#endif
#endif
