/* CE four-player online co-op extension (loaded as a wtsapi32.dll proxy).
   Copyright (C) 2026 CE Co-op 4 contributors. Licensed under the GNU General
   Public License v3.0 (see LICENSE). Overview: docs/HOW-IT-WORKS.md.

   Paths below such as reports/... or dated docs/... files name the original
   private research notes; they are not part of this repository. Addresses are
   RVAs in halo1.dll of MCC 1.3528.0.0 after the installer's byte patches.

   Stock MCC Halo CE co-op is two-player lockstep: the host records one tick
   record per game tick holding exactly two player actions and sends it to one
   client; the one client sends its input to "the other" machine. This mod keeps
   that path unchanged for players 0/1 and adds players 2/3:
     - every tick message carries two extra wire actions (players 2/3), appended
       by the tick serializer and read back by the deserializer, keyed by tick;
     - the host keeps one input slot per client and feeds the stock handler one
       synthetic packet whose acknowledgements are the intersection of all
       clients' acks, so no record is dropped before every client has it;
     - the host's stock sender runs once per client;
     - each machine's player index (0x1B7B4AC) becomes its logical session id,
       clients send input to the host (logical 0), metadata goes to everyone.
   Static evidence: docs/ce-four-player-netcode-2026-10-18.md.

   0.3.0 (Kit6) adds, from reports/ce-deep-dive-2026-10-20:
     - start gate (#21-24, #39): Saber's matchmaking script loads the level only
       when PlayersCount() == 2. While 0x65F70 runs (it calls the script's Init
       synchronously) PlayersCount (0x64FC0) reports at most 2, so every PC picks
       the co-op load path. Everywhere else it reports the real count;
     - matchmaking wait 20 s -> 45 s (#4, immediate at 0x665B7);
     - host leaves the loading screen only when every live client is loaded
       (AND instead of OR), stale flags cleared on every level load (#1);
     - a client silent for 15 s (or never heard from for 90 s) is dropped from
       the host's ack/received minimum, so it can't freeze the others (#2);
     - host "peer" kept on a connected client (#18);
     - client rings reset when the session changes; old delayed input packets
       are no longer taken for a restarted client (batch-9 regression repros);
     - diagnostics: the compiled-out engine/script log stub 0xCA6A0 now writes
       to the coop4 log (#41), matchmaking start/exit, error code, quit flag
       and session changes are watched, a heartbeat runs without a session.

   0.4.0 (never packaged alone; shipped in Kit7) adds, from reports/ce-new-findings-2026-10-24/25:
     - external-launch timeouts (0xB27184: 90 s overall, 60 s per state -> error 4)
       raised to 300 s each; every launch-state step is logged;
     - LoadLevelCoop's host/client bytes [ctx+0x32/0x33] are forced to match this PC's
       logical id after load (neither set = mission commands would run locally);
     - desync canary: (tick, global RNG) every 150 ticks on every PC, compared offline
       by tools/Compare-CeCoop4Canary.py (co-op has no state checksum of its own);
     - zero-tick event flags held 10 s, object-slot headroom (2048 / GC at <=102 free)
       and per-frame simulation cost (profiler slot 1) are logged.

   0.5.0 (Kit7) makes the campaign scripts work for players 3 and 4 (see the
   "campaign scripts" section): followers of player0 for teleports, suspends, vehicle
   seating/exits and starting profiles; lethal/hazard volumes read from each map's own
   script syntax and applied to the players the scripts leave out; all-player gates
   pass on one player and gather the rest (3+ players).

   0.5.1: desync diagnostics from reports/ce-desync-hunt-2026-11-07 (see c4_canary):
   map/load/revert-epoch keyed canaries with difficulty and a player-state digest,
   revert_seen events with the checkpoint-restore selectors; the lethal WAKE context
   is cleared every tick and on reverts, and player0 is identified before damage.

   0.5.2 (round-3 hunt reports/ce-deep-hunt-r3-2026-11-07): the all-player gate gather is
   removed (R3-11: it also changed (not ...) tests and AI wave conditions, e.g. a30
   first_defend/cliff_all, teleporting the party); a10's burn trap reverts for players 3-4
   too (REVERT rules: (if (volume_test V playerN) ... (game_revert))).

   0.5.3 (first live 4-PC test, reports/ce-live-test-2026-11-14/FINDINGS.md):
     - the log stub replacement enters through c4_mp_log_thunk, which leaves every
       register, the flags and the SSE/x87 state as the stock stub does: the engine
       keeps live values in volatile registers across that call (VM2 crashed at
       0x3F0753 `sub [rax],1` right after its first OnClientJoind line);
     - payload_of calls the wrapper's getter as the engine does, get(obj, wrapper): the
       stock getter 0x577B0 is `mov rax,[rdx]` (the host crashed there on a client
       message);
     - diagnostics: mm_wait session snapshots while a PC waits in the matchmaking loop
       (VM1 waited 45 s without an assignment; cause not known), assign_decoded,
       event-flag watch only inside a session. */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "MinHook.h"
#include "probe_data.h"
#include "ce_coop4_logic.h"
#include "ce_host_menu.h"

/* C4_VERSION / C4_FLAVOR / the C4_KIT11_DEV compile-time flavor gate and
   C4_PROTOCOL_VERSION live in ce_coop4_logic.h, shared with the overlay. */
#include "mcc_state.h"
#include "../h2/src/common/mode.h"
static const char k_ce_sha[] = "f8f41ce272b5fcf1d156aa8b433b68e673689a5630d584fa940b32999d7ac07a";

enum {
    RVA_SESSION_PTR = 0x2e3b478, RVA_ROLE = 0x1b7b4ac, RVA_DEST = 0x1be96fc, RVA_COUNT = 0x1b7b910,
    RVA_MSG_INPUT = 0x1b7aa54, RVA_MSG_META = 0x1b7aa6c, RVA_MSG_TICK = 0x1b7aa68,
    RVA_OUTQ_PTR = 0x1ba39e8, RVA_OUTQ_COUNT = 0x1ba39f0,
    RVA_APPLYQ_PTR = 0x1ba39d8, RVA_APPLYQ_COUNT = 0x1ba39e0, RVA_SENT_FLAG = 0x2e3b45c,
    RVA_NEXT_TICK = 0x1b7aa70, RVA_PLAYER_DATA = 0x1c40480,
    RVA_LOADCOOP = 0x67ab0, RVA_HANDLER = 0x554b0, RVA_HOSTSEND = 0x55f60, RVA_RECORD = 0xab14e0,
    RVA_INJECT = 0xab1324, RVA_COLLECT = 0xc85dc8, RVA_DEQUEUE = 0x57100, RVA_TICK_SER = 0x57e00, RVA_TICK_DES = 0x57d50,
    RVA_POLL = 0x56770, RVA_ACT_SER = 0x54510, RVA_ACT_DES = 0x54790,
    RVA_PATCH_DEST = 0x566d2, RVA_PATCH_META = 0x56eab,
    /* session join (slot assignment) */
    RVA_ASSIGN_DES = 0x1cc460, RVA_INSTALL = 0x1d33b0, RVA_CHAN_UPDATE = 0x1cf2f0,
    RVA_DES_CTX = 0x2e3bda0, RVA_BITCOPY = 0x150790, RVA_REALLOC = 0xd96f0,
    /* 0.3.0 */
    RVA_MM_START = 0x65f70, RVA_PLAYERS_COUNT = 0x64fc0, RVA_LOAD_RESET = 0xaf4b14,
    RVA_LOG_STUB = 0xca6a0, RVA_MM_TIMEOUT = 0x665b7,
    RVA_ERROR = 0x2e3b9b0, RVA_QUIT = 0x2ea32e9, RVA_READY = 0x2b2101b, RVA_IS_HOST = 0x1b7aa78,
    RVA_LOAD_LATCH = 0x2ea31d8,
    /* 0.4.0 */
    RVA_LAUNCH_OVERALL = 0xb271c4, RVA_LAUNCH_STATE_WAIT = 0xb271ed, RVA_LAUNCH_STATE = 0x2ea32f0,
    RVA_GAME_TIME = 0x2e9fd68, RVA_GLOBAL_RNG = 0x2ea74f8, RVA_PROFILER = 0x2e3b850,
    RVA_OBJECT_HEADERS = 0x1c42248, RVA_GARBAGE = 0x2d9cdf0,
    /* 0.6.0 read-only record trace (TRANSPORT-RESTORE-RESOLUTION.md): records consumed
       since the session's queues were reset, and the flag that selects the network
       record path in 0xB7D074/0xB7D510 (statically 1; one writer clears it) */
    RVA_APPLIED = 0x2e3b480, RVA_NET_PATH = 0x1b7b630,
};
#define C4_READY_BLOCK_MS 2000    /* ignore "loaded" flags this long after a level load starts */
#define C4_SILENT_DROP_MS 15000   /* a client that sent input and then went silent */
#define C4_NEVER_DROP_MS 90000    /* a mapped client never heard from since the session began */
#define C4_LOAD_GRACE_MS 120000   /* no drops while a level load is in progress, up to this long */
#define C4_MM_TIMEOUT_MS 45000    /* matchmaking wait, stock 20000 */
#define C4_LAUNCH_TIMEOUT_MS 300000 /* external-launch overall (stock 90000) and per-state (stock 60000) */
#define C4_CANARY_TICKS 150       /* desync canary: log global RNG every 150 ticks (5 s) */
#define C4_EVENT_STUCK_MS 10000   /* a zero-tick event flag held this long is logged */
#define C4_STALL_LOG_MAX 30       /* sim_stalled events per process (one per 10 s while stalled) */
#define REC_STRIDE 0x6c
#define REC_CODE 0x60
#define REC_TICK 0x64
#define REC_SENT_MS 0x68
#define CHANNEL_STRIDE 0x118

static uint8_t *g_ce;
static volatile LONG g_active, g_shutdown;
static volatile LONG g_map_gen;        /* level loads seen (0xAF4B14 latch) */
static int16_t g_last_volume = -1;      /* last script volume test this tick (lethal WAKE rules) */
static SRWLOCK g_lock = SRWLOCK_INIT;
#define AT(T, rva) (*(T volatile *)(g_ce + (rva)))

/* ---------------- log ----------------
   Public beta logging (docs/LOGGING.md). Every line is one JSON object.
   In the DLL a background writer thread owns the file: c4_event only copies the
   line into a memory queue, so the game thread never waits for the disk. Each
   queued line gets "log_seq" (line number in this process: a gap means lines were
   dropped) and "log_ms" (ms since the log was opened). A log file stops growing at
   C4_LOG_FILE_CAP; only the newest C4_LOG_KEEP logs are kept.
   With no writer (the simulation tests set g_log directly) lines are written
   synchronously and undecorated, exactly as before. */
#define C4_LOG_QUEUE_BYTES (2u << 20)   /* each of the two swap buffers */
#define C4_LOG_FILE_CAP (256ull << 20)
#define C4_LOG_KEEP 40
static HANDLE g_log = INVALID_HANDLE_VALUE;
static SRWLOCK g_log_lock = SRWLOCK_INIT;      /* queue (and the synchronous write) */
static SRWLOCK g_log_file_lock = SRWLOCK_INIT; /* file writes in writer mode; taken before g_log_lock */
static char *g_logq, *g_logw;                   /* queue being filled / buffer being written */
static size_t g_logq_len;
static volatile LONG g_log_async;
static unsigned long g_log_seq, g_log_dropped;  /* g_log_lock */
static ULONGLONG g_log_t0, g_log_written;
static bool g_log_capped;

/* "{...}" -> "{...,"log_seq":N,"log_ms":MS}". Returns the new length (the old one if it
   does not fit or the line is not an object). */
static int c4_decorate_line(char *line, int n, size_t cap, unsigned long seq, unsigned long long t) {
    char tail[64];
    if (n < 2 || line[0] != '{' || line[n - 1] != '}') return n;
    int k = snprintf(tail, sizeof tail, "%s\"log_seq\":%lu,\"log_ms\":%llu}", n > 2 ? "," : "", seq, t);
    if (k < 0 || (size_t)(n - 1) + (size_t)k + 1 > cap) return n;
    memcpy(line + n - 1, tail, (size_t)k + 1);
    return n - 1 + k;
}
static void c4_event(const char *format, ...) {
    if (g_log == INVALID_HANDLE_VALUE) return;
    char line[1100]; va_list args; va_start(args, format);
    int n = vsnprintf(line, 1024, format, args); va_end(args);
    if (n < 0 || n > 1021) {
        if (g_log_async) { AcquireSRWLockExclusive(&g_log_lock); g_log_dropped++; ReleaseSRWLockExclusive(&g_log_lock); }
        return;
    }
    if (!g_log_async) {
        line[n++] = '\n'; DWORD written = 0;
        AcquireSRWLockExclusive(&g_log_lock);
        WriteFile(g_log, line, (DWORD)n, &written, NULL);
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    ULONGLONG t = GetTickCount64() - g_log_t0;
    AcquireSRWLockExclusive(&g_log_lock);
    n = c4_decorate_line(line, n, sizeof line - 1, ++g_log_seq, t);
    if (g_logq_len + (size_t)n + 1 > C4_LOG_QUEUE_BYTES) g_log_dropped++;
    else { memcpy(g_logq + g_logq_len, line, (size_t)n); g_logq_len += (size_t)n; g_logq[g_logq_len++] = '\n'; }
    ReleaseSRWLockExclusive(&g_log_lock);
}
#ifndef C4_TEST
/* caller holds g_log_file_lock */
static void c4_log_write_raw(const char *buf, size_t len) {
    if (!len) return;
    if (g_log_written + len > C4_LOG_FILE_CAP) {
        if (!g_log_capped) {
            static const char note[] = "{\"event\":\"log_cap_reached\",\"note\":\"this log file is full; later lines were not written\"}\n";
            DWORD w = 0; WriteFile(g_log, note, sizeof note - 1, &w, NULL);
            g_log_capped = true;
        }
        return;
    }
    DWORD w = 0;
    WriteFile(g_log, buf, (DWORD)len, &w, NULL);
    g_log_written += w;
}
static DWORD WINAPI c4_log_writer(void *unused) {
    (void)unused;
    unsigned long reported_drops = 0;
    for (;;) {
        Sleep(100);
        AcquireSRWLockExclusive(&g_log_file_lock);
        AcquireSRWLockExclusive(&g_log_lock);
        char *full = g_logq; size_t len = g_logq_len; unsigned long drops = g_log_dropped;
        g_logq = g_logw; g_logq_len = 0; g_logw = full;
        ReleaseSRWLockExclusive(&g_log_lock);
        c4_log_write_raw(g_logw, len);
        if (drops != reported_drops) {
            char note[96];
            int k = snprintf(note, sizeof note, "{\"event\":\"log_dropped\",\"lines_total\":%lu}\n", drops);
            if (k > 0) c4_log_write_raw(note, (size_t)k);
            reported_drops = drops;
        }
        ReleaseSRWLockExclusive(&g_log_file_lock);
    }
}
/* Crash / exit path: write whatever is queued now, without ever blocking on a lock
   the dying thread might hold (tries for at most ~200 ms). */
static void c4_log_flush_now(void) {
    if (!g_log_async) return;
    for (int i = 0; i < 20; i++) {
        if (TryAcquireSRWLockExclusive(&g_log_file_lock)) {
            if (TryAcquireSRWLockExclusive(&g_log_lock)) {
                c4_log_write_raw(g_logq, g_logq_len);
                g_logq_len = 0;
                ReleaseSRWLockExclusive(&g_log_lock);
                ReleaseSRWLockExclusive(&g_log_file_lock);
                return;
            }
            ReleaseSRWLockExclusive(&g_log_file_lock);
        }
        Sleep(10);
    }
}
static int c4_wcs_cmp(const void *a, const void *b) { return wcscmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b); }
/* Keeps the newest `keep` files matching `mask` (coop4-*.jsonl: C4_LOG_KEEP - 1);
   names sort by start time. */
static void c4_prune_files(const wchar_t *dir, const wchar_t *mask, size_t keep) {
    wchar_t pattern[1100]; WIN32_FIND_DATAW fd;
    if (swprintf(pattern, 1100, L"%ls\\%ls", dir, mask) < 0) return;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    enum { MAXN = 2048 };
    wchar_t **names = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAXN * sizeof *names);
    size_t count = 0;
    if (names) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            size_t len = wcslen(fd.cFileName) + 1;
            wchar_t *copy = HeapAlloc(GetProcessHeap(), 0, len * sizeof *copy);
            if (!copy) break;
            memcpy(copy, fd.cFileName, len * sizeof *copy);
            names[count++] = copy;
        } while (count < MAXN && FindNextFileW(h, &fd));
    }
    FindClose(h);
    if (!names) return;
    qsort(names, count, sizeof *names, c4_wcs_cmp);
    for (size_t i = 0; i < count; i++) {
        if (i + keep < count) {
            wchar_t file[1400];
            if (swprintf(file, 1400, L"%ls\\%ls", dir, names[i]) > 0) DeleteFileW(file);
        }
        HeapFree(GetProcessHeap(), 0, names[i]);
    }
    HeapFree(GetProcessHeap(), 0, names);
}
#endif
static wchar_t g_log_dir[1024]; /* set once by c4_open_log; the crash dump goes here too */
static void c4_open_log(void) {
    wchar_t path[1024], file[1200];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 900);
    if (!n || n >= 900) return;
    const wchar_t *parts[] = {L"\\MccCoopResearch", L"\\CE", L"\\Logs"};
    for (unsigned i = 0; i < 3; i++) {
        size_t len = wcslen(path);
        if (swprintf(path + len, 1024 - len, L"%ls", parts[i]) < 0) return;
        if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    }
    wcscpy(g_log_dir, path);
#ifndef C4_TEST
    c4_prune_files(path, L"coop4-*.jsonl", C4_LOG_KEEP - 1);
    c4_prune_files(path, L"coop4-crash-*.dmp", 2);
#endif
    SYSTEMTIME t; GetSystemTime(&t);
    if (swprintf(file, 1200, L"%ls\\coop4-%04u%02u%02uT%02u%02u%02uZ-%lu.jsonl", path, t.wYear, t.wMonth, t.wDay,
                 t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId()) < 0) return;
    HANDLE log = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
#ifndef C4_TEST
    /* writer mode; if anything fails the synchronous path is used */
    if (log != INVALID_HANDLE_VALUE) {
        g_logq = VirtualAlloc(NULL, C4_LOG_QUEUE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_logw = VirtualAlloc(NULL, C4_LOG_QUEUE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_log_t0 = GetTickCount64();
        if (g_logq && g_logw) {
            HANDLE writer = CreateThread(NULL, 0, c4_log_writer, NULL, 0, NULL);
            if (writer) { CloseHandle(writer); InterlockedExchange(&g_log_async, 1); }
        }
    }
#endif
    g_log = log;
}

/* Free-form engine text can, in principle, carry something personal. Before it is
   logged: dotted IPv4 addresses become x.x.x.x digits, digit runs of 15 or more
   (XUIDs, Steam ids) become '#', and the folder after "Users\" becomes '*'. */
static bool c4_is_digit(char c) { return c >= '0' && c <= '9'; }
static void c4_scrub_text(char *s) {
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) {
        if (!c4_is_digit(s[i]) || (i && c4_is_digit(s[i - 1]))) continue;
        size_t j = i; while (j < n && c4_is_digit(s[j])) j++;
        if (j - i >= 15) { memset(s + i, '#', j - i); i = j - 1; continue; }
        /* IPv4: four 1-3 digit groups joined by dots */
        size_t k = i; int groups = 0;
        for (;;) {
            size_t g = k; while (k < n && c4_is_digit(s[k]) && k - g < 4) k++;
            size_t len = k - g;
            if (len < 1 || len > 3) break;
            if (++groups == 4 || k >= n || s[k] != '.') break;
            k++;
        }
        if (groups == 4 && (k >= n || !c4_is_digit(s[k]))) {
            for (size_t m = i; m < k; m++) if (c4_is_digit(s[m])) s[m] = 'x';
            i = k - 1;
        }
    }
    for (char *p = s; (p = strstr(p, "Users\\")) != NULL; ) {
        p += 6;
        while (*p && *p != '\\' && *p != '/' && *p != '"') *p++ = '*'; /* names may contain spaces */
    }
}

/* ---------------- engine/script log capture (stub 0xCA6A0) ----------------
   The shipping build compiled logging out: 36 call sites (script Log(), the
   ~MP~ session traces) call a 16-byte stub that just returns. The mod replaces
   the stub with a jump to c4_mp_log_thunk. Those format strings never ran in the
   shipping build, so an argument could be wrong for its format; the formatter
   below therefore never dereferences a pointer it has not checked.
   The stub is not an ordinary function to its callers. It only stores rdx/r8/r9 in
   the caller's home space and returns, and the engine's code relies on that: 8 of
   the 36 call sites read a volatile register after the call without reloading it
   (0x3F0753 `sub [rax],1` after "OnClientJoind"; also after 0x1E60C4, 0x5B307B,
   0x5B30ED, 0x5F378E, 0x60C668, 0x60C719, 0x60C889). 0.3.0-0.5.2 jumped straight
   into a C function, which returns with rax/rcx/rdx/r8-r11/xmm0-5 and the flags
   changed. Since 0.5.3 the stub jumps to a thunk that does the stock stub's three
   stores and gives back every register, the flags, the SSE/x87 state (fxsave) and
   the thread's last-error value exactly as they came in. */
