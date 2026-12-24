/******************************************************************************
- Filename:    utility_redmatter.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Emergency host/sysroot repair engine diagnosing broken/looping symlinks and corrupted dpkg status stanzas
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_REDMATTER_H
#define UTILITY_REDMATTER_H

#include "utility_matter.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int total_symlinks;
    int broken_symlinks;
    int looping_symlinks;
    int jail_escapes;
    int dpkg_status_present;
    int dpkg_status_repaired;
} utility_redmatter_report_t;

/*
 * Recursively scans sysroot for broken, looping, or jail-escaping symlinks
 * using utility_truematter_readlink_f (zero external find/readlink shellouts).
 */
utility_matter_status_t utility_redmatter_scan_symlinks(
    const char                 *sysroot,
    utility_redmatter_report_t *out_report,
    utility_matter_journal_fn   journal_fn,
    void                       *journal_ctx
);

/*
 * Audits <sysroot>/var/lib/dpkg/status for truncated or missing-Package-header
 * stanzas; if repair != 0, atomically rewrites a clean status file (backing up
 * the original to status.redmatter.bak) and ensures /var/lib/dpkg/info exists.
 */
utility_matter_status_t utility_redmatter_audit_dpkg_status(
    const char                 *sysroot,
    int                         repair,
    utility_redmatter_report_t *out_report
);

#ifdef __cplusplus
}
#endif

#endif /* UTILITY_REDMATTER_H */
