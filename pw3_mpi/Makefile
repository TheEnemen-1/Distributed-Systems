MPICC ?= mpicc
CFLAGS ?= -Wall -Wextra -O2
LDFLAGS ?=
LDLIBS ?=
TARGET = mpi_ft
SRC = mpi_file_transfer.c

.PHONY: all clean test
all: $(TARGET)

$(TARGET): $(SRC)
	$(MPICC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

test:
	bash tests/run_tests.sh

clean:
	rm -f $(TARGET) *.o
