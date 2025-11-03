#include <stdio.h>
#include "master.h"

static Hook previousHook = NULL;

static void hook() {
    if (previousHook) {
        previousHook();
    }
    printf("Hello, world!\n");
}

void init() {
    printf("greeting initialized\n");
    previousHook = executor_start_hook;
    executor_start_hook = hook;
}

void fini() {
    printf("greeting finished\n");
    executor_start_hook = previousHook;
}

const char* name() {
    return "greeting";
}
