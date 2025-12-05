#include "coroutine_pool.h"
#include <stdio.h>

cor_wait_token_t token = (void*)1;

void waiter() {
    printf("Waiting...\n");
    cor_wait_on(token);
    printf("Woken\n");
}

void notifier() {
    cor_yield();
    cor_notify_one(token);
}

int main() {
    coro_sched_t *sched = coro_sched_create(5, 0);
    coro_create(sched, waiter, NULL, 0);
    coro_create(sched, notifier, NULL, 0);
    cor_run(sched);
    cor_wait_cleanup();
    coro_sched_destroy(sched);
    return 0;
}