#include "master.h"
#include "logger.h"
#include "config.h"
#include <string.h>
#include <getopt.h>
#include <libgen.h>
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>

#define DEFAULT_LOG_SIZE_LIMIT 1024
#define DEFAULT_LOG_PATH "logs"
#define DEFAULT_CONFIG_PATH "proxy.conf"

#define MAX_PLUGINS 32
#define MAX_PLUGIN_NAME 256
#define MAX_WORKERS 8

static Worker workers[MAX_WORKERS];
static int worker_count = 0;

static int is_debug_mode = 0;
static int is_default_variables = 0;
static volatile sig_atomic_t is_terminate = 0;

Hook executor_start_hook = NULL;

static void load_plugin(const char* plugin_name, Plugin* plugins, int* plugin_count) {
    void *handle = dlopen(plugin_name, RTLD_LAZY);
    if (!handle) {
        write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't be opened.\n\
                 \tLibrary's path is %s\n\
                 \tdlopen: %s\n\
                 \tcheck plugins folder or rename library\n", plugin_name, dlerror());
        return;
    }

    union FuncConverter convert;
    
    convert.obj = dlsym(handle, "init");
    void_func_t init = convert.func;
    if (!init) {
        write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't execute %s.\n\
                 \tLibrary's name is %s. Dlsym message: %s\n\
                 \tcheck plugins folder or rename library\n", "init", plugin_name, dlerror());
        return;
    }

    convert.obj = dlsym(handle, "fini");
    void_func_t fini = convert.func;
    if (!fini) {
        write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't execute %s.\n\
                 \tLibrary's name is %s. Dlsym message: %s\n\
                 \tcheck plugins folder or rename library\n", "fini", plugin_name, dlerror());
        return;
    }

    convert.obj = dlsym(handle, "name");
    name_func_t name = convert.name_func;
    if (!name) {
        write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't execute %s.\n\
                 \tLibrary's name is %s. Dlsym message: %s\n\
                 \tcheck plugins folder or rename library\n", "name", plugin_name, dlerror());
        return;
    }

    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Plugin %s loaded", name());
    
    plugins[*plugin_count].handle = handle;
    plugins[*plugin_count].init = init;
    plugins[*plugin_count].fini = fini;
    plugins[*plugin_count].name = name;
    (*plugin_count)++;
    
    printf("Загружаем плагин: %s\n", name());
    init();
}

static void signal_handler(int sig) {
    if (sig == SIGINT || sig == SIGQUIT || sig == SIGTERM) {
        is_terminate = 1;
    }
}

static void terminate_workers(void) {
    for (int i = 0; i < worker_count; i++) {
        if (workers[i].is_running && workers[i].pid > 0) {
            kill(workers[i].pid, SIGTERM);
            int status;
            pid_t pid = waitpid(workers[i].pid, &status, 0);

            if (pid > 0) {
                if (WIFEXITED(status)) {
                    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                             "Worker's process %s with %d finished with code: %d", workers[i].name, workers[i].pid, WEXITSTATUS(status));
                } else if (WIFSIGNALED(status)) {
                    write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__,
                             "Worker's process %s with %d terminated by signal: %d", workers[i].name, workers[i].pid, WTERMSIG(status));
                }
            }

            workers[i].is_running = 0;
        }
    }

    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "All worker's processes terminated successfully");
}

static void start_worker(Worker* worker) {
    pid_t pid = fork();

    if (pid == 0) {
        void* handle = dlopen(worker->lib_name, RTLD_LAZY);
        if (!handle) {
            write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't be opened.\n\
                 \tLibrary's path is %s\n\
                 \tdlopen: %s\n\
                 \tcheck plugins folder or rename library\n", worker->lib_name, dlerror());
            exit(1);
        }
        
        union FuncConverter convert;
        
        convert.obj = dlsym(handle, worker->func_name);
        void_func_t func = convert.func;
        if (!func) {
            write_log(STDERR, LOG_ERROR, __FILE__, __LINE__, 
                 "Library couldn't execute %s.\n\
                 \tLibrary's name is %s. Dlsym message: %s\n\
                 \tcheck plugins folder or rename library\n", worker->func_name, worker->lib_name, dlerror());
            dlclose(handle);
            exit(1);
        }

        func();

        dlclose(handle);
        exit(0);
    } else if (pid > 0) {
        worker->pid = pid;
        worker->is_running = 1;
        worker->last_restart = get_time();
        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                 "Started worker %s with PID %d, last_restart: %ld", worker->name, pid, worker->last_restart);
    } else {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__,
                 "Can not start worker's process with pid: %d and name: %s", worker->pid, worker->name);
        return;
    }
}

void register_worker(const char* name, const char* lib_name, const char* func_name, RestartConstants restart, uint32_t cooldown) {
    if (worker_count >= MAX_WORKERS) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Can not create new worker's process for plugin: %s", lib_name);
        return;
    }
    
    Worker worker = {
        .name = strdup(name),
        .lib_name = strdup(lib_name),
        .func_name = strdup(func_name),
        .restart = restart,
        .cooldown = cooldown,
        .pid = 0,
        .is_running = 0,
        .last_restart = 0
    };

    if (!worker.name || !worker.lib_name || !worker.func_name) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Can not create new worker's process for plugin: %s", lib_name);
        free(worker.name);
        free(worker.lib_name);
        free(worker.func_name);
        return;
    }

    workers[worker_count] = worker;
    worker_count++;
    
    start_worker(&workers[worker_count - 1]);
}

