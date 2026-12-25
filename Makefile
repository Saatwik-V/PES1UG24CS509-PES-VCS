# minigit Makefile
#
#   make            build build/minigit
#   make test       unit tests + integration tests (no sanitizers)
#   make test-asan  everything under AddressSanitizer + UndefinedBehaviorSanitizer
#   make install    copy the binary to $(PREFIX)/bin   (default PREFIX=/usr/local)
#   make clean      remove build output
CC      ?= cc
BUILD   ?= build
PREFIX  ?= /usr/local
CFLAGS  ?= -O2 -g
# -Werror keeps the code warning-free; build with `make WERROR=` if a newer
# compiler you are experimenting with emits new warnings.
WERROR  ?= -Werror
WARN    := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes $(WERROR)
INC     := -Isrc

# Library = every src/*.c except the command layer (cmd*.c) and main.c; the unit
# tests link the library only.
ALL_SRCS = $(notdir $(wildcard src/*.c))
CMD_SRCS = $(filter cmd%.c main.c, $(ALL_SRCS))
LIB_SRCS = $(filter-out $(CMD_SRCS), $(ALL_SRCS))
LIB_OBJS = $(LIB_SRCS:%.c=$(BUILD)/%.o)
CMD_OBJS = $(CMD_SRCS:%.c=$(BUILD)/%.o)
TEST_SRCS = $(notdir $(wildcard tests/test_*.c))
TEST_BINS = $(TEST_SRCS:%.c=$(BUILD)/%)

.PHONY: all clean test test-unit test-integration test-python test-asan install demo
all: $(BUILD)/minigit

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c $(wildcard src/*.h) | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) $(INC) -c $< -o $@

$(BUILD)/minigit: $(LIB_OBJS) $(CMD_OBJS)
	$(CC) $(CFLAGS) -o $@ $^

# unit tests link the library objects directly (no main.o / commands.o)
$(BUILD)/test_%: tests/test_%.c tests/testlib.h $(LIB_OBJS)
	$(CC) $(CFLAGS) $(WARN) $(INC) -o $@ $< $(LIB_OBJS)

test: test-unit test-integration test-python

test-unit: $(TEST_BINS)
	@for t in $(TEST_BINS); do $$t || exit 1; done
	@echo "unit tests: all binaries passed"

test-integration: $(BUILD)/minigit
	@for t in $(wildcard tests/it_*.sh); do echo "== $$t"; MINIGIT=$(CURDIR)/$(BUILD)/minigit bash $$t || exit 1; done

test-python: $(BUILD)/minigit
	@for t in $(wildcard tests/py_*.py); do echo "== $$t"; MINIGIT=$(CURDIR)/$(BUILD)/minigit python3 $$t || exit 1; done

# Whole suite again, built with sanitizers into a separate directory.
test-asan:
	$(MAKE) BUILD=build-asan CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" test

install: $(BUILD)/minigit
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(BUILD)/minigit $(DESTDIR)$(PREFIX)/bin/minigit

demo: $(BUILD)/minigit
	@MINIGIT=$(CURDIR)/$(BUILD)/minigit bash scripts/demo.sh

clean:
	rm -rf build build-asan
