#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "file_utils.h"

/* Each -M result owns its allocated fields; the dispatcher frees them. */
static bool_t set_message(char **message, transfer_status *code,
                          transfer_status value, const char *text,
                          struct svc_req *request)
{
    *code = value;
    *message = strdup(text);
    if (*message == NULL) {
        svcerr_systemerr(request->rq_xprt);
        return FALSE;
    }
    return TRUE;
}

bool_t upload_chunk_2_svc(upload_req *request, status_res *result,
                         struct svc_req *rpc_request)
{
    char staging[MAX_NAME + sizeof(UPLOAD_PREFIX)];
    struct stat info;
    int directory = -1;
    int descriptor = -1;
    FILE *stream = NULL;
    transfer_status code = FT_IO_ERROR;
    const char *message = "Cannot open the server storage directory.";

    memset(result, 0, sizeof(*result));
    if (!valid_filename(request->filename) || request->offset < 0 ||
        request->data.data_len > MAX_CHUNK ||
        (request->data.data_len != 0 && request->data.data_val == NULL) ||
        request->offset > INT64_MAX - request->data.data_len ||
        (request->is_last != FALSE && request->is_last != TRUE) ||
        (request->data.data_len == 0 && !request->is_last)) {
        return set_message(&result->message, &result->err_code, FT_INVALID,
                           "Invalid filename or upload parameters.", rpc_request);
    }

    directory = open_storage_directory(SERVER_DIR);
    if (directory < 0)
        goto done;
    snprintf(staging, sizeof(staging), "%s%s", UPLOAD_PREFIX, request->filename);

    if (request->offset == 0) {
        /* Restart the staging file; preserve the previous completed file. */
        if (unlinkat(directory, staging, 0) != 0 && errno != ENOENT) {
            message = "Cannot reset the incomplete upload.";
            goto done;
        }
        descriptor = open_regular_at(directory, staging,
                                      O_WRONLY | O_CREAT | O_EXCL, 0600, &info);
    } else {
        descriptor = open_regular_at(directory, staging, O_WRONLY, 0, &info);
    }
    if (descriptor < 0) {
        message = "Cannot open the upload staging file.";
        goto done;
    }
    if (info.st_nlink != 1 || info.st_size != request->offset) {
        code = FT_INVALID;
        message = "Upload offset does not match the staging file size.";
        goto done;
    }

    stream = fdopen(descriptor, "wb");
    if (stream == NULL) {
        message = "Cannot create the upload output stream.";
        unlinkat(directory, staging, 0);
        goto done;
    }
    descriptor = -1;
    if (fseeko(stream, (off_t)request->offset, SEEK_SET) != 0 ||
        (request->data.data_len != 0 &&
         fwrite(request->data.data_val, 1, request->data.data_len, stream) !=
             request->data.data_len)) {
        message = "Cannot write the upload chunk.";
        fclose(stream);
        stream = NULL;
        unlinkat(directory, staging, 0);
        goto done;
    }
    if (fclose(stream) != 0) {
        stream = NULL;
        message = "Cannot flush or close the upload staging file.";
        unlinkat(directory, staging, 0);
        goto done;
    }
    stream = NULL;

    if (request->is_last) {
        if (renameat(directory, staging, directory, request->filename) != 0) {
            message = "Cannot publish the completed upload.";
            unlinkat(directory, staging, 0);
            goto done;
        }
        printf("[SERVER] Upload complete: %s (%lld bytes).\n",
               request->filename,
               (long long)(request->offset + request->data.data_len));
        fflush(stdout);
    }
    code = FT_OK;
    message = "OK";

done:
    if (descriptor >= 0)
        close(descriptor);
    if (directory >= 0)
        close(directory);
    return set_message(&result->message, &result->err_code,
                       code, message, rpc_request);
}

bool_t download_chunk_2_svc(download_req *request, download_res *result,
                           struct svc_req *rpc_request)
{
    struct stat info;
    int directory = -1;
    int descriptor = -1;
    FILE *stream = NULL;
    char *buffer = NULL;
    transfer_status code = FT_IO_ERROR;
    const char *message = "Cannot open the server storage directory.";

    memset(result, 0, sizeof(*result));
    if (!valid_filename(request->filename) || request->offset < 0 ||
        request->chunk_size == 0 || request->chunk_size > MAX_CHUNK) {
        return set_message(&result->message, &result->err_code, FT_INVALID,
                           "Invalid filename or download parameters.", rpc_request);
    }
    directory = open_storage_directory(SERVER_DIR);
    if (directory < 0)
        goto done;
    descriptor = open_regular_at(directory, request->filename, O_RDONLY, 0, &info);
    if (descriptor < 0) {
        code = errno == ENOENT ? FT_NOT_FOUND : FT_IO_ERROR;
        message = code == FT_NOT_FOUND ? "File not found on the server." :
                                        "Cannot open a regular server file.";
        goto done;
    }
    if (request->offset > info.st_size) {
        code = FT_INVALID;
        message = "Download offset is beyond the end of the file.";
        goto done;
    }
    stream = fdopen(descriptor, "rb");
    if (stream == NULL) {
        message = "Cannot create the download input stream.";
        goto done;
    }
    descriptor = -1;
    buffer = malloc(request->chunk_size);
    if (buffer == NULL) {
        message = "Cannot allocate the download buffer.";
        goto done;
    }
    if (fseeko(stream, (off_t)request->offset, SEEK_SET) != 0) {
        message = "Cannot seek to the download offset.";
        goto done;
    }

    size_t count = fread(buffer, 1, request->chunk_size, stream);
    if (ferror(stream)) {
        message = "Cannot read the download chunk.";
        goto done;
    }
    if (fclose(stream) != 0) {
        stream = NULL;
        message = "Cannot close the download input file.";
        goto done;
    }
    stream = NULL;
    result->data.data_val = buffer;
    result->data.data_len = (u_int)count;
    buffer = NULL;
    /* Exact multiples deliberately require one final empty reply. */
    result->is_eof = count < request->chunk_size;
    if (result->is_eof) {
        printf("[SERVER] Download complete: %s (%lld bytes).\n",
               request->filename, (long long)(request->offset + count));
        fflush(stdout);
    }
    code = FT_OK;
    message = "OK";

done:
    free(buffer);
    if (stream != NULL)
        fclose(stream);
    if (descriptor >= 0)
        close(descriptor);
    if (directory >= 0)
        close(directory);
    return set_message(&result->message, &result->err_code,
                       code, message, rpc_request);
}

int filetransfer_prog_2_freeresult(SVCXPRT *transport, xdrproc_t procedure,
                                 caddr_t result)
{
    (void)transport;
    xdr_free(procedure, result);
    return 1;
}
