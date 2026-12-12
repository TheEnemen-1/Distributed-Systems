/* Repeated-run and emission-count regression harness. */
#define main longestpath_cli_main
#include "../src/longestpath.c"
#undef main
#include <stdatomic.h>
#include <pthread.h>

static atomic_size_t emissions;
void __real_mr_emit(const char *key, const char *value);
void __wrap_mr_emit(const char *key, const char *value) {
    atomic_fetch_add(&emissions, 1);
    __real_mr_emit(key, value);
}

typedef struct {
    const char **files;
    char *output;
} RunJob;

static void *run_job(void *arg) {
    RunJob *job = arg;
    mr_run(job->files, 1, job->output, 4, 2, map_longestpath, reduce_longestpath);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 5) return EXIT_FAILURE;
    const char *first[] = {argv[2]}, *second[] = {argv[3]};
    if (!strcmp(argv[1], "concurrent")) {
        size_t length = strlen(argv[4]) + 3;
        RunJob jobs[2] = {{first, malloc(length)}, {second, malloc(length)}};
        pthread_t threads[2];
        for (int i = 0; i < 2; i++) {
            if (!jobs[i].output) return EXIT_FAILURE;
            snprintf(jobs[i].output, length, "%s-%c", argv[4], 'a' + i);
            if (pthread_create(&threads[i], NULL, run_job, &jobs[i])) return EXIT_FAILURE;
        }
        for (int i = 0; i < 2; i++) {
            if (pthread_join(threads[i], NULL)) return EXIT_FAILURE;
            free(jobs[i].output);
        }
    } else if (!strcmp(argv[1], "zero"))
        mr_run(first, 0, argv[4], 1, 1, map_longestpath, reduce_longestpath);
    else if (!strcmp(argv[1], "null"))
        mr_run(NULL, 1, argv[4], 1, 1, map_longestpath, reduce_longestpath);
    else if (!strcmp(argv[1], "bad-mappers"))
        mr_run(first, 1, argv[4], 0, 1, map_longestpath, reduce_longestpath);
    else if (!strcmp(argv[1], "bad-reducers"))
        mr_run(first, 1, argv[4], 1, 0, map_longestpath, reduce_longestpath);
    else {
        for (int i = 0; i < 10; i++) {
            atomic_store(&emissions, 0);
            mr_run(first, 1, argv[4], 1, 4, map_longestpath, reduce_longestpath);
            if (atomic_load(&emissions) != 1) return EXIT_FAILURE;
            atomic_store(&emissions, 0);
            mr_run(second, 1, argv[4], 8, 2, map_longestpath, reduce_longestpath);
            if (atomic_load(&emissions) != 1) return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
