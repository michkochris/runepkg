/******************************************************************************
- Filename:    utility_state.c
- Author:      <michkochris@gmail.com>
- Date:        2026-12-19
- Description: Layer 0 pure C89 deterministic Finite State Machine engine.
- LICENSE:     GPLv3
 ******************************************************************************/

#include "utility_state.h"

void utility_sm_init(
    utility_sm_t *sm,
    int initial_state,
    const utility_sm_rule_t *rules,
    size_t rule_count,
    utility_sm_on_transition_fn on_transition,
    void *ctx
) {
    if (!sm) {
        return;
    }
    sm->state = initial_state;
    sm->prev_state = initial_state;
    sm->error_code = UTILITY_SUCCESS;
    sm->transitions = 0;
    sm->rules = rules;
    sm->rule_count = rule_count;
    sm->on_transition = on_transition;
    sm->ctx = ctx;
}

void utility_sm_reset(utility_sm_t *sm, int initial_state) {
    if (!sm) {
        return;
    }
    sm->state = initial_state;
    sm->prev_state = initial_state;
    sm->error_code = UTILITY_SUCCESS;
    sm->transitions = 0;
}

int utility_sm_state(const utility_sm_t *sm) {
    if (!sm) {
        return UTILITY_SM_ANY_STATE;
    }
    return sm->state;
}

int utility_sm_can_step(const utility_sm_t *sm, int event) {
    size_t i;

    if (!sm || !sm->rules) {
        return 0;
    }
    for (i = 0; i < sm->rule_count; i++) {
        const utility_sm_rule_t *r = &sm->rules[i];
        if ((r->from_state == sm->state || r->from_state == UTILITY_SM_ANY_STATE) &&
            r->event == event) {
            if (!r->guard || r->guard(sm->state, r->to_state, event, sm->ctx)) {
                return 1;
            }
        }
    }
    return 0;
}

utility_error_t utility_sm_step(utility_sm_t *sm, int event) {
    size_t i;

    if (!sm) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    if (!sm->rules) {
        return UTILITY_ERROR_INVALID_INPUT;
    }
    for (i = 0; i < sm->rule_count; i++) {
        const utility_sm_rule_t *r = &sm->rules[i];
        if ((r->from_state == sm->state || r->from_state == UTILITY_SM_ANY_STATE) &&
            r->event == event) {
            int old_state;
            if (r->guard && !r->guard(sm->state, r->to_state, event, sm->ctx)) {
                continue;
            }
            old_state = sm->state;
            sm->prev_state = old_state;
            sm->state = r->to_state;
            sm->transitions++;
            if (sm->on_transition) {
                sm->on_transition(old_state, r->to_state, event, sm->ctx);
            }
            return UTILITY_SUCCESS;
        }
    }
    return UTILITY_ERROR_INVALID_INPUT;
}

utility_error_t utility_sm_force_state(utility_sm_t *sm, int next_state, int event) {
    int old_state;

    if (!sm) {
        return UTILITY_ERROR_NULL_POINTER;
    }
    old_state = sm->state;
    sm->prev_state = old_state;
    sm->state = next_state;
    sm->transitions++;
    if (sm->on_transition) {
        sm->on_transition(old_state, next_state, event, sm->ctx);
    }
    return UTILITY_SUCCESS;
}

void utility_sm_fail(utility_sm_t *sm, int error_state, int error_code) {
    int old_state;

    if (!sm) {
        return;
    }
    old_state = sm->state;
    sm->prev_state = old_state;
    sm->state = error_state;
    sm->error_code = error_code;
    sm->transitions++;
    if (sm->on_transition) {
        sm->on_transition(old_state, error_state, error_code, sm->ctx);
    }
}
