CC       ?= gcc
PREFIX   ?= /usr
VERSION   = 1.1.0
TARGET    = hel-store

PKGS      = gtk+-3.0 ayatana-appindicator3-0.1
DEFS      = -DGETTEXT_PACKAGE=\"hel-store\" -DLOCALEDIR=\"$(PREFIX)/share/locale\" \
            -DHEL_STORE_VERSION=\"$(VERSION)\"
CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Iinclude $(DEFS) $(shell pkg-config --cflags $(PKGS))
LIBS      = $(shell pkg-config --libs $(PKGS)) -lalpm -lpthread

SRCS = src/main.c src/backend_alpm.c src/logic.c src/paths.c \
       src/ui_window.c src/icon_manager.c src/async_loader.c \
       src/ui_about.c src/tray.c

LINGUAS = ar

all: $(TARGET) mo

$(TARGET): $(SRCS) $(wildcard include/*.h)
	$(CC) $(SRCS) -o $(TARGET) $(CFLAGS) $(LIBS)

# ---- translations -------------------------------------------------------
mo: $(LINGUAS:%=po/%.mo)

po/%.mo: po/%.po
	msgfmt --check -o $@ $<

pot:
	xgettext --from-code=UTF-8 -k_ -kN_ -kngettext:1,2 \
	  --package-name=hel-store -o po/hel-store.pot $(SRCS)

# ---- tests (need only glib, no GTK / libalpm) ---------------------------
test: tests/test_logic
	./tests/test_logic

tests/test_logic: tests/test_logic.c src/logic.c include/logic.h
	$(CC) -std=gnu11 -Wall -Wextra -Iinclude $(shell pkg-config --cflags glib-2.0) \
	  tests/test_logic.c src/logic.c -o $@ $(shell pkg-config --libs glib-2.0)

# Backend test: fake pacman/pkexec + stub libalpm. Needs the GTK and alpm
# headers (they are included by core.h) but does not need a display.
test-backend: tests/test_backend
	./tests/test_backend

tests/test_backend: tests/test_backend.c tests/alpm_stub.c src/backend_alpm.c src/logic.c $(wildcard include/*.h) tests/fake/pacman tests/fake/pkexec
	$(CC) -std=gnu11 -Wall -Wextra -g -Iinclude $(DEFS) \
	  -DPACMAN_BIN=\"$(CURDIR)/tests/fake/pacman\" \
	  -DPKEXEC_BIN=\"$(CURDIR)/tests/fake/pkexec\" \
	  -DDB_LOCK_FILE=\"/tmp/hel-store-test.lck\" \
	  -DPROTECTED_CONF=\"/nonexistent\" \
	  $(shell pkg-config --cflags gtk+-3.0) \
	  tests/test_backend.c tests/alpm_stub.c src/backend_alpm.c src/logic.c \
	  -o $@ $(shell pkg-config --libs gtk+-3.0)

check: test test-backend

install: all
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 data/hel-store.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/256x256/apps/hel-store.png
	install -Dm644 data/hel-store.desktop $(DESTDIR)$(PREFIX)/share/applications/hel-store.desktop
	install -Dm644 data/style.css $(DESTDIR)$(PREFIX)/share/helwan/hel-store/style.css
	install -Dm644 data/about-logo.png $(DESTDIR)$(PREFIX)/share/helwan/hel-store/about-logo.png
	install -Dm644 data/hel-store.png $(DESTDIR)$(PREFIX)/share/helwan/hel-store/hel-store.png
	install -Dm644 data/protected.conf.example $(DESTDIR)/etc/hel-store/protected.conf
	for l in $(LINGUAS); do \
	  install -Dm644 po/$$l.mo $(DESTDIR)$(PREFIX)/share/locale/$$l/LC_MESSAGES/hel-store.mo; \
	done

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	rm -f $(DESTDIR)$(PREFIX)/share/icons/hicolor/256x256/apps/hel-store.png
	rm -f $(DESTDIR)$(PREFIX)/share/applications/hel-store.desktop
	rm -rf $(DESTDIR)$(PREFIX)/share/helwan/hel-store
	for l in $(LINGUAS); do rm -f $(DESTDIR)$(PREFIX)/share/locale/$$l/LC_MESSAGES/hel-store.mo; done

clean:
	rm -f $(TARGET) tests/test_logic tests/test_backend po/*.mo

.PHONY: all mo pot test test-backend check install uninstall clean
