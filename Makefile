.PHONY: all clean

all:
	$(MAKE) -C src
	$(MAKE) -C plugins

clean:
	$(MAKE) -C src clean
	$(MAKE) -C plugins clean
	rm -rf install