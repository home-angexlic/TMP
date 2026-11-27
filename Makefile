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

.PHONY: all clean install uninstall test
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
