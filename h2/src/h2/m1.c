/* M1 native policy experiment, supported stock build only. GPL-3.0. */
#include "h2/m1.h"
#include "common/mode.h"
#include "h2/observation.h"
#include "common/log.h"
#include "common/probe_data.h"
#include "MinHook.h"
#include <tlhelp32.h>
#include <winternl.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

/* Single source of truth for every code address and expected byte. size is
   the verified span; write_size is the complete displaced instruction span.
   MinHook decodes 5 bytes for N0, 7 for N1 (first instruction >= E9 size).
   Its disabled trampolines are used by our single quiesced commit; enabling
   hooks separately would split the transaction into separate thread freezes. */
enum { WRITE_COUNT=23 };
enum { N0, N1, N2, N3, N4, OBS_FIRST=5, STOCK=23, ACCEPT, REJECT, CALLER, VALIDATOR, CALL1, COOP_BRANCH, SOLO_COMPARE };
const H2M1Site h2_m1_manifest[] = {
 {"N0",0x893ed0,15,5,{0x48,0x89,0x5c,0x24,0x10,0x4c,0x89,0x44,0x24,0x18,0x48,0x89,0x4c,0x24,0x08}},
 {"N1",0x873b70,10,7,{0x4c,0x63,0x81,0xa8,0x90,0,0,0x45,0x32,0xc9}},
 {"N2",0x893ca9,5,5,{0xba,1,0,0,0}},
 {"N3",0x894125,9,3,{0x83,0xf8,2,0x0f,0x8f,0xff,3,0,0}},
 {"N4",0x6a6fa2,8,8,{0x41,0x8d,0x45,0xfe,0x85,0xc0,0xeb,4}},
 {"M1-ADM",0x86B590,18,18,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xda}},
 {"M1-PROP",0x4C9170,16,16,{0x48,0x8b,0xc4,0x4c,0x89,0x40,0x18,0x89,0x50,0x10,0x53,0x55,0x56,0x57,0x41,0x55}},
 {"M1-DESC",0x6A5DE0,18,9,{0x48,0x83,0xec,0x28,0xe8,0x47,0xf0,0x98,0xff,0x84,0xc0,0x75,0x74,0x48,0x89,0x5c,0x24,0x30}},
 {"M1-PALLOC",0x69D2C0,22,5,{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xfa,0x8b,0xd1,0x48,0x8b,0x0d,0x52,0x37,0x7e,0x00}},
 {"M1-MODE",0x866570,17,6,{0x40,0x55,0x48,0x83,0xec,0x30,0x8b,0xe9,0xf6,0xc1,0x04,0x0f,0x84,0xc3,0x01,0x00,0x00}},
 {"M1-WINIT",0x88C540,18,18,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30,0x49,0x8b,0xf0}},
 {"M1-PROTO",0x86ED80,16,16,{0x48,0x63,0x81,0xa8,0x90,0x00,0x00,0x41,0xb8,0xff,0xff,0xff,0xff,0x83,0xf8,0x0a}},
 {"M1-ASER",0x8B9770,20,20,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20}},
 {"M1-ADESER",0x8B9580,16,16,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57}},
 {"M1-USER",0x8ACD10,20,20,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20}},
 {"M1-UDESER",0x8ACA80,16,16,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57}},
 {"M1-APPLY",0x8671E0,16,10,{0x40,0x55,0x48,0x8d,0xac,0x24,0x70,0xec,0xff,0xff,0xb8,0x90,0x14,0x00,0x00,0xe8}},
 {"M1-PSER",0x8B8030,18,18,{0x40,0x53,0x56,0x48,0x83,0xec,0x28,0x41,0xb9,0x40,0x00,0x00,0x00,0x4c,0x89,0x7c,0x24,0x20}},
 {"M1-PDESER",0x8B6850,17,17,{0x48,0x8b,0xc4,0x57,0x41,0x55,0x48,0x81,0xec,0x58,0x04,0x00,0x00,0x48,0x89,0x58,0x08}},
 {"M1-ADV",0x88A590,16,7,{0x8b,0x02,0xff,0xc0,0x89,0x41,0x34,0xc3,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc}},
 {"M1-SPAWN",0x69E580,19,19,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x60,0xef,0xff,0xff}},
 {"M1-BIND",0x69E2A0,18,18,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x56,0x57,0x41,0x57,0x48,0x83,0xec,0x20}},
 {"M1-OOSLATCH",0x863CF0,19,7,{0x80,0x3d,0xf9,0x12,0x5b,0x00,0x00,0x0f,0xb6,0xd1,0x74,0x14,0x48,0x8b,0x0d,0x45,0x13,0x5b,0x00}},
 {"N4_stock",0x6a6fae,6,0,{0x0f,0x84,0x79,0xff,0xff,0xff}},
 {"N4_accept",0x6a6f2d,9,0,{0x80,0xbf,0xb0,0x0a,0,0,0,0x74,0x7e}},
 {"N4_reject",0x6a6fb4,5,0,{0x32,0xdb,0x0f,0xb6,0xc3}},
 {"validator_return",0x8944e1,4,0,{0x84,0xc0,0x74,0x41}},
 {"validator_frame",0x6a6c80,15,0,{0x40,0x53,0x57,0x41,0x55,0x48,0x83,0xec,0x20,0x83,0x39,5,0x48,0x8b,0xf9}},
 {"validator_call",0x8944d8,9,0,{0x48,0x8d,0x4d,0x90,0xe8,0x9f,0x27,0xe1,0xff}},
 {"coop_branch",0x6a6f99,9,0,{0x80,0xbf,0xc0,2,0,0,0,0x74,8}},
 {"solo_compare",0x6a6faa,4,0,{0x41,0x83,0xfd,1}},
};
const size_t h2_m1_manifest_count = sizeof h2_m1_manifest / sizeof h2_m1_manifest[0];
bool H2M1Verify(uintptr_t base, size_t size) {
    for (size_t i=0;i<h2_m1_manifest_count;i++) {
        const H2M1Site *s=&h2_m1_manifest[i];
        if (s->rva > size || s->size > size-s->rva ||
            !H2PrefixMatches((void *)(base+s->rva),s->expected,s->size)) return false;
    }
    return true;
}
bool H2M1CallerAllows(uint32_t caller,int state,int campaign,int requested) {
    return caller==h2_m1_manifest[N2].rva && state>=5 && state<=8 &&
           campaign>=0 && requested==2;
}
bool H2M1ScopeAllows(bool scope,uintptr_t options,uintptr_t frame,
                     uint32_t caller,unsigned type,unsigned coop) {
    return scope && frame>=0x70 && options==frame-0x70 &&
           caller==h2_m1_manifest[CALLER].rva && type==1 && coop==1;
}
bool H2M1ReadMode(void) { return H2ReadMode()==H2_MODE_COOP4; }

