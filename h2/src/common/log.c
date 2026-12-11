/* Bounded asynchronous JSONL logging. See log.h and docs/LOGGING.md upstream
   (CE Co-op 4) for the user-facing description. */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define H2_LOG_QUEUE_BYTES (2u << 20)   /* each of the two swap buffers */
#define H2_LOG_FILE_CAP (256ull << 20)  /* a log stops growing at 256 MB */
#define H2_LOG_KEEP 40                  /* newest files kept in the folder */

static HANDLE g_log = INVALID_HANDLE_VALUE;
static SRWLOCK g_log_lock = SRWLOCK_INIT;      /* queue (and the synchronous write) */
static SRWLOCK g_log_file_lock = SRWLOCK_INIT; /* file writes in writer mode; taken before g_log_lock */
static char *g_logq, *g_logw;                   /* queue being filled / buffer being written */
static size_t g_logq_len;
static volatile LONG g_log_async;
static volatile LONG g_log_stop;
static unsigned long g_log_seq, g_log_dropped;  /* g_log_lock */
static ULONGLONG g_log_t0, g_log_written;
static bool g_log_capped;
static HANDLE g_writer, g_wake;
static wchar_t g_log_path[1200];

/* "{...}" -> "{...,"log_seq":N,"log_ms":MS}". Returns the new length (the old one if it
   does not fit or the line is not an object). */
int h2_log_decorate_line(char *line, int n, size_t cap, unsigned long seq, unsigned long long ms) {
    char tail[64];
    if (n < 2 || line[0] != '{' || line[n - 1] != '}') return n;
    int k = snprintf(tail, sizeof tail, "%s\"log_seq\":%lu,\"log_ms\":%llu}", n > 2 ? "," : "", seq, ms);
    if (k < 0 || (size_t)(n - 1) + (size_t)k + 1 > cap) return n;
    memcpy(line + n - 1, tail, (size_t)k + 1);
    return n - 1 + k;
}

/* Emergency callers never wait for a queue owner or perform synchronous I/O. */
static void event_v(bool emergency,const char *format,va_list args) {
    if(g_log==INVALID_HANDLE_VALUE) return;
    char line[1100];
    int n=vsnprintf(line,1024,format,args);
    if(emergency) {
        if(!g_log_async || !TryAcquireSRWLockExclusive(&g_log_lock)) return;
    } else AcquireSRWLockExclusive(&g_log_lock);
    if(n<0 || n>1021) {g_log_dropped++;goto done;}
    if(!g_log_async) {g_log_dropped++;goto done;}
    n=h2_log_decorate_line(line,n,sizeof line-1,++g_log_seq,GetTickCount64()-g_log_t0);
    if(g_logq_len+(size_t)n+1>H2_LOG_QUEUE_BYTES) g_log_dropped++;
    else {memcpy(g_logq+g_logq_len,line,(size_t)n);g_logq_len+=(size_t)n;g_logq[g_logq_len++]='\n';}
done:
    ReleaseSRWLockExclusive(&g_log_lock);
}
void h2_log_event(const char *format,...) {
    va_list args;va_start(args,format);event_v(false,format,args);va_end(args);
}
void h2_log_event_try(const char *format,...) {
    va_list args;va_start(args,format);event_v(true,format,args);va_end(args);
}
bool h2_log_ready(void) {return g_log!=INVALID_HANDLE_VALUE && InterlockedCompareExchange(&g_log_async,0,0)!=0;}
#ifdef H2_LOG_TEST
void h2_log_test_lock(bool held) {
    if(held) AcquireSRWLockExclusive(&g_log_lock);else ReleaseSRWLockExclusive(&g_log_lock);
}
#endif

/* caller holds g_log_file_lock */
static void h2_log_write_raw(const char *buf, size_t len) {
    if (!len) return;
    if (g_log_written + len > H2_LOG_FILE_CAP) {
        if (!g_log_capped) {
            static const char note[] = "{\"event\":\"log_cap_reached\",\"note\":\"this log file is full; later lines were not written\"}\n";
            DWORD w = 0;
            WriteFile(g_log, note, sizeof note - 1, &w, NULL);
            g_log_capped = true;
        }
        return;
    }
    DWORD w = 0;
    WriteFile(g_log, buf, (DWORD)len, &w, NULL);
    g_log_written += w;
}

