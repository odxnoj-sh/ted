CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Wpedantic -O2
PREFIX ?= /usr/local

all: ted

ted: Ted.c
	$(CC) $(CFLAGS) -o $@ Ted.c

clean:
	rm -f ted

install: ted
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp ted $(DESTDIR)$(PREFIX)/bin/ted

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/ted

.PHONY: all clean install uninstall
