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
#include <stdlib.h>

char **parse_depends(const char *depends);

utility_tri_pkg_dep_t **utility_tri_pkg_dep_parse(const char *depends) {
    char **parsed;
    int count = 0;
    int i;
    utility_tri_pkg_dep_t **res;

    if (!depends || depends[0] == '\0') return NULL;

    parsed = parse_depends(depends);
    if (!parsed) return NULL;

    while (parsed[count]) count++;

    res = (utility_tri_pkg_dep_t **)calloc((size_t)count + 1, sizeof(utility_tri_pkg_dep_t *));
    if (!res) {
        for (i = 0; i < count; i++) free(parsed[i]);
        free(parsed);
        return NULL;
    }

    for (i = 0; i < count; i++) {
        res[i] = (utility_tri_pkg_dep_t *)calloc(1, sizeof(utility_tri_pkg_dep_t));
        if (res[i]) {
            res[i]->package = parsed[i];
            res[i]->constraint = NULL;
        } else {
            free(parsed[i]);
        }
    }
    free(parsed);

    return res;
}

void utility_tri_pkg_dep_free(utility_tri_pkg_dep_t **deps) {
    int i;
    if (!deps) return;
    for (i = 0; deps[i]; i++) {
        if (deps[i]->package) free(deps[i]->package);
        if (deps[i]->constraint) free(deps[i]->constraint);
        free(deps[i]);
    }
    free(deps);
}
