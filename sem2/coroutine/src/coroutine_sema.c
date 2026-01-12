#include "coroutine_pool.h"
#include <stdio.h>

int cor_sem_init(cor_semaphore_t *s, int initial) {
    if (!s) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (initial < 0) {
        return CORO_ERROR_INVALID_ARG;
    }

    s->value = initial;
    s->waiters = cor_queue_create();

    if (!s->waiters) {
        return CORO_ERROR_NO_MEMORY;
    }

    return CORO_SUCCESS;
}

int cor_sem_wait(cor_semaphore_t *s) {
    if (!s) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!s->waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (s->value > 0) {
        s->value--;
        return CORO_SUCCESS;
    }

    // Если счётчик = 0, то ждём
    cor_queue_push(s->waiters, coro);

    coro->state = CORO_WAITING;

    sched(coro);

    return CORO_SUCCESS;
}

int cor_sem_trywait(cor_semaphore_t *s) {
    if (!s) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (s->value <= 0) {
        return CORO_ERROR_BUSY;
    }

    s->value--;
    return CORO_SUCCESS;
}

int cor_sem_post(cor_semaphore_t *s) {
    if (!s) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!s->waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!cor_queue_empty(s->waiters)) {
        // Будим первого из списка ожидающих
        coro_t *next = cor_queue_pop(s->waiters);
        if (!next) {
            return CORO_ERROR_SYSTEM;
        }

        next->state = CORO_READY;

        // Добавляем в очередь готовых корутин планировщика
        if (next->sched) {
            coro_t **tail = &next->sched->ready_tail;
            if (*tail) {
                (*tail)->ready_next = next;
            } else {
                next->sched->ready_head = next;
            }
            *tail = next;
            next->ready_next = NULL;
        }
    } else {
        s->value++;
    }

    return CORO_SUCCESS;
}

int cor_sem_destroy(cor_semaphore_t *s) {
    if (!s) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (s->waiters && !cor_queue_empty(s->waiters)) {
        return CORO_ERROR_BUSY;
    }

    if (s->waiters) {
        cor_queue_destroy(s->waiters);
        s->waiters = NULL;
    }

    return CORO_SUCCESS;
}