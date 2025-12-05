#include "coroutine_pool.h"
#include <stdio.h>

cor_semaphore_t sem;
int active = 0, max_active = 0;

void worker() {
    cor_sem_wait(&sem);
    active++;
    if (active > max_active) {
        max_active = active;
    }
    cor_yield();
    active--;
    cor_sem_post(&sem);
}

int main() {
    cor_sem_init(&sem, 2);
    coro_sched_t *sched = coro_sched_create(10, 0);
    for (int i = 0; i < 5; i++) {
        coro_create(sched, worker, NULL, 0);
    }
    cor_run(sched);
    printf("Max active: %d (expected <=2)\n", max_active);
    cor_sem_destroy(&sem);
    coro_sched_destroy(sched);
    return max_active <= 2 ? 0 : 1;
}