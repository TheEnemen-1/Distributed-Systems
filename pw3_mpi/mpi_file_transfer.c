#define _GNU_SOURCE
#include <mpi.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHUNK_SIZE 32768
#define MAX_FILENAME 256
#define PATH_SIZE 512
#define SERVER_DIR "server_dir"
#define CLIENT_DIR "client_dir"

enum { TAG_STOR = 1, TAG_RETR, TAG_DATA, TAG_EOF, TAG_STATUS, TAG_QUIT, TAG_NEXT };
enum { STATUS_OK = 0, STATUS_BAD_NAME = -1, STATUS_IO = -2 };

typedef struct {
    FILE *file;
    int mode;
    int error;
    char final_path[PATH_SIZE];
    char part_path[PATH_SIZE];
} Transfer;

/* MPI transport failures terminate the communicator: continuing is unsafe. */
static void mpi_check(int result) {
    if (result != MPI_SUCCESS) {
        MPI_Abort(MPI_COMM_WORLD, result);
        exit(EXIT_FAILURE);
    }
}

static void send_status(int rank, int status) {
    mpi_check(MPI_Send(&status, 1, MPI_INT, rank, TAG_STATUS, MPI_COMM_WORLD));
}

static int receive_status(void) {
    int status;
    mpi_check(MPI_Recv(&status, 1, MPI_INT, 0, TAG_STATUS,
                       MPI_COMM_WORLD, MPI_STATUS_IGNORE));
    return status;
}

static int ensure_dir(const char *path) {
    struct stat st;
    if (mkdir(path, 0755) != 0 && errno != EEXIST) return -1;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

/* Only a single basename is accepted, on both sides of the protocol. */
static int valid_name(const char *name) {
    return name && name[0] && strlen(name) < MAX_FILENAME &&
           strcmp(name, ".") && !strstr(name, "..") &&
           !strchr(name, '/') && !strchr(name, '\\');
}

static FILE *open_input(const char *path) {
    struct stat st;
    /* Reject symbolic links and special files rather than reading outside storage. */
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    return fopen(path, "rb");
}

static FILE *open_staging(Transfer *transfer, const char *dir, const char *name) {
    snprintf(transfer->final_path, sizeof(transfer->final_path), "%s/%s", dir, name);
    /* Independent staging files prevent collisions between client ranks. */
    snprintf(transfer->part_path, sizeof(transfer->part_path), "%s/.mpi-XXXXXX.part", dir);
    int fd = mkstemps(transfer->part_path, 5);
    if (fd < 0) return NULL;
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        remove(transfer->part_path);
    }
    return file;
}

static int finish_output(Transfer *transfer) {
    if (transfer->file && fclose(transfer->file) != 0) transfer->error = 1;
    transfer->file = NULL;
    if (!transfer->error && rename(transfer->part_path, transfer->final_path) == 0)
        return STATUS_OK;
    remove(transfer->part_path);
    return STATUS_IO;
}

/* A stream ends with an integer status carried as bytes under TAG_EOF.
 * A failed source read must never be mistaken for a successful short file. */
static void send_end(int rank, int status) {
    mpi_check(MPI_Send(&status, sizeof(status), MPI_BYTE, rank, TAG_EOF, MPI_COMM_WORLD));
}

static int end_status(const unsigned char *buffer, int count) {
    int status = STATUS_IO;
    if (count == (int)sizeof(status)) memcpy(&status, buffer, sizeof(status));
    return status;
}

