/******************************************************************************
- Filename:    utility_nullmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Zero-external-binary rescue router and multi-call applet dispatcher for utility and arch-utils
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_NULLMATTER_H
#define UTILITY_NULLMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *sysroot;     /* Optional sysroot jail applied to applet paths */
    uint64_t    max_bytes;   /* Optional stream/copy bomb limit (0 = unlimited) */
    int         verbose;
} utility_nullmatter_ctx_t;

typedef int (*utility_applet_fn)(
    const utility_nullmatter_ctx_t *ctx,
    int                             argc,
    char                          **argv
);

typedef struct {
    const char       *name;
    const char       *summary;
    const char       *flags[16];
    int               flag_count;
    utility_applet_fn fn;
} utility_applet_desc_t;

/*
 * Returns 1 if utility_name is a registered built-in utility applet, 0 otherwise.
 */
int utility_nullmatter_is_applet(const char *utility_name);

/*
 * Retrieves the array of registered applet descriptors and total count.
 */
int utility_nullmatter_get_applets(const utility_applet_desc_t **out_applets);

/*
 * Retrieves valid command line flags for a specified utility applet.
 * Returns total flag count on success, or -1 if applet is unknown.
 */
int utility_nullmatter_get_applet_flags(
    const char   *utility_name,
    const char ***out_flags
);

/*
 * Dispatches utility_name with (argc, argv) where argv[0] is the utility name.
 * Returns standard POSIX exit code (0 on success, non-zero on error).
 */
int utility_nullmatter_dispatch(
    const utility_nullmatter_ctx_t *ctx,
    const char                     *utility_name,
    int                             argc,
    char                          **argv
);

/*
 * Prints the list of all registered clean-room applets to stdout.
 */
void utility_nullmatter_print_applets(void);

#define utility_nullmatter_is_applet utility_nullmatter_is_applet
#define utility_nullmatter_dispatch  utility_nullmatter_dispatch
#define utility_nullmatter_get_applets utility_nullmatter_get_applets

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_NULLMATTER_H */
