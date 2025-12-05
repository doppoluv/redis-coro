#include "coroutine_pool.h"
#include <stdio.h>

cor_queue_t *cor_queue_create(void);

int cor_join(coro_t *target) {
    coro_t *current = current_coro;

    if (!current) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!target) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (target == current) {
        return CORO_ERROR_SELF_JOIN;
    }

    if (target->state == CORO_EXITED) {
        return CORO_SUCCESS;
    }

    if (target->detached) {
        return CORO_ERROR_DETACHED;
    }

    if (!target->join_waiters) {
        target->join_waiters = cor_queue_create();
        if (!target->join_waiters) {
            return CORO_ERROR_NO_MEMORY;
        }
    }

    cor_queue_push(target->join_waiters, current);
    current->state = CORO_WAITING;

    sched(current);

    return CORO_SUCCESS;
}

int cor_detach(coro_t *coro) {
    if (!coro) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (coro->detached) {
        return CORO_ERROR_ALREADY_JOINED;
    }

    coro->detached = 1;
    return CORO_SUCCESS;
}