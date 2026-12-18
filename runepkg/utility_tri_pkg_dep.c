/******************************************************************************
- Filename:    utility_tri_pkg_dep.c
- Author:      <michkochris@gmail.com>
- Date:        2025-01-05
- Description: Tri-Distro Dependency Parsing
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_tri_pkg.h"
#include "utility_utilities.h"
#include <string.h>

utility_tri_pkg_dep_t **utility_tri_pkg_dep_parse(const char *depends) {
    /* Basic stub wrapper around existing parser if it was here,
       otherwise simple implementation */
    (void)depends;
    return NULL;
}

void utility_tri_pkg_dep_free(utility_tri_pkg_dep_t **deps) {
    if (!deps) return;
    /* Stub for free */
}
