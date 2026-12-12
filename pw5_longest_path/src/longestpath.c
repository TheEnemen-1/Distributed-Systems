#define _POSIX_C_SOURCE 200809L
#include "mapreduce.h"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int compare_paths(const void *a, const void *b) {
    return strcmp(*(const char * const *)a, *(const char * const *)b);
}

/* True in-mapper combining: retain only the final local maximum and ties.
 * Candidate pointers reference the split; no path copies are needed until emit.
 * Length means bytes, matching POSIX filesystem paths, including UTF-8 bytes.
 */
static void map_longestpath(char *text) {
    size_t maximum = 0, count = 0, capacity = 0;
    char **candidates = NULL;
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (!end) end = line + strlen(line);
        size_t length = (size_t)(end - line);
        char *next = *end ? end + 1 : end;
        *end = '\0';
        if (length > maximum) {
            maximum = length;
            count = 0;
        }
        if (length && length == maximum) {
            if (count == capacity) {
                if (capacity > SIZE_MAX / 2 / sizeof(*candidates)) {
                    fprintf(stderr, "Too many local candidates\n");
                    exit(EXIT_FAILURE);
                }
                capacity = capacity ? capacity * 2 : 16;
                char **grown = realloc(candidates, capacity * sizeof(*candidates));
                if (!grown) {
                    perror("Candidate allocation failed");
                    exit(EXIT_FAILURE);
                }
                candidates = grown;
            }
            candidates[count++] = line;
        }
        line = next;
    }
    if (count > 1) qsort(candidates, count, sizeof(*candidates), compare_paths);
    for (size_t i = 0; i < count; i++)
        if (!i || strcmp(candidates[i], candidates[i - 1]))
            mr_emit("MAX", candidates[i]);
    free(candidates);
}

/* Compact winners into the supplied pointer array, sort, then deduplicate. */
static void reduce_longestpath(const char *key, char **values, size_t count, FILE *out) {
    (void)key;
    size_t maximum = 0, winners = 0;
    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(values[i]);
        if (length > maximum) {
            maximum = length;
            winners = 0;
        }
        if (length == maximum) values[winners++] = values[i];
    }
    if (winners > 1) qsort(values, winners, sizeof(*values), compare_paths);
    for (size_t i = 0; i < winners; i++)
        if (!i || strcmp(values[i], values[i - 1]))
            fprintf(out, "%zu\t%s\n", maximum, values[i]);
}

static int parse_threads(const char *text) {
    if (!*text) return 0;
    for (const char *p = text; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    errno = 0;
    char *end;
    long value = strtol(text, &end, 10);
    if (errno || *end || value < 1 || value > INT_MAX) return 0;
    return (int)value;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "Usage: %s <num_mappers> <num_reducers> <output_dir> "
                        "<input_file1> [input_file2 ...]\n", argv[0]);
        return EXIT_FAILURE;
    }
    int mappers = parse_threads(argv[1]), reducers = parse_threads(argv[2]);
    if (!mappers || !reducers) {
        fprintf(stderr, "Mapper and reducer counts must be positive integers up to %d.\n",
                INT_MAX);
        return EXIT_FAILURE;
    }
    mr_run((const char **)&argv[4], argc - 4, argv[3], mappers, reducers,
           map_longestpath, reduce_longestpath);
    return EXIT_SUCCESS;
}
