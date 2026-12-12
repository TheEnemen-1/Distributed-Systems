#define _POSIX_C_SOURCE 200809L
#include "mapreduce.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
    char *key;
    char *value;
} KVPair;

typedef struct {
    KVPair *items;
    size_t count;
    size_t capacity;
    pthread_mutex_t lock;
} Partition;

typedef struct {
    const char *buffer;
    size_t start, end;
    MapperFunc map_fn;
} MapperArg;

typedef struct {
    int id;
    const char *output_dir;
    ReducerFunc reduce_fn;
} ReducerArg;

static Partition *partitions;
static int reducer_count;
static pthread_mutex_t run_lock = PTHREAD_MUTEX_INITIALIZER;

static void fail(const char *message) {
    perror(message);
    exit(EXIT_FAILURE);
}

static void check_thread(int error) {
    if (error) {
        errno = error;
        fail("pthread operation failed");
    }
}

static void *allocate(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        fail("Allocation too large");
    }
    void *p = calloc(count ? count : 1, size);
    if (!p) fail("Allocation failed");
    return p;
}

static char *copy_string(const char *text) {
    char *copy = strdup(text);
    if (!copy) fail("String allocation failed");
    return copy;
}

/* DJB2 hash routes every occurrence of a key to the same partition. */
static unsigned long hash_key(const char *key) {
    unsigned long hash = 5381;
    while (*key) hash = hash * 33 + (unsigned char)*key++;
    return hash;
}

void mr_emit(const char *key, const char *value) {
    Partition *p = &partitions[hash_key(key) % (unsigned long)reducer_count];
    /* Copy outside the lock to reduce contention between mapper threads. */
    char *key_copy = copy_string(key);
    char *value_copy = copy_string(value);
    check_thread(pthread_mutex_lock(&p->lock));
    if (p->count == p->capacity) {
        size_t capacity = p->capacity ? p->capacity * 2 : 256;
        if (capacity < p->capacity || capacity > SIZE_MAX / sizeof(*p->items)) {
            errno = ENOMEM;
            fail("Partition too large");
        }
        KVPair *items = realloc(p->items, capacity * sizeof(*items));
        if (!items) fail("Partition allocation failed");
        p->items = items;
        p->capacity = capacity;
    }
    p->items[p->count++] = (KVPair){key_copy, value_copy};
    check_thread(pthread_mutex_unlock(&p->lock));
}

static void *mapper_worker(void *arg) {
    MapperArg *m = arg;
    size_t len = m->end - m->start;
    if (len) {
        char *text = allocate(len + 1, 1);
        memcpy(text, m->buffer + m->start, len);
        m->map_fn(text);
        free(text);
    }
    return NULL;
}

static int compare_pairs(const void *a, const void *b) {
    const KVPair *left = a, *right = b;
    return strcmp(left->key, right->key);
}

static char *output_path(const char *directory, const char *name) {
    size_t dir_length = strlen(directory), name_length = strlen(name);
    if (dir_length > SIZE_MAX - name_length - 2) {
        errno = ENAMETOOLONG;
        fail("Output path too long");
    }
    size_t length = dir_length + name_length + 2;
    char *path = allocate(length, 1);
    snprintf(path, length, "%s/%s", directory, name);
    return path;
}

/* Remove only engine output files, including partitions from an earlier run
 * with more reducers. A directory must not be shared by concurrent processes.
 */
static void prepare_output(const char *directory) {
    if (mkdir(directory, 0777) && errno != EEXIST) fail("Cannot create output directory");
    DIR *dir = opendir(directory);
    if (!dir) fail("Cannot open output directory");
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strncmp(name, "part-r-", 7) == 0 && strlen(name + 7) >= 5 &&
            strspn(name + 7, "0123456789") == strlen(name + 7)) {
            char *path = output_path(directory, name);
            if (remove(path)) fail("Cannot remove previous partition");
            free(path);
        }
        errno = 0;
    }
    if (errno) fail("Cannot read output directory");
    if (closedir(dir)) fail("Cannot close output directory");
}

static void *reducer_worker(void *arg) {
    ReducerArg *r = arg;
    Partition *p = &partitions[r->id];
    if (p->count > 1) qsort(p->items, p->count, sizeof(*p->items), compare_pairs);
    char name[32];
    snprintf(name, sizeof(name), "part-r-%05d", r->id);
    char *path = output_path(r->output_dir, name);
    FILE *fp = fopen(path, "w");
    if (!fp) fail("Cannot open output file");
    free(path);

    /* Reuse one pointer array for every group in this partition. */
    char **values = allocate(p->count, sizeof(*values));
    for (size_t i = 0; i < p->count;) {
        size_t j = i;
        do {
            values[j - i] = p->items[j].value;
            j++;
        } while (j < p->count && strcmp(p->items[i].key, p->items[j].key) == 0);
        r->reduce_fn(p->items[i].key, values, j - i, fp);
        i = j;
    }
    free(values);
    int write_error = ferror(fp);
    int close_error = fclose(fp);
    if (write_error || close_error) {
        fprintf(stderr, "Cannot write output partition\n");
        exit(EXIT_FAILURE);
    }
    return NULL;
}

