# Флаги
CFLAGS += -Wall -Wpedantic -fPIC
CPPFLAGS += -I../../src/include
LDFLAGS += -L../../install -llogger -lconfig -lmy_popen \
           -Wl,-rpath=\$$ORIGIN/..

all: ../../install/plugins/task_manager.so

# Директории
../../install/plugins:
	mkdir -p ../../install/plugins

# Плагин
../../install/plugins/task_manager.so: task_manager.o ../../install/liblogger.so ../../install/libconfig.a ../../install/libmy_popen.a | ../../install/plugins
	gcc -shared -o $@ $< $(LDFLAGS)

task_manager.o: task_manager.c ../../src/include/master.h ../../src/include/logger.h ../../src/include/config.h ../../src/include/my_popen.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Очистка
clean:
	rm -rf *.o ../../install/plugins/task_manager.so
