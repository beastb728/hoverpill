VERSION = 0.10.0
PKGS    = x11 xext xfixes xrandr cairo-xlib pangocairo gdk-pixbuf-2.0 gio-2.0 gio-unix-2.0
CFLAGS ?= -O2 -g
PREFIX ?= $(HOME)/.local
MENU = $(HOME)/.local/share/applications/hoverpill.desktop
AUTOSTART = $(HOME)/.config/autostart/hoverpill.desktop

hoverpill: src/hoverpill.c src/qr.h src/calc.h src/guess.h src/lyrics.h src/share.h Makefile
	$(CC) $(CFLAGS) -std=gnu11 -Wall -Wextra -DVERSION='"$(VERSION)"' \
		$(shell pkg-config --cflags $(PKGS)) $< -o $@ \
		$(LDFLAGS) -Wl,--as-needed $(shell pkg-config --libs $(PKGS)) -lm

install: hoverpill
	install -Dm755 hoverpill $(PREFIX)/bin/hoverpill
	install -Dm644 shell/hoverpill.bash $(PREFIX)/share/hoverpill/hoverpill.bash
	mkdir -p $(dir $(MENU))
	printf '[Desktop Entry]\nType=Application\nName=Hoverpill\nComment=Turn the floating pill on or off\nExec=$(PREFIX)/bin/hoverpill --toggle\nIcon=audio-x-generic\nCategories=Utility;\nKeywords=pill;toggle;\nStartupNotify=false\n' > $(MENU)

# start hoverpill when you log in
autostart: install
	mkdir -p $(dir $(AUTOSTART))
	printf '[Desktop Entry]\nType=Application\nName=hoverpill\nExec=$(PREFIX)/bin/hoverpill --login\n' > $(AUTOSTART)

uninstall:
	rm -f $(PREFIX)/bin/hoverpill $(PREFIX)/share/hoverpill/hoverpill.bash $(MENU) $(AUTOSTART)

clean:
	rm -f hoverpill

.PHONY: install autostart uninstall clean
