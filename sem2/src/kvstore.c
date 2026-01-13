#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>

const int MAX_EVICT_PER_BATCH = 100000;

// Вычисление хэша
static unsigned int hash(const char* key) {
    unsigned int hash = 23209;
    int c;
    while ((c = *key++)) {
        hash = ((hash << 5) + hash) + c;
    }
    return hash % HASH_TABLE_SIZE;
}

int kvstore_init(KVStore* store, int64_t max_memory_mb) {
    memset(store->buckets, 0, sizeof(store->buckets));

    // Инициализация rw локов для всех бакетов
    for (int i = 0; i < HASH_TABLE_SIZE; i++) {
        if (pthread_rwlock_init(&store->locks[i], NULL) != 0) {
            return -1;
        }
    }

    pthread_mutex_init(&store->memory_lock, NULL);
    pthread_mutex_init(&store->lru_lock, NULL);
    store->used_memory = 0;
    store->max_memory = max_memory_mb * 1024 * 1024;
    store->lru_head = NULL;
    store->lru_tail = NULL;
    store->total_entries = 0;

    log_info("KVStore initialized: max_memory=%ld MB", max_memory_mb);
    return 0;
}

void kvstore_destroy(KVStore* store) {
    for (int i = 0; i < HASH_TABLE_SIZE; i++) {
        pthread_rwlock_wrlock(&store->locks[i]);

        // По цепочке очищаем все kv значения в бакете
        KVEntry* entry = store->buckets[i];
        while (entry) {
            KVEntry* next = entry->next;
            free(entry->key);
            free(entry->value);
            free(entry);
            entry = next;
        }

        pthread_rwlock_unlock(&store->locks[i]);
        pthread_rwlock_destroy(&store->locks[i]);
    }

    pthread_mutex_destroy(&store->memory_lock);
    pthread_mutex_destroy(&store->lru_lock);
    log_info("KVStore destroyed");
}

// Добавление в начало LRU списка (вызывается с захваченным lru_lock)
static void lru_add_locked(KVStore* store, KVEntry* entry) {
    entry->lru_prev = NULL;
    entry->lru_next = store->lru_head;

    if (store->lru_head) {
        store->lru_head->lru_prev = entry;
    }
    store->lru_head = entry;

    if (!store->lru_tail) {
        store->lru_tail = entry;
    }
}

void kvstore_lru_add(KVStore* store, KVEntry* entry) {
    pthread_mutex_lock(&store->lru_lock);
    lru_add_locked(store, entry);
    pthread_mutex_unlock(&store->lru_lock);
}

