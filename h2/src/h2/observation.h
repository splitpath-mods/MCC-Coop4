#ifndef H2_OBSERVATION_H
#define H2_OBSERVATION_H
#include "h2/m1.h"
bool H2ObsRead(uintptr_t address,void *out,size_t size);
/* Pure scheduling policy: 8 full records, then one summary each five seconds. */
bool H2ObsObjectOwner(uintptr_t object,uint32_t *owner);
int H2ObsRate(uint64_t hits,uint64_t now,uint64_t *last);
bool H2ObsPrepare(uintptr_t base,const H2M1Site *sites,size_t count,uint8_t replacement[][32]);
void H2ObsRelease(void);
void H2ObsActivate(bool active);
void H2ObsPoll(void);
void H2ObsTotals(void);
#endif