static bool c4_readable(const void *ptr, size_t *avail) {
    MEMORY_BASIC_INFORMATION mbi;
    if ((uintptr_t)ptr < 0x10000 || !VirtualQuery(ptr, &mbi, sizeof mbi)) return false;
    const DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mbi.Protect & ok)) return false;
    *avail = (size_t)((uint8_t *)mbi.BaseAddress + mbi.RegionSize - (const uint8_t *)ptr);
    return true;
}
typedef struct { char *buf; size_t cap, len; } C4Out;
static void out_ch(C4Out *o, char c) { if (o->len + 1 < o->cap) o->buf[o->len++] = c; o->buf[o->len < o->cap ? o->len : o->cap - 1] = 0; }
static void out_str(C4Out *o, const char *s) { while (*s) out_ch(o, *s++); }
static void out_safe_str(C4Out *o, const void *ptr, bool wide, int precision) {
    size_t avail;
    if (!ptr) { out_str(o, "(null)"); return; }
    if (!c4_readable(ptr, &avail)) { char t[40]; snprintf(t, sizeof t, "<bad %p>", ptr); out_str(o, t); return; }
    size_t limit = precision >= 0 && precision < 400 ? (size_t)precision : 400;
    if (wide) {
        const uint16_t *w = ptr;
        for (size_t i = 0; i < limit && (i + 1) * 2 <= avail && w[i]; i++) out_ch(o, w[i] < 0x80 ? (char)w[i] : '?');
    } else {
        const char *s = ptr;
        for (size_t i = 0; i < limit && i < avail && s[i]; i++) out_ch(o, s[i]);
    }
}
/* printf subset: flags, width, precision, h/l/ll/I64/I32/z/j/t/w, d i u x X o c p s S f e g %. */
static void c4_format_safe(char *dst, size_t cap, const char *fmt, va_list ap) {
    C4Out o = {dst, cap, 0};
    if (!cap) return;
    dst[0] = 0;
    size_t avail;
    if (!c4_readable(fmt, &avail)) { out_str(&o, "<bad format>"); return; }
    for (size_t i = 0; i < avail && fmt[i] && o.len + 1 < cap; i++) {
        if (fmt[i] != '%') { out_ch(&o, fmt[i]); continue; }
        char spec[32]; size_t sl = 0; spec[sl++] = '%';
        size_t j = i + 1;
        while (j < avail && fmt[j] && strchr("-+ #0", fmt[j]) && sl < 8) spec[sl++] = fmt[j++];
        if (j < avail && fmt[j] == '*') { int w = va_arg(ap, int); sl += (size_t)snprintf(spec + sl, sizeof spec - sl, "%d", w < -400 ? -400 : (w > 400 ? 400 : w)); j++; }
        else while (j < avail && fmt[j] >= '0' && fmt[j] <= '9' && sl < 12) spec[sl++] = fmt[j++];
        int precision = -1;
        if (j < avail && fmt[j] == '.') {
            j++; precision = 0;
            if (j < avail && fmt[j] == '*') { precision = va_arg(ap, int); j++; }
            else while (j < avail && fmt[j] >= '0' && fmt[j] <= '9') precision = precision * 10 + (fmt[j++] - '0');
            if (precision > 400) precision = 400;
            if (precision >= 0) sl += (size_t)snprintf(spec + sl, sizeof spec - sl, ".%d", precision);
        }
        bool wide = false, big = false;
        for (;;) {
            if (j < avail && fmt[j] == 'h') { j++; continue; }
            if (j < avail && fmt[j] == 'l') { j++; if (j < avail && fmt[j] == 'l') { big = true; j++; } else wide = true; continue; }
            if (j < avail && (fmt[j] == 'z' || fmt[j] == 'j' || fmt[j] == 't')) { big = true; j++; continue; }
            if (j + 2 < avail && fmt[j] == 'I' && fmt[j + 1] == '6' && fmt[j + 2] == '4') { big = true; j += 3; continue; }
            if (j + 2 < avail && fmt[j] == 'I' && fmt[j + 1] == '3' && fmt[j + 2] == '2') { j += 3; continue; }
            if (j < avail && fmt[j] == 'w') { wide = true; j++; continue; }
            if (j < avail && fmt[j] == 'L') { j++; continue; }
            break;
        }
        if (j >= avail || !fmt[j]) { out_ch(&o, '%'); break; }
        char conv = fmt[j], t[96];
        t[0] = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o':
            spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
            if (big) snprintf(t, sizeof t, spec, va_arg(ap, long long));
            else if (conv == 'd' || conv == 'i') snprintf(t, sizeof t, spec, (long long)va_arg(ap, int));
            else snprintf(t, sizeof t, spec, (long long)va_arg(ap, unsigned int));
            out_str(&o, t); break;
        case 'c': case 'C': { int c = va_arg(ap, int); out_ch(&o, (c >= 0x20 && c < 0x7f) ? (char)c : '?'); break; }
        case 'p': snprintf(t, sizeof t, "%p", va_arg(ap, void *)); out_str(&o, t); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            spec[sl++] = conv; spec[sl] = 0; snprintf(t, sizeof t, spec, va_arg(ap, double)); out_str(&o, t); break;
        case 's': out_safe_str(&o, va_arg(ap, void *), wide, precision); break;
        case 'S': out_safe_str(&o, va_arg(ap, void *), true, precision); break;
        case 'n': (void)va_arg(ap, void *); break; /* never write through it */
        case '%': out_ch(&o, '%'); break;
        default: out_ch(&o, '%'); out_ch(&o, conv); break;
        }
        i = j;
    }
}
/* JSON string body: escapes quotes, backslashes, control and non-ASCII bytes. */
static void c4_json_escape(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    for (const unsigned char *s = (const unsigned char *)src; *s && n + 7 < cap; s++) {
        if (*s == '"' || *s == '\\') { dst[n++] = '\\'; dst[n++] = (char)*s; }
        else if (*s < 0x20 || *s >= 0x7f) n += (size_t)snprintf(dst + n, cap - n, "\\u%04x", *s);
        else dst[n++] = (char)*s;
    }
    dst[n] = 0;
}
static SRWLOCK g_mplog_lock = SRWLOCK_INIT;
static volatile LONG g_stat_mplog, g_stat_mplog_dropped;
static ULONGLONG g_mplog_window; static int g_mplog_in_window; /* at most 200 lines a second */
#ifdef C4_TEST
static char g_mplog_last[600]; /* last formatted line, for the tests */
#endif
/* Called only by c4_mp_log_thunk. ap = the caller's argument area: the rdx/r8/r9 home
   slots the thunk has just filled (as the stock stub does), then the stack arguments,
   which is what a Win64 va_list is. */
void c4_mp_log_va(const char *fmt, va_list ap);
__attribute__((used)) void c4_mp_log_va(const char *fmt, va_list ap) {
    DWORD keep_error = GetLastError();
    AcquireSRWLockExclusive(&g_mplog_lock);
    ULONGLONG now = GetTickCount64();
    if (now - g_mplog_window >= 1000) { g_mplog_window = now; g_mplog_in_window = 0; }
    if (++g_mplog_in_window > 200 || g_stat_mplog >= 50000) {
        InterlockedIncrement(&g_stat_mplog_dropped); ReleaseSRWLockExclusive(&g_mplog_lock);
        SetLastError(keep_error); return;
    }
    char text[600], esc[800];
    c4_format_safe(text, sizeof text, fmt, ap);
    size_t n = strlen(text);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) text[--n] = 0;
    InterlockedIncrement(&g_stat_mplog);
#ifdef C4_TEST
    memcpy(g_mplog_last, text, sizeof g_mplog_last); /* the formatter's exact output */
#endif
    c4_scrub_text(text);
    c4_json_escape(esc, sizeof esc, text);
    c4_event("{\"event\":\"mp_log\",\"ms\":%llu,\"thread\":%lu,\"text\":\"%s\"}", now, GetCurrentThreadId(), esc);
    ReleaseSRWLockExclusive(&g_mplog_lock);
    SetLastError(keep_error);
}
/* What the patched stub jumps to. Layout after the prologue (rbp = entry rsp - 0x10):
     [rbp+0x20..0x37] caller's rdx/r8/r9 home slots (va_list start), stack args follow
     [rbp+0x10] return address   [rbp+8] rbp   [rbp] flags
     [rbp-8..-0x38] rax rcx rdx r8 r9 r10 r11
   then 0x228 bytes, rsp rounded down to 16 whatever the caller's alignment was (one
   site, 0x6105CC, is a tail jump): 0x20 home space for the C callee and the 512-byte
   fxsave image (x87/MMX, MXCSR, xmm0-15) at rsp+0x20. The callers use no ymm register
   (continuation/simd_scan.py), so the image covers all the SIMD state they can hold.
   cld: C code needs DF clear; popfq puts the caller's flags back. Unwind data is given
   so a stack walk or exception dispatch through a log call still finds the engine's
   frames; the tail `pop rbp; ret` is a form the unwinder recognises. */
void c4_mp_log_thunk(void);
__asm__(
    "    .text\n"
    "    .def c4_mp_log_thunk; .scl 2; .type 32; .endef\n"
    "    .globl c4_mp_log_thunk\n"
    "    .p2align 4\n"
    "    .seh_proc c4_mp_log_thunk\n"
    "c4_mp_log_thunk:\n"
    "    mov %rdx, 0x10(%rsp)\n"
    "    mov %r8, 0x18(%rsp)\n"
    "    mov %r9, 0x20(%rsp)\n"
    "    push %rbp\n"
    "    .seh_pushreg %rbp\n"
    "    pushfq\n"
    "    .seh_stackalloc 8\n"
    "    mov %rsp, %rbp\n"
    "    .seh_setframe %rbp, 0\n"
    "    .seh_endprologue\n"
    "    push %rax\n"
    "    push %rcx\n"
    "    push %rdx\n"
    "    push %r8\n"
    "    push %r9\n"
    "    push %r10\n"
    "    push %r11\n"
    "    sub $0x228, %rsp\n"
    "    and $-16, %rsp\n"
    "    fxsave64 0x20(%rsp)\n"
    "    cld\n"
    "    lea 0x20(%rbp), %rdx\n"
    "    call c4_mp_log_va\n"
    "    fxrstor64 0x20(%rsp)\n"
    "    mov -0x08(%rbp), %rax\n"
    "    mov -0x10(%rbp), %rcx\n"
    "    mov -0x18(%rbp), %rdx\n"
    "    mov -0x20(%rbp), %r8\n"
    "    mov -0x28(%rbp), %r9\n"
    "    mov -0x30(%rbp), %r10\n"
    "    mov -0x38(%rbp), %r11\n"
    "    mov %rbp, %rsp\n"
    "    popfq\n"
    "    pop %rbp\n"
    "    ret\n"
    "    .seh_endproc\n");

/* ---------------- session helpers ---------------- */
static uint8_t *peer_session(void) {
    uint8_t *s = AT(uint8_t *, RVA_SESSION_PTR);
    if (!s) return NULL;
    uint8_t *p = *(uint8_t **)(s + 0x30);
    if (!p || *(int32_t *)(p + 0x34) < 0 || !*(uint8_t **)(p + 0x48)) return NULL;
    return p;
}
static int local_logical(uint8_t *p) {
    int32_t ch = *(int32_t *)(p + 0x30);
    if (ch < 0) return -1;
    return *(int32_t *)(*(uint8_t **)(p + 0x48) + (int64_t)ch * CHANNEL_STRIDE + 8);
}
static int channel_of(uint8_t *p, int logical) { return *(int32_t *)(p + 0x58 + 4 * logical); }
static bool logical_connected(uint8_t *p, int logical) {
    if (logical < 0 || logical >= 32) return false;
    int32_t ch = channel_of(p, logical);
    if (ch < 0) return false;
    return (*(uint32_t *)(*(uint8_t **)(p + 0x48) + (int64_t)ch * CHANNEL_STRIDE) >> 1) & 1u;
}
static int players(void) {
    int n = AT(int16_t, RVA_COUNT);
    return n < 2 ? 2 : (n > C4_MAX_PLAYERS ? C4_MAX_PLAYERS : n);
}

/* Kit11 authority/identity snapshot (implemented further down, after the
   session-join state it reads): filled on the session-owning thread, validated
   by the pure C4ValidateAuthSnapshot and published as an immutable copy.
   LoadLevelCoop's host/client bytes are kept here as last fixed for this
   logical id, so the snapshot can re-check them against the mapping. */
static uint8_t g_ctx_host, g_ctx_client;
static bool g_ctx_seen;
static void c4_auth_publish(const char *where, bool force);

/* ---------------- shared state (g_lock) ---------------- */
typedef struct {
    bool valid; int32_t seq; uint8_t pkt[C4_INPUT_BYTES]; uint8_t game[C4_ACTION_BYTES];
    ULONGLONG last_ms;  /* when the last accepted input packet arrived */
    bool dead;          /* dropped for silence; stays dropped for this session (no rejoin) */
    ULONGLONG disc_since; /* 0.6.2: when its session channel was first seen disconnected */
} C4Client;
static C4Client g_cl[C4_MAX_PLAYERS];
static C4ExtEntry g_host_ring[C4_RING], g_client_ring[C4_RING];
static void *g_session_seen;
static ULONGLONG g_session_since, g_ready_block_until, g_last_reset_log, g_load_started;
static bool g_loading; /* host: a level load is in progress (until every live client reports loaded) */
static bool g_synth_ready_prev, g_ext_miss_logged, g_empty_logged;
static uint8_t g_meta[C4_MAX_PLAYERS][15];
static bool g_meta_pending[C4_MAX_PLAYERS];
static uint8_t g_synth[C4_INPUT_BYTES];
static int32_t g_deq_tick; static bool g_have_deq; /* game thread only */
static volatile LONG g_stat_in[C4_MAX_PLAYERS], g_stat_ext_miss, g_stat_ext_hit, g_stat_sends, g_stat_deferred, g_stat_partial;
static volatile LONG g_stat_clamped, g_stat_empty, g_stat_dropped, g_stat_load_reset, g_mm_thread;
/* matchmaking-wait diagnostics (0.5.3), reset at every mm_start_enter */
static volatile LONG g_mm_chan_updates, g_mm_assign_decodes, g_mm_wait_logs, g_mm_wait_busy;
static ULONGLONG g_mm_since, g_mm_wait_next;

static void sync_session_locked(void) {
    void *s = AT(void *, RVA_SESSION_PTR);
    if (s == g_session_seen) return;
    g_session_seen = s;
    memset(g_cl, 0, sizeof g_cl);
    memset(g_host_ring, 0, sizeof g_host_ring);
    memset(g_client_ring, 0, sizeof g_client_ring);
    memset(g_meta_pending, 0, sizeof g_meta_pending);
    g_session_since = GetTickCount64();
    g_ready_block_until = 0; g_synth_ready_prev = false; g_ext_miss_logged = false; g_empty_logged = false;
    g_loading = true; g_load_started = g_session_since; /* every session starts with a load */
    c4_event("{\"event\":\"session_change\",\"present\":%s}", s ? "true" : "false");
}

/* Host: a client that went silent (or never spoke) can't be allowed to hold
   every other PC at the 64-tick throttle forever. Sticky: a dropped client's
   missing records are gone, so letting it back would freeze the host again. */
/* 0.6.2: a member whose session channel the network layer has disconnected is
   dropped after C4_DISCONNECT_DROP_MS, during loads too, instead of holding the
   host at the 64-tick throttle for 15 s (2026-11-17: VM1 left, the host stalled
   with 63 unacknowledged records and every PC then lost the session). */
#define C4_DISCONNECT_DROP_MS 1000
static void drop_check_locked(uint8_t *p, ULONGLONG now) {
    for (int k = 1; k < players(); k++) {
        C4Client *c = &g_cl[k];
        if (c->dead || channel_of(p, k) < 0) continue;
        const char *reason = NULL;
        if (!logical_connected(p, k)) {
            if (!c->disc_since) c->disc_since = now;
            if (now - c->disc_since >= C4_DISCONNECT_DROP_MS) reason = "disconnected";
        } else c->disc_since = 0;
        if (!reason) {
            /* Clients send no input while they load a level, so silence during a
               load is normal; past the grace period it counts from the grace end. */
            ULONGLONG base = g_loading ? g_load_started + C4_LOAD_GRACE_MS : 0;
            if (now < base) continue;
            ULONGLONG heard = c->last_ms > base ? c->last_ms : base;
            bool silent = c->valid && now - heard > C4_SILENT_DROP_MS;
            bool never = !c->valid && now - g_session_since > C4_NEVER_DROP_MS;
            if (silent) reason = "silent";
            else if (never) reason = "never_heard";
            else continue;
        }
        c->dead = true;
        InterlockedIncrement(&g_stat_dropped);
        c4_event("{\"event\":\"client_dropped\",\"logical\":%d,\"reason\":\"%s\",\"silent_ms\":%llu,\"ms\":%llu}", k,
                 reason, (unsigned long long)(c->valid ? now - c->last_ms : now - g_session_since), (unsigned long long)now);
    }
}

/* A new level load starts: forget every client's "loaded" flag and ignore
   flags that arrive in the next moments (packets sent before the client
   itself started loading). Mod bug #1: Kit5 OR-ed stale flags. */
static void reset_ready(const char *where) {
    ULONGLONG now = GetTickCount64();
    AcquireSRWLockExclusive(&g_lock);
    for (int k = 0; k < C4_MAX_PLAYERS; k++) g_cl[k].pkt[C4_PKT_FLAG_B] = 0;
    g_ready_block_until = now + C4_READY_BLOCK_MS;
    g_loading = true; g_load_started = now;
    g_synth_ready_prev = false;
    bool log = now - g_last_reset_log > 5000;
    if (log) g_last_reset_log = now;
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedIncrement(&g_stat_load_reset);
    if (log) c4_event("{\"event\":\"ready_reset\",\"where\":\"%s\"}", where);
}

/* Host: keep the stock "peer" (0x1BE96FC) on a connected, live client.
   Stock code records and injects only while that peer is connected (#18). */
static void retarget_dest(uint8_t *p, const char *where, int prefer) {
    if (local_logical(p) != 0 || players() <= 2) return;
    int32_t dest = AT(int32_t, RVA_DEST);
    int pick = -1;
    if (prefer >= 1 && prefer < players() && logical_connected(p, prefer) && !g_cl[prefer].dead) pick = prefer;
    else if (dest >= 1 && dest < players() && logical_connected(p, dest) && !g_cl[dest].dead) return;
    for (int k = 1; k < players() && pick < 0; k++) if (logical_connected(p, k) && !g_cl[k].dead) pick = k;
    if (pick < 0 || pick == dest) return;
    AT(int32_t, RVA_DEST) = pick;
    c4_event("{\"event\":\"dest_retarget\",\"where\":\"%s\",\"old\":%d,\"new\":%d}", where, dest, pick);
}

/* ---------------- hooks ---------------- */
typedef void (*LoadFn)(void *, void *, int32_t, uint8_t, uint8_t);
typedef void (*HandlerFn)(void *, int32_t, int32_t, int32_t, void *, void *, void *, uint64_t);
typedef uint64_t (*U64Fn)(void);
typedef void (*ActsFn)(uint8_t *);
typedef void (*InjectFn)(uint8_t *, uint32_t *);
typedef uint64_t (*DeqFn)(void *);
typedef void (*SerFn)(void *, void *, void *);
typedef void (*ActIoFn)(void *, void *);
static LoadFn o_loadcoop; static HandlerFn o_handler; static U64Fn o_hostsend, o_poll;
static ActsFn o_record; static InjectFn o_inject; static DeqFn o_dequeue; static SerFn o_tick_ser, o_tick_des;
typedef void (*CollectFn)(uint8_t, uint8_t *, uint8_t *);
static CollectFn o_collect;
static void *g_input_scope;
static LONG g_input_map;
static bool g_input_have_view, g_input_held;
static uint8_t g_input_view[8];
static unsigned g_input_filtered, g_input_filter_logs;
#ifdef C4_TEST
static bool g_test_menu_capture;
#define c4_capture_requested() (g_test_menu_capture)
#else
#define c4_capture_requested() c4_overlay_capture_input()
#endif

/* Engine-built neutral action (weapon/zoom selectors -1, no buttons, no movement)
   with the given facing pair. */
static void c4_neutral_action(uint8_t *action, const uint8_t *facing) {
    uint8_t control[0x34], neutral[C4_ACTION_BYTES];
    ((void (*)(uint32_t, void *))(void *)(g_ce + 0xa9a984))(UINT32_MAX, control);
    ((void (*)(const void *, void *))(void *)(g_ce + 0xa9a8a4))(control, neutral);
    if (facing) memcpy(neutral + 4, facing, 8);
    else memset(neutral + 4, 0, 8);
    memcpy(action, neutral, sizeof neutral);
}

/* 0.6.2: the 0.6.1 collector filter ran (197 frames in the 2026-11-17 live test)
   yet the host still moved, in sync on every PC. So the host's slot 0 is
   rebuilt somewhere between the collector and the wire record. The decision is
   latched once per tick at the collector and the same neutral action is written
   again after 0xAB1324 and right before the wire record 0xAB14E0, which is what
   every PC (host included) simulates. menu_slot0 events record, per stage, what
   slot 0 held before each overwrite and whether the buffers are the same frame. */
static bool g_menu_tick;              /* game thread: this tick's host action is blocked */
static uint8_t *g_menu_frame;         /* game thread: the collector's frame + 0xc */
static unsigned g_menu_diag_ticks;    /* ticks since this menu activation */
static volatile LONG g_menu_diag_events;
static void c4_menu_slot0(const char *stage, const uint8_t *a) {
    unsigned t = g_menu_diag_ticks;
    if (!(t < 4 || t % 90 == 0) || InterlockedIncrement(&g_menu_diag_events) > 96) return;
    uint32_t w[6]; memcpy(w, a, sizeof w);
    c4_event("{\"event\":\"menu_slot0\",\"stage\":\"%s\",\"t\":%u,\"tick\":%d,\"same_frame\":%s,"
             "\"flags\":\"%08x\",\"face\":[\"%08x\",\"%08x\"],\"move\":[\"%08x\",\"%08x\",\"%08x\"]}",
             stage, t, AT(int32_t, RVA_NEXT_TICK), a == g_menu_frame ? "true" : "false",
             w[0], w[1], w[2], w[3], w[4], w[5]);
}

/* Native local input collection, BEFORE AB1324 merges remote input and before
   the host records/sends the tick. Only the host's own action is neutralized;
   clients replay the resulting ordinary native record unchanged. */
static void hk_collect(uint8_t collect, uint8_t *record, uint8_t *metadata) {
    o_collect(collect, record, metadata);
    g_menu_tick = false;
    g_menu_frame = record ? record + 0xc : NULL;
    void *scope = g_active ? AT(void *, RVA_SESSION_PTR) : NULL;
    if (scope != g_input_scope || g_map_gen != g_input_map) {
        g_input_scope = scope; g_input_map = g_map_gen;
        g_input_have_view = false; g_input_held = false;
    }
    uint8_t *session = scope ? peer_session() : NULL;
    bool own = collect && record && session && local_logical(session) == 0 &&
               AT(uint8_t, RVA_NET_PATH) && (*(uint32_t *)(record + 8) & 1u);
    bool capture = own && c4_capture_requested();
    if (!capture) {
        if (g_input_held && g_input_filter_logs++ < 32)
            c4_event("{\"event\":\"menu_action_filter\",\"active\":false,\"frames\":%u}", g_input_filtered);
        g_input_held = false;
        if (own) { memcpy(g_input_view, record + 0xc + 4, 8); g_input_have_view = true; }
        return;
    }
    uint8_t *action = record + 0xc;
    if (!g_input_held) {
        if (!g_input_have_view) memcpy(g_input_view, action + 4, 8);
        g_input_have_view = true; g_input_held = true; g_input_filtered = 0;
        g_menu_diag_ticks = 0;
        if (g_input_filter_logs++ < 32)
            c4_event("{\"event\":\"menu_action_filter\",\"active\":true,\"next_rec\":%d}", AT(int32_t, RVA_NEXT_TICK));
    } else g_menu_diag_ticks++;
    /* Use the shipped constructors, not an assumed zero action: weapon/zoom
       selectors must be -1. Preserve the last pre-menu facing pair. */
    c4_menu_slot0("collect", action);
    c4_neutral_action(action, g_input_view);
    g_menu_tick = true;
    g_input_filtered++;
}