static void run_server(int world_size) {
    Transfer *clients = calloc((size_t)world_size, sizeof(*clients));
    if (!clients || ensure_dir(SERVER_DIR) != 0) {
        fprintf(stderr, "[SERVER] Cannot initialize server storage or transfer state.\n");
        MPI_Abort(MPI_COMM_WORLD, EXIT_FAILURE);
        exit(EXIT_FAILURE);
    }
    printf("[SERVER] Ready for %d clients.\n", world_size - 1);
    int active = world_size - 1;
    unsigned char buffer[CHUNK_SIZE];
    while (active) {
        MPI_Status message;
        int count;
        mpi_check(MPI_Recv(buffer, sizeof(buffer), MPI_BYTE, MPI_ANY_SOURCE,
                           MPI_ANY_TAG, MPI_COMM_WORLD, &message));
        mpi_check(MPI_Get_count(&message, MPI_BYTE, &count));
        int rank = message.MPI_SOURCE;
        Transfer *transfer = &clients[rank];
        int tag = message.MPI_TAG;
        if (tag == TAG_QUIT && transfer->mode == 0) {
            --active;
        } else if ((tag == TAG_STOR || tag == TAG_RETR) && transfer->mode == 0) {
            /* Validate framing before interpreting a request as a C string. */
            if (count < 2 || count > MAX_FILENAME || buffer[count - 1] != 0 ||
                memchr(buffer, 0, (size_t)count - 1) || !valid_name((char *)buffer)) {
                send_status(rank, STATUS_BAD_NAME);
                continue;
            }
            memset(transfer, 0, sizeof(*transfer));
            if (tag == TAG_STOR) {
                transfer->file = open_staging(transfer, SERVER_DIR, (char *)buffer);
            } else {
                snprintf(transfer->final_path, sizeof(transfer->final_path),
                         "%s/%.*s", SERVER_DIR, MAX_FILENAME - 1, (char *)buffer);
                transfer->file = open_input(transfer->final_path);
            }
            if (transfer->file) transfer->mode = tag;
            send_status(rank, transfer->file ? STATUS_OK : STATUS_IO);
        } else if (tag == TAG_DATA && transfer->mode == TAG_STOR) {
            if (!transfer->error &&
                fwrite(buffer, 1, (size_t)count, transfer->file) != (size_t)count)
                transfer->error = 1;
        } else if (tag == TAG_EOF && transfer->mode == TAG_STOR) {
            if (end_status(buffer, count) != STATUS_OK) transfer->error = 1;
            int status = finish_output(transfer);
            transfer->mode = 0;
            send_status(rank, status);
        } else if (tag == TAG_NEXT && transfer->mode == TAG_RETR) {
            /* Each download sends one chunk per credit. Other ranks can make
             * progress between chunks, without threads or MPI eager buffering. */
            size_t length = fread(buffer, 1, sizeof(buffer), transfer->file);
            if (length) {
                mpi_check(MPI_Send(buffer, (int)length, MPI_BYTE, rank,
                                   TAG_DATA, MPI_COMM_WORLD));
            } else {
                int status = ferror(transfer->file) ? STATUS_IO : STATUS_OK;
                if (fclose(transfer->file) != 0) status = STATUS_IO;
                transfer->file = NULL;
                transfer->mode = 0;
                send_end(rank, status);
            }
        } else {
            fprintf(stderr, "[SERVER] Invalid protocol state for Rank %d.\n", rank);
            MPI_Abort(MPI_COMM_WORLD, EXIT_FAILURE);
        }
    }
    free(clients);
}

static int client_stor(int rank, const char *name) {
    if (!valid_name(name)) {
        fprintf(stderr, "[CLIENT %d] Invalid upload filename: %s\n", rank, name);
        return 1;
    }
    char path[PATH_SIZE];
    snprintf(path, sizeof(path), "%s/%s", CLIENT_DIR, name);
    FILE *file = open_input(path);
    if (!file) {
        fprintf(stderr, "[CLIENT %d] Cannot open local file: %s\n", rank, name);
        return 1;
    }
    mpi_check(MPI_Send(name, (int)strlen(name) + 1, MPI_BYTE, 0, TAG_STOR, MPI_COMM_WORLD));
    if (receive_status() != STATUS_OK) {
        fclose(file);
        fprintf(stderr, "[CLIENT %d] Server rejected upload: %s\n", rank, name);
        return 1;
    }
    unsigned char buffer[CHUNK_SIZE];
    size_t length;
    while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
        mpi_check(MPI_Send(buffer, (int)length, MPI_BYTE, 0, TAG_DATA, MPI_COMM_WORLD));
    int status = ferror(file) ? STATUS_IO : STATUS_OK;
    if (fclose(file) != 0) status = STATUS_IO;
    send_end(0, status);
    status = receive_status();
    printf("[CLIENT %d] Upload %s: %s\n", rank, status == STATUS_OK ? "complete" : "failed", name);
    return status != STATUS_OK;
}

