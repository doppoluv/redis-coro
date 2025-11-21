#include "my_popen.h"
#include "logger.h"
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <sys/wait.h>
#include <stdio.h>

int my_popen(const char *command, char *const argv[], char *const envp[], int pipes[3], pid_t *child_pid) {
    int stdin_pipe[2];
    int stdout_pipe[2];
    int stderr_pipe[2];

    if (pipe(stdin_pipe) == -1 || pipe(stdout_pipe) == -1 || pipe(stderr_pipe) == -1) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to create pipes: %s", strerror(errno));
        return -1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Fork failed: %s", strerror(errno));
        close(stdin_pipe[0]);
        close(stdin_pipe[1]);
        close(stdout_pipe[0]);
        close(stdout_pipe[1]);
        close(stderr_pipe[0]);
        close(stderr_pipe[1]);
        return -1;
    }

    if (pid == 0) {
        close(stdin_pipe[1]);
        close(stdout_pipe[0]);
        close(stderr_pipe[0]);

        if (dup2(stdin_pipe[0], STDIN_FILENO) == -1 ||
            dup2(stdout_pipe[1], STDOUT_FILENO) == -1 ||
            dup2(stderr_pipe[1], STDERR_FILENO) == -1) {
            _exit(127);
        }

        close(stdin_pipe[0]);
        close(stdout_pipe[1]);
        close(stderr_pipe[1]);

        execvp(command, argv);
        _exit(127);
    }

    close(stdin_pipe[0]);
    close(stdout_pipe[1]);
    close(stderr_pipe[1]);
    pipes[0] = stdin_pipe[1];
    pipes[1] = stdout_pipe[0];
    pipes[2] = stderr_pipe[0];

    *child_pid = pid;
    write_log(FILESTREAM, LOG_DEBUG, __FILE__, __LINE__, "Started child process %d for command %s", pid, command);
    return 0;
}

int my_pclose(pid_t pid) {
    if (pid <= 0) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Invalid pid %d in my_pclose", pid);
        return -1;
    }

    int status;
    pid_t ret;
    write_log(FILESTREAM, LOG_DEBUG, __FILE__, __LINE__, "Waiting for child process %d", pid);
    while ((ret = waitpid(pid, &status, 0)) == -1) {
        if (errno != EINTR) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "waitpid failed for pid %d: %s", pid, strerror(errno));
            return -1;
        }
    }
    
    if (ret == pid) {
        if (WIFEXITED(status)) {
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Child process %d exited with code %d", pid, WEXITSTATUS(status));
            return WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Child process %d terminated by signal %d", pid, WTERMSIG(status));
            return -1;
        } else if (WIFSTOPPED(status)) {
            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "Child process %d stopped by signal %d", pid, WSTOPSIG(status));
            return -1;
        }
    }
    
    write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Unexpected waitpid return %d for pid %d", ret, pid);
    return -1;
}