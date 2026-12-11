/* Production proxy compiled with a missing-real-DLL fixture, no game involved. */
#define H2_PROXY_MISSING_TEST
#include "../src/proxy/proxy.c"
#include <stdio.h>
#define CHECK(x) do {if(!(x)){printf("FAIL proxy failure line %d\n",__LINE__);return 1;}}while(0)
int main(void) {
    /* Before worker publication the same typed failures must be usable. */
    for(unsigned phase=0;phase<2;phase++) {
        if(phase) h2_ds_load();
        for(unsigned i=0;i<12;i++) {
            void *fn=h2_ds_resolve(i);void *out=(void *)1,*capture=(void *)2,*render=(void *)3;
            HRESULT hr=S_OK;
            if(i==0 || i==5 || i==10 || i==11) {
                hr=((HRESULT(WINAPI *)(const void *,void **,void *))fn)(NULL,&out,NULL);CHECK(!out);
            } else if(i==4) {
                hr=((HRESULT(WINAPI *)(const void *,const void *,void **))fn)(NULL,NULL,&out);CHECK(!out);
                CHECK(hr==CLASS_E_CLASSNOTAVAILABLE);
            } else if(i==9) {
                hr=((HRESULT(WINAPI *)(const void *,const void *,const void *,const void *,HWND,DWORD,void **,void **,void **,void *))fn)(NULL,NULL,NULL,NULL,NULL,0,&out,&capture,&render,NULL);
                CHECK(!out && !capture && !render);
            } else if(i==8) {
                unsigned char guid[16];memset(guid,0xff,16);
                hr=((HRESULT(WINAPI *)(const void *,void *))fn)(NULL,guid);
                for(unsigned j=0;j<16;j++) CHECK(!guid[j]);
            } else if(i==3) {CHECK(((HRESULT(WINAPI *)(void))fn)()==S_FALSE);continue;}
            else hr=((HRESULT(WINAPI *)(void *,void *))fn)(NULL,NULL);
            CHECK(FAILED(hr));
        }
    }
    puts("PASS proxy all 12 typed failure returns/out-pointers before worker and with missing real DLL");return 0;
}
