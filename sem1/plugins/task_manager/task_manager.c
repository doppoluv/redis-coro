#include "master.h"
#include "logger.h"
#include "config.h"
#include "my_popen.h"
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/epoll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>

#define MAX_EVENTS 64
#define BUFFER_SIZE 16384
#define SOCKET_PATH "connection_socket"
#define DEFAULT_MAX_CLIENTS 12

static volatile sig_atomic_t received_signal = 0;
static int signal_pipe[2];

typedef struct {
    int client_fd;
    int child_pid;
    int pipes[3];
    char buffer[BUFFER_SIZE];
    int buffer_pos;
} ClientSession;

static void signal_handler(int sig) {
    write(signal_pipe[1], &sig, sizeof(sig));
}

static int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) {
        return -1;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        return -1;
    }
    return 0;
}

static void close_session_pipes(ClientSession *session, int epoll_fd) {
    if (session->pipes[0] != -1) {
        close(session->pipes[0]);
        session->pipes[0] = -1;
    }
    if (session->pipes[1] != -1) {
        close(session->pipes[1]);
        session->pipes[1] = -1;
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, session->pipes[1], NULL);
    }
    if (session->pipes[2] != -1) {
        close(session->pipes[2]);
        session->pipes[2] = -1;
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, session->pipes[2], NULL);
    }
}

static void terminate_child_process(ClientSession *session, int epoll_fd) {
    if (session->child_pid) {
        kill(session->child_pid, SIGTERM);
        my_pclose(session->child_pid);
        close_session_pipes(session, epoll_fd);
        session->child_pid = 0;
    }
}

static void shift_buffer(ClientSession *session, char *newline) {
    int remaining = session->buffer_pos - (newline - session->buffer + 1);
    memmove(session->buffer, newline + 1, remaining);
    session->buffer_pos = remaining;
    session->buffer[remaining] = '\0';
}

static int init_server(int *server_fd, int *epoll_fd, int max_clients) {
    *server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (*server_fd == -1) {
        return -1;
    }

    struct sockaddr_un addr = { 
        .sun_family = AF_UNIX 
    };
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);
    unlink(SOCKET_PATH);

    if (bind(*server_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        close(*server_fd);
        return -1;
    }

    if (listen(*server_fd, max_clients) == -1) {
        close(*server_fd);
        return -1;
    }

    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "The server started listening to the connection socket");

    *epoll_fd = epoll_create1(0);
    if (*epoll_fd == -1) {
        close(*server_fd);
        return -1;
    }

    return 0;
}

static int handle_new_client(int server_fd, int epoll_fd, ClientSession *sessions, int max_clients, int *active_clients) {
    int client_fd = accept(server_fd, NULL, NULL);
    if (client_fd == -1) {
        write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to accept client: %s", strerror(errno));
        return -1;
    }

    if (*active_clients >= max_clients) {
        char abort_msg[] = "ABORT Max clients reached\n";
        send(client_fd, abort_msg, sizeof(abort_msg) - 1, MSG_NOSIGNAL);
        close(client_fd);
        return 0;
    }

    int session_idx;
    for (session_idx = 0; session_idx < max_clients; session_idx++) {
        if (sessions[session_idx].client_fd == 0) {
            break;
        }
    }

    if (set_nonblocking(client_fd) != 0) {
        close(client_fd);
        return 0;
    }

    struct epoll_event ev = { .events = EPOLLIN, .data.fd = client_fd };
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, client_fd, &ev);

    sessions[session_idx].client_fd = client_fd;
    sessions[session_idx].child_pid = 0;
    sessions[session_idx].pipes[0] = sessions[session_idx].pipes[1] = sessions[session_idx].pipes[2] = -1;
    sessions[session_idx].buffer_pos = 0;
    (*active_clients)++;

    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "The server started new session. File descriptor is %d", client_fd);
    return 0;
}

static void process_exit_command(ClientSession *session, int epoll_fd, int *active_clients) {
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "The server finished session. File descriptor is %d", session->client_fd);
    terminate_child_process(session, epoll_fd);
    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, session->client_fd, NULL);
    close(session->client_fd);
    session->client_fd = 0;
    (*active_clients)--;
}