/* Host only, after the collector latched this tick: overwrite slot 0 again. */
static void c4_menu_reapply(const char *stage, uint8_t *actions) {
    if (!g_menu_tick || !actions) return;
    uint8_t *p = g_active ? peer_session() : NULL;
    if (!p || local_logical(p) != 0) return;
    c4_menu_slot0(stage, actions);
    c4_neutral_action(actions, g_input_view);
}

static void fix_role(const char *where) {
    if (AT(int32_t, RVA_ROLE) < 0) return; /* offline */
    uint8_t *p = peer_session();
    if (!p) return;
    int me = local_logical(p);
    int32_t role = AT(int32_t, RVA_ROLE);
    if (me >= 0 && me < C4_MAX_PLAYERS && role != me) {
        AT(int32_t, RVA_ROLE) = me;
        c4_event("{\"event\":\"role_fixed\",\"where\":\"%s\",\"old\":%d,\"logical\":%d,\"players\":%d}", where, role, me, players());
    }
}

/* LoadLevelCoop records "host or client" in two bytes of its engine object
   (0x67F84..0x67FCB): [ctx+0x32]=1 on the host (role 0), [ctx+0x33]=1 on a client
   (role 1); any other role writes nothing. Two script natives that queue mission
   commands (0x68210 -> code 0xD, 0x68310 -> 0xC) read them online: host -> send
   through the tick stream, client -> ignore, NEITHER -> run the command locally,
   which would desync. Stock clients 2/3 only get the client byte because the mod
   fixes their role after this function returns; this guard makes it certain. */
#define CTX_HOST_BYTE 0x32
#define CTX_CLIENT_BYTE 0x33
static int c4_fix_host_client_bytes(uint8_t *ctx, int logical) {
    if (!ctx || logical < 0) return -1;
    uint8_t want_host = logical == 0, want_client = logical > 0;
    int before = ctx[CTX_HOST_BYTE] | (ctx[CTX_CLIENT_BYTE] << 8);
    if (ctx[CTX_HOST_BYTE] != want_host || ctx[CTX_CLIENT_BYTE] != want_client) {
        ctx[CTX_HOST_BYTE] = want_host; ctx[CTX_CLIENT_BYTE] = want_client;
        return before; /* changed */
    }
    return -2; /* already right */
}

static void c4_load_hold_release(const char *where);
static void hk_loadcoop(void *ctx, void *map, int32_t difficulty, uint8_t is_new, uint8_t online) {
    c4_load_hold_release("load_coop");
    if (g_active) {
        c4_event("{\"event\":\"load_coop_enter\",\"online\":%d,\"is_new\":%d,\"difficulty\":%d,\"count\":%d,\"error\":%d}",
                 online, is_new, difficulty, AT(int16_t, RVA_COUNT), AT(int32_t, RVA_ERROR));
        if (online) reset_ready("load_coop");
    }
    o_loadcoop(ctx, map, difficulty, is_new, online);
    if (!g_active || !online) return;
    AcquireSRWLockExclusive(&g_lock);
    sync_session_locked(); /* drop any sidecar left from a previous session (repro client_session_reset) */
    ReleaseSRWLockExclusive(&g_lock);
    uint8_t *p = peer_session();
    c4_event("{\"event\":\"load_coop\",\"role\":%d,\"logical\":%d,\"players\":%d,\"dest\":%d}",
             AT(int32_t, RVA_ROLE), p ? local_logical(p) : -9, players(), AT(int32_t, RVA_DEST));
    fix_role("load_coop");
    if (p) retarget_dest(p, "load_coop", 1);
    if (p && ctx) {
        int me = local_logical(p);
        uint8_t *c = (uint8_t *)ctx;
        int r = c4_fix_host_client_bytes(c, me);
        c4_event("{\"event\":\"host_client_bytes\",\"logical\":%d,\"value\":%d,\"fixed_from\":%d}",
                 me, c[CTX_HOST_BYTE] | (c[CTX_CLIENT_BYTE] << 8), r);
        g_ctx_seen = true; /* the snapshot re-checks these against the mapping */
        g_ctx_host = c[CTX_HOST_BYTE];
        g_ctx_client = c[CTX_CLIENT_BYTE];
    }
    c4_auth_publish("load_coop", true); /* mapping just changed: refresh before anything else reads it */
}

/* ---------------- start gate (findings #21-24, #39) ---------------- */
typedef void (*MmStartFn)(void *, void *, void *, void *);
typedef int32_t (*CountFn)(uint8_t *);
typedef uint64_t (*ResetFn)(void *, void *, void *, void *);
static MmStartFn o_mm_start; static CountFn o_players_count; static ResetFn o_load_reset;

static void hk_mm_start(void *a, void *b, void *c, void *d) {
    if (!g_active) { o_mm_start(a, b, c, d); return; }
    ULONGLONG t0 = GetTickCount64();
    LONG clamped0 = g_stat_clamped;
    c4_event("{\"event\":\"mm_start_enter\",\"host\":%d,\"count\":%d,\"error\":%d}",
             AT(uint8_t, RVA_IS_HOST) != 0, AT(int16_t, RVA_COUNT), AT(int32_t, RVA_ERROR));
    g_mm_since = t0; g_mm_wait_next = 0;
    InterlockedExchange(&g_mm_chan_updates, 0); InterlockedExchange(&g_mm_assign_decodes, 0); InterlockedExchange(&g_mm_wait_logs, 0);
    InterlockedExchange(&g_mm_thread, (LONG)GetCurrentThreadId());
    o_mm_start(a, b, c, d);
    InterlockedExchange(&g_mm_thread, 0);
    c4_event("{\"event\":\"mm_start_exit\",\"ms\":%llu,\"error\":%d,\"quit\":%d,\"clamped\":%ld,\"chan_updates\":%ld,\"assign_decodes\":%ld}",
             (unsigned long long)(GetTickCount64() - t0), AT(int32_t, RVA_ERROR), AT(uint8_t, RVA_QUIT), g_stat_clamped - clamped0,
             g_mm_chan_updates, g_mm_assign_decodes);
}

/* Script native PlayersCount: real count, except at most 2 inside 0x65F70
   (where the script's Init -> ApplyChangeMode picks "splitscreen" only for 2). */
static int32_t hk_players_count(uint8_t *session) {
    int32_t n = o_players_count(session);
    if (g_active && n > 2 && (DWORD)g_mm_thread == GetCurrentThreadId()) {
        if (InterlockedIncrement(&g_stat_clamped) <= 8)
            c4_event("{\"event\":\"players_count_clamped\",\"real\":%d,\"reported\":2}", n);
        return 2;
    }
    return n;
}

/* 0xAF4B14: called every frame by the tick scheduler (and by revert paths);
   once per load (latch byte 0x2EA31D8 goes 0 -> 1) it tells MCC's loading
   screen and, online, clears the ready flag and the client slot's copy. */
/* g_map_gen (bumped once per level load) is declared with the canary */
static void c4_edge_load(void);
static bool c4_span_readable(const void *ptr, size_t n);
/* 0.7.3 client load hold (C4LoadHoldDequeue): set when the latch flips on a client,
   released when its own LoadLevelCoop starts. Game thread only. */
static bool g_load_hold;
static int32_t g_load_hold_tick = -1;
static unsigned g_load_hold_blocked;
static int32_t c4_game_tick(void) {
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    return gt ? *(int32_t *)(gt + 0xc) : -1;
}
static void c4_load_hold_release(const char *where) {
    if (!g_load_hold) return;
    g_load_hold = false;
    c4_event("{\"event\":\"load_hold\",\"state\":\"released\",\"where\":\"%s\",\"latch_tick\":%d,\"blocked\":%u}",
             where, g_load_hold_tick, g_load_hold_blocked);
}
static uint64_t hk_load_reset(void *a, void *b, void *c, void *d) {
    uint8_t before = AT(uint8_t, RVA_LOAD_LATCH);
    uint64_t r = o_load_reset(a, b, c, d);
    if (!before && AT(uint8_t, RVA_LOAD_LATCH)) {
        if (g_active) c4_edge_load();
        InterlockedIncrement(&g_map_gen);
        int32_t role = AT(int32_t, RVA_ROLE);
        if (g_active && role > 0 && AT(void *, RVA_SESSION_PTR)) {
            g_load_hold = true; g_load_hold_tick = c4_game_tick(); g_load_hold_blocked = 0;
            c4_event("{\"event\":\"load_hold\",\"state\":\"set\",\"role\":%d,\"latch_tick\":%d}", role, g_load_hold_tick);
        }
    }
    if (g_active && !before && AT(uint8_t, RVA_LOAD_LATCH) && AT(int32_t, RVA_ROLE) >= 0) reset_ready("load_screen");
    return r;
}

/* ---------------- campaign scripts for players 3 and 4 (0.5.0) ----------------
   The level scripts name players only as player0/player1 = the first two entries of
   (players) (findings #33/#38/#43, M1-M12). Everyone after them is a "follower" of
   player0: whatever a script does to player0's unit is done to them too:
     - object_teleport (cutscene staging, start strands on a10/b40/c40): the follower
       goes through the same engine call the stock "teleport everyone not inside" uses
       (0xC57200: 0xC57B9C(unit, flag, 1) + 0xBA83EC), whose player placement 0xAD2920
       already spreads several players around one flag;
     - unit_suspended, unit_exit_vehicle (riders of player0's vehicle), vehicle_load_magic
       and unit_enter_vehicle (a free seat of the same kind: insertion Pelicans on
       a50/b30/c10, extractions), player_add_equipment (starting profiles).
   Lethal and hazard volumes (M1/M2/M3): the scripts damage only player0/player1. At each
   level load the mod reads the scenario's own script syntax for
     (if (volume_test_object(s) V playerN) (damage_object E playerN))   and
     (sleep_until (volume_test_objects V (players))) ... (damage_object E playerN)
   and, when the script runs that test/damage for player0, applies E to every other
   player inside V that no script line covers (players 3-4 everywhere; player 2 on
   c20/d40, whose lines sit under the never-true `coop` global; c40's kill box).
   All-player tests (volume_test_objects_all over the players) keep their stock result
   since 0.5.2: they also drive (not ...) tests and AI wave logic (R3-11), so everyone
   has to walk in, as in stock co-op. Stranded and fallen players are handled above.
   Everything here runs inside script evaluation on every PC, reads only simulation
   state and calls only simulation functions, so all PCs do the same thing on the same
   tick (lockstep). With two players or fewer nothing changes except the lethal-volume
   coverage of player 2 on c20/d40/c40. */
enum {
    RVA_HS_SYNTAX = 0x1c421a0, RVA_SCENARIO = 0x1c55c78, RVA_TAG_BASE = 0x2ea3410, RVA_TAG_MEMORY = 0x2d9ce10,
    RVA_TELEPORT_FLAG = 0xc57b9c, RVA_SUSPEND = 0xb064b0, RVA_EXIT_VEHICLE = 0xb06ec8, RVA_LOAD_MAGIC = 0xb067ac,
    RVA_ENTER_VEHICLE = 0xb062c4, RVA_ADD_EQUIPMENT = 0xad0174, RVA_DAMAGE_OBJECT = 0xc58310,
    RVA_VOLUME_TEST_LIST = 0xc572b0, RVA_VOLUME_TEST_OBJECT = 0xb721cc,
    RVA_INTERP_RESET = 0xba83ec, RVA_UNIT_PLAYER = 0xad2078, RVA_PLAYER_PLACE = 0xad2fbc, RVA_OBJECT_GET = 0xb389a4,
    RVA_GAME_REVERT = 0xac360c, /* game_revert native 0xB1E1D4 -> request (sets 0x2B23702) */
    RVA_LIST_NEW = 0xbfc070, RVA_LIST_ADD = 0xbfc144, RVA_LIST_FIRST = 0xbfc28c, RVA_LIST_NEXT = 0xbfc2b8,
    /* return addresses inside the script natives (call + 5) */
    RET_OBJECT_TELEPORT = 0xb19712,   /* object_teleport 0xB196D0 -> 0xC57B9C */
    RET_ADD_EQUIPMENT = 0xb1db91,     /* player_add_equipment 0xB1DB54 -> 0xAD0174 */
    RET_SPAWN_EQUIPMENT = 0xad4524,   /* player spawn 0xAD4184 -> 0xAD0174, profile = deaths > 0 ? 1 : 0 */
    RET_VOLUME_TEST_OBJECT = 0xb193c2,/* volume_test_object 0xB19384 -> 0xB721CC */
};
typedef void (*TeleportFlagFn)(uint64_t, uint64_t, uint64_t);
typedef void (*Unit2Fn)(uint64_t, uint64_t);
typedef void (*Unit1Fn)(uint64_t);
typedef void (*Unit0Fn)(void);
typedef uint64_t (*LoadMagicFn)(uint64_t, const char *, uint64_t);
typedef void (*EnterVehicleFn)(uint64_t, uint64_t, const char *);
typedef void (*Unit3Fn)(uint64_t, uint64_t, uint64_t);
typedef uint64_t (*VolumeListFn)(uint64_t, uint64_t, uint64_t);
typedef uint64_t (*VolumeObjectFn)(uint64_t, uint64_t);
typedef uint32_t (*UnitPlayerFn)(uint32_t);
typedef uint64_t (*PlayerPlaceFn)(uint32_t, uint32_t, const float *);
typedef uint8_t *(*ObjectGetFn)(uint32_t, uint32_t);
typedef int32_t (*ListNewFn)(void);
typedef void (*ListAddFn)(uint32_t, uint32_t);
typedef uint32_t (*ListFirstFn)(uint32_t, int32_t *);
typedef uint32_t (*ListNextFn)(void *, int32_t *);
static TeleportFlagFn o_teleport_flag; static Unit2Fn o_suspend, o_damage; static Unit1Fn o_exit_vehicle;
static LoadMagicFn o_load_magic; static EnterVehicleFn o_enter_vehicle; static Unit3Fn o_add_equipment;
static VolumeListFn o_volume_list; static VolumeObjectFn o_volume_object;
static volatile LONG g_stat_follow_teleport, g_stat_follow_suspend, g_stat_follow_exit, g_stat_follow_board,
    g_stat_follow_equip, g_stat_lethal, g_stat_revert, g_follow_logged;

#define FN(T, rva) ((T)(void *)(g_ce + (rva)))
#define NO_HANDLE 0xffffffffu
/* (players) order: units[0] is the scripts' player0 (0.7.2: was slot order, so player0
   was taken to be the host and no follower hook ever matched with 3+ players) */
static int c4_units(uint32_t units[C4_MAX_UNITS]) { return C4ScriptPlayerUnits(AT(uint8_t *, RVA_PLAYER_DATA), units); }
static void c4_follow_log(const char *what, uint32_t unit, int followers) {
    if (InterlockedIncrement(&g_follow_logged) <= 64)
        c4_event("{\"event\":\"script_follow\",\"what\":\"%s\",\"player0_unit\":\"0x%x\",\"followers\":%d}", what, unit, followers);
}

/* Live-trace 2026-11-17: the follower hooks have never fired in any live run while every
   static precondition verifies (hook RVAs and prologue bytes, native call sites 0xB1970D /
   0xB1DB8C / 0xB1AC3C / 0xB1ADB4 / 0xB1AF99 / 0xB1B42F, dispatch names, the player-array
   layout the engine's own iterator 0xBBB7B4 uses). Log the runtime inputs on the first few
   invocations of each hook so one short live run separates the remaining candidates:
   the actual return address seen by __builtin_return_address(0), and the mod's player-array
   units against the unit the native passed. Bounded: a few events per hook, once per run. */
#define C4_PROBE_MAX 4
static void c4_follow_probe(const char *hook, volatile LONG *n, void *ret, uintptr_t expect, uint32_t arg0) {
    if (*n >= C4_PROBE_MAX) return; /* spent: no more counting, so the counter cannot wrap */
    if (InterlockedIncrement(n) > C4_PROBE_MAX) return;
    uint32_t units[C4_MAX_UNITS];
    int count = c4_units(units);
    c4_event("{\"event\":\"follow_probe\",\"hook\":\"%s\",\"arg\":\"0x%x\",\"ret\":\"0x%llx\",\"expect\":\"0x%llx\","
             "\"units\":%d,\"u\":[\"0x%x\",\"0x%x\",\"0x%x\",\"0x%x\"],\"match\":%d}",
             hook, arg0, (unsigned long long)(uintptr_t)ret, (unsigned long long)expect, count,
             count > 0 ? units[0] : 0, count > 1 ? units[1] : 0, count > 2 ? units[2] : 0, count > 3 ? units[3] : 0,
             count > 0 && units[0] == arg0);
}
static volatile LONG g_probe_teleport, g_probe_equip, g_probe_volume, g_probe_suspend, g_probe_exit, g_probe_enter, g_probe_magic;
/* 0xC57B9C, 0xAD0174 and 0xB721CC have other engine callers (0xC57200 per player, spawn
   equipment, 0xAD2920 placement), which could spend a shared budget before the script
   native ever calls. The matched-return path has its own budget (code review F6). */
static volatile LONG g_probe_teleport_hit, g_probe_equip_hit, g_probe_volume_hit;
static uint32_t c4_parent(uint32_t object) {
    uint8_t *o = object == NO_HANDLE ? NULL : FN(ObjectGetFn, RVA_OBJECT_GET)(object, 0xffffffffu);
    return o ? *(uint32_t *)(o + 0xd8) : NO_HANDLE;
}
static bool c4_list_has(uint32_t list, uint32_t object) {
    if (list == NO_HANDLE) return false;
    int32_t ref; int guard = 0;
    for (uint32_t o = FN(ListFirstFn, RVA_LIST_FIRST)(list, &ref); o != NO_HANDLE && guard < 256; o = FN(ListNextFn, RVA_LIST_NEXT)(NULL, &ref), guard++)
        if (o == object) return true;
    return false;
}

/* lethal-volume rules of the loaded scenario */
static C4LethalRule g_lethal[C4_MAX_LETHAL];
static int g_lethal_count;
static LONG g_lethal_gen = -1;
static const uint8_t *g_lethal_nodes; static int32_t g_lethal_node_count;
static int32_t g_hs_parent[65536];
static uint8_t *c4_tag_address(int32_t ptr) {
    return ptr ? (uint8_t *)(intptr_t)((int64_t)ptr - AT(int64_t, RVA_TAG_BASE) + AT(int64_t, RVA_TAG_MEMORY)) : NULL;
}
static void c4_lethal_refresh(void) {
    uint8_t *pool = AT(uint8_t *, RVA_HS_SYNTAX), *scen = AT(uint8_t *, RVA_SCENARIO);
    if (!pool || !scen) { g_lethal_count = 0; g_lethal_gen = -1; return; }
    const uint8_t *nodes = pool + *(int32_t *)(pool + 0x34);
    int32_t count = *(uint16_t *)(pool + 0x2e);
    if (g_lethal_gen == g_map_gen && nodes == g_lethal_nodes && count == g_lethal_node_count) return;
    int32_t scripts = *(int32_t *)(scen + 0x49c), globals = *(int32_t *)(scen + 0x4a8);
    C4ScriptView v = {nodes, count, *(uint16_t *)(pool + 0x22),
                      scripts > 0 && scripts < 4096 ? c4_tag_address(*(int32_t *)(scen + 0x4a0)) : NULL, scripts,
                      globals > 0 && globals < 4096 ? c4_tag_address(*(int32_t *)(scen + 0x4ac)) : NULL, globals,
                      NULL, 0};
    /* script string data (tag data: size +0x488, pointer +0x494): names high functions like game_revert */
    int32_t strings = *(int32_t *)(scen + 0x488);
    if (strings > 0 && strings < 0x100000) { v.strings = (const char *)c4_tag_address(*(int32_t *)(scen + 0x494)); v.strings_size = v.strings ? strings : 0; }
    g_lethal_count = C4LethalRules(&v, g_hs_parent, g_lethal, C4_MAX_LETHAL);
    g_lethal_gen = g_map_gen; g_lethal_nodes = nodes; g_lethal_node_count = count;
    char list[512]; size_t len = 0; list[0] = 0;
    for (int i = 0; i < g_lethal_count && len + 32 < sizeof list; i++)
        len += (size_t)snprintf(list + len, sizeof list - len, "%s[%d,%d,%d]", i ? "," : "", g_lethal[i].volume, g_lethal[i].kind, g_lethal[i].covered);
    c4_event("{\"event\":\"lethal_rules\",\"nodes\":%d,\"scripts\":%d,\"rules\":%d,\"list\":[%s]}", count, scripts, g_lethal_count, list);
}
/* E on every player inside V whose position no script line covers; for a REVERT rule
   (a10 burn trap, R3-01) one uncovered player inside requests the script's own revert */
static void c4_lethal_apply(const C4LethalRule *r, const uint32_t *units, int n) {
    for (int p = 1; p < n; p++) {
        if (p < 8 && (r->covered >> p) & 1) continue;
        if (!(o_volume_object((uint64_t)(uint16_t)r->volume, units[p]) & 0xff)) continue;
        if (r->kind == C4_LETHAL_REVERT) {
            FN(Unit0Fn, RVA_GAME_REVERT)();
            if (InterlockedIncrement(&g_stat_revert) <= 16)
                c4_event("{\"event\":\"lethal_revert\",\"volume\":%d,\"position\":%d,\"unit\":\"0x%x\"}", r->volume, p, units[p]);
            return;
        }
        o_damage(r->effect, units[p]);
        if (InterlockedIncrement(&g_stat_lethal) <= 32)
            c4_event("{\"event\":\"lethal_volume\",\"volume\":%d,\"position\":%d,\"unit\":\"0x%x\"}", r->volume, p, units[p]);
    }
}
static void c4_lethal_on_test(int16_t volume, uint32_t object, uint8_t kind, uint32_t effect) {
    c4_lethal_refresh();
    if (!g_lethal_count) return;
    uint32_t units[C4_MAX_UNITS]; int n = c4_units(units);
    if (n < 2) return;
    if (object != units[0]) {
        if (kind != C4_LETHAL_WAKE) return;
        /* (WAKE: player0 was checked before the damage; if it died and left the list,
           the uncovered positions shift, so cover everyone else inside the volume) */
        int k = 0; for (int i = 0; i < n; i++) if (units[i] != object) units[k++] = units[i];
        for (int i = k; i > 0; i--) units[i] = units[i - 1];
        units[0] = object; n = k + 1;
    }
    for (int i = 0; i < g_lethal_count; i++)
        if (g_lethal[i].volume == volume &&
            (g_lethal[i].kind == kind || (kind == C4_LETHAL_TEST && g_lethal[i].kind == C4_LETHAL_REVERT)) &&
            (kind != C4_LETHAL_WAKE || g_lethal[i].effect == effect))
            c4_lethal_apply(&g_lethal[i], units, n);
}

