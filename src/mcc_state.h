#ifndef MCC_STATE_H
#define MCC_STATE_H
#include <stdbool.h>
#include <string.h>
#define MCC_PACKAGE_VERSION "0.8.0-beta.1"
static const char *const mcc_exe_hashes[] = {
"be70d6dcd1a884f10ceb342a7a2dcb35ee0fa43181b66a1d19c3d830e9834691",
"d1d02adc98e93ec67c6970b7b77b85df927fb0e8a0660aa5dd89d5f885e8c193",
"0c3e543d04c41704ae8da83d0b27e99418932d6d9382fd7d669cddac8dca3334",
"0ce4209cdc832ebf29e14d17597729b3e40b63fd6cb32d512a1419b63c232ff4"};
static inline const char *mcc_exe_state(const char *hash) {
    static const char *const names[]={"stock","CE","H2","CE+H2"};
    for(unsigned i=0;i<4;i++) if(!_stricmp(hash,mcc_exe_hashes[i])) return names[i];
    return "unsupported_or_mixed";
}
static inline bool mcc_ce_allowed(const char *hash) {
    const char *s=mcc_exe_state(hash);
    return !strcmp(s,"CE") || !strcmp(s,"CE+H2");
}
#endif
