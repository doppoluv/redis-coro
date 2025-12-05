#include "coroutine_pool.h"
#include <stdio.h>
#include <sys/time.h>
#include <assert.h>

static int sleep_count = 0;

static void test_basic_sleep(void *arg) {
    uint64_t start = get_current_time_ms();

    printf("Coroutine %d: sleeping for 100ms\n", (int)(long)arg);
    cor_sleep_ms(100);

    uint64_t elapsed = get_current_time_ms() - start;
    printf("Coroutine %d: woke up after %llu ms\n", (int)(long)arg, (unsigned long long)elapsed);
    assert(elapsed >= (uint64_t)100 && elapsed < (uint64_t)150);

    sleep_count++;
}

void test_sleep_basic(void) {
    printf("\nТест 1: Basic sleep\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    sleep_count = 0;

    for (int i = 0; i < 3; i++) {
        coro_create(sched, test_basic_sleep, (void*)(long)i, 0);
    }

    cor_run(sched);

    assert(sleep_count == 3);
    printf("All coroutines slept correctly\n");

    coro_sched_destroy(sched);
}

static void test_different_sleep_times(void *arg) {
    int ms = (int)(long)arg;
    uint64_t start = get_current_time_ms();

    printf("Coroutine: sleeping for %d ms\n", ms);
    cor_sleep_ms(ms);

    uint64_t elapsed = get_current_time_ms() - start;
    printf("Coroutine: woke up after %llu ms (expected %d)\n", (unsigned long long)elapsed, ms);
    assert(elapsed >= (uint64_t)ms && elapsed < (uint64_t)(ms + 50));
}

void test_sleep_different_times(void) {
    printf("\n Test 2: Different sleep times\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    coro_create(sched, test_different_sleep_times, (void*)50L, 0);
    coro_create(sched, test_different_sleep_times, (void*)100L, 0);
    coro_create(sched, test_different_sleep_times, (void*)150L, 0);
    coro_create(sched, test_different_sleep_times, (void*)200L, 0);

    cor_run(sched);

    printf("All coroutines woke up at correct times\n");

    coro_sched_destroy(sched);
}

static int wake_order[5];
static int wake_index = 0;

static void test_wake_order(void *arg) {
    int id = (int)(long)arg;
    int sleep_time = (5 - id) * 50;

    printf("Coroutine %d: sleeping for %d ms\n", id, sleep_time);
    cor_sleep_ms(sleep_time);

    printf("Coroutine %d: woke up\n", id);
    wake_order[wake_index++] = id;
}

void test_sleep_wake_order(void) {
    printf("\nTest 3: Wake order\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    wake_index = 0;

    for (int i = 0; i < 5; i++) {
        coro_create(sched, test_wake_order, (void*)(long)i, 0);
    }

    cor_run(sched);

    for (int i = 0; i < 5; i++) {
        printf("Position %d: coroutine %d\n", i, wake_order[i]);
        assert(wake_order[i] == 4 - i);
    }

    printf("Coroutines woke up in correct order\n");

    coro_sched_destroy(sched);
}

static int yield_count = 0;

static void test_sleep_zero(void *arg) {
    for (int i = 0; i < 5; i++) {
        printf("Coroutine %d: iteration %d\n", (int)(long)arg, i);
        cor_sleep_ms(0);
        yield_count++;
    }
}

void test_sleep_zero_ms(void) {
    printf("\nTest 4: Sleep(0) as yield\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    yield_count = 0;

    coro_create(sched, test_sleep_zero, (void*)0L, 0);
    coro_create(sched, test_sleep_zero, (void*)1L, 0);

    cor_run(sched);

    assert(yield_count == 10);
    printf("Sleep(0) works as yield\n");

    coro_sched_destroy(sched);
}

static void test_multiple_sleeps() {
    uint64_t total_start = get_current_time_ms();

    printf("Coroutine: first sleep (50ms)\n");
    cor_sleep_ms(50);

    printf("Coroutine: second sleep (50ms)\n");
    cor_sleep_ms(50);

    printf("Coroutine: third sleep (50ms)\n");
    cor_sleep_ms(50);

    uint64_t elapsed = get_current_time_ms() - total_start;
    printf("Coroutine: total time %llu ms\n", (unsigned long long)elapsed);
    assert(elapsed >= 150 && elapsed < 200);
}

void test_sleep_multiple(void) {
    printf("\nTest 5: Multiple sleeps\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    coro_create(sched, test_multiple_sleeps, NULL, 0);

    cor_run(sched);

    printf("Multiple sleeps accumulated correctly\n");

    coro_sched_destroy(sched);
}

static void test_sleep_with_work(void *arg) {
    int id = (int)(long)arg;

    for (int i = 0; i < 3; i++) {
        printf("Coroutine %d: doing work iteration %d\n", id, i);

        volatile int sum = 0;
        for (int j = 0; j < 1000000; j++) {
            sum += j;
        }

        printf("Coroutine %d: sleeping\n", id);
        cor_sleep_ms(30);
    }

    printf("Coroutine %d: finished\n", id);
}

void test_sleep_with_computation(void) {
    printf("\nTest 6: Sleep with work\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    uint64_t start = get_current_time_ms();

    for (int i = 0; i < 3; i++) {
        coro_create(sched, test_sleep_with_work, (void*)(long)i, 0);
    }

    cor_run(sched);

    uint64_t elapsed = get_current_time_ms() - start;
    printf("Total execution time: %llu ms\n", (unsigned long long)elapsed);

    printf("Sleep with work completed\n");

    coro_sched_destroy(sched);
}

static void test_state_check() {
    printf("Coroutine: before sleep, state should be RUNNING\n");
    assert(coro_current()->state == CORO_RUNNING);

    cor_sleep_ms(50);

    printf("Coroutine: after sleep, state should be RUNNING again\n");
    assert(coro_current()->state == CORO_RUNNING);
}

void test_sleep_state(void) {
    printf("\nTest 7: Sleep state\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    assert(sched);

    coro_create(sched, test_state_check, NULL, 0);

    cor_run(sched);

    printf("State transitions correct\n");

    coro_sched_destroy(sched);
}

// Главная функция тестирования
int main(void) {
    printf("  Coroutine sleep test suite\n");

    test_sleep_basic();
    test_sleep_different_times();
    test_sleep_wake_order();
    test_sleep_zero_ms();
    test_sleep_multiple();
    test_sleep_with_computation();
    test_sleep_state();

    printf("  All tests passed!\n");
    return 0;
}