static void process_run_command(ClientSession *session, char *command, int epoll_fd, int *active_clients) {
    terminate_child_process(session, epoll_fd);

    char* args[64];
    int argc = 0;
    char* token = strtok(command + 4, " ");
    while (token && argc < 63) {
        args[argc++] = token;
        token = strtok(NULL, " ");
    }
    args[argc] = NULL;

    if (my_popen(args[0], args, NULL, session->pipes, &session->child_pid) != 0) {
        write_log(FILESTREAM, LOG_WARNING, __FILE__, __LINE__,
                  "Can not run command %s in session with file descriptor %d", command + 4, session->client_fd);
        send(session->client_fd, "ABORT Failed to run command\n", 27, MSG_NOSIGNAL);
        process_exit_command(session, epoll_fd, active_clients);
        return;
    }

    if (set_nonblocking(session->pipes[1]) != 0 || set_nonblocking(session->pipes[2]) != 0) {
        terminate_child_process(session, epoll_fd);
        send(session->client_fd, "ABORT Failed to set up pipes\n", 28, MSG_NOSIGNAL);
        process_exit_command(session, epoll_fd, active_clients);
        return;
    }

    struct epoll_event ev = { .events = EPOLLIN };
    ev.data.fd = session->pipes[1];
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, session->pipes[1], &ev);
    ev.data.fd = session->pipes[2];
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, session->pipes[2], &ev);
}

static void process_input_command(ClientSession *session, char *command) {
    if (session->child_pid == 0) {
        char error_msg[] = "ERROR No program running\n";
        send(session->client_fd, error_msg, strlen(error_msg), MSG_NOSIGNAL);
        write_log(FILESTREAM, LOG_WARNING, __FILE__, __LINE__,
                  "Incorrect command INPUT in session with file descriptor %d", session->client_fd);
    } else {
        char* input_data = command + 6;
        size_t len = strlen(input_data);
        if (write(session->pipes[0], input_data, len) != len || write(session->pipes[0], "\n", 1) != 1) {
            write_log(FILESTREAM, LOG_ERROR, __FILE__, __LINE__, "Failed to write to child process stdin");
        }
    }
}

static void process_client_command(ClientSession *session, char *command, int epoll_fd, int *active_clients) {
    write_log(FILESTREAM, LOG_DEBUG, __FILE__, __LINE__, "Processing command: %s in session %d", command, session->client_fd);

    if (strncmp(command, "RUN ", 4) == 0) {
        process_run_command(session, command, epoll_fd, active_clients);
    } else if (strncmp(command, "INPUT ", 6) == 0) {
        process_input_command(session, command);
    } else if (strcmp(command, "EXIT") == 0) {
        process_exit_command(session, epoll_fd, active_clients);
    } else {
        write_log(FILESTREAM, LOG_WARNING, __FILE__, __LINE__,
                  "Incorrect command %s in session with file descriptor %d", command, session->client_fd);
        send(session->client_fd, "ABORT Invalid command\n", 21, MSG_NOSIGNAL);
        process_exit_command(session, epoll_fd, active_clients);
    }
}

static void handle_child_output(ClientSession *session, int fd, int epoll_fd) {
    char buffer[BUFFER_SIZE];
    int is_stderr = (fd == session->pipes[2]);
    int bytes_read = read(fd, buffer, BUFFER_SIZE - 1);

    if (bytes_read > 0) {
        buffer[bytes_read] = '\0';
        char *line = buffer;
        char *end;
        while ((end = strchr(line, '\n')) != NULL) {
            *end = '\0';
            if (*line != '\0') {
                char response[BUFFER_SIZE + 32];
                snprintf(response, sizeof(response), "%s %s\n", is_stderr ? "ERROR" : "OUTPUT", line);
                send(session->client_fd, response, strlen(response), MSG_NOSIGNAL);
            }
            line = end + 1;
        }
    } else if (bytes_read == 0) {
        close_session_pipes(session, epoll_fd);
        int exit_code = my_pclose(session->child_pid);

        char response[256];
        snprintf(response, sizeof(response), "RETURN %d\n", exit_code >= 0 ? exit_code : -1);
        send(session->client_fd, response, strlen(response), MSG_NOSIGNAL);

        session->child_pid = 0;
    }
}

static void cleanup_sessions(ClientSession *sessions, int max_clients, int epoll_fd, int server_fd) {
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "The server shutting down due to signal %d", received_signal);
    for (int i = 0; i < max_clients; i++) {
        if (sessions[i].client_fd) {
            char abort_msg[] = "ABORT Server shutting down\n";
            send(sessions[i].client_fd, abort_msg, sizeof(abort_msg) - 1, MSG_NOSIGNAL);

            write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                      "The server finished session. File descriptor is %d", sessions[i].client_fd);

            epoll_ctl(epoll_fd, EPOLL_CTL_DEL, sessions[i].client_fd, NULL);
            close(sessions[i].client_fd);

            terminate_child_process(&sessions[i], epoll_fd);
            sessions[i].client_fd = 0;
        }
    }

    free(sessions);
    close(epoll_fd);
    close(server_fd);
    close(signal_pipe[0]);
    close(signal_pipe[1]);
    unlink(SOCKET_PATH);
    write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__, "The server shutdown completed");
}