// Удаление записи из LRU списка (вызывается с захваченным lru_lock)
static void lru_remove_locked(KVStore* store, KVEntry* entry) {
    if (entry->lru_prev) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else {
        store->lru_head = entry->lru_next;
    }

    if (entry->lru_next) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else {
        store->lru_tail = entry->lru_prev;
    }

    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

void kvstore_lru_remove(KVStore* store, KVEntry* entry) {
    pthread_mutex_lock(&store->lru_lock);
    lru_remove_locked(store, entry);
    pthread_mutex_unlock(&store->lru_lock);
}

// Обновление access time
void kvstore_lru_touch(KVEntry* entry) {
    entry->last_access = time(NULL);
    __atomic_add_fetch(&entry->access_count, 1, __ATOMIC_RELAXED);
}

// Вытеснение count записей по LRU
int kvstore_evict_lru(KVStore* store, int count) {
    if (count <= 0) {
        return 0;
    }

    if (count > MAX_EVICT_PER_BATCH) {
        count = MAX_EVICT_PER_BATCH;
    }

    int evicted = 0;
    time_t now = time(NULL);

    EvictCandidate* candidates = malloc(count * sizeof(EvictCandidate));
    if (!candidates) {
        log_error("Failed to allocate candidates array");
        return 0;
    }

    int candidate_count = 0;

    // Собираем кандидатов
    time_t min_age = 5;
    time_t max_age = 0;

    int buckets_to_sample = HASH_TABLE_SIZE / 10; // 10%
    int step = HASH_TABLE_SIZE / buckets_to_sample;

    for (int i = 0; i < HASH_TABLE_SIZE && candidate_count < count * 2; i += step) {
        if (pthread_rwlock_tryrdlock(&store->locks[i]) != 0) {
            continue;
        }

        KVEntry* entry = store->buckets[i];
        int entries_from_bucket = 0;

        while (entry && entries_from_bucket < 10) { // максимум 10 элементов из бакета
            time_t age = now - entry->last_access;

            if (age >= min_age) {
                if (candidate_count < count || age > max_age) {
                    char* key_copy = strdup(entry->key);
                    if (key_copy) {
                        if (candidate_count < count) {
                            candidates[candidate_count].key_copy = key_copy;
                            candidates[candidate_count].index = i;
                            candidates[candidate_count].age = age;

                            if (age < max_age || candidate_count == 0) {
                                max_age = age;
                            }

                            candidate_count++;
                        } else {
                            int min_idx = 0;
                            time_t min = candidates[0].age;
                            for (int j = 1; j < count; j++) {
                                if (candidates[j].age < min) {
                                    min = candidates[j].age;
                                    min_idx = j;
                                }
                            }

                            free(candidates[min_idx].key_copy);
                            candidates[min_idx].key_copy = key_copy;
                            candidates[min_idx].index = i;
                            candidates[min_idx].age = age;

                            max_age = min;
                            for (int j = 0; j < count; j++) {
                                if (candidates[j].age < max_age) {
                                    max_age = candidates[j].age;
                                }
                            }
                        }

                        entries_from_bucket++;
                    }
                }
            }

            entry = entry->next;
        }

        pthread_rwlock_unlock(&store->locks[i]);
    }

    if (candidate_count == 0) {
        free(candidates);
        log_warning("No eviction candidates found");
        return 0;
    }

    log_debug("Found %d eviction candidates (min_age=%ld)", candidate_count, min_age);

    for (int i = 0; i < candidate_count; i++) {
        unsigned int index = candidates[i].index;
        char* key = candidates[i].key_copy;

        if (pthread_rwlock_trywrlock(&store->locks[index]) != 0) {
            free(candidates[i].key_copy);
            continue;
        }

        // Ищем запись в цепочке бакета
        KVEntry* entry = store->buckets[index];
        KVEntry* prev = NULL;

        while (entry) {
            if (strcmp(entry->key, key) == 0) {
                if (prev) {
                    prev->next = entry->next;
                } else {
                    store->buckets[index] = entry->next;
                }

                pthread_rwlock_unlock(&store->locks[index]);
                pthread_mutex_lock(&store->lru_lock);
                lru_remove_locked(store, entry);
                pthread_mutex_unlock(&store->lru_lock);

                // Обновляем счётчики памяти
                size_t freed = sizeof(KVEntry) + strlen(entry->key) + 1 + strlen(entry->value) + 1;

                pthread_mutex_lock(&store->memory_lock);
                store->used_memory -= freed;
                store->total_entries--;
                pthread_mutex_unlock(&store->memory_lock);

                // log_debug("Evicted key: %s (age: %lds)", entry->key, candidates[i].age);

                free(entry->key);
                free(entry->value);
                free(entry);

                evicted++;

                free(candidates[i].key_copy);
                break;
            }

            prev = entry;
            entry = entry->next;
        }

        if (entry == NULL) {
            pthread_rwlock_unlock(&store->locks[index]);
            free(key);
        }
    }

    free(candidates);

    if (evicted > 0) {
        log_info("LRU eviction: removed %d entries", evicted);
    }

    return evicted;
}

// Очистка истёкших записей
int kvstore_cleanup_expired(KVStore* store) {
    int cleaned = 0;
    time_t now = time(NULL);

    for (int i = 0; i < HASH_TABLE_SIZE; i++) {
        pthread_rwlock_wrlock(&store->locks[i]);

        KVEntry* entry = store->buckets[i];
        KVEntry* prev = NULL;

        while (entry) {
            KVEntry* next = entry->next;

            // Проверяем TTL
            if (entry->expire_at > 0 && now >= entry->expire_at) {
                // Удаляем из цепочки бакета
                if (prev) {
                    prev->next = next;
                } else {
                    store->buckets[i] = next;
                }

                pthread_rwlock_unlock(&store->locks[i]);
                pthread_mutex_lock(&store->lru_lock);
                lru_remove_locked(store, entry);
                pthread_mutex_unlock(&store->lru_lock);

                size_t freed = sizeof(KVEntry) + strlen(entry->key) + 1 + strlen(entry->value) + 1;

                pthread_mutex_lock(&store->memory_lock);
                store->used_memory -= freed;
                store->total_entries--;
                pthread_mutex_unlock(&store->memory_lock);

                log_debug("Expired key: %s", entry->key);

                free(entry->key);
                free(entry->value);
                free(entry);

                cleaned++;

                pthread_rwlock_wrlock(&store->locks[i]);

                entry = store->buckets[i];
                prev = NULL;
                continue;
            }

            prev = entry;
            entry = next;
        }

        pthread_rwlock_unlock(&store->locks[i]);
    }

    if (cleaned > 0) {
        log_info("TTL cleanup: removed %d expired entries", cleaned);
    }

    return cleaned;
}

// Добавление kv значения в таблицу (SET)
int kvstore_set(KVStore* store, const char* key, const char* value, int ttl) {
    unsigned int index = hash(key);
    size_t key_size = strlen(key) + 1;
    size_t val_size = strlen(value) + 1;
    size_t entry_size = sizeof(KVEntry) + key_size + val_size;

    pthread_rwlock_wrlock(&store->locks[index]);

    KVEntry* entry = store->buckets[index];
    KVEntry* prev = NULL;

    /* Идём по значениям в бакете
    Заканчиваем либо из-за того что ключ уже существует, либо из-за того что дошли до конца цепочки */
    while (entry) {
        // Если ключ существует, то перезаписываем
        if (strcmp(entry->key, key) == 0) {
            size_t old_val_size = strlen(entry->value) + 1;

            pthread_mutex_lock(&store->memory_lock);
            store->used_memory = store->used_memory - old_val_size + val_size;
            pthread_mutex_unlock(&store->memory_lock);

            free(entry->value);
            entry->value = strdup(value);
            entry->expire_at = ttl > 0 ? time(NULL) + ttl : 0;

            kvstore_lru_touch(entry);

            pthread_rwlock_unlock(&store->locks[index]);
            return 0;
        }

        prev = entry;
        entry = entry->next;
    }

    pthread_rwlock_unlock(&store->locks[index]);

    // Проверяем лимит памяти
    pthread_mutex_lock(&store->memory_lock);
    int64_t needed = store->used_memory + entry_size;
    pthread_mutex_unlock(&store->memory_lock);

    // Если превышен лимит - вытесняем старые записи
    if (needed > store->max_memory) {
        // Вытесняем 5% от текущих записей или минимум 5 записей
        int to_evict = store->total_entries / 20;
        if (to_evict < 5) {
            to_evict = 5;
        }
        if (to_evict > 1000) {
            to_evict = 1000;  // Не больше 1000 за раз
        }

        log_warning("Memory limit approaching, evicting %d entries", to_evict);

        int evicted = kvstore_evict_lru(store, to_evict);

        if (evicted == 0) {
            log_error("Failed to evict entries, memory limit reached");
            return -1;
        }
    }

    pthread_rwlock_wrlock(&store->locks[index]);

    pthread_mutex_lock(&store->memory_lock);
    store->used_memory += entry_size;
    store->total_entries++;
    pthread_mutex_unlock(&store->memory_lock);

    KVEntry* new_entry = malloc(sizeof(KVEntry));
    new_entry->key = strdup(key);
    new_entry->value = strdup(value);
    new_entry->expire_at = ttl > 0 ? time(NULL) + ttl : 0;
    new_entry->last_access = time(NULL);
    new_entry->access_count = 1;
    new_entry->next = NULL;
    new_entry->lru_prev = NULL;
    new_entry->lru_next = NULL;

    // Добавляем новое значение в конец цепочки в бакете
    if (prev) {
        prev->next = new_entry;
    } else {
        if (store->buckets[index]) {
            KVEntry* temp = store->buckets[index];
            while (temp->next) {
                temp = temp->next;
            }
            temp->next = new_entry;
        } else {
            store->buckets[index] = new_entry;
        }
    }

    pthread_rwlock_unlock(&store->locks[index]);

    // Добавляем в LRU список
    kvstore_lru_add(store, new_entry);

    return 0;
}

// Извлечение значения из таблицы (GET)
char* kvstore_get(KVStore* store, const char* key) {
    unsigned int index = hash(key);

    pthread_rwlock_rdlock(&store->locks[index]);

    KVEntry* entry = store->buckets[index];
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            // Проверяем истёк ли TTL
            if (entry->expire_at > 0 && time(NULL) >= entry->expire_at) {
                pthread_rwlock_unlock(&store->locks[index]);
                return NULL;
            }

            kvstore_lru_touch(entry);

            char* result = strdup(entry->value);
            pthread_rwlock_unlock(&store->locks[index]);
            return result;
        }

        entry = entry->next;
    }

    pthread_rwlock_unlock(&store->locks[index]);
    return NULL;
}