static void h2_log_drain(unsigned long *reported_drops) {
    AcquireSRWLockExclusive(&g_log_file_lock);
    AcquireSRWLockExclusive(&g_log_lock);
    char *full = g_logq;
    size_t len = g_logq_len;
    unsigned long drops = g_log_dropped;
    g_logq = g_logw;
    g_logq_len = 0;
    g_logw = full;
    ReleaseSRWLockExclusive(&g_log_lock);
    h2_log_write_raw(g_logw, len);
    if (drops != *reported_drops) {
        char note[96];
        int k = snprintf(note, sizeof note, "{\"event\":\"log_dropped\",\"lines_total\":%lu}\n", drops);
        if (k > 0) h2_log_write_raw(note, (size_t)k);
        *reported_drops = drops;
    }
    ReleaseSRWLockExclusive(&g_log_file_lock);
}

static DWORD WINAPI h2_log_writer(void *unused) {
    (void)unused;
    unsigned long reported_drops = 0;
    for (;;) {
        WaitForSingleObject(g_wake, 100);
        h2_log_drain(&reported_drops);
        if (g_log_stop) break;
    }
    return 0;
}

void h2_log_flush_now(void) {
    if (!g_log_async) return;
    for (int i = 0; i < 20; i++) {
        if (TryAcquireSRWLockExclusive(&g_log_file_lock)) {
            if (TryAcquireSRWLockExclusive(&g_log_lock)) {
                h2_log_write_raw(g_logq, g_logq_len);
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

static int h2_wcs_cmp(const void *a, const void *b) {
    return wcscmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b);
}

/* Keeps the newest (H2_LOG_KEEP - 1) <prefix>-*.jsonl files; names sort by start time. */
static void h2_log_prune(const wchar_t *dir, const wchar_t *prefix) {
    wchar_t pattern[1100];
    WIN32_FIND_DATAW fd;
    if (swprintf(pattern, 1100, L"%ls\\%ls-*.jsonl", dir, prefix) < 0) return;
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
    qsort(names, count, sizeof *names, h2_wcs_cmp);
    for (size_t i = 0; i < count; i++) {
        if (i + (H2_LOG_KEEP - 1) < count) {
            wchar_t file[1400];
            if (swprintf(file, 1400, L"%ls\\%ls", dir, names[i]) > 0) DeleteFileW(file);
        }
        HeapFree(GetProcessHeap(), 0, names[i]);
    }
    HeapFree(GetProcessHeap(), 0, names);
}

static bool h2_ensure_directory_tree(wchar_t *path) {
    /* Create every component; an existing directory is fine. */
    size_t start=wcslen(path)>=3 && path[1]==L':' && path[2]==L'\\'?3:2;
    for (wchar_t *p = path + start; *p; p++) {
        if (*p != L'\\') continue;
        *p = 0;
        if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            *p = L'\\';
            return false;
        }
        *p = L'\\';
    }
    if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    return true;
}

static bool h2_log_open_file(const wchar_t *dir, const wchar_t *prefix) {
    if (g_log != INVALID_HANDLE_VALUE) h2_log_close();
    h2_log_prune(dir, prefix);
    SYSTEMTIME t;
    GetSystemTime(&t);
    /* A second file in the same second and process (tests, restarts) gets a
       numeric suffix instead of failing. */
    HANDLE log = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 100 && log == INVALID_HANDLE_VALUE; attempt++) {
        if (attempt == 0)
            swprintf(g_log_path, 1200, L"%ls\\%ls-%04u%02u%02uT%02u%02u%02uZ-%lu.jsonl", dir, prefix,
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
        else
            swprintf(g_log_path, 1200, L"%ls\\%ls-%04u%02u%02uT%02u%02u%02uZ-%lu-%u.jsonl", dir, prefix,
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(), attempt);
        log = CreateFileW(g_log_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (log == INVALID_HANDLE_VALUE) {
        g_log_path[0] = 0;
        return false;
    }
    g_log = log;
    g_logq = VirtualAlloc(NULL, H2_LOG_QUEUE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_logw = VirtualAlloc(NULL, H2_LOG_QUEUE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_log_t0 = GetTickCount64();
    g_log_written = 0;
    g_log_capped = false;
    g_log_seq = 0;
    g_log_dropped = 0;
    g_logq_len = 0;
    InterlockedExchange(&g_log_stop, 0);
    if (g_logq && g_logw) {
        if (!g_wake) g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (g_wake) {
            g_writer = CreateThread(NULL, 0, h2_log_writer, NULL, 0, NULL);
            if (g_writer) InterlockedExchange(&g_log_async, 1);
        }
    }
    if(!g_log_async) {h2_log_close();return false;}
    return true;
}

void h2_log_open(const wchar_t *relative_dir, const wchar_t *file_prefix) {
    wchar_t path[1024];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 900);
    if (!n || n >= 900) return;
    if (swprintf(path + n, 1024 - n, L"\\%ls", relative_dir) < 0) return;
    if (!h2_ensure_directory_tree(path)) return;
    h2_log_open_file(path, file_prefix);
}

bool h2_log_open_at(const wchar_t *directory, const wchar_t *file_prefix) {
    wchar_t path[1024];
    if (!directory || !file_prefix) return false;
    if (wcslen(directory) >= 1000) return false;
    wcscpy(path, directory);
    if (!h2_ensure_directory_tree(path)) return false;
    return h2_log_open_file(path, file_prefix);
}

void h2_log_close(void) {
    if (g_log == INVALID_HANDLE_VALUE) return;
    if (g_log_async) {
        InterlockedExchange(&g_log_stop, 1);
        if (g_wake) SetEvent(g_wake);
        if (g_writer) {
            WaitForSingleObject(g_writer, 5000);
            CloseHandle(g_writer);
            g_writer = NULL;
        }
        h2_log_flush_now();
        InterlockedExchange(&g_log_async, 0);
    }
    CloseHandle(g_log);
    g_log = INVALID_HANDLE_VALUE;
    if (g_wake) {
        CloseHandle(g_wake);
        g_wake = NULL;
    }
    if (g_logq) { VirtualFree(g_logq, 0, MEM_RELEASE); g_logq = NULL; }
    if (g_logw) { VirtualFree(g_logw, 0, MEM_RELEASE); g_logw = NULL; }
    g_logq_len = 0;
    g_log_written = 0;
    g_log_capped = false;
    g_log_seq = 0;
    g_log_dropped = 0;
    g_log_path[0] = 0;
}

const wchar_t *h2_log_path(void) {
    return g_log_path;
}

/* Free-form engine text can, in principle, carry something personal. Before it is
   logged: dotted IPv4 addresses become x.x.x.x digits, digit runs of 15 or more
   (XUIDs, Steam ids) become '#', and the folder after "Users\" becomes '*'. */
static bool h2_is_digit(char c) {
    return c >= '0' && c <= '9';
}

void h2_log_scrub_text(char *s) {
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) {
        if (!h2_is_digit(s[i]) || (i && h2_is_digit(s[i - 1]))) continue;
        size_t j = i;
        while (j < n && h2_is_digit(s[j])) j++;
        if (j - i >= 15) {
            memset(s + i, '#', j - i);
            i = j - 1;
            continue;
        }
        /* IPv4: four 1-3 digit groups joined by dots */
        size_t k = i;
        int groups = 0;
        for (;;) {
            size_t g = k;
            while (k < n && h2_is_digit(s[k]) && k - g < 4) k++;
            size_t len = k - g;
            if (len < 1 || len > 3) break;
            if (++groups == 4 || k >= n || s[k] != '.') break;
            k++;
        }
        if (groups == 4 && (k >= n || !h2_is_digit(s[k]))) {
            for (size_t m = i; m < k; m++)
                if (h2_is_digit(s[m])) s[m] = 'x';
            i = k - 1;
        }
    }
    for (char *p = s; (p = strstr(p, "Users\\")) != NULL;) {
        p += 6;
        while (*p && *p != '\\' && *p != '/' && *p != '"') *p++ = '*'; /* names may contain spaces */
    }
}

/* JSON string body: escapes quotes, backslashes, control and non-ASCII bytes. */
void h2_log_json_escape(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    for (const unsigned char *s = (const unsigned char *)src; *s && n + 7 < cap; s++) {
        if (*s == '"' || *s == '\\') {
            dst[n++] = '\\';
            dst[n++] = (char)*s;
        } else if (*s < 0x20 || *s >= 0x7f) {
            n += (size_t)snprintf(dst + n, cap - n, "\\u%04x", *s);
        } else {
            dst[n++] = (char)*s;
        }
    }
    dst[n] = 0;
}
