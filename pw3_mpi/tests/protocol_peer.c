/* An independent MPI peer verifies server-side request validation. */
/* Compile the production server with a separate request-generating client.
 * A single executable also supports launchers without MPMD support. */
#define main production_main
#include "../mpi_file_transfer.c"
#undef main

int main(int argc, char **argv) {
    MPI_Init(&argc, &argv);
    int rank, size;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (size != 2) MPI_Abort(MPI_COMM_WORLD, 1);
    int result = 0;
    if (rank == 0) {
        run_server(size);
    } else {
        const char *names[] = {"../secret.txt", "/secret.txt", "nested/file", "bad\\name", ".", "..", ""};
        for (int tag = 1; tag <= 2; ++tag) {
            for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
                int status = 0;
                MPI_Send(names[i], (int)strlen(names[i]) + 1, MPI_BYTE, 0, tag, MPI_COMM_WORLD);
                MPI_Recv(&status, 1, MPI_INT, 0, 5, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
                if (status != -1) result = 1;
            }
            const char malformed[] = {'a', 0, 'b', 0};
            int status = 0;
            MPI_Send(malformed, sizeof(malformed), MPI_BYTE, 0, tag, MPI_COMM_WORLD);
            MPI_Recv(&status, 1, MPI_INT, 0, 5, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
            if (status != -1) result = 1;
            MPI_Send("unterminated", 12, MPI_BYTE, 0, tag, MPI_COMM_WORLD);
            MPI_Recv(&status, 1, MPI_INT, 0, 5, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
            if (status != -1) result = 1;
        }
        MPI_Send(NULL, 0, MPI_BYTE, 0, 6, MPI_COMM_WORLD);
    }
    int global_result;
    MPI_Allreduce(&result, &global_result, 1, MPI_INT, MPI_MAX, MPI_COMM_WORLD);
    MPI_Barrier(MPI_COMM_WORLD);
    MPI_Finalize();
    return global_result;
}