extern const unsigned char h2_m1_stub_begin[],h2_m1_stub_end[];
extern const unsigned char h2_m1_stub_helper[],h2_m1_stub_stock[],h2_m1_stub_accept[],h2_m1_stub_reject[];
size_t H2M1MakeStub(void *out,size_t cap,void *helper,uintptr_t stock,uintptr_t accept,uintptr_t reject) {
    size_t n=(uintptr_t)h2_m1_stub_end-(uintptr_t)h2_m1_stub_begin;
    if (!out || cap<n) return 0;
    memcpy(out,h2_m1_stub_begin,n);
    const unsigned char *labels[]={h2_m1_stub_helper,h2_m1_stub_stock,h2_m1_stub_accept,h2_m1_stub_reject};
    uintptr_t values[]={(uintptr_t)helper,stock,accept,reject};
    for (unsigned i=0;i<4;i++) memcpy((char *)out+(labels[i]-h2_m1_stub_begin),&values[i],8);
    return n;
}
bool H2M1Jump(uint8_t *out,uintptr_t from,uintptr_t to,size_t span) {
    int64_t delta=(int64_t)to-(int64_t)(from+5);
    if (!out || span<5 || delta<INT32_MIN || delta>INT32_MAX) return false;
    int32_t d=(int32_t)delta;
    memset(out,0x90,span); out[0]=0xe9; memcpy(out+1,&d,4); return true;
}
static uintptr_t g_base;
static size_t g_size;
static DWORD g_scope=TLS_OUT_OF_INDEXES;
static bool g_installed,g_no_eac,g_engine_unloaded;
static volatile LONG g_coop4;
static void *g_near;
static PRUNTIME_FUNCTION g_unwind;
static bool g_unwind_registered;
static HMODULE g_pin;
static volatile LONG g_hits[3];
typedef unsigned char (*Launch)(uintptr_t,uintptr_t,uintptr_t);
typedef uint64_t (*Setter)(uintptr_t,int);
static Launch g_launch;
static Setter g_setter;
typedef struct { uintptr_t session, caller; bool campaign; } Scope;
static bool read_at(uintptr_t p,void *out,size_t n) { return H2ObsRead(p,out,n); }
static int value32(uintptr_t p) { int v=-1; read_at(p,&v,4); return v; }
static int campaign(uintptr_t s) { int16_t v=-1; read_at(s+0x6bcc,&v,2); return v; }
static uint32_t caller_rva(uintptr_t p) { return p>=g_base && p-g_base<g_size ? (uint32_t)(p-g_base):UINT32_MAX; }
static volatile LONG g_trace_id;
static SRWLOCK diagnostic_lock=SRWLOCK_INIT;
static uint64_t diagnostic_hits[3],diagnostic_last[3];
static bool diagnostic_due(unsigned id) {
    AcquireSRWLockExclusive(&diagnostic_lock);
    uint64_t n=++diagnostic_hits[id];
    int due=H2ObsRate(n,GetTickCount64(),&diagnostic_last[id]);
    ReleaseSRWLockExclusive(&diagnostic_lock);
    return due!=0;
}
static void callchain(unsigned hook,LONG trace) {
    void *frames[24]; USHORT count=CaptureStackBackTrace(1,24,frames,NULL);
    for (USHORT i=0;i<count;i++) {
        MEMORY_BASIC_INFORMATION memory; wchar_t path[1024]; char name[128]="unknown";
        uintptr_t base=0;
        if (VirtualQuery(frames[i],&memory,sizeof memory)==sizeof memory) {
            base=(uintptr_t)memory.AllocationBase;
            DWORD n=GetModuleFileNameW((HMODULE)base,path,1024);
            if(n && n<1024) {
                const wchar_t *file=wcsrchr(path,L'\\'); file=file?file+1:path;
                size_t k=0; while(file[k] && k<sizeof name-1) {name[k]=file[k]<128?(char)file[k]:'_';k++;} name[k]=0;
            }
        }
        h2_log_event("{\"event\":\"hook_frame\",\"id\":\"N%u\",\"trace\":%ld,\"frame\":%u,\"module\":\"%s\",\"rva\":\"0x%llx\"}",
                     hook,trace,(unsigned)i,name,(unsigned long long)((uintptr_t)frames[i]-base));
    }
    h2_log_event("{\"event\":\"hook_frames\",\"id\":\"N%u\",\"trace\":%ld,\"count\":%u,\"minimum_three\":%s}",
                 hook,trace,(unsigned)count,count>=3?"true":"false");
}
static void hit(unsigned hook,uintptr_t caller,uintptr_t session,int count,bool scoped) {
    if (InterlockedIncrement(&g_hits[hook])!=1) return;
    h2_log_event("{\"event\":\"hook_first_hit\",\"id\":\"N%u\",\"caller_rva\":\"0x%x\","
                 "\"max_players\":%d,\"max_peers\":%d,\"peer_count\":%d,\"membership_count\":%d,"
                 "\"active_coop_count\":%d,\"scope\":%s}",hook==2?4:hook,caller_rva(caller),
                 session?value32(session+0x4968):-1,session?value32(session+0x4964):-1,
                 session?value32(session+0x9c):-1,session?value32(session+0x10d4):-1,count,scoped?"true":"false");
}
static unsigned char detour_launch(uintptr_t s,uintptr_t a,uintptr_t out) {
    DWORD keep=GetLastError();
    uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    Scope scope={s,caller,campaign(s)>=0};
    void *old=TlsGetValue(g_scope);
    hit(0,(uintptr_t)__builtin_return_address(0),s,-1,scope.campaign);
    TlsSetValue(g_scope,&scope);
    SetLastError(keep);
    unsigned char r=g_launch(s,a,out);
    keep=GetLastError();
    if(diagnostic_due(0)) h2_log_event("{\"event\":\"launch_result\",\"caller_rva\":\"0x%x\",\"result\":%u,\"membership_count\":%d}",
                 caller_rva(caller),(unsigned)r,value32(s+0x10d4));
    TlsSetValue(g_scope,old); SetLastError(keep);
    return r;
}
static uint64_t detour_setter(uintptr_t s,int requested) {
    DWORD keep=GetLastError(); uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    bool allowed=H2M1CallerAllows(caller_rva(caller),value32(s+0x90a8),campaign(s),requested);
    hit(1,caller,s,-1,allowed);
    bool report=diagnostic_due(1);
    LONG trace=InterlockedIncrement(&g_trace_id);
    int effective=g_coop4 && allowed?4:requested;
    if(report) h2_log_event("{\"event\":\"N1_hit\",\"trace\":%ld,\"caller_module\":\"%s\",\"caller_rva\":\"0x%x\","
                 "\"scope\":%s,\"caller_ok\":%s,\"state\":%d,\"campaign\":%d,\"requested\":%d,\"effective\":%d,"
                 "\"max_players\":%d,\"max_peers\":%d,\"peer_count\":%d,\"membership_count\":%d}",
                 trace,caller_rva(caller)==UINT32_MAX?"external":"halo2.dll",caller_rva(caller),allowed?"true":"false",caller_rva(caller)==h2_m1_manifest[N2].rva?"true":"false",
                 value32(s+0x90a8),campaign(s),requested,effective,value32(s+0x4968),value32(s+0x4964),
                 value32(s+0x9c),value32(s+0x10d4));
    if(report) callchain(1,trace);
    SetLastError(keep);
    return g_setter(s,effective);
}
static int gate(uintptr_t options,int count,uintptr_t caller,uintptr_t frame) {
    DWORD keep=GetLastError();
    Scope *s=TlsGetValue(g_scope);
    unsigned char coop=0; unsigned type=UINT_MAX;
    read_at(options,&type,4); read_at(options+0x2c0,&coop,1);
    bool allowed=H2M1ScopeAllows(s && s->campaign,options,frame,caller_rva(caller),type,coop);
    hit(2,caller,s?s->session:0,count,allowed);
    int result=g_coop4 && allowed ? (count>=2 && count<=4?1:2):0;
    const char *failed= !s?"no_N0_tls":!s->campaign?"not_campaign_session":
        caller_rva(caller)!=h2_m1_manifest[CALLER].rva?"validator_caller":
        frame<0x70||options!=frame-0x70?"options_frame":type!=1?"game_type":coop!=1?"coop_flag":"none";
    LONG trace=InterlockedIncrement(&g_trace_id);
    bool report=diagnostic_due(2);
    if(report) h2_log_event("{\"event\":\"N4_hit\",\"trace\":%ld,\"active_coop_count\":%d,\"scope\":%s,\"failed_condition\":\"%s\","
                 "\"decision\":\"%s\",\"validator_return_module\":\"%s\",\"validator_return_rva\":\"0x%x\","
                 "\"N0_caller_rva\":\"0x%x\",\"options\":\"0x%llx\",\"launch_frame\":\"0x%llx\","
                 "\"type\":%u,\"coop\":%u,\"session_campaign\":%d,\"session_state\":%d,"
                 "\"max_players\":%d,\"max_peers\":%d,\"peer_count\":%d,\"membership_count\":%d}",
                 trace,count,allowed?"true":"false",failed,result==1?"accept":result==2?"reject":"stock",
                 caller_rva(caller)!=UINT32_MAX?"halo2.dll":"external",caller_rva(caller),s?caller_rva(s->caller):UINT32_MAX,(unsigned long long)options,(unsigned long long)frame,
                 type,coop,s?campaign(s->session):-1,s?value32(s->session+0x90a8):-1,
                 s?value32(s->session+0x4968):-1,s?value32(s->session+0x4964):-1,
                 s?value32(s->session+0x9c):-1,s?value32(s->session+0x10d4):-1);
    if(report) callchain(4,trace);
    SetLastError(keep); return result;
}

