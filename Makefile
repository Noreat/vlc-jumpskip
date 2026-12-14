CC       ?= cc
PKG_CONFIG ?= pkg-config

CFLAGS   ?= -O2 -g
CFLAGS   += -std=c99 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
CPPFLAGS += -DJSMN_STATIC -Iinclude -Isrc -Ithird_party -D_GNU_SOURCE

CURL_CFLAGS := $(shell $(PKG_CONFIG) --cflags libcurl 2>/dev/null)
CURL_LIBS   := $(shell $(PKG_CONFIG) --libs libcurl 2>/dev/null || echo -lcurl)

LIB_SRC := src/util.c src/config.c src/media.c src/segment.c src/cache.c src/providers.c
LIB_OBJ := $(patsubst src/%.c,build/%.o,$(LIB_SRC))

CLI_OBJ := build/cli_main.o
DAEMON_OBJ := build/daemon_main.o

TEST_SRC := $(wildcard tests/test_*.c)
TEST_BIN := $(patsubst tests/%.c,build/tests/%,$(TEST_SRC))

.PHONY: all clean test cli daemon integration

all: jumpskipctl

cli: jumpskipctl

daemon: jumpskipd

jumpskipctl: $(LIB_OBJ) $(CLI_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(CURL_LIBS)

jumpskipd: $(LIB_OBJ) $(DAEMON_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(CURL_LIBS)

build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CURL_CFLAGS) -c -o $@ $<

build/cli_main.o: src/cli/main.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CURL_CFLAGS) -c -o $@ $<

build/daemon_main.o: src/daemon/main.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CURL_CFLAGS) -c -o $@ $<

build/tests/%: tests/%.c $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CURL_CFLAGS) -o $@ $< $(LIB_OBJ) $(CURL_LIBS)

test: $(TEST_BIN)
	@set -e; for test in $(TEST_BIN); do echo "== $$test"; $$test; done

integration: jumpskipctl jumpskipd
	sh tests/integration.sh

clean:
	rm -rf build jumpskipctl jumpskipd
