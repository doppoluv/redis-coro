#include "coroutine_pool.h"
#include <stdlib.h>
#include <stdio.h>

#define WAIT_TABLE_SIZE 256

// Элемент хэш таблицы
typedef struct wait_entry_t {
    cor_wait_token_t token;
    cor_queue_t *waiters;
    struct wait_entry_t *next;
} wait_entry_t;

static __thread wait_entry_t *wait_table[WAIT_TABLE_SIZE] = {0};

static unsigned int hash(cor_wait_token_t token) {
    return ((unsigned long)token >> 3) % WAIT_TABLE_SIZE;
}

// Поиск очереди по токену
static cor_queue_t *get_wait_queue(cor_wait_token_t token, int create) {
    unsigned int index = hash(token);
    wait_entry_t *entry = wait_table[index];

    while (entry) {
        if (entry->token == token) {
            return entry->waiters;
        }
        entry = entry->next;
    }

    // Если не нашли и create = 1, то создаем
    if (create) {
        entry = malloc(sizeof(wait_entry_t));
        if (!entry) {
            return NULL;
        }

        entry->token = token;
        entry->waiters = cor_queue_create();
        if (!entry->waiters) {
            free(entry);
            return NULL;
        }

        // Вставляем в начало цепочки
        entry->next = wait_table[index];
        wait_table[index] = entry;

        return entry->waiters;
    }

    return NULL;
}

void cor_wait_on(cor_wait_token_t token) {
    coro_t *coro = current_coro;
    if (!coro) {
        fprintf(stderr, "cor_wait_on: called outside of coroutine\n");
        return;
    }

    cor_queue_t *q = get_wait_queue(token, 1);
    if (!q) {
        fprintf(stderr, "cor_wait_on: failed to create queue\n");
        return;
    }

    cor_queue_push(q, coro);
    coro->state = CORO_WAITING;

    sched(coro);
}


void cor_notify_one(cor_wait_token_t token) {
    cor_queue_t *q = get_wait_queue(token, 0);
    if (!q || cor_queue_empty(q)) {
        return;
    }

    coro_t *coro = cor_queue_pop(q);
    coro->state = CORO_READY;

    // Добавляем в очередь готовых корутин планировщика
    if (coro->sched) {
        coro_t **tail = &coro->sched->ready_tail;
        if (*tail) {
            (*tail)->next = coro;
        } else {
            coro->sched->ready_head = coro;
        }
        *tail = coro;
        coro->next = NULL;
    }
}

void cor_notify_all(cor_wait_token_t token) {
    cor_queue_t *q = get_wait_queue(token, 0);
    if (!q) {
        return;
    }

    while (!cor_queue_empty(q)) {
        coro_t *coro = cor_queue_pop(q);
        coro->state = CORO_READY;

        // Добавляем в очередь готовых корутин планировщика
        if (coro->sched) {
            coro_t **tail = &coro->sched->ready_tail;
            if (*tail) {
                (*tail)->next = coro;
            } else {
                coro->sched->ready_head = coro;
            }
            *tail = coro;
            coro->next = NULL;
        }
    }
}

void cor_wait_cleanup(void) {
    for (int i = 0; i < WAIT_TABLE_SIZE; i++) {
        wait_entry_t *entry = wait_table[i];
        while (entry) {
            wait_entry_t *next = entry->next;
            cor_queue_destroy(entry->waiters);
            free(entry);
            entry = next;
        }
        wait_table[i] = NULL;
    }
}