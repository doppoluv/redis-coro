#ifndef LOGGER_H
#define LOGGER_H

#include "my_time.h"
#include <stdio.h>
#include <stdarg.h>

typedef enum {
    LOG_DEBUG = 1,
    LOG_INFO,
    LOG_WARNING,
    LOG_ERROR,
    LOG_FATAL
} LogLevel;

typedef enum {
    STDOUT = 1,
    STDERR,
    FILESTREAM
} OutputStream;

int init_logger(char* path, int file_size_limit);
int fini_logger(void);
int write_log(OutputStream stream, LogLevel level, char* filename, int line_number, char* format, ...);

#endif // LOGGER_H
