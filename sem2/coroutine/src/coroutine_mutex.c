#include "coroutine_pool.h"
#include <stdio.h>

void cor_mutex_init(cor_mutex_t *m) {
    if (!m) {
        return;
    }

    m->locked = 0;
    m->owner = NULL;
    m->waiters = cor_queue_create();
}

void cor_mutex_lock(cor_mutex_t *m) {
    if (!m) {
        return;
    }

    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_mutex_lock: called outside of coroutine\n");
        return;
    }

    if (!m->locked) {
        // Если мьютекс свободен, то захватываем сразу
        m->locked = 1;
        m->owner = coro;
        return;
    }

    // Если мьютекс занят, то встаём в очередь
    cor_queue_push(m->waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);
}

// Захват мьютекса без ожидания (если не получается, то вернем -1)
int cor_mutex_trylock(cor_mutex_t *m) {
    if (!m || !current_coro) {
        return -1;
    }

    if (!m->locked) {
        m->locked = 1;
        m->owner = current_coro;
        return 0;
    }

    return -1;
}


void cor_mutex_unlock(cor_mutex_t *m) {
    if (!m) {
        return;
    }

    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_mutex_unlock: called outside of coroutine\n");
        return;
    }

    if (m->owner != coro) {
        fprintf(stderr, "cor_mutex_unlock: not owner\n");
        return;
    }

    if (!cor_queue_empty(m->waiters)) {
        // Передаем мьютекс первому из списка ожидающих
        coro_t *next = cor_queue_pop(m->waiters);
        m->owner = next;
        next->state = CORO_READY;

        // Добавляем в очередь готовых корутин планировщика
        if (next->sched) {
            coro_t **tail = &next->sched->ready_tail;
            if (*tail) {
                (*tail)->next = next;
            } else {
                next->sched->ready_head = next;
            }
            *tail = next;
            next->next = NULL;
        }
    } else {
        m->locked = 0;
        m->owner = NULL;
    }
}


void cor_mutex_destroy(cor_mutex_t *m) {
    if (m && m->waiters) {
        cor_queue_destroy(m->waiters);
        m->waiters = NULL;
    }
}