#include "utility_host.h"
#include <unistd.h>
bool utility_host_is_privileged(void) { return (geteuid() == 0); }
const char *utility_host_get_arch(void) { return "x86_64"; }

