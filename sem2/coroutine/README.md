# RepaCoro - Библиотека корутин на C

## Сборка

### Требования

- GCC или Clang с поддержкой C99
- Linux/Unix система (используется `ucontext.h`)
- Make

### Компиляция
```bash
make
```

Это создаст:
- `target/libcoroutine.a` - статическую библиотеку
- `target/test_*` - тестовые программы

### Запуск тестов
```bash
make run-tests
```

Или отдельные тесты:
```bash
./target/test_mutex
./target/test_sleep
./target/test_rwlock
# и т.д.
```

### Очистка
```bash
make clean
```

## Базовый пример
```c
#include "coroutine_pool.h"
#include <stdio.h>

void worker(void *arg) {
    int id = (int)(long)arg;

    for (int i = 0; i < 5; i++) {
        printf("Worker %d: iteration %d\n", id, i);
        cor_yield();  // отдаем управление
    }
}

int main(void) {
    // Создаем планировщик (max 100 корутин, стек по умолчанию)
    coro_sched_t *sched = coro_sched_create(100, 0);

    // Создаем корутины
    for (int i = 0; i < 3; i++) {
        coro_create(sched, worker, (void*)(long)i, 0);
    }

    // Запускаем планировщик
    cor_run(sched);

    // Освобождаем ресурсы
    coro_sched_destroy(sched);

    return 0;
}
```

## Стратегия планирования

### Выбранная стратегия: FIFO (First-In-First-Out)

RepaCoro использует простую FIFO очередь для готовых корутин.

#### Как работает:

1. Корутины добавляются в конец очереди при:
   - Создании (`coro_create`)
   - Добровольной передаче управления (`cor_yield`)
   - Пробуждении после ожидания (unlock mutex, notify, sleep)

2. Планировщик берет корутины с **начала очереди**

3. Текущая корутина выполняется до:
   - `cor_yield()` - добавляется обратно в конец очереди
   - Блокировки на примитиве - переходит в состояние WAITING
   - `cor_sleep_ms()` - переходит в состояние SLEEPING
   - Завершения - удаляется

#### Преимущества:

- Простота и предсказуемость - легко понять порядок выполнения
- Все корутины получают равное время CPU
- Низкие накладные расходы - O(1) операции добавления/извлечения
- Проще отлаживать и тестировать

#### Недостатки:

- Нет приоритетов
- Нет вытеснения

## Коды ошибок
```c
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
    CORO_ERROR_PERMISSION_DENIED // нет прав
```

Получить описание ошибки:
```c
const char *coro_strerror(int error);
```

## Диагностика
```c
// Получить состояние корутины
const char *state = coro_state_name(coro);

// Статистика планировщика
coro_dump_stats(sched);

// Подсчет корутин
size_t ready = cor_count_ready(sched);
size_t waiting = cor_count_waiting(sched);
size_t sleeping = cor_count_sleeping(sched);
size_t total = cor_count_total(sched);
```

## Отладка

### Valgrind
```bash
make valgrind
```