# minigit Makefile
#
#   make            build build/minigit
#   make test       run all tests
#   make clean      remove build output
CC      ?= cc
BUILD   ?= build
CFLAGS  ?= -O2 -g
WARN    := -std=c11 -Wall -Wextra -Wpedantic -Werror
LDLIBS  :=

SRCS = object.c tree.c index.c commit.c main.c
OBJS = $(SRCS:%.c=$(BUILD)/%.o)

.PHONY: all clean test test-unit test-integration
all: $(BUILD)/minigit

$(BUILD)/minigit: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/%.o: %.c minigit.h | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_objects: test_objects.c object.c minigit.h | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) -o $@ test_objects.c object.c $(LDLIBS)

$(BUILD)/test_tree: test_tree.c object.c tree.c minigit.h | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) -o $@ test_tree.c object.c tree.c $(LDLIBS)

test: test-unit test-integration

test-unit: $(BUILD)/test_objects $(BUILD)/test_tree
	cd $(BUILD) && ./test_objects && ./test_tree

test-integration: $(BUILD)/minigit
	MINIGIT=$(CURDIR)/$(BUILD)/minigit bash test_sequence.sh

clean:
	rm -rf $(BUILD)
