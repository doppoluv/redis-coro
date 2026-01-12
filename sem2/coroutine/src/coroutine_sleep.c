#include "coroutine_pool.h"
#include <sys/time.h>
#include <stdint.h>

uint64_t get_current_time_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
}

int cor_sleep_ms(unsigned int ms) {
    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!coro->sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro->wake_time = get_current_time_ms() + ms;
    coro->state = CORO_SLEEPING;

    sched(coro);

    return CORO_SUCCESS;
}

int cor_process_sleeping(coro_sched_t *sched) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    uint64_t now = get_current_time_ms();

    for (coro_t *coro = sched->all_coros; coro; coro = coro->next) {
        if (coro->state == CORO_SLEEPING && coro->wake_time <= now) {
            coro->state = CORO_READY;

            coro->ready_next = NULL;
            if (sched->ready_tail) {
                sched->ready_tail->ready_next = coro;
                sched->ready_tail = coro;
            } else {
                sched->ready_head = sched->ready_tail = coro;
            }
        }
    }

    return CORO_SUCCESS;
}
