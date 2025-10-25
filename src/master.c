#include "repa.h"
#include "config.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static Server global_server;
static volatile sig_atomic_t shutdown_signal_received = 0;

static void signal_handler(int sig) {
    if (sig == SIGINT || sig == SIGTERM || sig == SIGQUIT) {
        if (!shutdown_signal_received) {
            shutdown_signal_received = 1;
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Received shutdown signal (SIG%d)", sig);
            global_server.shutdown_requested = true;
        }
    }
}

static void print_usage(const char* prog_name) {
    printf("Usage: %s [OPTIONS]\n\n", prog_name);
    printf("Options:\n");
    printf("  --port <num>            (default: 23209)\n");
    printf("  --config <path>         (default: repa.conf)\n");
    printf("  --verbose               (default: false)\n");
    printf("  --max-memory-mb <num>   (default: 256)\n");
    printf("  --workers <num>         (default: 4)\n");
    printf("  --default-ttl <sec>     (default: 0 (no TTL))\n");
    printf("  --enable-eviction       (default: true)\n");
    printf("  --eviction-interval <s> (default: 10)\n");
}

static ServerConfig load_config(int argc, char** argv) {
    ServerConfig config = {
        .port = 23209,
        .workers = 4,
        .max_memory_mb = 256,
        .default_ttl = 0,
        .log_level = "info",
        .log_output = "repa.log",
        .default_user = "admin",
        .default_password = "admin",
        .enable_eviction = true,
        .eviction_interval = 10
    };
    
    char* config_path = NULL;
    // Флаги для приоритета командной строки
    bool verbose = false;
    bool cli_port_set = false, cli_workers_set = false, cli_memory_set = false, cli_ttl_set = false;
    bool cli_user_set = false, cli_pass_set = false, cli_log_level_set = false, cli_log_output_set = false;
    bool cli_eviction_set = false, cli_eviction_interval_set = false;
    
    // Парсим арги командной строки
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            exit(0);
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            config.port = atoi(argv[++i]);
            cli_port_set = true;
        } else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
            cli_log_level_set = true;
        } else if (strcmp(argv[i], "--max-memory-mb") == 0 && i + 1 < argc) {
            config.max_memory_mb = atoll(argv[++i]);
            cli_memory_set = true;
        } else if (strcmp(argv[i], "--workers") == 0 && i + 1 < argc) {
            config.workers = atoi(argv[++i]);
            cli_workers_set = true;
        } else if (strcmp(argv[i], "--default-ttl") == 0 && i + 1 < argc) {
            config.default_ttl = atoi(argv[++i]);
            cli_ttl_set = true;
        } else if (strcmp(argv[i], "--default-user") == 0 && i + 1 < argc) {
            config.default_user = strdup(argv[++i]);
            cli_user_set = true;
        } else if (strcmp(argv[i], "--default-password") == 0 && i + 1 < argc) {
            config.default_password = strdup(argv[++i]);
            cli_pass_set = true;
        } else if (strcmp(argv[i], "--log-level") == 0 && i + 1 < argc) {
            config.log_level = strdup(argv[++i]);
            cli_log_level_set = true;
        } else if (strcmp(argv[i], "--log-output") == 0 && i + 1 < argc) {
            config.log_output = strdup(argv[++i]);
            cli_log_output_set = true;
        } else if (strcmp(argv[i], "--enable-eviction") == 0) {
            ++i;
            if (strcmp(argv[i], "true") == 0) {
                config.enable_eviction = true;
                cli_eviction_set = true;
            } else if (strcmp(argv[i], "false") == 0) {
                config.enable_eviction = false;
                cli_eviction_set = true;
            } else {
                printf("Incorrect parameter for --enable-eviction (true, false)\n");
            }
        } else if (strcmp(argv[i], "--eviction-interval") == 0 && i + 1 < argc) {
            config.eviction_interval = atoi(argv[++i]);
            cli_eviction_interval_set = true;
        }
    }
    
    if (verbose) {
        config.log_level = "debug";
        cli_log_level_set = true;
    }
    
    // Парсим конфиг с учетом приоритета
    bool has_config_file = (config_path || access("repa.conf", F_OK) == 0);
    if (has_config_file) {
        if (create_config_table() == 0) {
            if (parse_config(config_path ? config_path : "repa.conf") == 0) {
                
                if (!cli_port_set && does_variable_exist("port")) {
                    ConfigVariable var = get_variable("port");
                    if (var.type == INTEGER) config.port = *var.data.integer;
                }
                
                if (!cli_workers_set && does_variable_exist("workers")) {
                    ConfigVariable var = get_variable("workers");
                    if (var.type == INTEGER) config.workers = *var.data.integer;
                }
                
                if (!cli_memory_set && does_variable_exist("max_memory_mb")) {
                    ConfigVariable var = get_variable("max_memory_mb");
                    if (var.type == INTEGER) config.max_memory_mb = *var.data.integer;
                }
                
                if (!cli_ttl_set && does_variable_exist("default_ttl")) {
                    ConfigVariable var = get_variable("default_ttl");
                    if (var.type == INTEGER) config.default_ttl = *var.data.integer;
                }
                
                if (!cli_user_set && does_variable_exist("default_user")) {
                    ConfigVariable var = get_variable("default_user");
                    if (var.type == STRING) config.default_user = strdup(var.data.string[0]);
                }
                
                if (!cli_pass_set && does_variable_exist("default_password")) {
                    ConfigVariable var = get_variable("default_password");
                    if (var.type == STRING) config.default_password = strdup(var.data.string[0]);
                }
                
                if (!cli_log_level_set && does_variable_exist("log_level")) {
                    ConfigVariable var = get_variable("log_level");
                    if (var.type == STRING) config.log_level = strdup(var.data.string[0]);
                }
                
                if (!cli_log_output_set && does_variable_exist("log_output")) {
                    ConfigVariable var = get_variable("log_output");
                    if (var.type == STRING) config.log_output = strdup(var.data.string[0]);
                }
                
                if (!cli_eviction_set && does_variable_exist("enable_eviction")) {
                    ConfigVariable var = get_variable("enable_eviction");
                    if (var.type == INTEGER) config.enable_eviction = (*var.data.integer != 0);
                }
                
                if (!cli_eviction_interval_set && does_variable_exist("eviction_interval")) {
                    ConfigVariable var = get_variable("eviction_interval");
                    if (var.type == INTEGER) config.eviction_interval = *var.data.integer;
                }
            }
            destroy_config_table();
        }
    }
    
    if (config.port < 1024 || config.port > 65535) {
        fprintf(stderr, "Error: port must be between 1024 and 65535\n");
        exit(1);
    }
    
    if (config.workers < 1 || config.workers > MAX_WORKERS) {
        fprintf(stderr, "Error: workers must be between 1 and %d\n", MAX_WORKERS);
        exit(1);
    }
    
    if (config.max_memory_mb < 1) {
        fprintf(stderr, "Error: max-memory-mb must be at least 1\n");
        exit(1);
    }
    
    if (config.eviction_interval < 1) {
        fprintf(stderr, "Error: eviction-interval must be at least 1\n");
        exit(1);
    }
    
    return config;
}

