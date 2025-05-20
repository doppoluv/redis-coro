#include "master.h"
#include "logger.h"
#include "config.h"
#include <stdio.h>
#include <unistd.h>
#include <wait.h>
#include <errno.h>
#include <string.h>
#include <signal.h>

static volatile sig_atomic_t received_sighup = 0;
static volatile sig_atomic_t received_sigterm = 0;

static void sighup_handler(int sig) {
    received_sighup = 1;
}

static void sigterm_handler(int sig) {
    received_sigterm = 1;
}

void init() {
    printf("task_manager initialized\n");
    register_worker("task_manager", "task_manager.so", "task_manager_main", ALWAYS, 0);
}

void fini() {
    printf("task_manager finished\n");
}

const char* name() {
    return "task_manager";
}

void task_manager_main(void) {
    signal(SIGHUP, sighup_handler);
    signal(SIGTERM, sigterm_handler);

    while (1) {
        if (received_sigterm) {
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Terminating task_manager_main");
            break;
        }
        
        if (received_sighup) {
            received_sighup = 0;
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "SIGHUP received, processing exec_program");

            ConfigVariable exec_program_var = get_variable("exec_program");
            if (exec_program_var.type != STRING || exec_program_var.count != 1) {
                write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Invalid or missing exec_program configuration");
                continue;
            }
            const char* program = exec_program_var.data.string[0];

            pid_t pid = fork();
            if (pid == 0) {
                execl(program, program, NULL);
                write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to exec %s: %s", program, strerror(errno));
                exit(1);
            } else if (pid > 0) {
                int status;
                if (waitpid(pid, &status, 0) > 0) {
                    if (WIFEXITED(status)) {
                        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                                 "Child process %d finished with code: %d", pid, WEXITSTATUS(status));
                    } else if (WIFSIGNALED(status)) {
                        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                                 "Child process %d terminated by signal: %d", pid, WTERMSIG(status));
                    } else if (WIFSTOPPED(status)) {
                        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                                 "Child process %d stopped by signal: %d", pid, WSTOPSIG(status));
                    }
                }
            } else {
                write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to fork for program %s", program);
                continue;
            }
        }

        sleep(1);
    }
}