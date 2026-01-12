#ifndef COROUTINE_IO_H
#define COROUTINE_IO_H

#include "coroutine_pool.h"
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cor_io_reactor_t {
    int epoll_fd;
    struct epoll_event *events;
    size_t max_events;
    coro_sched_t *sched;
} cor_io_reactor_t;

int cor_io_reactor_init(cor_io_reactor_t *reactor, coro_sched_t *sched, size_t max_events);
int cor_io_reactor_destroy(cor_io_reactor_t *reactor);
int cor_io_register(cor_io_reactor_t *reactor, int fd, uint32_t events);
int cor_io_unregister(cor_io_reactor_t *reactor, int fd);
int cor_io_wait(cor_io_reactor_t *reactor, int fd, uint32_t events, unsigned int timeout_ms);
int cor_io_poll(cor_io_reactor_t *reactor, int timeout_ms);
ssize_t cor_read(cor_io_reactor_t *reactor, int fd, void *buf, size_t count, unsigned int timeout_ms);
ssize_t cor_write(cor_io_reactor_t *reactor, int fd, const void *buf, size_t count, unsigned int timeout_ms);
int cor_accept(cor_io_reactor_t *reactor, int sockfd, struct sockaddr *addr, socklen_t *addrlen, unsigned int timeout_ms);
int cor_connect(cor_io_reactor_t *reactor, int sockfd, const struct sockaddr *addr, socklen_t addrlen, unsigned int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* COROUTINE_IO_H */