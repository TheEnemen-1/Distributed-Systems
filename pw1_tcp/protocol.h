/*
 * protocol.h - Shared application-layer protocol for the TCP file transfer
 *
 * Design (FTP/RFC-959 inspired, but over ONE TCP connection):
 *   - Control phase : fixed-size header (ctrl_hdr_t) carrying a command or a
 *                     3-digit reply code, the file name and the file size.
 *   - Data phase    : exactly `file_size` raw bytes, no framing, no text.
 *
 * Every message is a fixed 336-byte struct, so the receiver always knows how
 * many bytes to read (recv_all) and TCP coalescing/fragmentation can never
 * desynchronise the stream.
 */
#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Constants                                                          */
/* ------------------------------------------------------------------ */
#define DEFAULT_PORT   2121
#define PROTO_MAGIC    0x46545031u   /* "FTP1" - sanity check on every header */
#define MAX_FILENAME   256           /* size of the filename field            */
#define MAX_NAME_LEN   240           /* longest accepted base name (+".part") */
#define MAX_MSG        64            /* size of the human-readable text field */
#define CHUNK_SIZE     65536         /* data-phase buffer size (64 KiB)       */

/* Requests (client -> server) */
#define CMD_STOR       1             /* upload   (FTP: STOR) */
#define CMD_RETR       2             /* download (FTP: RETR) */
#define CMD_QUIT       3             /* close    (FTP: QUIT) */

/* Replies (server -> client), FTP-style 3-digit codes */
#define REPLY_READY        150       /* Ready for data transfer           */
#define REPLY_OK           200       /* Command OK                        */
#define REPLY_GOODBYE      221       /* Closing session                   */
#define REPLY_COMPLETE     226       /* Transfer complete                 */
#define REPLY_LOCAL_ERR    451       /* Local error in processing         */
#define REPLY_SYNTAX_ERR   500       /* Syntax error / bad header         */
#define REPLY_NOT_IMPL     502       /* Command not implemented           */
#define REPLY_NO_FILE      550       /* File not found / access error     */
#define REPLY_BAD_NAME     553       /* File name not allowed             */

/* Status returned by all I/O helpers */
#define IO_OK    0
#define IO_EOF   1                   /* peer closed cleanly (recv == 0)   */
#define IO_ERR  (-1)                 /* error or truncated stream         */

/* ------------------------------------------------------------------ */
/* Control header: fixed size, multi-byte fields in network byte order */
/* ------------------------------------------------------------------ */
typedef struct __attribute__((packed)) {
    uint32_t magic;                  /* PROTO_MAGIC                        */
    uint32_t code;                   /* CMD_* (request) or REPLY_* (reply) */
    uint64_t file_size;              /* exact payload size in bytes        */
    char     filename[MAX_FILENAME]; /* sanitised base name, NUL padded    */
    char     message[MAX_MSG];       /* human-readable text, NUL padded    */
} ctrl_hdr_t;

_Static_assert(sizeof(ctrl_hdr_t) == 4 + 4 + 8 + MAX_FILENAME + MAX_MSG,
               "ctrl_hdr_t must have no padding");

/* ------------------------------------------------------------------ */
/* Reliable I/O wrappers (handle partial send/recv and EINTR)         */
/* ------------------------------------------------------------------ */

/* Send exactly `len` bytes. Returns IO_OK or IO_ERR. */
static inline int send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;

    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return IO_ERR;
        }
        if (n == 0) {                /* should not happen on a TCP socket */
            errno = ECONNRESET;
            return IO_ERR;
        }
        p   += (size_t)n;
        len -= (size_t)n;
    }
    return IO_OK;
}

/*
 * Receive exactly `len` bytes.
 *   IO_OK  - all bytes received
 *   IO_EOF - peer closed BEFORE the first byte (clean EOF at a message boundary)
 *   IO_ERR - socket error, or peer closed in the middle of the message
 */
static inline int recv_all(int fd, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;

    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return IO_ERR;
        }
        if (n == 0) {                /* EOF */
            if (got == 0)
                return IO_EOF;
            errno = ECONNABORTED;    /* truncated message */
            return IO_ERR;
        }
        got += (size_t)n;
    }
    return IO_OK;
}

/* ------------------------------------------------------------------ */
/* Control header helpers                                             */
/* ------------------------------------------------------------------ */

