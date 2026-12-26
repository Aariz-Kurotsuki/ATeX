# ATEX — ATLAS Explorer
# Portable build: `make` builds the headless CLI with no desktop dependencies.
# `make test` runs the core and filesystem tests. `make san` builds with
# ASan/UBSan. `make PORTABLE=1` disables native CPU tuning.

CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
APPDIR ?= $(DATADIR)/applications
PORTALDIR ?= $(DATADIR)/xdg-desktop-portal/portals
DBUSSERVICEDIR ?= $(DATADIR)/dbus-1/services
ICONROOT ?= $(DATADIR)/icons/hicolor
ICONSIZES ?= 16 24 32 48 64 128 256 512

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
GTK_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0 2>/dev/null)
GTK_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0 2>/dev/null)
X11_LIBS := $(shell $(PKG_CONFIG) --libs x11 2>/dev/null || echo -lX11)
ZLIB_LIBS := $(shell $(PKG_CONFIG) --libs zlib 2>/dev/null || echo -lz)
# Optional embedded terminal (libvterm). When absent the UI still builds and
# hides the terminal panel.
VTERM_OK := $(shell $(PKG_CONFIG) --exists vterm 2>/dev/null && echo 1)
ifeq ($(VTERM_OK),1)
  VTERM_CFLAGS := $(shell $(PKG_CONFIG) --cflags vterm 2>/dev/null)
  VTERM_LIBS := $(shell $(PKG_CONFIG) --libs vterm 2>/dev/null)
  VTERM_DEFS := -DATX_HAVE_VTERM=1
else
  VTERM_CFLAGS :=
  VTERM_LIBS :=
  VTERM_DEFS := -DATX_HAVE_VTERM=0
endif
ALL_CFLAGS := $(BASEFLAGS) $(if $(NATIVE),$(NATIVE)) $(WARN) $(THREADFLAGS) $(CFLAGS) -DATX_VERSION=\"$(VERSION)\" -Isrc
LDFLAGS ?=
LDLIBS ?=

SRC_CORE := \
	src/core/error.c \
	src/core/paths.c \
	src/core/config.c \
	src/core/theme.c \
	src/core/caps.c \
	src/core/json.c

SRC_FS := \
	src/fs/entry.c \
	src/fs/scan.c

SRC_MODEL := \
	src/model/places.c \
	src/model/nav.c \
	src/model/desc.c \
	src/model/favrecent.c \
	src/model/foldericons.c \
	src/model/pins.c \
	src/model/sidebar.c

SRC_OPS := \
	src/ops/util.c \
	src/ops/trash.c \
	src/ops/archive.c \
	src/ops/ops.c

SRC_WATCH := src/watch/watch.c

SRC_QUERY := src/query/query.c

SRC_STATUS := src/status/status.c

SRC_CLI := src/cli/main.c

