# ATEX — ATLAS Explorer
# Portable build: `make` builds the headless CLI with no desktop dependencies.
# `make test` runs the core and filesystem tests. `make san` builds with
# ASan/UBSan. `make PORTABLE=1` disables native CPU tuning.

CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

VERSION := 0.1.0

WARN := -Wall -Wextra -Wshadow -Wformat=2 -Wstrict-prototypes -Wmissing-prototypes \
        -Wpointer-arith -Wcast-qual -Wwrite-strings -Wundef
BASEFLAGS := -std=c99 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -O2 -g
# POSIX threads are used only for short-lived parallel metadata reads on big
# directories; the build still has a sequential fallback at runtime.
THREADFLAGS ?= -pthread
# Primary setup may use native tuning; portable build: `make PORTABLE=1`.
ifndef PORTABLE
  ifeq ($(shell uname -m 2>/dev/null),x86_64)
    NATIVE ?= -march=native
  endif
endif
CFLAGS ?=
ALL_CFLAGS := $(BASEFLAGS) $(if $(NATIVE),$(NATIVE)) $(WARN) $(THREADFLAGS) $(CFLAGS) -DATX_VERSION=\"$(VERSION)\" -Isrc
LDFLAGS ?=
LDLIBS ?=

SRC_CORE := \
	src/core/error.c \
	src/core/paths.c \
	src/core/config.c \
	src/core/caps.c \
	src/core/json.c

SRC_FS := \
	src/fs/entry.c \
	src/fs/scan.c

SRC_MODEL := \
	src/model/places.c \
	src/model/nav.c

SRC_OPS := \
	src/ops/util.c \
	src/ops/trash.c \
	src/ops/ops.c

SRC_WATCH := src/watch/watch.c

SRC_QUERY := src/query/query.c

SRC_STATUS := src/status/status.c

