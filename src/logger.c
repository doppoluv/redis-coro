#include "logger.h"

static int loggerInitialized = 0;

int init_logger(char* path, int file_size_limit) {
    if (loggerInitialized) {
        return 1;
    }
    loggerInitialized = 1;
    return 0;
}

int fini_logger(void) {
    if (!loggerInitialized) {
        return 1;
    }
    loggerInitialized = 0;
    return 0;
}