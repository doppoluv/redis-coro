#include "repa.h"
#include "logger.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#define MAX_ARGS 16

typedef struct {
    int argc;
    char* argv[MAX_ARGS];
} RESPCommand;

// Парсим RESP команду (*<args>\r\n$<len>\r\n<data>\r\n)
static int parse_resp_array(const char* buffer, int len, RESPCommand* cmd) {
    // Проверяем минимальную длину и формат RESP (*N\r\n)
    if (len < 4 || buffer[0] != '*') {
        return -1;
    }
    
    int count = atoi(buffer + 1);
    if (count <= 0 || count > MAX_ARGS) {
        return -1;
    }
    
    cmd->argc = 0;
    // Переходим к первому аргументу
    const char* ptr = strchr(buffer, '\n');
    if (!ptr) {
        return -1;
    }
    ptr++;
    
    // Парсим каждый аргумент ($<len>\r\n<data>\r\n)
    for (int i = 0; i < count; i++) {
        if (*ptr != '$') {
            return -1;
        }

        int arg_len = atoi(ptr + 1);
        if (arg_len < 0) {
            return -1;
        }

        // Переходим к данным аргумента
        ptr = strchr(ptr, '\n');
        if (!ptr) {
            return -1;
        }
        ptr++;
        
        // Выделяем память под аргумент
        cmd->argv[cmd->argc] = malloc(arg_len + 1);
        memcpy(cmd->argv[cmd->argc], ptr, arg_len);
        cmd->argv[cmd->argc][arg_len] = '\0';
        cmd->argc++;
        
        // Переходим к следующему аргументу
        ptr += arg_len + 2;
    }
    
    // Возвращаем количество обработанных байт
    return ptr - buffer;
}

static void free_command(RESPCommand* cmd) {
    for (int i = 0; i < cmd->argc; i++) {
        free(cmd->argv[i]);
    }
}

// Простой RESP ответ
static char* resp_simple_string(const char* str) {
    char* result = malloc(strlen(str) + 10);
    sprintf(result, "+%s\r\n", str);
    return result;
}

// RESP ошибка
static char* resp_error(const char* msg) {
    char* result = malloc(strlen(msg) + 10);
    sprintf(result, "-%s\r\n", msg);
    return result;
}

// RESP bulk строка
static char* resp_bulk_string(const char* str) {
    if (!str) {
        return strdup("$-1\r\n");  // NULL
    }

    int len = strlen(str);
    char* result = malloc(len + 30);
    sprintf(result, "$%d\r\n%s\r\n", len, str);
    return result;
}

// RESP число
static char* resp_integer(int64_t num) {
    char* result = malloc(30);
    sprintf(result, ":%ld\r\n", num);
    return result;
}

// Обработка команды PING
static char* handle_ping(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    
    if (cmd->argc == 1) {
        return resp_simple_string("PONG");
    } else {
        return resp_bulk_string(cmd->argv[1]);
    }
}

// Обработка команды HELLO
static char* handle_hello(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    
    // Поддерживаем только RESP 2
    if (cmd->argc >= 2 && strcmp(cmd->argv[1], "2") == 0) {
        return resp_simple_string("OK");
    }

    return resp_error("ERR only RESP2 supported");
}

// Обработка команды AUTH
static char* handle_auth(Server* server, Client* client, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    
    if (cmd->argc != 3) {
        return resp_error("ERR wrong number of arguments for AUTH");
    }
    
    const char* user = cmd->argv[1];
    const char* pass = cmd->argv[2];
    
    // Проверяем логин и пароль, если всё ок, то устанавливаем флаг
    if (strcmp(user, server->config.default_user) == 0 && strcmp(pass, server->config.default_password) == 0) {
        client->authenticated = true;
        return resp_simple_string("OK");
    }
    
    return resp_error("ERR invalid username-password pair");
}

