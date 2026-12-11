/* Evaluate before diagnostic threads, handlers, hashes or engine inspection. */
#ifndef H2_LAUNCH_POLICY_H
#define H2_LAUNCH_POLICY_H
#include <windows.h>
#include <shellapi.h>
#include <stdbool.h>
static bool h2_launch_allowed(void) {
    if(GetModuleHandleW(L"EasyAntiCheat_x64.dll") || GetModuleHandleW(L"EasyAntiCheat_EOS.dll")) return false;
    int count=0;wchar_t **args=CommandLineToArgvW(GetCommandLineW(),&count);
    if(!args) return false;
    bool found=false;
    for(int i=1;i<count;i++) if(!_wcsicmp(args[i],L"-no-eac")) found=true;
    LocalFree(args);return found;
}
#endif
