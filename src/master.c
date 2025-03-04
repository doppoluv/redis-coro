#include "master.h"
#include "logger.h"
#include "config.h"

Hook executor_start_hook = NULL;

int main() {
    if (init_logger(NULL, -1) == 1) {
        fprintf(stderr, "Failed to initialize the logger\n");
        fini_logger();
        return 1;
    }

    if (create_config_table() == 1) {
        fprintf(stderr, "Failed to initialize the config\n");
        destroy_config_table();
        return 1;
    }

    void *greetingHandle = dlopen("greeting.so", RTLD_LAZY);
    if (!greetingHandle) {
        fprintf(stderr, "Library couldn't be opened.\n\
                        \tLibrary's path is %s\n\
                        \tdlopen: %s\n\
                        \tcheck plugins folder or rename library\n", "greeting.so", dlerror());
        return 1;
    }

    union FuncConverter convert;
    
    convert.obj = dlsym(greetingHandle, "init");
    void_func_t init = convert.func;
    if (!init) {
        fprintf(stderr, "Library couldn't execute %s.\n\
                        \tLibrary's name is %s. Dlsym message: %s\n\
                        \tcheck plugins folder or rename library\n", "init", "greeting", dlerror());
        dlclose(greetingHandle);
        return 1;
    }

    convert.obj = dlsym(greetingHandle, "fini");
    void_func_t fini = convert.func;
    if (!fini) {
        fprintf(stderr, "Library couldn't execute %s.\n\
                        \tLibrary's name is %s. Dlsym message: %s\n\
                        \tcheck plugins folder or rename library\n", "fini", "greeting", dlerror());
        dlclose(greetingHandle);
        return 1;
    }

    convert.obj = dlsym(greetingHandle, "name");
    name_func_t name = convert.name_func;
    if (!name) {
        fprintf(stderr, "Library couldn't execute %s.\n\
                        \tLibrary's name is %s. Dlsym message: %s\n\
                        \tcheck plugins folder or rename library\n", "name", "greeting", dlerror());
        dlclose(greetingHandle);
        return 1;
    }

    printf("Загружаем плагин: %s\n", name());
    init();

    executor_start_hook();
    
    printf("Выгружаем плагин...\n");
    fini();

    if (destroy_config_table() == 1) {
        fprintf(stderr, "Couldn't shut down config\n");
        dlclose(greetingHandle);
        return 1;
    }

    if (fini_logger() == 1) {
        fprintf(stderr, "Couldn't shut down logger\n");
        dlclose(greetingHandle);
        return 1;
    }

    dlclose(greetingHandle);
    return 0;
}