static void hk_teleport_flag(uint64_t object, uint64_t flag, uint64_t player_fix) {
    o_teleport_flag(object, flag, player_fix);
    void *ret = __builtin_return_address(0);
    if (ret != (void *)(g_ce + RET_OBJECT_TELEPORT)) {
        c4_follow_probe("teleport", &g_probe_teleport, ret, (uintptr_t)(g_ce + RET_OBJECT_TELEPORT), (uint32_t)object);
        return;
    }
    if (!g_stat_follow_teleport) c4_follow_probe("teleport_native", &g_probe_teleport_hit, ret, (uintptr_t)(g_ce + RET_OBJECT_TELEPORT), (uint32_t)object);
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int n = C4Followers(units, c4_units(units), (uint32_t)object, f);
    for (int i = 0; i < n; i++) { o_teleport_flag(f[i], flag, 1); FN(Unit1Fn, RVA_INTERP_RESET)(f[i]); }
    if (n) { InterlockedIncrement(&g_stat_follow_teleport); c4_follow_log("teleport", (uint32_t)object, n); }
}
static void hk_suspend(uint64_t unit, uint64_t suspended) {
    if (!g_stat_follow_suspend) c4_follow_probe("suspend", &g_probe_suspend, NULL, 0, (uint32_t)unit);
    o_suspend(unit, suspended);
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int n = C4Followers(units, c4_units(units), (uint32_t)unit, f);
    for (int i = 0; i < n; i++) o_suspend(f[i], suspended);
    if (n) { InterlockedIncrement(&g_stat_follow_suspend); c4_follow_log((suspended & 0xff) ? "suspend" : "unsuspend", (uint32_t)unit, n); }
}
static void hk_exit_vehicle(uint64_t unit) {
    if (!g_stat_follow_exit) c4_follow_probe("exit_vehicle", &g_probe_exit, NULL, 0, (uint32_t)unit);
    uint32_t vehicle = c4_parent((uint32_t)unit);
    o_exit_vehicle(unit);
    if (vehicle == NO_HANDLE) return;
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int n = C4Followers(units, c4_units(units), (uint32_t)unit, f), done = 0;
    for (int i = 0; i < n; i++) if (c4_parent(f[i]) == vehicle) { o_exit_vehicle(f[i]); done++; }
    if (done) { InterlockedIncrement(&g_stat_follow_exit); c4_follow_log("exit_vehicle", (uint32_t)unit, done); }
}
/* a follower into a free seat of the same kind (vehicle_load_magic with a one-unit list) */
static void c4_board(uint32_t follower, uint32_t vehicle, const char *seat) {
    char kind[64];
    C4FollowerSeat(seat, kind, sizeof kind);
    int32_t list = FN(ListNewFn, RVA_LIST_NEW)();
    if (list == -1) return;
    FN(ListAddFn, RVA_LIST_ADD)((uint32_t)list & 0xffff, follower);
    o_load_magic(vehicle, kind, (uint32_t)list);
}
static uint64_t hk_load_magic(uint64_t vehicle, const char *seat, uint64_t list) {
    uint64_t r = o_load_magic(vehicle, seat, list);
    if (!g_stat_follow_board) c4_follow_probe("load_magic", &g_probe_magic, NULL, 0, (uint32_t)vehicle);
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int count = c4_units(units);
    if (count < 3 || !c4_list_has((uint32_t)list, units[0])) return r;
    int n = C4Followers(units, count, units[0], f), done = 0;
    for (int i = 0; i < n; i++) {
        if (c4_list_has((uint32_t)list, f[i]) || c4_parent(f[i]) == (uint32_t)vehicle) continue;
        c4_board(f[i], (uint32_t)vehicle, seat); done++;
    }
    if (done) { InterlockedIncrement(&g_stat_follow_board); c4_follow_log("vehicle_load_magic", units[0], done); }
    return r;
}
static void hk_enter_vehicle(uint64_t unit, uint64_t vehicle, const char *seat) {
    if (!g_stat_follow_board) c4_follow_probe("enter_vehicle", &g_probe_enter, NULL, 0, (uint32_t)unit);
    o_enter_vehicle(unit, vehicle, seat);
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int n = C4Followers(units, c4_units(units), (uint32_t)unit, f), done = 0;
    for (int i = 0; i < n; i++) if (c4_parent(f[i]) != (uint32_t)vehicle) { c4_board(f[i], (uint32_t)vehicle, seat); done++; }
    if (done) { InterlockedIncrement(&g_stat_follow_board); c4_follow_log("unit_enter_vehicle", (uint32_t)unit, done); }
}
/* Respawn loadout (0.7.3, C4RespawnProfile): the last profile with a weapon that the
   scripts handed out on this level. Written and read only inside the simulation (script
   native, spawn), so every PC holds the same value at the same tick. */
static int g_armed_profile = -1;
static int32_t g_armed_tick;
static LONG g_armed_gen = -1;
static volatile LONG g_stat_respawn_armed;
static const uint8_t *c4_profile(uint64_t index) {
    uint8_t *scen = AT(uint8_t *, RVA_SCENARIO);
    if (!scen) return NULL;
    int32_t count = *(int32_t *)(scen + 0x348);
    int16_t i = (int16_t)(uint16_t)index;
    if (i < 0 || i >= count || count > 256) return NULL;
    uint8_t *base = c4_tag_address(*(int32_t *)(scen + 0x34c));
    return base ? base + (size_t)i * 0x68 : NULL;
}
static void hk_add_equipment(uint64_t unit, uint64_t profile, uint64_t reset) {
    o_add_equipment(unit, profile, reset);
    void *ret = __builtin_return_address(0);
    if (ret == (void *)(g_ce + RET_SPAWN_EQUIPMENT)) {
        /* a player (re)spawned with the level's spawn profile; a10's co-op one is empty */
        const uint8_t *p = c4_profile(profile);
        if (!p || !C4ProfileEmpty(p)) return;
        int give = C4RespawnProfile(g_armed_profile, g_armed_tick, g_armed_gen, g_map_gen, c4_game_tick());
        const uint8_t *g = give >= 0 ? c4_profile((uint64_t)give) : NULL;
        if (!g || C4ProfileEmpty(g)) return;
        o_add_equipment(unit, (uint64_t)give, 0);
        if (InterlockedIncrement(&g_stat_respawn_armed) <= 16)
            c4_event("{\"event\":\"respawn_armed\",\"unit\":\"0x%x\",\"profile\":%d,\"from\":%d,\"tick\":%d}",
                     (uint32_t)unit, give, (int)(int16_t)(uint16_t)profile, c4_game_tick());
        return;
    }
    if (ret == (void *)(g_ce + RET_ADD_EQUIPMENT)) {
        const uint8_t *p = c4_profile(profile);
        if (p && !C4ProfileEmpty(p)) {
            g_armed_profile = (int)(int16_t)(uint16_t)profile; g_armed_tick = c4_game_tick(); g_armed_gen = g_map_gen;
        }
    }
    if (ret != (void *)(g_ce + RET_ADD_EQUIPMENT)) {
        c4_follow_probe("add_equipment", &g_probe_equip, ret, (uintptr_t)(g_ce + RET_ADD_EQUIPMENT), (uint32_t)unit);
        return;
    }
    if (!g_stat_follow_equip) c4_follow_probe("add_equipment_native", &g_probe_equip_hit, ret, (uintptr_t)(g_ce + RET_ADD_EQUIPMENT), (uint32_t)unit);
    uint32_t units[C4_MAX_UNITS], f[C4_MAX_UNITS];
    int n = C4Followers(units, c4_units(units), (uint32_t)unit, f);
    for (int i = 0; i < n; i++) o_add_equipment(f[i], profile, reset);
    if (n) { InterlockedIncrement(&g_stat_follow_equip); c4_follow_log("add_equipment", (uint32_t)unit, n); }
}
static void hk_damage_object(uint64_t effect, uint64_t object) {
    /* DH-03: decide whether this is player0 before the damage can kill/reindex it */
    uint32_t units[C4_MAX_UNITS];
    bool player0 = g_last_volume >= 0 && c4_units(units) >= 2 && units[0] == (uint32_t)object;
    int16_t volume = g_last_volume;
    o_damage(effect, object);
    if (player0) c4_lethal_on_test(volume, (uint32_t)object, C4_LETHAL_WAKE, (uint32_t)effect);
}
static uint64_t hk_volume_test_object(uint64_t volume, uint64_t object) {
    uint64_t r = o_volume_object(volume, object);
    void *ret = __builtin_return_address(0);
    if (ret != (void *)(g_ce + RET_VOLUME_TEST_OBJECT)) {
        c4_follow_probe("volume_test_object", &g_probe_volume, ret, (uintptr_t)(g_ce + RET_VOLUME_TEST_OBJECT), (uint32_t)object);
        return r;
    }
    if (!g_stat_lethal) c4_follow_probe("volume_test_object_native", &g_probe_volume_hit, ret, (uintptr_t)(g_ce + RET_VOLUME_TEST_OBJECT), (uint32_t)object);
    g_last_volume = (int16_t)volume;
    c4_lethal_on_test((int16_t)volume, (uint32_t)object, C4_LETHAL_TEST, 0);
    return r;
}
static uint64_t hk_volume_test_list(uint64_t volume, uint64_t list, uint64_t all) {
    uint64_t r = o_volume_list(volume, list, all);
    g_last_volume = (int16_t)volume;
    int32_t ref;
    uint32_t first = (uint32_t)list == NO_HANDLE ? NO_HANDLE : FN(ListFirstFn, RVA_LIST_FIRST)((uint32_t)list, &ref);
    if (first != NO_HANDLE && FN(ListNextFn, RVA_LIST_NEXT)(NULL, &ref) == NO_HANDLE)
        c4_lethal_on_test((int16_t)volume, first, C4_LETHAL_TEST, 0);
    (void)all; /* 0.5.2: all-player tests keep their stock result (R3-11: the 0.5.0 gather also
                  fired inside (not ...) tests and AI wave logic, teleporting the party) */
    return r;
}

/* A message reaches the handler as a 16-byte wrapper {payload, object}. The engine
   reads the payload through the object's vtable with RCX = object and RDX = wrapper
   (handler 0x5550A/0x55678/0x55811: mov rdx,[rsp+0xd0]; mov rcx,[rdx+8]; mov rax,[rcx];
   call [rax+0x38]; the session pump 0x1CF391.. does the same through [rax+0x30]), and
   the stock getter 0x577B0 in both slots is `mov rax,[rdx]; ret`: it returns the
   wrapper's first field and never looks at RCX. 0.1.0-0.5.2 called get(obj) with
   whatever RDX held: in the first live test it held 0 and the host crashed at 0x577B0. */
typedef void *(*PayloadGetFn)(void *obj, void *wrapper);
static void *fake_get(void *self, void *wrapper) { (void)self; return *(void **)wrapper; }
static void *g_fake_vt[8];
static void *g_fake_obj[1];
static uint8_t g_fake_wrap[16];
/* the wrapper the stock handler gets for the synthetic host packet */
static void c4_init_fake_wrap(void) {
    g_fake_vt[6] = (void *)fake_get; g_fake_vt[7] = (void *)fake_get;
    g_fake_obj[0] = g_fake_vt;
    *(void **)g_fake_wrap = g_synth;
    *(void **)(g_fake_wrap + 8) = g_fake_obj;
}

static uint8_t *payload_of(void *wrapper) {
    if (!wrapper) return NULL;
    void **obj = *(void ***)((uint8_t *)wrapper + 8);
    if (!obj) return NULL;
    return (uint8_t *)((PayloadGetFn)((void **)*obj)[7])(obj, wrapper);
}

#if C4_K11_TRANSPORT
#include "ce_coop4_transport.inc"
#endif

static void build_synth_locked(uint8_t *p, uint8_t *self) {
    ULONGLONG now = GetTickCount64();
    drop_check_locked(p, now);
    C4Ack acks[C4_MAX_PLAYERS]; int n = 0;
    int32_t received = INT32_MAX; uint8_t flag_a = 0; bool all_ready = true;
    char ready_list[16]; int rl = 0;
    for (int k = 1; k < players(); k++) {
        if (channel_of(p, k) < 0) continue;
        C4Client *c = &g_cl[k];
        if (c->dead) continue; /* dropped: no longer holds back acks, ready or throttle */
        acks[n].valid = c->valid; acks[n].last = -1; acks[n].mask = 0;
        int32_t r = 0;
        bool ready = false;
        if (c->valid) {
            memcpy(&acks[n].last, c->pkt + C4_PKT_LAST_TICK, 4);
            memcpy(&acks[n].mask, c->pkt + C4_PKT_ACK_MASK, 8);
            memcpy(&r, c->pkt + C4_PKT_RECEIVED, 4);
            flag_a |= c->pkt[C4_PKT_FLAG_A];
            ready = c->pkt[C4_PKT_FLAG_B] && c->last_ms >= g_ready_block_until;
        }
        if (!ready) all_ready = false;
        if (rl < 12) { ready_list[rl++] = (char)('0' + k); ready_list[rl++] = ready ? '+' : '-'; }
        if (r < received) received = r;
        n++;
    }
    ready_list[rl] = 0;
    if (g_cl[1].valid && !g_cl[1].dead) memcpy(g_synth, g_cl[1].pkt, C4_INPUT_BYTES);
    else memset(g_synth, 0, C4_INPUT_BYTES); /* dropped player 1: no input */
    int32_t last; uint64_t mask;
    C4CombineAcks(acks, n, &last, &mask);
    int32_t seq = *(int32_t *)(self + 0x60) + 1; /* stock handler accepts only newer */
    if (received == INT32_MAX) received = 0;
    memcpy(g_synth + C4_PKT_SEQ, &seq, 4);
    memcpy(g_synth + C4_PKT_RECEIVED, &received, 4);
    g_synth[C4_PKT_FLAG_A] = flag_a ? 1 : 0;
    /* stock host leaves the loading screen when this is 1: require EVERY live client */
    bool ready_now = n > 0 && all_ready;
    g_synth[C4_PKT_FLAG_B] = ready_now ? 1 : 0;
    if (ready_now != g_synth_ready_prev) {
        g_synth_ready_prev = ready_now;
        if (ready_now && g_loading) { /* load finished: silence clocks start now */
            g_loading = false;
            for (int k = 1; k < C4_MAX_PLAYERS; k++) if (g_cl[k].valid && !g_cl[k].dead) g_cl[k].last_ms = now;
        }
        c4_event("{\"event\":\"clients_ready\",\"all\":%s,\"clients\":\"%s\"}", ready_now ? "true" : "false", ready_list);
    }
    memcpy(g_synth + C4_PKT_LAST_TICK, &last, 4);
    memcpy(g_synth + C4_PKT_ACK_MASK, &mask, 8);
}

static void hk_handler(void *self, int32_t src, int32_t msg, int32_t r9, void *wrap, void *a6, void *a7, uint64_t a8) {
    uint8_t *p = g_active ? peer_session() : NULL;
    if (!p) { o_handler(self, src, msg, r9, wrap, a6, a7, a8); return; }
#if C4_K11_TRANSPORT
    if (msg == AT(int32_t, RVA_MSG_TICK) && !c4_k11_admit(wrap)) return;
#endif
    int me = local_logical(p);
    if (msg == AT(int32_t, RVA_MSG_INPUT) && me == 0 && src >= 1 && src < C4_MAX_PLAYERS) {
        uint8_t *pl = payload_of(wrap);
        if (!pl) { o_handler(self, src, msg, r9, wrap, a6, a7, a8); return; }
        AcquireSRWLockExclusive(&g_lock);
        sync_session_locked();
        C4Client *c = &g_cl[src];
        int32_t seq; memcpy(&seq, pl + C4_PKT_SEQ, 4);
        if (C4SeqIsNewer(c->valid, c->seq, seq)) {
#if C4_K11_TRANSPORT
            c4_k11_feed(src, seq, pl[0x3a]);
#endif
            if (!c->valid) c4_event("{\"event\":\"client_first_input\",\"logical\":%d,\"seq\":%d}", src, seq);
            c->valid = true; c->seq = seq; c->last_ms = GetTickCount64();
            memcpy(c->pkt, pl, C4_INPUT_BYTES);
#if C4_K11_TRANSPORT
            c->pkt[0x3a] = 0; /* capability sidecar never enters stock input state */
#endif
            C4WireToGame(pl, c->game);
            InterlockedIncrement(&g_stat_in[src]);
        }
        build_synth_locked(p, (uint8_t *)self);
        ReleaseSRWLockExclusive(&g_lock);
        o_handler(self, src, msg, r9, g_fake_wrap, a6, a7, a8);
        return;
    }
    if (msg == AT(int32_t, RVA_MSG_META) && src >= 0 && src < C4_MAX_PLAYERS && src != me) {
        uint8_t *pl = payload_of(wrap);
        if (pl) {
            AcquireSRWLockExclusive(&g_lock);
            memcpy(g_meta[src], pl, 15); g_meta_pending[src] = true;
            ReleaseSRWLockExclusive(&g_lock);
        }
        return; /* replaces the stock single-slot metadata path */
    }
    o_handler(self, src, msg, r9, wrap, a6, a7, a8);
}

static uint64_t hk_hostsend(void) {
    uint8_t *p = g_active ? peer_session() : NULL;
    if (!p || local_logical(p) != 0 || players() <= 2 || AT(uint8_t, RVA_SENT_FLAG)) return o_hostsend();
    static int32_t saved[4096];
    int32_t n = AT(int32_t, RVA_OUTQ_COUNT);
    uint8_t *recs = AT(uint8_t *, RVA_OUTQ_PTR);
    if (n < 0 || !recs) n = 0;
    if (n > 4096) n = 4096;
    for (int32_t i = 0; i < n; i++) saved[i] = *(int32_t *)(recs + (int64_t)i * REC_STRIDE + REC_SENT_MS);
    int32_t dest = AT(int32_t, RVA_DEST);
    uint64_t result = 0; bool sent = false;
    for (int k = 1; k < players(); k++) {
        if (channel_of(p, k) < 0 || g_cl[k].dead || !logical_connected(p, k)) continue;
        if (sent) for (int32_t i = 0; i < n; i++) *(int32_t *)(recs + (int64_t)i * REC_STRIDE + REC_SENT_MS) = saved[i];
        AT(uint8_t, RVA_SENT_FLAG) = 0;
        AT(int32_t, RVA_DEST) = k; /* stock sender targets 1 << dest and checks that channel */
        result |= o_hostsend();
        sent = true;
    }
    AT(int32_t, RVA_DEST) = dest;
    if (!sent) return o_hostsend();
    InterlockedIncrement(&g_stat_sends);
    return result;
}

static void hk_record(uint8_t *actions) {
    c4_menu_reapply("record", actions); /* before the wire copy and the ext ring */
    uint8_t *p = g_active ? peer_session() : NULL;
    int32_t tick = AT(int32_t, RVA_NEXT_TICK); /* number the stock recorder assigns next */
    bool host = p && local_logical(p) == 0 && logical_connected(p, AT(int32_t, RVA_DEST));
    if (host) {
        uint8_t ext[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES];
        for (int k = 2; k < C4_MAX_PLAYERS; k++) C4GameToWire(actions + k * C4_ACTION_BYTES, ext[k - 2]);
        AcquireSRWLockExclusive(&g_lock);
        C4RingPut(g_host_ring, tick, ext);
        ReleaseSRWLockExclusive(&g_lock);
    }
#if C4_K11_TRANSPORT
    /* 0x571E0 sends immediately, so capture the EMPTY block's tick tag before it
       runs. COMMAND is disabled: post-consumption refusal cannot undo a world
       change already applied on another PC. */
    bool bound = host && c4_k11_host_pre(tick);
    o_record(actions);
    if (p) {
        int me = local_logical(p);
        if (me == 0) { if (host) c4_k11_tick_post(true, tick, bound); }
        else if (me > 0) c4_k11_tick_post(false, 0, false);
    }
#else
    o_record(actions);
#endif
}

/* Desync canary (online co-op has no state checksum of its own): at the start of
   every tick's input stage, every PC holds the same (tick, global RNG) pair if the
   simulations agree. Logged every C4_CANARY_TICKS; tools/Compare-CeCoop4Canary.py
   lines the PCs' logs up and reports the first tick that differs. */
static volatile LONG g_canary_logged;
/* 0.5.1 (desync hunt reports/ce-desync-hunt-2026-11-07): every canary also carries
   - map: the scenario's script-node count (same on every PC for the same map),
     gen: this process's level-load counter (the comparator splits logs there),
     epoch: checkpoint reverts/restarts seen since that load (the game tick going
     backwards, the same tick on every PC), seq: a per-process sample counter;
   - diff: effective difficulty word [[0x2D91330]+0x158] (DH-04: b40's hunters
     depend on it), players and a digest of every player's unit handle, position and
     velocity read straight from object memory (no engine calls, no pointers hashed).
   A revert also writes a sample at once, plus a revert_seen event with the restore
   selectors of 0xACD9C8 (DH-01: a PC whose local checkpoint is unusable resets
   the map while the others revert). */
