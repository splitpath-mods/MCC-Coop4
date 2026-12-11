#include "h2/m1.h"
#include "h2/observation.h"
#include "../../third_party/minhook/src/hde/hde64.h"
#include "common/log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do {if (!(x)) {printf("FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
extern int h2_m1_test_fail_after;
extern bool H2M1TestDiagnostics(void);
extern bool H2ObsTestDetours(void);
extern void H2TestRun(void *,void *,int,uint64_t *);
extern void H2TestAccept(void),H2TestReject(void);
static bool scoped;
static int helper(uintptr_t options,int count,uintptr_t caller,uintptr_t frame) {
    CHECK(caller==0x8944e1);
    bool allow=H2M1ScopeAllows(scoped,options,frame,(uint32_t)caller,1,1);
    /* Deliberately trash every volatile integer/XMM register and flags. */
    __asm__ volatile("xor %%ecx,%%ecx; xor %%edx,%%edx; xor %%r8d,%%r8d; xor %%r9d,%%r9d; xor %%r10d,%%r10d; xor %%r11d,%%r11d; pxor %%xmm0,%%xmm0; pxor %%xmm1,%%xmm1; pxor %%xmm2,%%xmm2; pxor %%xmm3,%%xmm3; pxor %%xmm4,%%xmm4; pxor %%xmm5,%%xmm5" ::: "rcx","rdx","r8","r9","r10","r11","xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","cc");
    return allow?(count>=2 && count<=4?1:2):0;
}
static void abs_jump(uint8_t *p,void *fn) {memcpy(p,"\xff\x25\0\0\0\0",6);memcpy(p+6,&fn,8);}
static void stub_tests(void) {
    size_t size=0x900000;
    uint8_t *image=VirtualAlloc(NULL,size,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);
    CHECK(image);
    for (size_t i=0;i<h2_m1_manifest_count;i++) {
        const H2M1Site *s=&h2_m1_manifest[i]; memcpy(image+s->rva,s->expected,s->size);
    }
    CHECK(H2M1Verify((uintptr_t)image,size));
    CHECK(!H2M1Verify((uintptr_t)image,0x800000));
    /* Every manifest byte is checked; mutation always refuses with no writes. */
    for (size_t i=0;i<h2_m1_manifest_count;i++) for (unsigned j=0;j<h2_m1_manifest[i].size;j++) {
        uint8_t *at=image+h2_m1_manifest[i].rva+j; *at^=0x80;
        CHECK(!H2M1Verify((uintptr_t)image,size));
        CHECK(!H2M1Install((uintptr_t)image,size,true));
        CHECK(*at==(uint8_t)(h2_m1_manifest[i].expected[j]^0x80));
        for (unsigned k=0;k<23;k++) if(k!=i) CHECK(!memcmp(image+h2_m1_manifest[k].rva,h2_m1_manifest[k].expected,h2_m1_manifest[k].size));
        *at^=0x80;
    }
    uint8_t *stub=image+0x1000;
    CHECK(!H2M1MakeStub(stub,1,(void *)helper,0,0,0));
    CHECK(H2M1MakeStub(stub,4000,(void *)helper,(uintptr_t)image+0x6a6fae,
                       (uintptr_t)image+0x6a6f2d,(uintptr_t)image+0x6a6fb4));
    CHECK(H2M1Jump(image+0x6a6fa2,(uintptr_t)image+0x6a6fa2,(uintptr_t)stub,8));
    abs_jump(image+0x6a6f2d,(void *)H2TestAccept);
    abs_jump(image+0x6a6fb4,(void *)H2TestReject);
    CHECK(FlushInstructionCache(GetCurrentProcess(),image,size));
    char options[0x1800]={0};
    for (int scope=0;scope<2;scope++) for (int count=1;count<=5;count++) {
        scoped=scope!=0;
        uint64_t r[28]={0}; H2TestRun(image+0x6a6fa2,options,count,r);
        CHECK(r[120/8]==(uint64_t)((scope?(count>=2&&count<=4):count==2)?1:2));
        CHECK(r[1]==(uint32_t)(count-2));
        uint64_t flags=count==2?0x44:(count<2?0x84:0);
        /* parity: positive 1/2/3 have odd/odd/even parity respectively */
        if(count==5) flags|=4;
        CHECK((r[0]&0x8c5)==flags);
        CHECK(r[2]==0x5555 && r[3]==0x6666 && r[4]==0x7777 && r[5]==0x8888);
        CHECK(r[6]==0x9999 && r[7]==0xaaaa && r[8]==0x1111 && r[9]==0x2222);
        CHECK(r[10]==(uintptr_t)options && r[11]==(uintptr_t)options+0x70 && r[12]==(unsigned)count);
        CHECK(r[13]==0x3333 && r[14]==0x4444);
        for (unsigned i=16;i<28;i++) CHECK(r[i]==UINT64_MAX);
    }
    for(int count=1;count<=5;count++) {
        scoped=true; options[0x2c0]=0;
        uint64_t r[28]={0}; H2TestRun(image+0x6a6f99,options,count,r);
        CHECK(r[15]==(uint64_t)(count==1?1:2));
        CHECK(r[1]==0x12345678);
    }
    CHECK(!H2M1Jump(stub,0x1000,0x100000000ull,8));
    VirtualFree(image,0,MEM_RELEASE);
    puts("PASS M1 executable N4 fixture: counts 1..5 scoped/unscoped, continuations, GPR/XMM/flags; every manifest byte refuses on mismatch");
}
static void filters(void) {
    for(int state=0;state<=10;state++) for(int campaign=-1;campaign<=1;campaign++)
    for(int request=1;request<=4;request++) for(int caller=0;caller<2;caller++) {
        CHECK(H2M1CallerAllows(caller?0x893ca9:0x893ca8,state,campaign,request)==
              (caller && state>=5 && state<=8 && campaign>=0 && request==2));
    }
    CHECK(H2M1ScopeAllows(true,0x1000,0x1070,0x8944e1,1,1));
    CHECK(!H2M1ScopeAllows(false,0x1000,0x1070,0x8944e1,1,1));
    CHECK(!H2M1ScopeAllows(true,0x1000,0x1071,0x8944e1,1,1));
    CHECK(!H2M1ScopeAllows(true,0x1000,0x1070,0x8944e0,1,1));
    CHECK(!H2M1ScopeAllows(true,0x1000,0x1070,0x8944e1,2,1));
    CHECK(!H2M1ScopeAllows(true,0x1000,0x1070,0x8944e1,1,0));
    puts("PASS M1 N1 caller/session/request and N4 options/frame/caller/type/co-op filters");
}
static void config_tests(void) {
    wchar_t prior[2048],root[MAX_PATH],path[MAX_PATH],research[MAX_PATH],h2[MAX_PATH];
    DWORD old=GetEnvironmentVariableW(L"LOCALAPPDATA",prior,2048);
    CHECK(GetTempPathW(MAX_PATH,root));
    size_t n=wcslen(root);
    CHECK(swprintf(root+n,MAX_PATH-n,L"h2-m1-mode-%lu",GetCurrentProcessId())>0);
    CHECK(CreateDirectoryW(root,NULL));
    CHECK(swprintf(research,MAX_PATH,L"%ls\\MccCoopResearch",root)>0);
    CHECK(CreateDirectoryW(research,NULL));
    CHECK(swprintf(h2,MAX_PATH,L"%ls\\H2",research)>0);
    CHECK(CreateDirectoryW(h2,NULL));
    CHECK(swprintf(path,MAX_PATH,L"%ls\\h2coop4.cfg",h2)>0);
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",root));
    CHECK(!H2M1ReadMode());
    const char *cases[]={"mode=observe","mode=coop4","mode=coop4\r\n","mode=coop4\nmode=observe", "mode=COOP4", "mode=coop4evil", " mode=coop4", ""};
    for(unsigned i=0;i<sizeof cases/sizeof cases[0];i++) {
        HANDLE f=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL); CHECK(f!=INVALID_HANDLE_VALUE);
        DWORD written=0; CHECK(WriteFile(f,cases[i],(DWORD)strlen(cases[i]),&written,NULL));CloseHandle(f);
        CHECK(H2M1ReadMode()==(i==1||i==2));
    }
    CHECK(DeleteFileW(path)); CHECK(RemoveDirectoryW(h2));CHECK(RemoveDirectoryW(research));CHECK(RemoveDirectoryW(root));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",old?prior:NULL));
    puts("PASS M1 strict mode file: missing/invalid/duplicate defaults off, exact coop4 opts in");
}
/* New threads created after the first snapshot and inside a deliberately
   split E9 write must never reach their application entry until thaw. */
