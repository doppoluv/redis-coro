#include "coroutine_pool.h"
#include <stdio.h>

cor_mutex_t mutex;
int counter = 0;

void worker() {
    for (int i = 0; i < 1000; i++) {
        cor_mutex_lock(&mutex);
        int tmp = counter;
        cor_yield();
        counter = tmp + 1;
        cor_mutex_unlock(&mutex);
    }
}

int main() {
    cor_mutex_init(&mutex);
    coro_sched_t *sched = coro_sched_create(5, 0);
    for (int i = 0; i < 3; i++) {
        coro_create(sched, worker, NULL, 0);
    }
    cor_run(sched);
    printf("Counter: %d (expected 3000)\n", counter);
    cor_mutex_destroy(&mutex);
    coro_sched_destroy(sched);
    return counter == 3000 ? 0 : 1;
}