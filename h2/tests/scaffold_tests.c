/* Offline tests for the engine-independent scaffold code: the JSONL log
   (decoration, scrubbing, async writer/queue, retention) and the probes
   (command line, expected-byte prefix, file SHA-256).
   Never touches MCC or a game binary. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "common/log.h"
#include "common/probe_data.h"
#include "h2/version.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* ---------- log decoration (ported from CE Co-op 4's beta log tests) ---------- */
static void test_decorate(void) {
    char line[128];
    strcpy(line, "{\"event\":\"x\",\"a\":1}");
    int n = h2_log_decorate_line(line, (int)strlen(line), sizeof line, 7, 1234);
    CHECK(n == (int)strlen(line) && !strcmp(line, "{\"event\":\"x\",\"a\":1,\"log_seq\":7,\"log_ms\":1234}"));
    strcpy(line, "{}");
    n = h2_log_decorate_line(line, 2, sizeof line, 1, 2);
    CHECK(!strcmp(line, "{\"log_seq\":1,\"log_ms\":2}") && n == (int)strlen(line));
    strcpy(line, "not json");
    CHECK(h2_log_decorate_line(line, 8, sizeof line, 1, 2) == 8 && !strcmp(line, "not json"));
    char tight[24] = "{\"event\":\"x\"}"; /* no room: left as it was */
    CHECK(h2_log_decorate_line(tight, (int)strlen(tight), sizeof tight, 1, 2) == 13 && !strcmp(tight, "{\"event\":\"x\"}"));
}

/* ---------- engine-text scrubbing (ported from CE Co-op 4) ---------- */
static void test_scrub(void) {
    char s[200];
    strcpy(s, "peer 192.168.1.20:3074 joined");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "peer xxx.xxx.x.xx:3074 joined"));
    strcpy(s, "xuid 2535412345678901 tick 4294967294 v1.2.3");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "xuid ################ tick 4294967294 v1.2.3"));
    strcpy(s, "C:\\Users\\Some Name\\AppData x");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "C:\\Users\\*********\\AppData x"));
    strcpy(s, "C:\\Users\\alice/AppData");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "C:\\Users\\*****/AppData"));
    strcpy(s, "~MP~ OnClientJoind SessionID {00000000-0000-0000-0000-000000000000}:0 ClientID :3");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "~MP~ OnClientJoind SessionID {00000000-0000-0000-0000-000000000000}:0 ClientID :3"));
    strcpy(s, "build 1234.1.1.1 ok");
    h2_log_scrub_text(s);
    CHECK(!strcmp(s, "build 1234.1.1.1 ok"));
}

/* ---------- JSON escaping ---------- */
static void test_json_escape(void) {
    char esc[64];
    h2_log_json_escape(esc, sizeof esc, "a\"b\\c\n\xff");
    CHECK(!strcmp(esc, "a\\\"b\\\\c\\u000a\\u00ff"));
}

/* ---------- probes ---------- */
static void test_no_eac(void) {
    CHECK(H2HasNoEacArgument(L"game.exe -no-eac"));
    CHECK(H2HasNoEacArgument(L"game.exe -NO-EAC"));
    CHECK(H2HasNoEacArgument(L"\"C:\\Program Files\\game.exe\" --x -no-eac"));
    CHECK(!H2HasNoEacArgument(L"game.exe -no-eacx"));
    CHECK(!H2HasNoEacArgument(L"game.exe"));
    CHECK(!H2HasNoEacArgument(NULL));
}

static void test_prefix(void) {
    uint8_t bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t bad[8] = {1, 2, 3, 4, 5, 6, 7, 9};
    uint8_t big[65] = {0};
    CHECK(H2PrefixMatches(bytes, bytes, 8));
    CHECK(H2PrefixMatches(bytes, bytes, 1));
    CHECK(!H2PrefixMatches(bytes, bad, 8));
    CHECK(!H2PrefixMatches(bytes, bytes, 0));
    CHECK(!H2PrefixMatches(bytes, big, 65));
    CHECK(!H2PrefixMatches((void *)(uintptr_t)1, bytes, 8));
}

