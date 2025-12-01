#include "coroutine_pool.h"

const char *coro_strerror(int error) {
    switch (error) {
        case CORO_SUCCESS: return "Success";
        case CORO_ERROR_INVALID_ARG: return "Invalid argument";
        case CORO_ERROR_NO_MEMORY: return "Out of memory";
        case CORO_ERROR_LIMIT_EXCEEDED: return "Coroutine limit exceeded";
        case CORO_ERROR_NOT_COROUTINE: return "Called outside coroutine context";
        case CORO_ERROR_DETACHED: return "Operation on detached coroutine";
        case CORO_ERROR_SELF_JOIN: return "Cannot join self";
        case CORO_ERROR_ALREADY_JOINED: return "Coroutine already joined";
        case CORO_ERROR_SYSTEM: return "System error";
        case CORO_ERROR_BUSY: return "Mutex is busy";
        case CORO_ERROR_PERMISSION_DENIED: return "Permission denied";
        default: return "Unknown error";
    }
}