SRC_UI := src/ui/fileview.c src/ui/chooser.c src/ui/portal.c src/ui/terminal.c src/ui/debug.c src/ui/apps.c src/ui/ui.c src/ui/main.c
OBJ_CORE := $(SRC_CORE:.c=.o)
OBJ_FS := $(SRC_FS:.c=.o)
OBJ_MODEL := $(SRC_MODEL:.c=.o)
OBJ_OPS := $(SRC_OPS:.c=.o)
OBJ_WATCH := $(SRC_WATCH:.c=.o)
OBJ_QUERY := $(SRC_QUERY:.c=.o)
OBJ_STATUS := $(SRC_STATUS:.c=.o)
OBJ_CLI := $(SRC_CLI:.c=.o)
OBJ_UI := $(SRC_UI:.c=.o)
# GTK headers/flags are needed only for the UI objects; the headless core and
# CLI stay free of desktop dependencies.
$(OBJ_UI): ALL_CFLAGS += $(GTK_CFLAGS) $(VTERM_CFLAGS) $(VTERM_DEFS)
OBJ_TESTS := tests/test_main.o tests/test_fs.o tests/test_model.o tests/test_ops.o tests/test_watch.o tests/test_query.o tests/test_status.o tests/test_m7.o tests/test_fallback.o tests/bench_scan.o tests/bench_copy.o
OBJ_FALLBACK := tests/ops_fallback.o tests/util_fallback.o
DEPS := $(OBJ_CORE:.o=.d) $(OBJ_FS:.o=.d) $(OBJ_MODEL:.o=.d) $(OBJ_OPS:.o=.d) $(OBJ_WATCH:.o=.d) $(OBJ_QUERY:.o=.d) $(OBJ_STATUS:.o=.d) $(OBJ_CLI:.o=.d) $(OBJ_UI:.o=.d) $(OBJ_TESTS:.o=.d) $(OBJ_FALLBACK:.o=.d)
HEADERS := $(wildcard src/core/*.h src/fs/*.h src/model/*.h src/ops/*.h src/watch/*.h src/query/*.h src/status/*.h)

.PHONY: all clean test bench san install install-ui install-all uninstall headers minimal ui

all: atex

atex: $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI) $(ZLIB_LIBS) $(LDLIBS)

ui: atex-ui

atex-ui: $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_UI)
	@if [ -z "$(GTK_LIBS)" ]; then \
	  echo "error: GTK3 development files not found (pkg-config gtk+-3.0)"; \
	  exit 1; \
	fi
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_UI) $(GTK_LIBS) $(X11_LIBS) $(ZLIB_LIBS) $(VTERM_LIBS) -lutil -lm $(LDLIBS)

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -MP -c -o $@ $<

tests/run_tests: $(OBJ_CORE) tests/test_main.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) tests/test_main.o $(LDLIBS)

tests/run_fs_tests: $(OBJ_CORE) $(OBJ_FS) tests/test_fs.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) tests/test_fs.o $(LDLIBS)

tests/run_model_tests: $(OBJ_CORE) $(OBJ_MODEL) tests/test_model.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_MODEL) tests/test_model.o $(LDLIBS)

tests/run_ops_tests: $(OBJ_CORE) $(OBJ_OPS) tests/test_ops.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_OPS) tests/test_ops.o $(ZLIB_LIBS) $(LDLIBS)

tests/run_watch_tests: $(OBJ_CORE) $(OBJ_WATCH) tests/test_watch.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_WATCH) tests/test_watch.o $(LDLIBS)

tests/run_query_tests: $(OBJ_CORE) $(OBJ_FS) $(OBJ_QUERY) tests/test_query.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_QUERY) tests/test_query.o $(LDLIBS)

tests/run_status_tests: $(OBJ_CORE) $(OBJ_QUERY) $(OBJ_STATUS) tests/test_status.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_QUERY) $(OBJ_STATUS) tests/test_status.o $(LDLIBS)

tests/run_m7_tests: $(OBJ_CORE) $(OBJ_FS) $(OBJ_OPS) $(OBJ_QUERY) tests/test_m7.o
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_FS) $(OBJ_OPS) $(OBJ_QUERY) tests/test_m7.o $(ZLIB_LIBS) $(LDLIBS)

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
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(OBJ_CORE) $(OBJ_OPS) tests/bench_copy.o $(ZLIB_LIBS) $(LDLIBS)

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

install-ui: atex-ui
	install -d "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(APPDIR)" \
	  "$(DESTDIR)$(PORTALDIR)" "$(DESTDIR)$(DBUSSERVICEDIR)"
	install -m 0755 atex-ui "$(DESTDIR)$(BINDIR)/atex-ui"
	install -m 0644 atex-ui.desktop "$(DESTDIR)$(APPDIR)/atex-ui.desktop"
	install -m 0644 portal/atex.portal "$(DESTDIR)$(PORTALDIR)/atex.portal"
	sed 's|@BINDIR@|$(BINDIR)|' portal/atex-ui.service.in > \
	  "$(DESTDIR)$(DBUSSERVICEDIR)/org.freedesktop.impl.portal.desktop.atex.service"
	chmod 0644 "$(DESTDIR)$(DBUSSERVICEDIR)/org.freedesktop.impl.portal.desktop.atex.service"
	@for s in $(ICONSIZES); do \
	  install -d "$(DESTDIR)$(ICONROOT)/$${s}x$${s}/apps"; \
	  install -m 0644 "icons/$${s}x$${s}/apps/atex.png" \
	    "$(DESTDIR)$(ICONROOT)/$${s}x$${s}/apps/atex.png"; \
	done
	@rm -f "$(DESTDIR)$(ICONROOT)/scalable/apps/atex.svg"
	@if [ -z "$(DESTDIR)" ]; then \
	  if command -v update-desktop-database >/dev/null 2>&1; then \
	    update-desktop-database "$(APPDIR)" >/dev/null 2>&1 || true; \
	  fi; \
	  if command -v gtk-update-icon-cache >/dev/null 2>&1; then \
	    gtk-update-icon-cache -f -t "$(DATADIR)/icons/hicolor" >/dev/null 2>&1 || true; \
	  fi; \
	fi

install-all: install install-ui

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/atex" "$(DESTDIR)$(BINDIR)/atex-ui" \
	      "$(DESTDIR)$(APPDIR)/atex-ui.desktop" \
	      "$(DESTDIR)$(PORTALDIR)/atex.portal" \
	      "$(DESTDIR)$(DBUSSERVICEDIR)/org.freedesktop.impl.portal.desktop.atex.service" \
	      "$(DESTDIR)$(ICONROOT)/scalable/apps/atex.svg"
	@for s in $(ICONSIZES); do \
	  rm -f "$(DESTDIR)$(ICONROOT)/$${s}x$${s}/apps/atex.png"; \
	done
	@if [ -z "$(DESTDIR)" ]; then \
	  if command -v update-desktop-database >/dev/null 2>&1; then \
	    update-desktop-database "$(APPDIR)" >/dev/null 2>&1 || true; \
	  fi; \
	  if command -v gtk-update-icon-cache >/dev/null 2>&1; then \
	    gtk-update-icon-cache -f -t "$(DATADIR)/icons/hicolor" >/dev/null 2>&1 || true; \
	  fi; \
	fi

clean:
	rm -f atex atex-ui tests/run_tests tests/run_fs_tests tests/run_model_tests tests/run_ops_tests tests/run_watch_tests tests/run_query_tests tests/run_status_tests tests/run_m7_tests tests/run_fallback_tests tests/bench_scan tests/bench_copy tests/bench_copy_fallback $(OBJ_CORE) $(OBJ_FS) $(OBJ_MODEL) $(OBJ_OPS) $(OBJ_WATCH) $(OBJ_QUERY) $(OBJ_STATUS) $(OBJ_CLI) $(OBJ_UI) $(OBJ_TESTS) $(OBJ_FALLBACK) $(DEPS)

-include $(DEPS)
