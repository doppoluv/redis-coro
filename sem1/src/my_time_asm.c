#include "my_time.h"
#include <stdio.h>

time_t get_time(void) {
    time_t t;
    asm volatile (
        "mov $0, %%rdi\n"   // 0, т.к. нужно положить результат в rax
        "mov $201, %%rax\n"
        "syscall\n"
        "mov %%rax, %0\n"   // кладет результат в секцию вывода
        : "=r"(t)           // вывод: результат запишется в t
        : 
        : "%rax", "%rdi"
    );
    return t;
}