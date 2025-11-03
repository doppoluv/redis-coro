#include "my_time.h"
#include <stdio.h>

time_t get_time(void) {
    return time(NULL);
}