static inline int send_hdr(int fd, uint32_t code, uint64_t file_size,
                           const char *filename, const char *message)
{
    ctrl_hdr_t h;

    memset(&h, 0, sizeof h);         /* zero padding -> deterministic bytes */
    h.magic     = htonl(PROTO_MAGIC);
    h.code      = htonl(code);
    h.file_size = htobe64(file_size);
    if (filename)
        snprintf(h.filename, sizeof h.filename, "%s", filename);
    if (message)
        snprintf(h.message, sizeof h.message, "%s", message);
    return send_all(fd, &h, sizeof h);
}

/* Read one header and convert it to host byte order. */
static inline int recv_hdr(int fd, ctrl_hdr_t *h)
{
    int rc = recv_all(fd, h, sizeof *h);
    if (rc != IO_OK)
        return rc;
    if (ntohl(h->magic) != PROTO_MAGIC) {
        errno = EPROTO;
        return IO_ERR;
    }
    h->magic     = ntohl(h->magic);
    h->code      = ntohl(h->code);
    h->file_size = be64toh(h->file_size);
    h->filename[MAX_FILENAME - 1] = '\0';   /* never trust the peer */
    h->message[MAX_MSG - 1]       = '\0';
    return IO_OK;
}

/* ------------------------------------------------------------------ */
/* Filename sanitisation                                              */
/* ------------------------------------------------------------------ */

/*
 * Keep only the last path component: "dir/sub/test.bin" -> "test.bin".
 * Both '/' and '\\' are treated as separators so Windows-style paths and
 * "../../etc/passwd" tricks (path traversal) are neutralised.
 * Returns 0 on success, -1 if the result is empty/"."/".."/too long.
 */
static inline int sanitize_filename(const char *in, char *out, size_t outsz)
{
    size_t len, start, blen;

    if (!in || !out || outsz == 0)
        return -1;

    len = strlen(in);
    while (len > 0 && (in[len - 1] == '/' || in[len - 1] == '\\'))
        len--;                                   /* strip trailing separators */
    if (len == 0)
        return -1;

    start = len;
    while (start > 0 && in[start - 1] != '/' && in[start - 1] != '\\')
        start--;                                 /* find start of last component */

    blen = len - start;
    if (blen == 0 || blen > MAX_NAME_LEN || blen >= outsz)
        return -1;

    memcpy(out, in + start, blen);
    out[blen] = '\0';

    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0)
        return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Data phase: raw binary streaming of exactly `size` bytes           */
/* ------------------------------------------------------------------ */

/* Read `size` bytes from `fp` (opened "rb") and send them. */
static inline int send_file_stream(int fd, FILE *fp, uint64_t size)
{
    uint8_t buf[CHUNK_SIZE];
    uint64_t remaining = size;

    while (remaining > 0) {
        size_t want = remaining > CHUNK_SIZE ? CHUNK_SIZE : (size_t)remaining;
        size_t n = fread(buf, 1, want, fp);
        if (n == 0) {                    /* read error or file shrank */
            errno = EIO;
            return IO_ERR;
        }
        if (send_all(fd, buf, n) != IO_OK)
            return IO_ERR;
        remaining -= n;
    }
    return IO_OK;
}

/*
 * Receive exactly `size` bytes and write them to `fp` (opened "wb").
 * If `fp` is NULL, or a disk error occurs, the bytes are still consumed
 * (discarded) so the TCP stream stays in sync; *local_err is set to 1.
 * Returns IO_OK if the network part succeeded, IO_ERR otherwise.
 */
static inline int recv_file_stream(int fd, FILE *fp, uint64_t size, int *local_err)
{
    uint8_t buf[CHUNK_SIZE];
    uint64_t remaining = size;

    if (!fp)
        *local_err = 1;

    while (remaining > 0) {
        size_t want = remaining > CHUNK_SIZE ? CHUNK_SIZE : (size_t)remaining;
        int rc = recv_all(fd, buf, want);
        if (rc == IO_EOF) {              /* peer closed before all bytes arrived */
            errno = ECONNABORTED;
            return IO_ERR;
        }
        if (rc != IO_OK)
            return IO_ERR;
        if (fp && !*local_err && fwrite(buf, 1, want, fp) != want)
            *local_err = 1;
        remaining -= want;
    }
    return IO_OK;
}

#endif /* PROTOCOL_H */
