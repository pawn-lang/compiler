#ifndef AMXASYNC_H_INCLUDED
#define AMXASYNC_H_INCLUDED

#include "amx.h"

#ifdef __cplusplus
extern "C" {
#endif

int AMXEXPORT amx_AsyncInit(AMX *amx);
int AMXEXPORT amx_AsyncCleanup(AMX *amx);
int amx_AsyncHasPending(void);
int amx_AsyncRun(AMX *amx, cell *root_ret, int initial_err, volatile int *stop_flag, void (*tick_cb)(AMX *), int (*has_ext_pending)(void));

#ifdef __cplusplus
}
#endif

#endif /* AMXASYNC_H_INCLUDED */
