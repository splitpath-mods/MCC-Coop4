#ifndef H2_PROBE_DATA_H
#define H2_PROBE_DATA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#define H2_RECORD_COUNT 16u
#define H2_RECORD_BASE 0xabcu
#define H2_RECORD_STRIDE 0xd4u
#define H2_SNAPSHOT_BYTES 0x1740u
#define H2_VALIDATOR_RVA 0x6a6c80u

typedef struct {
    uint32_t raw_mode;
    uint8_t raw_flag_2c0;
    unsigned active_records;
    unsigned invalid_local_indices;
    uint8_t present[H2_RECORD_COUNT];
    uint16_t local_index[H2_RECORD_COUNT];
    uint8_t opaque_id_nonzero[H2_RECORD_COUNT];
    uint8_t owner_id_nonzero[H2_RECORD_COUNT];
} H2Observation;

/* Field offsets are observations; semantic names remain provisional. */
bool H2Decode(const uint8_t *bytes, size_t size, H2Observation *out);
bool H2HashFile(const wchar_t *path, char output[65]);
bool H2PrefixMatches(const void *address, const uint8_t *expected, size_t count);
bool H2HasNoEacArgument(const wchar_t *command_line);
#endif
