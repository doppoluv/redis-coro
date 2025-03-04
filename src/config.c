#include "config.h"

static int configInitialized = 0;

int create_config_table(void) {
    if (configInitialized) {
        return 1;
    }
    configInitialized = 1;
    return 0;
}

int destroy_config_table(void) {
    if (!configInitialized) {
        return 1;
    }
    configInitialized = 0;
    return 0;
}