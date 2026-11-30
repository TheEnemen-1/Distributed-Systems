#include <ctype.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include "file_utils.h"

static void print_help(void)
{
    printf("Available commands:\n"
           "  STOR <filename>  Upload from client_dir/ (alias: PUT).\n"
           "  STOR <path>      Upload an explicit local path using its basename.\n"
           "  RETR <filename>  Download into client_dir/ (alias: GET).\n"
           "  HELP             Show this help message (alias: ?).\n"
           "  QUIT             Close the client (alias: EXIT).\n");
}

static int handle_stor(CLIENT *client, const char *argument)
{
    const char *separator = strrchr(argument, '/');
    const char *filename = separator == NULL ? argument : separator + 1;
    struct stat info;
    int directory = -1;
    int descriptor;
    FILE *stream;
    char buffer[MAX_CHUNK];
    quad_t offset = 0;

    if (!valid_filename(filename)) {
        fprintf(stderr, "[ERROR] Invalid upload filename.\n");
        return -1;
    }
    /* Explicit local paths remain local; only the basename crosses RPC. */
    if (separator == NULL) {
        directory = open_storage_directory(CLIENT_DIR);
        if (directory < 0) {
            fprintf(stderr, "[ERROR] Cannot open client_dir/: %s\n", strerror(errno));
            return -1;
        }
        descriptor = open_regular_at(directory, filename, O_RDONLY, 0, &info);
        close(directory);
    } else {
        descriptor = open_regular_at(AT_FDCWD, argument, O_RDONLY, 0, &info);
    }
    if (descriptor < 0) {
        fprintf(stderr, "[ERROR] Cannot open local file '%s': %s\n",
                argument, strerror(errno));
        return -1;
    }
    stream = fdopen(descriptor, "rb");
    if (stream == NULL) {
        fprintf(stderr, "[ERROR] Cannot open the upload input stream: %s\n",
                strerror(errno));
        close(descriptor);
        return -1;
    }

    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), stream);
        if (ferror(stream) || offset > INT64_MAX - (int64_t)count ||
            offset + (int64_t)count > info.st_size ||
            (feof(stream) && offset + (int64_t)count != info.st_size)) {
            fprintf(stderr, "[ERROR] Cannot read the upload source safely.\n");
            fclose(stream);
            return -1;
        }
        bool_t last = feof(stream) != 0;
        /* Detect input-close failures before the final server commit. */
        if (last) {
            int close_status = fclose(stream);
            stream = NULL;
            if (close_status != 0) {
                fprintf(stderr, "[ERROR] Cannot close the upload input file.\n");
                return -1;
            }
        }
        upload_req request = {
            .filename = (char *)filename,
            .offset = offset,
            .data = {.data_len = (u_int)count, .data_val = buffer},
            .is_last = last
        };
        status_res result = {0};
        enum clnt_stat call_status = upload_chunk_2(&request, &result, client);
        int failed = call_status != RPC_SUCCESS || result.err_code != FT_OK;
        if (call_status != RPC_SUCCESS)
            clnt_perror(client, "[ERROR] RPC UPLOAD_CHUNK failed");
        else if (result.err_code != FT_OK)
            fprintf(stderr, "[SERVER ERROR] %s\n", result.message);
        xdr_free((xdrproc_t)xdr_status_res, (char *)&result);
        if (failed) {
            if (stream != NULL)
                fclose(stream);
            return -1;
        }
        offset += (quad_t)count;
        if (last)
            break;
    }
    printf("[OK] Upload complete: '%s' (%lld bytes).\n",
           filename, (long long)offset);
    return 0;
}

