/* Deterministic fatal-error checks; loaded only by regression tests. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int selected(const char *name) {
    const char *fault = getenv("PW5_FAULT");
    return fault && !strcmp(fault, name);
}
void *calloc(size_t count, size_t size) {
    void *(*real_fn)(size_t, size_t) = dlsym(RTLD_NEXT, "calloc");
    if (selected("calloc")) { errno = ENOMEM; return NULL; }
    return real_fn(count, size);
}
void *realloc(void *ptr, size_t size) {
    void *(*real_fn)(void *, size_t) = dlsym(RTLD_NEXT, "realloc");
    if (selected("realloc")) { errno = ENOMEM; return NULL; }
    return real_fn(ptr, size);
}
char *strdup(const char *text) {
    char *(*real_fn)(const char *) = dlsym(RTLD_NEXT, "strdup");
    if (selected("strdup")) { errno = ENOMEM; return NULL; }
    return real_fn(text);
}
int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start)(void *), void *arg) {
    int (*real_fn)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *) =
        dlsym(RTLD_NEXT, "pthread_create");
    static int calls;
    calls++;
    if (selected("pthread_create") || (selected("reducer-create") && calls == 2))
        return EAGAIN;
    return real_fn(thread, attr, start, arg);
}
FILE *fopen(const char *path, const char *mode) {
    FILE *(*real_fn)(const char *, const char *) = dlsym(RTLD_NEXT, "fopen");
    if (selected("output-open") && mode[0] == 'w') {
        errno = EACCES;
        return NULL;
    }
    return real_fn(path, mode);
}
int fclose(FILE *stream) {
    int (*real_fn)(FILE *) = dlsym(RTLD_NEXT, "fclose");
    int writing = (fcntl(fileno(stream), F_GETFL) & O_ACCMODE) != O_RDONLY;
    int result = real_fn(stream);
    if (selected("close") || (selected("output-close") && writing)) { errno = EIO; return EOF; }
    return result;
}