/* A lock-free PEB loader-list read avoids taking the loader lock while other
   threads are suspended. Any malformed/unstable list fails closed. */
static bool eac_off(void) {
    PPEB peb=NtCurrentTeb()->ProcessEnvironmentBlock;
    PEB_LDR_DATA ldr;
    if (!read_at((uintptr_t)peb->Ldr,&ldr,sizeof ldr)) return false;
    uintptr_t head=(uintptr_t)&peb->Ldr->InMemoryOrderModuleList;
    uintptr_t next=(uintptr_t)ldr.InMemoryOrderModuleList.Flink;
    for (unsigned i=0;i<2048;i++) {
        if (next==head) return g_no_eac;
        LDR_DATA_TABLE_ENTRY entry;
        if (!read_at(next - offsetof(LDR_DATA_TABLE_ENTRY,InMemoryOrderLinks),&entry,sizeof entry)) return false;
        wchar_t name[1024]; size_t n=entry.FullDllName.Length;
        if (!n || n>=sizeof name || n%2 || !read_at((uintptr_t)entry.FullDllName.Buffer,name,n)) return false;
        name[n/2]=0;
        const wchar_t *base=wcsrchr(name,L'\\'); base=base?base+1:name;
        if (!_wcsicmp(base,L"EasyAntiCheat_x64.dll") || !_wcsicmp(base,L"EasyAntiCheat_EOS.dll")) return false;
        next=(uintptr_t)entry.InMemoryOrderLinks.Flink;
    }
    return false;
}
typedef struct { HANDLE h; DWORD id; bool suspended; } Thread;
static Thread threads[2048];
static size_t thread_count;
typedef LONG (NTAPI *LockLoader)(ULONG,ULONG *,ULONG_PTR *);
typedef LONG (NTAPI *UnlockLoader)(ULONG,ULONG_PTR);
static UnlockLoader unlock_loader;
static ULONG_PTR loader_cookie;
static bool loader_held;
#ifdef H2_M1_TEST
void (*h2_m1_test_freeze_callback)(unsigned);
#endif
static void thaw(void) {
    for (size_t i=thread_count;i>0;i--) {
        Thread *t=&threads[i-1];
        if (t->suspended) ResumeThread(t->h);
        CloseHandle(t->h);
    }
    thread_count=0;
    if(loader_held) {unlock_loader(0,loader_cookie);loader_held=false;}
}
/* Loader initialization serializes new user threads on this lock. Holding it
   through commit closes the gap after the last snapshot, including remote
   thread creation. Existing threads are suspended until two scans add none.
   Never allocate/log/call MinHook while the thread set is suspended. */
