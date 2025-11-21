#include "coroutine_pool.h"
#include <stdio.h>

void task() {
    for (int i = 0; i < 3; i++) {
        cor_yield();
    }
    cor_exit();
}

int main() {
    coro_sched_t sched;
    coro_sched_init(&sched, 10, 0);
    for (int i = 0; i < 5; i++) {
        coro_create(&sched, task, NULL, 0);
    }
    printf("Running...\n");
    cor_run(&sched);
    printf("Shutting down...\n");
    coro_sched_shutdown(&sched);
    printf("Total coros: %zu\n", cor_count_total(&sched));
    return 0;
}