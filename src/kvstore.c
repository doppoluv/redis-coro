#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>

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
    
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "KVStore initialized: max_memory=%ld MB", max_memory_mb);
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
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "KVStore destroyed");
}

// Добавление в начало LRU списка
void kvstore_lru_add(KVStore* store, KVEntry* entry) {
    pthread_mutex_lock(&store->lru_lock);
    
    entry->lru_prev = NULL;
    entry->lru_next = store->lru_head;
    
    if (store->lru_head) {
        store->lru_head->lru_prev = entry;
    }
    store->lru_head = entry;
    
    if (!store->lru_tail) {
        store->lru_tail = entry;
    }
    
    pthread_mutex_unlock(&store->lru_lock);
}

// Уддаление записи из LRU списка
void kvstore_lru_remove(KVStore* store, KVEntry* entry) {
    pthread_mutex_lock(&store->lru_lock);
    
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
    
    pthread_mutex_unlock(&store->lru_lock);
}

// Обновление access time
void kvstore_lru_touch(KVStore* store, KVEntry* entry) {
    entry->last_access = time(NULL);
    entry->access_count++;

    // Перенос запииси в начало списка
    kvstore_lru_remove(store, entry);
    kvstore_lru_add(store, entry);
}

// Вытеснение count записей по LRU
int kvstore_evict_lru(KVStore* store, int count) {
    int evicted = 0;
    
    pthread_mutex_lock(&store->lru_lock);
    
    // Идем от самых старыъ записей
    KVEntry* entry = store->lru_tail;
    
    while (entry && evicted < count) {
        KVEntry* prev = entry->lru_prev;
        
        unsigned int index = hash(entry->key);
        
        pthread_rwlock_wrlock(&store->locks[index]);
        
        // Ищем запись в цепочке бакета
        KVEntry* bucket_entry = store->buckets[index];
        KVEntry* bucket_prev = NULL;
        while (bucket_entry) {
            if (bucket_entry == entry) {
                if (bucket_prev) {
                    bucket_prev->next = bucket_entry->next;
                } else {
                    store->buckets[index] = bucket_entry->next;
                }
                
                size_t freed = sizeof(KVEntry) + strlen(entry->key) + 1 + strlen(entry->value) + 1;
                
                pthread_mutex_lock(&store->memory_lock);
                store->used_memory -= freed;
                store->total_entries--;
                pthread_mutex_unlock(&store->memory_lock);
                
                write_log(FILESTREAM, LOG_DEBUG, __FILE__, __LINE__, "Evicted key: %s (age: %lds)", 
                          entry->key, time(NULL) - entry->last_access);
                
                // Удаляем из LRU списка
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
                
                free(entry->key);
                free(entry->value);
                free(entry);
                
                evicted++;
                break;
            }
            
            bucket_prev = bucket_entry;
            bucket_entry = bucket_entry->next;
        }
        
        pthread_rwlock_unlock(&store->locks[index]);
        entry = prev;
    }
    
    pthread_mutex_unlock(&store->lru_lock);
    
    if (evicted > 0) {
        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "LRU eviction: removed %d entries", evicted);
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
                
                kvstore_lru_remove(store, entry);
                
                size_t freed = sizeof(KVEntry) + strlen(entry->key) + 1 + strlen(entry->value) + 1;
                
                pthread_mutex_lock(&store->memory_lock);
                store->used_memory -= freed;
                store->total_entries--;
                pthread_mutex_unlock(&store->memory_lock);
                
                write_log(FILESTREAM, LOG_DEBUG, __FILE__, __LINE__, "Expired key: %s", entry->key);
                
                free(entry->key);
                free(entry->value);
                free(entry);
                
                cleaned++;
            } else {
                prev = entry;
            }
            
            entry = next;
        }
        
        pthread_rwlock_unlock(&store->locks[i]);
    }
    
    if (cleaned > 0) {
        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "TTL cleanup: removed %d expired entries", cleaned);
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
            
            kvstore_lru_touch(store, entry);
            
            pthread_rwlock_unlock(&store->locks[index]);
            return 0;
        }

        prev = entry;
        entry = entry->next;
    }
    
    // Проверяем лимит памяти
    pthread_mutex_lock(&store->memory_lock);
    int64_t needed = store->used_memory + entry_size;
    pthread_mutex_unlock(&store->memory_lock);
    
    // Если превышен лимит - вытесняем старые записи
    if (needed > store->max_memory) {
        pthread_rwlock_unlock(&store->locks[index]);
        
        // Вытесняем 5% от текущих записей или минимум 5 записей
        int to_evict = store->total_entries / 20;
        if (to_evict < 5) {
            to_evict = 5;
        }

        write_log(FILESTREAM, LOG_WARNING, __FILE__, __LINE__, "Memory limit approaching, evicting %d entries", to_evict);
        
        int evicted = kvstore_evict_lru(store, to_evict);
        
        if (evicted == 0) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to evict entries, memory limit reached");
            return -1;
        }
        
        pthread_rwlock_wrlock(&store->locks[index]);
    }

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
        store->buckets[index] = new_entry;
    }
    
    // Добавляем в LRU список
    kvstore_lru_add(store, new_entry);
    
    pthread_rwlock_unlock(&store->locks[index]);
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
            
            pthread_rwlock_unlock(&store->locks[index]);
            pthread_rwlock_wrlock(&store->locks[index]);
            
            KVEntry* recheck = store->buckets[index];
            while (recheck) {
                if (recheck == entry && strcmp(recheck->key, key) == 0) {
                    if (recheck->expire_at > 0 && time(NULL) >= recheck->expire_at) {
                        pthread_rwlock_unlock(&store->locks[index]);
                        return NULL;
                    }
                    
                    kvstore_lru_touch(store, recheck);
                    char* result = strdup(recheck->value);
                    pthread_rwlock_unlock(&store->locks[index]);
                    return result;
                }

                recheck = recheck->next;
            }
            
            pthread_rwlock_unlock(&store->locks[index]);
            return NULL;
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
            
            pthread_rwlock_unlock(&store->locks[index]);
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