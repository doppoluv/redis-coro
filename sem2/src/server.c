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
#include <fcntl.h>

extern char* process_command(Server* server, Client* client, const char* buffer, int len);

typedef struct {
    Server* server;
    cor_io_reactor_t* reactor;
    int client_fd;
} ClientContext;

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
static void handle_client(void* arg) {
    ClientContext* ctx = (ClientContext*)arg;
    Server* server = ctx->server;
    cor_io_reactor_t* reactor = ctx->reactor;
    int client_fd = ctx->client_fd;

    Client client = {.fd = client_fd, .authenticated = false, .read_pos = 0, .write_pos = 0};

    log_info("Client connected: fd=%d, coro=%lu", client_fd, coro_id(coro_current()));

    pthread_mutex_lock(&server->stats.stats_lock);
    server->stats.current_connections++;
    pthread_mutex_unlock(&server->stats.stats_lock);

    while (!server->shutdown_requested) {
        if ((size_t)(sizeof(client.read_buffer) - client.read_pos) <= 1) {
            log_warning("Client buffer full, closing fd=%d", client_fd);
            break;
        }

        ssize_t n = cor_read(reactor, client_fd, client.read_buffer + client.read_pos, sizeof(client.read_buffer) - client.read_pos - 1, 30000);

        if (n < 0) {
            if (errno == ETIMEDOUT) {
                log_debug("Client timeout: fd=%d", client_fd);
            }
            break;
        }

        if (n == 0) {
            break;
        }

        client.read_pos += n;
        client.read_buffer[client.read_pos] = '\0';

        // log_debug("Received %zd bytes, buffer has %d bytes", n, client.read_pos);

        // Обрабатываем все доступные команды
        while (client.read_pos > 0) {
            int cmd_len = is_complete_command(client.read_buffer, client.read_pos);

            if (cmd_len == 0) {
                break;
            }

            // log_debug("Processing command: %d bytes", cmd_len);

            char* resp = process_command(server, &client, client.read_buffer, cmd_len);
            if (resp) {
                ssize_t written = cor_write(reactor, client_fd, resp, strlen(resp), 30000);
                if (written < 0) {
                    free(resp);
                    goto cleanup;
                }
                free(resp);
            }

            // Сдвигаем буфер после обработки команды
            memmove(client.read_buffer, client.read_buffer + cmd_len, client.read_pos - cmd_len);
            client.read_pos -= cmd_len;
        }

        if (client.read_pos >= (int)sizeof(client.read_buffer) - 1) {
            log_warning("Buffer overflow");
            break;
        }
    }

cleanup:
    // Если вышли из цикла, значит соединение прервано
    pthread_mutex_lock(&server->stats.stats_lock);
    if (server->stats.current_connections > 0) {
        server->stats.current_connections--;
    }
    pthread_mutex_unlock(&server->stats.stats_lock);

    cor_io_unregister(reactor, client_fd);
    close(client_fd);
    log_info("Client disconnected: fd=%d, coro=%lu", client_fd, coro_id(coro_current()));

    free(ctx);
}

static void acceptor_coro(void* arg) {
    CoroWorker* worker = (CoroWorker*)arg;
    Server* server = worker->server;
    cor_io_reactor_t* reactor = worker->reactor;
    int listen_fd = server->workers.listen_fd;

    log_info("Acceptor started: worker=%d, coro=%lu", worker->worker_id, coro_id(coro_current()));

    while (!server->shutdown_requested) {
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);

        int client_fd = cor_accept(reactor, listen_fd, (struct sockaddr*)&addr, &len, 1000);

        // Проверяем на ошибки accept()
        if (client_fd < 0) {
            if (errno == ETIMEDOUT) {
                continue;
            }
            if (errno == EINTR || errno == EBADF) {
                break;
            }
            continue;
        }

        pthread_mutex_lock(&server->stats.stats_lock);
        server->stats.total_connections++;
        pthread_mutex_unlock(&server->stats.stats_lock);

        ClientContext* client_ctx = malloc(sizeof(ClientContext));
        if (!client_ctx) {
            log_error("Failed to allocate context");
            close(client_fd);
            continue;
        }

        client_ctx->server = server;
        client_ctx->reactor = reactor;
        client_ctx->client_fd = client_fd;

        coro_t* client_coro = coro_create(worker->sched, handle_client, client_ctx, 0);

        if (!client_coro) {
            log_error("Failed to create coroutine");
            free(client_ctx);
            close(client_fd);
            continue;
        }

        log_debug("Created coroutine: coro=%lu for fd=%d", coro_id(client_coro), client_fd);
    }

    log_info("Acceptor finished: worker=%d", worker->worker_id);
}

static void* worker_thread(void* arg) {
    CoroWorker* worker = (CoroWorker*)arg;
    Server* server = worker->server;

    log_info("Worker started: worker=%d, tid=%ld", worker->worker_id, pthread_self());

    worker->sched = coro_sched_create(MAX_COROS_PER_WORKER, 0);
    if (!worker->sched) {
        log_fatal("Failed to create scheduler");
        return NULL;
    }

    coro_sched_set_current(worker->sched);

    worker->reactor = malloc(sizeof(cor_io_reactor_t));
    if (!worker->reactor) {
        log_error("Failed to allocate IO reactor");
        coro_sched_destroy(worker->sched);
        return NULL;
    }

    if (cor_io_reactor_init(worker->reactor, worker->sched, 1024) != CORO_SUCCESS) {
        log_error("Failed to initialize IO reactor");
        free(worker->reactor);
        coro_sched_destroy(worker->sched);
        return NULL;
    }

    if (cor_io_register(worker->reactor, server->workers.listen_fd, EPOLLIN) != CORO_SUCCESS) {
        log_error("Failed to register listen socket");
        cor_io_reactor_destroy(worker->reactor);
        free(worker->reactor);
        coro_sched_destroy(worker->sched);
        return NULL;
    }

    coro_t* acceptor = coro_create(worker->sched, acceptor_coro, worker, 0);
    if (!acceptor) {
        log_error("Failed to create acceptor coroutine");
        cor_io_reactor_destroy(worker->reactor);
        free(worker->reactor);
        coro_sched_destroy(worker->sched);
        return NULL;
    }

    log_info("Worker initialized: worker=%d, max_coros=%d", worker->worker_id, MAX_COROS_PER_WORKER);

    int result = cor_run(worker->sched);

    log_info("Scheduler finished: worker=%d, result=%d", worker->worker_id, result);

    // if (get_log_level() == LOG_DEBUG) {
    //     coro_dump_stats(worker->sched);
    // }

    cor_io_unregister(worker->reactor, server->workers.listen_fd);
    cor_io_reactor_destroy(worker->reactor);
    free(worker->reactor);

    coro_sched_destroy(worker->sched);

    log_info("Worker finished: worker=%d", worker->worker_id);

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

    // Создаем рабочие потоки
    server->workers.count = server->config.workers;
    for (int i = 0; i < server->workers.count; i++) {
        server->workers.workers[i].worker_id = i;
        server->workers.workers[i].server = server;
        server->workers.workers[i].sched = NULL;
        server->workers.workers[i].reactor = NULL;

        if (pthread_create(&server->workers.workers[i].thread, NULL, worker_thread, &server->workers.workers[i]) != 0) {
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
        pthread_t tid = server->workers.workers[i].thread;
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
    pthread_mutex_destroy(&server->stats.stats_lock);
    log_info("Server destroyed");
}