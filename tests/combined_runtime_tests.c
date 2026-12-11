#include "../src/mcc_state.h"
#include "../h2/src/common/mode.h"
#include <stdio.h>
#define CHECK(x) do {if(!(x)){printf("FAIL combined policy line %d\n",__LINE__);return 1;}}while(0)
int main(void) {
    for(unsigned i=0;i<4;i++) CHECK(mcc_ce_allowed(mcc_exe_hashes[i])==(i==1 || i==3));
    CHECK(!mcc_ce_allowed("unknown"));
    const char *valid[]={"mode=off","mode=observe","mode=coop4"};
    for(unsigned i=0;i<3;i++) {
        char text[64];
        const char *tails[]={"","\n","\r\n"};
        for(unsigned j=0;j<3;j++) {
            snprintf(text,sizeof text,"%s%s",valid[i],tails[j]);
            CHECK(H2ParseMode(text,strlen(text))==(H2Mode)i);
        }
    }
    const char *invalid[]={"", "observe", "mode=OBSERVE", "mode=coop4 ", " mode=coop4", "mode=coop4\r",
        "mode=observe\n\n", "mode=coop4\nmode=off", "mode=off\nmode=coop4", "\xef\xbb\xbfmode=coop4", "mode=coop4evil"};
    for(unsigned i=0;i<sizeof invalid/sizeof invalid[0];i++) CHECK(H2ParseMode(invalid[i],strlen(invalid[i]))==H2_MODE_OFF);
    CHECK(H2ParseMode(NULL,0)==H2_MODE_OFF);
    CHECK(H2ParseMode("mode=coop4\0garbage",18)==H2_MODE_OFF);
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",L"build\\release\\missing-config-root"));
    CHECK(H2ReadMode()==H2_MODE_OFF);
    /* All input combinations, including an invalid enum, exercise the pure loader gate. */
    for(unsigned present=0;present<2;present++) for(unsigned mode=0;mode<4;mode++)
    for(unsigned arg=0;arg<2;arg++) for(unsigned eac=0;eac<2;eac++) {
        const char *decision=H2LoaderDecision(present,(H2Mode)mode,arg,eac);
        bool expected=present && (mode==1 || mode==2) && arg && !eac;
        CHECK((!strcmp(decision,"load"))==expected);
    }
    puts("PASS combined executable states, strict mode parser, missing file, all 32 loader decisions");
    return 0;
}
