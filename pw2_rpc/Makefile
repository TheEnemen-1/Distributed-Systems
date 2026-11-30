CC = gcc
RPCGEN ?= rpcgen
CPPFLAGS += -D_DEFAULT_SOURCE -D_FILE_OFFSET_BITS=64 -I/usr/include/tirpc
CFLAGS ?= -O2
CFLAGS += -std=c11 -Wall -Wextra
LDLIBS += -ltirpc

GEN_FILES = filetransfer.h filetransfer_clnt.c filetransfer_svc.c filetransfer_xdr.c
# rpcgen emits legacy casts and unused locals; handwritten code keeps full warnings.
RPCGEN_CFLAGS = -Wno-unused-parameter -Wno-unused-variable -Wno-cast-function-type

.PHONY: all clean test
.DELETE_ON_ERROR:
all: rpc_server rpc_client

# Grouped outputs require GNU Make >= 4.3 (Ubuntu 22.04 and later).
# rpcgen refuses existing outputs, so regenerate all four in one recipe.
$(GEN_FILES) &: filetransfer.x
	rm -f $(GEN_FILES)
	$(RPCGEN) -C -M -h -o filetransfer.h $<
	$(RPCGEN) -C -M -l -o filetransfer_clnt.c $<
	$(RPCGEN) -C -M -s tcp -o filetransfer_svc.c $<
	$(RPCGEN) -C -M -c -o filetransfer_xdr.c $<

server.o client.o: file_utils.h filetransfer.h
filetransfer_svc.o filetransfer_clnt.o filetransfer_xdr.o: filetransfer.h
filetransfer_svc.o filetransfer_clnt.o filetransfer_xdr.o: override CFLAGS += $(RPCGEN_CFLAGS)

rpc_server: server.o filetransfer_svc.o filetransfer_xdr.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

rpc_client: client.o filetransfer_clnt.o filetransfer_xdr.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test:
	bash tests/run_tests.sh

clean:
	rm -f rpc_server rpc_client *.o $(GEN_FILES)
