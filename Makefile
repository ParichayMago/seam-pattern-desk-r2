CC ?= cc
CFLAGS ?= -O2 -g
WARN = -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -Wpedantic
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)

BUILD = build
MODEL = src/pattern.c src/json.c
HEADERS = src/pattern.h src/json.h src/store.h Makefile

all: $(BUILD)/seam-desk

$(BUILD)/seam-desk: src/main.c src/store.c $(MODEL) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(WARN) $(CFLAGS) $(GTK_CFLAGS) -o $@ src/main.c src/store.c $(MODEL) $(GTK_LIBS) -lm

$(BUILD)/test_pattern: tests/test_pattern.c $(MODEL) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CC) $(WARN) $(CFLAGS) -Isrc -o $@ tests/test_pattern.c $(MODEL) -lm

$(BUILD)/grab: tests/grab.c Makefile
	@mkdir -p $(BUILD)
	$(CC) $(WARN) $(CFLAGS) $(GTK_CFLAGS) -o $@ tests/grab.c $(GTK_LIBS)

run: $(BUILD)/seam-desk
	$(BUILD)/seam-desk

# Model checks; no display needed.
test: $(BUILD)/test_pattern
	$(BUILD)/test_pattern

# Drives the real window under Xvfb with xdotool.
gui-test: $(BUILD)/seam-desk $(BUILD)/grab
	python3 tests/gui_test.py

check: test gui-test

clean:
	rm -rf $(BUILD)

.PHONY: all run test gui-test check clean
