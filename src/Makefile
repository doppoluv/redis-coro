# Флаги
CFLAGS += -Wall -Wpedantic -fPIC
CPPFLAGS += -I./include
LDFLAGS += -ldl -L../install -lconfig -llogger \
           -Wl,-rpath=\$$ORIGIN:\$$ORIGIN/plugins \
           -Wl,--export-dynamic

all: ../install/proxy ../install/liblogger.so ../install/libconfig.a

# Директории
../install:
	mkdir -p ../install

# Основная программа
../install/proxy: master.o ../install/libconfig.a ../install/liblogger.so | ../install
	gcc $< $(LDFLAGS) -o $@

master.o: master.c include/master.h include/logger.h include/config.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Логгер
../install/liblogger.so: logger.o | ../install
	gcc -shared -o $@ $<

logger.o: logger.c include/logger.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Конфиг
../install/libconfig.a: config.o | ../install
	ar rcs $@ $<

config.o: config.c include/config.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Очистка
clean:
	rm -rf *.o ../install/proxy ../install/liblogger.so ../install/libconfig.a
