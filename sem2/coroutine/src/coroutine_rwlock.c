#include "coroutine_pool.h"
#include <stdio.h>

void cor_rwlock_init(cor_rwlock_t *rw) {
    if (!rw) {
        return;
    }

    rw->readers = 0;
    rw->writer = 0;
    rw->r_waiters = cor_queue_create();
    rw->w_waiters = cor_queue_create();
}

// Захват на чтение
void cor_rwlock_rdlock(cor_rwlock_t *rw) {
    if (!rw) {
        return;
    }

    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_rwlock_rdlock: called outside of coroutine\n");
        return;
    }

    // Если нет писателя и очередь писателей пуста, то можем читать
    if (!rw->writer && cor_queue_empty(rw->w_waiters)) {
        rw->readers++;
        return;
    }

    cor_queue_push(rw->r_waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);
}

// Захват на чтение без ожидания
int cor_rwlock_tryrdlock(cor_rwlock_t *rw) {
    if (!rw || rw->writer || !cor_queue_empty(rw->w_waiters)) {
        return -1;
    }

    rw->readers++;
    return 0;
}

// Захват на запись
void cor_rwlock_wrlock(cor_rwlock_t *rw) {
    if (!rw) {
        return;
    }

    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_rwlock_wrlock: called outside of coroutine\n");
        return;
    }

    // Если нет читателей и писателя, то пишем
    if (rw->readers == 0 && !rw->writer) {
        rw->writer = 1;
        return;
    }

    // Иначе ждём
    cor_queue_push(rw->w_waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);
}

// Захват на запись без ожидания
int cor_rwlock_trywrlock(cor_rwlock_t *rw) {
    if (!rw || rw->readers > 0 || rw->writer) {
        return -1;
    }

    rw->writer = 1;
    return 0;
}

void cor_rwlock_unlock(cor_rwlock_t *rw) {
    if (!rw) {
        return;
    }

    if (rw->readers > 0) {
        rw->readers--;

        // Если читателей не осталось, то даём приоритет писателям в очереди
        if (rw->readers == 0 && !cor_queue_empty(rw->w_waiters)) {
            coro_t *w = cor_queue_pop(rw->w_waiters);
            rw->writer = 1;
            w->state = CORO_READY;

            // Добавляем в очередь готовых корутин планировщика
            if (w->sched) {
                coro_t **tail = &w->sched->ready_tail;
                if (*tail) {
                    (*tail)->next = w;
                } else {
                    w->sched->ready_head = w;
                }
                *tail = w;
                w->next = NULL;
            }
        }

        return;
    }

    if (rw->writer) {
        rw->writer = 0;

        // Даём приоритет писателям в  очереди
        if (!cor_queue_empty(rw->w_waiters)) {
            coro_t *w = cor_queue_pop(rw->w_waiters);
            rw->writer = 1;
            w->state = CORO_READY;

            // Добавляем в очередь готовых корутин планировщика
            if (w->sched) {
                coro_t **tail = &w->sched->ready_tail;
                if (*tail) {
                    (*tail)->next = w;
                } else {
                    w->sched->ready_head = w;
                }
                *tail = w;
                w->next = NULL;
            }
        } else if (!cor_queue_empty(rw->r_waiters)) {
            // Будим всех читателей
            while (!cor_queue_empty(rw->r_waiters)) {
                coro_t *r = cor_queue_pop(rw->r_waiters);
                rw->readers++;
                r->state = CORO_READY;

                // Добавляем в очередь готовых корутин планировщика
                if (r->sched) {
                    coro_t **tail = &r->sched->ready_tail;
                    if (*tail) {
                        (*tail)->next = r;
                    } else {
                        r->sched->ready_head = r;
                    }
                    *tail = r;
                    r->next = NULL;
                }
            }
        }
    }
}

void cor_rwlock_destroy(cor_rwlock_t *rw) {
    if (!rw) {
        return;
    }

    if (rw->r_waiters) {
        cor_queue_destroy(rw->r_waiters);
    }
    if (rw->w_waiters) {
        cor_queue_destroy(rw->w_waiters);
    }

    rw->r_waiters = rw->w_waiters = NULL;
}