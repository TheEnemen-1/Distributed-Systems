# Practical Work 4: Word Count (MapReduce), in pw4_wordcount/.
CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O2
LDFLAGS =
LDLIBS = -pthread
TARGET = wordcount
SRCS = src/mapreduce.c src/wordcount.c

all: $(TARGET)

$(TARGET): $(SRCS) src/mapreduce.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $(SRCS) -o $@ $(LDFLAGS) $(LDLIBS)

test:
	bash run_tests.sh

clean:
	rm -f $(TARGET) *.o src/*.o output/part-r-*

.PHONY: all test clean
