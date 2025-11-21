#include "coroutine_pool.h"
#include <stdio.h>

void task(void *arg) {
    int id = *(int*)arg;
    printf("Task %d start\n", id);
    printf("cor_yield (id = %d)\n", id);
    cor_yield();
    printf("Task %d end\n", id);
    cor_exit();

    printf("cor exited (id = %d)\n", id);
}

int main() {
    coro_sched_t *sched = coro_sched_create(10, 0);
    int a = 1, b = 2;
    coro_create(sched, task, &a, 0);
    coro_create(sched, task, &b, 0);
    cor_run(sched);
    coro_sched_destroy(sched);
    printf("Done\n");
    return 0;
}