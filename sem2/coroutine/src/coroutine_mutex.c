#include "coroutine_pool.h"
#include <stdio.h>

int cor_mutex_init(cor_mutex_t *m) {
    if (!m) {
        return CORO_ERROR_INVALID_ARG;
    }

    m->locked = 0;
    m->owner = NULL;
    m->waiters = cor_queue_create();

    if (!m->waiters) {
        return CORO_ERROR_NO_MEMORY;
    }

    return CORO_SUCCESS;
}

int cor_mutex_lock(cor_mutex_t *m) {
    if (!m) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();

    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!m->waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!m->locked) {
        // Если мьютекс свободен, то захватываем сразу
        m->locked = 1;
        m->owner = coro;
        return CORO_SUCCESS;
    }

    // Если мьютекс занят, то встаём в очередь
    cor_queue_push(m->waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);

    return CORO_SUCCESS;
}

// Захват мьютекса без ожидания (если не получается, то вернем -1)
int cor_mutex_trylock(cor_mutex_t *m) {
    if (!m) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!m->locked) {
        m->locked = 1;
        m->owner = coro;
        return CORO_SUCCESS;
    }

    return CORO_ERROR_BUSY;
}

int cor_mutex_unlock(cor_mutex_t *m) {
    if (!m) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();

    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (m->owner != coro) {
        return CORO_ERROR_PERMISSION_DENIED;
    }

    if (!m->waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!cor_queue_empty(m->waiters)) {
        // Передаем мьютекс первому из списка ожидающих
        coro_t *next = cor_queue_pop(m->waiters);
        if (!next) {
            return CORO_ERROR_SYSTEM;
        }

        m->owner = next;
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
        m->locked = 0;
        m->owner = NULL;
    }

    return CORO_SUCCESS;
}

int cor_mutex_destroy(cor_mutex_t *m) {
    if (!m) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (m->locked) {
        return CORO_ERROR_BUSY;
    }

    if (m->waiters && !cor_queue_empty(m->waiters)) {
        return CORO_ERROR_BUSY;
    }

    if (m->waiters) {
        cor_queue_destroy(m->waiters);
        m->waiters = NULL;
    }

    return CORO_SUCCESS;
}