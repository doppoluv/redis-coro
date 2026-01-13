#include "coroutine_pool.h"
#include <stdio.h>

int cor_rwlock_init(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    rw->readers = 0;
    rw->writer = 0;
    rw->r_waiters = cor_queue_create();
    rw->w_waiters = cor_queue_create();

    if (!rw->r_waiters || !rw->w_waiters) {
        if (rw->r_waiters) cor_queue_destroy(rw->r_waiters);
        if (rw->w_waiters) cor_queue_destroy(rw->w_waiters);
        return CORO_ERROR_NO_MEMORY;
    }

    return CORO_SUCCESS;
}

int cor_rwlock_rdlock(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!rw->r_waiters || !rw->w_waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    // Если нет писателя и очередь писателей пуста, то можем читать
    if (!rw->writer && cor_queue_empty(rw->w_waiters)) {
        rw->readers++;
        return CORO_SUCCESS;
    }

    cor_queue_push(rw->r_waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);

    return CORO_SUCCESS;
}

// Захват на чтение без ожидания
int cor_rwlock_tryrdlock(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!rw->w_waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (rw->writer || !cor_queue_empty(rw->w_waiters)) {
        return CORO_ERROR_BUSY;
    }

    rw->readers++;
    return CORO_SUCCESS;
}

int cor_rwlock_wrlock(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!rw->w_waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    // Если нет читателей и писателя, то пишем
    if (rw->readers == 0 && !rw->writer) {
        rw->writer = 1;
        return CORO_SUCCESS;
    }

    // Иначе ждём
    cor_queue_push(rw->w_waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);

    return CORO_SUCCESS;
}

// Захват на запись без ожидания
int cor_rwlock_trywrlock(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (rw->readers > 0 || rw->writer) {
        return CORO_ERROR_BUSY;
    }

    rw->writer = 1;
    return CORO_SUCCESS;
}

int cor_rwlock_unlock(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (!rw->r_waiters || !rw->w_waiters) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (rw->readers > 0) {
        rw->readers--;

        // Если читателей не осталось, то даём приоритет писателям в очереди
        if (rw->readers == 0 && !cor_queue_empty(rw->w_waiters)) {
            coro_t *w = cor_queue_pop(rw->w_waiters);
            if (!w) {
                return CORO_ERROR_SYSTEM;
            }

            rw->writer = 1;
            w->state = CORO_READY;

            // Добавляем в очередь готовых корутин планировщика
            if (w->sched) {
                coro_t **tail = &w->sched->ready_tail;
                if (*tail) {
                    (*tail)->ready_next = w;
                } else {
                    w->sched->ready_head = w;
                }
                *tail = w;
                w->ready_next = NULL;
            }
        }

        return CORO_SUCCESS;
    }

    if (rw->writer) {
        rw->writer = 0;

        // Даём приоритет писателям в  очереди
        if (!cor_queue_empty(rw->w_waiters)) {
            coro_t *w = cor_queue_pop(rw->w_waiters);
            if (!w) {
                return CORO_ERROR_SYSTEM;
            }

            rw->writer = 1;
            w->state = CORO_READY;

            // Добавляем в очередь готовых корутин планировщика
            if (w->sched) {
                coro_t **tail = &w->sched->ready_tail;
                if (*tail) {
                    (*tail)->ready_next = w;
                } else {
                    w->sched->ready_head = w;
                }
                *tail = w;
                w->ready_next = NULL;
            }
        } else if (!cor_queue_empty(rw->r_waiters)) {
            // Будим всех читателей
            while (!cor_queue_empty(rw->r_waiters)) {
                coro_t *r = cor_queue_pop(rw->r_waiters);
                if (!r) {
                    return CORO_ERROR_SYSTEM;
                }

                rw->readers++;
                r->state = CORO_READY;

                // Добавляем в очередь готовых корутин планировщика
                if (r->sched) {
                    coro_t **tail = &r->sched->ready_tail;
                    if (*tail) {
                        (*tail)->ready_next = r;
                    } else {
                        r->sched->ready_head = r;
                    }
                    *tail = r;
                    r->ready_next = NULL;
                }
            }
        }

        return CORO_SUCCESS;
    }

    return CORO_ERROR_PERMISSION_DENIED;
}

int cor_rwlock_destroy(cor_rwlock_t *rw) {
    if (!rw) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (rw->readers > 0 || rw->writer) {
        return CORO_ERROR_BUSY;
    }

    if ((rw->r_waiters && !cor_queue_empty(rw->r_waiters)) ||
        (rw->w_waiters && !cor_queue_empty(rw->w_waiters))) {
        return CORO_ERROR_BUSY;
    }

    if (rw->r_waiters) {
        cor_queue_destroy(rw->r_waiters);
    }
    if (rw->w_waiters) {
        cor_queue_destroy(rw->w_waiters);
    }

    rw->r_waiters = rw->w_waiters = NULL;

    return CORO_SUCCESS;
}