// Удаление значения из таблицы (DEL)
int kvstore_del(KVStore* store, const char* key) {
    unsigned int index = hash(key);

    pthread_rwlock_wrlock(&store->locks[index]);

    KVEntry* entry = store->buckets[index];
    KVEntry* prev = NULL;

    // Идем по цепочке kv значений в бакете
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            // Убираем значение из цепочки
            if (prev) {
                prev->next = entry->next;
            } else {
                store->buckets[index] = entry->next;
            }

            pthread_rwlock_unlock(&store->locks[index]);

            // Удаляем из LRU списка
            kvstore_lru_remove(store, entry);

            size_t freed = sizeof(KVEntry) + (strlen(entry->key) + 1) + (strlen(entry->value) + 1);

            pthread_mutex_lock(&store->memory_lock);
            store->used_memory -= freed;
            store->total_entries--;
            pthread_mutex_unlock(&store->memory_lock);

            free(entry->key);
            free(entry->value);
            free(entry);

            return 1;
        }

        prev = entry;
        entry = entry->next;
    }

    pthread_rwlock_unlock(&store->locks[index]);
    return 0;
}

// Добавление TTL для значения (EXPIRE)
int kvstore_expire(KVStore* store, const char* key, int seconds) {
    unsigned int index = hash(key);

    pthread_rwlock_wrlock(&store->locks[index]);

    KVEntry* entry = store->buckets[index];
    // Находим значение в бакете
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            // Устанавливаем время до которого будет жить значение
            entry->expire_at = time(NULL) + seconds;
            pthread_rwlock_unlock(&store->locks[index]);
            return 1;
        }

        entry = entry->next;
    }

    pthread_rwlock_unlock(&store->locks[index]);
    return 0;
}

// Получение TTL для kv значения (TTL)
int kvstore_ttl(KVStore* store, const char* key) {
    unsigned int index = hash(key);

    pthread_rwlock_rdlock(&store->locks[index]);

    KVEntry* entry = store->buckets[index];
    // Находим значение в бакете
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            // Если TTL не было установлено для переменной, то возвращаем -1
            if (entry->expire_at == 0) {
                pthread_rwlock_unlock(&store->locks[index]);
                return -1;
            }

            // Если TTL истекло, то возвращаем -2
            time_t now = time(NULL);
            if (now >= entry->expire_at) {
                pthread_rwlock_unlock(&store->locks[index]);
                return -2;
            }

            int ttl = entry->expire_at - now;
            pthread_rwlock_unlock(&store->locks[index]);
            return ttl;
        }

        entry = entry->next;
    }

    pthread_rwlock_unlock(&store->locks[index]);
    // Если значение не найдено, возвращаем -2
    return -2;
}