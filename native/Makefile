ifeq ($(shell uname -s),Linux)
CC = cc
PKG_CFLAGS = $(shell pkg-config --cflags wayland-client wayland-cursor wayland-egl xkbcommon egl)
CFLAGS = -std=c99 -D_POSIX_C_SOURCE=200809L -O2 -fPIC -Wall -Wextra $(PKG_CFLAGS)
PROTO_DIR = $(shell pkg-config --variable=pkgdatadir wayland-protocols)
XDG_XML = $(PROTO_DIR)/stable/xdg-shell/xdg-shell.xml

all: libwayland_bridge.a

xdg-shell-client-protocol.h: $(XDG_XML)
	wayland-scanner client-header $< $@

xdg-shell-protocol.c: $(XDG_XML)
	wayland-scanner private-code $< $@

xdg-shell-protocol.o: xdg-shell-protocol.c xdg-shell-client-protocol.h
	$(CC) $(CFLAGS) -c $< -o $@

wayland_bridge.o: wayland_bridge.c xdg-shell-client-protocol.h
	$(CC) $(CFLAGS) -c $< -o $@

libwayland_bridge.a: wayland_bridge.o xdg-shell-protocol.o
	ar rcs $@ $^
else
all:
endif

clean:
	rm -f wayland_bridge.o xdg-shell-protocol.o xdg-shell-client-protocol.h xdg-shell-protocol.c libwayland_bridge.a

.PHONY: all clean
