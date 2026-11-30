/*
 * server.c - 1-to-1 TCP file transfer server (FTP-like commands STOR/RETR/QUIT)
 *
 * Usage: ./server [port] [storage_dir]
 *
 * Lifecycle:
 *   socket() -> setsockopt(SO_REUSEADDR) -> bind() -> listen()
 *   loop { accept() -> session loop (recv header / send reply) -> EOF/QUIT
 *          -> close(client) -> wait for the next client }
 */
#include <netinet/in.h>
#include <signal.h>

#include "protocol.h"

/* Send a reply header; returns IO_OK / IO_ERR. */
static int reply(int fd, int code, uint64_t size, const char *msg)
{
    return send_hdr(fd, (uint32_t)code, size, NULL, msg);
}

/* ------------------------------------------------------------------ */
/* STOR: client uploads a file, server receives it                    */
/* ------------------------------------------------------------------ */
static int handle_stor(int fd, const ctrl_hdr_t *req)
{
    char name[MAX_FILENAME];
    char tmp[MAX_FILENAME + 8];
    FILE *fp;
    int local_err = 0;

    if (sanitize_filename(req->filename, name, sizeof name) != 0) {
        printf("[STOR] rejected file name \"%s\"\n", req->filename);
        return reply(fd, REPLY_BAD_NAME, 0, "Invalid file name");
    }

    /* Write to <name>.part first; rename on success -> no half-written files */
    snprintf(tmp, sizeof tmp, "%s.part", name);
    fp = fopen(tmp, "wb");                         /* binary mode */
    if (!fp) {
        printf("[STOR] cannot create %s: %s\n", tmp, strerror(errno));
        return reply(fd, REPLY_NO_FILE, 0, "Cannot create file");
    }

    printf("[STOR] receiving \"%s\" (%llu bytes)\n", name,
           (unsigned long long)req->file_size);

    if (reply(fd, REPLY_READY, 0, "Ready for data transfer") != IO_OK) {
        fclose(fp);
        unlink(tmp);
        return IO_ERR;
    }

    if (recv_file_stream(fd, fp, req->file_size, &local_err) != IO_OK) {
        printf("[STOR] connection lost during transfer\n");
        fclose(fp);
        unlink(tmp);
        return IO_ERR;                             /* stream is broken: drop client */
    }

    if (fclose(fp) != 0)
        local_err = 1;
    if (!local_err && rename(tmp, name) != 0)
        local_err = 1;

    if (local_err) {
        unlink(tmp);
        printf("[STOR] local write error for \"%s\"\n", name);
        return reply(fd, REPLY_LOCAL_ERR, 0, "Local error writing file");
    }

    printf("[STOR] \"%s\" stored OK\n", name);
    return reply(fd, REPLY_COMPLETE, req->file_size, "Transfer complete");
}

/* ------------------------------------------------------------------ */
/* RETR: client downloads a file, server sends it                     */
/* ------------------------------------------------------------------ */
static int handle_retr(int fd, const ctrl_hdr_t *req)
{
    char name[MAX_FILENAME];
    struct stat st;
    FILE *fp;
    int rc;

    if (sanitize_filename(req->filename, name, sizeof name) != 0) {
        printf("[RETR] rejected file name \"%s\"\n", req->filename);
        return reply(fd, REPLY_BAD_NAME, 0, "Invalid file name");
    }

    fp = fopen(name, "rb");                        /* binary mode */
    if (!fp) {
        printf("[RETR] cannot open \"%s\": %s\n", name, strerror(errno));
        return reply(fd, REPLY_NO_FILE, 0, "File not found or access error");
    }
    if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(fp);
        return reply(fd, REPLY_NO_FILE, 0, "Not a regular file");
    }

    printf("[RETR] sending \"%s\" (%llu bytes)\n", name,
           (unsigned long long)st.st_size);

    /* 150 carries the exact size so the client knows how many bytes follow */
    if (send_hdr(fd, REPLY_READY, (uint64_t)st.st_size, name,
                 "Ready for data transfer") != IO_OK) {
        fclose(fp);
        return IO_ERR;
    }

    rc = send_file_stream(fd, fp, (uint64_t)st.st_size);
    fclose(fp);
    if (rc != IO_OK) {
        printf("[RETR] connection lost during transfer\n");
        return IO_ERR;
    }

    printf("[RETR] \"%s\" sent OK\n", name);
    return reply(fd, REPLY_COMPLETE, (uint64_t)st.st_size, "Transfer complete");
}

/* ------------------------------------------------------------------ */
/* Session loop for one connected client                              */
/* ------------------------------------------------------------------ */
static void handle_session(int fd)
{
    ctrl_hdr_t req;

    for (;;) {
        int rc = recv_hdr(fd, &req);
        if (rc == IO_EOF) {                        /* recv() == 0 */
            printf("[*] client closed the connection (EOF)\n");
            return;
        }
        if (rc != IO_ERR) {
            switch (req.code) {
            case CMD_STOR:
                rc = handle_stor(fd, &req);
                break;
            case CMD_RETR:
                rc = handle_retr(fd, &req);
                break;
            case CMD_QUIT:
                reply(fd, REPLY_GOODBYE, 0, "Goodbye");
                printf("[*] client sent QUIT\n");
                return;
            default:
                rc = reply(fd, REPLY_NOT_IMPL, 0, "Command not implemented");
                break;
            }
        }
        if (rc == IO_ERR) {
            printf("[!] session aborted: %s\n", strerror(errno));
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    int port = DEFAULT_PORT;
    int listen_fd, opt = 1;
    struct sockaddr_in addr;

    if (argc > 1) {
        char *end;
        long p = strtol(argv[1], &end, 10);
        if (*end != '\0' || p < 1 || p > 65535) {
            fprintf(stderr, "Usage: %s [port] [storage_dir]\n", argv[0]);
            return EXIT_FAILURE;
        }
        port = (int)p;
    }
    if (argc > 2 && chdir(argv[2]) != 0) {
        perror(argv[2]);
        return EXIT_FAILURE;
    }

    signal(SIGPIPE, SIG_IGN);                      /* writes to dead peers -> EPIPE */

    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof opt) < 0) {
        perror("setsockopt(SO_REUSEADDR)");
        return EXIT_FAILURE;
    }

    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons((uint16_t)port);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return EXIT_FAILURE;
    }
    if (listen(listen_fd, 5) < 0) {
        perror("listen");
        return EXIT_FAILURE;
    }
    printf("[*] server listening on port %d\n", port);

    for (;;) {                                     /* one client at a time */
        struct sockaddr_in caddr;
        socklen_t clen = sizeof caddr;
        char ip[INET_ADDRSTRLEN];
        int cfd = accept(listen_fd, (struct sockaddr *)&caddr, &clen);

        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            continue;
        }
        inet_ntop(AF_INET, &caddr.sin_addr, ip, sizeof ip);
        printf("[+] client connected: %s:%u\n", ip, ntohs(caddr.sin_port));

        handle_session(cfd);

        close(cfd);                                /* then wait for next client */
        printf("[-] client %s disconnected\n", ip);
    }
    /* not reached */
    close(listen_fd);
    return EXIT_SUCCESS;
}
