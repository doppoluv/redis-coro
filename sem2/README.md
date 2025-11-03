# Repa

Repa - in-memory key-value хранилище с протоколом RESP2 и параллельной обработкой клиентских запросов на POSIX-потоках.

## Архитектура

### Основные компоненты
- **KVStore** - хэш-таблица для хранения key-value пар с поддержкой TTL
- **Worker Pool** - пул рабочих потоков для обработки клиентских соединений
- **Eviction Thread** - фоновый поток для вытеснения устаревших данных
- **Statistics** - система сбора метрик производительности
- **Authentication** - базовая аутентификация клиентов

## Механизмы работы

### 1. Балансировка работы между потоками
Модель Repa для равномерного распределения нагрузки:

```
Client Connections -> Listen Socket -> Worker Pool
                            |
                    Shared accept_lock
                            |
                    Each worker accepts independently
```

**Принцип работы:**
- Все рабочие потоки конкурируют за один общий слушающий сокет
- Mutex accept_lock обеспечивает атомарность операции accept()
- Поток, первым захвативший мьютекс, принимает новое соединение
- После обработки клиента поток возвращается к ожиданию следующего соединения

### 2. Синхронизация общих структур данных

#### Хэш-таблица
Хэш-таблица использует fine grained locking для минимизации конфликтов:

```c
#define HASH_TABLE_SIZE 1024

typedef struct {
    KVEntry* buckets[HASH_TABLE_SIZE];
    pthread_rwlock_t locks[HASH_TABLE_SIZE];  // Отдельная блокировка на бакет
    // ...
} KVStore;
```

**Блокировки:**
- GET операции используют pthread_rwlock_rdlock()
- SET/DEL операции используют pthread_rwlock_wrlock()
- Для GET с обновлением LRU сначала берём pthread_rwlock_rdlock(), затем обловляем до pthread_rwlock_wrlock()

#### LRU список
LRU реализован как двусвязный список с отдельным мьютексом:

```c
typedef struct {
    KVEntry* lru_head;  // Недавно использованные
    KVEntry* lru_tail;  // Давно не использованные
    pthread_mutex_t lru_lock;
} KVStore;
```

**Операции:**
- kvstore_lru_add() - добавление в начало списка
- kvstore_lru_remove() - удаление из списка
- kvstore_lru_touch() - обновление access time, перемещение в начало списка

#### Memory tracking
Учёт памяти с атомарными операциями:

```c
pthread_mutex_lock(&store->memory_lock);
store->used_memory += entry_size;
store->total_entries++;
pthread_mutex_unlock(&store->memory_lock);
```

### 3. Вытеснение записей
Реализованы два механизма вытеснения:

#### TTL-based eviction
Фоновый поток eviction_thread периодически сканирует хэш-таблицу и проверяет нет ли записей с истёкшим TTL:

```c
static void* eviction_thread_func(void* arg) {
    while (server->eviction.running && !server->shutdown_requested) {
        // ...
        // Очищаем истёкшие по TTL значения
        int expired = kvstore_cleanup_expired(&server->store);
        if (expired > 0) {
            pthread_mutex_lock(&server->stats.stats_lock);
            server->stats.expired_removals += expired;
            pthread_mutex_unlock(&server->stats.stats_lock);
        }
        // ...
    }
}
```

**Алгоритм очистки:**
1. Проходим по всем бакетам хэш-таблицы
2. Для каждой записи проверяем entry->expire_at
3. Если time(NULL) >= expire_at, удаляем запись
4. Обновляем счётчики памяти и статистики

#### LRU eviction
При превышении порога памяти (80% от max_memory) запускается вытеснение kvstore_evict_lru

**Политика вытеснения:**
- Вытесняется 5% от текущего количества записей (минимум 5 записей)
- Приоритет на удаление имеют записи с наименьшим last_access временем
- Вытеснение происходит синхронно при SET, если память закончилась

### 4. Graceful Shutdown
Корректное завершение работы реализовано в несколько этапов:

#### 1: Получение сигнала

```c
static void signal_handler(int sig) {
    if (sig == SIGINT || sig == SIGTERM || sig == SIGQUIT) {
        if (!shutdown_signal_received) {
            shutdown_signal_received = 1;
            log_info("Received shutdown signal (SIG%d)", sig);
            global_server.shutdown_requested = true;
        }
    }
}
```

#### 2: Остановка Eviction Thread

