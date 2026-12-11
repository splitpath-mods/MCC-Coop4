/* One strict parser shared by the optional loader and runtime. */
#ifndef H2_MODE_H
#define H2_MODE_H
#include <windows.h>
#include <stdbool.h>
#include <string.h>
#include <wchar.h>
typedef enum { H2_MODE_OFF, H2_MODE_OBSERVE, H2_MODE_COOP4 } H2Mode;
static inline H2Mode H2ParseMode(const char *text,size_t len) {
    if(!text) return H2_MODE_OFF;
    if(len && text[len-1]=='\n') {len--;if(len && text[len-1]=='\r') len--;}
    if(len==12 && !memcmp(text,"mode=observe",12)) return H2_MODE_OBSERVE;
    if(len==10 && !memcmp(text,"mode=coop4",10)) return H2_MODE_COOP4;
    /* Exact mode=off and every malformed/missing file both disable H2. */
    return H2_MODE_OFF;
}
static inline H2Mode H2ReadMode(void) {
    wchar_t path[1200];char text[64];DWORD got=0;
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",path,1000);
    if(!n || n>=1000) return H2_MODE_OFF;
    wcscat(path,L"\\MccCoopResearch\\H2\\h2coop4.cfg");
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL);
    if(f==INVALID_HANDLE_VALUE) return H2_MODE_OFF;
    LARGE_INTEGER size;
    bool ok=ReadFile(f,text,sizeof text,&got,NULL) && GetFileSizeEx(f,&size) && size.QuadPart==got;
    CloseHandle(f);
    return ok?H2ParseMode(text,got):H2_MODE_OFF;
}
static inline const char *H2LoaderDecision(bool present,H2Mode mode,bool no_eac,bool eac) {
    if(!present) return "dll_absent";
    if(mode!=H2_MODE_OBSERVE && mode!=H2_MODE_COOP4) return "mode_off_or_invalid";
    if(!no_eac) return "missing_no_eac_argument";
    if(eac) return "eac_present";
    return "load";
}
#endif
