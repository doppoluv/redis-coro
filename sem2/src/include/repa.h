#ifndef REPA_H
#define REPA_H

#include "coroutine_pool.h"
#include "coroutine_io.h"
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <stdbool.h>
#include <bits/pthreadtypes.h>

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#define MAX_WORKERS 256
#define HASH_TABLE_SIZE 131072
#define READ_BUFFER_SIZE 4096
#define MAX_COROS_PER_WORKER 1024

// Конфигурация сервера
typedef struct {
    int port;
    int workers;
    int64_t max_memory_mb;
    int default_ttl;
    char* log_level;
    char* log_output;
    char* default_user;
    char* default_password;
    bool enable_eviction;
    int eviction_interval;
} ServerConfig;

// Структура бакета
typedef struct KVEntry {
    char* key;
    char* value;
    time_t expire_at;
    time_t last_access;
    uint64_t access_count;
    struct KVEntry* next;
    struct KVEntry* lru_prev;
    struct KVEntry* lru_next;
} KVEntry;

// Структура хэш таблицы
typedef struct {
    KVEntry* buckets[HASH_TABLE_SIZE];
    pthread_rwlock_t locks[HASH_TABLE_SIZE];
    int64_t used_memory;
    int64_t max_memory;
    pthread_mutex_t memory_lock;

    // LRU список
    KVEntry* lru_head;
    KVEntry* lru_tail;
    pthread_mutex_t lru_lock;
    uint64_t total_entries;
} KVStore;

// Поток вытеснения
typedef struct {
    pthread_t thread;
    bool running;
    int check_interval_sec;
    struct Server* server;
} EvictionThread;

// Статистика работы сервера (STATS)
typedef struct {
    uint64_t total_commands;
    uint64_t cmd_get;
    uint64_t cmd_set;
    uint64_t cmd_del;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t total_connections;
    uint64_t current_connections;
    uint64_t evictions;
    uint64_t expired_removals;
    time_t start_time;
    pthread_mutex_t stats_lock;
} ServerStats;

// Структура клиента
typedef struct {
    int fd;
    bool authenticated;
    char read_buffer[READ_BUFFER_SIZE];
    int read_pos;
    int write_pos;
} Client;

// Воркер с корутинами
typedef struct {
    pthread_t thread;
    coro_sched_t* sched;
    cor_io_reactor_t* reactor;
    int worker_id;
    struct Server* server;
} CoroWorker;

// Пул воркеров
typedef struct {
    CoroWorker workers[MAX_WORKERS];
    int count;
    int listen_fd;
    bool running;
} WorkerPool;

// Структура сервера
typedef struct Server {
    ServerConfig config;
    KVStore store;
    ServerStats stats;
    WorkerPool workers;
    EvictionThread eviction;
    volatile bool shutdown_requested;
} Server;

// Кандидат на вытеснение
typedef struct {
    char* key_copy;
    unsigned int index;
    time_t age;
} EvictCandidate;

int server_init(Server* server, ServerConfig* config);
int server_start(Server* server);
void server_shutdown(Server* server);
void server_destroy(Server* server);

int kvstore_init(KVStore* store, int64_t max_memory_mb);
void kvstore_destroy(KVStore* store);
int kvstore_set(KVStore* store, const char* key, const char* value, int ttl);
char* kvstore_get(KVStore* store, const char* key);
int kvstore_del(KVStore* store, const char* key);
int kvstore_expire(KVStore* store, const char* key, int seconds);
int kvstore_ttl(KVStore* store, const char* key);

void kvstore_lru_touch(KVEntry* entry);
void kvstore_lru_remove(KVStore* store, KVEntry* entry);
void kvstore_lru_add(KVStore* store, KVEntry* entry);
int kvstore_evict_lru(KVStore* store, int count);
int kvstore_cleanup_expired(KVStore* store);

int eviction_thread_start(EvictionThread* et, Server* server);
void eviction_thread_stop(EvictionThread* et);

void stats_init(ServerStats* stats);
void stats_increment(ServerStats* stats, const char* counter);

#endif // REPA_H