```c
void eviction_thread_stop(EvictionThread* et) {
    et->running = false;
    
    // Ждём завершения потока с таймаутом 5 секунд
    int ret = pthread_timedjoin_np(et->thread, NULL, &timeout);
    
    if (ret == 0) {
        log_info("Eviction thread stopped gracefully");
    } else if (ret == ETIMEDOUT) {
        int cancel_ret = pthread_cancel(et->thread);
            
        int join_ret = pthread_join(et->thread, NULL);
        if (join_ret == 0) {
            log_info("Eviction thread cancelled and joined successfully");
        } else {
            log_error("Eviction thread still alive after cancel, using tgkill(SIGKILL)");
            int kill_ret = syscall(SYS_tgkill, pid, kernel_tid, SIGKILL);
        }
    }
}
```

#### Этап 3: Остановка Worker Pool

```c
void server_shutdown(Server* server) {
    // 1. Закрываем слушающий сокет
    shutdown(server->workers.listen_fd, SHUT_RDWR);
    close(server->workers.listen_fd);
    for (int i = 0; i < server->workers.count; i++) {
        // 2. Ждём завершения всех worker потоков (таймаут 5 сек)
        int ret = pthread_timedjoin_np(tid, &retval, &timeout);
        // 3. Если поток не завершился - cancel + join
        // 4. Если всё ещё не завершился - tgkill(SIGKILL)
    }
}
```

#### Этап 4: Cleanup

```c
static void worker_cleanup(void* arg) {
    // Закрываем клиентский сокет, если он открыт
    if (data->client_fd > 0) {
        close(data->client_fd);
        data->client_fd = -1;
    }
    
    if (data->server) {
        pthread_mutex_lock(&data->server->stats.stats_lock);
        if (data->server->stats.current_connections > 0) {
            data->server->stats.current_connections--;
        }
        pthread_mutex_unlock(&data->server->stats.stats_lock);
    }
}

static void* worker_thread(void* arg) {
    pthread_cleanup_push(worker_cleanup, &cleanup_data);
    // ... работа потока ...
    pthread_cleanup_pop(1);
}
```

- Все активные клиентские соединения корректно закрываются
- Сохраняется целостность данных в памяти
- Все ресурсы освобождаются

### 5. Низкое потребление CPU в простое

#### Блокирующий accept()

```c
static void* worker_thread(void* arg) {
    while (!server->shutdown_requested) {
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);
        int client_fd = accept(server->workers.listen_fd, (struct sockaddr*)&addr, &len);
        
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EBADF) {
                break;
            }
            continue;
        }
    }
}
```

**Преимущества:**
- Потоки блокируются в системном вызове accept() без busy-wait
- Планировщик ОС убирает потоки из очереди исполнения
- CPU usage в простое: ~0%

## Статистика

### Собираемые метрики

```c
typedef struct {
    // Запросы
    uint64_t total_commands;
    uint64_t cmd_get;
    uint64_t cmd_set;
    uint64_t cmd_del;
    // Кэш
    uint64_t cache_hits;
    uint64_t cache_misses;
    // Подключения
    uint64_t total_connections;
    uint64_t current_connections;
    // Вытеснение
    uint64_t evictions; // LRU evictions
    uint64_t expired_removals; // TTL cleanup
    // Время работы
    time_t start_time;
    pthread_mutex_t stats_lock;
} ServerStats;
```

### Пример вывода STATS

```
 1) "REPA Statistics"
 2) "1. Requests"
 3) "  total_commands: 25"
 4) "  cmd_get: 7"
 5) "  cmd_set: 4"
 6) "  cmd_del: 0"
 7) "2. Cache"
 8) "  cache_hits: 6"
 9) "  cache_misses: 1"
10) "  hit_ratio: 85.7%"
11) "3. Memory"
12) "  used: 68 bytes / 256 MiB (0.000%)"
13) "  total_entries: 1"
14) "4. Eviction"
15) "  evictions: 0"
16) "  expired_removals: 2"
17) "  eviction_enabled: yes"
18) "5. Connections"
19) "  current: 1"
20) "  total: 3"
21) "  uptime: 0h 3m 3s"
```

## Конфигурация

### Файл repa.conf

```conf
port = 23209

default_user = admin
default_password = admin

max_memory_mb = 256
default_ttl = 0

workers = 4

log_level = info
log_output = repa.log

enable_eviction = 1
eviction_interval = 10
```

## Клиент repactl

Интерактивный REPL-клиент с поддержкой:
- История команд
- Безопасный ввод пароля

```bash
./repactl --user admin --addr 127.0.0.1 --port 23209
Password: 

Connecting to 127.0.0.1:23209
Connected successfully!

Authenticated successfully as admin

Repa CLI - Type 'HELP' for commands, 'EXIT' to exit

127.0.0.1:23209> SET test "Hello"
OK
127.0.0.1:23209> GET test
"Hello"
127.0.0.1:23209> EXIT
```