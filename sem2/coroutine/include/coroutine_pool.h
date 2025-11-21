#ifndef COROUTINE_POOL_H
#define COROUTINE_POOL_H

#include <stddef.h>
#include <stdint.h>
#include <ucontext.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct coro_t coro_t;
typedef struct coro_sched_t coro_sched_t;
typedef void (*coro_fn_t)(void *arg);

extern __thread coro_t *current_coro;

// Состояния корутины
enum coro_state {
    CORO_READY,
    CORO_RUNNING,
    CORO_WAITING,
    CORO_EXITED
};

// Структура корутины
struct coro_t {
    ucontext_t ctx;
    void *stack;
    size_t stack_size;
    coro_fn_t func;
    void *arg;
    uint64_t id;
    coro_sched_t *sched;
    enum coro_state state;
    struct coro_t *next;
};

// Структура планировщика
struct coro_sched_t {
    ucontext_t main_ctx;  // контекст планировщика
    coro_t *ready_head; // начало очереди
    coro_t *ready_tail; // конец очереди 
    size_t max_coroutines;
    size_t default_stack_size;
    size_t num_coroutines;
    uint64_t next_id;
    coro_t *all_coros;  // список всех корутин
};

/* Create a scheduler/coroutine pool.
 * max_coroutines — the maximum number of simultaneously existing coroutines.
 * stack_size — default stack size for new coroutines (if 0, uses default value).
 * Returns NULL on failure.
 */
coro_sched_t *coro_sched_create(size_t max_coroutines, size_t stack_size);

/* Free the scheduler and all resources (should be called after cor_sched_shutdown). */
void coro_sched_destroy(coro_sched_t *sched);

/* Initialization/shutdown (alternative to create/destroy). */
int coro_sched_init(coro_sched_t *sched, size_t max_coroutines, size_t stack_size);
void coro_sched_shutdown(coro_sched_t *sched);

/* Create a coroutine and add it to the pool: returns a pointer to the object or NULL.
 * func — coroutine function; arg — argument; stack_size — stack size (0 = default).
 */
coro_t *coro_create(coro_sched_t *sched, coro_fn_t func, void *arg, size_t stack_size);

/* Current coroutine (inside the executed function) */
coro_t *coro_current(void);

/* Unique coroutine ID (within the scheduler) */
uint64_t coro_id(coro_t *c);

/* Explicitly yield control to the scheduler:
 * — some other READY coroutine will resume according to the scheduler policy.
 * — if there are no other ready coroutines, control returns to the current one.
 */
void cor_yield(void);

/* Terminate the current coroutine (does not return) */
void cor_exit(void) __attribute__((noreturn));

void sched(coro_t *coro);
/* Run the scheduler loop: blocking function that executes coroutines
 * until all coroutines finish or an interruption occurs.
 */
void cor_run(coro_sched_t *sched);

/* Return the number of coroutines in different states (ready/waiting/finished) */
size_t cor_count_ready(coro_sched_t *sched);
size_t cor_count_waiting(coro_sched_t *sched);
size_t cor_count_total(coro_sched_t *sched);

/* -----------------------
   Synchronization primitives
   (cooperative — works within a single thread)
   ----------------------- */

/* Coroutine queue (opaque) — used internally by primitives */
typedef struct cor_queue_t cor_queue_t;
cor_queue_t *cor_queue_create(void);
void cor_queue_destroy(cor_queue_t *q);
void cor_queue_push(cor_queue_t *q, coro_t *coro);
coro_t *cor_queue_pop(cor_queue_t *q);
int cor_queue_empty(cor_queue_t *q);

/* Mutex (ownership by coroutine required) */
typedef struct {
    int locked;            /* 0/1 */
    coro_t *owner;         /* owner or NULL */
    cor_queue_t *waiters;  /* queue of waiting coroutines */
} cor_mutex_t;

void cor_mutex_init(cor_mutex_t *m);
void cor_mutex_lock(cor_mutex_t *m);    /* suspends the coroutine if locked */
int  cor_mutex_trylock(cor_mutex_t *m); /* returns 0 on success, !0 on failure immediately */
void cor_mutex_unlock(cor_mutex_t *m);  /* only owner can unlock */
void cor_mutex_destroy(cor_mutex_t *m);

/* Semaphore */
typedef struct {
    int value;
    cor_queue_t *waiters;
} cor_semaphore_t;

void cor_sem_init(cor_semaphore_t *s, int initial);
void cor_sem_wait(cor_semaphore_t *s);
int  cor_sem_trywait(cor_semaphore_t *s);
void cor_sem_post(cor_semaphore_t *s);
void cor_sem_destroy(cor_semaphore_t *s);

/* Read-Write lock (cooperative semantics) */
typedef struct {
    int readers;
    int writer;            /* 0/1 */
    cor_queue_t *r_waiters;
    cor_queue_t *w_waiters;
} cor_rwlock_t;

void cor_rwlock_init(cor_rwlock_t *rw);
void cor_rwlock_rdlock(cor_rwlock_t *rw);
int  cor_rwlock_tryrdlock(cor_rwlock_t *rw);
void cor_rwlock_wrlock(cor_rwlock_t *rw);
int  cor_rwlock_trywrlock(cor_rwlock_t *rw);
void cor_rwlock_unlock(cor_rwlock_t *rw);
void cor_rwlock_destroy(cor_rwlock_t *rw);

/* -----------------------
   Timeouts and event waiting
   ----------------------- */

/* Suspend the current coroutine until timeout (ms) or explicit wake-up.
 * Returns 0 — externally woken, 1 — timeout.
 */
int cor_sleep_ms(unsigned int ms);

/* Wake up one/all coroutines waiting on an object (opaque token).
 * Used to implement wait/notify pattern.
 */
typedef void *cor_wait_token_t;
void cor_wait_on(cor_wait_token_t token);
void cor_notify_one(cor_wait_token_t token);
void cor_notify_all(cor_wait_token_t token);
void cor_wait_cleanup(void);

/* -----------------------
   Diagnostics / debugging
   ----------------------- */
const char *coro_state_name(coro_t *c); /* "READY"/"RUNNING"/"EXITED" */
void coro_dump_stats(coro_sched_t *sched); /* print statistics to stderr */

#ifdef __cplusplus
}
#endif

#endif /* COROUTINE_POOL_H */