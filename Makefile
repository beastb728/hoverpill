VERSION = 1.0.0
PKGS    = x11 xext xfixes xrandr cairo-xlib pangocairo gdk-pixbuf-2.0 gio-2.0 gio-unix-2.0
CFLAGS ?= -O2 -g
PREFIX ?= $(HOME)/.local
MENU = $(PREFIX)/share/applications/hoverpill.desktop
ICON = $(PREFIX)/share/icons/hicolor/scalable/apps/hoverpill.svg
AUTOSTART = $(HOME)/.config/autostart/hoverpill.desktop

hoverpill: src/hoverpill.c src/qr.h src/calc.h src/guess.h src/lyrics.h src/share.h Makefile
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -DVERSION='"$(VERSION)"' \
		$(shell pkg-config --cflags $(PKGS)) $< -o $@ \
		$(LDFLAGS) -Wl,--as-needed $(shell pkg-config --libs $(PKGS)) -lm

# DESTDIR is for packaging
install: hoverpill
	install -Dm755 hoverpill $(DESTDIR)$(PREFIX)/bin/hoverpill
	install -Dm644 shell/hoverpill.bash $(DESTDIR)$(PREFIX)/share/hoverpill/hoverpill.bash
	install -Dm644 docs/hoverpill.svg $(DESTDIR)$(ICON)
	install -d $(DESTDIR)$(dir $(MENU))
	printf '[Desktop Entry]\nType=Application\nName=Hoverpill\nComment=Turn the floating pill on or off\nExec=$(PREFIX)/bin/hoverpill --toggle\nIcon=hoverpill\nCategories=Utility;\nKeywords=pill;toggle;\nStartupNotify=false\n' > $(DESTDIR)$(MENU)

# start hoverpill when you log in
autostart: install
	mkdir -p $(dir $(AUTOSTART))
	printf '[Desktop Entry]\nType=Application\nName=hoverpill\nExec=$(PREFIX)/bin/hoverpill --login\n' > $(AUTOSTART)

# a package for Debian, Ubuntu and their relatives; it also starts hoverpill at login
deb: hoverpill
	VERSION=$(VERSION) MAKE="$(MAKE)" sh tools/deb.sh

uninstall:
	rm -f $(PREFIX)/bin/hoverpill $(PREFIX)/share/hoverpill/hoverpill.bash $(MENU) $(ICON) $(AUTOSTART)

clean:
	rm -f hoverpill

.PHONY: install autostart deb uninstall clean
