/* Deterministic stdio failures in MPI ranks only; never affect the launcher. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fault(const char *operation, FILE *stream) {
    const char *setting = getenv("PW3_FAULT");
    const char *rank = getenv("OMPI_COMM_WORLD_RANK");
    if (!setting || !rank) return 0;
    char key[80];
    snprintf(key, sizeof(key), "%s-%s", !strcmp(rank, "0") ? "server" : "client", operation);
    if (strcmp(setting, key)) return 0;
    if (stream) {
        char link[80], path[1024];
        snprintf(link, sizeof(link), "/proc/self/fd/%d", fileno(stream));
        ssize_t length = readlink(link, path, sizeof(path) - 1);
        if (length < 0) return 0;
        path[length] = 0;
        if (!strstr(path, "client_dir/") && !strstr(path, "server_dir/")) return 0;
    }
    errno = EIO;
    return 1;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *stream) {
    size_t (*real_write)(const void *, size_t, size_t, FILE *) = dlsym(RTLD_NEXT, "fwrite");
    if (fault("write", stream)) return 0;
    return real_write(data, size, count, stream);
}

int fclose(FILE *stream) {
    int (*real_close)(FILE *) = dlsym(RTLD_NEXT, "fclose");
    int fail = fault("close", stream);
    int result = real_close(stream);
    return fail ? EOF : result;
}

int rename(const char *source, const char *destination) {
    int (*real_rename)(const char *, const char *) = dlsym(RTLD_NEXT, "rename");
    if (fault("rename", NULL)) return -1;
    return real_rename(source, destination);
}

int mkstemps(char *template, int suffix_length) {
    int (*real_create)(char *, int) = dlsym(RTLD_NEXT, "mkstemps");
    if (fault("open", NULL)) return -1;
    return real_create(template, suffix_length);
}

size_t fread(void *data, size_t size, size_t count, FILE *stream) {
    size_t (*real_read)(void *, size_t, size_t, FILE *) = dlsym(RTLD_NEXT, "fread");
    size_t result = real_read(data, size, count, stream);
    /* The next stdio read sees EBADF, setting the actual FILE error indicator. */
    if (fault("read", stream)) close(fileno(stream));
    return result;
}