static bool freeze(void) {
    HMODULE nt=GetModuleHandleW(L"ntdll.dll");
    LockLoader acquire=(LockLoader)(void *)GetProcAddress(nt,"LdrLockLoaderLock");
    unlock_loader=(UnlockLoader)(void *)GetProcAddress(nt,"LdrUnlockLoaderLock");
    ULONG disposition=0;
    if(!acquire || !unlock_loader || acquire(0,&disposition,&loader_cookie)<0) return false;
    loader_held=true;
    unsigned stable=0;
    for(unsigned pass=0;pass<32;pass++) {
        size_t before=thread_count;
        HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snap==INVALID_HANDLE_VALUE) {thaw();return false;}
        THREADENTRY32 e={0};e.dwSize=sizeof e;
        bool ok=Thread32First(snap,&e)!=0;
#ifdef H2_M1_TEST
        if(h2_m1_test_freeze_callback) h2_m1_test_freeze_callback(pass);
#endif
        if(ok) do {
            if(e.th32OwnerProcessID!=GetCurrentProcessId() || e.th32ThreadID==GetCurrentThreadId()) continue;
            bool known=false;
            for(size_t i=0;i<thread_count;i++) if(threads[i].id==e.th32ThreadID) {known=true;break;}
            if(known) continue;
            if(thread_count==sizeof threads/sizeof threads[0]) {ok=false;break;}
            HANDLE h=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,e.th32ThreadID);
            if(!h) {ok=false;break;}
            Thread *t=&threads[thread_count++];*t=(Thread){h,e.th32ThreadID,false};
            if(SuspendThread(h)==(DWORD)-1) {ok=false;break;}
            t->suspended=true;
            CONTEXT c;memset(&c,0,sizeof c);c.ContextFlags=CONTEXT_CONTROL;
            if(!GetThreadContext(h,&c)) {ok=false;break;}
            for(size_t j=0;j<WRITE_COUNT;j++) {
                uintptr_t p=g_base+h2_m1_manifest[j].rva;
                if(c.Rip>=p && c.Rip<p+h2_m1_manifest[j].size) {ok=false;break;}
            }
            if(!ok) break;
        } while(Thread32Next(snap,&e));
        CloseHandle(snap);
        if(!ok) {thaw();return false;}
        stable=before==thread_count?stable+1:0;
        if(stable==2) return true;
    }
    thaw();return false;
}
static void *allocate_near(uintptr_t base) {
    SYSTEM_INFO si; GetSystemInfo(&si); uintptr_t gran=si.dwAllocationGranularity;
    uintptr_t center=base&~(gran-1);
    for (uintptr_t d=gran;d<0x70000000;d+=gran) {
        uintptr_t candidates[]={center+d,center>d?center-d:0};
        for (unsigned i=0;i<2;i++) if (candidates[i]) {
            void *p=VirtualAlloc((void *)candidates[i],4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if (p) return p;
        }
    }
    return NULL;
}
static void absolute_jump(uint8_t *p,void *to) { memcpy(p,"\xff\x25\0\0\0\0",6); memcpy(p+6,&to,8); }
extern const uint32_t h2_m1_unwind_steps[],h2_m1_unwind_steps_end[];
static bool register_unwind(uint8_t *buffer) {
    DWORD64 source_base=0;
    PRUNTIME_FUNCTION source=RtlLookupFunctionEntry(g_base+h2_m1_manifest[VALIDATOR].rva,&source_base,NULL);
    if (!source || source_base!=g_base) return false;
    DWORD64 site_base=0;
    PRUNTIME_FUNCTION site=RtlLookupFunctionEntry(g_base+h2_m1_manifest[N4].rva,&site_base,NULL);
    uint8_t header[4];RUNTIME_FUNCTION target;
    if(!site || site_base!=source_base || !H2ObsRead(site_base+site->UnwindData,header,4) ||
       !(header[0]&(UNW_FLAG_CHAININFO<<3)) ||
       !H2ObsRead(site_base+site->UnwindData+4+((header[2]+1)&~1u)*2,&target,sizeof target) ||
       memcmp(&target,source,sizeof target)) return false;
    uintptr_t origin=(uintptr_t)buffer<g_base?(uintptr_t)buffer:g_base;
    RUNTIME_FUNCTION chain={source->BeginAddress+(DWORD)(g_base-origin),
                            source->EndAddress+(DWORD)(g_base-origin),
                            source->UnwindData+(DWORD)(g_base-origin)};
    g_unwind=(PRUNTIME_FUNCTION)(void *)(buffer+1024);
    uint8_t *info=buffer+2048;
    unsigned count=0;
    size_t words=(size_t)(h2_m1_unwind_steps_end-h2_m1_unwind_steps);
    for(size_t i=0;i+3<words;i+=2) {
        uint32_t start=h2_m1_unwind_steps[i],end=h2_m1_unwind_steps[i+2],depth=h2_m1_unwind_steps[i+1];
        if(start==end) continue;
        if(count>=70 || info+24>buffer+4096) return false;
        g_unwind[count++]=(RUNTIME_FUNCTION){(DWORD)((uintptr_t)buffer+64+start-origin),
            (DWORD)((uintptr_t)buffer+64+end-origin),(DWORD)((uintptr_t)info-origin)};
        /* Chained to the validator's original unwind record: this stub was
           entered by JMP and therefore has no independent return address.
           Each stack-depth interval gets its own record, including restores. */
        memset(info,0,24); info[0]=1|(UNW_FLAG_CHAININFO<<3);
        unsigned slots=0;
        if(depth) {
            if(depth<=128) {slots=1;info[5]=(uint8_t)(((depth/8-1)<<4)|2);}
            else {slots=2;info[5]=1;uint16_t scaled=(uint16_t)(depth/8);memcpy(info+6,&scaled,2);}
        }
        info[2]=(uint8_t)slots;
        memcpy(info+4+((slots+1)&~1u)*2,&chain,sizeof chain);
        info+=24;
    }
    if (!RtlAddFunctionTable(g_unwind,count,origin)) return false;
    g_unwind_registered=true;
#ifdef H2_M1_TEST
    /* Exercise OS unwinding at every generated stack-depth interval. */
    for(size_t i=0;i+3<words;i+=2) {
        uint32_t start=h2_m1_unwind_steps[i],end=h2_m1_unwind_steps[i+2],depth=h2_m1_unwind_steps[i+1];
        if(start==end) continue;
        uint64_t stack[64]={0}; uintptr_t original=(uintptr_t)stack+depth;
        *(uint64_t *)(original+0x38)=0x1234567812345678ull;
        *(uint64_t *)(original+0x30)=0x1111;
        *(uint64_t *)(original+0x28)=0x2222;
        *(uint64_t *)(original+0x20)=0x3333;
        CONTEXT c; memset(&c,0,sizeof c); c.Rsp=(uintptr_t)stack;
        c.Rip=(uintptr_t)buffer+64+start;
        DWORD64 image_base=0,establisher=0; PVOID handler=NULL;
        PRUNTIME_FUNCTION f=RtlLookupFunctionEntry(c.Rip,&image_base,NULL);
        if(!f) return false;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,image_base,c.Rip,f,&c,&handler,&establisher,NULL);
        if(c.Rip!=0x1234567812345678ull || c.Rsp!=original+0x40 ||
           c.Rbx!=0x1111 || c.Rdi!=0x2222 || c.R13!=0x3333) return false;
    }
#endif
    return true;
}
static uint8_t replacements[WRITE_COUNT][32];
static DWORD protections[WRITE_COUNT];
static bool g_rollback_safe=true;
#ifdef H2_M1_TEST
int h2_m1_test_fail_after = -1;
void (*h2_m1_test_write_callback)(void);
#endif
static bool commit(void) {
    bool writable[WRITE_COUNT]={false}, written[WRITE_COUNT]={false}; bool ok=true;
    if (!H2M1Verify(g_base,g_size) || !eac_off() || !g_pin) return false;
    /* Snapshot original protections before changing any shared code page. */
    for (unsigned i=0;i<WRITE_COUNT;i++) {
        MEMORY_BASIC_INFORMATION m;
        if (VirtualQuery((void *)(g_base+h2_m1_manifest[i].rva),&m,sizeof m)!=sizeof m) return false;
        protections[i]=m.Protect;
    }
    /* Acquire every protection before the first byte is changed. */
    for (unsigned i=0;i<WRITE_COUNT;i++) {
        DWORD ignored;
        if (!VirtualProtect((void *)(g_base+h2_m1_manifest[i].rva),h2_m1_manifest[i].write_size,
                            PAGE_EXECUTE_READWRITE,&ignored)) {ok=false;break;}
        writable[i]=true;
    }
    if (ok && H2M1Verify(g_base,g_size) && eac_off()) {
        for (unsigned i=0;i<WRITE_COUNT;i++) {
            const H2M1Site *s=&h2_m1_manifest[i];
            /* Per-write expectation, including full MinHook stolen spans. */
            if (!g_pin || !eac_off() || !H2PrefixMatches((void *)(g_base+s->rva),s->expected,s->size)) {ok=false;break;}
#ifdef H2_M1_TEST
            if(i==0 && h2_m1_test_write_callback) {
                *(uint8_t *)(g_base+s->rva)=replacements[i][0];
                h2_m1_test_write_callback(); /* deliberately incomplete E9 fixture */
            }
#endif
            memcpy((void *)(g_base+s->rva),replacements[i],s->write_size);
            written[i]=true;
#ifdef H2_M1_TEST
            if (h2_m1_test_fail_after==(int)i) {ok=false;break;}
#endif
            if (!H2PrefixMatches((void *)(g_base+s->rva),replacements[i],s->write_size)) {ok=false;break;}
        }
    } else ok=false;
    if (!ok) for (unsigned i=0;i<WRITE_COUNT;i++) if (written[i]) {
        const H2M1Site *s=&h2_m1_manifest[i];
        memcpy((void *)(g_base+s->rva),s->expected,s->write_size);
    }
    bool restored=true;
    for (unsigned i=WRITE_COUNT;i>0;i--) if (writable[i-1]) {
        DWORD old;
        if (!VirtualProtect((void *)(g_base+h2_m1_manifest[i-1].rva),h2_m1_manifest[i-1].write_size,
                             protections[i-1],&old)) restored=false;
    }
    if (!FlushInstructionCache(GetCurrentProcess(),NULL,0)) restored=false;
    /* A protection/flush failure is fatal to commit; restore bytes while the
       same threads remain frozen, then restore each original protection. */
    if (!restored && ok) {
        for (unsigned i=0;i<WRITE_COUNT;i++) {
            DWORD old; const H2M1Site *s=&h2_m1_manifest[i];
            if (VirtualProtect((void *)(g_base+s->rva),s->write_size,PAGE_EXECUTE_READWRITE,&old)) {
                memcpy((void *)(g_base+s->rva),s->expected,s->write_size);
                VirtualProtect((void *)(g_base+s->rva),s->write_size,protections[i],&old);
            }
        }
        FlushInstructionCache(GetCurrentProcess(),NULL,0);
    }
    if (!ok || !restored) {
        g_rollback_safe=H2M1Verify(g_base,g_size);
        for (unsigned i=0;i<WRITE_COUNT;i++) {
            MEMORY_BASIC_INFORMATION m;
            if(VirtualQuery((void *)(g_base+h2_m1_manifest[i].rva),&m,sizeof m)!=sizeof m || m.Protect!=protections[i]) g_rollback_safe=false;
        }
    }
    return ok && restored;
}
bool H2M1Install(uintptr_t base,size_t size,bool coop4) {
    if (g_engine_unloaded) return false; /* restart required after unexpected unload */
    if (g_installed) return true;
    g_rollback_safe=true;
    if(!h2_log_ready()) {OutputDebugStringW(L"H2 Co-op 4: install refused without async log\n");return false;}
    const char *reason="expected_bytes";
    if (!H2M1Verify(base,size)) goto refused;
    g_base=base;g_size=size;g_coop4=false; g_no_eac=H2HasNoEacArgument(GetCommandLineW());
    reason="eac_or_launch"; if (!eac_off()) goto refused;
    reason="module_pin";
    HMODULE pin=NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,(LPCWSTR)base,&pin) || (uintptr_t)pin!=base) {
        if (pin) FreeLibrary(pin); goto refused;
    }
    g_pin=pin; /* held for process lifetime after successful installation */
    reason="tls"; g_scope=TlsAlloc(); if (g_scope==TLS_OUT_OF_INDEXES) goto failed;
    reason="near_allocation"; g_near=allocate_near(base); if (!g_near) goto failed;
    uint8_t *p=g_near;
    absolute_jump(p,(void *)detour_launch); absolute_jump(p+32,(void *)detour_setter);
    reason="stub";
    if (!H2M1MakeStub(p+64,4096-64,(void *)gate,base+h2_m1_manifest[STOCK].rva,
                      base+h2_m1_manifest[ACCEPT].rva,base+h2_m1_manifest[REJECT].rva)) goto failed;
    reason="stub_unwind"; if (!register_unwind(p)) goto failed;
    DWORD old; if (!VirtualProtect(p,4096,PAGE_EXECUTE_READ,&old) || !FlushInstructionCache(GetCurrentProcess(),p,4096)) goto failed;
    reason="minhook_initialize";
    MH_STATUS status=MH_Initialize();
    if (status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED) goto failed;
    reason="minhook_create_N0";
    if (MH_CreateHook((void *)(base+h2_m1_manifest[N0].rva),(void *)detour_launch,(void **)&g_launch)!=MH_OK) goto failed;
    reason="minhook_create_N1";
    if (MH_CreateHook((void *)(base+h2_m1_manifest[N1].rva),(void *)detour_setter,(void **)&g_setter)!=MH_OK) goto failed;
    /* Verify the generated trampolines replay precisely the reviewed spans. */
    reason="minhook_stolen_span";
    if (!H2PrefixMatches((void *)g_launch,h2_m1_manifest[N0].expected,5) ||
        !H2PrefixMatches((void *)g_setter,h2_m1_manifest[N1].expected,7)) goto failed;
    reason="rel32";
    if (!H2M1Jump(replacements[N0],base+h2_m1_manifest[N0].rva,(uintptr_t)p,5) ||
        !H2M1Jump(replacements[N1],base+h2_m1_manifest[N1].rva,(uintptr_t)p+32,7) ||
        !H2M1Jump(replacements[N4],base+h2_m1_manifest[N4].rva,(uintptr_t)p+64,8)) goto failed;
    memcpy(replacements[N2],h2_m1_manifest[N2].expected,5); replacements[N2][1]=coop4?4:1;
    memcpy(replacements[N3],h2_m1_manifest[N3].expected,3); replacements[N3][2]=coop4?4:2;
    reason="observation_prepare";
    if (!H2ObsPrepare(base,h2_m1_manifest+OBS_FIRST,18,replacements+OBS_FIRST)) goto failed;
    reason="quiesce"; if (!freeze()) goto failed;
    bool ok=commit();
    if(ok) InterlockedExchange(&g_coop4,coop4);
    thaw();
    reason="transaction"; if (!ok) goto failed;
    g_installed=true; H2ObsActivate(true);
    for (unsigned i=0;i<WRITE_COUNT;i++) if (coop4 || (i!=N2 && i!=N3)) h2_log_event("{\"event\":\"%s\",\"id\":\"%s\",\"rva\":\"0x%x\",\"bytes\":%u}",
        i==N0||i==N1||i==N4||i>=OBS_FIRST?"hook_installed":"patch_applied",h2_m1_manifest[i].id,h2_m1_manifest[i].rva,h2_m1_manifest[i].write_size);
    h2_log_event("{\"event\":\"m1_ready\",\"mode\":\"%s\",\"behavior_writes\":%u,\"pinned\":true}", coop4?"coop4":"observe",coop4?5:0);
    return true;