static int client_retr(int rank, const char *name) {
    if (!valid_name(name)) {
        fprintf(stderr, "[CLIENT %d] Invalid download filename: %s\n", rank, name);
        return 1;
    }
    mpi_check(MPI_Send(name, (int)strlen(name) + 1, MPI_BYTE, 0, TAG_RETR, MPI_COMM_WORLD));
    if (receive_status() != STATUS_OK) {
        fprintf(stderr, "[CLIENT %d] Server rejected download: %s\n", rank, name);
        return 1;
    }
    Transfer transfer = {0};
    transfer.file = open_staging(&transfer, CLIENT_DIR, name);
    if (!transfer.file) transfer.error = 1;
    unsigned char buffer[CHUNK_SIZE];
    for (;;) {
        MPI_Status message;
        int count;
        mpi_check(MPI_Send(NULL, 0, MPI_BYTE, 0, TAG_NEXT, MPI_COMM_WORLD));
        mpi_check(MPI_Recv(buffer, sizeof(buffer), MPI_BYTE, 0, MPI_ANY_TAG,
                           MPI_COMM_WORLD, &message));
        mpi_check(MPI_Get_count(&message, MPI_BYTE, &count));
        if (message.MPI_TAG == TAG_EOF) {
            if (end_status(buffer, count) != STATUS_OK) transfer.error = 1;
            break;
        }
        if (message.MPI_TAG != TAG_DATA) {
            MPI_Abort(MPI_COMM_WORLD, EXIT_FAILURE);
            exit(EXIT_FAILURE);
        }
        /* Drain the stream even after local I/O failure so the server can finish. */
        if (!transfer.error &&
            fwrite(buffer, 1, (size_t)count, transfer.file) != (size_t)count)
            transfer.error = 1;
    }
    int status = finish_output(&transfer);
    printf("[CLIENT %d] Download %s: %s\n", rank, status == STATUS_OK ? "complete" : "failed", name);
    return status != STATUS_OK;
}

/* Each rank owns its demo names, so every client performs real transfers. */
static int run_demo(int rank) {
    const size_t sizes[] = {0, 49, CHUNK_SIZE, CHUNK_SIZE * 8 + 123};
    unsigned char buffer[CHUNK_SIZE];
    int result = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        char name[MAX_FILENAME], path[PATH_SIZE];
        snprintf(name, sizeof(name), "demo_rank_%d_case_%zu.bin", rank, i);
        snprintf(path, sizeof(path), "%s/%s", CLIENT_DIR, name);
        FILE *file = fopen(path, "wb");
        if (!file) return 1;
        size_t remaining = sizes[i];
        for (size_t j = 0; j < sizeof(buffer); ++j) buffer[j] = (unsigned char)(j + rank + i);
        while (remaining) {
            size_t length = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
            if (fwrite(buffer, 1, length, file) != length) { result = 1; break; }
            remaining -= length;
        }
        if (fclose(file) != 0) result = 1;
        if (result || client_stor(rank, name) || client_retr(rank, name)) return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (MPI_Init(&argc, &argv) != MPI_SUCCESS) return EXIT_FAILURE;
    int size, rank;
    mpi_check(MPI_Comm_size(MPI_COMM_WORLD, &size));
    mpi_check(MPI_Comm_rank(MPI_COMM_WORLD, &rank));
    int result = 0;
    if (size < 2) {
        if (rank == 0) fprintf(stderr, "Usage: mpirun -np 2 ./mpi_ft [STOR|PUT|RETR|GET filename]\n");
        result = 1;
    } else if (rank == 0) {
        run_server(size);
    } else {
        if (ensure_dir(CLIENT_DIR) != 0) {
            fprintf(stderr, "[CLIENT %d] Cannot initialize client storage.\n", rank);
            result = 1;
        } else if (argc == 1) {
            result = run_demo(rank);
        } else if (argc != 3) {
            fprintf(stderr, "Usage: mpirun -np 2 ./mpi_ft [STOR|PUT|RETR|GET filename]\n");
            result = 1;
        } else if (!strcasecmp(argv[1], "STOR") || !strcasecmp(argv[1], "PUT")) {
            result = client_stor(rank, argv[2]);
        } else if (!strcasecmp(argv[1], "RETR") || !strcasecmp(argv[1], "GET")) {
            result = client_retr(rank, argv[2]);
        } else {
            fprintf(stderr, "[CLIENT %d] Unknown command: %s\n", rank, argv[1]);
            result = 1;
        }
        mpi_check(MPI_Send(NULL, 0, MPI_BYTE, 0, TAG_QUIT, MPI_COMM_WORLD));
    }
    int global_result;
    mpi_check(MPI_Allreduce(&result, &global_result, 1, MPI_INT, MPI_MAX, MPI_COMM_WORLD));
    mpi_check(MPI_Barrier(MPI_COMM_WORLD));
    mpi_check(MPI_Finalize());
    return global_result;
}
