#ifndef MAPREDUCE_H
#define MAPREDUCE_H

#include <stddef.h>
#include <stdio.h>

/* Practical Work 5: The Longest Path.
 * Each mapper receives one mutable, NUL-terminated split of complete LF-delimited
 * records. Actual CRLF pairs are normalized to LF; other bytes are preserved.
 * Empty splits do not invoke the callback. The split is valid during the call.
 * mr_emit copies key/value strings and is valid only inside mapper callbacks.
 * Reducer values are temporary mutable pointer arrays; strings remain engine-owned.
 * Callbacks run concurrently and must protect any application shared state.
 * Runs are serialized; callbacks must not recursively call mr_run.
 * num_files and thread counts must be positive. Fatal errors exit the process.
 */
typedef void (*MapperFunc)(char *text);
typedef void (*ReducerFunc)(const char *key, char **values, size_t count, FILE *out_fp);

void mr_emit(const char *key, const char *value);
void mr_run(const char **input_files, int num_files, const char *output_dir,
            int num_mappers, int num_reducers,
            MapperFunc map_fn, ReducerFunc reduce_fn);
#endif