void mr_run(const char **input_files, int num_files, const char *output_dir,
            int num_mappers, int num_reducers,
            MapperFunc map_fn, ReducerFunc reduce_fn) {
    if (!input_files || num_files <= 0 || !output_dir || num_mappers <= 0 || num_reducers <= 0 ||
        !map_fn || !reduce_fn) {
        fprintf(stderr, "Invalid MapReduce arguments\n");
        exit(EXIT_FAILURE);
    }
    check_thread(pthread_mutex_lock(&run_lock));
    size_t size = 0, capacity = 4096;
    char *buffer = allocate(capacity, 1);
    for (int f = 0; f < num_files; f++) {
        if (!input_files[f]) {
            fprintf(stderr, "Input filename must not be NULL\n");
            exit(EXIT_FAILURE);
        }
        FILE *fp = fopen(input_files[f], "rb");
        if (!fp) fail("Cannot open input file");
        size_t file_start = size;
        for (;;) {
            /* Leave room for a file separator and the final NUL. */
            if (capacity - size < 4098) {
                if (capacity > SIZE_MAX / 2) {
                    errno = ENOMEM;
                    fail("Input too large");
                }
                capacity *= 2;
                char *grown = realloc(buffer, capacity);
                if (!grown) fail("Input allocation failed");
                buffer = grown;
            }
            size_t n = fread(buffer + size, 1, capacity - size - 2, fp);
            if (memchr(buffer + size, '\0', n)) {
                fprintf(stderr, "Input must not contain NUL bytes\n");
                exit(EXIT_FAILURE);
            }
            size += n;
            if (ferror(fp)) fail("Cannot read input file");
            if (feof(fp)) break;
        }
        if (fclose(fp)) fail("Cannot close input file");
        /* Normalize only actual CRLF pairs, preserving all other path bytes. */
        size_t write_pos = file_start;
        for (size_t read_pos = file_start; read_pos < size; read_pos++) {
            if (buffer[read_pos] == '\r' && read_pos + 1 < size &&
                buffer[read_pos + 1] == '\n') continue;
            buffer[write_pos++] = buffer[read_pos];
        }
        size = write_pos;
        if (size > file_start && buffer[size - 1] != '\n') buffer[size++] = '\n';
    }
    buffer[size] = '\0';
    prepare_output(output_dir);
    reducer_count = num_reducers;
    partitions = allocate((size_t)num_reducers, sizeof(*partitions));
    for (int i = 0; i < num_reducers; i++)
        check_thread(pthread_mutex_init(&partitions[i].lock, NULL));

    pthread_t *mappers = allocate((size_t)num_mappers, sizeof(*mappers));
    MapperArg *map_args = allocate((size_t)num_mappers, sizeof(*map_args));
    size_t start = 0, boundary = 0;
    size_t chunk = size / (size_t)num_mappers;
    size_t remainder = size % (size_t)num_mappers;
    for (int i = 0; i < num_mappers; i++) {
        boundary += chunk + ((size_t)i < remainder);
        size_t end = boundary < start ? start : boundary;
        /* Include the next LF so every mapper receives complete path records. */
        while (end < size && buffer[end] != '\n') end++;
        if (end < size) end++;
        map_args[i] = (MapperArg){buffer, start, end, map_fn};
        check_thread(pthread_create(&mappers[i], NULL, mapper_worker, &map_args[i]));
        start = end;
    }
    /* All emits complete before reducers sort their independent partitions. */
    for (int i = 0; i < num_mappers; i++)
        check_thread(pthread_join(mappers[i], NULL));
    free(map_args);
    free(mappers);
    free(buffer);

    pthread_t *reducers = allocate((size_t)num_reducers, sizeof(*reducers));
    ReducerArg *reduce_args = allocate((size_t)num_reducers, sizeof(*reduce_args));
    for (int i = 0; i < num_reducers; i++) {
        reduce_args[i] = (ReducerArg){i, output_dir, reduce_fn};
        check_thread(pthread_create(&reducers[i], NULL, reducer_worker, &reduce_args[i]));
    }
    for (int i = 0; i < num_reducers; i++)
        check_thread(pthread_join(reducers[i], NULL));
    free(reduce_args);
    free(reducers);
    for (int i = 0; i < num_reducers; i++) {
        Partition *p = &partitions[i];
        for (size_t j = 0; j < p->count; j++) {
            free(p->items[j].key);
            free(p->items[j].value);
        }
        free(p->items);
        check_thread(pthread_mutex_destroy(&p->lock));
    }
    free(partitions);
    partitions = NULL;
    check_thread(pthread_mutex_unlock(&run_lock));
}
