VERSION = 0.4.0
PKGS    = x11 xext xfixes xrandr cairo-xlib pangocairo gdk-pixbuf-2.0 gio-2.0
CFLAGS ?= -O2 -g
PREFIX ?= $(HOME)/.local
AUTOSTART = $(HOME)/.config/autostart/hoverpill.desktop

hoverpill: src/hoverpill.c Makefile
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -DVERSION='"$(VERSION)"' \
		$(shell pkg-config --cflags $(PKGS)) $< -o $@ \
		$(LDFLAGS) -Wl,--as-needed $(shell pkg-config --libs $(PKGS)) -lm

install: hoverpill
	install -Dm755 hoverpill $(PREFIX)/bin/hoverpill
	install -Dm644 shell/hoverpill.bash $(PREFIX)/share/hoverpill/hoverpill.bash

# start hoverpill when you log in
autostart: install
	mkdir -p $(dir $(AUTOSTART))
	printf '[Desktop Entry]\nType=Application\nName=hoverpill\nExec=$(PREFIX)/bin/hoverpill\n' > $(AUTOSTART)

uninstall:
	rm -f $(PREFIX)/bin/hoverpill $(PREFIX)/share/hoverpill/hoverpill.bash $(AUTOSTART)

clean:
	rm -f hoverpill

.PHONY: install autostart uninstall clean
