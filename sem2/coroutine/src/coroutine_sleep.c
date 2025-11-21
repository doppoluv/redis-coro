#include "coroutine_pool.h"
#include <unistd.h>

int cor_sleep_ms(unsigned int ms) {
    coro_t *coro = current_coro;
    if (!coro) {
        usleep(ms * 1000);
        return 1;
    }

    usleep(ms * 1000);
    return 1;
}
