#include "mapreduce.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

/* Practical Work 4: Word Count (MapReduce).
 * Words are ASCII alphanumeric runs; punctuation and hyphens separate words.
 * The default C locale provides deterministic case-insensitive normalization.
 */
static void map_wordcount(char *text) {
    char *cursor = text;
    while (*cursor) {
        while (*cursor && !isalnum((unsigned char)*cursor)) cursor++;
        char *word = cursor;
        while (*cursor && isalnum((unsigned char)*cursor)) {
            *cursor = (char)tolower((unsigned char)*cursor);
            cursor++;
        }
        if (cursor == word) break;
        if (*cursor) *cursor++ = '\0';
        mr_emit(word, "1");
    }
}

static void reduce_wordcount(const char *key, char **values,
                             size_t count, FILE *out_fp) {
    /* Every emitted value is one, so group length is the exact sum. */
    (void)values;
    fprintf(out_fp, "%s\t%zu\n", key, count);
}

static int parse_threads(const char *text) {
    if (!*text) return 0;
    for (const char *p = text; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    errno = 0;
    char *end;
    long count = strtol(text, &end, 10);
    if (errno || *end || count < 1 || count > INT_MAX) return 0;
    return (int)count;
}

int main(int argc, char **argv) {
    if (argc < 3 || argc > 5) {
        fprintf(stderr, "Usage: %s <input_file> <output_dir> [num_mappers] [num_reducers]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
    int mappers = argc >= 4 ? parse_threads(argv[3]) : 4;
    int reducers = argc >= 5 ? parse_threads(argv[4]) : 2;
    if (!mappers || !reducers) {
        fprintf(stderr, "Mapper and reducer counts must be positive integers up to %d.\n",
                INT_MAX);
        return EXIT_FAILURE;
    }
    printf("Running MapReduce (%d mappers, %d reducers)...\n", mappers, reducers);
    mr_run(argv[1], argv[2], mappers, reducers, map_wordcount, reduce_wordcount);
    printf("Finished: %s/part-r-*\n", argv[2]);
    return EXIT_SUCCESS;
}
