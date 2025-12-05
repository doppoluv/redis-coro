#include "coroutine_pool.h"
#include <stdio.h>
#include <assert.h>

void test_coroutine(void *arg)
{
    long id = (long)arg;
    printf("Coroutine %ld started\n", id);

    for (int i = 0; i < 3; i++) {
        printf("Coroutine %ld iteration %d\n", id, i);
        cor_sleep_ms(100);
        cor_yield();
    }

    printf("Coroutine %ld completed\n", id);
    cor_exit();
}

void join_tester_function(void *arg)
{
    long *params = (long *)arg;
    coro_t *detached = (coro_t *)params[0];
    coro_t *joinable = (coro_t *)params[1];

    printf("Join tester: attempting to join on detached coroutine\n");
    int result = cor_join(detached);
    printf("Join on detached coroutine returned: %s (expected CORO_ERROR_DETACHED)\n", coro_strerror(result));
    assert(coro_strerror(result) == coro_strerror(CORO_ERROR_DETACHED));

    printf("Join tester: successful join on joinable coroutine\n");
    result = cor_join(joinable);
    printf("Join on joinable coroutine returned: %s (expected CORO_SUCCESS)\n", coro_strerror(result));
    assert(coro_strerror(result) == coro_strerror(CORO_SUCCESS));

    printf("Join tester completed\n");
    cor_exit();
}

void multiple_join_waiter(void *arg)
{
    long *params = (long *)arg;
    long waiter_id = params[0];
    coro_t *target_to_wait = (coro_t *)params[1];

    printf("Waiter %ld: Waiting for target coroutine to complete\n", waiter_id);
    int result = cor_join(target_to_wait);
    printf("Waiter %ld: join completed with result %s\n", waiter_id, coro_strerror(result));
    assert(coro_strerror(result) == coro_strerror(CORO_SUCCESS));

    cor_exit();
}

void already_exited_waiter(void *arg)
{
    coro_t *target_coro = (coro_t *)arg;

    printf("Check join for already completed coroutine\n");
    int result = cor_join(target_coro);
    printf("Join to an already completed coroutine returned: %s (expected CORO_SUCCESS)\n", coro_strerror(result));
    assert(coro_strerror(result) == coro_strerror(CORO_SUCCESS));

    cor_exit();
}

void self_join_tester(void *arg)
{
    (void)arg;
    coro_t *self = coro_current();
    printf("Trying to self join\n");
    int result = cor_join(self);
    printf("Join itself returned: %s (expected CORO_ERROR_SELF_JOIN)\n", coro_strerror(result));
    assert(coro_strerror(result) == coro_strerror(CORO_ERROR_SELF_JOIN));

    cor_exit();
}

void test_join_basic(void)
{
    printf("\nTest 1: Basic join test\n");

    coro_sched_t *sched = coro_sched_create(10, 0);
    if (!sched) {
        fprintf(stderr, "Failed to create scheduler\n");
        return;
    }

    coro_t *target = coro_create(sched, test_coroutine, (void*)1, 0);
    coro_t *waiter = coro_create(sched, test_coroutine, (void*)2, 0);

    (void)target;
    (void)waiter;

    cor_run(sched);
    coro_sched_destroy(sched);
}

void test_detach(void)
{
    printf("\nTest 2: Test detach\n");

    coro_sched_t *sched = coro_sched_create(10, 0);

    coro_t *detached_coro = coro_create(sched, test_coroutine, (void*)10, 0);
    coro_t *joinable_coro = coro_create(sched, test_coroutine, (void*)11, 0);

    cor_detach(detached_coro);

    long params[2];
    params[0] = (long)detached_coro;
    params[1] = (long)joinable_coro;

    coro_create(sched, join_tester_function, params, 0);

    cor_run(sched);
    coro_sched_destroy(sched);
}

void test_multiple_joins(void)
{
    printf("\nTest 3: Multiple joins per coroutine\n");

    coro_sched_t *sched = coro_sched_create(20, 0);

    coro_t *target = coro_create(sched, test_coroutine, (void*)100, 0);

    long waiter_params[10][2];
    for (int i = 0; i < 10; i++) {
        waiter_params[i][0] = i;
        waiter_params[i][1] = (long)target;
        coro_create(sched, multiple_join_waiter, waiter_params[i], 0);
    }

    cor_run(sched);
    coro_sched_destroy(sched);
}

void test_join_already_exited(void)
{
    printf("\nTest 4: Join an already completed coroutine\n");

    coro_sched_t *sched = coro_sched_create(10, 0);

    coro_t *target = coro_create(sched, test_coroutine, (void*)200, 0);
    coro_create(sched, already_exited_waiter, (void*)target, 0);

    cor_run(sched);
    coro_sched_destroy(sched);
}

void test_self_join(void)
{
    printf("\nTest 5: Self join\n");

    coro_sched_t *sched = coro_sched_create(10, 0);

    coro_create(sched, self_join_tester, NULL, 0);

    cor_run(sched);
    coro_sched_destroy(sched);
}

int main(void)
{
    printf("  detach и join tests\n");

    test_join_basic();
    test_detach();
    test_multiple_joins();
    test_join_already_exited();
    test_self_join();

    printf("  All tests passed!\n");
    return 0;
}