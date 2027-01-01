#ifndef AMXRT_H_INCLUDED
#define AMXRT_H_INCLUDED

#include "amx.h"

#ifdef __cplusplus
extern "C" {
#endif

int AMXEXPORT amx_RtInit(AMX *amx);
int AMXEXPORT amx_RtCleanup(AMX *amx);

/* Shared helpers for amxasync.c to create a VMHeap dynamic string from C buffer */
cell amx_RtCreateString(const char *s, size_t len);
size_t amx_RtMaxStringLen(void);

#ifdef __cplusplus
}
#endif

#endif /* AMXRT_H_INCLUDED */
