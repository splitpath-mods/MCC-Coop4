/* Small engine-independent probes: SHA-256 of a file, expected-byte prefix
   checks, and the "-no-eac" launch check.
   Copyright (C) 2026 H2 Co-op 4 contributors. Licensed under GPL-3.0.

   Reused from CE Co-op 4 (public-beta/CE-Coop4/src/probe_data.*, same owner,
   GPL-3.0). The CE engine-state decoder was removed: it describes halo1.dll
   records and does not apply to Halo 2. */
#ifndef H2_COOP4_PROBE_DATA_H
#define H2_COOP4_PROBE_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

/* True when argv[1..] contains "-no-eac" (case-insensitive). */
bool H2HasNoEacArgument(const wchar_t *command_line);

/* SHA-256 of a file, lowercase hex, NUL-terminated. */
bool H2HashFile(const wchar_t *path, char output[65]);

/* Compares up to 64 bytes at `address` with `expected` in this process. */
bool H2PrefixMatches(const void *address, const uint8_t *expected, size_t count);

#endif
