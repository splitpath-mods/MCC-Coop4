/* Exact supported installer states: hashes cover B1-B3, CE bytes, all
   instruction context, and the complete XML including both MaxPlayers values.
   Paths derive from the executable, never from the working directory. */
#include <windows.h>
#include <string.h>
#include <wchar.h>
#include "h2/runtime_state.h"
#include "common/log.h"
#include "common/probe_data.h"
static const char *const exe_hashes[]={
"be70d6dcd1a884f10ceb342a7a2dcb35ee0fa43181b66a1d19c3d830e9834691",
"d1d02adc98e93ec67c6970b7b77b85df927fb0e8a0660aa5dd89d5f885e8c193",
"0c3e543d04c41704ae8da83d0b27e99418932d6d9382fd7d669cddac8dca3334",
"0ce4209cdc832ebf29e14d17597729b3e40b63fd6cb32d512a1419b63c232ff4"};
static const char *const xml_hashes[]={
"b3735e3af7c6c1117d1e6d1411ade6c77b34485b9ad393135b4b3f622d2a4aca",
"fed6097fe3f9725d28755df67053277d8c4bada8419a6413dfb1fc2fb8da9ebb",
"b7bdbcbfd1bbb668362e5576c245dac2752ba49c986d768cc37e69773df67243",
"cedb3f9f0a70543260649bb31f9152d639f8b37b6250b7844468bbbed0cd3421"};
const char *H2RuntimeState(const char *exe,const char *xml) {
    static const char *const names[]={"stock","CE","H2","CE+H2"};
    for(unsigned i=0;i<4;i++) if(!_stricmp(exe,exe_hashes[i]) && !_stricmp(xml,xml_hashes[i])) return names[i];
    return "unsupported_or_mixed";
}
bool H2RuntimeModeAllowed(const char *state,bool coop4) {
    return !coop4 || !strcmp(state,"H2") || !strcmp(state,"CE+H2");
}
static const size_t owned_rvas[]={0x4b27c2,0x4bae17,0x513821,0x4b27ed,0x4bae41,0x513844};
static bool runtime_bytes_match(uintptr_t image,const char *state) {
    bool ce=!strcmp(state,"CE") || !strcmp(state,"CE+H2");
    bool h2=!strcmp(state,"H2") || !strcmp(state,"CE+H2");
    if(!strcmp(state,"unsupported_or_mixed")) return false;
    for(unsigned i=0;i<6;i++) {
        uint8_t expected=i<3?(ce?0x74:0x76):(h2?4:2);
        if(!H2PrefixMatches((void *)(image+owned_rvas[i]),&expected,1)) return false;
    }
    return true;
}
bool H2RuntimeAllowed(bool coop4) {
    wchar_t path[1200];char exe[65]="unreadable",xml[65]="unreadable";
    DWORD n=GetModuleFileNameW(NULL,path,1200);
    if(n && n<1200) {
        H2HashFile(path,exe);
        wchar_t *end=wcsrchr(path,L'\\');
        /* Win64 -> Binaries -> MCC -> installation root. */
        for(unsigned i=0;i<3 && end;i++) {*end=0;end=wcsrchr(path,L'\\');}
        if(end && swprintf(end+1,1200-(size_t)(end+1-path),L"Data\\careerdb\\careerdb.xml")>0) H2HashFile(path,xml);
    }
    const char *state=H2RuntimeState(exe,xml);
    bool bytes=runtime_bytes_match((uintptr_t)GetModuleHandleW(NULL),state);
    bool allowed=H2RuntimeModeAllowed(state,coop4) && (!coop4 || bytes);
    h2_log_event("{\"event\":\"runtime_state\",\"state\":\"%s\",\"exe_sha256\":\"%s\",\"xml_sha256\":\"%s\",\"loaded_bytes_match\":%s,\"coop4\":%s,\"allowed\":%s}",
        state,exe,xml,bytes?"true":"false",coop4?"true":"false",allowed?"true":"false");
    return allowed;
}
