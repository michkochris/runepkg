#ifndef UTILITY_HOST_H
#define UTILITY_HOST_H
#include "utility_portable.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool utility_host_is_privileged(void);
const char *utility_host_get_arch(void);
#ifdef __cplusplus
}
#endif
#endif
