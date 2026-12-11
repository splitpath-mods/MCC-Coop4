#define DllMain H2TestDllMain
#include "../src/h2/h2_coop4.c"
#undef DllMain
#include "../src/h2/runtime_state.c"
#define CHECK(x) do {if(!(x)){printf("FAIL runtime safety line %d\n",__LINE__);return 1;}}while(0)
static HANDLE held,release_lock;
static DWORD WINAPI hold_log(void *unused) {
    (void)unused;h2_log_test_lock(true);SetEvent(held);WaitForSingleObject(release_lock,5000);h2_log_test_lock(false);return 0;
}
int main(int argc,char **argv) {
    for(unsigned i=0;i<4;i++) for(unsigned j=0;j<4;j++) {
        const char *state=H2RuntimeState(exe_hashes[i],xml_hashes[j]);
        CHECK((strcmp(state,"unsupported_or_mixed")!=0)==(i==j));
        CHECK(H2RuntimeModeAllowed(state,false)==(i==j));
        CHECK(H2RuntimeModeAllowed(state,true)==(i==j && i>=2));
    }
    CHECK(!strcmp(H2RuntimeState("unknown",xml_hashes[2]),"unsupported_or_mixed"));
    unsigned char *fake=VirtualAlloc(NULL,0x514000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);CHECK(fake);
    const char *states[]={"stock","CE","H2","CE+H2"};
    for(unsigned state=0;state<4;state++) {
        for(unsigned k=0;k<6;k++) fake[owned_rvas[k]]=k<3?((state&1)?0x74:0x76):((state&2)?4:2);
        CHECK(runtime_bytes_match((uintptr_t)fake,states[state]));
        for(unsigned k=0;k<6;k++) {
            fake[owned_rvas[k]]^=1;CHECK(!runtime_bytes_match((uintptr_t)fake,states[state]));fake[owned_rvas[k]]^=1;
        }
    }
    CHECK(VirtualFree(fake,0,MEM_RELEASE));
    CHECK(h2_log_open_at(L"build\\release\\safety-diagnostics",L"safety"));CHECK(h2_log_ready());
    held=CreateEventW(NULL,TRUE,FALSE,NULL);release_lock=CreateEventW(NULL,TRUE,FALSE,NULL);
    HANDLE owner=CreateThread(NULL,0,hold_log,NULL,0,NULL);CHECK(owner);
    CHECK(WaitForSingleObject(held,2000)==WAIT_OBJECT_0);
    EXCEPTION_RECORD er={0};CONTEXT ctx={0};EXCEPTION_POINTERS ep={&er,&ctx};er.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
    ULONGLONG start=GetTickCount64();
    CHECK(h2_on_exception(&ep)==EXCEPTION_CONTINUE_SEARCH);
    CHECK(H2TestDllMain(NULL,DLL_PROCESS_DETACH,(void *)1));
    CHECK(GetTickCount64()-start<1000);
    SetEvent(release_lock);CHECK(WaitForSingleObject(owner,2000)==WAIT_OBJECT_0);
    CloseHandle(owner);CloseHandle(held);CloseHandle(release_lock);h2_log_close();
    puts("PASS production VEH and DETACH return with log lock held by another thread");
    g_halo2_base=1;g_halo2_size=4096;g_halo2_verified=true;
    h2_handle_unload(1);
    CHECK(!g_halo2_base && !g_halo2_size && !g_halo2_verified && g_halo2_terminal);
    h2_handle_load(1,4096); /* invalid address: terminal state must return before inspection */
    CHECK(!g_halo2_base);
    puts("PASS engine unload is terminal; subsequent load records cannot inspect engine memory");
    /* Missing/off mode exits before diagnostics, even if loaded directly. */
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",L"build\\release\\missing-runtime-config"));
    g_shutdown=0;h2_worker(NULL);
    CHECK(!h2_log_ready() && !g_notify_registered && g_modules[0].base==0);
    puts("PASS directly loaded off runtime does no diagnostic or engine work");
    /* An observe config with Logs blocked by a regular file reaches the
       log-open failure path and still installs no handlers or hooks. */
    CreateDirectoryW(L"build\\release\\safety-state",NULL);
    CreateDirectoryW(L"build\\release\\safety-state\\MccCoopResearch",NULL);
    CreateDirectoryW(L"build\\release\\safety-state\\MccCoopResearch\\H2",NULL);
    const wchar_t *cfg=L"build\\release\\safety-state\\MccCoopResearch\\H2\\h2coop4.cfg";
    const wchar_t *blocked=L"build\\release\\safety-state\\MccCoopResearch\\H2\\Logs";
    HANDLE f=CreateFileW(cfg,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL);CHECK(f!=INVALID_HANDLE_VALUE);
    DWORD written=0;CHECK(WriteFile(f,"mode=observe",12,&written,NULL));CloseHandle(f);
    HANDLE block=CreateFileW(blocked,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL);CHECK(block!=INVALID_HANDLE_VALUE);CloseHandle(block);
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",L"build\\release\\safety-state"));
    HMODULE engine=NULL;
    if(argc>1 && strcmp(argv[1],"-no-eac")) {engine=LoadLibraryExA(argv[1],NULL,DONT_RESOLVE_DLL_REFERENCES);CHECK(engine);}
    g_shutdown=0;h2_worker(NULL);
    CHECK(!h2_log_ready() && !g_notify_registered && g_modules[0].base==0);
    if(engine) {CHECK(H2M1Verify((uintptr_t)engine,0x3000000));FreeLibrary(engine);}
    DeleteFileW(blocked);DeleteFileW(cfg);
    puts("PASS log-open failure leaves real mapped stock image unchanged and no diagnostic handlers/notifications installed");
    puts("PASS runtime classifier accepts exactly stock/CE/H2/CE+H2 matched exe/XML states; rejects mixed/unknown");return 0;
}
