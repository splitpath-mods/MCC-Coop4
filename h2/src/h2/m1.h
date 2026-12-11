#ifndef H2_M1_H
#define H2_M1_H
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct {
    const char *id;
    uint32_t rva;
    uint8_t size, write_size;
    uint8_t expected[32];
} H2M1Site;
extern const H2M1Site h2_m1_manifest[];
extern const size_t h2_m1_manifest_count;
bool H2M1Verify(uintptr_t base, size_t size);
bool H2M1CallerAllows(uint32_t caller, int state, int campaign, int requested);
bool H2M1ScopeAllows(bool scope, uintptr_t options, uintptr_t launch_frame,
                     uint32_t caller, unsigned type, unsigned coop);
bool H2M1ReadMode(void); /* compatibility helper: true only for exact coop4 */
bool H2M1Install(uintptr_t base, size_t size, bool coop4);
void H2M1EngineUnloaded(void);
void H2M1Poll(void);
void H2M1Stop(void);
void H2M1Revoke(void); /* late EAC: stop changes, restore owned code, retain in-flight resources */
/* Shared by the installed trampoline and executable offline fixtures. */
size_t H2M1MakeStub(void *out, size_t capacity, void *helper,
                    uintptr_t stock, uintptr_t accept, uintptr_t reject);
bool H2M1Jump(uint8_t *out, uintptr_t from, uintptr_t to, size_t span);
#endif
