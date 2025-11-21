#include "coroutine_pool.h"
#include <stdio.h>

void cor_sem_init(cor_semaphore_t *s, int initial) {
    if (!s) {
        return;
    }

    s->value = initial;
    s->waiters = cor_queue_create();
}

void cor_sem_wait(cor_semaphore_t *s) {
    if (!s) {
        return;
    }

    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_sem_wait: called outside of coroutine\n");
        return;
    }

    if (s->value > 0) {
        s->value--;
        return;
    }

    // Если счётчик = 0, то ждём
    cor_queue_push(s->waiters, coro);
    coro->state = CORO_WAITING;

    sched(coro);
}

int cor_sem_trywait(cor_semaphore_t *s) {
    if (!s || s->value <= 0) {
        return -1;
    }

    s->value--;
    return 0;
}


void cor_sem_post(cor_semaphore_t *s) {
    if (!s) {
        return;
    }

    if (!cor_queue_empty(s->waiters)) {
        // Будим первого из списка ожидающих
        coro_t *next = cor_queue_pop(s->waiters);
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
        s->value++;
    }
}


void cor_sem_destroy(cor_semaphore_t *s) {
    if (s && s->waiters) {
        cor_queue_destroy(s->waiters);
        s->waiters = NULL;
    }
}