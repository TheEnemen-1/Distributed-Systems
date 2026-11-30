/* Test-only I/O fault injection; never linked into the application. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static FILE *read_error_stream;

static int selected(FILE *stream, const char *operation)
{
    const char *requested = getenv("PW2_IO_OPERATION");
    const char *match = getenv("PW2_IO_MATCH");
    char descriptor_path[64];
    char file_path[4096];
    if (requested == NULL || match == NULL || strcmp(requested, operation) != 0)
        return 0;
    snprintf(descriptor_path, sizeof(descriptor_path), "/proc/self/fd/%d",
             fileno(stream));
    ssize_t count = readlink(descriptor_path, file_path, sizeof(file_path) - 1);
    if (count < 0)
        return 0;
    file_path[count] = '\0';
    return strstr(file_path, match) != NULL;
}

size_t fread(void *buffer, size_t size, size_t count, FILE *stream)
{
    size_t (*original)(void *, size_t, size_t, FILE *) = dlsym(RTLD_NEXT, "fread");
    if (selected(stream, "read")) {
        read_error_stream = stream;
        errno = EIO;
        return 0;
    }
    return original(buffer, size, count, stream);
}

int ferror(FILE *stream)
{
    int (*original)(FILE *) = dlsym(RTLD_NEXT, "ferror");
    return stream == read_error_stream ? 1 : original(stream);
}

size_t fwrite(const void *buffer, size_t size, size_t count, FILE *stream)
{
    size_t (*original)(const void *, size_t, size_t, FILE *) =
        dlsym(RTLD_NEXT, "fwrite");
    if (selected(stream, "write")) {
        errno = EIO;
        return 0;
    }
    return original(buffer, size, count, stream);
}

int fclose(FILE *stream)
{
    int (*original)(FILE *) = dlsym(RTLD_NEXT, "fclose");
    int fail_close = selected(stream, "close");
    if (stream == read_error_stream)
        read_error_stream = NULL;
    int result = original(stream);
    if (fail_close) {
        errno = EIO;
        return EOF;
    }
    return result;
}

/* Ubuntu may select the fortified entry point when the buffer size is known. */
size_t __fread_chk(void *buffer, size_t capacity, size_t size, size_t count,
                   FILE *stream)
{
    size_t (*original)(void *, size_t, size_t, size_t, FILE *) =
        dlsym(RTLD_NEXT, "__fread_chk");
    if (selected(stream, "read")) {
        read_error_stream = stream;
        errno = EIO;
        return 0;
    }
    return original(buffer, capacity, size, count, stream);
}
