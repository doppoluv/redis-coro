#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <termios.h>
#include <readline/readline.h>
#include <readline/history.h>
#include <ctype.h>

#define BUFFER_SIZE 4096
#define MAX_HISTORY_LENGHT 100

typedef struct {
    char* addr;
    int port;
    char* user;
    char* password;
    int sockfd;
} ClientConfig;

static void disable_echo(struct termios* old_term) {
    struct termios new_term;
    tcgetattr(STDIN_FILENO, old_term);
    new_term = *old_term;
    new_term.c_lflag &= ~ECHO;
    tcsetattr(STDIN_FILENO, TCSANOW, &new_term);
}

static void enable_echo(struct termios* old_term) {
    tcsetattr(STDIN_FILENO, TCSANOW, old_term);
}

static char* read_password(const char* prompt) {
    struct termios term;
    
    printf("%s", prompt);
    fflush(stdout);
    // Отключаем echo для безопасного ввода пароля
    disable_echo(&term);
    
    char* password = malloc(256);
    if (fgets(password, 256, stdin) == NULL) {
        enable_echo(&term);
        free(password);
        return NULL;
    }
    
    enable_echo(&term);
    printf("\n");
    
    size_t len = strlen(password);
    if (len > 0 && password[len-1] == '\n') {
        password[len-1] = '\0';
    }
    
    return password;
}

// Отправка RESP2 команды
static int send_resp_command(int sockfd, int argc, char** argv) {
    char buffer[BUFFER_SIZE];
    int pos = 0;
    
    // *<count>\r\n
    pos += snprintf(buffer + pos, BUFFER_SIZE - pos, "*%d\r\n", argc);
    
    for (int i = 0; i < argc; i++) {
        // $<len>\r\n<data>\r\n
        int len = strlen(argv[i]);
        pos += snprintf(buffer + pos, BUFFER_SIZE - pos, "$%d\r\n%s\r\n", len, argv[i]);
    }
    
    ssize_t sent = 0;
    while (sent < pos) {
        ssize_t n = write(sockfd, buffer + sent, pos - sent);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("write");
            return -1;
        }

        sent += n;
    }
    
    return 0;
}

// Чтение RESP2 ответа
static char* read_resp_response(int sockfd) {
    static char buffer[BUFFER_SIZE * 4];
    ssize_t total = 0;
    
    // Читаем пока не получим полный ответ
    while (total < (int)sizeof(buffer) - 1) {
        ssize_t n = read(sockfd, buffer + total, sizeof(buffer) - total - 1);
        
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("read");
            return NULL;
        }
        
        if (n == 0) {
            // Соединение закрыто
            return NULL;
        }
        
        total += n;
        buffer[total] = '\0';
        
        // Проверка, есть ли \r\n в конце
        if (total >= 2 && buffer[total-2] == '\r' && buffer[total-1] == '\n') {
            break;
        }
    }
    
    return buffer;
}

// Парсинг и отображение RESP2 ответа
static void display_resp_response(const char* response) {
    if (!response || strlen(response) == 0) {
        printf("(empty response)\n");
        return;
    }
    
    char type = response[0];
    
    switch (type) {
        case '+': {
            // +OK\r\n
            printf("%s", response + 1);
            break;
        }
        
        case '-': {
            // -ERR message\r\n
            printf("\033[31m");
            printf("%s", response + 1);
            printf("\033[0m");
            break;
        }
        
        case ':': {
            // :123\r\n
            printf("(integer) %s", response + 1);
            break;
        }
        
        case '$': {
            // $len\r\ndata\r\n или $-1\r\n (NULL)
            int len = atoi(response + 1);
            
            if (len == -1) {
                printf("(nil)\n");
            } else {
                const char* data_start = strstr(response, "\r\n");
                if (data_start) {
                    data_start += 2;
                    printf("\"%.*s\"\n", len, data_start);
                }
            }

            break;
        }
        
        case '*': {
            // *count\r\n...
            int count = atoi(response + 1);
            
            if (count == -1) {
                printf("(nil)\n");
                break;
            }
            
            // Находим элементы массива
            const char* ptr = strstr(response, "\r\n");
            if (!ptr) {
                break;
            }
            ptr += 2;
            
            for (int i = 0; i < count; i++) {
                printf("%2d) ", i + 1);
                
                if (*ptr == '$') {
                    int elem_len = atoi(ptr + 1);
                    ptr = strstr(ptr, "\r\n");
                    if (!ptr) break;
                    ptr += 2;
                    
                    if (elem_len == -1) {
                        printf("(nil)\n");
                    } else {
                        printf("\"%.*s\"\n", elem_len, ptr);
                        ptr += elem_len + 2;
                    }
                } else {
                    printf("(unknown type: %c)\n", *ptr);
                    break;
                }
            }

            break;
        }
        
        default:
            printf("Unknown response type: %c, response: %s\n", type, response);
            break;
    }
}

