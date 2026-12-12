#ifndef MAPREDUCE_H
#define MAPREDUCE_H

#include <stddef.h>
#include <stdio.h>

/* Practical Work 4: Word Count (MapReduce).
 * Callbacks run concurrently and must protect any shared application state.
 * Mapper input is mutable and valid only for the duration of the callback.
 * mr_emit copies both strings and may only be called by mapper callbacks.
 * Runs are serialized; callbacks must not recursively invoke mr_run.
 * I/O, allocation, and pthread failures terminate the process with an error.
 */
typedef void (*MapperFunc)(char *text);
typedef void (*ReducerFunc)(const char *key, char **values, size_t num_values,
                            FILE *out_fp);

void mr_emit(const char *key, const char *value);
void mr_run(const char *input_path, const char *output_dir,
            int num_mappers, int num_reducers,
            MapperFunc map_fn, ReducerFunc reduce_fn);

#endif
