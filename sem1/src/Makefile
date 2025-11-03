# Флаги
CFLAGS += -Wall -Wpedantic -fPIC
CPPFLAGS += -I./include
LDFLAGS += -ldl -L../install -llogger -lconfig -lmy_time \
           -Wl,-rpath=\$$ORIGIN:\$$ORIGIN/plugins \
           -Wl,--export-dynamic 

# Цели
all: ../install/proxy ../install/debug_proxy ../install/liblogger.so ../install/libconfig.a \
	 ../install/libmy_time.so ../install/libmy_popen.a ../install/client

# Директории
../install:
	mkdir -p ../install

# Основная программа
../install/proxy: master.o ../install/liblogger.so ../install/libconfig.a ../install/libmy_time.so | ../install
	gcc $< $(LDFLAGS) -o $@ 

../install/debug_proxy: master.o ../install/liblogger.so ../install/libconfig.a ../install/libmy_time.so | ../install
	gcc $< $(LDFLAGS) -o $@ 

master.o: master.c include/master.h include/logger.h include/config.h include/my_time.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Логгер
../install/liblogger.so: logger.o ../install/libmy_time.so | ../install
	gcc -shared -o $@ $< -L../install -lmy_time -Wl,-rpath,'$$ORIGIN'

logger.o: logger.c include/logger.h include/my_time.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Конфиг
../install/libconfig.a: config.o ../install/liblogger.so | ../install
	ar rcs $@ $< 

config.o: config.c include/config.h include/logger.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Время: три версии
../install/libmy_time_default.so: my_time.o | ../install
	gcc -shared -o $@ $<

../install/libmy_time_syscall.so: my_time_syscall.o | ../install
	gcc -shared -o $@ $<

../install/libmy_time_asm.so: my_time_asm.o | ../install
	gcc -shared -o $@ $<

my_time.o: my_time.c include/my_time.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

my_time_syscall.o: my_time_syscall.c include/my_time.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

my_time_asm.o: my_time_asm.c include/my_time.h
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Создание libmy_time.so
../install/libmy_time.so: ../install/libmy_time_default.so | ../install
	ln -sf libmy_time_default.so $@

# my_popen
../install/libmy_popen.a: my_popen.o | ../install 
	ar rcs $@ $<

my_popen.o: my_popen.c include/my_popen.h 
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Клиент
../install/client: client.o | ../install 
	gcc $< -o $@

client.o: client.c 
	gcc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Переключение версий библиотеки
switch-to-default: ../install/libmy_time_default.so
	ln -sf libmy_time_default.so ../install/libmy_time.so

switch-to-syscall: ../install/libmy_time_syscall.so
	ln -sf libmy_time_syscall.so ../install/libmy_time.so

switch-to-asm: ../install/libmy_time_asm.so
	ln -sf libmy_time_asm.so ../install/libmy_time.so

# Очистка
clean:
	rm -rf *.o ../install/proxy ../install/debug_proxy ../install/liblogger.so \
			   ../install/libconfig.a ../install/libmy_time*.so ../install/libmy_popen.a \
			   ../install/client
