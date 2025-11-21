.PHONY: all clean switch-to-default switch-to-syscall switch-to-asm

all:
	$(MAKE) -C src
	$(MAKE) -C plugins

clean:
	$(MAKE) -C src clean
	$(MAKE) -C plugins clean
	rm -rf install

switch-to-default:
	rm src/my_time*.o
	$(MAKE) -C src switch-to-default

switch-to-syscall:
	rm src/my_time*.o
	$(MAKE) -C src switch-to-syscall

switch-to-asm:
	rm src/my_time*.o
	$(MAKE) -C src switch-to-asm