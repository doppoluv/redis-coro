#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/types.h>
#include <sys/select.h>
#include <fcntl.h>

#define SOCKET_PATH "connection_socket"
#define BUFFER_SIZE 16384

static volatile sig_atomic_t received_signal = 0;
static int client_fd = -1;
static int server_connected = 1;

static void signal_handler(int sig) {
    received_signal = sig;
}

static void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) {
        fprintf(stderr, "fcntl F_GETFL failed: %s\n", strerror(errno));
        return;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        fprintf(stderr, "fcntl F_SETFL failed: %s\n", strerror(errno));
    }
}

static void cleanup(void) {
    if (client_fd != -1) {
        if (server_connected) {
            char exit_cmd[] = "EXIT\n";
            send(client_fd, exit_cmd, strlen(exit_cmd), MSG_NOSIGNAL);
        }
        close(client_fd);
        client_fd = -1;
    }
    server_connected = 0;
}

int main(void) {
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGHUP, signal_handler);

    client_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (client_fd == -1) {
        fprintf(stderr, "Failed to create socket: %s\n", strerror(errno));
        return 1;
    }

    struct sockaddr_un addr = { 
        .sun_family = AF_UNIX 
    };
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if (connect(client_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        fprintf(stderr, "Failed to connect to server: %s\n", strerror(errno));
        close(client_fd);
        return 1;
    }

    set_nonblocking(client_fd);

    char input_buffer[BUFFER_SIZE];
    char server_buffer[BUFFER_SIZE];
    int server_buffer_pos = 0;

    printf("Connected to server. Enter commands (RUN, INPUT, EXIT):\n");

    while (!received_signal && server_connected) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(client_fd, &read_fds);
        if (server_connected) {
            FD_SET(STDIN_FILENO, &read_fds);
        }

        int ready = select(client_fd + 1, &read_fds, NULL, NULL, NULL);
        if (ready == -1 && errno != EINTR) {
            fprintf(stderr, "select error: %s\n", strerror(errno));
            cleanup();
            return 1;
        }

        if (FD_ISSET(client_fd, &read_fds)) {
            int bytes_read = read(client_fd, server_buffer + server_buffer_pos, BUFFER_SIZE - server_buffer_pos - 1);
            if (bytes_read > 0) {
                server_buffer_pos += bytes_read;
                server_buffer[server_buffer_pos] = '\0';

                char *newline;
                while ((newline = strchr(server_buffer, '\n'))) {
                    *newline = '\0';
                    char *response = server_buffer;

                    if (strncmp(response, "OUTPUT ", 7) == 0) {
                        printf("Server stdout: %s\n", response + 7);
                    } else if (strncmp(response, "ERROR ", 6) == 0) {
                        printf("Server stderr: %s\n", response + 6);
                    } else if (strncmp(response, "RETURN ", 7) == 0) {
                        printf("Server return: %s\n", response + 7);
                    } else if (strncmp(response, "ABORT ", 6) == 0) {
                        printf("Server aborted: %s\n", response + 6);
                        server_connected = 0;
                        cleanup();
                    } else {
                        printf("Invalid server response: %s\n", response);
                        server_connected = 0;
                        cleanup();
                    }

                    int remaining = server_buffer_pos - (newline - server_buffer + 1);
                    memmove(server_buffer, newline + 1, remaining);
                    server_buffer_pos = remaining;
                    server_buffer[remaining] = '\0';
                }
            } else if (bytes_read == 0) {
                printf("Server disconnected\n");
                server_connected = 0;
                cleanup();
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                fprintf(stderr, "Error reading from server: %s\n", strerror(errno));
                server_connected = 0;
                cleanup();
                break;
            }
        }

        if (server_connected && FD_ISSET(STDIN_FILENO, &read_fds)) {
            if (fgets(input_buffer, BUFFER_SIZE, stdin) != NULL) {
                if (strncmp(input_buffer, "RUN ", 4) == 0 ||
                    strncmp(input_buffer, "INPUT ", 6) == 0 ||
                    strcmp(input_buffer, "EXIT\n") == 0) {
                    if (send(client_fd, input_buffer, strlen(input_buffer), MSG_NOSIGNAL) == -1) {
                        fprintf(stderr, "Failed to send command: %s\n", strerror(errno));
                        server_connected = 0;
                        cleanup();
                        break;
                    }
                } else {
                    printf("Invalid command. Use RUN, INPUT, or EXIT.\n");
                }
            } else {
                server_connected = 0;
                cleanup();
                break;
            }
        }
    }

    if (received_signal) {
        printf("Received signal %d, exiting\n", received_signal);
    }
    
    cleanup();
    return server_connected ? 0 : 1;
}