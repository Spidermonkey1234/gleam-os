CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)

BINARIES := gleamd gleam-clip-ui gleam-webapps-ui gleam-welcome-ui gleam-bench-ui gleam-update-ui gleam-wallpaper-ui

.PHONY: all clean

all: $(BINARIES)

gleamd: gleamd.c
	$(CC) $(CFLAGS) -o $@ $<

gleam-clip-ui: gleam-clip-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-webapps-ui: gleam-webapps-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-welcome-ui: gleam-welcome-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-bench-ui: gleam-bench-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS) -lm

gleam-update-ui: gleam-update-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS)

gleam-wallpaper-ui: gleam-wallpaper-ui.c
	$(CC) $(CFLAGS) -o $@ $< $(GTK_CFLAGS) $(GTK_LIBS) -lm

clean:
	rm -f $(BINARIES)
