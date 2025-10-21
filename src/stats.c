#include "repa.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

void stats_init(ServerStats* stats) {
    memset(stats, 0, sizeof(ServerStats));
    pthread_mutex_init(&stats->stats_lock, NULL);
    stats->start_time = time(NULL);
}

// Счетчики для статистики (STATS)
void stats_increment(ServerStats* stats, const char* counter) {
    pthread_mutex_lock(&stats->stats_lock);
    
    if (strcmp(counter, "total_commands") == 0) {
        stats->total_commands++;
    } else if (strcmp(counter, "cmd_get") == 0) {
        stats->cmd_get++;
    } else if (strcmp(counter, "cmd_set") == 0) {
        stats->cmd_set++;
    } else if (strcmp(counter, "cmd_del") == 0) {
        stats->cmd_del++;
    } else if (strcmp(counter, "cache_hits") == 0) {
        stats->cache_hits++;
    } else if (strcmp(counter, "cache_misses") == 0) {
        stats->cache_misses++;
    }
    
    pthread_mutex_unlock(&stats->stats_lock);
}