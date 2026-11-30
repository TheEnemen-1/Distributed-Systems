CC      := gcc
CFLAGS  := -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -O2

TARGETS := server client

all: $(TARGETS)

server: server.c protocol.h
	$(CC) $(CFLAGS) -o $@ server.c

client: client.c protocol.h
	$(CC) $(CFLAGS) -o $@ client.c

clean:
	rm -f $(TARGETS) *.part

.PHONY: all clean