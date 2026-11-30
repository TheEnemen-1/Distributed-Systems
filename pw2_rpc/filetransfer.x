/* ONC RPC file transfer: binary chunks over TCP, one active client. */
const MAX_NAME = 240;
const MAX_CHUNK = 32768;
const MAX_MESSAGE = 255;

enum transfer_status {
    FT_OK = 0,
    FT_INVALID = 1,
    FT_IO_ERROR = 2,
    FT_NOT_FOUND = 3
};

struct upload_req {
    string filename<MAX_NAME>;
    hyper offset;
    opaque data<MAX_CHUNK>;
    bool is_last;
};

struct status_res {
    transfer_status err_code;
    string message<MAX_MESSAGE>;
};

struct download_req {
    string filename<MAX_NAME>;
    hyper offset;
    unsigned int chunk_size;
};

struct download_res {
    transfer_status err_code;
    string message<MAX_MESSAGE>;
    opaque data<MAX_CHUNK>;
    bool is_eof;
};

program FILETRANSFER_PROG {
    version FILETRANSFER_VERS {
        status_res UPLOAD_CHUNK(upload_req) = 1;
        download_res DOWNLOAD_CHUNK(download_req) = 2;
    } = 2;
} = 0x20000001;
