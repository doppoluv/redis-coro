#include "coroutine_pool.h"
#include <stdio.h>

cor_rwlock_t rw;
int data = 0;

void reader() {
    cor_rwlock_rdlock(&rw);
    int val = data;
    printf("cor_yield reader in\n");
    cor_yield();
    printf("cor_yield reader out\n");
    if (val != data) {
        printf("RACE\n");
    }
    cor_rwlock_unlock(&rw);
}

void writer() {
    cor_rwlock_wrlock(&rw);
    data++;
    printf("cor_yield writer in\n");
    cor_yield();
    printf("cor_yield writer out\n");
    data++;
    cor_rwlock_unlock(&rw);
}

int main() {
    cor_rwlock_init(&rw);
    coro_sched_t *sched = coro_sched_create(10, 0);
    for (int i = 0; i < 3; i++) {
        coro_create(sched, reader, NULL, 0);
    }
    for (int i = 0; i < 2; i++) {
        coro_create(sched, writer, NULL, 0);
    }
    cor_run(sched);
    printf("Final data: %d\n", data);
    cor_rwlock_destroy(&rw);
    coro_sched_destroy(sched);
    return 0;
}