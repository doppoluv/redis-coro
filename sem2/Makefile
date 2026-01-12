CFLAGS = -Wall -Wextra -pthread -g -O2 -Isrc/include -Icoroutine/include -D_GNU_SOURCE
LDFLAGS = -pthread

TARGET_DIR = target

SRCS = master.c server.c kvstore.c resp.c stats.c config.c logger.c eviction.c
OBJS = $(SRCS:%.c=$(TARGET_DIR)/%.o)

CORO_DIR = coroutine/target
CORO_LIB = $(CORO_DIR)/librecoro.a

.PHONY: all clean coro

all: $(TARGET_DIR) coro repa repactl

$(TARGET_DIR):
	mkdir -p $(TARGET_DIR)

coro:
	$(MAKE) -C coroutine

repa: $(OBJS) $(CORO_LIB)
	gcc $(LDFLAGS) -o $@ $^

$(TARGET_DIR)/%.o: src/%.c
	gcc $(CFLAGS) -c $< -o $@

repactl:
	gcc $(CFLAGS) -o repactl src/repactl.c -lreadline

clean:
	rm -rf src/*.o $(TARGET_DIR) repa *.log repa.log repactl repactl_history
	$(MAKE) -C coroutine clean