#define RVA_GAME_GLOBALS 0x2d91330
#define RVA_OBJECT_POOL 0x2d9cdf8
#define RVA_HS_SYNTAX_POOL 0x1c421a0
static int32_t g_canary_last_tick = -1, g_canary_epoch;
static LONG g_canary_gen = -1, g_canary_seq;
static uint8_t *c4_object(uint32_t handle) {
    uint8_t *hdr = AT(uint8_t *, RVA_OBJECT_HEADERS), *pool = AT(uint8_t *, RVA_OBJECT_POOL);
    if (!hdr || !pool || handle == 0xffffffffu) return NULL;
    uint32_t i = handle & 0xffff;
    if ((int32_t)i >= *(int16_t *)(hdr + 0x2e)) return NULL;
    uint8_t *e = hdr + *(int32_t *)(hdr + 0x34) + (size_t)i * 0xc;
    int32_t off = *(int32_t *)(e + 8);
    if (*(uint16_t *)e != (uint16_t)(handle >> 16) || off == -1) return NULL;
    return pool + 0x34 + off;
}
static uint32_t c4_fnv(uint32_t h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
    return h;
}
static uint32_t c4_state_digest(int *players_out) {
    uint32_t units[C4_MAX_UNITS], h = 2166136261u;
    int n = C4PlayerUnits(AT(uint8_t *, RVA_PLAYER_DATA), units);
    for (int i = 0; i < n; i++) {
        h = c4_fnv(h, &units[i], 4);
        uint8_t *o = c4_object(units[i]);
        if (o) h = c4_fnv(h, o + 0x18, 24); /* position, velocity */
    }
    *players_out = n;
    return h;
}
static int c4_difficulty(void) {
    uint8_t *g = AT(uint8_t *, RVA_GAME_GLOBALS);
    return g ? *(int16_t *)(g + 0x158) : -1;
}
static int c4_map_id(void) {
    uint8_t *pool = AT(uint8_t *, RVA_HS_SYNTAX_POOL);
    return pool ? *(uint16_t *)(pool + 0x2e) : -1;
}
/* Read-only record trace for the Kit11 transport research. Nothing here changes the
   wire, the queues or the simulation.
   - every canary also carries next_rec (host: the number this tick's record is about
     to get; client: the next number it expects from the host), applyq_head (client:
     the record this tick is about to dequeue, -1 = empty queue), applied (records
     consumed since the queues were reset) and net (the network-path flag);
   - rec_code: every record that is not a plain tick record is logged once with its
     number and code (host: when first serialized, client: when first decoded). The
     engine writes barrier codes 1/5/7/9/0xA at map change, revert and map reset
     (0x56330), so a restore is identified by its own record number on every PC even
     when the game tick does not go backwards. */
#define C4_REC_CODE_LOG_MAX 2048
static C4K11CodeSlot g_rec_codes[C4_RING];
static SRWLOCK g_rec_lock = SRWLOCK_INIT;
static volatile LONG g_rec_code_logged, g_rec_code_conflicts;
static int32_t c4_applyq_head(void) {
    int32_t count = AT(int32_t, RVA_APPLYQ_COUNT);
    uint8_t *q = AT(uint8_t *, RVA_APPLYQ_PTR);
    return (count > 0 && q) ? *(int32_t *)(q + REC_TICK) : -1;
}
static void c4_rec_trace(const char *role, const uint8_t *rec) {
    int32_t code = *(const int32_t *)(rec + REC_CODE), number = *(const int32_t *)(rec + REC_TICK);
    static void *session_seen;
    void *session = AT(void *, RVA_SESSION_PTR);
    AcquireSRWLockExclusive(&g_rec_lock);
    if (session != session_seen) { session_seen = session; memset(g_rec_codes, 0, sizeof g_rec_codes); } /* new session: new stream */
    int seen = C4K11CodeNote(g_rec_codes, number, code);
    ReleaseSRWLockExclusive(&g_rec_lock);
    if (seen > 0 || (seen == 0 && code == 0)) return; /* resend, or a plain tick record */
    if (seen < 0) InterlockedIncrement(&g_rec_code_conflicts);
    if (InterlockedIncrement(&g_rec_code_logged) > C4_REC_CODE_LOG_MAX) return;
    static const char *const kinds[] = {"tick", "barrier", "event", "ignored", "tick_block", "unknown"};
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    c4_event("{\"event\":\"rec_code\",\"role\":\"%s\",\"rec\":%d,\"code\":%d,\"kind\":\"%s\",\"conflict\":%s,"
             "\"tick\":%d,\"next_rec\":%d,\"applied\":%d,\"gen\":%ld}",
             role, number, code, kinds[C4K11CodeKind(code)], seen < 0 ? "true" : "false",
             gt ? *(int32_t *)(gt + 0xc) : -1, AT(int32_t, RVA_NEXT_TICK), AT(int32_t, RVA_APPLIED), g_map_gen);
}
static void c4_canary(void) {
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    if (!gt) return;
    int32_t tick = *(int32_t *)(gt + 0xc);
    bool now = false;
    if (g_canary_gen != g_map_gen) { g_canary_gen = g_map_gen; g_canary_epoch = 0; g_last_volume = -1; }
    else if (tick < g_canary_last_tick) {
        g_canary_epoch++; g_last_volume = -1; now = true;
        c4_event("{\"event\":\"revert_seen\",\"gen\":%ld,\"epoch\":%d,\"from_tick\":%d,\"to_tick\":%d,\"selectors\":[%u,%u,%d],"
                 "\"map_reset\":%u,\"revert_flag\":%u,\"diff\":%d}",
                 g_canary_gen, g_canary_epoch, g_canary_last_tick, tick, AT(uint8_t, 0x2b259d1), AT(uint8_t, 0x1c34ed7),
                 AT(int32_t, 0x2e9fe14), AT(uint8_t, 0x2b23700), AT(uint8_t, 0x2b23702), c4_difficulty());
    }
    g_canary_last_tick = tick;
    if (tick <= 0 || (!now && tick % C4_CANARY_TICKS)) return;
    int players = 0;
    uint32_t state = c4_state_digest(&players);
    InterlockedIncrement(&g_canary_logged);
    c4_event("{\"event\":\"canary\",\"map\":%d,\"gen\":%ld,\"epoch\":%d,\"seq\":%ld,\"tick\":%d,\"rng\":%lu,\"diff\":%d,\"players\":%d,\"state\":\"%08x\","
             "\"next_rec\":%d,\"applyq_head\":%d,\"applied\":%d,\"net\":%u}",
             c4_map_id(), g_canary_gen, g_canary_epoch, ++g_canary_seq, tick, (unsigned long)AT(uint32_t, RVA_GLOBAL_RNG),
             c4_difficulty(), players, state,
             AT(int32_t, RVA_NEXT_TICK), c4_applyq_head(), AT(int32_t, RVA_APPLIED), AT(uint8_t, RVA_NET_PATH));
}

/* Level-edge trace (0.6.1; bug 2 of the 2026-11-17 trace). On both VMs one extra world
   input call was observed at game time 53805 after the a30 load latch had flipped.
   The first a50 canary shows one extra record consumed; record 53839 is the likely
   candidate, but neither its consumer nor its world is proved by the old logs.
   Both VMs later stopped at barrier 54688. So around every level load (and every tick-counter reset)
   the input stage logs: the last tick before it (tick, record, map) and the next few
   ticks after it, each with the record it dequeued, the consumed-record counter, the
   apply queue's first records and the load-latch / ready bytes. Read-only, game thread,
   bounded per process; no record is ever skipped or dropped here. */
#define C4_EDGE_AFTER 6
#define C4_EDGE_LOG_MAX 240
static LONG g_edge_gen = -1;
static int32_t g_edge_tick = -1, g_edge_rec = -1;
static int g_edge_map = -1, g_edge_after;
static bool g_edge_had;
static volatile LONG g_edge_logged;
static unsigned g_edge_dequeues;
static bool g_inside_inject;
static void c4_edge_line(const char *phase, LONG gen, int map, int32_t tick, bool had, int32_t rec) {
    if (g_edge_logged >= C4_EDGE_LOG_MAX) return;
    InterlockedIncrement(&g_edge_logged);
    char queue[160]; size_t len = 0;
    queue[0] = 0;
    int32_t count = AT(int32_t, RVA_APPLYQ_COUNT);
    uint8_t *q = AT(uint8_t *, RVA_APPLYQ_PTR);
    for (int32_t i = 0; q && i < count && i < 6 && len + 28 < sizeof queue; i++) {
        if (!c4_span_readable(q + (size_t)i * REC_STRIDE, REC_STRIDE)) break;
        len += (size_t)snprintf(queue + len, sizeof queue - len, "%s[%d,%d]", i ? "," : "",
                                *(int32_t *)(q + (size_t)i * REC_STRIDE + REC_TICK), *(int32_t *)(q + (size_t)i * REC_STRIDE + REC_CODE));
    }
    c4_event("{\"event\":\"level_edge\",\"phase\":\"%s\",\"gen\":%ld,\"map\":%d,\"tick\":%d,\"had\":%d,\"rec\":%d,"
             "\"applied\":%d,\"next_rec\":%d,\"applyq\":%d,\"queue\":[%s],\"latch\":%u,\"ready\":%u,\"role\":%d}",
             phase, gen, map, tick, had, rec, AT(int32_t, RVA_APPLIED), AT(int32_t, RVA_NEXT_TICK), count, queue,
             AT(uint8_t, RVA_LOAD_LATCH), AT(uint8_t, RVA_READY), AT(int32_t, RVA_ROLE));
}
static void c4_edge_load(void) {
    g_edge_dequeues = 12;
    if (g_edge_gen >= 0)
        c4_edge_line("unload_last_input", g_edge_gen, g_edge_map, g_edge_tick, g_edge_had, g_edge_rec);
    uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
    int32_t tick = gt && c4_span_readable(gt, 0x10) ? *(int32_t *)(gt + 0xc) : -1;
    c4_edge_line("load_latch", g_map_gen, c4_map_id(), tick, false, -1);
}
/* tick = game time when this tick's input stage began; had/rec = the record it dequeued */
static void c4_edge_trace(int32_t tick, bool had, int32_t rec) {
    LONG gen = g_map_gen;
    int map = c4_map_id();
    if (gen != g_edge_gen) {
        if (g_edge_gen >= 0) c4_edge_line("last_before_load", g_edge_gen, g_edge_map, g_edge_tick, g_edge_had, g_edge_rec);
        g_edge_gen = gen; g_edge_after = C4_EDGE_AFTER;
    } else if (tick < g_edge_tick || map != g_edge_map) {
        /* the world restarted or was replaced after the latch (or without one): a
           revert, a map reset, or a tick counter that was reset late */
        c4_edge_line("last_before_reset", gen, g_edge_map, g_edge_tick, g_edge_had, g_edge_rec);
        if (g_edge_after < 3) g_edge_after = 3;
    }
    if (g_edge_after > 0) { g_edge_after--; c4_edge_line("after", gen, map, tick, had, rec); }
    g_edge_tick = tick; g_edge_map = map; g_edge_had = had; g_edge_rec = rec;
}

static void hk_inject(uint8_t *actions, uint32_t *mask) {
    g_last_volume = -1; /* DH-03: a WAKE damage pairs only with a volume test of the same tick */
    bool session = g_active && AT(void *, RVA_SESSION_PTR);
    int32_t tick_before = -1;
    if (session) {
        uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
        if (gt) tick_before = *(int32_t *)(gt + 0xc);
        c4_canary();
    }
    g_inside_inject = true;
    o_inject(actions, mask);
    g_inside_inject = false;
    c4_menu_reapply("inject", actions);
    bool had = g_have_deq; g_have_deq = false;
    if (session) c4_edge_trace(tick_before, had, had ? g_deq_tick : -1);
#if C4_K11_TRANSPORT
    g_tick_had = had; g_tick_rec = g_deq_tick; /* consumed by hk_record later in this tick */
#endif
    uint8_t *p = g_active ? peer_session() : NULL;
    int n = players();
    if (!p || n <= 2) return;
    int me = local_logical(p);
    if (me == 0 && logical_connected(p, AT(int32_t, RVA_DEST))) {
        AcquireSRWLockExclusive(&g_lock);
        sync_session_locked();
        for (int k = 2; k < n; k++) {
            if (g_cl[k].valid && !g_cl[k].dead) memcpy(actions + k * C4_ACTION_BYTES, g_cl[k].game, C4_ACTION_BYTES);
            else memset(actions + k * C4_ACTION_BYTES, 0, C4_ACTION_BYTES);
            *mask |= 1u << k;
        }
        ReleaseSRWLockExclusive(&g_lock);
    } else if (me > 0 && had) {
        uint8_t ext[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES];
        AcquireSRWLockExclusive(&g_lock);
        sync_session_locked();
        bool ok = C4RingGet(g_client_ring, g_deq_tick, ext);
        bool first_miss = !ok && !g_ext_miss_logged;
        if (first_miss) g_ext_miss_logged = true;
        ReleaseSRWLockExclusive(&g_lock);
        InterlockedIncrement(ok ? &g_stat_ext_hit : &g_stat_ext_miss);
        /* A miss means this tick's players 2/3 input is unknown here: the host
           used real input, so this PC is now out of sync. Logged, not fixable. */
        if (first_miss) c4_event("{\"event\":\"ext_miss_first\",\"tick\":%d}", g_deq_tick);
        for (int k = 2; k < n; k++) { C4WireToGame(ext[k - 2], actions + k * C4_ACTION_BYTES); *mask |= 1u << k; }
    } else if (me > 0 && !had) {
        /* finding #15: a client tick with nothing dequeued lets local input drive player 0 */
        InterlockedIncrement(&g_stat_empty);
        if (!g_empty_logged) { g_empty_logged = true; c4_event("{\"event\":\"client_empty_tick\"}"); }
    }
}

static uint64_t hk_dequeue(void *out) {
    int32_t tick = INT32_MIN;
    int32_t count = AT(int32_t, RVA_APPLYQ_COUNT);
    uint8_t *q = AT(uint8_t *, RVA_APPLYQ_PTR);
    int32_t code = -1;
    if (count > 0 && q && c4_span_readable(q, REC_STRIDE)) {
        tick = *(int32_t *)(q + REC_TICK);
        code = *(int32_t *)(q + REC_CODE);
    }
    if (g_load_hold) {
        int32_t now = c4_game_tick();
        if (!g_active || !AT(void *, RVA_SESSION_PTR)) c4_load_hold_release("session_gone");
        else if (C4LoadHoldDequeue(true, AT(int32_t, RVA_ROLE), g_load_hold_tick, now)) {
            /* the old world must not consume the next level's records: leave them queued
               for the new world's tick 0 (the host ran no old-world tick after the latch) */
            if (count > 0 && g_load_hold_blocked++ < 4)
                c4_event("{\"event\":\"load_hold_blocked\",\"tick\":%d,\"rec\":%d,\"code\":%d,\"applyq\":%d,\"applied\":%d}",
                         now, tick == INT32_MIN ? -1 : tick, code, count, AT(int32_t, RVA_APPLIED));
            return 0;
        } else c4_load_hold_release(g_load_hold_tick <= 0 ? "no_old_world" : now < g_load_hold_tick ? "world_restarted" : "not_client");
    }
    uint64_t r = o_dequeue(out);
    if ((r & 0xff) && tick != INT32_MIN) { g_deq_tick = tick; g_have_deq = true; }
    if (g_active && (r & 0xff) && g_edge_dequeues && g_edge_logged < C4_EDGE_LOG_MAX) {
        g_edge_dequeues--; InterlockedIncrement(&g_edge_logged);
        uint8_t *gt = AT(uint8_t *, RVA_GAME_TIME);
        int32_t now = gt && c4_span_readable(gt, 0x10) ? *(int32_t *)(gt + 0xc) : -1;
        c4_event("{\"event\":\"level_dequeue\",\"gen\":%ld,\"map\":%d,\"tick\":%d,\"rec\":%d,\"code\":%d,"
                 "\"inside_inject\":%s,\"caller\":%llu,\"applied\":%d,\"applyq\":%d,\"applyq_head\":%d}",
                 g_map_gen, c4_map_id(), now, tick, code, g_inside_inject ? "true" : "false",
                 (unsigned long long)((uintptr_t)__builtin_return_address(0) - (uintptr_t)g_ce),
                 AT(int32_t, RVA_APPLIED), AT(int32_t, RVA_APPLYQ_COUNT), c4_applyq_head());
    }
    return r;
}

/* Wire format change: two more serialized actions after the stock record.
   Unconditional while the mod is active so every peer parses the same bits. */
static void hk_tick_ser(void *self, void *holder, void *bits) {
#if C4_K11_TRANSPORT
    uint8_t *source = holder ? *(uint8_t **)holder : NULL;
    uint8_t copy[REC_STRIDE], *wire = copy;
    bool block = false;
    if (g_active && source && *(int32_t *)(source + REC_CODE) == 0) {
        AcquireSRWLockExclusive(&g_lock);
        block = c4_k11_send_block(*(int32_t *)(source + REC_TICK));
        ReleaseSRWLockExclusive(&g_lock);
    }
    if (block) {
        memcpy(copy, source, sizeof copy);
        *(int32_t *)(copy + REC_CODE) = C4_K11_CODE_TICK_BLOCK;
        o_tick_ser(self, &wire, bits); /* never mutate an engine-owned record */
    } else
#endif
    o_tick_ser(self, holder, bits);
    if (!g_active) return;
    uint8_t ext[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES];
    memset(ext, 0, sizeof ext);
    uint8_t *rec = holder ? *(uint8_t **)holder : NULL;
    if (rec) c4_rec_trace("ser", rec); /* read-only */
    if (rec && *(int32_t *)(rec + REC_CODE) == 0) {
        AcquireSRWLockShared(&g_lock);
        C4RingGet(g_host_ring, *(int32_t *)(rec + REC_TICK), ext);
        ReleaseSRWLockShared(&g_lock);
    }
    ActIoFn write_action = (ActIoFn)(void *)(g_ce + RVA_ACT_SER);
    for (int k = 0; k < C4_MAX_PLAYERS - 2; k++) write_action(ext[k], bits);
#if C4_K11_TRANSPORT
    if (block) {
        uint8_t bytes[C4_K11_BLOCK_BYTES];
        AcquireSRWLockExclusive(&g_lock);
        c4_k11_block(*(int32_t *)(source + REC_TICK), bytes); /* tick tag, command or explicit LOST */
        ReleaseSRWLockExclusive(&g_lock);
        ((C4BitWriteFn)(void *)(g_ce + 0x1503e0))(bits, bytes, C4_K11_BLOCK_BITS);
    }
#endif
}
static void hk_tick_des(void *self, void *bits, void *holder) {
    o_tick_des(self, bits, holder);
    if (!g_active) return;
    uint8_t ext[C4_MAX_PLAYERS - 2][C4_ACTION_BYTES];
    memset(ext, 0, sizeof ext);
    ActIoFn read_action = (ActIoFn)(void *)(g_ce + RVA_ACT_DES);
    for (int k = 0; k < C4_MAX_PLAYERS - 2; k++) read_action(ext[k], bits);
    uint8_t *rec = holder ? *(uint8_t **)holder : NULL;
    if (!rec) return;
#if C4_K11_TRANSPORT
    c4_k11_read_block(rec, bits);
    if (*(int32_t *)(rec + REC_CODE) == C4_K11_CODE_TICK_BLOCK) return;
#endif
    AcquireSRWLockExclusive(&g_lock);
    sync_session_locked();
    C4RingPut(g_client_ring, *(int32_t *)(rec + REC_TICK), ext);
    ReleaseSRWLockExclusive(&g_lock);
    c4_rec_trace("des", rec); /* read-only */
}

static void apply_metadata(int me) {
    uint8_t *base = AT(uint8_t *, RVA_PLAYER_DATA);
    if (!base) return;
    int16_t count = *(int16_t *)(base + 0x20);
    int32_t offset = *(int32_t *)(base + 0x34);
    AcquireSRWLockExclusive(&g_lock);
    for (int k = 0; k < C4_MAX_PLAYERS; k++) {
        if (!g_meta_pending[k] || k == me || k >= count) continue;
        uint8_t *datum = base + offset + (int64_t)k * 0xc20;
        if (*(int16_t *)datum == 0) continue; /* player not created yet */
        memcpy(datum + 0xae, g_meta[k], 15);
        g_meta_pending[k] = false;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

/* 0.6.2 session-loss attribution. LoadLevelCoop/0x55C90 install two callbacks
   into the network session object (+8 = 0x55B40, which writes error 8 and quits).
   Only the MCC network layer calls it, so the wrapper logs who called (module +
   offset) and the member state at that moment, then runs the stock callback
   unchanged. */
typedef uint64_t (*SessCbFn)(void *, void *, void *, void *);
static void *g_cb_session;
static void c4_cb_log(const char *which, void *ret) {
    HMODULE m = NULL; wchar_t path[MAX_PATH] = L"?"; const wchar_t *base = path;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)ret, &m) && m) {
        GetModuleFileNameW(m, path, MAX_PATH);
        const wchar_t *slash = wcsrchr(path, L'\\'); if (slash) base = slash + 1;
    }
    uint8_t *p = peer_session();
    int c[4] = {-1, -1, -1, -1};
    if (p) for (int k = 0; k < 4; k++) c[k] = logical_connected(p, k);
    c4_event("{\"event\":\"session_callback\",\"which\":\"%s\",\"ms\":%llu,\"caller\":\"%S+0x%llx\",\"error\":%d,\"quit\":%d,"
             "\"connected\":[%d,%d,%d,%d],\"dead\":[%d,%d,%d],\"outq\":%d,\"next_tick\":%d}",
             which, (unsigned long long)GetTickCount64(), base, (unsigned long long)((uint8_t *)ret - (uint8_t *)m),
             AT(int32_t, RVA_ERROR), AT(uint8_t, RVA_QUIT), c[0], c[1], c[2], c[3], g_cl[1].dead, g_cl[2].dead, g_cl[3].dead,
             AT(int32_t, RVA_OUTQ_COUNT), AT(int32_t, RVA_NEXT_TICK));
}
static uint64_t c4_cb_lost(void *a, void *b, void *c, void *d) {
    c4_cb_log("lost_55b40", __builtin_return_address(0));
    return ((SessCbFn)(void *)(g_ce + 0x55b40))(a, b, c, d);
}
static void c4_wrap_session_callbacks(void) {
    uint8_t *s = AT(uint8_t *, RVA_SESSION_PTR);
    if (!s) return;
    void **cb = (void **)(s + 8);
    if (cb[0] != (void *)(g_ce + 0x55b40)) {
        if (s != g_cb_session && cb[0] != (void *)c4_cb_lost) {
            g_cb_session = s;
            c4_event("{\"event\":\"session_callbacks_wrapped\",\"lost\":false}");
        }
        return;
    }
    cb[0] = (void *)c4_cb_lost; /* pointer-sized aligned store */
    g_cb_session = s;
    c4_event("{\"event\":\"session_callbacks_wrapped\",\"lost\":true}");
}

