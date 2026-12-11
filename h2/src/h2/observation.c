/* Read-only M1 observations. No engine helper is called by a field reader. */
#include "h2/observation.h"
#include "common/log.h"
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <math.h>
#define COUNT 18
static uintptr_t base;
static const H2M1Site *sites;
static void *original[COUNT], *pages[COUNT];
static bool tables[COUNT];
static volatile LONG active;
static uint64_t poll_last[COUNT];
typedef struct { volatile LONG64 hits,last; } Counter;
static Counter counters[COUNT];
static uint64_t last_tick;
bool H2ObsRead(uintptr_t p,void *out,size_t n) {
    if(!out || !n || p<0x10000 || n>0x10000 || p>UINTPTR_MAX-n) return false;
    uintptr_t end=p+n, cursor=p;
    while(cursor<end) {
        MEMORY_BASIC_INFORMATION m;
        if(VirtualQuery((void *)cursor,&m,sizeof m)!=sizeof m || m.State!=MEM_COMMIT ||
           (m.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
           !(m.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) return false;
        uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;
        if(next<=cursor) return false;
        cursor=next<end?next:end;
    }
    SIZE_T got=0;
    return ReadProcessMemory(GetCurrentProcess(),(void *)p,out,n,&got) && got==n;
}
bool H2ObsObjectOwner(uintptr_t object,uint32_t *owner) {
    return object>=0x10000 && object<=UINTPTR_MAX-0x140 && H2ObsRead(object+0x140,owner,4);
}
static uintptr_t ptr(uintptr_t p) { uintptr_t v=0; H2ObsRead(p,&v,sizeof v); return v; }
static long long val(uintptr_t p,unsigned n) {
    uint64_t v=0; return H2ObsRead(p,&v,n)?(long long)v:-1;
}
static uintptr_t add(uintptr_t p,size_t off) { return p>=0x10000 && p<=UINTPTR_MAX-off?p+off:0; }
#define V(p,o,n) val(add(p,o),n)
int H2ObsRate(uint64_t hits,uint64_t now,uint64_t *last) {
    if(hits<=8) { *last=now; return 1; }
    if(now-*last>=5000) { *last=now; return 2; }
    return 0;
}
static uintptr_t global(size_t rva) { return ptr(add(base,rva)); }
static uintptr_t player(uint32_t index) {
    unsigned slot=index&0xffff;
    uintptr_t pool=global(0xe80a28),off=0;
    if(slot>=16 || !H2ObsRead(add(pool,0x48),&off,8) || !off || off>UINTPTR_MAX-pool) return 0;
    uintptr_t p=add(pool+off,slot*0x224);
    long long salt=V(p,0,2);
    if(salt<=0 || salt==65535 || (index>>16 && salt!=(index>>16))) return 0;
    return p;
}
static void descriptor(unsigned id,uintptr_t d,int slot) {
    h2_log_event("{\"event\":\"obs_descriptor\",\"id\":\"%s\",\"slot\":%d,\"active\":%lld,\"left\":%lld,\"user\":%lld,\"controller\":%lld,\"machine\":%lld,\"identity\":%lld}",
        sites[id].id,slot,V(d,0,1),V(d,1,1),V(d,2,2),V(d,4,4),V(d,8,8),V(d,16,8));
}
static void inputs(unsigned id,uintptr_t blocks,long long mask,unsigned count) {
    if(mask<0) return;
    for(unsigned i=0;i<count;i++) if((uint32_t)mask&(1u<<i)) {
        uintptr_t p=add(blocks,i*0x60);
        h2_log_event("{\"event\":\"obs_input\",\"id\":\"%s\",\"slot\":%u,\"controls\":%lld,\"action_flags\":%lld,\"pitch_bits\":%lld,\"throttle_x_bits\":%lld,\"throttle_y_bits\":%lld,\"trigger_bits\":%lld}",sites[id].id,i,V(p,0,8),V(p,0x20,4),V(p,0xc,4),V(p,0x10,4),V(p,0x14,4),V(p,0x18,4));
    }
}
static void details(unsigned id,uintptr_t a,uintptr_t b,uintptr_t c,uint64_t before) {
    if(id==0) {
        unsigned reserved=0,pending=0;
        for(unsigned i=0;i<16;i++) {reserved+=V(a,0x9658+i*0x20,1)==1;pending+=V(a,0x9659+i*0x20,1)==1;}
        h2_log_event("{\"event\":\"obs_admission\",\"state\":%lld,\"policy\":%lld,\"max_peers\":%lld,\"max_players\":%lld,\"peers\":%lld,\"players\":%lld,\"joining\":%lld,\"reserved\":%u,\"pending\":%u}",V(a,0x90a8,4),V(a,0x4960,4),V(a,0x4964,4),V(a,0x4968,4),V(a,0x9c,4),V(a,0x10d4,4),V(b,0,4),reserved,pending);
    } else if(id==1) {
        h2_log_event("{\"event\":\"obs_property\",\"vtable\":\"0x%llx\",\"key_source\":%lld,\"record_count\":%lld,\"record_count_before\":%llu,\"id_count\":%lld,\"property\":\"0x%llx\"}",(unsigned long long)ptr(a),V(a,0x28,4),V(a,0xf0,4),(unsigned long long)before,V(a,0x100,4),(unsigned long long)ptr(c));
        uintptr_t pairs=ptr(add(a,0xe8));long long count=V(a,0xf0,4);
        if(count>=0 && count<=256) for(unsigned i=0;i<(unsigned)count;i++) {
            uintptr_t pair=add(pairs,i*16);
            if(V(pair,0,4)!=(long long)(uint32_t)b) continue;
            uintptr_t rec=ptr(add(pair,8));
            h2_log_event("{\"event\":\"obs_property_record\",\"key\":%u,\"record\":\"0x%llx\",\"vtable\":\"0x%llx\",\"key_source\":%lld,\"property\":\"0x%llx\"}",(unsigned)b,(unsigned long long)rec,(unsigned long long)ptr(rec),V(rec,8,4),(unsigned long long)ptr(add(rec,0x40)));
            break;
        }
    } else if(id==2) {
        uintptr_t opt=global(0xe80a78);
        h2_log_event("{\"event\":\"obs_options\",\"machine_mask\":%lld,\"local_known\":%lld,\"local_machine\":%lld,\"players_total\":%lld}",V(opt,0xa2c,4),V(opt,0xab8,1),V(opt,0xab9,8),V(global(0xe80a20),0,4));
        for(int i=0;i<16;i++) descriptor(id,add(opt,0xac4+i*0xd4),i);
    } else if(id==3) descriptor(id,b,(int)a);
    else if(id>=4 && id<=6) {
        uintptr_t w=id==5?a:global(0x18a4338),o=global(0xe80a78);
        h2_log_event("{\"event\":\"obs_mode\",\"id\":\"%s\",\"sim_type\":%lld,\"world_mode\":%lld,\"state\":%lld,\"protocol\":%lld}",sites[id].id,V(w,0x10,4),V(o,0xc,1),V(a,0x90a8,4),V(a,0x4acc,4));
    } else if(id==7 || id==8) {
        h2_log_event("{\"event\":\"obs_actions\",\"id\":\"%s\",\"action\":%lld,\"update\":%lld,\"user_mask\":%lld,\"global_flags\":%lld,\"ack_start\":%lld,\"acks\":[%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld]}",sites[id].id,V(c,0,4),V(c,4,4),V(c,8,4),V(c,0x190,4),V(c,0x194,4),V(c,0x198,4),V(c,0x19c,4),V(c,0x1a0,4),V(c,0x1a4,4),V(c,0x1a8,4),V(c,0x1ac,4),V(c,0x1b0,4),V(c,0x1b4,4));
        inputs(id,add(c,0x10),V(c,8,4),4);
    } else if(id==9 || id==10 || id==14) {
        h2_log_event("{\"event\":\"obs_update\",\"id\":\"%s\",\"update\":%lld,\"flags\":%lld,\"player_mask\":%lld,\"verify_time\":%lld,\"verify_rng\":%lld,\"resolved_mask\":%lld,\"machine_mask\":%lld,\"prediction_mask\":%lld}",sites[id].id,V(b,0,4),V(b,4,2),V(b,8,4),V(b,0xd0,4),V(b,0xd4,4),id==14?V(b,0x700,4):-1,V(b,0xf4c,4),V(b,0xfd8,4));
        inputs(id,add(b,0x100),V(b,8,4),16);
        if(id==14) {
            char units[210]="";size_t used=0;
            for(unsigned i=0;i<16;i++) {
                int n=snprintf(units+used,sizeof units-used,"%s%lld",i?",":"",V(b,0x704+i*4,4));
                if(n<0 || (size_t)n>=sizeof units-used) break;
                used+=(size_t)n;
            }
            h2_log_event("{\"event\":\"obs_units\",\"update\":%lld,\"mask\":%lld,\"units\":[%s]}",V(b,0,4),V(b,0x700,4),units);
        }
    } else if(id==15 || id==16) {
        uintptr_t p=player((uint32_t)a);
        h2_log_event("{\"event\":\"obs_spawn\",\"id\":\"%s\",\"player\":%u,\"old_unit\":%llu,\"unit\":%lld,\"flags\":%lld,\"local_user\":%lld}",sites[id].id,(unsigned)a,(unsigned long long)c,V(p,0x2c,4),V(p,6,2),V(p,0x28,2));
    } else if(id==11 || id==17) {
        uintptr_t w=global(0x18a4338),s=global(0xe15048);
        h2_log_event("{\"event\":\"obs_apply_oos\",\"id\":\"%s\",\"sim_type\":%lld,\"next_update\":%lld,\"verify_latch\":%lld,\"oos\":%lld,\"det_failure\":%lld}",sites[id].id,V(w,0x10,4),V(w,0x34,4),V(w,0x38,1),V(s,0x499a,1),V(s,0x499b,1));
    } else if(id==12 || id==13) {
        h2_log_event("{\"event\":\"obs_parameters\",\"id\":\"%s\",\"update\":%lld,\"incremental\":%lld,\"mode\":%lld,\"max_peers\":%lld,\"max_players\":%lld,\"protocol\":%lld,\"machine_mask\":%lld,\"oos\":%lld,\"det_failure\":%lld,\"countdown_valid\":%lld,\"countdown_running\":%lld,\"countdown_timer\":%lld,\"delay_reason\":%lld}",sites[id].id,V(c,8,4),V(c,12,4),V(c,0x14,4),V(c,0x30,4),V(c,0x34,4),V(c,0x25c,4),V(c,0x111c,4),V(c,0x4d,1),V(c,0x4e,1),V(c,0x227c,1),V(c,0x227d,1),V(c,0x2280,4),V(c,0x2284,4));
        for(int i=0;i<16;i++) descriptor(id,add(c,0x11b4+i*0xd4),i);
    }
}
static void record(unsigned id,uintptr_t a,uintptr_t b,uintptr_t c,uint64_t result,uintptr_t caller,uint64_t before) {
    DWORD keep=GetLastError();
    if(!active) {SetLastError(keep);return;}
    Counter *q=&counters[id];
    uint64_t hits=(uint64_t)InterlockedIncrement64(&q->hits);
    LONG64 now=(LONG64)GetTickCount64(),last=InterlockedCompareExchange64(&q->last,0,0);
    int kind=hits<=8?1:0;
    if(!kind && now-last>=5000 && InterlockedCompareExchange64(&q->last,now,last)==last) kind=2;
    if(kind) {
        h2_log_event("{\"event\":\"%s\",\"id\":\"%s\",\"hits\":%llu,\"caller_rva\":\"0x%llx\",\"a\":\"0x%llx\",\"b\":\"0x%llx\",\"c\":\"0x%llx\",\"result\":%llu}",kind==1?"obs_hit":"obs_counter",sites[id].id,(unsigned long long)hits,(unsigned long long)(caller>=base && caller-base<0x3000000?caller-base:UINTPTR_MAX),(unsigned long long)a,(unsigned long long)b,(unsigned long long)c,(unsigned long long)result);
        details(id,a,b,c,before);
    }
    SetLastError(keep);
}
#define CALLER ((uintptr_t)__builtin_return_address(0))
/* Original is invoked exactly once. Read-side codecs are sampled after return;
   write-side codecs before invocation. LastError from the original is retained. */
static int admission(uintptr_t a,uintptr_t b) {int r=((int(*)(uintptr_t,uintptr_t))original[0])(a,b);record(0,a,b,0,(uint32_t)r,CALLER,0);return r;}
static int property(uintptr_t a,int b,uintptr_t c) {DWORD keep=GetLastError(); uint64_t before=(uint64_t)V(a,0xf0,4); SetLastError(keep); int r=((int(*)(uintptr_t,int,uintptr_t))original[1])(a,b,c);record(1,a,(uint32_t)b,c,(uint32_t)r,CALLER,before);return r;}
static void desc(void) {((void(*)(void))original[2])();record(2,0,0,0,0,CALLER,0);}
static uint32_t alloc_player(uint32_t a,uintptr_t b) {uint32_t r=((uint32_t(*)(uint32_t,uintptr_t))original[3])(a,b);record(3,a,b,0,r,CALLER,0);return r;}
static void mode(uint32_t a) {((void(*)(uint32_t))original[4])(a);record(4,a,0,0,0,CALLER,0);}
static void world(uintptr_t a,int b,uint64_t c,uint64_t d,uint64_t e) {((void(*)(uintptr_t,int,uint64_t,uint64_t,uint64_t))original[5])(a,b,c,d,e);record(5,a,(uint32_t)b,c,0,CALLER,0);}
static uint32_t proto(uintptr_t a) {uint32_t r=((uint32_t(*)(uintptr_t))original[6])(a);record(6,a,0,0,r,CALLER,0);return r;}
#define WRITE3(name,id) static void name(uintptr_t a,uintptr_t b,uintptr_t c) {record(id,a,b,c,0,CALLER,0);((void(*)(uintptr_t,uintptr_t,uintptr_t))original[id])(a,b,c);}
#define READ3(name,id) static unsigned char name(uintptr_t a,uintptr_t b,uintptr_t c) {unsigned char r=((unsigned char(*)(uintptr_t,uintptr_t,uintptr_t))original[id])(a,b,c);record(id,a,b,c,r,CALLER,0);return r;}
WRITE3(actions_write,7) READ3(actions_read,8)
static void update_write(uintptr_t a,uintptr_t b) {record(9,a,b,0,0,CALLER,0);((void(*)(uintptr_t,uintptr_t))original[9])(a,b);}
static unsigned char update_read(uintptr_t a,uintptr_t b) {unsigned char r=((unsigned char(*)(uintptr_t,uintptr_t))original[10])(a,b);record(10,a,b,0,r,CALLER,0);return r;}
static void apply(void) {((void(*)(void))original[11])();record(11,0,0,0,0,CALLER,0);}
WRITE3(parameters_write,12) READ3(parameters_read,13)
static void advance(uintptr_t a,uintptr_t b) {((void(*)(uintptr_t,uintptr_t))original[14])(a,b);record(14,a,b,0,0,CALLER,0);}
static unsigned char spawn(uint32_t a) {DWORD keep=GetLastError(); uint64_t old=(uint64_t)V(player(a),0x2c,4); SetLastError(keep); unsigned char r=((unsigned char(*)(uint32_t))original[15])(a);record(15,a,0,(uintptr_t)old,r,CALLER,0);return r;}
static void bind_unit(uint32_t a,uint32_t b) {DWORD keep=GetLastError(); uint64_t old=(uint64_t)V(player(a),0x2c,4); SetLastError(keep); ((void(*)(uint32_t,uint32_t))original[16])(a,b);record(16,a,b,(uintptr_t)old,0,CALLER,0);}
static void oos(unsigned char a) {((void(*)(unsigned char))original[17])(a);record(17,a,0,0,0,CALLER,0);}
static void *detours[COUNT]={(void *)admission,(void *)property,(void *)desc,(void *)alloc_player,(void *)mode,(void *)world,(void *)proto,(void *)actions_write,(void *)actions_read,(void *)update_write,(void *)update_read,(void *)apply,(void *)parameters_write,(void *)parameters_read,(void *)advance,(void *)spawn,(void *)bind_unit,(void *)oos};
static void absolute(uint8_t *p,void *to) {memcpy(p,"\xff\x25\0\0\0\0",6);memcpy(p+6,&to,8);}
bool H2ObsPrepare(uintptr_t image,const H2M1Site *manifest,size_t count,uint8_t replacement[][32]) {
    if(count!=COUNT) return false;
    base=image;sites=manifest;
    for(unsigned i=0;i<COUNT;i++) counters[i].last=GetTickCount64();
    SYSTEM_INFO si;GetSystemInfo(&si);
    for(unsigned i=0;i<COUNT;i++) {
        uint8_t *p=NULL;
        for(uintptr_t d=si.dwAllocationGranularity;d<0x60000000;d+=si.dwAllocationGranularity) {
            uintptr_t at=(base&~((uintptr_t)si.dwAllocationGranularity-1))+d;
            p=VirtualAlloc((void *)at,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(p) break;
        }
        if(!p) return false;
        pages[i]=p;original[i]=p+32;
        unsigned n=sites[i].write_size;
        memcpy(p+32,sites[i].expected,n);
        /* The only relative operands in these reviewed displaced spans. */
        if(i==2 || i==17) {
            unsigned off=i==2?5:2, end=i==2?9:7;int32_t old,rel;
            memcpy(&old,p+32+off,4);
            int64_t delta=(int64_t)(base+sites[i].rva+end)+(int64_t)old-(int64_t)((uintptr_t)p+32+end);
            if(delta<INT32_MIN || delta>INT32_MAX) return false;
            rel=(int32_t)delta;memcpy(p+32+off,&rel,4);
        }
        /* Complementary branches preserve every register and flag. Windows
           treats a bare tail E9 as an epilogue (skipping stack unwind), so the
           continuation uses JZ/JNZ to the same address instead. */
        for(unsigned branch=0;branch<2;branch++) {
            uint8_t *j=p+32+n+6*branch;
            int64_t delta=(int64_t)(base+sites[i].rva+n)-(int64_t)((uintptr_t)j+6);
            if(delta<INT32_MIN || delta>INT32_MAX) return false;
            int32_t rel=(int32_t)delta;j[0]=0x0f;j[1]=branch?0x85:0x84;memcpy(j+2,&rel,4);
        }
        if(!H2M1Jump(replacement[i],base+sites[i].rva,(uintptr_t)p,n)) return false;
        absolute(p,detours[i]);
        /* Preserve original prologue offsets for unwinding in the displaced
           code. Unexecuted unwind codes are ignored while inside the prologue.
           No original exception handler is installed for our tiny trampoline. */
        DWORD64 origin=0;PRUNTIME_FUNCTION source=RtlLookupFunctionEntry(base+sites[i].rva,&origin,NULL);
        uint8_t *info=p+128;
        memset(info,0,128);info[0]=1;
        if(source) {
            uint8_t header[4];
            if(origin!=base || !H2ObsRead(base+source->UnwindData,header,4) || (header[0]&7)!=1 || (header[0]>>3)&UNW_FLAG_CHAININFO) return false;
            unsigned len=4+2*((header[2]+1)&~1u);
            if(len>120 || !H2ObsRead(base+source->UnwindData,info,len)) return false;
            info[0]=1;
            unsigned src=0,dst=0; bool frame=false;
            while(src<header[2]) {
                unsigned op=info[5+2*src]&15, extra=info[5+2*src]>>4;
                unsigned slots=1+(op==1?(extra?2:1):(op==4||op==8?1:(op==5||op==9?2:0)));
                if(src+slots>header[2]) return false;
                if(info[4+2*src]<=n) {
                    if(op==3) frame=true;
                    memmove(info+4+2*dst,info+4+2*src,slots*2);dst+=slots;
                }
                src+=slots;
            }
            info[2]=(uint8_t)dst;
            if(info[1]>n) info[1]=(uint8_t)n;
            if(!frame) info[3]=0;
        }
        RUNTIME_FUNCTION *fn=(RUNTIME_FUNCTION *)(void *)(p+256);
        *fn=(RUNTIME_FUNCTION){32,32+n+12,128};
        if(!RtlAddFunctionTable(fn,1,(DWORD64)p)) return false;
        tables[i]=true;
        DWORD old;
        if(!VirtualProtect(p,4096,PAGE_EXECUTE_READ,&old) || !FlushInstructionCache(GetCurrentProcess(),p,4096)) return false;
    }
    return true;
}
void H2ObsRelease(void) {
    for(unsigned i=0;i<COUNT;i++) if(pages[i]) {
        if(tables[i]) RtlDeleteFunctionTable((PRUNTIME_FUNCTION)((char *)pages[i]+256));
        VirtualFree(pages[i],0,MEM_RELEASE);pages[i]=NULL;original[i]=NULL;tables[i]=false;
    }
}
void H2ObsActivate(bool enabled) {InterlockedExchange(&active,enabled);}
void H2ObsPoll(void) {
    if(!active) return;
    DWORD keep=GetLastError();uint64_t now=GetTickCount64();
    /* Worker owns poll_last. It never excludes a codec while reading memory
       or enqueueing diagnostic records. Codec hot paths only increment atomics
       unless one of the bounded synchronous snapshots is due (pointers may be
       stack buffers and cannot safely be deferred to this worker). */
    for(unsigned i=0;i<COUNT;i++) {
        if(now-poll_last[i]<5000) continue;
        poll_last[i]=now;
        h2_log_event("{\"event\":\"obs_counter\",\"id\":\"%s\",\"hits\":%llu}",
            sites[i].id,(unsigned long long)InterlockedCompareExchange64(&counters[i].hits,0,0));
    }
    if(now-last_tick>=1000) {
        last_tick=now;

        char players[650]="";size_t used=0;
        for(unsigned i=0;i<16;i++) {
            uintptr_t p=player(i);long long salt=V(p,0,2),unit=V(p,0x2c,4);
            if(salt<=0 || salt==65535 || unit<0) continue;
            int n=snprintf(players+used,sizeof players-used,"%s[%u,%lld,null,null]",used?",":"",i,unit);
            if(n<0 || (size_t)n>=sizeof players-used) break;
            used+=(size_t)n;
        }
        uintptr_t s=global(0xe15048),w=global(0x18a4338);
        h2_log_event("{\"event\":\"tick\",\"game_time\":%lld,\"update\":%lld,\"rng\":%lld,\"oos\":%lld,\"det_failure\":%lld,\"players\":[%s]}",V(global(0x15fe008),8,4),V(w,0x34,4),V(global(0xe80a50),0,4),V(s,0x499a,1),V(s,0x499b,1),players);
    }
    SetLastError(keep);
}
void H2ObsTotals(void) {
    if(!sites) return;
    for(unsigned i=0;i<COUNT;i++) h2_log_event_try("{\"event\":\"obs_total\",\"id\":\"%s\",\"hits\":%llu}",sites[i].id,(unsigned long long)InterlockedCompareExchange64(&counters[i].hits,0,0));
}

#ifdef H2_M1_TEST
static bool test_trampolines(void) {
    const unsigned depths[COUNT]={40,40,40,0,56,56,0,0,8,0,8,8,56,1128,0,56,56,0};
    for(unsigned i=0;i<COUNT;i++) {
        unsigned n=sites[i].write_size;uint8_t *code=original[i];
        for(unsigned j=0;j<n;j++) if(!((i==2 && j>=5 && j<9)||(i==17 && j>=2 && j<6)))
            if(code[j]!=sites[i].expected[j]) return false;
        if(i==2 || i==17) {
            unsigned off=i==2?5:2,end=i==2?9:7;int32_t old,rel;
            memcpy(&old,sites[i].expected+off,4);memcpy(&rel,code+off,4);
            if(base+sites[i].rva+end+old!=(uintptr_t)code+end+rel) return false;
        }
        for(unsigned branch=0;branch<2;branch++) {
            int32_t jump;memcpy(&jump,code+n+6*branch+2,4);
            if(code[n+6*branch]!=0x0f || code[n+6*branch+1]!=(branch?0x85:0x84) ||
               (uintptr_t)code+n+6*branch+6+jump!=base+sites[i].rva+n) return false;
        }
        uint64_t stack[2048]={0};uintptr_t initial=(uintptr_t)(stack+1024);
        CONTEXT c={0}; c.Rbx=0x1111;c.Rbp=0x2222;c.Rsi=0x3333;c.Rdi=0x4444;
        c.R12=0x5555;c.R13=0x6666;c.R14=0x7777;c.R15=0x8888;
        *(uint64_t *)initial=0x1234567812345678ull;
#define SAVE(off,reg) (*(uint64_t *)(initial+(off))=c.reg)
        switch(i) {
        case 0:SAVE(16,Rbx);SAVE(24,Rbp);SAVE(-8,Rdi);break;
        case 1:SAVE(-8,Rbx);SAVE(-16,Rbp);SAVE(-24,Rsi);SAVE(-32,Rdi);SAVE(-40,R13);break;
        case 3:SAVE(8,Rbx);break;
        case 4:SAVE(-8,Rbp);break;
        case 5:SAVE(8,Rbx);SAVE(16,Rsi);SAVE(-8,Rdi);break;
        case 7:case 9:SAVE(8,Rbx);SAVE(16,Rbp);SAVE(24,Rsi);SAVE(32,Rdi);break;
        case 8:case 10:SAVE(8,Rbx);SAVE(16,Rbp);SAVE(24,Rsi);SAVE(-8,Rdi);break;
        case 11:SAVE(-8,Rbp);c.Rbp=initial-8-0x1390;break;
        case 12:SAVE(-8,Rbx);SAVE(-16,Rsi);SAVE(-24,R15);break;
        case 13:SAVE(-8,Rdi);SAVE(-16,R13);SAVE(8,Rbx);break;
        case 15:SAVE(-8,Rbp);SAVE(-16,Rbx);SAVE(-24,Rsi);SAVE(-32,Rdi);SAVE(-40,R12);SAVE(-48,R14);SAVE(-56,R15);c.Rbp=initial-56-0x10a0;break;
        case 16:SAVE(16,Rbx);SAVE(24,Rbp);SAVE(-8,Rsi);SAVE(-16,Rdi);SAVE(-24,R15);break;
        }
#undef SAVE
        c.Rsp=initial-depths[i];c.Rip=(uintptr_t)code+n;
        CONTEXT saved=c;
        for(unsigned boundary=0;boundary<2;boundary++) {
        c=saved;c.Rip+=6*boundary;
        DWORD64 origin=0,establisher=0;PVOID handler=NULL;
        PRUNTIME_FUNCTION fn=RtlLookupFunctionEntry(c.Rip,&origin,NULL);
        if(!fn) return false;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,origin,c.Rip,fn,&c,&handler,&establisher,NULL);
        if(c.Rip!=0x1234567812345678ull || c.Rsp!=initial+8 || c.Rbx!=0x1111 || c.Rbp!=0x2222 ||
           c.Rsi!=0x3333 || c.Rdi!=0x4444 || c.R12!=0x5555 || c.R13!=0x6666 || c.R14!=0x7777 || c.R15!=0x8888) {
            printf("observation unwind failure %u rip %llx rsp delta %lld rbp %llx\n",i,c.Rip,(long long)(c.Rsp-initial),c.Rbp);return false;
        }
        }
    }
    puts("PASS observation original trampolines: displaced bytes, relocated call/RIP operand, continuation and OS unwind at every displaced prologue boundary");
    return true;
}
static unsigned test_calls;
static bool test_ok;
static uintptr_t test_a,test_b,test_c;
static void test_args(uintptr_t a,uintptr_t b,uintptr_t c) {
    test_calls++;test_ok=test_ok && a==test_a && b==test_b && c==test_c && GetLastError()==0x12345678;
    SetLastError(0x87654321);
}
static int fake_adm(uintptr_t a,uintptr_t b) {test_args(a,b,0);return -7;}
static int fake_prop(uintptr_t a,int b,uintptr_t c) {test_args(a,(uint32_t)b,c);return -9;}
static void fake_void(void) {test_args(0,0,0);}
static uint32_t fake_alloc(uint32_t a,uintptr_t b) {test_args(a,b,0);return 0xffffffff;}
static void fake_mode(uint32_t a) {test_args(a,0,0);}
static void fake_world(uintptr_t a,int b,uint64_t c,uint64_t d,uint64_t e) {test_args(a,(uint32_t)b,c);test_ok=test_ok && d==0x1122334455667788ull && e==0x8877665544332211ull;}
static uint32_t fake_proto(uintptr_t a) {test_args(a,0,0);return 0xfffffffe;}
static void fake_write3(uintptr_t a,uintptr_t b,uintptr_t c) {test_args(a,b,c);}
static unsigned char fake_read3(uintptr_t a,uintptr_t b,uintptr_t c) {test_args(a,b,c);return 0xa5;}
static void fake_write2(uintptr_t a,uintptr_t b) {test_args(a,b,0);}
static unsigned char fake_read2(uintptr_t a,uintptr_t b) {test_args(a,b,0);return 0x5a;}
static unsigned char fake_spawn(uint32_t a) {test_args(a,0,0);return 0xb6;}
static void fake_bind(uint32_t a,uint32_t b) {test_args(a,b,0);}
static void fake_oos(unsigned char a) {test_args(a,0,0);}
bool H2ObsTestDetours(void) {
    if(!test_trampolines()) return false;
    void *fakes[COUNT]={(void *)fake_adm,(void *)fake_prop,(void *)fake_void,(void *)fake_alloc,(void *)fake_mode,(void *)fake_world,(void *)fake_proto,(void *)fake_write3,(void *)fake_read3,(void *)fake_write2,(void *)fake_read2,(void *)fake_void,(void *)fake_write3,(void *)fake_read3,(void *)fake_write2,(void *)fake_spawn,(void *)fake_bind,(void *)fake_oos};
    test_ok=true;
    for(unsigned i=0;i<COUNT;i++) {
        void *saved=original[i];original[i]=fakes[i];
        void *fn=(void *)(base+sites[i].rva);
        test_a=0x1234;test_b=0x5678;test_c=0x9abc;
        if(i==2 || i==11) test_a=test_b=test_c=0;
        if(i==4 || i==6 || i==15 || i==17) test_b=test_c=0;
        if(i==0 || i==3 || i==9 || i==10 || i==14 || i==16) test_c=0;
        if(i==17) test_a=0xf3;
        test_calls=0;SetLastError(0x12345678);
        switch(i) {
        case 0:test_ok=test_ok && ((int(*)(uintptr_t,uintptr_t))fn)(test_a,test_b)==-7;break;
        case 1:test_ok=test_ok && ((int(*)(uintptr_t,int,uintptr_t))fn)(test_a,(int)test_b,test_c)==-9;break;
        case 2:case 11:((void(*)(void))fn)();break;
        case 3:test_ok=test_ok && ((uint32_t(*)(uint32_t,uintptr_t))fn)((uint32_t)test_a,test_b)==0xffffffff;break;
        case 4:((void(*)(uint32_t))fn)((uint32_t)test_a);break;
        case 5:((void(*)(uintptr_t,int,uint64_t,uint64_t,uint64_t))fn)(test_a,(int)test_b,test_c,0x1122334455667788ull,0x8877665544332211ull);break;
        case 6:test_ok=test_ok && ((uint32_t(*)(uintptr_t))fn)(test_a)==0xfffffffe;break;
        case 7:case 12:((void(*)(uintptr_t,uintptr_t,uintptr_t))fn)(test_a,test_b,test_c);break;
        case 8:case 13:test_ok=test_ok && ((unsigned char(*)(uintptr_t,uintptr_t,uintptr_t))fn)(test_a,test_b,test_c)==0xa5;break;
        case 9:case 14:((void(*)(uintptr_t,uintptr_t))fn)(test_a,test_b);break;
        case 10:test_ok=test_ok && ((unsigned char(*)(uintptr_t,uintptr_t))fn)(test_a,test_b)==0x5a;break;
        case 15:test_ok=test_ok && ((unsigned char(*)(uint32_t))fn)((uint32_t)test_a)==0xb6;break;
        case 16:((void(*)(uint32_t,uint32_t))fn)((uint32_t)test_a,(uint32_t)test_b);break;
        case 17:((void(*)(unsigned char))fn)((unsigned char)test_a);break;
        }
        test_ok=test_ok && test_calls==1 && GetLastError()==0x87654321;
        original[i]=saved;
        if(!test_ok) {printf("observation ABI failure %u calls %u error %lx\n",i,test_calls,GetLastError());return false;}
    }
    H2ObsPoll(); H2ObsPoll();
    /* Hold the diagnostic queue lock to represent a worker stalled enqueueing
       its poll. An unsampled codec must still advance without touching it. */
    LONG64 saved_hits=counters[7].hits,saved_last=counters[7].last;
    counters[7].hits=8;counters[7].last=(LONG64)GetTickCount64();
    h2_log_test_lock(true);ULONGLONG start=GetTickCount64();
    for(unsigned i=0;i<100000;i++) record(7,1,2,3,0,base,0);
    bool hot_ok=GetTickCount64()-start<1000 && counters[7].hits==100008;
    h2_log_test_lock(false);counters[7].hits=saved_hits;counters[7].last=saved_last;
    puts("PASS 100000 unsampled codec hits progress with worker log queue lock held");
    return test_ok && hot_ok;
}
#endif
