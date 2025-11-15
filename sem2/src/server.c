#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <netinet/tcp.h>

#define MAX_PIPELINE_RESPONSES 100

extern char* process_command(Server* server, Client* client, const char* buffer, int len);

typedef struct {
    int client_fd;
    Server* server;
} WorkerCleanupData;

// Функция очистки для потоков
static void worker_cleanup(void* arg) {
    WorkerCleanupData* data = (WorkerCleanupData*)arg;
    
    log_debug("Worker cleanup: closing client fd=%d", data->client_fd);
    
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

// Проверяем, является ли буфер полной RESP-командой
static int is_complete_command(const char* buf, int len) {
    if (len < 4 || buf[0] != '*') {
        return 0;
    }
    
    char* nl = strstr(buf, "\r\n");
    if (!nl) {
        return 0;
    }

    int args = atoi(buf + 1);
    char* p = nl + 2;

    // Проверяем каждый аргумент
    for (int i = 0; i < args; i++) {
        if (p >= buf + len || *p != '$') {
            return 0;
        }

        nl = strstr(p, "\r\n");
        if (!nl) {
            return 0;
        }
        
        int data_len = atoi(p + 1);
        p = nl + 2 + data_len + 2;
        
        if (p > buf + len) {
            return 0;
        }
    }
    
    // Возвращаем длину полной команды
    return p - buf;
}

// Функция обработки клиента
static void handle_client(Server* server, int fd) {
    Client client = {.fd = fd, .authenticated = false, .read_pos = 0};
    log_info("Client connected: fd=%d", fd);
    
    pthread_mutex_lock(&server->stats.stats_lock);
    server->stats.current_connections++;
    pthread_mutex_unlock(&server->stats.stats_lock);
    
    // Буфер для накопления ответов
    char* response_buffer[MAX_PIPELINE_RESPONSES];
    int response_count = 0;
    
    while (!server->shutdown_requested) {
        pthread_testcancel();
        
        ssize_t n = read(fd, client.read_buffer + client.read_pos, sizeof(client.read_buffer) - client.read_pos - 1);

        if (server->shutdown_requested) {
            break;
        }

        // Проверяем на ошибки чтения
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        
        client.read_pos += n;
        client.read_buffer[client.read_pos] = '\0';
        
        // log_debug("Received %zd bytes, buffer has %d bytes", n, client.read_pos);
        
        // Обрабатываем все доступные команды
        response_count = 0;
        while (client.read_pos > 0 && response_count < MAX_PIPELINE_RESPONSES) {
            int cmd_len = is_complete_command(client.read_buffer, client.read_pos);
            
            if (cmd_len == 0) {
                break;
            }
            
            // log_debug("Processing command: %d bytes", cmd_len);

            char* resp = process_command(server, &client, client.read_buffer, cmd_len);
            if (resp) {
                response_buffer[response_count++] = resp;
            }
            
            // Сдвигаем буфер после обработки команды
            memmove(client.read_buffer, client.read_buffer + cmd_len, client.read_pos - cmd_len);
            client.read_pos -= cmd_len;
        }
        
        // Отправляем все ответы
        if (response_count > 0) {
            if (response_count == 1) {
                ssize_t n = write(fd, response_buffer[0], strlen(response_buffer[0]));
                if (n == -1) {
                    log_fatal("write error");
                    break;
                }
                free(response_buffer[0]);
            } else {
                struct iovec iov[MAX_PIPELINE_RESPONSES];
                size_t total_len = 0;
                
                for (int i = 0; i < response_count; i++) {
                    iov[i].iov_base = response_buffer[i];
                    iov[i].iov_len = strlen(response_buffer[i]);
                    total_len += iov[i].iov_len;
                }
                
                // log_debug("Sending batch of %d responses", response_count);
                
                ssize_t written = writev(fd, iov, response_count);
                if (written < 0) {
                    log_error("writev failed: %s", strerror(errno));
                }
                
                // Освобождаем память
                for (int i = 0; i < response_count; i++) {
                    free(response_buffer[i]);
                }
            }
            
            response_count = 0;
        }
        
        if (client.read_pos >= (int)sizeof(client.read_buffer) - 1) {
            log_warning("Buffer overflow");
            break;
        }
    }
    
    // Если вышли из цикла, значит соединение прервано
    pthread_mutex_lock(&server->stats.stats_lock);
    server->stats.current_connections--;
    pthread_mutex_unlock(&server->stats.stats_lock);
    
    close(fd);
    log_info("Client disconnected: fd=%d", fd);
}

// Поточная функция 
static void* worker_thread(void* arg) {
    Server* server = (Server*)arg;
    WorkerCleanupData cleanup_data = {.client_fd = -1, .server = server};

    pthread_cleanup_push(worker_cleanup, &cleanup_data);
    
    log_info("Worker started: tid=%ld", pthread_self());
    
    while (!server->shutdown_requested) {
        pthread_testcancel();
        
        pthread_mutex_lock(&server->workers.accept_lock);
        
        if (server->shutdown_requested) {
            pthread_mutex_unlock(&server->workers.accept_lock);
            break;
        }
        
        // Принимаем новое соединение
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);
        int client_fd = accept(server->workers.listen_fd, (struct sockaddr*)&addr, &len);
        
        pthread_mutex_unlock(&server->workers.accept_lock);
        
        // Проверяем на ошибки accept()
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EBADF) {
                break;
            }
            continue;
        }
        
        pthread_mutex_lock(&server->stats.stats_lock);
        server->stats.total_connections++;
        pthread_mutex_unlock(&server->stats.stats_lock);
        
        cleanup_data.client_fd = client_fd;
        
        // Обрабатываем клиента
        handle_client(server, client_fd);
        
        cleanup_data.client_fd = -1;
    }
    
    log_info("Worker finished: tid=%ld", pthread_self());
    
    pthread_cleanup_pop(1);
    
    return NULL;
}

