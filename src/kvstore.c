#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    store->used_memory = 0;
    store->max_memory = max_memory_mb * 1024 * 1024;
    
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
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "KVStore destroyed");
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
            
            pthread_rwlock_unlock(&store->locks[index]);
            return 0;
        }

        prev = entry;
        entry = entry->next;
    }
    
    // Проверка и добавление памяти для нового kv значения
    pthread_mutex_lock(&store->memory_lock);
    if ((int64_t)(store->used_memory + entry_size) > store->max_memory) {
        pthread_mutex_unlock(&store->memory_lock);
        pthread_rwlock_unlock(&store->locks[index]);
        write_log(FILESTREAM, LOG_WARNING, __FILE__, __LINE__, "Memory limit reached");
        return -1;
    }
    store->used_memory += entry_size;
    pthread_mutex_unlock(&store->memory_lock);
    
    KVEntry* new_entry = malloc(sizeof(KVEntry));
    new_entry->key = strdup(key);
    new_entry->value = strdup(value);
    new_entry->expire_at = ttl > 0 ? time(NULL) + ttl : 0;
    new_entry->next = NULL;
    
    // Добавляем новое значение в конец цепочки в бакете
    if (prev) {
        prev->next = new_entry;
    } else {
        store->buckets[index] = new_entry;
    }
    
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
            
            // Память, которую занимает удаляемое значение 
            size_t freed = sizeof(KVEntry) + (strlen(entry->key) + 1) + (strlen(entry->value) + 1);
            
            pthread_mutex_lock(&store->memory_lock);
            store->used_memory -= freed;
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