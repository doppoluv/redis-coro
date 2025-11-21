CFLAGS = -Wall -Wextra -O2 -g -D_XOPEN_SOURCE=600
LDFLAGS = -pthread

SRCS = $(wildcard src/*.c)
OBJS = $(patsubst src/%.c, target/%.o, $(SRCS))
TEST_SRCS = $(wildcard tests/test_*.c)
TEST_BINS = $(patsubst tests/%.c, target/%, $(TEST_SRCS))

all: target/librecoro.a tests

target/librecoro.a: $(OBJS)
	ar rcs $@ $^

target/%.o: src/%.c | target
	gcc $(CFLAGS) -Iinclude -c $< -o $@

target/%.o: tests/%.c | target
	gcc $(CFLAGS) -Iinclude -c $< -o $@

target/%: target/%.o target/librecoro.a | target
	gcc $(LDFLAGS) $< target/librecoro.a -o $@

tests: $(TEST_BINS)

target:
	mkdir -p $@


run-tests: tests
	@for t in $(TEST_BINS); do \
		echo "Running $$t..."; \
		./$$t || exit 1; \
	done

valgrind: tests
	@for t in $(TEST_BINS); do \
		echo "Valgrind: $$t"; \
		valgrind -s --leak-check=full --show-leak-kinds=all ./$$t; \
	done


clean:
	rm -rf target

.PHONY: all tests run-tests asan clean