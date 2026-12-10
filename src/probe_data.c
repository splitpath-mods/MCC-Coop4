#include "probe_data.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <string.h>

static uint16_t read16(const uint8_t *p) { uint16_t x; memcpy(&x,p,sizeof x); return x; }
static uint32_t read32(const uint8_t *p) { uint32_t x; memcpy(&x,p,sizeof x); return x; }
static uint64_t read64(const uint8_t *p) { uint64_t x; memcpy(&x,p,sizeof x); return x; }

bool H2HasNoEacArgument(const wchar_t *command_line) {
    if (!command_line) return false;
    int count=0;
    wchar_t **args=CommandLineToArgvW(command_line,&count);
    if (!args) return false;
    bool found=false;
    for (int i=1;i<count;i++) if (_wcsicmp(args[i],L"-no-eac")==0) { found=true; break; }
    LocalFree(args);
    return found;
}

bool H2Decode(const uint8_t *bytes, size_t size, H2Observation *out) {
    if (!bytes || !out || size < H2_SNAPSHOT_BYTES) return false;
    memset(out,0,sizeof *out);
    out->raw_mode=read32(bytes);
    out->raw_flag_2c0=bytes[0x2c0];
    for (unsigned i=0;i<H2_RECORD_COUNT;i++) {
        const uint8_t *record=bytes+H2_RECORD_BASE+i*H2_RECORD_STRIDE;
        out->present[i]=record[0]!=0;
        if (!out->present[i]) continue;
        out->active_records++;
        out->local_index[i]=read16(record+2);
        out->invalid_local_indices+=out->local_index[i]>3;
        out->owner_id_nonzero[i]=read64(record+8)!=0;
        out->opaque_id_nonzero[i]=read64(record+16)!=0;
    }
    return true;
}

bool H2PrefixMatches(const void *address, const uint8_t *expected, size_t count) {
    uint8_t bytes[64]; SIZE_T actual=0;
    return address && expected && count>0 && count<=sizeof bytes &&
        ReadProcessMemory(GetCurrentProcess(),address,bytes,count,&actual) &&
        actual==count && memcmp(bytes,expected,count)==0;
}

bool H2HashFile(const wchar_t *path, char output[65]) {
    BCRYPT_ALG_HANDLE algorithm=NULL; BCRYPT_HASH_HANDLE hash=NULL;
    HANDLE file=INVALID_HANDLE_VALUE;
    unsigned char *object=NULL; unsigned char digest[32],buffer[65536];
    DWORD object_bytes=0,returned=0,read_bytes=0; bool ok=false;
    if (!path || !output) return false;
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0) goto done;
    if (BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,(PUCHAR)&object_bytes,sizeof object_bytes,&returned,0)<0) goto done;
    object=HeapAlloc(GetProcessHeap(),0,object_bytes);
    if (!object || BCryptCreateHash(algorithm,&hash,object,object_bytes,NULL,0,0)<0) goto done;
    file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if (file==INVALID_HANDLE_VALUE) goto done;
    for (;;) {
        if (!ReadFile(file,buffer,sizeof buffer,&read_bytes,NULL)) goto done;
        if (!read_bytes) break;
        if (BCryptHashData(hash,buffer,read_bytes,0)<0) goto done;
    }
    if (BCryptFinishHash(hash,digest,sizeof digest,0)<0) goto done;
    static const char hex[]="0123456789abcdef";
    for (unsigned i=0;i<sizeof digest;i++) { output[2*i]=hex[digest[i]>>4]; output[2*i+1]=hex[digest[i]&15]; }
    output[64]=0; ok=true;
done:
    if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    if (hash) BCryptDestroyHash(hash);
    if (object) HeapFree(GetProcessHeap(),0,object);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    return ok;
}
