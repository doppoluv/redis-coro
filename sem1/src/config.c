#include "config.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>

#define MAX_VARIABLES 128
#define MAX_NAME_LEN 121

static ConfigVariable* config_table = NULL;
static int config_count = 0;
static int is_initialized = 0;

// // Заглушка для тестов
// int write_log(OutputStream stream, LogLevel level, char* filename, int line_number, char* format, ...) {
// }

int create_config_table(void) {
    if (is_initialized) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Config table already initialized");
        return 1;
    }

    config_table = calloc(MAX_VARIABLES, sizeof(ConfigVariable));
    if (!config_table) {
        write_log(FILESTREAM, LOG_FATAL, __FILE__, __LINE__, "Failed to allocate config table");
        return 1;
    }

    config_count = 0;
    is_initialized = 1;
    return 0;
}

int destroy_config_table(void) {
    if (!is_initialized) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Config table already destroyed");
        return 1;
    }

    for (int i = 0; i < config_count; i++) {
        free(config_table[i].name);
        free(config_table[i].description);
        if (config_table[i].type == INTEGER) {
            free(config_table[i].data.integer);
        } else if (config_table[i].type == REAL) {
            free(config_table[i].data.real);
        } else if (config_table[i].type == STRING) {
            for (int j = 0; j < config_table[i].count; j++) {
                free(config_table[i].data.string[j]);
            }
            free(config_table[i].data.string);
        }
    }

    free(config_table);
    config_table = NULL;
    config_count = 0;
    is_initialized = 0;
    return 0;
}

static void trim(char* str) {
    char* start = str;
    while (isspace((unsigned char)*start)) {
        start++;
    }

    char* end = start + strlen(start) - 1;
    while (end > start && isspace((unsigned char)*end)) {
        *end-- = '\0';
    }

    memmove(str, start, strlen(start) + 1);
}

static void strip_quotes(char* str) {
    size_t len = strlen(str);
    if (len >= 2 && str[0] == '"' && str[len - 1] == '"') {
        str[len - 1] = '\0';
        memmove(str, str + 1, len - 1);
    }
}

static int is_valid_key(const char* name) {
    if (strlen(name) == 0 || strlen(name) > MAX_NAME_LEN) {
        return 0;
    }

    for (size_t i = 0; i < strlen(name); i++) {
        char c = name[i];
        if (!(isalnum(c) || c == '_' || c == '-')) {
            return 0;
        }
    }

    return 1;
}

static int parse_line(const char* line, const char* current_file, const char* dir_path) {
    char buffer[1024];
    strncpy(buffer, line, sizeof(buffer));
    buffer[sizeof(buffer) - 1] = '\0';

    char* comment = strchr(buffer, '#');
    if (comment) {
        *comment = '\0';
    }

    trim(buffer);
    if (strlen(buffer) == 0) {
        return 0;
    }

    

    char* eq = strchr(buffer, '=');
    if (!eq) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Syntax error in config: %s", buffer);
        return 1;
    }
    *eq = '\0';
    char* name = buffer;
    char* value = eq + 1;
    trim(name);
    trim(value);

    if (!is_valid_key(name)) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Invalid variable name: %s", name);
        return 1;
    }

    ConfigVariable var = { .name = strdup(name), .description = NULL, .count = 1 };
    if (!var.name) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to allocate memory for variable name");
        return 1;
    }

    if (value[0] == '[') {
        char* end = strchr(value, ']');
        if (!end) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Invalid array syntax: %s", value);
            free(var.name);
            return 1;
        }
        *end = '\0';

        char* items = value + 1;
        char* items_copy = strdup(items);
        if (!items_copy) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to allocate memory for items copy");
            free(var.name);
            return 1;
        }

        var.count = 0;
        char* token = strtok(items_copy, ",");
        while (token) {
            var.count++;
            token = strtok(NULL, ",");
        }

        free(items_copy);

        if (var.count == 0) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Empty array: %s", value);
            free(var.name);
            return 1;
        }

        var.type = STRING;
        var.data.string = malloc(var.count * sizeof(char*));
        items_copy = strdup(items);

        int i = 0;
        token = strtok(items_copy, ",");
        while (token) {
            trim(token);
            strip_quotes(token);

            var.data.string[i] = strdup(token);
            if (!var.data.string[i]) {
                write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to allocate memory for string");
                while (i > 0) free(var.data.string[--i]);
                free(var.data.string);
                free(var.name);
                free(items_copy);
                return 1;
            }

            i++;
            token = strtok(NULL, ",");
        }

        free(items_copy);
    } else if (isdigit(value[0]) || value[0] == '-') {
        if (strchr(value, '.')) {
            var.type = REAL;
            var.data.real = malloc(sizeof(double));
            *var.data.real = atof(value);
        } else {
            var.type = INTEGER;
            var.data.integer = malloc(sizeof(int64_t));
            *var.data.integer = atoll(value);
        }
    } else {
        var.type = STRING;
        var.data.string = malloc(sizeof(char*));
        strip_quotes(value);
        var.data.string[0] = strdup(value);
    }

    if (does_variable_exist(var.name)) {
        ConfigVariable old = get_variable(var.name);
        
        if (old.type == INTEGER) {
            free(old.data.integer);
        } else if (old.type == REAL) {
            free(old.data.real);
        } else if (old.type == STRING) {
            for (int i = 0; i < old.count; i++) {
                free(old.data.string[i]);
            }
            free(old.data.string);
        }

        free(old.name);
    }

    return set_variable(var);
}

int parse_config(const char* path) {
    FILE* file = fopen(path, "r");
    if (!file) {
        if (errno == EACCES) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Have no permissions for file %s", path);
        } else {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "File %s not found", path);
        }
        return 1;
    }

    char line[1024];
    int line_num = 0;
    while (fgets(line, sizeof(line), file)) {
        line_num++;
        if (parse_line(line, strrchr(path, '/') ? strrchr(path, '/') + 1 : path, path) != 0) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, 
                     "Configuration file %s has syntax error at %d: %s", path, line_num, line);
        }
    }

    fclose(file);
    return 0;
}

int define_variable(const ConfigVariable variable) {
    if (!is_initialized || config_count >= MAX_VARIABLES) {
        return 1;
    }

    config_table[config_count++] = variable;
    return 0;
}

ConfigVariable get_variable(const char* name) {
    if (!is_initialized) {
        return (ConfigVariable){ .type = UNDEFINED };
    }

    for (int i = 0; i < config_count; i++) {
        if (strcmp(config_table[i].name, name) == 0) {
            return config_table[i];
        }
    }

    return (ConfigVariable){ .type = UNDEFINED };
}

int set_variable(const ConfigVariable variable) {
    if (!is_initialized || config_count >= MAX_VARIABLES) {
        return 1;
    }

    for (int i = 0; i < config_count; i++) {
        if (strcmp(config_table[i].name, variable.name) == 0) {
            config_table[i] = variable;
            return 0;
        }
    }

    config_table[config_count++] = variable;
    return 0;
}

bool does_variable_exist(const char* name) {
    if (!is_initialized) {
        return false;
    }

    for (int i = 0; i < config_count; i++) {
        if (strcmp(config_table[i].name, name) == 0) {
            return true;
        }
    }

    return false;
}