/* member connection changes, with time, so a drop can be lined up across PCs */
static int g_conn_prev = -1;
static void c4_conn_watch(uint8_t *p) {
    int bits = 0;
    for (int k = 0; k < C4_MAX_PLAYERS; k++) if (logical_connected(p, k)) bits |= 1 << k;
    if (bits == g_conn_prev) return;
    c4_event("{\"event\":\"members_connected\",\"ms\":%llu,\"bits\":%d,\"was\":%d,\"outq\":%d,\"next_tick\":%d}",
             (unsigned long long)GetTickCount64(), bits, g_conn_prev, AT(int32_t, RVA_OUTQ_COUNT), AT(int32_t, RVA_NEXT_TICK));
    g_conn_prev = bits;
}

static uint64_t hk_poll(void) {
    uint64_t r = o_poll();
    if (!g_active) return r;
    uint8_t *p = peer_session();
    if (!p) return r;
    c4_wrap_session_callbacks();
    c4_conn_watch(p);
    fix_role("poll");
    c4_auth_publish("poll", false); /* session-owning thread; rate-limited inside */
    int me = local_logical(p);
    apply_metadata(me);
    if (me == 0) {
        /* drop a departed client even when no other input packet arrives */
        AcquireSRWLockExclusive(&g_lock);
        sync_session_locked();
        drop_check_locked(p, GetTickCount64());
        ReleaseSRWLockExclusive(&g_lock);
        retarget_dest(p, "poll", -1);
    }
    static ULONGLONG next;
    ULONGLONG now = GetTickCount64();
    if (now >= next) {
        next = now + 10000;
        c4_event("{\"event\":\"stats\",\"logical\":%d,\"players\":%d,\"next_tick\":%d,\"outq\":%d,\"applyq\":%d,"
                 "\"in1\":%ld,\"in2\":%ld,\"in3\":%ld,\"ext_hit\":%ld,\"ext_miss\":%ld,\"multi_sends\":%ld,\"assign_deferred\":%ld,\"assign_partial\":%ld,\"ch\":[%d,%d,%d,%d],"
                 "\"dest\":%d,\"ready\":%d,\"dead\":[%d,%d,%d],\"dropped\":%ld,\"empty_ticks\":%ld,\"load_resets\":%ld}",
                 me, players(), AT(int32_t, RVA_NEXT_TICK), AT(int32_t, RVA_OUTQ_COUNT), AT(int32_t, RVA_APPLYQ_COUNT),
                 g_stat_in[1], g_stat_in[2], g_stat_in[3], g_stat_ext_hit, g_stat_ext_miss, g_stat_sends, g_stat_deferred, g_stat_partial,
                 logical_connected(p, 0), logical_connected(p, 1), logical_connected(p, 2), logical_connected(p, 3),
                 AT(int32_t, RVA_DEST), AT(uint8_t, RVA_READY), g_cl[1].dead, g_cl[2].dead, g_cl[3].dead, g_stat_dropped, g_stat_empty, g_stat_load_reset);
    }
    return r;
}

/* ---------------- session join: deferred slot assignment ----------------
   The host admits a member and immediately sends it the slot assignment: a list
   of (host channel index, logical slot) for every admitted member. The receiver
   translates host channel indices through a remap table that is filled by the
   host's asynchronous peer gossip (0x1CC460 -> channel[host].remap at +0xA0).
   If any entry is not known yet, the stock installer 0x1D33B0 rejects the whole
   assignment and the host never re-sends it, so slots 2/3 stay unmapped until
   the 20 s matchmaking timeout. Slot 1 never loses the race (its list holds
   only the host). Fix: keep the raw list, translate with bounds checks, defer
   instead of rejecting, retry on the session thread, and after a grace period
   install what resolves (host + self is all the co-op glue needs). */
typedef void (*AssignDesFn)(int64_t *, uint8_t *, uint64_t);
typedef void (*InstallFn)(uint8_t *, int32_t, int64_t *);
typedef void (*ChanUpdateFn)(uint8_t *, uint32_t);
typedef void (*BitCopyFn)(void *, int32_t, void *, int32_t, int32_t);
typedef void *(*ReallocFn)(void *, int64_t);
static AssignDesFn o_assign_des; static InstallFn o_install; static ChanUpdateFn o_chan_update;

#define C4_MAX_PAIRS 32
#define C4_DEFER_MS 4000
typedef struct {
    bool valid; int64_t *vec; uint8_t *session; int32_t sender; int32_t count;
    int32_t raw[C4_MAX_PAIRS][2]; int32_t local;
} C4RawAssign;
static C4RawAssign g_raw;                  /* last decoded assignment (session thread) */
typedef struct {
    bool active; uint8_t *session; int32_t master; int32_t count; int32_t local;
    int32_t raw[C4_MAX_PAIRS][2]; ULONGLONG since; unsigned retries;
} C4PendingAssign;
static C4PendingAssign g_pending;

static int32_t remap_channel(uint8_t *session, int32_t sender, int32_t host_index) {
    if (sender == *(int32_t *)(session + 0x30)) return host_index;
    int32_t channels = *(int32_t *)(session + 0x50);
    if (sender < 0 || sender >= channels || host_index < 0) return -1;
    uint8_t *ch = *(uint8_t **)(session + 0x48) + (int64_t)sender * CHANNEL_STRIDE;
    int32_t *table = *(int32_t **)(ch + 0xa0);
    int32_t size = *(int32_t *)(ch + 0xa8);
    if (!table || host_index >= size) return -1;
    int32_t mine = table[host_index];
    return (mine >= 0 && mine < channels) ? mine : -1;
}

static bool read32(uint8_t *bits, int32_t *out) {
    if (bits[0x18] || bits[0x1a]) return false;
    uint32_t capacity = *(uint32_t *)(bits + 0x10), pos = *(uint32_t *)(bits + 0x14);
    if (capacity * 8u < pos + 32u) { bits[0x1a] = 1; return false; }
    uint32_t v = 0;
    ((BitCopyFn)(void *)(g_ce + RVA_BITCOPY))(&v, 0, *(void **)(bits + 8), (int32_t)pos, 32);
    *(uint32_t *)(bits + 0x14) = pos + 32;
    if (bits[0x1c]) v = (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
    *out = (int32_t)v;
    return true;
}

/* Replacement for 0x1CC460: identical wire parsing, bounds-checked translation,
   raw host indices kept for the installer. */
static void hk_assign_des(int64_t *vec, uint8_t *bits, uint64_t unused) {
    (void)unused;
    if (!g_active) { o_assign_des(vec, bits, unused); return; }
    int32_t count = 0;
    read32(bits, &count);
    if (count < 0) count = 0;
    if (count > (int32_t)vec[1] && count > *(int32_t *)((uint8_t *)vec + 0xc)) {
        vec[0] = (int64_t)(uintptr_t)((ReallocFn)(void *)(g_ce + RVA_REALLOC))((void *)(uintptr_t)vec[0], (int64_t)count * 8);
        *(int32_t *)((uint8_t *)vec + 0xc) = count;
    }
    *(int32_t *)&vec[1] = count;
    int64_t *ctx = *(int64_t **)(g_ce + RVA_DES_CTX);
    uint8_t *session = ctx ? (uint8_t *)(uintptr_t)ctx[0] : NULL;
    int32_t sender = ctx ? (int32_t)ctx[1] : -1;
    g_raw.valid = true; g_raw.vec = vec; g_raw.session = session; g_raw.sender = sender;
    g_raw.count = count > C4_MAX_PAIRS ? C4_MAX_PAIRS : count;
    int32_t *pairs = (int32_t *)(uintptr_t)vec[0];
    for (int32_t i = 0; i < count; i++) {
        int32_t phys = -1, logical = -1;
        read32(bits, &phys); read32(bits, &logical);
        if (i < C4_MAX_PAIRS) { g_raw.raw[i][0] = phys; g_raw.raw[i][1] = logical; }
        pairs[i * 2] = session ? remap_channel(session, sender, phys) : -1;
        pairs[i * 2 + 1] = logical;
    }
    int32_t local = -1;
    read32(bits, &local);
    *(int32_t *)&vec[2] = local;
    g_raw.local = local;
    /* an assignment that is decoded but never reaches the installer is now visible */
    if (InterlockedIncrement(&g_mm_assign_decodes) <= 16)
        c4_event("{\"event\":\"assign_decoded\",\"members\":%d,\"local\":%d,\"sender\":%d,\"context\":%s,\"overflow\":%d}",
                 count, local, sender, session ? "true" : "false", bits[0x1a]);
}

static int translate_pending(int32_t out[C4_MAX_PAIRS][2], int *resolved) {
    int n = 0; *resolved = 0;
    for (int i = 0; i < g_pending.count; i++) {
        int32_t mine = remap_channel(g_pending.session, g_pending.master, g_pending.raw[i][0]);
        if (mine < 0) continue;
        out[n][0] = mine; out[n][1] = g_pending.raw[i][1]; n++;
    }
    *resolved = n;
    return g_pending.count - n; /* unresolved */
}

static void hk_install(uint8_t *session, int32_t master, int64_t *vec) {
    if (!g_active) { o_install(session, master, vec); return; }
    int32_t count = (int32_t)vec[1];
    if (!g_raw.valid || g_raw.vec != vec || g_raw.count != count || count > C4_MAX_PAIRS) {
        c4_event("{\"event\":\"assign_unparsed\",\"count\":%d}", count);
        o_install(session, master, vec);
        return;
    }
    memset(&g_pending, 0, sizeof g_pending);
    g_pending.session = session; g_pending.master = master; g_pending.count = count; g_pending.local = g_raw.local;
    memcpy(g_pending.raw, g_raw.raw, sizeof g_raw.raw);
    g_raw.valid = false;
    int32_t pairs[C4_MAX_PAIRS][2]; int resolved;
    int missing = translate_pending(pairs, &resolved);
    c4_event("{\"event\":\"assign_received\",\"local\":%d,\"master\":%d,\"members\":%d,\"unresolved\":%d,"
             "\"raw\":[[%d,%d],[%d,%d],[%d,%d]]}", g_pending.local, master, count, missing,
             g_pending.raw[0][0], g_pending.raw[0][1], g_pending.raw[1][0], g_pending.raw[1][1], g_pending.raw[2][0], g_pending.raw[2][1]);
    if (!missing) {
        memcpy((void *)(uintptr_t)vec[0], pairs, (size_t)count * 8);
        o_install(session, master, vec);
        return;
    }
    g_pending.active = true; g_pending.since = GetTickCount64();
    InterlockedIncrement(&g_stat_deferred);
    /* returning without calling the stock installer: no rejection, master stays -1 */
}

static void try_pending(uint8_t *session) {
    if (!g_pending.active || g_pending.session != session) return;
    if (*(int32_t *)(session + 0x34) >= 0) { g_pending.active = false; return; } /* mapped meanwhile */
    int32_t pairs[C4_MAX_PAIRS][2]; int resolved;
    int missing = translate_pending(pairs, &resolved);
    ULONGLONG waited = GetTickCount64() - g_pending.since;
    g_pending.retries++;
    if (missing && waited < C4_DEFER_MS) return;
    if (missing && resolved == 0) {
        if (waited < 3 * C4_DEFER_MS) return;
        c4_event("{\"event\":\"assign_abandoned\",\"members\":%d}", g_pending.count);
        g_pending.active = false; return;
    }
    struct { int32_t *ptr; int32_t count; int32_t cap; int32_t local; int32_t pad; } v = {&pairs[0][0], resolved, resolved, g_pending.local, 0};
    g_pending.active = false;
    if (missing) InterlockedIncrement(&g_stat_partial);
    c4_event("{\"event\":\"assign_installed\",\"local\":%d,\"members\":%d,\"installed\":%d,\"partial\":%s,\"waited_ms\":%llu,\"retries\":%u}",
             v.local, g_pending.count, resolved, missing ? "true" : "false", (unsigned long long)waited, g_pending.retries);
    o_install(session, g_pending.master, (int64_t *)&v);
}

/* Matchmaking-wait snapshot (0.5.3). In the first live test one client (VM1) waited the
   whole 45 s in 0x65F70 and no assignment reached the installer; nothing recorded why.
   The client leaves that loop when its session holds the whole party (0x664BC), which
   needs the host's slot assignment (HostJoinNetwork -> 0x1D33B0). The pump 0x1CF2F0
   delivers a channel's queued messages only once InitStreaming has arrived (flags
   bit 6) and only in sequence: it stops at the first message whose sequence is not
   [ch+0x98]+1. While some thread is inside 0x65F70, at most every 5 s (and 24 times
   per wait) this logs, for up to 8 channels:
     [flags, logical slot, last delivered sequence, queued, head type, head sequence,
      deferred count]
   plus the session's local/master channel and the type ids of InitStreaming,
   HostJoinNetwork and HostClientJoined. It runs on the pump's own thread just before
   the pump reads the same fields; every pointer is still checked with VirtualQuery
   and nothing is written to the engine. */
#define RVA_TYPE_INIT_STREAMING 0x2d603a4
#define RVA_TYPE_HOST_JOIN 0x2d603a0
#define RVA_TYPE_CLIENT_JOINED 0x2d603b4
#define C4_MM_WAIT_LOG_MS 5000
#define C4_MM_WAIT_LOG_MAX 24
#define C4_MM_WAIT_CHANNELS 8
static bool c4_span_readable(const void *ptr, size_t n) {
    size_t avail;
    return c4_readable(ptr, &avail) && avail >= n;
}
static int c4_mm_wait_channels(uint8_t *session, char *list, size_t cap) {
    size_t len = 0; list[0] = 0;
    if (!c4_span_readable(session, 0x58)) return -1;
    int32_t channels = *(int32_t *)(session + 0x50);
    uint8_t *table = *(uint8_t **)(session + 0x48);
    int shown = channels < 0 ? 0 : (channels > C4_MM_WAIT_CHANNELS ? C4_MM_WAIT_CHANNELS : channels);
    if (!shown || !c4_span_readable(table, (size_t)shown * CHANNEL_STRIDE)) return 0;
    for (int i = 0; i < shown && len + 96 < cap; i++) {
        uint8_t *ch = table + (size_t)i * CHANNEL_STRIDE;
        int32_t queued = *(int32_t *)(ch + 0xb8);
        uint8_t *head = *(uint8_t **)(ch + 0xb0);
        int type = -1, seq = -1;
        if (queued > 0 && c4_span_readable(head, 8)) { type = *(int32_t *)head; seq = *(uint16_t *)(head + 4); }
        len += (size_t)snprintf(list + len, cap - len, "%s[%u,%d,%u,%d,%d,%d,%d]", i ? "," : "", *(uint32_t *)ch,
                                *(int32_t *)(ch + 8), *(uint16_t *)(ch + 0x98), queued, type, seq, *(int32_t *)(ch + 0xd8));
    }
    return shown;
}
static void c4_mm_wait_log(uint8_t *session, uint32_t channel) {
    ULONGLONG now = GetTickCount64();
    if (now < g_mm_wait_next || g_mm_wait_logs >= C4_MM_WAIT_LOG_MAX || InterlockedExchange(&g_mm_wait_busy, 1)) return;
    g_mm_wait_next = now + C4_MM_WAIT_LOG_MS;
    InterlockedIncrement(&g_mm_wait_logs);
    char list[640]; /* with the fields below the line stays inside c4_event's 1022 bytes */
    int shown = c4_mm_wait_channels(session, list, sizeof list);
    if (shown < 0) c4_event("{\"event\":\"mm_wait\",\"ms\":%llu,\"session\":\"unreadable\"}", now);
    else c4_event("{\"event\":\"mm_wait\",\"ms\":%llu,\"waited_ms\":%llu,\"thread\":%lu,\"mm_thread\":%s,\"session\":\"%p\",\"channel\":%u,"
                  "\"local\":%d,\"master\":%d,\"channels\":%d,\"types\":[%d,%d,%d],\"updates\":%ld,\"decodes\":%ld,\"ch\":[%s]}",
                  now, (unsigned long long)(now - g_mm_since), GetCurrentThreadId(),
                  (DWORD)g_mm_thread == GetCurrentThreadId() ? "true" : "false", (void *)session, channel,
                  *(int32_t *)(session + 0x30), *(int32_t *)(session + 0x34), *(int32_t *)(session + 0x50),
                  AT(int32_t, RVA_TYPE_INIT_STREAMING), AT(int32_t, RVA_TYPE_HOST_JOIN), AT(int32_t, RVA_TYPE_CLIENT_JOINED),
                  g_mm_chan_updates, g_mm_assign_decodes, list);
    InterlockedExchange(&g_mm_wait_busy, 0);
}
static void hk_chan_update(uint8_t *session, uint32_t channel) {
    if (g_active && g_pending.active) try_pending(session);
    if (g_active && g_mm_thread) { InterlockedIncrement(&g_mm_chan_updates); c4_mm_wait_log(session, channel); }
    o_chan_update(session, channel);
}

/* ---------------- Kit11 authority/identity snapshot (0.6.0) ----------------
   Filled on the session-owning thread (the poll/load hooks), validated by the
   pure C4ValidateAuthSnapshot, published as an immutable copy for the overlay
   and the log. The render thread never chases the wrapper/session pointers:
   it reads this copy. Disagreement is rejected, never guessed. */
static SRWLOCK g_auth_lock = SRWLOCK_INIT;
static C4AuthSnapshot g_auth;
static bool g_auth_published;
static uint32_t g_auth_generation;          /* monotonic across publishes */
static uint32_t g_auth_last_digest_logged;  /* rate-bounded change logging */
static uint32_t g_auth_last_reasons;
static ULONGLONG g_auth_next, g_auth_refuse_next;

static void c4_auth_fill(C4AuthSnapshot *s) {
    memset(s, 0, sizeof *s);
    s->flavor_dev = C4_KIT11_DEV;
    s->protocol = C4_PROTOCOL_VERSION;
    s->map_gen = g_map_gen;
    s->loading = g_loading; /* the mod's own load view; the host clears it when every live client reported loaded */
    s->members = players();
    s->assign_pending = g_pending.active;
    s->ctx_seen = g_ctx_seen;
    s->ctx_host = g_ctx_host;
    s->ctx_client = g_ctx_client;
    s->wrapper_present = AT(uint8_t *, RVA_SESSION_PTR) != NULL;
    uint8_t *p = peer_session();
    s->session_present = p != NULL;
    s->role_byte = AT(int32_t, RVA_ROLE);
    s->is_host_flag = AT(uint8_t, RVA_IS_HOST) != 0;
    if (!p) return;
    s->local_channel = *(int32_t *)(p + 0x30);
    s->master_channel = *(int32_t *)(p + 0x34); /* the installer's master channel; must map to logical 0 */
    int32_t channels = *(int32_t *)(p + 0x50);
    uint8_t *table = *(uint8_t **)(p + 0x48);
    s->channel_count = channels;
    s->table_readable = channels >= 0 && channels <= C4_AUTH_MAX_CHANNELS &&
                        c4_span_readable(table, (size_t)channels * CHANNEL_STRIDE);
    if (!s->table_readable) channels = 0;
    s->local_logical = local_logical(p); /* -1 when unmapped */
    for (int i = 0; i < C4_MAX_PLAYERS; i++) {
        int32_t ch = i < s->members ? channel_of(p, i) : -1;
        s->member[i].channel = ch;
        if (ch >= 0 && ch < channels) {
            uint8_t *rec = table + (size_t)ch * CHANNEL_STRIDE;
            s->member[i].connected = (*(uint32_t *)rec >> 1) & 1u;
            s->member[i].inverse_ok = *(int32_t *)(rec + 8) == i;
        }
    }
}

static void c4_auth_publish(const char *where, bool force) {
    ULONGLONG now = GetTickCount64();
    if (!force && now < g_auth_next) return;
    g_auth_next = now + 250;
    C4AuthSnapshot s;
    c4_auth_fill(&s);
    s.digest = C4AuthDigest(&s);
    AcquireSRWLockExclusive(&g_auth_lock);
    bool had = g_auth_published;
    C4AuthSnapshot prev = g_auth; /* generation/digest contract against what is published now */
    if (!had || s.digest != prev.digest) s.generation = ++g_auth_generation; /* the authority world changed */
    else s.generation = prev.generation;
    uint32_t reasons = C4ValidateAuthSnapshot(&s, had ? &prev : NULL);
    s.host_authorized = reasons == 0 && s.local_logical == 0 && C4AuthHostAuthorized(&s);
    g_auth = s;
    g_auth_published = true;
    ReleaseSRWLockExclusive(&g_auth_lock);
    if (reasons == 0) {
        if (s.digest != g_auth_last_digest_logged) {
            g_auth_last_digest_logged = s.digest;
            c4_event("{\"event\":\"auth_snapshot\",\"where\":\"%s\",\"gen\":%u,\"local\":%d,\"members\":%d,"
                     "\"channels\":%d,\"master\":%d,\"connected\":[%d,%d,%d,%d],\"host\":%s}",
                     where, s.generation, s.local_logical, s.members, s.channel_count, s.master_channel,
                     s.member[0].connected, s.member[1].connected, s.member[2].connected, s.member[3].connected,
                     s.host_authorized ? "true" : "false");
        }
    } else if (reasons != g_auth_last_reasons || now >= g_auth_refuse_next) {
        g_auth_last_reasons = reasons;
        g_auth_refuse_next = now + 30000; /* bounded: the same refusal repeats at most every 30 s */
        const char *names[12];
        int n = C4AuthReasons(reasons, names, 12);
        char joined[160];
        size_t len = 0;
        joined[0] = 0;
        for (int i = 0; i < n && len + 20 < sizeof joined; i++)
            len += (size_t)snprintf(joined + len, sizeof joined - len, "%s%s", i ? "," : "", names[i]);
        c4_event("{\"event\":\"auth_refused\",\"where\":\"%s\",\"gen\":%u,\"local\":%d,\"reasons\":%u,\"names\":\"%s\"}",
                 where, s.generation, s.local_logical, reasons, joined);
    }
}

/* the overlay's only view of the engine: a copy of the published snapshot */
static bool c4_overlay_snapshot(C4AuthSnapshot *out) {
    AcquireSRWLockShared(&g_auth_lock);
    bool ok = g_auth_published;
    if (ok) *out = g_auth;
    ReleaseSRWLockShared(&g_auth_lock);
    return ok;
}
static void c4_overlay_event(const char *body) { c4_event("{%s}", body); }
#if C4_KIT11_DEV && !C4_K11_TRANSPORT
/* Dev flavor without the experimental transport: the menu shows every command
   disabled with the reason; nothing can be queued and no command code exists. */
static bool c4_dev_status(C4DevStatus *out) {
    memset(out, 0, sizeof *out);
    out->gate = C4_DEV_GATE_TRANSPORT;
    return true;
}
static int c4_dev_request(int opcode, uint32_t arg) { (void)opcode; (void)arg; return C4_DEV_GATE_TRANSPORT; }
#endif

/* ---------------- install ---------------- */
typedef struct { uintptr_t rva; void *detour; void **original; uint8_t prefix[16]; const char *name; } C4Hook;
static C4Hook g_hooks[] = {
    {RVA_COLLECT, (void *)hk_collect, (void **)&o_collect, {0x48,0x89,0x5c,0x24,0x08,0x56,0x57,0x41,0x56,0xb8,0x40,0xcc,0x00,0x00,0xe8,0x85}, "local_action_collect"},
#if C4_K11_TRANSPORT
    {0x57a10, (void *)hk_input_ser, (void **)&o_input_ser, {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x7c,0x24,0x18,0x55,0x48,0x8b,0xec,0x48,0x83}, "input_serialize"},
    {0x57a00, (void *)hk_input_des, (void **)&o_input_des, {0x49,0x8b,0x08,0xe9,0xc8,0xd5,0xff,0xff,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc}, "input_deserialize"},
#endif
    {RVA_LOADCOOP, (void *)hk_loadcoop, (void **)&o_loadcoop, {0x48,0x89,0x54,0x24,0x10,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}, "load_coop"},
    {RVA_HANDLER, (void *)hk_handler, (void **)&o_handler, {0x4c,0x8b,0xdc,0x55,0x48,0x81,0xec,0xa0,0x00,0x00,0x00,0x4c,0x8b,0x0d,0xb6,0x5f}, "handler"},
    {RVA_HOSTSEND, (void *)hk_hostsend, (void **)&o_hostsend, {0x40,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x40}, "host_send"},
    {RVA_RECORD, (void *)hk_record, (void **)&o_record, {0x40,0x53,0x48,0x81,0xec,0x90,0x00,0x00,0x00,0x48,0x8b,0x05,0x20,0x3b,0x0c,0x01}, "record"},
    {RVA_INJECT, (void *)hk_inject, (void **)&o_inject, {0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}, "inject"},
    {RVA_DEQUEUE, (void *)hk_dequeue, (void **)&o_dequeue, {0x40,0x53,0x48,0x81,0xec,0xa0,0x00,0x00,0x00,0x48,0x8b,0xd9,0xe8,0x8f,0xec,0xff}, "dequeue"},
    {RVA_TICK_SER, (void *)hk_tick_ser, (void **)&o_tick_ser, {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0x1a,0x49,0x8b,0xf8}, "tick_serialize"},
    {RVA_TICK_DES, (void *)hk_tick_des, (void **)&o_tick_des, {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x49,0x8b,0x18,0x48,0x8b,0xfa}, "tick_deserialize"},
    {RVA_POLL, (void *)hk_poll, (void **)&o_poll, {0x48,0x8b,0xc4,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xb0}, "poll"},
    {RVA_ASSIGN_DES, (void *)hk_assign_des, (void **)&o_assign_des, {0x4c,0x89,0x44,0x24,0x18,0x53,0x41,0x56,0x48,0x83,0xec,0x38,0x80,0x7a,0x18,0x00}, "assign_decode"},
    {RVA_INSTALL, (void *)hk_install, (void **)&o_install, {0x4c,0x89,0x44,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}, "assign_install"},
    {RVA_CHAN_UPDATE, (void *)hk_chan_update, (void **)&o_chan_update, {0x40,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec}, "channel_update"},
    {RVA_MM_START, (void *)hk_mm_start, (void **)&o_mm_start, {0x48,0x8b,0xc4,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xa8,0xc8}, "matchmake_start"},
    {RVA_PLAYERS_COUNT, (void *)hk_players_count, (void **)&o_players_count, {0x8b,0x81,0x28,0x01,0x00,0x00,0xc3,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc}, "players_count"},
    {RVA_LOAD_RESET, (void *)hk_load_reset, (void **)&o_load_reset, {0x48,0x83,0xec,0x28,0x8a,0x05,0x06,0x6d,0x34,0x02,0x84,0xc0,0x75,0x3a,0x48,0x8b}, "load_reset"},
    /* 0.5.0 campaign scripts */
    {RVA_TELEPORT_FLAG, (void *)hk_teleport_flag, (void **)&o_teleport_flag, {0x83,0xf9,0xff,0x0f,0x84,0x8a,0x02,0x00,0x00,0x48,0x8b,0xc4,0x48,0x89,0x58,0x18}, "script_teleport"},
    {RVA_SUSPEND, (void *)hk_suspend, (void **)&o_suspend, {0x83,0xf9,0xff,0x0f,0x84,0xd2,0x00,0x00,0x00,0x48,0x89,0x5c,0x24,0x08,0x48,0x89}, "script_suspend"},
    {RVA_EXIT_VEHICLE, (void *)hk_exit_vehicle, (void **)&o_exit_vehicle, {0x48,0x83,0xec,0x28,0x41,0x83,0xcb,0xff,0x41,0x3b,0xcb,0x74,0x60,0x0f,0xb7,0xd1}, "script_exit_vehicle"},
    {RVA_LOAD_MAGIC, (void *)hk_load_magic, (void **)&o_load_magic, {0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}, "script_load_magic"},
    {RVA_ENTER_VEHICLE, (void *)hk_enter_vehicle, (void **)&o_enter_vehicle, {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57}, "script_enter_vehicle"},
    {RVA_ADD_EQUIPMENT, (void *)hk_add_equipment, (void **)&o_add_equipment, {0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x68,0x10,0x48,0x89,0x70,0x18,0x48}, "script_add_equipment"},
    {RVA_DAMAGE_OBJECT, (void *)hk_damage_object, (void **)&o_damage, {0x48,0x89,0x5c,0x24,0x18,0x57,0x48,0x81,0xec,0xa0,0x00,0x00,0x00,0x48,0x8b,0x05}, "script_damage_object"},
    {RVA_VOLUME_TEST_LIST, (void *)hk_volume_test_list, (void **)&o_volume_list, {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x41,0x8a,0xd8,0x8b,0xc2,0x0f}, "script_volume_test_list"},
    {RVA_VOLUME_TEST_OBJECT, (void *)hk_volume_test_object, (void **)&o_volume_object, {0x48,0x83,0xec,0x28,0x32,0xc0,0x44,0x0f,0xb7,0xd1,0x83,0xfa,0xff,0x74,0x3d,0x0f}, "script_volume_test_object"},
};
static const uint8_t k_act_ser_prefix[16] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x7c,0x24,0x10,0x4c,0x89,0x44,0x24,0x18,0x55};
static const uint8_t k_bitcopy_prefix[16] = {0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x83,0xec,0x20,0x44};
static const uint8_t k_realloc_prefix[16] = {0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x81,0xec,0xc0,0x00,0x00,0x00,0x48,0x8b,0xfa};
static const uint8_t k_act_des_prefix[16] = {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x4c,0x89,0x44,0x24,0x18,0x57};
#if C4_K11_TRANSPORT && C4_KIT11_DEV
static const struct { uintptr_t rva; uint8_t prefix[16]; const char *name; } k_dev_calls[] = {
    {RVA_PLAYER_PLACE, {0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57}, "dev_player_place_bytes"},
    {RVA_GAME_SAVE, {0x48,0x8b,0x05,0x75,0xcb,0x3d,0x02,0x33,0xc9,0x38,0x48,0x0a,0x74,0x05,0x38,0x48}, "dev_game_save_bytes"},
    {RVA_GAME_REVERT, {0x83,0xc8,0xff,0xc6,0x05,0xee,0x00,0x06,0x02,0x00,0x66,0x89,0x05,0x01,0x01,0x06}, "dev_game_revert_bytes"},
    {RVA_INTERP_RESET, {0x83,0xf9,0xff,0x74,0x1f,0x80,0x3d,0x5a,0x8d,0xf7,0x01,0x00,0x74,0x16,0x48,0x8b}, "dev_interp_reset_bytes"},
};
#endif
/* Client input target: mov esi,ebp(=1); sub esi,edi(=own id)  ->  mov esi,ebp; xor esi,esi (host = 0). */
static const uint8_t k_dest_old[4] = {0x8b,0xf5,0x2b,0xf7}, k_dest_new[4] = {0x8b,0xf5,0x31,0xf6};
/* Metadata mask: 1 << (1 - own id)  ->  0xF with own bit cleared (mov edx,0xF; mov ecx,r12d; btr edx,ecx). */
static const uint8_t k_meta_old[14] = {0x41,0x8b,0xc7,0x41,0x2b,0xc4,0x41,0x8b,0xd7,0x0f,0xb6,0xc8,0xd3,0xe2};
static uint8_t k_meta_new[14] = {0xba,0x0f,0x00,0x00,0x00,0x44,0x89,0xe1,0x0f,0xb3,0xca,0x90,0x90,0x90}; /* mask = party bits (set with the party size) */
/* Log stub: spill args; ret  ->  jmp [rip+0] <c4_mp_log_thunk>; int3 int3 (filled at install). */
static const uint8_t k_stub_old[16] = {0x48,0x89,0x54,0x24,0x10,0x4c,0x89,0x44,0x24,0x18,0x4c,0x89,0x4c,0x24,0x20,0xc3};
static uint8_t k_stub_new[16];
/* Matchmaking wait: cmp eax,20000 -> cmp eax,45000 (the jbe after it keeps waiting). */
static const uint8_t k_mmwait_old[5] = {0x3d,0x20,0x4e,0x00,0x00};
static const uint8_t k_mmwait_new[5] = {0x3d, C4_MM_TIMEOUT_MS & 0xff, (C4_MM_TIMEOUT_MS >> 8) & 0xff, 0x00, 0x00};
/* External-launch state machine 0xB27184: cmp eax,90000 (overall) and cmp eax,60000 (per state),
   both on wall-clock ms; on expiry 0xB2664C sets error 4 and the quit flag. A 4-PC load
   (45 s matchmaking wait + slow VM map load) can run past them. Both become 300 s. */
