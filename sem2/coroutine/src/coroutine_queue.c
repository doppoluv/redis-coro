#include "coroutine_pool.h"
#include <stdlib.h>

struct cor_queue_t {
    coro_t *head;
    coro_t *tail;
};

cor_queue_t *cor_queue_create(void) {
    cor_queue_t *q = malloc(sizeof(cor_queue_t));
    if (q) {
        q->head = q->tail = NULL;
    }

    return q;
}

void cor_queue_destroy(cor_queue_t *q) {
    free(q);
}

void cor_queue_push(cor_queue_t *q, coro_t *coro) {
    coro->next = NULL;

    if (q->tail) {
        q->tail->next = coro;
        q->tail = coro;
    } else {
        q->head = q->tail = coro;
    }
}

coro_t *cor_queue_pop(cor_queue_t *q) {
    coro_t *coro = q->head;

    if (coro) {
        q->head = coro->next;

        if (!q->head) {
            q->tail = NULL;
        }

        coro->next = NULL;
    }

    return coro;
}

int cor_queue_empty(cor_queue_t *q) {
    return q->head == NULL;
}