SRC_CLI := src/cli/main.c
OBJ_CORE := $(SRC_CORE:.c=.o)
OBJ_FS := $(SRC_FS:.c=.o)
OBJ_MODEL := $(SRC_MODEL:.c=.o)
OBJ_OPS := $(SRC_OPS:.c=.o)
OBJ_WATCH := $(SRC_WATCH:.c=.o)
OBJ_QUERY := $(SRC_QUERY:.c=.o)
OBJ_STATUS := $(SRC_STATUS:.c=.o)
OBJ_CLI := $(SRC_CLI:.c=.o)
OBJ_TESTS := tests/test_main.o tests/test_fs.o tests/test_model.o tests/test_ops.o tests/test_watch.o tests/test_query.o tests/test_status.o tests/test_m7.o tests/test_fallback.o tests/bench_scan.o tests/bench_copy.o
OBJ_FALLBACK := tests/ops_fallback.o tests/util_fallback.o
DEPS := $(OBJ_CORE:.o=.d) $(OBJ_FS:.o=.d) $(OBJ_MODEL:.o=.d) $(OBJ_OPS:.o=.d) $(OBJ_WATCH:.o=.d) $(OBJ_QUERY:.o=.d) $(OBJ_STATUS:.o=.d) $(OBJ_CLI:.o=.d) $(OBJ_TESTS:.o=.d) $(OBJ_FALLBACK:.o=.d)
HEADERS := $(wildcard src/core/*.h src/fs/*.h src/model/*.h src/ops/*.h src/watch/*.h src/query/*.h src/status/*.h)

.PHONY: all clean test bench san install uninstall headers minimal

all: atex

atex: $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI) $(LDLIBS)

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -MP -c -o $@ $<

tests/run_tests: $(OBJ_CORE) tests/test_main.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) tests/test_main.o $(LDLIBS)

tests/run_fs_tests: $(OBJ_CORE) $(OBJ_FS) tests/test_fs.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) tests/test_fs.o $(LDLIBS)

tests/run_model_tests: $(OBJ_CORE) $(OBJ_MODEL) tests/test_model.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_MODEL) tests/test_model.o $(LDLIBS)

tests/run_ops_tests: $(OBJ_CORE) $(OBJ_OPS) tests/test_ops.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_OPS) tests/test_ops.o $(LDLIBS)

tests/run_watch_tests: $(OBJ_CORE) $(OBJ_WATCH) tests/test_watch.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_WATCH) tests/test_watch.o $(LDLIBS)

tests/run_query_tests: $(OBJ_CORE) $(OBJ_FS) $(OBJ_QUERY) tests/test_query.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_QUERY) tests/test_query.o $(LDLIBS)

tests/run_status_tests: $(OBJ_CORE) $(OBJ_QUERY) $(OBJ_STATUS) tests/test_status.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_QUERY) $(OBJ_STATUS) tests/test_status.o $(LDLIBS)

tests/run_m7_tests: $(OBJ_CORE) $(OBJ_FS) $(OBJ_OPS) $(OBJ_QUERY) tests/test_m7.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_OPS) $(OBJ_QUERY) tests/test_m7.o $(LDLIBS)

# Fallback-path build: same sources with acceleration paths compiled out.
tests/ops_fallback.o: src/ops/ops.c
	$(CC) $(ALL_CFLAGS) -DATX_FORCE_COPY_FALLBACK -DATX_FORCE_RENAME_FALLBACK -MMD -MP -c -o $@ $<

tests/util_fallback.o: src/ops/util.c
	$(CC) $(ALL_CFLAGS) -DATX_FORCE_RENAME_FALLBACK -MMD -MP -c -o $@ $<

tests/run_fallback_tests: $(OBJ_CORE) $(OBJ_FALLBACK) src/ops/trash.o tests/test_fallback.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FALLBACK) src/ops/trash.o tests/test_fallback.o $(LDLIBS)

tests/bench_scan: $(OBJ_CORE) $(OBJ_FS) tests/bench_scan.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) tests/bench_scan.o $(LDLIBS)

tests/bench_copy: $(OBJ_CORE) $(OBJ_OPS) tests/bench_copy.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_OPS) tests/bench_copy.o $(LDLIBS)

test: tests/run_tests tests/run_fs_tests tests/run_model_tests tests/run_ops_tests tests/run_watch_tests tests/run_query_tests tests/run_status_tests tests/run_m7_tests tests/run_fallback_tests
	./tests/run_tests
	./tests/run_fs_tests
	./tests/run_model_tests
	./tests/run_ops_tests
	./tests/run_watch_tests
	./tests/run_query_tests
	./tests/run_status_tests
	./tests/run_m7_tests
	./tests/run_fallback_tests

bench: tests/bench_scan tests/bench_copy
	./tests/bench_scan 10000
	./tests/bench_copy 2000

bench-fallback: tests/bench_copy tests/bench_copy $(OBJ_FALLBACK) src/ops/trash.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o tests/bench_copy_fallback $(OBJ_CORE) $(OBJ_FALLBACK) src/ops/trash.o tests/bench_copy.o $(LDLIBS)
	./tests/bench_copy_fallback 2000

headers:
	@set -e; for h in $(HEADERS); do \
	  hdr=$${h#src/}; \
	  printf '#include "%s"\n' "$$hdr" | $(CC) $(ALL_CFLAGS) -x c -fsyntax-only -; \
	done
	@echo "public headers compile standalone"

minimal: atex
	@if command -v ldd >/dev/null 2>&1; then \
	  if ldd ./atex | grep -Eiq 'gtk|gdk|dbus|gvfs|tracker'; then \
	    echo "error: atex links a forbidden desktop library"; exit 1; \
	  fi; \
	fi
	@echo "minimal headless build OK (no GTK/D-Bus/GVfs deps)"

san: clean
	$(MAKE) CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -O1" \
		LDFLAGS="-fsanitize=address,undefined" test atex

install: atex
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 0755 atex "$(DESTDIR)$(BINDIR)/atex"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/atex"

clean:
	rm -f atex tests/run_tests tests/run_fs_tests tests/run_model_tests tests/run_ops_tests tests/run_watch_tests tests/run_query_tests tests/run_status_tests tests/run_m7_tests tests/run_fallback_tests tests/bench_scan tests/bench_copy tests/bench_copy_fallback $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI) $(OBJ_TESTS) $(OBJ_FALLBACK) $(DEPS)

-include $(DEPS)