// Обработка команды GET
static char* handle_get(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    stats_increment(&server->stats, "cmd_get");
    
    if (cmd->argc != 2) {
        return resp_error("ERR wrong number of arguments for GET");
    }
    
    // Запрашиваем значение из хэш таблицы
    char* value = kvstore_get(&server->store, cmd->argv[1]);
    if (value) {
        stats_increment(&server->stats, "cache_hits");
        char* resp = resp_bulk_string(value);
        free(value);
        return resp;
    }
    
    // Если значение не найдено, то возвращаем NULL ($-1\r\n)
    stats_increment(&server->stats, "cache_misses");
    return resp_bulk_string(NULL);
}

// Обработка команды SET
static char* handle_set(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    stats_increment(&server->stats, "cmd_set");
    
    if (cmd->argc < 3) {
        return resp_error("ERR wrong number of arguments for SET");
    }
    
    int ttl = server->config.default_ttl;
    
    // Сохраняем kv значение в таблицу
    if (kvstore_set(&server->store, cmd->argv[1], cmd->argv[2], ttl) == 0) {
        return resp_simple_string("OK");
    }
    
    return resp_error("ERR memory limit reached");
}

// Обработка команды DEL
static char* handle_del(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    stats_increment(&server->stats, "cmd_del");
    
    if (cmd->argc < 2) {
        return resp_error("ERR wrong number of arguments for DEL");
    }
    
    // Удаляем каждый ключ
    int deleted = 0;
    for (int i = 1; i < cmd->argc; i++) {
        deleted += kvstore_del(&server->store, cmd->argv[i]);
    }
    
    // Возвращаем количество удаленных ключей
    return resp_integer(deleted);
}

// Обработка команды EXPIRE
static char* handle_expire(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    
    if (cmd->argc != 3) {
        return resp_error("ERR wrong number of arguments for EXPIRE");
    }
    
    // Устанавливаем TTL для kv значения
    int seconds = atoi(cmd->argv[2]);
    int result = kvstore_expire(&server->store, cmd->argv[1], seconds);
    
    return resp_integer(result);
}

// Обработка команды TTL
static char* handle_ttl(Server* server, RESPCommand* cmd) {
    stats_increment(&server->stats, "total_commands");
    
    if (cmd->argc != 2) {
        return resp_error("ERR wrong number of arguments for TTL");
    }
    
    // Запрашиваем TTL из таблицы
    int ttl = kvstore_ttl(&server->store, cmd->argv[1]);

    return resp_integer(ttl);
}

