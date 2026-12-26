CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror=implicit-function-declaration
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)
GIO_CFLAGS := $(shell pkg-config --cflags gio-2.0)
GIO_LIBS := $(shell pkg-config --libs gio-2.0)

BINARIES := gleamd gleam-glass-ui gleam-store-ui gleam-update-ui gleam-webapps-ui \
            gleam-boot-ui gleam-bench-ui gleam-welcome-ui

.PHONY: all clean

all: $(BINARIES)

gleamd: gleamd.c
	$(CC) $(CFLAGS) -o $@ $< $(GIO_CFLAGS) $(GIO_LIBS)

gleam-glass-ui: gleam-glass-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS) -lm

gleam-store-ui: gleam-store-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-update-ui: gleam-update-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-webapps-ui: gleam-webapps-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-boot-ui: gleam-boot-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-bench-ui: gleam-bench-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS) -lm

gleam-welcome-ui: gleam-welcome-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

clean:
	rm -f $(BINARIES)
