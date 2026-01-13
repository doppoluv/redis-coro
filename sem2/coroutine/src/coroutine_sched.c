#define _DEFAULT_SOURCE
#define _BSD_SOURCE

#include "coroutine_pool.h"
#include "coroutine_io.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <sys/mman.h>
#include <errno.h>
#include <unistd.h>

#define DEFAULT_STACK_SIZE (5 * 1024 * 1024)
#define DEFAULT_MAX_COROUTINES 1024

static __thread coro_sched_t *scheduler = NULL;
static __thread coro_t *current_coro = NULL;

coro_sched_t *coro_sched_get_current(void) {
    return scheduler;
}

int coro_sched_set_current(coro_sched_t *sched) {
    if (scheduler != NULL && scheduler != sched) {
        return CORO_ERROR_BUSY;
    }

    scheduler = sched;

    return CORO_SUCCESS;
}

static void ready_queue_push(coro_sched_t *sched, coro_t *coro) {
    coro->ready_next = NULL;

    if (sched->ready_tail) {
        sched->ready_tail->ready_next = coro;
        sched->ready_tail = coro;
    } else {
        sched->ready_head = sched->ready_tail = coro;
    }
}

static coro_t *ready_queue_pop(coro_sched_t *sched) {
    coro_t *coro = sched->ready_head;

    if (coro) {
        sched->ready_head = coro->ready_next;
        if (!sched->ready_head) {
            sched->ready_tail = NULL;
        }

        coro->ready_next = NULL;
    }

    return coro;
}

static void remove_from_all_coros(coro_sched_t *sched, coro_t *coro) {
    coro_t **ptr = &sched->all_coros;

    // Ищем корутину в списке
    while (*ptr) {
        if (*ptr == coro) {
            *ptr = coro->next;
            return;
        }
        ptr = &(*ptr)->next;
    }
}

static int free_coroutine(coro_sched_t *sched, coro_t *coro) {
    if (!sched || !coro) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (coro->join_waiters) {
        while (!cor_queue_empty(coro->join_waiters)) {
            coro_t *waiter = cor_queue_pop(coro->join_waiters);
            if (waiter) {
                waiter->state = CORO_READY;
                ready_queue_push(sched, waiter);
            }
        }
        cor_queue_destroy(coro->join_waiters);
        coro->join_waiters = NULL;
    }

    remove_from_all_coros(sched, coro);

    if (coro->stack) {
        if (munmap(coro->stack, coro->stack_size) == -1) {
            return CORO_ERROR_SYSTEM;
        }
    }

    free(coro);

    sched->num_coroutines--;

    return CORO_SUCCESS;
}

static void coro_wrapper(void) {
    coro_t *coro = current_coro;
    coro->func(coro->arg);
    coro->state = CORO_EXITED;
    setcontext(&coro->sched->main_ctx);
}

coro_sched_t *coro_sched_create(size_t max_coroutines, size_t stack_size) {
    coro_sched_t *sched = mmap(NULL, sizeof(coro_sched_t), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (sched == MAP_FAILED) {
        perror("coro_sched_create: mmap scheduler");
        return NULL;
    }

    if (coro_sched_init(sched, max_coroutines, stack_size) != CORO_SUCCESS) {
        munmap(sched, sizeof(coro_sched_t));
        return NULL;
    }

    return sched;
}

int coro_sched_init(coro_sched_t *sched, size_t max_coroutines, size_t stack_size) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    memset(sched, 0, sizeof(coro_sched_t));
    sched->max_coroutines = max_coroutines > 0 ? max_coroutines : DEFAULT_MAX_COROUTINES;
    sched->default_stack_size = stack_size > 0 ? stack_size : DEFAULT_STACK_SIZE;
    sched->next_id = 1;
    sched->io_reactor = NULL;
    sched->is_thread_local = 0;

    return CORO_SUCCESS;
}

int coro_sched_shutdown(coro_sched_t *sched) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    // Проходим по всем корутинам и освобождаем их
    coro_t *coro = sched->all_coros;
    while (coro) {
        coro_t *next = coro->next;

        if (coro->stack) {
            if (munmap(coro->stack, coro->stack_size) == -1) {
                return CORO_ERROR_SYSTEM;
            }
        }

        free(coro);

        coro = next;
    }

    sched->all_coros = NULL;
    sched->ready_head = sched->ready_tail = NULL;
    sched->num_coroutines = 0;

    return CORO_SUCCESS;
}

int coro_sched_destroy(coro_sched_t *sched) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    int result = coro_sched_shutdown(sched);
    if (result != CORO_SUCCESS) {
        return result;
    }

    if (munmap(sched, sizeof(coro_sched_t)) == -1) {
        return CORO_ERROR_SYSTEM;
    }

    return CORO_SUCCESS;
}

