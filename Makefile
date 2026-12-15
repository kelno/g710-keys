# Builds the Linux program, g710-keys. The Windows build is build.cmd.
CC ?= cc
CFLAGS ?= -O2
# Added even when CFLAGS is given on the command line (CI adds -Werror).
override CFLAGS += -std=c11 -Wall -Wextra
PREFIX ?= /usr/local

g710-keys: src/g710_linux.c src/g710_core.c src/g710_core.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ src/g710_linux.c src/g710_core.c

test-core: tests/test_core.c src/g710_core.c src/g710_core.h
	$(CC) $(CFLAGS) -o $@ tests/test_core.c src/g710_core.c

check: test-core
	./test-core

install: g710-keys
	install -D --mode=755 g710-keys $(DESTDIR)$(PREFIX)/bin/g710-keys
	install -D --mode=644 linux/70-g710-keys.rules $(DESTDIR)$(PREFIX)/lib/udev/rules.d/70-g710-keys.rules
	install -d $(DESTDIR)$(PREFIX)/lib/systemd/user
	sed 's|@BINDIR@|$(PREFIX)/bin|' linux/g710-keys.service.in > $(DESTDIR)$(PREFIX)/lib/systemd/user/g710-keys.service

clean:
	rm -f g710-keys test-core

.PHONY: check install clean
