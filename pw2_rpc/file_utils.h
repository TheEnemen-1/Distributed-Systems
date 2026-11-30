#ifndef FILE_UTILS_H
#define FILE_UTILS_H

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "filetransfer.h"

#define SERVER_DIR "server_dir"
#define CLIENT_DIR "client_dir"
#define UPLOAD_PREFIX ".rpc-upload-"

/* Reserve the internal staging namespace and reject path components. */
static inline int valid_filename(const char *name)
{
    if (name == NULL || name[0] == '\0' || strlen(name) > MAX_NAME ||
        strcmp(name, ".") == 0 || strstr(name, "..") != NULL ||
        strchr(name, '/') != NULL || strchr(name, '\\') != NULL ||
        strncmp(name, ".rpc-", 5) == 0)
        return 0;
    for (const unsigned char *cursor = (const unsigned char *)name;
         *cursor != '\0'; ++cursor) {
        if (*cursor < 32 || *cursor > 126)
            return 0;
    }
    return 1;
}

/* Anchor all remote-controlled operations to an opened real directory. */
static inline int open_storage_directory(const char *path)
{
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
        return -1;
    return open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

/* O_NONBLOCK prevents a FIFO from blocking before the regular-file check. */
static inline int open_regular_at(int directory, const char *name,
                                  int flags, mode_t mode, struct stat *info)
{
    int descriptor = openat(directory, name,
                            flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, mode);
    if (descriptor < 0)
        return -1;
    if (fstat(descriptor, info) != 0) {
        int saved_error = errno;
        close(descriptor);
        errno = saved_error;
        return -1;
    }
    if (!S_ISREG(info->st_mode)) {
        close(descriptor);
        errno = EINVAL;
        return -1;
    }
    return descriptor;
}

#endif
