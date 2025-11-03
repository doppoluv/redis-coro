#ifndef MY_POPEN_H
#define MY_POPEN_H

#include <sys/types.h>

int my_popen(const char* command, char* const argv[], char* const envp[], int pipes[3], int* child);

int my_pclose(int pid);
#endif //MY_POPEN_H