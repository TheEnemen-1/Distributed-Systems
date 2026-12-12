CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O2
LDFLAGS =
LDLIBS = -pthread
TARGET = longestpath
SRCS = src/mapreduce.c src/longestpath.c

all: $(TARGET)

$(TARGET): $(SRCS) src/mapreduce.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $(SRCS) -o $@ $(LDFLAGS) $(LDLIBS)

test:
	bash tests/run_tests.sh

clean:
	rm -f $(TARGET) *.o src/*.o output/part-r-*

.PHONY: all test clean
