#ifndef COROUTINE_POOL_H
#define COROUTINE_POOL_H

#include <stddef.h>
#include <stdint.h>
#include <ucontext.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct coro_t coro_t;
typedef struct cor_queue_t cor_queue_t;
typedef struct coro_sched_t coro_sched_t;
typedef struct cor_io_reactor_t cor_io_reactor_t;
typedef void (*coro_fn_t)(void *arg);

coro_t *coro_current(void);

// Состояния корутины
enum coro_state {
    CORO_READY,
    CORO_RUNNING,
    CORO_WAITING,
    CORO_SLEEPING,
    CORO_IO_WAIT,
    CORO_EXITED
};

// Типы ожидания
enum coro_io_wait_type {
    CORO_IO_NONE = 0,
    CORO_IO_READ = 1,
    CORO_IO_WRITE = 2,
    CORO_IO_ACCEPT = 4,
    CORO_IO_CONNECT = 8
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
    struct coro_t *ready_next;

    cor_queue_t *join_waiters;
    int detached;

    uint64_t wake_time;

    int io_fd;
    uint32_t io_events;
    uint64_t io_timeout;
    int io_result;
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

    cor_io_reactor_t *io_reactor;
    int is_thread_local;
};

typedef struct cor_queue_t {
    coro_t *head;
    coro_t *tail;
} cor_queue_t;

int cor_join(coro_t *target);
int cor_detach(coro_t *coro);


enum coro_error {
    CORO_SUCCESS = 0,            // успех
    CORO_ERROR_INVALID_ARG,      // некорректный аргумент
    CORO_ERROR_NO_MEMORY,        // ошибка выделения памяти
    CORO_ERROR_LIMIT_EXCEEDED,   // превышено ограничение на кол-во корутин
    CORO_ERROR_NOT_COROUTINE,    // вызов не из корутины
    CORO_ERROR_DETACHED,         // доступ к детач
    CORO_ERROR_SELF_JOIN,        // join на себя
    CORO_ERROR_ALREADY_JOINED,   // уже joined
    CORO_ERROR_SYSTEM,           // системная ошибка
    CORO_ERROR_BUSY,             // мьютекс занят
    CORO_ERROR_PERMISSION_DENIED,// нет прав
    CORO_ERROR_TIMEOUT,          // таймаут истёк
    CORO_ERROR_CLOSED,           // канал закрыт
    CORO_ERROR_IO_ERROR          // ошибка IO
};

const char *coro_strerror(int error);

/* Create a scheduler/coroutine pool.
 * max_coroutines — the maximum number of simultaneously existing coroutines.
 * stack_size — default stack size for new coroutines (if 0, uses default value).
 * Returns NULL on failure.
 */
coro_sched_t *coro_sched_create(size_t max_coroutines, size_t stack_size);

/* Free the scheduler and all resources (should be called after cor_sched_shutdown). */
int coro_sched_destroy(coro_sched_t *sched);

/* Initialization/shutdown (alternative to create/destroy). */
int coro_sched_init(coro_sched_t *sched, size_t max_coroutines, size_t stack_size);
int coro_sched_shutdown(coro_sched_t *sched);

/* Create a coroutine and add it to the pool: returns a pointer to the object or NULL.
 * func — coroutine function; arg — argument; stack_size — stack size (0 = default).
 */
coro_t *coro_create(coro_sched_t *sched, coro_fn_t func, void *arg, size_t stack_size);

coro_sched_t *coro_sched_get_current(void);
int coro_sched_set_current(coro_sched_t *sched);

/* Unique coroutine ID (within the scheduler) */
uint64_t coro_id(coro_t *c);

/* Explicitly yield control to the scheduler:
 * — some other READY coroutine will resume according to the scheduler policy.
 * — if there are no other ready coroutines, control returns to the current one.
 */
int cor_yield(void);

/* Terminate the current coroutine (does not return) */
void cor_exit(void) __attribute__((noreturn));

void sched(coro_t *coro);
/* Run the scheduler loop: blocking function that executes coroutines
 * until all coroutines finish or an interruption occurs.
 */
int cor_run(coro_sched_t *sched);
size_t cor_count_sleeping(coro_sched_t *sched);

/* Return the number of coroutines in different states (ready/waiting/finished) */
size_t cor_count_ready(coro_sched_t *sched);
size_t cor_count_waiting(coro_sched_t *sched);
size_t cor_count_total(coro_sched_t *sched);
size_t cor_count_io_waiting(coro_sched_t *sched);

/* -----------------------
   Synchronization primitives
   (cooperative — works within a single thread)
   ----------------------- */

/* Coroutine queue (opaque) — used internally by primitives */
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

int cor_mutex_init(cor_mutex_t *m);
int cor_mutex_lock(cor_mutex_t *m);    /* suspends the coroutine if locked */
int  cor_mutex_trylock(cor_mutex_t *m); /* returns 0 on success, !0 on failure immediately */
int cor_mutex_unlock(cor_mutex_t *m);  /* only owner can unlock */
int cor_mutex_destroy(cor_mutex_t *m);

/* Semaphore */
typedef struct {
    int value;
    cor_queue_t *waiters;
} cor_semaphore_t;

int cor_sem_init(cor_semaphore_t *s, int initial);
int cor_sem_wait(cor_semaphore_t *s);
int  cor_sem_trywait(cor_semaphore_t *s);
int cor_sem_post(cor_semaphore_t *s);
int cor_sem_destroy(cor_semaphore_t *s);

/* Read-Write lock (cooperative semantics) */
typedef struct {
    int readers;
    int writer;            /* 0/1 */
    cor_queue_t *r_waiters;
    cor_queue_t *w_waiters;
} cor_rwlock_t;

int cor_rwlock_init(cor_rwlock_t *rw);
int cor_rwlock_rdlock(cor_rwlock_t *rw);
int  cor_rwlock_tryrdlock(cor_rwlock_t *rw);
int cor_rwlock_wrlock(cor_rwlock_t *rw);
int  cor_rwlock_trywrlock(cor_rwlock_t *rw);
int cor_rwlock_unlock(cor_rwlock_t *rw);
int cor_rwlock_destroy(cor_rwlock_t *rw);

/* -----------------------
   Timeouts and event waiting
   ----------------------- */

/* Suspend the current coroutine until timeout (ms) or explicit wake-up.
 * Returns 0 — externally woken, 1 — timeout.
 */
int cor_sleep_ms(unsigned int ms);
int cor_process_sleeping(coro_sched_t *sched);
uint64_t get_current_time_ms(void);

/* Wake up one/all coroutines waiting on an object (opaque token).
 * Used to implement wait/notify pattern.
 */
typedef void *cor_wait_token_t;
int cor_wait_on(cor_wait_token_t token);
int cor_notify_one(cor_wait_token_t token);
int cor_notify_all(cor_wait_token_t token);
int cor_wait_cleanup(void);

/* -----------------------
   Diagnostics / debugging
   ----------------------- */
const char *coro_state_name(coro_t *c); /* "READY"/"RUNNING"/"EXITED" */
int coro_dump_stats(coro_sched_t *sched); /* print statistics to stderr */

#ifdef __cplusplus
}
#endif

#endif /* COROUTINE_POOL_H */