// Подключение к серверу
static int connect_to_server(const char* addr, int port) {
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        perror("socket");
        return -1;
    }
    
    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    
    if (inet_pton(AF_INET, addr, &server_addr.sin_addr) <= 0) {
        perror("inet_pton");
        close(sockfd);
        return -1;
    }
    
    if (connect(sockfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("connect");
        close(sockfd);
        return -1;
    }
    
    return sockfd;
}

// Аутентификация
static int authenticate(ClientConfig* config) {
    // Отправляем AUTH команду
    char* auth_args[] = {"AUTH", config->user, config->password};
    if (send_resp_command(config->sockfd, 3, auth_args) < 0) {
        return -1;
    }
    
    char* response = read_resp_response(config->sockfd);
    if (!response) {
        fprintf(stderr, "Failed to read AUTH response\n");
        return -1;
    }
    
    if (response[0] == '+') {
        printf("Authenticated successfully as %s\n", config->user);
        return 0;
    } else {
        fprintf(stderr, "Authentication failed: %s", response + 1);
        return -1;
    }
}

// Парсим строку команды на отдельные аргументы с поддержкой кавычек
static int parse_command(const char* line, char*** argv) {
    if (!line || strlen(line) == 0) {
        return 0;
    }
    
    int argc = 0;
    int in_quotes = 0;  // внутри кавычек
    int in_word = 0;    // внутри слова
    // Подсчет количества аргументов
    for (const char* p = line; *p; p++) {
        if (*p == '"') {
            in_quotes = !in_quotes;
            if (!in_word) {
                argc++;
                in_word = 1;
            }
        } else if (isspace(*p) && !in_quotes) {
            in_word = 0;
        } else if (!in_word) {
            argc++;
            in_word = 1;
        }
    }
    
    if (argc == 0) {
        return 0;
    }
    
    *argv = malloc((argc + 1) * sizeof(char*));
    
    int arg_idx = 0;
    const char* start = line;
    in_quotes = 0;
    in_word = 0;
    
    // Извлечение аргументов
    for (const char* p = line; *p || in_word; p++) {
        if (*p == '"') {
            in_quotes = !in_quotes;
            if (!in_word) {
                in_word = 1;
                start = p + 1;
            }
        } else if ((*p == '\0' || (isspace(*p) && !in_quotes)) && in_word) {
            // Конец слова
            int len = p - start;
            if (*(p-1) == '"') {
                len--;
            }

            (*argv)[arg_idx] = malloc(len + 1);
            strncpy((*argv)[arg_idx], start, len);
            (*argv)[arg_idx][len] = '\0';
            arg_idx++;
            
            in_word = 0;
            if (*p == '\0') {
                break;
            }
        } else if (!in_word && !isspace(*p)) {
            in_word = 1;
            start = p;
        }
    }
    
    (*argv)[argc] = NULL;
    return argc;
}

static void free_command(int argc, char** argv) {
    for (int i = 0; i < argc; i++) {
        free(argv[i]);
    }
    free(argv);
}


