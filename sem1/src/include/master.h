#ifndef MASTER_H
#define MASTER_H

#include <stdio.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <stdint.h>
#include <sys/types.h>

typedef void (*Hook)(void);
extern Hook executor_start_hook; 

typedef void (*void_func_t)(void);
typedef const char* (*name_func_t)(void);
typedef int (*logger_init_t)(char*, int);
typedef int (*logger_fini_t)(void);

union FuncConverter {
    void *obj;
    void_func_t func;
    name_func_t name_func;
    logger_init_t logger_init;
    logger_fini_t logger_fini;
};

typedef struct {
    void* handle;
    void_func_t init;
    void_func_t fini;
    name_func_t name;
} Plugin;

typedef enum {
    NEVER = 0,
    ALWAYS = 1,
    IF_ERROR = 2
} RestartConstants;

typedef struct {
    char* name;
    char* lib_name;
    char* func_name;
    RestartConstants restart;
    uint32_t cooldown;
    pid_t pid;
    int is_running;
    time_t last_restart;
} Worker;

void register_worker(const char* name, const char* lib_name, const char* func_name, RestartConstants restart, uint32_t cooldown);

#endif // MASTER_H