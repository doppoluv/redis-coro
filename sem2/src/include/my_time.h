#ifndef MY_TIME_H
#define MY_TIME_H

#include <time.h>

static inline time_t get_time(void) {
    return time(NULL);
}

#endif // MY_TIME_H