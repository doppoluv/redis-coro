#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdio.h>

static FILE *log_file = NULL;
static int logger_initialized = 0;
static int file_size_limit = 0;
static char *log_file_path = NULL;
static LogLevel current_log_level = LOG_INFO;

int init_logger(char* path, int file_size_limit_kb) {
    if (logger_initialized) {
        fprintf(stderr, "Logger table already initialized\n");
        return 1;
    }

    if (path && *path != '\0') {
        log_file = fopen(path, "a");
        if (!log_file) {
            fprintf(stderr, "Have no permissions for file %s\n", path);
            return 1;
        }
        log_file_path = strdup(path);
        file_size_limit = file_size_limit_kb;
    }

    logger_initialized = 1;
    return 0;
}

int fini_logger(void) {
    if (!logger_initialized) {
        fprintf(stderr, "Logger already finished\n");
        return 1;
    }
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
    if (log_file_path) {
        free(log_file_path);
        log_file_path = NULL;
    }
    file_size_limit = 0;
    logger_initialized = 0;
    return 0;
}

void set_log_level(LogLevel level) {
    current_log_level = level;
}

void set_log_level_from_string(const char* level_str) {
    if (!level_str) {
        current_log_level = LOG_INFO;
        return;
    }
    
    if (strcasecmp(level_str, "debug") == 0) {
        current_log_level = LOG_DEBUG;
    } else if (strcasecmp(level_str, "info") == 0) {
        current_log_level = LOG_INFO;
    } else if (strcasecmp(level_str, "warning") == 0 || strcasecmp(level_str, "warn") == 0) {
        current_log_level = LOG_WARNING;
    } else if (strcasecmp(level_str, "error") == 0) {
        current_log_level = LOG_ERROR;
    } else if (strcasecmp(level_str, "fatal") == 0) {
        current_log_level = LOG_FATAL;
    } else {
        current_log_level = LOG_INFO;
    }
}

LogLevel get_log_level(void) {
    return current_log_level;
}

int write_log(OutputStream stream, LogLevel level, char* filename, int line_number, char* format, ...) {
    if (level < current_log_level) {
        return 0;
    }
    
    time_t current_time = get_time();
    struct tm *tm_info = gmtime(&current_time);
    char time_buffer[30];
    strftime(time_buffer, sizeof(time_buffer), "%Y-%m-%dT%H:%M:%S(UTC)", tm_info);
    
    FILE *output = stderr; // по умолчанию
    if (stream == STDOUT) {
        output = stdout;
    } else if (stream == FILESTREAM && log_file && logger_initialized) {
        if (file_size_limit > 0) {
            fseek(log_file, 0, SEEK_END);
            long file_size = ftell(log_file) / 1024; 
            if (file_size >= file_size_limit) {
                fclose(log_file);
                log_file = fopen(log_file_path, "w");
                if (!log_file) {
                    output = stderr;
                } else {
                    output = log_file;
                }
            } else {
                output = log_file;
            }
        } else {
            output = log_file;
        }
    }
    
    const char* level_names[] = {"", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"};
    
    fprintf(output, "%s %s:%d [%d] | %s: ", time_buffer, filename, line_number, getpid(), level_names[level]);
    
    va_list args;
    va_start(args, format);
    vfprintf(output, format, args);
    va_end(args);
    
    fprintf(output, "\n");
    fflush(output);
    
    return 0;
}