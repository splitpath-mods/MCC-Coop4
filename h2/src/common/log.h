/* Bounded asynchronous JSONL logging, shared by h2_coop4.dll and the tests.
   Copyright (C) 2026 H2 Co-op 4 contributors. Licensed under the GNU General
   Public License v3.0 (see LICENSE).

   Adapted from the engine-independent logging code of CE Co-op 4
   (public-beta/CE-Coop4, GPL-3.0, same owner): same line format, queue,
   file cap, retention and scrubbing rules; the namespace is H2 and the log
   directory/prefix are parameters. No game-engine code is involved. */
#ifndef H2_COOP4_LOG_H
#define H2_COOP4_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <windows.h>

/* Opens %LOCALAPPDATA%\<relative_dir>\<prefix>-<UTC>-<pid>.jsonl.
   relative_dir uses backslashes, e.g. L"MccCoopResearch\\H2\\Logs".
   On failure, logging stays disabled (h2_log_event becomes a no-op). */
void h2_log_open(const wchar_t *relative_dir, const wchar_t *file_prefix);

/* Same, but the exact directory is given (used by the offline tests). */
bool h2_log_open_at(const wchar_t *directory, const wchar_t *file_prefix);

/* One JSON object per line. In the DLL a background thread writes the lines;
   callers only copy into a bounded in-memory queue. */
void h2_log_event(const char *format, ...);
void h2_log_event_try(const char *format, ...);
bool h2_log_ready(void);
#ifdef H2_LOG_TEST
void h2_log_test_lock(bool held);
#endif

/* Crash / exit path: write what is queued now without waiting forever on a
   lock a dying thread might hold. */
void h2_log_flush_now(void);

/* Stops the writer thread, drains the queue and closes the file. Tests use it;
   the DLL does not (process exit tears everything down). */
void h2_log_close(void);

/* Full path of the open file, or L"" when no file is open. */
const wchar_t *h2_log_path(void);

/* Exposed for the offline tests (also used internally). */
int h2_log_decorate_line(char *line, int n, size_t cap, unsigned long seq, unsigned long long ms);
void h2_log_scrub_text(char *s);
void h2_log_json_escape(char *dst, size_t cap, const char *src);

#endif