static void test_hash(void) {
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, dir);
    CHECK(n > 0 && n < MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    if (swprintf(file, MAX_PATH, L"%lsdoc-h2coop4-%lu.txt", dir, GetCurrentProcessId()) < 0) return;
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    CHECK(WriteFile(h, "abc", 3, &written, NULL) && written == 3);
    CloseHandle(h);
    char sha[65];
    CHECK(H2HashFile(file, sha));
    CHECK(!strcmp(sha, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    DeleteFileW(file);
    CHECK(!H2HashFile(file, sha) && !strcmp(sha, ""));
}

/* ---------- async writer, queue numbering and retention ---------- */
static bool read_text(const wchar_t *path, char *buf, size_t cap) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    bool ok = ReadFile(h, buf, (DWORD)(cap - 1), &got, NULL) && got < cap - 1;
    if (ok) buf[got] = 0;
    CloseHandle(h);
    return ok;
}

static int count_files(const wchar_t *dir, const wchar_t *prefix) {
    wchar_t pattern[1200];
    WIN32_FIND_DATAW fd;
    if (swprintf(pattern, 1200, L"%ls\\%ls-*.jsonl", dir, prefix) < 0) return -1;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int count = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return count;
}

static void test_log_writer(void) {
    wchar_t tmp[MAX_PATH], dir[MAX_PATH], path[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    CHECK(n > 0 && n < MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    if (swprintf(dir, MAX_PATH, L"%lsh2coop4-tests-%lu", tmp, GetCurrentProcessId()) < 0) return;
    CHECK(h2_log_open_at(dir, L"h2coop4"));
    CHECK(wcslen(h2_log_path()) > 0);
    wcscpy(path, h2_log_path());
    for (int i = 0; i < 50; i++) h2_log_event("{\"event\":\"t\",\"i\":%d}", i);
    h2_log_close();

    char text[16384];
    CHECK(read_text(path, text, sizeof text));
    CHECK(strstr(text, "\"i\":0") && strstr(text, "\"i\":49"));
    int lines = 0, good = 1;
    char *p = text;
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e) break;
        *e = 0;
        lines++;
        char *seq = strstr(p, "\"log_seq\":");
        char *ms = strstr(p, "\"log_ms\":");
        if (p[0] != '{' || !seq || !ms) good = 0;
        else if ((int)strtoul(seq + 10, NULL, 10) != lines) good = 0;
        else if (strncmp(ms, "\"log_ms\":", 9) != 0) good = 0;
        p = e + 1;
    }
    CHECK(lines == 50);
    CHECK(good);
    CHECK(count_files(dir, L"h2coop4") == 1);

    /* A second open in the same second gets its own file. */
    CHECK(h2_log_open_at(dir, L"h2coop4"));
    h2_log_event("{\"event\":\"t2\"}");
    h2_log_close();
    CHECK(count_files(dir, L"h2coop4") == 2);
}

static void test_log_prune(void) {
    wchar_t tmp[MAX_PATH], dir[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    CHECK(n > 0 && n < MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    if (swprintf(dir, MAX_PATH, L"%lsh2coop4-prune-%lu", tmp, GetCurrentProcessId()) < 0) return;
    CreateDirectoryW(dir, NULL);
    for (int i = 0; i < 45; i++) {
        wchar_t file[MAX_PATH];
        if (swprintf(file, MAX_PATH, L"%ls\\h2coop4-20260101T0000%02dZ-1.jsonl", dir, i) < 0) break;
        HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    CHECK(count_files(dir, L"h2coop4") == 45);
    CHECK(h2_log_open_at(dir, L"h2coop4")); /* prunes to the newest 39, then creates one */
    h2_log_close();
    CHECK(count_files(dir, L"h2coop4") == 40);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(!strcmp(H2_COOP4_VERSION, "0.1.0-dev"));
    CHECK(H2_LOG_FORMAT == 2);
    test_decorate();
    test_scrub();
    test_json_escape();
    test_no_eac();
    test_prefix();
    test_hash();
    test_log_writer();
    test_log_prune();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("PASS h2_coop4 scaffold tests (log writer, decoration, scrubbing, probes)\n");
    return 0;
}