// Обработка команды STATS
static char* handle_stats(Server* server) {
    stats_increment(&server->stats, "total_commands");
    
    pthread_mutex_lock(&server->stats.stats_lock);
    
    // Вычисляем время работы сервера
    time_t uptime = time(NULL) - server->stats.start_time;
    int hours = uptime / 3600;
    int minutes = (uptime % 3600) / 60;
    int seconds = uptime % 60;
    
    // Вычисляем hit ratio
    double hit_ratio = 0.0;
    uint64_t total_gets = server->stats.cache_hits + server->stats.cache_misses;
    if (total_gets > 0) {
        hit_ratio = (double)server->stats.cache_hits / total_gets * 100.0;
    }
    
    // Получаем значения памяти 
    pthread_mutex_lock(&server->store.memory_lock);
    int64_t used_mb = server->store.used_memory / (1024 * 1024);
    int64_t max_mb = server->store.max_memory / (1024 * 1024);
    double mem_percent = (double)server->store.used_memory / server->store.max_memory * 100.0;
    uint64_t total_entries = server->store.total_entries;
    pthread_mutex_unlock(&server->store.memory_lock);
    
    char lines[25][256];
    int line_count = 0;
    
    sprintf(lines[line_count++], "REPA Statistics");
    sprintf(lines[line_count++], "1. Requests");
    sprintf(lines[line_count++], "  total_commands: %lu", server->stats.total_commands);
    sprintf(lines[line_count++], "  cmd_get: %lu", server->stats.cmd_get);
    sprintf(lines[line_count++], "  cmd_set: %lu", server->stats.cmd_set);
    sprintf(lines[line_count++], "  cmd_del: %lu", server->stats.cmd_del);
    sprintf(lines[line_count++], "2. Cache");
    sprintf(lines[line_count++], "  cache_hits: %lu", server->stats.cache_hits);
    sprintf(lines[line_count++], "  cache_misses: %lu", server->stats.cache_misses);
    sprintf(lines[line_count++], "  hit_ratio: %.1f%%", hit_ratio);
    sprintf(lines[line_count++], "3. Memory");
    if (used_mb > 0) {
        sprintf(lines[line_count++], "  used: %ld / %ld MiB (%.1f%%)", used_mb, max_mb, mem_percent);
    } else {
        sprintf(lines[line_count++], "  used: %ld bytes / %ld MiB (%.3f%%)", server->store.used_memory, max_mb, mem_percent);
    }
    sprintf(lines[line_count++], "  total_entries: %lu", total_entries);
    sprintf(lines[line_count++], "4. Eviction");
    sprintf(lines[line_count++], "  evictions: %lu", server->stats.evictions);
    sprintf(lines[line_count++], "  expired_removals: %lu", server->stats.expired_removals);
    sprintf(lines[line_count++], "  eviction_enabled: %s", server->config.enable_eviction ? "yes" : "no");
    sprintf(lines[line_count++], "5. Connections");
    sprintf(lines[line_count++], "  current: %lu", server->stats.current_connections);
    sprintf(lines[line_count++], "  total: %lu", server->stats.total_connections);
    sprintf(lines[line_count++], "  uptime: %dh %dm %ds", hours, minutes, seconds);
    
    pthread_mutex_unlock(&server->stats.stats_lock);
    
    // Формируем RESP массив
    char* result = malloc(8192);
    int pos = sprintf(result, "*%d\r\n", line_count);
    
    for (int i = 0; i < line_count; i++) {
        int len = strlen(lines[i]);
        pos += sprintf(result + pos, "$%d\r\n%s\r\n", len, lines[i]);
    }
    
    return result;
}

// Обработка команды QUIT
static char* handle_quit(Server* server) {
    stats_increment(&server->stats, "total_commands");
    return resp_simple_string("OK"); // Возвращаем +OK\r\n
}


char* process_command(Server* server, Client* client, const char* buffer, int len) {
    RESPCommand cmd = {0};
    
    // Парсим RESP команду
    int parsed = parse_resp_array(buffer, len, &cmd);
    if (parsed < 0 || cmd.argc == 0) {
        return resp_error("ERR protocol error");
    }
    
    for (int i = 0; cmd.argv[0][i]; i++) {
        cmd.argv[0][i] = toupper(cmd.argv[0][i]);
    }
    
    char* response = NULL;
    
    if (strcmp(cmd.argv[0], "HELLO") == 0) {
        response = handle_hello(server, &cmd);
    } else if (strcmp(cmd.argv[0], "AUTH") == 0) {
        response = handle_auth(server, client, &cmd);
    } else if (strcmp(cmd.argv[0], "PING") == 0) {
        response = handle_ping(server, &cmd);
    } else if (strcmp(cmd.argv[0], "QUIT") == 0) {
        response = handle_quit(server);
    } else if (!client->authenticated) {
        response = resp_error("NOAUTH Authentication required"); // для последующих команд требуется авторизация
    } else if (strcmp(cmd.argv[0], "GET") == 0) {
        response = handle_get(server, &cmd);
    } else if (strcmp(cmd.argv[0], "SET") == 0) {
        response = handle_set(server, &cmd);
    } else if (strcmp(cmd.argv[0], "DEL") == 0) {
        response = handle_del(server, &cmd);
    } else if (strcmp(cmd.argv[0], "EXPIRE") == 0) {
        response = handle_expire(server, &cmd);
    } else if (strcmp(cmd.argv[0], "TTL") == 0) {
        response = handle_ttl(server, &cmd);
    } else if (strcmp(cmd.argv[0], "STATS") == 0) {
        response = handle_stats(server);
    } else {
        response = resp_error("ERR unknown command");
    }
    
    free_command(&cmd);
    return response;
}