failed:
    if (!g_rollback_safe) {
        /* Never free a trampoline if restoring code/protections was uncertain. */
        g_coop4=false;
        h2_log_event("{\"event\":\"rollback\",\"reason\":\"restore_incomplete_resources_retained\",\"complete\":false}");
        goto refused;
    }
    /* We never call MH_ALL_HOOKS or uninitialize another owner's MinHook. */
    H2ObsRelease();
    if (g_setter) MH_RemoveHook((void *)(base+h2_m1_manifest[N1].rva));
    if (g_launch) MH_RemoveHook((void *)(base+h2_m1_manifest[N0].rva));
    g_setter=NULL; g_launch=NULL;
    if (g_unwind_registered) { RtlDeleteFunctionTable(g_unwind); g_unwind_registered=false; }
    if (g_near) { VirtualFree(g_near,0,MEM_RELEASE); g_near=NULL; }
    if (g_scope!=TLS_OUT_OF_INDEXES) { TlsFree(g_scope); g_scope=TLS_OUT_OF_INDEXES; }
    if (g_pin) { FreeLibrary(g_pin); g_pin=NULL; }
    h2_log_event("{\"event\":\"rollback\",\"reason\":\"%s\"}",reason);
refused:
    h2_log_event("{\"event\":\"refused\",\"reason\":\"m1_%s\"}",reason); return false;
}
/* Called after an actual unmap: never restore bytes or free retained hook
   resources through stale engine addresses. Re-entry requires a restart. */