int main(int argc, char* argv[]) {
    char *program_name = basename(argv[0]);
    is_debug_mode = (strcmp(program_name, "debug_proxy") == 0);

    signal(SIGINT, signal_handler);
    signal(SIGQUIT, signal_handler);
    signal(SIGTERM, signal_handler);

    char *config_path = NULL;
    char *log_path = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "c:l:")) != -1) {
        switch (opt) {
            case 'c':
                config_path = optarg;
                break;
            case 'l':
                log_path = optarg;
                break;
            default:
                fprintf(stderr, "Usage: %s [-c config_path] [-l log_path]\n", argv[0]);
                return 1;
        }
    }
    
    if (!config_path) {
        config_path = getenv("PROXY_CONFIG_PATH");
        if (!config_path) {
            config_path = DEFAULT_CONFIG_PATH;
        }
    }
    
    // Инициализация конфига
    if (create_config_table() != 0) {
        write_log(FILESTREAM, LOG_FATAL, __FILE__, __LINE__, "Failed to initialize config");
        fini_logger();
        return 1;
    }
    
    if (parse_config(config_path) != 0) {
        if (strcmp(config_path, DEFAULT_CONFIG_PATH) != 0) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to read config file %s, using default config file proxy.conf", config_path);
            if (parse_config(DEFAULT_CONFIG_PATH) != 0) {
                write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, 
                          "Failed to read defaulf config file proxy.conf, using default variables:\n"
                          "\tplugins = [greeting.so]\n\tlogs = 'logs'\n\tlog_file_size_limit = 1024\n");
                is_default_variables = 1;
            }
        } else {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, 
                "Failed to read defaulf config file proxy.conf, using default variables:\n"
                "\tplugins = [greeting.so]\n\tlogs = 'logs'\n\tlog_file_size_limit = 1024\n");
            is_default_variables = 1;
        }
    }
    
    int log_size_limit = DEFAULT_LOG_SIZE_LIMIT;

    // Получаем параметры из конфига
    if (is_default_variables == 0) {
        ConfigVariable log_size_var = get_variable("log_file_size_limit");
        if (log_size_var.type == INTEGER && log_size_var.count == 1) {
            log_size_limit = *log_size_var.data.integer;
        }

        ConfigVariable log_path_var = get_variable("logs");
        if (log_path_var.type == STRING && log_path_var.count == 1 && !log_path) {
            log_path = log_path_var.data.string[0];
        }
    }

    if (!log_path) {
        log_path = getenv("PROXY_LOG_PATH");
        if (!log_path) {
            log_path = DEFAULT_LOG_PATH;
        }
    }

    // Инициализация логгера
    if (init_logger(is_debug_mode ? NULL : log_path, log_size_limit) != 0) {
        write_log(STDERR, LOG_FATAL, __FILE__, __LINE__, "Failed to initialize logger");
        destroy_config_table();
        return 1;
    }

    // Загрузка плагинов
    Plugin plugins[MAX_PLUGINS];
    int plugin_count = 0;
    if (is_default_variables == 0) {
        ConfigVariable plugins_var = get_variable("plugins");
        if (plugins_var.type == STRING && plugins_var.count > 0) {
            for (int i = 0; i < plugins_var.count && plugin_count < MAX_PLUGINS; i++) {
                load_plugin(plugins_var.data.string[i], plugins, &plugin_count);
            }
        }
    }
    
    char* env_plugins = getenv("PROXY_MASTER_PLUGINS");
    if (env_plugins) {
        char* plugins_copy = strdup(env_plugins);
        char* token = strtok(plugins_copy, ",");
        while (token && plugin_count < MAX_PLUGINS) {
            load_plugin(token, plugins, &plugin_count);
            token = strtok(NULL, ",");
        }
        free(plugins_copy);
    } else if (is_default_variables == 0 && plugin_count == 0) {
        write_log(FILESTREAM, LOG_FATAL, __FILE__, __LINE__, "No plugins loaded");
        destroy_config_table();
        fini_logger();
        return 1;
    } else if (is_default_variables == 1) {
        load_plugin("greeting.so", plugins, &plugin_count);
    }

    while (!is_terminate && worker_count > 0) {
        for (int i = 0; i < worker_count; i++) {
            if (!workers[i].is_running && workers[i].restart != NEVER) {
                time_t now = get_time();
                if (now - workers[i].last_restart >= workers[i].cooldown) {
                    start_worker(&workers[i]);
                    if (workers[i].is_running) {
                        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                                 "Worker's process %s with %d restarted", workers[i].name, workers[i].pid);
                    } else {
                        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__,
                                 "Can not start worker's process with pid: %d and name: %s", workers[i].pid, workers[i].name);
                    }
                }
            } else if (workers[i].is_running) {
                int status;
                pid_t pid = waitpid(workers[i].pid, &status, WNOHANG);
                if (pid == workers[i].pid) {
                    workers[i].is_running = 0;
                    if (WIFEXITED(status)) {
                        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                                 "Worker's process %s with %d finished with code: %d", workers[i].name, pid, WEXITSTATUS(status));
                    } else if (WIFSIGNALED(status)) {
                        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__,
                                 "Worker's process %s with %d terminated by signal: %d", workers[i].name, pid, WTERMSIG(status));
                    }
                }
            }
        }
        sleep(1);
    }

    if (executor_start_hook) {
        executor_start_hook();
    }

    for (int i = 0; i < plugin_count; i++) {
        printf("Выгружаем плагин...\n");
        plugins[i].fini();
        dlclose(plugins[i].handle);
    }

    terminate_workers();
    for (int i = 0; i < worker_count; i++) {
        free(workers[i].name);
        free(workers[i].lib_name);
        free(workers[i].func_name);
    }

    if (destroy_config_table() == 1) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Couldn't shut down config");
        return 1;
    }

    if (fini_logger() == 1) {
        write_log(STDERR, LOG_FATAL, __FILE__, __LINE__, "Couldn't shut down logger");
        return 1;
    }

    return 0;
}