coro_t *coro_create(coro_sched_t *sched, coro_fn_t func, void *arg, size_t stack_size) {
    if (!sched || !func) {
        return NULL;
    }

    if (sched->num_coroutines >= sched->max_coroutines) {
        fprintf(stderr, "coro_create: coroutine limit reached (%zu)\n", sched->max_coroutines);
        return NULL;
    }

    coro_t *coro = malloc(sizeof(coro_t));
    if (!coro) {
        perror("coro_create: coroutine malloc");
        return NULL;
    }

    volatile size_t actual_stack_size = stack_size > 0 ? stack_size : sched->default_stack_size;

    coro->stack = mmap(NULL, actual_stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (coro->stack == MAP_FAILED) {
        perror("coro_create: mmap stack");
        free(coro);
        return NULL;
    }

    coro->stack_size = actual_stack_size;
    coro->func = func;
    coro->arg = arg;
    coro->id = sched->next_id++;
    coro->sched = sched;
    coro->state = CORO_READY;
    coro->next = NULL;
    coro->ready_next = NULL;
    coro->join_waiters = NULL;
    coro->detached = 0;
    coro->io_fd = -1;
    coro->io_events = 0;
    coro->io_timeout = 0;
    coro->io_result = 0;

    if (getcontext(&coro->ctx) == -1) {
        perror("coro_create: getcontext");
        munmap(coro->stack, actual_stack_size);
        free(coro);
        return NULL;
    }

    coro->ctx.uc_stack.ss_sp = coro->stack;
    coro->ctx.uc_stack.ss_size = actual_stack_size;
    coro->ctx.uc_link = &sched->main_ctx;

    makecontext(&coro->ctx, coro_wrapper, 0);

    coro->next = sched->all_coros;
    sched->all_coros = coro;
    sched->num_coroutines++;

    ready_queue_push(sched, coro);

    return coro;
}


coro_t *coro_current(void) {
    return current_coro;
}


uint64_t coro_id(coro_t *c) {
    return c ? c->id : 0;
}

void sched(coro_t *coro) {
    swapcontext(&coro->ctx, &coro->sched->main_ctx);
}

int cor_yield(void) {
    coro_t *coro = current_coro;
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (coro->state == CORO_RUNNING) {
        coro->state = CORO_READY;
        ready_queue_push(coro->sched, coro);
    }

    sched(coro);

    return CORO_SUCCESS;
}

void cor_exit(void) {
    coro_t *coro = current_coro;
    if (!coro) {
        abort();
    }

    coro->state = CORO_EXITED;

    setcontext(&coro->sched->main_ctx);

    abort();
}

int cor_run(coro_sched_t *sched) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    coro_sched_set_current(sched);

    if (getcontext(&sched->main_ctx) == -1) {
        return CORO_ERROR_SYSTEM;
    }

    while (1) {
        if (sched->io_reactor) {
            int io_timeout = 1;

            if (sched->ready_head) {
                io_timeout = 0;
            }

            cor_io_poll(sched->io_reactor, io_timeout);
        }

        int retval = cor_process_sleeping(sched);
        if (retval != CORO_SUCCESS) {
            return retval;
        }

        coro_t *coro = ready_queue_pop(sched);
        if (!coro) {
            if (cor_count_sleeping(sched) > 0 || cor_count_io_waiting(sched) > 0) {
                usleep(1000);
                continue;
            }
            break;
        }

        // Пропускаем завершённые корутины
        if (coro->state == CORO_EXITED) {
            continue;
        }

        current_coro = coro;
        coro->state = CORO_RUNNING;

        swapcontext(&sched->main_ctx, &coro->ctx);

        current_coro = NULL;

        // Если корутина завершилась, то освобождаем её
        if (coro->state == CORO_EXITED) {
            free_coroutine(sched, coro);
        }
    }

    return CORO_SUCCESS;
}

size_t cor_count_sleeping(coro_sched_t *sched) {
    if (!sched) {
        return 0;
    }

    size_t count = 0;
    for (coro_t *c = sched->all_coros; c; c = c->next) {
        if (c->state == CORO_SLEEPING) {
            count++;
        }
    }

    return count;
}

size_t cor_count_io_waiting(coro_sched_t *sched) {
    if (!sched) {
        return 0;
    }

    size_t count = 0;
    for (coro_t *c = sched->all_coros; c; c = c->next) {
        if (c->state == CORO_IO_WAIT) {
            count++;
        }
    }

    return count;
}

size_t cor_count_ready(coro_sched_t *sched) {
    if (!sched) {
        return 0;
    }

    size_t count = 0;
    for (coro_t *c = sched->ready_head; c; c = c->ready_next) {
        count++;
    }

    return count;
}


size_t cor_count_waiting(coro_sched_t *sched) {
    if (!sched) {
        return 0;
    }

    size_t count = 0;
    for (coro_t *c = sched->all_coros; c; c = c->next) {
        if (c->state == CORO_WAITING) {
            count++;
        }
    }

    return count;
}


size_t cor_count_total(coro_sched_t *sched) {
    return sched ? sched->num_coroutines : 0;
}


const char *coro_state_name(coro_t *c) {
    if (!c) {
        return "NULL";
    }

    switch (c->state) {
        case CORO_READY: return "READY";
        case CORO_RUNNING: return "RUNNING";
        case CORO_WAITING: return "WAITING";
        case CORO_SLEEPING: return "SLEEPING";
        case CORO_IO_WAIT: return "IO_WAIT";
        case CORO_EXITED: return "EXITED";
        default: return "UNKNOWN";
    }
}

int coro_dump_stats(coro_sched_t *sched) {
    if (!sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    fprintf(stderr, "Coroutine scheduler statistics:\n");
    fprintf(stderr, "   Maximum coroutines: %zu\n", sched->max_coroutines);
    fprintf(stderr, "   Total coroutines: %zu\n", cor_count_total(sched));
    fprintf(stderr, "   Ready coroutines: %zu\n", cor_count_ready(sched));
    fprintf(stderr, "   Waiting coroutines: %zu\n", cor_count_waiting(sched));
    fprintf(stderr, "   Sleeping coroutines: %zu\n", cor_count_sleeping(sched));
    fprintf(stderr, "   IO waiting coroutines: %zu\n", cor_count_io_waiting(sched));
    fprintf(stderr, "   Default stack size: %zu bytes\n", sched->default_stack_size);
    fprintf(stderr, "   Next ID: %llu\n", (unsigned long long)sched->next_id);

    return CORO_SUCCESS;
}