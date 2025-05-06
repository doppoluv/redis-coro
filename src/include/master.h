#ifndef MASTER_H
#define MASTER_H

#include <stdio.h>
#include <stdlib.h>
#include <dlfcn.h>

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

#endif // MASTER_H