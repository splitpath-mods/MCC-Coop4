#ifndef H2_RUNTIME_STATE_H
#define H2_RUNTIME_STATE_H
#include <stdbool.h>
const char *H2RuntimeState(const char *exe,const char *xml);
bool H2RuntimeModeAllowed(const char *state,bool coop4);
bool H2RuntimeAllowed(bool coop4);
#endif