int main(int argc, char** argv) {
    ServerConfig config = load_config(argc, argv);
    
    if (init_logger(config.log_output, 10240) != 0) {
        fprintf(stderr, "Failed to initialize logger\n");
        return 1;
    }
    
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Repa Server Starting:");
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Config: port=%d, workers=%d, max_memory=%ldMB, ttl=%d",
              config.port, config.workers, config.max_memory_mb, config.default_ttl);
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Eviction: enabled=%s, interval=%ds",
              config.enable_eviction ? "yes" : "no", config.eviction_interval);
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Auth: user=%s", config.default_user);
    
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGQUIT, signal_handler);

    if (server_init(&global_server, &config) != 0) {
        write_log(FILESTREAM, LOG_FATAL, __FILE__, __LINE__, "Failed to initialize server");
        fini_logger();
        return 1;
    }

    if (server_start(&global_server) != 0) {
        write_log(FILESTREAM, LOG_FATAL, __FILE__, __LINE__, "Failed to start server");
        server_destroy(&global_server);
        fini_logger();
        return 1;
    }
    
    printf("Server started\n");
    printf("  Port: %d\n", config.port);
    printf("  Workers: %d\n", config.workers);
    printf("  Max Memory: %ld MB\n", config.max_memory_mb);
    printf("  Default User: %s\n", config.default_user);
    printf("  Eviction: %s (interval: %ds)\n", config.enable_eviction ? "enabled" : "disabled", config.eviction_interval);
    
    while (!global_server.shutdown_requested) {
        sleep(1);
    }
    
    printf("\nShutting down...\n");
    server_shutdown(&global_server);
    server_destroy(&global_server);
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Repa Server Stopped");
    fini_logger();
    printf("Server stopped.\n");
    return 0;
}