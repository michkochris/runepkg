/******************************************************************************
- Filename:    utility_state.h
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure C89 deterministic Finite State Machine engine
               (collision-free utility_sm_* API driving HTTP/1.1 & tri_pkg FSMs).
- LICENSE:     GPLv3
 ******************************************************************************/

#ifndef ARCH_UTILS_UTILITY_STATE_H
#define ARCH_UTILS_UTILITY_STATE_H

#include "utility_portable.h"
#include "utility_defensive.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UTILITY_SM_ANY_STATE (-1)
#define UTILITY_STATE_FAULT  (-2)

/* Optional transition guard: return 1 to allow transition, 0 to deny. */
typedef int (*utility_sm_guard_fn)(int from_state, int to_state, int event, void *ctx);

/* Optional transition hook invoked after state changes. */
typedef void (*utility_sm_on_transition_fn)(int from_state, int to_state, int event, void *ctx);

typedef struct {
    int                 from_state;
    int                 event;
    int                 to_state;
    utility_sm_guard_fn guard;
} utility_sm_rule_t;

typedef struct {
    int                         state;
    int                         prev_state;
    int                         error_code;
    unsigned long               transitions;
    const utility_sm_rule_t    *rules;
    size_t                      rule_count;
    utility_sm_on_transition_fn on_transition;
    void                       *ctx;
} utility_sm_t;

void utility_sm_init(
    utility_sm_t *sm,
    int initial_state,
    const utility_sm_rule_t *rules,
    size_t rule_count,
    utility_sm_on_transition_fn on_transition,
    void *ctx
);

void utility_sm_reset(utility_sm_t *sm, int initial_state);
int  utility_sm_state(const utility_sm_t *sm);
int  utility_sm_is_faulted(const utility_sm_t *sm);
void utility_sm_latch_fault(utility_sm_t *sm, int error_code);
int  utility_sm_can_step(const utility_sm_t *sm, int event);
utility_error_t utility_sm_step(utility_sm_t *sm, int event);
utility_error_t utility_sm_step_strict(utility_sm_t *sm, int event);
utility_error_t utility_sm_force_state(utility_sm_t *sm, int next_state, int event);
void utility_sm_fail(utility_sm_t *sm, int error_state, int error_code);

#ifdef __cplusplus
}
#endif

#endif /* ARCH_UTILS_UTILITY_STATE_H */
