# Флаги
CFLAGS += -Wall -Wpedantic -fPIC
CPPFLAGS += -I../../src/include
LDFLAGS += -L../../install -llogger \
		   -Wl,-rpath=\$$ORIGIN/..

all: ../../install/plugins/greeting.so

# Директории
../../install/plugins:
	mkdir -p ../../install/plugins

# Плагин
../../install/plugins/greeting.so: greeting.o ../../install/liblogger.so | ../../install/plugins
	gcc -shared -o $@ $< $(LDFLAGS)

greeting.o: greeting.c ../../src/include/master.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Очистка
clean:
	rm -rf *.o ../../install/plugins/greeting.so