static const uint8_t k_launch_all_old[5] = {0x3d, 0x90, 0x5f, 0x01, 0x00};
static const uint8_t k_launch_state_old[5] = {0x3d, 0x60, 0xea, 0x00, 0x00};
static const uint8_t k_launch_new[5] = {0x3d, C4_LAUNCH_TIMEOUT_MS & 0xff, (C4_LAUNCH_TIMEOUT_MS >> 8) & 0xff,
                                        (C4_LAUNCH_TIMEOUT_MS >> 16) & 0xff, 0x00};
/* Party size (0.5.0). The engine chain is exact-four: matchmaking starts only once the
   session holds 4 players (0x664BC cmp [wrapper+0x128],4; jge) and LoadLevelCoop stores
   co-op count 4 (0x67FD2 mov eax,4). The party size is not available before the start,
   so the players choose it (SET-PLAYERS-2/3/4.cmd -> %LOCALAPPDATA%\MccCoopResearch\CE\
   coop4-players.txt, every PC the same) and the mod writes it into both immediates in
   memory. 2 = stock two-player co-op, 3, or 4 (default). */
#define RVA_PARTY_MIN 0x664bc
#define RVA_PARTY_COUNT 0x67fd2
static const uint8_t k_party_min_old[7] = {0x83, 0xbf, 0x28, 0x01, 0x00, 0x00, 0x04};
static const uint8_t k_party_count_old[5] = {0xb8, 0x04, 0x00, 0x00, 0x00};
static uint8_t k_party_min_new[7] = {0x83, 0xbf, 0x28, 0x01, 0x00, 0x00, 0x04};
static uint8_t k_party_count_new[5] = {0xb8, 0x04, 0x00, 0x00, 0x00};
static int g_party_size = 4;
/* "2".."4" from the start of the text; anything else (or no file) is 4 */
static int c4_parse_party_size(const char *text, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char c = text[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || (unsigned char)c == 0xef || (unsigned char)c == 0xbb || (unsigned char)c == 0xbf) continue;
        return c >= '2' && c <= '4' && (i + 1 >= n || text[i + 1] < '0' || text[i + 1] > '9') ? c - '0' : 4;
    }
    return 4;
}
static void c4_set_party_size(int n) {
    g_party_size = n >= 2 && n <= 4 ? n : 4;
    k_party_min_new[6] = (uint8_t)g_party_size;
    k_party_count_new[1] = (uint8_t)g_party_size;
    k_meta_new[1] = (uint8_t)((1u << g_party_size) - 1u);
}
typedef struct { uintptr_t rva; const uint8_t *old_bytes; const uint8_t *new_bytes; size_t n; const char *name; } C4Patch;
static const C4Patch g_patches[] = {
    {RVA_PARTY_MIN, k_party_min_old, k_party_min_new, 7, "party_minimum_bytes"},
    {RVA_PARTY_COUNT, k_party_count_old, k_party_count_new, 5, "party_count_bytes"},
    {RVA_PATCH_DEST, k_dest_old, k_dest_new, 4, "client_target_bytes"},
    {RVA_PATCH_META, k_meta_old, k_meta_new, 14, "metadata_mask_bytes"},
    {RVA_LOG_STUB, k_stub_old, k_stub_new, 16, "log_stub_bytes"},
    {RVA_MM_TIMEOUT, k_mmwait_old, k_mmwait_new, 5, "matchmake_wait_bytes"},
    {RVA_LAUNCH_OVERALL, k_launch_all_old, k_launch_new, 5, "launch_overall_timeout_bytes"},
    {RVA_LAUNCH_STATE_WAIT, k_launch_state_old, k_launch_new, 5, "launch_state_timeout_bytes"},
};
#define C4_PATCH_COUNT (sizeof g_patches / sizeof g_patches[0])
static void build_stub_jump(void) {
    static const uint8_t head[6] = {0xff,0x25,0x00,0x00,0x00,0x00};
    uintptr_t target = (uintptr_t)(void *)c4_mp_log_thunk;
    memcpy(k_stub_new, head, 6); memcpy(k_stub_new + 6, &target, 8);
    k_stub_new[14] = 0xcc; k_stub_new[15] = 0xcc;
}

static bool write_code(uint8_t *at, const uint8_t *bytes, size_t n) {
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}
/* NULL when every hook and patch site holds the expected original bytes. */
static const char *c4_verify_image(uint8_t *base) {
    for (size_t i = 0; i < sizeof g_hooks / sizeof g_hooks[0]; i++)
        if (!H2PrefixMatches(base + g_hooks[i].rva, g_hooks[i].prefix, 16)) return g_hooks[i].name;
    if (!H2PrefixMatches(base + RVA_ACT_SER, k_act_ser_prefix, 16)) return "action_serializer_bytes";
    if (!H2PrefixMatches(base + RVA_ACT_DES, k_act_des_prefix, 16)) return "action_deserializer_bytes";
    if (!H2PrefixMatches(base + RVA_BITCOPY, k_bitcopy_prefix, 16)) return "bitcopy_bytes";
    if (!H2PrefixMatches(base + RVA_REALLOC, k_realloc_prefix, 16)) return "realloc_bytes";
#if C4_K11_TRANSPORT && C4_KIT11_DEV
    /* engine functions only the Dev commands call (not hooked): refuse the whole mod
       rather than call into bytes that are not the functions that were analysed */
    for (size_t i = 0; i < sizeof k_dev_calls / sizeof k_dev_calls[0]; i++)
        if (!H2PrefixMatches(base + k_dev_calls[i].rva, k_dev_calls[i].prefix, 16)) return k_dev_calls[i].name;
#endif
    for (size_t i = 0; i < C4_PATCH_COUNT; i++)
        if (!H2PrefixMatches(base + g_patches[i].rva, g_patches[i].old_bytes, g_patches[i].n)) return g_patches[i].name;
    return NULL;
}
/* Writes every patch, or none: on a failure the ones already written are undone. */
static bool apply_patches(uint8_t *base, bool install) {
    for (size_t i = 0; i < C4_PATCH_COUNT; i++) {
        const C4Patch *pt = &g_patches[i];
        if (write_code(base + pt->rva, install ? pt->new_bytes : pt->old_bytes, pt->n)) continue;
        while (install && i-- > 0) write_code(base + g_patches[i].rva, g_patches[i].old_bytes, g_patches[i].n);
        return false;
    }
    return true;
}

#ifndef C4_TEST
/* Engine-state watcher: works before, during and without a co-op session
   (Kit4's freeze happened before any session existed and left no trace). */
/* The 13 event bytes (+ BSP-pending word) that make 0xAC61BC skip every tick of a frame. */
static const uint32_t k_event_flags[] = {0x2b23a81, 0x2b23703, 0x2b23716, 0x2b23722, 0x2b23701, 0x2b23700,
                                         0x2b23702, 0x2b259e1, 0x2b23707, 0x2b2371c, 0x2b23719, 0x2b2371a};
static void c4_watch(void) {
    int32_t last_err = INT32_MIN; int last_quit = -1, last_ready = -1, last_count = -1, last_host = -1; void *last_sess = (void *)1;
    ULONGLONG next_beat = 0;
    int32_t g_stall_tick = -1, g_stall_applyq = 0; /* sim-stall detection (sim_stalled) */
    int g_stall_logged = 0;
    int32_t last_launch = INT32_MIN; ULONGLONG launch_since = GetTickCount64();
    uint32_t stuck_mask = 0; ULONGLONG event_since[16] = {0}; bool stuck_logged[16] = {0};
    int min_free_slots = INT32_MAX; bool low_slots_logged = false;
    ULONGLONG mm_idle_next = 0;
    while (!g_shutdown) {
        ULONGLONG t = GetTickCount64();
        /* matchmaking wait seen from outside the pump: if "updates" stays 0 the session
           pump (0x1CF2F0) is not running at all and no mm_wait line can appear */
        if (!g_mm_thread) mm_idle_next = 0;
        else if (!mm_idle_next) mm_idle_next = t + C4_MM_WAIT_LOG_MS;
        else if (t >= mm_idle_next) {
            mm_idle_next = t + C4_MM_WAIT_LOG_MS;
            c4_event("{\"event\":\"mm_wait_watch\",\"ms\":%llu,\"waited_ms\":%llu,\"updates\":%ld,\"decodes\":%ld,\"snapshots\":%ld,\"count\":%d,\"error\":%d}",
                     t, (unsigned long long)(t - g_mm_since), g_mm_chan_updates, g_mm_assign_decodes, g_mm_wait_logs,
                     AT(int16_t, RVA_COUNT), AT(int32_t, RVA_ERROR));
        }
        /* external-launch state machine (timeouts raised to 300 s; log every step) */
        int32_t launch = AT(int32_t, RVA_LAUNCH_STATE);
        if (launch != last_launch) {
            c4_event("{\"event\":\"launch_state\",\"ms\":%llu,\"state\":%d,\"previous\":%d,\"previous_ms\":%llu}",
                     t, launch, last_launch, (unsigned long long)(t - launch_since));
            last_launch = launch; launch_since = t;
        }
        /* zero-tick event flags held for 10 s: a PC frozen with a healthy network.
           Only inside a session: in the menus and the matchmaking wait no map runs, and
           every PC of the first live test logged indices 12 and 3 there. */
        unsigned nflags = sizeof k_event_flags / sizeof k_event_flags[0];
        bool in_session = AT(void *, RVA_SESSION_PTR) != NULL;
        for (unsigned i = 0; i <= nflags; i++) {
            bool on = in_session && (i < nflags ? AT(uint8_t, k_event_flags[i]) != 0 : AT(int16_t, 0x2b2371e) != -1);
            if (!on) { if (stuck_logged[i]) c4_event("{\"event\":\"event_flag_cleared\",\"index\":%u}", i); event_since[i] = 0; stuck_logged[i] = false; stuck_mask &= ~(1u << i); continue; }
            if (!event_since[i]) event_since[i] = t;
            if (!stuck_logged[i] && t - event_since[i] >= C4_EVENT_STUCK_MS) {
                stuck_logged[i] = true; stuck_mask |= 1u << i;
                c4_event("{\"event\":\"event_flag_stuck\",\"index\":%u,\"address\":\"0x%x\",\"held_ms\":%llu}",
                         i, i < nflags ? k_event_flags[i] : 0x2b2371e, (unsigned long long)(t - event_since[i]));
            }
        }
        /* object budget: 2048 headers / 2 MB; GC starts at <=102 free slots */
        uint8_t *hdr = AT(uint8_t *, RVA_OBJECT_HEADERS);
        if (hdr && AT(void *, RVA_SESSION_PTR)) {
            int free_slots = *(int16_t *)(hdr + 0x20) - *(int16_t *)(hdr + 0x30);
            if (free_slots < min_free_slots) min_free_slots = free_slots;
            if (free_slots <= 102 && !low_slots_logged) {
                uint8_t *garbage = AT(uint8_t *, RVA_GARBAGE);
                c4_event("{\"event\":\"object_slots_low\",\"free\":%d,\"garbage\":%d}", free_slots, garbage ? *(int16_t *)(garbage + 4) : -1);
                low_slots_logged = true;
            } else if (free_slots > 204) low_slots_logged = false;
        }
        int32_t err = AT(int32_t, RVA_ERROR);
        int quit = AT(uint8_t, RVA_QUIT), ready = AT(uint8_t, RVA_READY), count = AT(int16_t, RVA_COUNT), host = AT(uint8_t, RVA_IS_HOST) != 0;
        void *sess = AT(void *, RVA_SESSION_PTR);
        if (err != last_err || quit != last_quit || ready != last_ready || count != last_count || host != last_host || sess != last_sess) {
            c4_event("{\"event\":\"engine_state\",\"ms\":%llu,\"error\":%d,\"quit\":%d,\"ready\":%d,\"count\":%d,\"host\":%d,\"session\":%s,\"role\":%d}",
                     GetTickCount64(), err, quit, ready, count, host, sess ? "true" : "false", AT(int32_t, RVA_ROLE));
            last_err = err; last_quit = quit; last_ready = ready; last_count = count; last_host = host; last_sess = sess;
        }
        ULONGLONG now = GetTickCount64();
        if (now >= next_beat) {
            next_beat = now + 10000;
            /* 2026-11-17 a50: both VMs stopped at barrier 54688 after a one-record
               phase shift while decode continued. User searches found no oos*
               files on any PC; the OOS explanation for that run is ruled out.
               Keep the engine playback/verify mode bytes as a cheap diagnostic.
               0.6.1 (code review F2/F3): that path is entered only when
               ([gg+1] || [gg+2]) && [gg+0x13] (gg = [0x2D91330], 0xC85FA4..0xC85FB1), so the
               three mode bytes are reported; the gate byte is 0x2EACD49 (0xC85FE5
               `cmp byte [rip+0x2226d5e]`); the tick it compares is the game time already
               read here. Watcher thread: every pointer is span-checked before it is read,
               nothing is written, at most C4_STALL_LOG_MAX events per process. */
            uint8_t *gtw = AT(uint8_t *, RVA_GAME_TIME);
            int32_t tick_now = (gtw && c4_span_readable(gtw, 0x10)) ? *(int32_t *)(gtw + 0xc) : -1;
            int32_t applyq_now = AT(int32_t, RVA_APPLYQ_COUNT);
            if (AT(void *, RVA_SESSION_PTR) && tick_now >= 0 && tick_now == g_stall_tick &&
                applyq_now > g_stall_applyq + 60 && g_stall_logged < C4_STALL_LOG_MAX) {
                g_stall_logged++;
                uint8_t *gg = AT(uint8_t *, RVA_GAME_GLOBALS);
                int mode1 = -1, mode2 = -1, mode13 = -1;
                if (gg && c4_span_readable(gg, 0x14)) { mode1 = gg[1]; mode2 = gg[2]; mode13 = gg[0x13]; }
                uint8_t *aq = AT(uint8_t *, RVA_APPLYQ_PTR);
                int32_t head = (applyq_now > 0 && aq && c4_span_readable(aq, REC_STRIDE)) ? *(int32_t *)(aq + REC_TICK) : -1;
                int32_t head_code = head != -1 ? *(int32_t *)(aq + REC_CODE) : -1;
                c4_event("{\"event\":\"sim_stalled\",\"tick\":%d,\"applyq\":%d,\"applyq_head\":%d,\"applyq_head_code\":%d,"
                         "\"next_rec\":%d,\"applied\":%d,\"role\":%d,\"oos_mode\":[%d,%d,%d],"
                         "\"oos_latch\":%u,\"oos_gate\":%u,\"oos_dedup\":%d}",
                         tick_now, applyq_now, head, head_code, AT(int32_t, RVA_NEXT_TICK), AT(int32_t, RVA_APPLIED),
                         AT(int32_t, RVA_ROLE), mode1, mode2, mode13,
                         AT(uint8_t, 0x2c98499), AT(uint8_t, 0x2eacd49), AT(int32_t, 0x2c98494));
            }
            g_stall_tick = tick_now; g_stall_applyq = applyq_now;
            c4_event("{\"event\":\"heartbeat\",\"ms\":%llu,\"mp_log\":%ld,\"mp_log_dropped\":%ld,\"clamped\":%ld,\"load_resets\":%ld,\"dropped\":%ld,"
                     "\"launch_state\":%d,\"stuck_events\":%u,\"min_free_object_slots\":%d,\"canaries\":%ld,\"sim_ms\":%.2f,"
                     "\"follow\":[%ld,%ld,%ld,%ld,%ld],\"lethal\":%ld,\"lethal_revert\":%ld,\"lethal_rules\":%d}",
                     now, g_stat_mplog, g_stat_mplog_dropped, g_stat_clamped, g_stat_load_reset, g_stat_dropped,
                     last_launch, stuck_mask, min_free_slots == INT32_MAX ? -1 : min_free_slots, g_canary_logged,
                     (double)AT(float, RVA_PROFILER + 4), g_stat_follow_teleport, g_stat_follow_suspend, g_stat_follow_exit,
                     g_stat_follow_board, g_stat_follow_equip, g_stat_lethal, g_stat_revert, g_lethal_count);
            min_free_slots = INT32_MAX;
        }
        Sleep(100);
    }
}
#endif