// Основной интерактивный цикл клиента
static void repl(ClientConfig* config) {
    char prompt[256];
    snprintf(prompt, sizeof(prompt), "%s:%d> ", config->addr, config->port);
    
    printf("\nRepa CLI - Type 'HELP' for commands, 'EXIT' to exit\n\n");
    
    // Загружаем историю команд
    const char* history_path = "./repactl_history";
    read_history(history_path);
    
    stifle_history(MAX_HISTORY_LENGHT);
    
    while (1) {
        char* line = readline(prompt);
        
        if (!line) {
            printf("\n");
            write_history(history_path);
            break;
        }
        
        // Пропускаем пустые строки
        if (strlen(line) == 0) {
            free(line);
            continue;
        }
        
        add_history(line);        
        
        char** argv = NULL;
        int argc = parse_command(line, &argv);
        
        if (argc == 0) {
            free(line);
            continue;
        }
        
        if (strcasecmp(argv[0], "EXIT") == 0) {
            write_history(history_path);
            free_command(argc, argv);
            free(line);
            break;
        }
        
        if (strcasecmp(argv[0], "HELP") == 0) {
            write_history(history_path);
            printf("Available commands:\n");
            printf("  PING                - Test connection\n");
            printf("  AUTH <user> <pass>  - Authenticate\n");
            printf("  GET <key>           - Get value\n");
            printf("  SET <key> <value>   - Set value\n");
            printf("  DEL <key> [key...]  - Delete keys\n");
            printf("  EXPIRE <key> <sec>  - Set TTL\n");
            printf("  TTL <key>           - Get TTL\n");
            printf("  STATS               - Server statistics\n");
            printf("  EXIT                - Exit repactl\n");
            free_command(argc, argv);
            free(line);
            continue;
        }
        
        // Отправляем команду на сервер
        if (send_resp_command(config->sockfd, argc, argv) < 0) {
            fprintf(stderr, "Failed to send command\n");
            free_command(argc, argv);
            free(line);
            break;
        }
        
        // Получаем и отображаем ответ
        char* response = read_resp_response(config->sockfd);
        if (!response) {
            fprintf(stderr, "Connection closed by server\n");
            free_command(argc, argv);
            free(line);
            break;
        } else {
            write_history(history_path);
        }
        
        display_resp_response(response);
        
        free_command(argc, argv);
        free(line);
    }
}

static void print_usage(const char* prog) {
    printf("Usage: %s [OPTIONS]\n\n", prog);
    printf("Options:\n");
    printf("  --addr <address>   Server address (default: 127.0.0.1)\n");
    printf("  --port <num>       Server port (default: 23209)\n");
    printf("  --user <name>      Username for authentication\n");
    printf("  --help             Show this help message\n");
}

int main(int argc, char** argv) {
    ClientConfig config = {
        .addr = "127.0.0.1",
        .port = 23209,
        .user = NULL,
        .password = NULL,
        .sockfd = -1
    };
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--addr") == 0 && i + 1 < argc) {
            config.addr = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            config.port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--user") == 0 && i + 1 < argc) {
            config.user = argv[++i];
        }
    }
    
    // Запрашиваем username если не указан
    if (!config.user) {
        printf("Username: ");
        fflush(stdout);
        
        char username[256];
        if (fgets(username, sizeof(username), stdin) == NULL) {
            fprintf(stderr, "Failed to read username\n");
            return 1;
        }
        
        size_t len = strlen(username);
        if (len > 0 && username[len-1] == '\n') {
            username[len-1] = '\0';
        }
        
        config.user = strdup(username);
    }
    
    config.password = read_password("Password: ");
    if (!config.password) {
        fprintf(stderr, "Failed to read password\n");
        return 1;
    }
    
    printf("\nConnecting to %s:%d\n", config.addr, config.port);
    config.sockfd = connect_to_server(config.addr, config.port);
    if (config.sockfd < 0) {
        fprintf(stderr, "Failed to connect to server\n");
        return 1;
    }
    printf("Connected successfully!\n\n");
    
    if (authenticate(&config) < 0) {
        close(config.sockfd);
        return 1;
    }
    
    repl(&config);
    
    close(config.sockfd);
    if (config.password) {
        memset(config.password, 0, strlen(config.password));  // Зануляем пароль
        free(config.password);
    }
    
    return 0;
}