static void handle_signal_event(int signal_fd, ClientSession *sessions, int max_clients, int epoll_fd, int server_fd) {
    int sig;
    read(signal_fd, &sig, sizeof(sig));
    received_signal = sig;
    cleanup_sessions(sessions, max_clients, epoll_fd, server_fd);
}

static void handle_client_input(ClientSession *session, int epoll_fd, int *active_clients) {
    char* buf = session->buffer + session->buffer_pos;
    int bytes_read = read(session->client_fd, buf, BUFFER_SIZE - session->buffer_pos - 1);
    if (bytes_read <= 0) {
        write_log(FILESTREAM, LOG_INFO, __FILE__, __LINE__,
                  "The server finished session. File descriptor is %d", session->client_fd);
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, session->client_fd, NULL);
        close(session->client_fd);
        terminate_child_process(session, epoll_fd);
        session->client_fd = 0;
        (*active_clients)--;
        return;
    }

    session->buffer_pos += bytes_read;
    session->buffer[session->buffer_pos] = '\0';

    char* newline;
    while ((newline = strchr(session->buffer, '\n'))) {
        *newline = '\0';
        char* command = session->buffer;
        process_client_command(session, command, epoll_fd, active_clients);
        shift_buffer(session, newline);
    }
}

static void process_event(struct epoll_event *event, int server_fd, int signal_fd, ClientSession *sessions, int max_clients, int *active_clients, int epoll_fd) {
    if (event->data.fd == signal_fd) {
        handle_signal_event(signal_fd, sessions, max_clients, epoll_fd, server_fd);
        return;
    }

    if (event->data.fd == server_fd) {
        handle_new_client(server_fd, epoll_fd, sessions, max_clients, active_clients);
        return;
    }

    for (int j = 0; j < max_clients; j++) {
        if (sessions[j].client_fd == 0) {
            continue;
        }

        if (event->data.fd == sessions[j].client_fd) {
            handle_client_input(&sessions[j], epoll_fd, active_clients);
        } else if (sessions[j].child_pid && (event->data.fd == sessions[j].pipes[1] || event->data.fd == sessions[j].pipes[2])) {
            handle_child_output(&sessions[j], event->data.fd, epoll_fd);
        }
    }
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
    int max_clients = DEFAULT_MAX_CLIENTS;
    ConfigVariable max_clients_var = get_variable("max_client_supported");
    if (max_clients_var.type == INTEGER && max_clients_var.count == 1) {
        max_clients = *max_clients_var.data.integer;
    }

    if (pipe(signal_pipe) == -1) {
        return;
    }
    if (set_nonblocking(signal_pipe[0]) != 0) {
        close(signal_pipe[0]);
        close(signal_pipe[1]);
        return;
    }

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGHUP, signal_handler);

    int server_fd, epoll_fd;
    if (init_server(&server_fd, &epoll_fd, max_clients) != 0) {
        close(signal_pipe[0]);
        close(signal_pipe[1]);
        return;
    }

    struct epoll_event ev = { .events = EPOLLIN };
    ev.data.fd = server_fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, server_fd, &ev);
    ev.data.fd = signal_pipe[0];
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, signal_pipe[0], &ev);

    ClientSession* sessions = calloc(max_clients, sizeof(ClientSession));
    if (!sessions) {
        close(server_fd);
        close(epoll_fd);
        close(signal_pipe[0]);
        close(signal_pipe[1]);
        return;
    }

    for (int i = 0; i < max_clients; i++) {
        sessions[i].client_fd = 0;
        sessions[i].child_pid = 0;
        sessions[i].pipes[0] = sessions[i].pipes[1] = sessions[i].pipes[2] = -1;
        sessions[i].buffer_pos = 0;
    }

    int active_clients = 0;
    struct epoll_event events[MAX_EVENTS];
    
    while (1) {
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, -1);
        if (nfds == -1 && errno != EINTR) {
            cleanup_sessions(sessions, max_clients, epoll_fd, server_fd);
            return;
        }

        for (int i = 0; i < nfds; i++) {
            process_event(&events[i], server_fd, signal_pipe[0], sessions, max_clients, &active_clients, epoll_fd);
        }
    }
}