void H2M1EngineUnloaded(void) {
    InterlockedExchange(&g_coop4,0);
    H2ObsActivate(false);
    g_installed=false;
    g_engine_unloaded=true;
    g_base=0;g_size=0;
    g_pin=NULL;
    h2_log_event("{\"event\":\"refused\",\"reason\":\"engine_unloaded_restart_required\",\"resources_retained\":true}");
}
#ifdef H2_M1_TEST
bool H2M1TestUnload(void) {
    g_installed=true;g_base=1;g_size=4096;
    H2M1EngineUnloaded();
    H2M1Poll();H2M1Revoke();
    return !g_installed && !g_base && !g_size && !H2M1Install(1,4096,false);
}
#endif
void H2M1Poll(void) { if(g_installed) H2ObsPoll(); }
void H2M1Stop(void) {
    H2ObsTotals();
    if (!g_near) return;
    h2_log_event_try("{\"event\":\"m1_hook_totals\",\"N0\":%ld,\"N1\":%ld,\"N4\":%ld}",g_hits[0],g_hits[1],g_hits[2]);
}
void H2M1Revoke(void) {
    InterlockedExchange(&g_coop4,0);
    H2ObsActivate(false);
    if (!g_installed) return;
    bool ok=freeze();
    if (ok) {
        /* Restoration is permitted after EAC appears. Never overwrite a
           foreign change, and retain all code/TLS for calls already inside. */
        for(unsigned i=0;i<WRITE_COUNT;i++) {
            const H2M1Site *s=&h2_m1_manifest[i];
            if(!H2PrefixMatches((void *)(g_base+s->rva),replacements[i],s->write_size)) {ok=false;break;}
        }
        bool writable[WRITE_COUNT]={false};
        if(ok) for(unsigned i=0;i<WRITE_COUNT;i++) {
            DWORD ignored;
            if(!VirtualProtect((void *)(g_base+h2_m1_manifest[i].rva),h2_m1_manifest[i].write_size,PAGE_EXECUTE_READWRITE,&ignored)) {ok=false;break;}
            writable[i]=true;
        }
        if(ok) for(unsigned i=0;i<WRITE_COUNT;i++) {
            const H2M1Site *s=&h2_m1_manifest[i];
            memcpy((void *)(g_base+s->rva),s->expected,s->write_size);
        }
        for(unsigned i=WRITE_COUNT;i>0;i--) if(writable[i-1]) {
            DWORD ignored;
            if(!VirtualProtect((void *)(g_base+h2_m1_manifest[i-1].rva),h2_m1_manifest[i-1].write_size,protections[i-1],&ignored)) ok=false;
        }
        if(!FlushInstructionCache(GetCurrentProcess(),NULL,0)) ok=false;
        ok=ok && H2M1Verify(g_base,g_size);
        thaw();
    }
    if(ok) g_installed=false;
    h2_log_event("{\"event\":\"rollback\",\"reason\":\"late_eac\",\"complete\":%s,\"resources_retained\":true}",ok?"true":"false");
    if(!ok) h2_log_event("{\"event\":\"refused\",\"reason\":\"m1_late_eac_restore_incomplete\"}");
}
#ifdef H2_M1_TEST
bool H2M1TestDiagnostics(void) {
    uint8_t *session=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,0x9100);
    if(!session) return false;
    *(int *)(session+0x90a8)=5;
    *(int16_t *)(session+0x6bcc)=0;
    *(int *)(session+0x4968)=2; *(int *)(session+0x4964)=1;
    *(int *)(session+0x9c)=1; *(int *)(session+0x10d4)=2;
    uint8_t options[0x1800]={0}; *(unsigned *)options=1;options[0x2c0]=1;
    Scope scope={(uintptr_t)session,g_base+h2_m1_manifest[CALLER].rva,true};
    TlsSetValue(g_scope,&scope); SetLastError(0x12345678);
    bool ok=gate((uintptr_t)options,3,g_base+h2_m1_manifest[CALLER].rva,(uintptr_t)options+0x70)==1;
    ok=ok && GetLastError()==0x12345678;
    ok=ok && gate((uintptr_t)options,5,g_base+h2_m1_manifest[CALLER].rva,(uintptr_t)options+0x70)==2;
    TlsSetValue(g_scope,NULL);
    ok=ok && gate((uintptr_t)options,3,g_base+h2_m1_manifest[CALLER].rva,(uintptr_t)options+0x70)==0;
    Setter hooked=(Setter)(g_base+h2_m1_manifest[N1].rva);
    SetLastError(0x12345678);
    ok=ok && hooked((uintptr_t)session,2)==1 && GetLastError()==0x12345678 && value32((uintptr_t)session+0x4968)==2;
    HeapFree(GetProcessHeap(),0,session);
    return ok;
}
#endif


