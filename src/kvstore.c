#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

int kvstore_set(KVStore* store, const char* key, const char* value, int ttl) {
    unsigned int index = hash(key);
    size_t key_size = strlen(key) + 1;
    size_t val_size = strlen(value) + 1;
    size_t entry_size = sizeof(KVEntry) + key_size + val_size;
    
    pthread_rwlock_wrlock(&store->locks[index]);
    
    KVEntry* entry = store->buckets[index];
    KVEntry* prev = NULL;
    
    while (entry) {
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
    
    if (prev) {
        prev->next = new_entry;
    } else {
        store->buckets[index] = new_entry;
    }
    
    pthread_rwlock_unlock(&store->locks[index]);
    return 0;
}

char* kvstore_get(KVStore* store, const char* key) {
    unsigned int index = hash(key);
    
    pthread_rwlock_rdlock(&store->locks[index]);
    
    KVEntry* entry = store->buckets[index];
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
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

int kvstore_del(KVStore* store, const char* key) {
    unsigned int index = hash(key);
    
    pthread_rwlock_wrlock(&store->locks[index]);
    
    KVEntry* entry = store->buckets[index];
    KVEntry* prev = NULL;
    
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            if (prev) {
                prev->next = entry->next;
            } else {
                store->buckets[index] = entry->next;
            }
            
            size_t freed = sizeof(KVEntry) + strlen(entry->key) + strlen(entry->value) + 2;
            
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

int kvstore_expire(KVStore* store, const char* key, int seconds) {
    unsigned int index = hash(key);
    
    pthread_rwlock_wrlock(&store->locks[index]);
    
    KVEntry* entry = store->buckets[index];
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            entry->expire_at = time(NULL) + seconds;
            pthread_rwlock_unlock(&store->locks[index]);
            return 1;
        }

        entry = entry->next;
    }
    
    pthread_rwlock_unlock(&store->locks[index]);
    return 0;
}

int kvstore_ttl(KVStore* store, const char* key) {
    unsigned int index = hash(key);
    
    pthread_rwlock_rdlock(&store->locks[index]);
    
    KVEntry* entry = store->buckets[index];
    while (entry) {
        if (strcmp(entry->key, key) == 0) {
            if (entry->expire_at == 0) {
                pthread_rwlock_unlock(&store->locks[index]);
                return -1;
            }
            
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
    return -2;
}