#ifndef C4_TEST
static bool module_sha(HMODULE module, char out[65]) {
    wchar_t path[1024];
    out[0] = 0;
    DWORD n = GetModuleFileNameW(module, path, 1024);
    if (!n || n >= 1024 || !H2HashFile(path, out)) { strcpy(out, "unreadable"); return false; }
    return true;
}

/* ---------------- beta diagnostics: system header, crash record ----------------
   Module names only (never paths): an address is reported as halo1+off, mcc+off,
   coop4+off or a raw value. */
typedef struct { const char *name; uintptr_t base; size_t size; } C4Module;
static C4Module g_modules[3] = {{"coop4", 0, 0}, {"halo1", 0, 0}, {"mcc", 0, 0}};
static size_t c4_image_size(uintptr_t base) {
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt->OptionalHeader.SizeOfImage : 0;
}
static void c4_set_module(int i, uintptr_t base) { g_modules[i].size = c4_image_size(base); g_modules[i].base = base; }
static int c4_module_of(uintptr_t a) {
    for (int i = 0; i < 3; i++)
        if (g_modules[i].base && a >= g_modules[i].base && a - g_modules[i].base < g_modules[i].size) return i;
    return -1;
}
static void c4_addr_text(char *out, size_t cap, uintptr_t a) {
    int m = c4_module_of(a);
    if (m >= 0) snprintf(out, cap, "\"%s+0x%llx\"", g_modules[m].name, (unsigned long long)(a - g_modules[m].base));
    else snprintf(out, cap, "\"0x%llx\"", (unsigned long long)a);
}
/* 0.7.3: one minidump per process for the first access violation inside halo1.dll
   (the 2026-12-14 teardown crash at halo1+0x189953 cannot be pinned from the stack
   scan alone). Written next to the logs as coop4-crash-<UTC>-<pid>.dmp; the newest
   three are kept. It holds process memory, so Collect-Logs never packs it: it is
   only shared by hand. dbghelp is loaded from System32 by the worker thread at start. */
typedef BOOL (WINAPI *C4MiniDumpFn)(HANDLE, DWORD, HANDLE, int, void *, void *, void *);
typedef struct { DWORD thread; EXCEPTION_POINTERS *ep; BOOL client; } C4DumpException; /* MINIDUMP_EXCEPTION_INFORMATION */
static C4MiniDumpFn g_minidump;
static volatile LONG g_dumped;
static void c4_crash_dump(EXCEPTION_POINTERS *ep) {
    if (!g_minidump || !g_log_dir[0] || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return;
    if (c4_module_of((uintptr_t)ep->ContextRecord->Rip) != 1) return; /* halo1 only */
    if (InterlockedExchange(&g_dumped, 1)) return;
    wchar_t file[1200]; SYSTEMTIME t; GetSystemTime(&t);
    if (swprintf(file, 1200, L"%ls\\coop4-crash-%04u%02u%02uT%02u%02u%02uZ-%lu.dmp", g_log_dir, t.wYear, t.wMonth, t.wDay,
                 t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId()) < 0) return;
    HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    C4DumpException info = {GetCurrentThreadId(), ep, FALSE};
    /* IndirectlyReferencedMemory 0x40 | UnloadedModules 0x20 | ThreadInfo 0x1000 */
    BOOL ok = g_minidump(GetCurrentProcess(), GetCurrentProcessId(), f, 0x40 | 0x20 | 0x1000, &info, NULL, NULL);
    DWORD size = GetFileSize(f, NULL);
    CloseHandle(f);
    c4_event("{\"event\":\"crash_dump\",\"ok\":%s,\"bytes\":%lu}", ok ? "true" : "false", (unsigned long)size);
    c4_log_flush_now();
}
#define C4_EXCEPTION_LOG_MAX 16
static volatile LONG g_exceptions;
/* First-chance handler: it only records and always lets the exception continue to
   the game's own handlers. Some first-chance faults are handled by the game and are
   harmless; the last one before a log ends is usually the crash. */
static LONG CALLBACK c4_on_exception(EXCEPTION_POINTERS *ep) {
    const EXCEPTION_RECORD *r = ep->ExceptionRecord;
    switch (r->ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_INT_DIVIDE_BY_ZERO: case 0xC0000374u /* heap corruption */:
        break;
    default: return EXCEPTION_CONTINUE_SEARCH;
    }
    LONG k = InterlockedIncrement(&g_exceptions);
    if (k > C4_EXCEPTION_LOG_MAX) return EXCEPTION_CONTINUE_SEARCH;
    DWORD keep = GetLastError();
    const CONTEXT *c = ep->ContextRecord;
    char at[48], frames[420]; size_t fl = 0; int nf = 0;
    c4_addr_text(at, sizeof at, (uintptr_t)c->Rip);
    /* return-address candidates: stack words that point into a known module */
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    uintptr_t sp = (uintptr_t)c->Rsp, top = (uintptr_t)tib->StackBase;
    frames[fl++] = '[';
    if (sp < (uintptr_t)tib->StackLimit || sp >= top) sp = top; /* not this thread's stack: no scan */
    for (uintptr_t p = sp & ~(uintptr_t)7; p + 8 <= top && p < sp + 0x1000 && nf < 12; p += 8) {
        uintptr_t v = *(const uintptr_t *)p;
        if (c4_module_of(v) < 0) continue;
        char one[48]; c4_addr_text(one, sizeof one, v);
        int w = snprintf(frames + fl, sizeof frames - fl, "%s%s", nf ? "," : "", one);
        if (w < 0 || (size_t)w >= sizeof frames - fl - 2) break;
        fl += (size_t)w; nf++;
    }
    frames[fl++] = ']'; frames[fl] = 0;
    int access = -1; unsigned long long fault = 0;
    if ((r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r->NumberParameters >= 2) {
        access = (int)r->ExceptionInformation[0]; fault = r->ExceptionInformation[1];
    }
    c4_event("{\"event\":\"exception\",\"n\":%ld,\"code\":\"0x%08lx\",\"at\":%s,\"access\":%d,\"fault_addr\":\"0x%llx\",\"thread\":%lu,"
             "\"stack_modules\":%s,\"rax\":\"0x%llx\",\"rbx\":\"0x%llx\",\"rcx\":\"0x%llx\",\"rdx\":\"0x%llx\",\"rsi\":\"0x%llx\",\"rdi\":\"0x%llx\","
             "\"r8\":\"0x%llx\",\"r9\":\"0x%llx\",\"in_session\":%s}",
             k, (unsigned long)r->ExceptionCode, at, access, fault, GetCurrentThreadId(), frames,
             (unsigned long long)c->Rax, (unsigned long long)c->Rbx, (unsigned long long)c->Rcx, (unsigned long long)c->Rdx,
             (unsigned long long)c->Rsi, (unsigned long long)c->Rdi, (unsigned long long)c->R8, (unsigned long long)c->R9,
             g_ce && AT(void *, RVA_SESSION_PTR) ? "true" : "false");
    c4_log_flush_now();
    c4_crash_dump(ep);
    SetLastError(keep);
    return EXCEPTION_CONTINUE_SEARCH;
}
typedef LONG (WINAPI *C4RtlGetVersion)(OSVERSIONINFOW *);
static void c4_system_info(void) {
    OSVERSIONINFOW v; memset(&v, 0, sizeof v); v.dwOSVersionInfoSize = sizeof v;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    C4RtlGetVersion get_version = ntdll ? (C4RtlGetVersion)(void *)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    if (get_version) get_version(&v);
    SYSTEM_INFO si; GetSystemInfo(&si);
    MEMORYSTATUSEX ms; memset(&ms, 0, sizeof ms); ms.dwLength = sizeof ms; GlobalMemoryStatusEx(&ms);
    char self[65], exe[65];
    module_sha((HMODULE)g_modules[0].base, self);
    module_sha(NULL, exe);
    wchar_t path[1024]; bool steam = false;
    DWORD n = GetModuleFileNameW(NULL, path, 1024);
    if (n && n < 1024) { CharLowerBuffW(path, n); steam = wcsstr(path, L"\\steamapps\\") != NULL; }
    SYSTEMTIME t; GetSystemTime(&t);
    c4_event("{\"event\":\"system_info\",\"build\":\"" C4_VERSION "\",\"flavor\":\"%s\",\"mod_sha256\":\"%s\",\"mcc_sha256\":\"%s\",\"mcc_supported\":%s,\"mcc_state\":\"%s\",\"package_version\":\"" MCC_PACKAGE_VERSION "\","
             "\"windows\":\"%lu.%lu.%lu\",\"cpus\":%lu,\"ram_mb\":%llu,\"steam_install\":%s,\"no_eac_arg\":%s,\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\"}",
             C4_FLAVOR, self, exe, mcc_ce_allowed(exe) ? "true" : "false", mcc_exe_state(exe),
             v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, si.dwNumberOfProcessors, (unsigned long long)(ms.ullTotalPhys >> 20),
             steam ? "true" : "false", H2HasNoEacArgument(GetCommandLineW()) ? "true" : "false",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}
static bool eac_present(void) { return GetModuleHandleW(L"EasyAntiCheat_x64.dll") || GetModuleHandleW(L"EasyAntiCheat_EOS.dll"); }

static int c4_read_party_size(void) {
    wchar_t path[1024]; char text[16]; DWORD got = 0;
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 900);
    if (!n || n >= 900 || swprintf(path + n, 1024 - n, L"\\MccCoopResearch\\CE\\coop4-players.txt") < 0) return 4;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 4;
    BOOL ok = ReadFile(f, text, sizeof text, &got, NULL);
    CloseHandle(f);
    return ok ? c4_parse_party_size(text, got) : 4;
}

/* Either independent worker may initialize the shared diagnostic sink. */
static INIT_ONCE g_start_log_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK c4_start_log(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)param; (void)context;
    c4_open_log();
    c4_event("{\"event\":\"coop4_start\",\"version\":\"" C4_VERSION "\",\"flavor\":\"%s\",\"pid\":%lu,\"package_version\":\"" MCC_PACKAGE_VERSION "\",\"log_format\":2}", C4_FLAVOR, GetCurrentProcessId());
    return TRUE;
}
static void c4_ensure_log(void) { InitOnceExecuteOnce(&g_start_log_once,c4_start_log,NULL,NULL); }

/* No dependency on CE startup or engine discovery. H2 owns its engine gates. */
static DWORD WINAPI c4_h2_loader(void *module) {
    wchar_t path[32768];
    c4_ensure_log();
    DWORD n=GetModuleFileNameW((HMODULE)module,path,32768);
    wchar_t *end=n && n<32768?wcsrchr(path,L'\\'):NULL;
    if(!end || (size_t)(end-path)+14>=32768) {
        c4_event("{\"event\":\"h2_loader\",\"decision\":\"skipped\",\"reason\":\"sibling_path_unavailable\"}");return 0;
    }
    wcscpy(end+1,L"h2_coop4.dll");
    DWORD attrs=GetFileAttributesW(path);
    const char *reason=H2LoaderDecision(attrs!=INVALID_FILE_ATTRIBUTES && !(attrs&FILE_ATTRIBUTE_DIRECTORY),
        H2ReadMode(),H2HasNoEacArgument(GetCommandLineW()),eac_present());
    if(strcmp(reason,"load")) {
        c4_event("{\"event\":\"h2_loader\",\"decision\":\"skipped\",\"reason\":\"%s\"}",reason);return 0;
    }
    /* Recheck EAC immediately before loading the optional code. */
    if(eac_present()) {
        c4_event("{\"event\":\"h2_loader\",\"decision\":\"skipped\",\"reason\":\"eac_present\"}");return 0;
    }
    HMODULE loaded=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    DWORD error=loaded?0:GetLastError();
    c4_event("{\"event\":\"h2_loader\",\"decision\":\"%s\",\"reason\":\"%s\",\"win32_error\":%lu}",
        loaded?"loaded":"skipped",loaded?"enabled":"load_failed",error);
    return 0;
}

static DWORD WINAPI c4_worker(void *unused) {
    (void)unused;
    c4_ensure_log();
    {
        HMODULE self = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void *)c4_worker, &self);
        c4_set_module(0, (uintptr_t)self);
        c4_set_module(2, (uintptr_t)GetModuleHandleW(NULL));
    }
    AddVectoredExceptionHandler(1, c4_on_exception);
#ifndef C4_TEST
    {
        HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dbghelp) g_minidump = (C4MiniDumpFn)(void *)GetProcAddress(dbghelp, "MiniDumpWriteDump");
    }
#endif
    c4_system_info();
    char exe_sha[65];
    if (!module_sha(NULL, exe_sha) || !mcc_ce_allowed(exe_sha)) { c4_event("{\"event\":\"refused\",\"reason\":\"unsupported_mcc_executable\",\"hint\":\"run Install-MccCoop4.ps1 -Action Status; an MCC update or a Steam file check replaces the patched executable\"}"); c4_log_flush_now(); return 0; }
    if (!H2HasNoEacArgument(GetCommandLineW())) { c4_event("{\"event\":\"refused\",\"reason\":\"anti_cheat_enabled_launch\"}"); return 0; }
    HMODULE ce = NULL;
    while (!ce) {
        if (g_shutdown || eac_present()) { c4_event("{\"event\":\"refused\",\"reason\":\"eac_present_or_shutdown\"}"); return 0; }
        GetModuleHandleExW(0, L"halo1.dll", &ce); /* holds a reference: CE stays mapped while hooked */
        if (!ce) Sleep(100);
    }
    char ce_actual[65];
    module_sha(ce, ce_actual);
    if (strcmp(ce_actual, k_ce_sha) != 0) {
        c4_event("{\"event\":\"refused\",\"reason\":\"ce_engine_not_four_player_chain\",\"required\":\"%s\",\"actual\":\"%s\"}", k_ce_sha, ce_actual);
        FreeLibrary(ce); return 0;
    }
    g_ce = (uint8_t *)ce;
    c4_set_module(1, (uintptr_t)ce);
    size_t hook_count = sizeof g_hooks / sizeof g_hooks[0];
    const char *why = c4_verify_image(g_ce);
    if (why) { c4_event("{\"event\":\"refused\",\"reason\":\"%s\"}", why); return 0; }
    c4_init_fake_wrap();
    MH_STATUS status = MH_Initialize();
    if (status != MH_OK) { c4_event("{\"event\":\"hook_error\",\"stage\":\"init\",\"status\":%d}", status); return 0; }
    for (size_t i = 0; i < hook_count; i++) {
        status = MH_CreateHook(g_ce + g_hooks[i].rva, g_hooks[i].detour, g_hooks[i].original);
        if (status != MH_OK) { c4_event("{\"event\":\"hook_error\",\"hook\":\"%s\",\"status\":%d}", g_hooks[i].name, status); MH_Uninitialize(); return 0; }
    }
    if (eac_present()) { MH_Uninitialize(); c4_event("{\"event\":\"refused\",\"reason\":\"eac_present\"}"); return 0; }
    build_stub_jump();
    c4_set_party_size(c4_read_party_size());
    c4_event("{\"event\":\"party_size\",\"players\":%d}", g_party_size);
    InterlockedExchange(&g_active, 1); /* before the stub jump: the logger only needs the log */
    if (!apply_patches(g_ce, true)) {
        InterlockedExchange(&g_active, 0);
        MH_Uninitialize(); c4_event("{\"event\":\"hook_error\",\"stage\":\"patch\"}"); return 0;
    }
    status = MH_EnableHook(MH_ALL_HOOKS);
    if (status != MH_OK) {
        InterlockedExchange(&g_active, 0);
        apply_patches(g_ce, false);
        c4_event("{\"event\":\"hook_error\",\"stage\":\"enable\",\"status\":%d}", status); return 0;
    }
    c4_event("{\"event\":\"coop4_ready\",\"version\":\"" C4_VERSION "\",\"flavor\":\"%s\",\"ce_sha256\":\"%s\",\"hooks\":%u,\"patches\":%u,\"wire\":\"tick+2actions\",\"k11_transport\":%d,\"dev_commands\":%d,"
             "\"mm_wait_ms\":%d,\"silent_drop_ms\":%d}", C4_FLAVOR, k_ce_sha, (unsigned)hook_count, (unsigned)C4_PATCH_COUNT, C4_K11_TRANSPORT, 0, C4_MM_TIMEOUT_MS, C4_SILENT_DROP_MS);
    /* Kit11 overlay: installed here on the worker thread (never DllMain). A
       failure only means no menu: every engine hook stays exactly as it was.
       The overlay itself logs overlay_state with its reason. */
#if C4_KIT11_DEV
    C4OverlayHost overlay_host = {c4_overlay_snapshot, c4_overlay_event, c4_dev_status, c4_dev_request};
#else
    C4OverlayHost overlay_host = {c4_overlay_snapshot, c4_overlay_event, NULL, NULL};
#endif
    c4_overlay_install(&overlay_host);
    c4_watch(); /* this worker thread stays as the watcher until process exit */
    return 0;
}

/* ---------------- wtsapi32 forwarding (see wts_forward.S) ---------------- */
extern const char *const c4_wts_names[];
extern const unsigned c4_wts_count;
void *c4_wts_targets[96];
static INIT_ONCE g_wts_once = INIT_ONCE_STATIC_INIT;
static uintptr_t c4_wts_missing(void) { SetLastError(ERROR_PROC_NOT_FOUND); return 0; }
static BOOL CALLBACK c4_wts_load(PINIT_ONCE once, PVOID parameter, PVOID *context) {
    (void)once; (void)parameter; (void)context;
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    HMODULE real = NULL;
    if (n && n < MAX_PATH - 14 && swprintf(path + n, MAX_PATH - n, L"\\wtsapi32.dll") > 0)
        real = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    for (unsigned i = 0; i < c4_wts_count; i++) {
        FARPROC f = real ? GetProcAddress(real, c4_wts_names[i]) : NULL;
        c4_wts_targets[i] = f ? (void *)f : (void *)c4_wts_missing;
    }
    return TRUE;
}
void *c4_wts_resolve(unsigned index) {
    DWORD keep = GetLastError();
    InitOnceExecuteOnce(&g_wts_once, c4_wts_load, NULL, NULL);
    SetLastError(keep);
    return index < c4_wts_count ? c4_wts_targets[index] : (void *)c4_wts_missing;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(NULL, 0, c4_worker, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
        HANDLE h2_thread = CreateThread(NULL, 0, c4_h2_loader, instance, 0, NULL);
        if (h2_thread) CloseHandle(h2_thread);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_shutdown, 1);
        /* a log without this line ended in a crash or a forced kill */
        c4_event("{\"event\":\"process_exit\",\"exceptions_seen\":%ld,\"process_terminating\":%s}", g_exceptions, reserved ? "true" : "false");
        c4_log_flush_now();
        c4_overlay_quiesce(); /* atomic flag only: safe from DllMain; the hooks become pass-through */
    }
    return TRUE;
}
#endif /* C4_TEST */
