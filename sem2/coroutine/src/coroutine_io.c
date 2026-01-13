#define _GNU_SOURCE

#include "coroutine_io.h"
#include "coroutine_pool.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/epoll.h>
#include <sys/socket.h>

int cor_io_reactor_init(cor_io_reactor_t *reactor, coro_sched_t *sched, size_t max_events) {
    if (!reactor || !sched) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (max_events == 0) {
        max_events = 4096;
    }

    reactor->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (reactor->epoll_fd < 0) {
        return CORO_ERROR_SYSTEM;
    }

    reactor->events = malloc(max_events * sizeof(struct epoll_event));
    if (!reactor->events) {
        close(reactor->epoll_fd);
        return CORO_ERROR_NO_MEMORY;
    }

    reactor->max_events = max_events;
    reactor->sched = sched;
    sched->io_reactor = reactor;

    return CORO_SUCCESS;
}

int cor_io_reactor_destroy(cor_io_reactor_t *reactor) {
    if (!reactor) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (reactor->epoll_fd >= 0) {
        close(reactor->epoll_fd);
        reactor->epoll_fd = -1;
    }

    if (reactor->events) {
        free(reactor->events);
        reactor->events = NULL;
    }

    if (reactor->sched) {
        reactor->sched->io_reactor = NULL;
    }

    return CORO_SUCCESS;
}

int cor_io_register(cor_io_reactor_t *reactor, int fd, uint32_t events) {
    if (!reactor || fd < 0) {
        return CORO_ERROR_INVALID_ARG;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return CORO_ERROR_SYSTEM;
    }

    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return CORO_ERROR_SYSTEM;
    }

    struct epoll_event ev;
    ev.events = events | EPOLLET;
    ev.data.fd = fd;

    if (epoll_ctl(reactor->epoll_fd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        if (errno == EEXIST) {
            // Если уже есть то меняем
            if (epoll_ctl(reactor->epoll_fd, EPOLL_CTL_MOD, fd, &ev) < 0) {
                return CORO_ERROR_SYSTEM;
            }
        } else {
            return CORO_ERROR_SYSTEM;
        }
    }

    return CORO_SUCCESS;
}

int cor_io_unregister(cor_io_reactor_t *reactor, int fd) {
    if (!reactor || fd < 0) {
        return CORO_ERROR_INVALID_ARG;
    }

    if (epoll_ctl(reactor->epoll_fd, EPOLL_CTL_DEL, fd, NULL) < 0) {
        if (errno != ENOENT) {
            return CORO_ERROR_SYSTEM;
        }
    }

    return CORO_SUCCESS;
}

int cor_io_wait(cor_io_reactor_t *reactor, int fd, uint32_t events, unsigned int timeout_ms) {
    coro_t *coro = coro_current();
    if (!coro) {
        return CORO_ERROR_NOT_COROUTINE;
    }

    if (!reactor || fd < 0) {
        return CORO_ERROR_INVALID_ARG;
    }

    cor_io_register(reactor, fd, events);

    coro->io_fd = fd;
    coro->io_events = events;
    coro->io_result = 0;
    coro->state = CORO_IO_WAIT;

    if (timeout_ms > 0) {
        coro->io_timeout = get_current_time_ms() + timeout_ms;
    } else {
        coro->io_timeout = 0;
    }

    sched(coro);

    int result = coro->io_result;
    coro->io_fd = -1;
    coro->io_events = 0;
    coro->io_result = 0;

    return result;
}