extern void (*h2_m1_test_freeze_callback)(unsigned);
extern void (*h2_m1_test_write_callback)(void);
static HANDLE race_threads[2];static volatile LONG race_entered;
static DWORD WINAPI race_entry(void *unused) {(void)unused;InterlockedIncrement(&race_entered);return 0;}
static void race_snapshot(unsigned pass) {
    if(pass==0) {race_threads[0]=CreateThread(NULL,0,race_entry,NULL,0,NULL);CHECK(race_threads[0]);}
    CHECK(InterlockedCompareExchange(&race_entered,0,0)==0);
}
static void race_write(void) {
    race_threads[1]=CreateThread(NULL,0,race_entry,NULL,0,NULL);CHECK(race_threads[1]);
    Sleep(30);CHECK(InterlockedCompareExchange(&race_entered,0,0)==0);
}
extern bool H2M1TestUnload(void);
int main(int argc,char **argv) {
    filters(); config_tests(); stub_tests();
    unsigned char out[32]; memset(out,0x55,sizeof out);
    CHECK(!H2ObsRead(0,out,4)); CHECK(!H2ObsRead(1,out,4));
    CHECK(!H2ObsRead(UINTPTR_MAX-1,out,4)); CHECK(!H2ObsRead((uintptr_t)out,NULL,4));
    CHECK(H2ObsRead((uintptr_t)out,out,4));
    uint32_t owner=0; unsigned char object[0x144]={0};
    memcpy(object+0x140,"\x78\x56\x34\x12",4);
    CHECK(H2ObsObjectOwner((uintptr_t)object,&owner) && owner==0x12345678);
    CHECK(!H2ObsObjectOwner(0,&owner)); CHECK(!H2ObsObjectOwner(UINTPTR_MAX,&owner));
    unsigned char *bad=VirtualAlloc(NULL,8192,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE); CHECK(bad);
    DWORD prot; CHECK(VirtualProtect(bad+4096,4096,PAGE_NOACCESS,&prot));
    CHECK(!H2ObsRead((uintptr_t)bad+4094,out,4));
    CHECK(VirtualProtect(bad+4096,4096,PAGE_READWRITE|PAGE_GUARD,&prot));
    CHECK(!H2ObsRead((uintptr_t)bad+4096,out,4));
    CHECK(VirtualFree(bad,0,MEM_RELEASE));
    CHECK(!H2ObsRead((uintptr_t)bad,out,4));
    uint64_t last=0;
    for(unsigned i=1;i<=8;i++) CHECK(H2ObsRate(i,100,&last)==1);
    CHECK(H2ObsRate(9,5099,&last)==0); CHECK(H2ObsRate(10000,5100,&last)==2);
    CHECK(H2ObsRate(10001,5101,&last)==0); CHECK(H2ObsRate(10002,10100,&last)==2);
    for(unsigned i=5;i<23;i++) {
        const H2M1Site *site=&h2_m1_manifest[i]; unsigned span=0;
        while(span<site->write_size) {hde64s ins; unsigned n=hde64_disasm(site->expected+span,&ins); CHECK(n && !(ins.flags&F_ERROR));span+=n;}
        CHECK(span==site->write_size);
    }
    puts("PASS observation safe reader: NULL/overflow/unmapped/guard/cross-page; first-8/5s rate limit; every displaced span ends on instruction boundary");
    if(argc>1) {
        HMODULE image=LoadLibraryExA(argv[1],NULL,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(image); CHECK(H2M1Verify((uintptr_t)image,0x3000000));
        puts("PASS M1 complete manifest matches mapped stock halo2.dll");
        if(argc>3 && !strcmp(argv[3],"transaction")) {
            CHECK(h2_log_open_at(L"build\\release\\m1-diagnostics",L"m1"));
            for(int i=0;i<23;i++) {
                h2_m1_test_fail_after=i;
                CHECK(!H2M1Install((uintptr_t)image,0x3000000,true));
                CHECK(H2M1Verify((uintptr_t)image,0x3000000));
            }
            h2_m1_test_fail_after=-1;
            h2_m1_test_freeze_callback=race_snapshot;h2_m1_test_write_callback=race_write;
            CHECK(H2M1Install((uintptr_t)image,0x3000000,true));
            h2_m1_test_freeze_callback=NULL;h2_m1_test_write_callback=NULL;
            CHECK(WaitForMultipleObjects(2,race_threads,TRUE,5000)==WAIT_OBJECT_0);
            CHECK(race_entered==2);CloseHandle(race_threads[0]);CloseHandle(race_threads[1]);
            puts("PASS new threads after snapshot and during split E9 write enter only after thaw");
            CHECK(H2M1TestDiagnostics());
            CHECK(H2ObsTestDetours());
            puts("PASS all 18 installed observation detours: exact-once original, arguments including fifth stack argument, byte/dword results and LastError; bad-pointer diagnostics; tick throttling");
            for(unsigned i=0;i<23;i++) {
                const H2M1Site *s=&h2_m1_manifest[i];
                uint8_t *p=(uint8_t *)image+s->rva;
                if(i==2) CHECK(p[0]==0xba && p[1]==4);
                else if(i==3) CHECK(p[0]==0x83 && p[1]==0xf8 && p[2]==4);
                else CHECK(p[0]==0xe9);
            }
            FreeLibrary(image);
            CHECK(GetModuleHandleW(L"halo2.dll")==image);
            puts("PASS M1 stock-image transaction: failure after each of 23 writes rolls back all sites; full install/readback and module reference");
            H2M1Revoke(); CHECK(H2M1Verify((uintptr_t)image,0x3000000));
            puts("PASS M1 late-EAC revocation restores owned bytes and retains in-flight resources");
            H2M1Stop();h2_log_close();
            printf("M1 diagnostic process ID: %lu\n",GetCurrentProcessId());
            return 0;
        }
        FreeLibrary(image);
    }
    CHECK(H2M1TestUnload()); puts("PASS unload clears install state and rejects re-entry without engine access");
    return 0;
}
