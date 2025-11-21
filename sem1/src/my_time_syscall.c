#include "my_time.h"
#include <sys/syscall.h>
#include <unistd.h>
#include <stdio.h>

time_t get_time(void) {
    return syscall(SYS_time, NULL);
}