int server_init(Server* server, ServerConfig* config) {
    memset(server, 0, sizeof(Server));
    server->config = *config;
    server->shutdown_requested = false;
    
    if (kvstore_init(&server->store, config->max_memory_mb) != 0) {
        return -1;
    }
    
    stats_init(&server->stats);
    
    log_info("Server initialized: port=%d, workers=%d", config->port, config->workers);
    return 0;
}

int server_start(Server* server) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    
    // Устанавливаем SO_REUSEADDR для повторного использования адреса
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    // Отключаем задержку
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));
    
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(server->config.port);
    
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    
    if (listen(fd, 128) < 0) {
        close(fd);
        return -1;
    }
    
    log_info("Listening on port %d", server->config.port);
    
    server->workers.listen_fd = fd;
    server->workers.running = true;
    pthread_mutex_init(&server->workers.accept_lock, NULL);
    
    // Создаем рабочие потоки
    server->workers.count = server->config.workers;
    for (int i = 0; i < server->workers.count; i++) {
        if (pthread_create(&server->workers.threads[i], NULL, worker_thread, server) != 0) {
            log_error("Failed to create worker %d", i);
            server->workers.count = i;
            return -1;
        }
    }
    
    log_info("Started %d workers", server->workers.count);
    
    // Запускаем поток вытеснения
    if (server->config.enable_eviction) {
        if (eviction_thread_start(&server->eviction, server) != 0) {
            log_error("Failed to start eviction thread");
            // продолжаем без eviction
        } else {
            log_info("Eviction thread started");
        }
    }
    
    return 0;
}

// Завершение работы сервера
void server_shutdown(Server* server) {
    log_info("Graceful Shutdown:");
    
    server->shutdown_requested = true;
    
    // Останавливаем поток вытеснения
    if (server->config.enable_eviction) {
        eviction_thread_stop(&server->eviction);
    }
    
    // Закрываем слушающий сокет
    if (server->workers.listen_fd > 0) {
        shutdown(server->workers.listen_fd, SHUT_RDWR);
        close(server->workers.listen_fd);
        server->workers.listen_fd = -1;
        log_info("Listener socket closed");
    }
    
    struct timespec timeout;
    clock_gettime(CLOCK_REALTIME, &timeout);
    timeout.tv_sec += 5;
    
    // Ожидаем завершения всех потоков сс таймаутом 5 секунд
    for (int i = 0; i < server->workers.count; i++) {
        pthread_t tid = server->workers.threads[i];
        void* retval = NULL;
        int ret = pthread_timedjoin_np(tid, &retval, &timeout);
        
        if (ret == 0) {
            log_debug("Worker %d (tid=%ld) finished gracefully: retval=%p", i, tid, retval);
        } else if (ret == ETIMEDOUT) {
            int cancel_ret = pthread_cancel(tid);
            if (cancel_ret != 0) {
                log_error("Worker %d (tid=%ld) pthread_cancel() failed: %s", i, tid, strerror(cancel_ret));
            }
            
            int join_ret = pthread_join(tid, &retval);
            if (join_ret == 0) {
                log_info("Worker %d (tid=%ld) cancelled and joined successfully", i, tid);
            } else {
                log_error("Worker %d (tid=%ld) still alive after cancel, using tgkill(SIGKILL)", i, tid);
                
                pid_t pid = getpid();
                pid_t kernel_tid = (pid_t)tid;
                
                int kill_ret = syscall(SYS_tgkill, pid, kernel_tid, SIGKILL);
                if (kill_ret == 0) {
                    log_info("Worker %d (tid=%ld) killed via SIGKILL", i, tid);
                    pthread_join(tid, NULL);
                }
            }
        } else if (ret == ESRCH) {
            log_warning("Worker %d (tid=%ld) not found (ESRCH)", i, tid);
        } else if (ret == EINVAL) {
            log_error("Worker %d (tid=%ld) invalid thread or detached (EINVAL)", i, tid);
        } else if (ret == EDEADLK) {
            log_error("Worker %d (tid=%ld) deadlock detected (EDEADLK)", i, tid);
        } else {
            log_error("Worker %d (tid=%ld) unknown join error: %d (%s)", i, tid, ret, strerror(ret));
        }
    }
}

void server_destroy(Server* server) {
    kvstore_destroy(&server->store);
    pthread_mutex_destroy(&server->workers.accept_lock);
    pthread_mutex_destroy(&server->stats.stats_lock);
    log_info("Server destroyed");
}