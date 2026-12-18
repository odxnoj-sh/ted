CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Wpedantic -O2
PREFIX ?= /usr/local

all: ted

ted: Ted.c
	$(CC) $(CFLAGS) -o $@ Ted.c

debug: Ted.c
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -o ted-debug Ted.c

test: ted
	sh tests/run.sh ./ted

clean:
	rm -f ted ted-debug

install: ted
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp ted $(DESTDIR)$(PREFIX)/bin/ted

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/ted

.PHONY: all debug test clean install uninstall