int cor_io_poll(cor_io_reactor_t *reactor, int timeout_ms) {
    if (!reactor) {
        return CORO_ERROR_INVALID_ARG;
    }

    int nfds = epoll_wait(reactor->epoll_fd, reactor->events, reactor->max_events, timeout_ms);
    if (nfds < 0) {
        if (errno == EINTR) {
            return CORO_SUCCESS;
        }
        return CORO_ERROR_SYSTEM;
    }

    uint64_t now = get_current_time_ms();

    // Обрабатываем готовые события
    for (int i = 0; i < nfds; i++) {
        int fd = reactor->events[i].data.fd;
        uint32_t events = reactor->events[i].events;

        // Находим корутины, которые ожидают этот fd
        for (coro_t *c = reactor->sched->all_coros; c; c = c->next) {
            if (c->state == CORO_IO_WAIT && c->io_fd == fd) {
                if ((c->io_events & events) || (events & (EPOLLERR | EPOLLHUP))) {
                    c->io_result = events;
                    c->state = CORO_READY;

                    // Добавляем в очередь готовых корутин планировщика
                    c->ready_next = NULL;
                    if (reactor->sched->ready_tail) {
                        reactor->sched->ready_tail->ready_next = c;
                        reactor->sched->ready_tail = c;
                    } else {
                        reactor->sched->ready_head = reactor->sched->ready_tail = c;
                    }
                }
            }
        }
    }

    // Обрабатываем таймауты
    for (coro_t *c = reactor->sched->all_coros; c; c = c->next) {
        if (c->state == CORO_IO_WAIT && c->io_timeout > 0 && now >= c->io_timeout) {
            c->io_result = CORO_ERROR_TIMEOUT;
            c->state = CORO_READY;

            c->ready_next = NULL;
            if (reactor->sched->ready_tail) {
                reactor->sched->ready_tail->ready_next = c;
                reactor->sched->ready_tail = c;
            } else {
                reactor->sched->ready_head = reactor->sched->ready_tail = c;
            }
        }
    }

    return CORO_SUCCESS;
}

ssize_t cor_read(cor_io_reactor_t *reactor, int fd, void *buf, size_t count, unsigned int timeout_ms) {
    if (!reactor || fd < 0 || !buf) {
        errno = EINVAL;
        return -1;
    }

    while (1) {
        ssize_t n = read(fd, buf, count);
        if (n >= 0) {
            return n;
        }

        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }

        int result = cor_io_wait(reactor, fd, EPOLLIN, timeout_ms);
        if (result == CORO_ERROR_TIMEOUT) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (result < 0) {
            errno = EIO;
            return -1;
        }
    }
}

ssize_t cor_write(cor_io_reactor_t *reactor, int fd, const void *buf, size_t count, unsigned int timeout_ms) {
    if (!reactor || fd < 0 || !buf) {
        errno = EINVAL;
        return -1;
    }

    while (1) {
        ssize_t n = write(fd, buf, count);
        if (n >= 0) {
            return n;
        }

        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }

        int result = cor_io_wait(reactor, fd, EPOLLOUT, timeout_ms);
        if (result == CORO_ERROR_TIMEOUT) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (result < 0) {
            errno = EIO;
            return -1;
        }
    }
}

int cor_accept(cor_io_reactor_t *reactor, int sockfd, struct sockaddr *addr, socklen_t *addrlen, unsigned int timeout_ms) {
    if (!reactor || sockfd < 0) {
        errno = EINVAL;
        return -1;
    }

    while (1) {
        int client_fd = accept(sockfd, addr, addrlen);
        if (client_fd >= 0) {
            return client_fd;
        }

        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }

        int result = cor_io_wait(reactor, sockfd, EPOLLIN, timeout_ms);
        if (result == CORO_ERROR_TIMEOUT) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (result < 0) {
            errno = EIO;
            return -1;
        }
    }
}

int cor_connect(cor_io_reactor_t *reactor, int sockfd, const struct sockaddr *addr, socklen_t addrlen, unsigned int timeout_ms) {
    if (!reactor || sockfd < 0 || !addr) {
        errno = EINVAL;
        return -1;
    }

    int ret = connect(sockfd, addr, addrlen);
    if (ret == 0) {
        return 0;
    }

    if (errno != EINPROGRESS) {
        return -1;
    }

    int result = cor_io_wait(reactor, sockfd, EPOLLOUT, timeout_ms);
    if (result == CORO_ERROR_TIMEOUT) {
        errno = ETIMEDOUT;
        return -1;
    }
    if (result < 0) {
        errno = EIO;
        return -1;
    }

    // Проверяем подключение
    int error = 0;
    socklen_t len = sizeof(error);
    if (getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &error, &len) < 0) {
        return -1;
    }

    if (error != 0) {
        errno = error;
        return -1;
    }

    return 0;
}