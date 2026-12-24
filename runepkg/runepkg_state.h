/******************************************************************************
- Filename:    utility_state.h
- Author:      <michkochris@gmail.com>
- Date:        2026-03-04
- Description: Finite State Machine (FSM) transaction state definitions
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef OMNI_STATE_H
#define OMNI_STATE_H

#include "utility_portable.h"
#include "runepkg_config.h"
#include "utility_defensive.h"
#include "utility_matter.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef enum {
    UTILITY_STATE_IDLE = 0,
    UTILITY_STATE_PREPARING,
    UTILITY_STATE_FETCHING,
    UTILITY_STATE_VALIDATING,
    UTILITY_STATE_STAGING,
    UTILITY_STATE_COMMITTING,
    UTILITY_STATE_ROLLBACK,
    UTILITY_STATE_CLEANUP,
    UTILITY_STATE_FAILED
} omni_state_t;

typedef enum {
    UTILITY_ACTION_CREATE = 0,
    UTILITY_ACTION_OVERWRITE,
    UTILITY_ACTION_DELETE
} omni_journal_action_t;

#ifndef UTILITY_ACTION_CREATE
#define UTILITY_ACTION_CREATE UTILITY_ACTION_CREATE
#define UTILITY_ACTION_OVERWRITE UTILITY_ACTION_OVERWRITE
#define UTILITY_ACTION_DELETE UTILITY_ACTION_DELETE
#endif

typedef struct omni_journal_entry_t {
    omni_journal_action_t action;
    char target_path[PATH_MAX];
    char backup_path[PATH_MAX];
    struct omni_journal_entry_t *next;
} omni_journal_entry_t;

typedef struct omni_transaction_ctx_t {
    omni_state_t state;
    char package_name[256];
    char version[128];
    char staging_dir[PATH_MAX];
    char install_dir[PATH_MAX];
    char log_dir[PATH_MAX];
    char timestamp[32];
    omni_journal_entry_t *journal_head;
    int journal_count;
    int lock_fd;
    int sig_pipe[2];
    volatile sig_atomic_t abort_requested;
    int committed;
    int cleanup_enabled;
} omni_transaction_ctx_t;

int omni_fsm_init(omni_transaction_ctx_t *ctx, const char *pkg_name, const char *version);
const char *omni_state_to_string(omni_state_t state);
omni_state_t omni_fsm_transition(omni_transaction_ctx_t *ctx, omni_state_t next_state);
omni_state_t omni_execute_transaction(omni_transaction_ctx_t *ctx);

int step_prepare(omni_transaction_ctx_t *ctx);
int step_validate(omni_transaction_ctx_t *ctx);
int step_stage(omni_transaction_ctx_t *ctx);
int step_commit(omni_transaction_ctx_t *ctx);
int step_rollback(omni_transaction_ctx_t *ctx);
int step_cleanup(omni_transaction_ctx_t *ctx);

int omni_journal_record_create(omni_transaction_ctx_t *ctx, const char *target_path);
int omni_journal_record_overwrite(omni_transaction_ctx_t *ctx, const char *target_path, const char *backup_path);
int omni_journal_record_delete(omni_transaction_ctx_t *ctx, const char *target_path, const char *backup_path);
void omni_journal_free(omni_transaction_ctx_t *ctx);

void omni_fsm_install_signal_handlers(omni_transaction_ctx_t *ctx);
void omni_fsm_restore_signal_handlers(void);
void omni_fsm_check_signals(omni_transaction_ctx_t *ctx);

int omni_fsm_acquire_lock(omni_transaction_ctx_t *ctx);
void omni_fsm_release_lock(omni_transaction_ctx_t *ctx);

void omni_set_current_tx(omni_transaction_ctx_t *ctx);
omni_transaction_ctx_t *omni_get_current_tx(void);

int omni_fsm_recover_orphaned_transactions(void);
int omni_fsm_list_transactions(void);
int omni_fsm_inspect_transaction(const char *target);

typedef omni_transaction_ctx_t TransactionContext;
typedef omni_transaction_ctx_t utility_transaction_ctx_t;
typedef omni_state_t utility_state_t;

#define UTILITY_STATE_IDLE UTILITY_STATE_IDLE
#define UTILITY_STATE_PREPARING UTILITY_STATE_PREPARING
#define UTILITY_STATE_FETCHING UTILITY_STATE_FETCHING
#define UTILITY_STATE_VALIDATING UTILITY_STATE_VALIDATING
#define UTILITY_STATE_STAGING UTILITY_STATE_STAGING
#define UTILITY_STATE_COMMITTING UTILITY_STATE_COMMITTING
#define UTILITY_STATE_ROLLBACK UTILITY_STATE_ROLLBACK
#define UTILITY_STATE_CLEANUP UTILITY_STATE_CLEANUP
#define UTILITY_STATE_FAILED UTILITY_STATE_FAILED

#define utility_fsm_init omni_fsm_init
#define utility_fsm_transition omni_fsm_transition
#define utility_execute_transaction omni_execute_transaction
#define utility_journal_record_create omni_journal_record_create
#define utility_journal_record_overwrite omni_journal_record_overwrite
#define utility_journal_record_delete omni_journal_record_delete
#define utility_journal_free omni_journal_free
#define utility_fsm_acquire_lock omni_fsm_acquire_lock
#define utility_fsm_release_lock omni_fsm_release_lock
#define utility_set_current_tx omni_set_current_tx
#define utility_get_current_tx omni_get_current_tx
#define utility_fsm_recover_orphaned_transactions omni_fsm_recover_orphaned_transactions
#define utility_fsm_list_transactions omni_fsm_list_transactions
#define utility_fsm_inspect_transaction omni_fsm_inspect_transaction

#endif /* OMNI_STATE_H */
