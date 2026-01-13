#include "coroutine_pool.h"
#include <stdlib.h>
#include <stdio.h>

#define WAIT_TABLE_SIZE 8192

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

int cor_wait_on(cor_wait_token_t token) {
    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!token) {
        return CORO_ERROR_INVALID_ARG;
    }

    cor_queue_t *q = get_wait_queue(token, 1);
    if (!q) {
        return CORO_ERROR_NO_MEMORY;
    }

    cor_queue_push(q, coro);
    coro->state = CORO_WAITING;

    sched(coro);

    return CORO_SUCCESS;
}

int cor_notify_one(cor_wait_token_t token) {
    if (!token) {
        return CORO_ERROR_INVALID_ARG;
    }

    cor_queue_t *q = get_wait_queue(token, 0);
    if (!q || cor_queue_empty(q)) {
        return CORO_SUCCESS;
    }

    coro_t *coro = cor_queue_pop(q);
    if (!coro) {
        return CORO_ERROR_SYSTEM;
    }

    coro->state = CORO_READY;

    // Добавляем в очередь готовых корутин планировщика
    if (coro->sched) {
        coro_t **tail = &coro->sched->ready_tail;
        if (*tail) {
            (*tail)->ready_next = coro;
        } else {
            coro->sched->ready_head = coro;
        }
        *tail = coro;
        coro->ready_next = NULL;
    }

    return CORO_SUCCESS;
}

int cor_notify_all(cor_wait_token_t token) {
    if (!token) {
        return CORO_ERROR_INVALID_ARG;
    }

    cor_queue_t *q = get_wait_queue(token, 0);
    if (!q) {
        return CORO_SUCCESS;
    }

    while (!cor_queue_empty(q)) {
        coro_t *coro = cor_queue_pop(q);
        if (!coro) {
            return CORO_ERROR_SYSTEM;
        }

        coro->state = CORO_READY;

        // Добавляем в очередь готовых корутин планировщика
        if (coro->sched) {
            coro_t **tail = &coro->sched->ready_tail;
            if (*tail) {
                (*tail)->ready_next = coro;
            } else {
                coro->sched->ready_head = coro;
            }
            *tail = coro;
            coro->ready_next = NULL;
        }
    }

    return CORO_SUCCESS;
}

int cor_wait_cleanup(void) {
    for (int i = 0; i < WAIT_TABLE_SIZE; i++) {
        wait_entry_t *entry = wait_table[i];
        while (entry) {
            wait_entry_t *next = entry->next;

            if (entry->waiters) {
                if (!cor_queue_empty(entry->waiters)) {
                    cor_queue_destroy(entry->waiters);
                    free(entry);
                    entry = next;
                    continue;
                }
                cor_queue_destroy(entry->waiters);
            }

            free(entry);
            entry = next;
        }
        wait_table[i] = NULL;
    }

    return CORO_SUCCESS;
}