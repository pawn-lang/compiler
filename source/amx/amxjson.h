#ifndef AMXJSON_H_INCLUDED
#define AMXJSON_H_INCLUDED

#include "amx.h"

#ifdef __cplusplus
extern "C" {
#endif

int AMXEXPORT amx_JsonInit(AMX *amx);
int AMXEXPORT amx_JsonCleanup(AMX *amx);

#ifdef __cplusplus
}
#endif

#endif /* AMXJSON_H_INCLUDED */
