CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -pipe -ffunction-sections -fdata-sections
CFLAGS += -std=c17 -D_GNU_SOURCE -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -Wall -Wextra -Wshadow -Wformat=2 -Wno-unused-parameter
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libcurl json-c libpng libjpeg 2>/dev/null)
LDFLAGS += -Wl,--gc-sections
LDLIBS += $(shell $(PKG_CONFIG) --libs libcurl json-c libpng libjpeg 2>/dev/null) -lcrypto -lpthread -lm
SRC = $(wildcard src/*.c)
OBJ = $(SRC:.c=.o)
PREFIX ?= $(HOME)/.local

.PHONY: all clean install uninstall test rpm deb
all: tmp

tmp: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

src/%.o: src/%.c src/tmp.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: tmp
	install -s -Dm755 tmp $(DESTDIR)$(PREFIX)/bin/tmp

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/tmp

clean:
	rm -f $(OBJ) tmp

test: tmp
	./tmp --self-test

RPM_NAME = tmp-terminal-music-player
RPM_VERSION = 0.1.0
RPM_TOP = $(CURDIR)/.rpmbuild

rpm:
	mkdir -p "$(RPM_TOP)/BUILD" "$(RPM_TOP)/BUILDROOT" "$(RPM_TOP)/RPMS" "$(RPM_TOP)/SOURCES" "$(RPM_TOP)/SPECS" "$(RPM_TOP)/SRPMS"
	git archive --format=tar --prefix="$(RPM_NAME)-$(RPM_VERSION)/" HEAD | gzip > "$(RPM_TOP)/SOURCES/$(RPM_NAME)-$(RPM_VERSION).tar.gz"
	rpmbuild -bb --define "_topdir $(RPM_TOP)" packaging/fedora/tmp.spec

deb:
	dpkg-buildpackage -us -uc -b
