#include "repa.h"
#include "logger.h"
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/syscall.h>
#include <string.h>


static void* eviction_thread_func(void* arg) {
    Server* server = (Server*)arg;
    
    log_info("Eviction thread started (interval: %ds)", server->eviction.check_interval_sec);
    
    while (server->eviction.running && !server->shutdown_requested) {
        for (int i = 0; i < server->eviction.check_interval_sec; i++) {
            if (!server->eviction.running || server->shutdown_requested) {
                break;
            }
            sleep(1);
        }
        
        if (!server->eviction.running || server->shutdown_requested) {
            break;
        }
        
        // Очищаем истёкшие по TTL значения
        int expired = kvstore_cleanup_expired(&server->store);
        if (expired > 0) {
            pthread_mutex_lock(&server->stats.stats_lock);
            server->stats.expired_removals += expired;
            pthread_mutex_unlock(&server->stats.stats_lock);
        }
        
        // Проверяем использование памяти
        pthread_mutex_lock(&server->store.memory_lock);
        int64_t used = server->store.used_memory;
        int64_t max = server->store.max_memory;
        double usage_percent = (double)used / max * 100.0;
        pthread_mutex_unlock(&server->store.memory_lock);
        
        log_debug("Memory usage: %.1f%% (%ld / %ld bytes)", usage_percent, used, max);
        
        // Если используется > 80%, то запускаем вытеснение
        if (usage_percent > 80.0) {
            // Вытесняем 5%
            int to_evict = server->store.total_entries / 20;
            if (to_evict < 5) {
                to_evict = 5; // минимум 5
            }

            log_warning("Memory usage high (%.1f%%), eviction of %d entries", usage_percent, to_evict);
            
            int evicted = kvstore_evict_lru(&server->store, to_evict);
            
            if (evicted > 0) {
                pthread_mutex_lock(&server->stats.stats_lock);
                server->stats.evictions += evicted;
                pthread_mutex_unlock(&server->stats.stats_lock);
            }
        }
        
        // Если используется > 95%, агрессивное вытеснение
        if (usage_percent > 95.0) {
            // Вытесняем 20%
            int to_evict = server->store.total_entries / 5;
            if (to_evict < 20) {
                to_evict = 20; // минимум 20
            }

            log_warning("Memory critically high (%.1f%%), aggressive eviction of %d entries", usage_percent, to_evict)
            
            int evicted = kvstore_evict_lru(&server->store, to_evict);
            
            if (evicted > 0) {
                pthread_mutex_lock(&server->stats.stats_lock);
                server->stats.evictions += evicted;
                pthread_mutex_unlock(&server->stats.stats_lock);
            }
        }
    }
    
    log_info("Eviction thread stopped");
    return NULL;
}

int eviction_thread_start(EvictionThread* et, Server* server) {
    et->server = server;
    et->running = true;
    et->check_interval_sec = server->config.eviction_interval;
    
    if (pthread_create(&et->thread, NULL, eviction_thread_func, server) != 0) {
        log_error("Failed to create eviction thread");
        return -1;
    }
    
    return 0;
}

void eviction_thread_stop(EvictionThread* et) {
    if (!et->running) {
        return;
    }
    
    log_info("Stopping eviction thread..");
    
    et->running = false;
    
    // Ждём завершения потока с таймаутом 5 секунд
    struct timespec timeout;
    clock_gettime(CLOCK_REALTIME, &timeout);
    timeout.tv_sec += 5;
    
    int ret = pthread_timedjoin_np(et->thread, NULL, &timeout);
    
    if (ret == 0) {
        log_info("Eviction thread stopped gracefully");
    } else if (ret == ETIMEDOUT) {
        int cancel_ret = pthread_cancel(et->thread);
        if (cancel_ret != 0) {
            log_error("Eviction thread pthread_cancel() failed: %s", strerror(cancel_ret));
        }
            
        int join_ret = pthread_join(et->thread, NULL);
        if (join_ret == 0) {
            log_info("Eviction thread cancelled and joined successfully");
        } else {
            log_error("Eviction thread still alive after cancel, using tgkill(SIGKILL)");
                
            pid_t pid = getpid();
            pid_t kernel_tid = (pid_t)et->thread;
                
            int kill_ret = syscall(SYS_tgkill, pid, kernel_tid, SIGKILL);
            if (kill_ret == 0) {
                log_info("Eviction thread killed via SIGKILL");
                pthread_join(et->thread, NULL);
            }
        }
    } else {
        log_error("Eviction thread error: %d", ret);
    }
}