static int handle_retr(CLIENT *client, const char *filename)
{
    char temporary[] = CLIENT_DIR "/.rpc-download-XXXXXX";
    const char *staging = strrchr(temporary, '/') + 1;
    int directory = -1;
    int descriptor = -1;
    FILE *stream = NULL;
    quad_t offset = 0;
    int status = -1;

    if (!valid_filename(filename)) {
        fprintf(stderr, "[ERROR] Invalid download filename.\n");
        return -1;
    }
    directory = open_storage_directory(CLIENT_DIR);
    if (directory < 0) {
        fprintf(stderr, "[ERROR] Cannot open client_dir/: %s\n", strerror(errno));
        return -1;
    }
    /* mkstemp creates a private file without following an existing symlink. */
    descriptor = mkstemp(temporary);
    if (descriptor < 0) {
        fprintf(stderr, "[ERROR] Cannot create a download staging file: %s\n",
                strerror(errno));
        close(directory);
        return -1;
    }
    stream = fdopen(descriptor, "wb");
    if (stream == NULL) {
        fprintf(stderr, "[ERROR] Cannot create the download output stream.\n");
        close(descriptor);
        goto done;
    }

    for (;;) {
        download_req request = {
            .filename = (char *)filename,
            .offset = offset,
            .chunk_size = MAX_CHUNK
        };
        download_res result = {0};
        enum clnt_stat call_status = download_chunk_2(&request, &result, client);
        int failed = 0;
        bool_t eof = result.is_eof;
        size_t count = result.data.data_len;
        if (call_status != RPC_SUCCESS) {
            clnt_perror(client, "[ERROR] RPC DOWNLOAD_CHUNK failed");
            failed = 1;
        } else if (result.err_code != FT_OK) {
            fprintf(stderr, "[SERVER ERROR] %s\n", result.message);
            failed = 1;
        } else if (count > MAX_CHUNK ||
                   (count != 0 && result.data.data_val == NULL) ||
                   (eof != FALSE && eof != TRUE) || (count == 0 && !eof) ||
                   offset > INT64_MAX - (int64_t)count) {
            fprintf(stderr, "[ERROR] Invalid download reply.\n");
            failed = 1;
        } else if (count != 0 &&
                   fwrite(result.data.data_val, 1, count, stream) != count) {
            fprintf(stderr, "[ERROR] Cannot write the download chunk.\n");
            failed = 1;
        }
        /* -M stubs expose the result even when decoding fails partway. */
        xdr_free((xdrproc_t)xdr_download_res, (char *)&result);
        if (failed)
            goto done;
        offset += (quad_t)count;
        if (eof)
            break;
    }

    int close_status = fclose(stream);
    stream = NULL;
    if (close_status != 0) {
        fprintf(stderr, "[ERROR] Cannot flush or close the downloaded file.\n");
        goto done;
    }
    if (renameat(directory, staging, directory, filename) != 0) {
        fprintf(stderr, "[ERROR] Cannot publish the downloaded file: %s\n",
                strerror(errno));
        goto done;
    }
    printf("[OK] Download complete: '%s' (%lld bytes).\n",
           filename, (long long)offset);
    status = 0;

done:
    if (stream != NULL)
        fclose(stream);
    if (status != 0)
        unlinkat(directory, staging, 0);
    close(directory);
    return status;
}

static char *trim_whitespace(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    size_t length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1]))
        text[--length] = '\0';
    return text;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <server_host>\n", argv[0]);
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN);
    CLIENT *client = clnt_create(argv[1], FILETRANSFER_PROG,
                                 FILETRANSFER_VERS, "tcp");
    if (client == NULL) {
        clnt_pcreateerror(argv[1]);
        return EXIT_FAILURE;
    }
    printf("Connected to RPC server at %s over TCP (service version %d).\n",
           argv[1], FILETRANSFER_VERS);
    print_help();
    char line[4096];
    int exit_status = EXIT_SUCCESS;

    for (;;) {
        printf("rpc> ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == NULL) {
            if (ferror(stdin)) {
                fprintf(stderr, "[ERROR] Cannot read a client command.\n");
                exit_status = EXIT_FAILURE;
            }
            break;
        }
        if (strchr(line, '\n') == NULL && !feof(stdin)) {
            int character;
            while ((character = getchar()) != '\n' && character != EOF) {}
            fprintf(stderr, "[ERROR] Command line is too long.\n");
            exit_status = EXIT_FAILURE;
            continue;
        }
        char *command = trim_whitespace(line);
        if (*command == '\0')
            continue;
        char *argument = command;
        while (*argument != '\0' && !isspace((unsigned char)*argument))
            ++argument;
        if (*argument != '\0')
            *argument++ = '\0';
        argument = trim_whitespace(argument);

        int result = 0;
        if ((strcasecmp(command, "QUIT") == 0 ||
             strcasecmp(command, "EXIT") == 0) && *argument == '\0') {
            break;
        } else if ((strcasecmp(command, "HELP") == 0 ||
                    strcmp(command, "?") == 0) && *argument == '\0') {
            print_help();
        } else if ((strcasecmp(command, "STOR") == 0 ||
                    strcasecmp(command, "PUT") == 0) && *argument != '\0') {
            result = handle_stor(client, argument);
        } else if ((strcasecmp(command, "RETR") == 0 ||
                    strcasecmp(command, "GET") == 0) && *argument != '\0') {
            result = handle_retr(client, argument);
        } else {
            fprintf(stderr, "[ERROR] Invalid command. Type HELP for usage.\n");
            result = -1;
        }
        if (result != 0)
            exit_status = EXIT_FAILURE;
    }
    clnt_destroy(client);
    printf("Goodbye.\n");
    return exit_status;
}
