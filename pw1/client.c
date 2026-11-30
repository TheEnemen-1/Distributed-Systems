/*
 * client.c - 1-to-1 TCP file transfer client (FTP-like commands STOR/RETR/QUIT)
 *
 * Usage: ./client <server_host> [port]
 *
 * Lifecycle (matches Slide 50-51):
 *   socket() -> gethostbyname() -> connect()
 *   -> CLI session loop (STOR/PUT, RETR/GET, QUIT) -> close()
 */
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>

#include "protocol.h"

/* ------------------------------------------------------------------ */
/* STOR <local_filepath>: upload a local file to the server           */
/* ------------------------------------------------------------------ */
static int do_stor(int fd, const char *filepath)
{
    char base_name[MAX_FILENAME];
    struct stat st;
    ctrl_hdr_t rep;
    FILE *fp;

    if (sanitize_filename(filepath, base_name, sizeof base_name) != 0) {
        fprintf(stderr, "[!] Invalid local file path: \"%s\"\n", filepath);
        return 0;
    }

    fp = fopen(filepath, "rb");                    /* binary mode */
    if (!fp) {
        fprintf(stderr, "[!] Cannot open \"%s\": %s\n", filepath, strerror(errno));
        return 0;
    }
    if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode)) {
        fprintf(stderr, "[!] \"%s\" is not a regular file\n", filepath);
        fclose(fp);
        return 0;
    }

    /* Phase 1: Control request with exact file size */
    if (send_hdr(fd, CMD_STOR, (uint64_t)st.st_size, base_name, NULL) != IO_OK) {
        fclose(fp);
        return -1;
    }

    /* Wait for server 150 Ready (or error code like 550/553) */
    if (recv_hdr(fd, &rep) != IO_OK) {
        fclose(fp);
        return -1;
    }
    printf("< %u %s\n", rep.code, rep.message);
    if (rep.code != REPLY_READY) {
        fclose(fp);
        return 0;
    }

    /* Phase 2: Raw binary data stream */
    printf("[*] Uploading \"%s\" (%llu bytes)...\n",
           base_name, (unsigned long long)st.st_size);
    if (send_file_stream(fd, fp, (uint64_t)st.st_size) != IO_OK) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    /* Wait for final 226 Transfer complete */
    if (recv_hdr(fd, &rep) != IO_OK)
        return -1;
    printf("< %u %s\n", rep.code, rep.message);
    return 0;
}

/* ------------------------------------------------------------------ */
/* RETR <remote_filename>: download a file from the server            */
/* ------------------------------------------------------------------ */
static int do_retr(int fd, const char *remote_name)
{
    char base_name[MAX_FILENAME];
    char tmp_name[MAX_FILENAME + 8];
    ctrl_hdr_t rep, done;
    FILE *fp;
    int local_err = 0;

    if (sanitize_filename(remote_name, base_name, sizeof base_name) != 0) {
        fprintf(stderr, "[!] Invalid remote file name: \"%s\"\n", remote_name);
        return 0;
    }

    /* Phase 1: Request file from server */
    if (send_hdr(fd, CMD_RETR, 0, base_name, NULL) != IO_OK)
        return -1;

    /* Receive 150 Ready (carrying file_size) or 550 File not found */
    if (recv_hdr(fd, &rep) != IO_OK)
        return -1;
    printf("< %u %s\n", rep.code, rep.message);
    if (rep.code != REPLY_READY)
        return 0;

    /* Write to <base_name>.part first to avoid partial files on failure */
    snprintf(tmp_name, sizeof tmp_name, "%s.part", base_name);
    fp = fopen(tmp_name, "wb");                    /* binary mode */
    if (!fp) {
        fprintf(stderr, "[!] Cannot create local file \"%s\": %s\n",
                tmp_name, strerror(errno));
        local_err = 1;
    }

    printf("[*] Downloading \"%s\" (%llu bytes)...\n",
           base_name, (unsigned long long)rep.file_size);

    /* Phase 2: Consume exact rep.file_size bytes from TCP stream */
    if (recv_file_stream(fd, fp, rep.file_size, &local_err) != IO_OK) {
        if (fp) {
            fclose(fp);
            unlink(tmp_name);
        }
        return -1;
    }

    if (fp) {
        if (fclose(fp) != 0)
            local_err = 1;
        if (!local_err && rename(tmp_name, base_name) != 0)
            local_err = 1;
        if (local_err)
            unlink(tmp_name);
    }

    if (local_err)
        fprintf(stderr, "[!] Local disk write error while saving \"%s\"\n", base_name);

    /* Read trailing 226 Transfer complete header to keep stream aligned */
    if (recv_hdr(fd, &done) != IO_OK)
        return -1;
    printf("< %u %s\n", done.code, done.message);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */
static void print_help(void)
{
    printf("Available commands:\n"
           "  STOR <filepath>   Upload a local file to the server (alias: PUT)\n"
           "  RETR <filename>   Download a file from the server   (alias: GET)\n"
           "  HELP              Show this help message\n"
           "  QUIT              Close session and exit            (alias: EXIT)\n");
}

static char *trim_whitespace(char *s)
{
    size_t len;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    const char *host;
    int port = DEFAULT_PORT;
    int sock_fd;
    struct hostent *he;
    struct sockaddr_in saddr;
    char line[1024];

    if (argc < 2 || argc > 3) {
        fprintf(stderr, "Usage: %s <server_host> [port]\n", argv[0]);
        return EXIT_FAILURE;
    }
    host = argv[1];

    if (argc == 3) {
        char *end;
        long p = strtol(argv[2], &end, 10);
        if (*end != '\0' || p < 1 || p > 65535) {
            fprintf(stderr, "Invalid port: %s\n", argv[2]);
            return EXIT_FAILURE;
        }
        port = (int)p;
    }

    signal(SIGPIPE, SIG_IGN);

    /* Resolve hostname / IP via gethostbyname() (Slide 51) */
    he = gethostbyname(host);
    if (!he) {
        fprintf(stderr, "gethostbyname(%s) failed\n", host);
        return EXIT_FAILURE;
    }

    sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    memset(&saddr, 0, sizeof saddr);
    saddr.sin_family = AF_INET;
    saddr.sin_port   = htons((uint16_t)port);
    memcpy(&saddr.sin_addr, he->h_addr_list[0], (size_t)he->h_length);

    if (connect(sock_fd, (struct sockaddr *)&saddr, sizeof saddr) < 0) {
        perror("connect");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    printf("[+] Connected to %s:%d\n", host, port);
    print_help();

    for (;;) {
        char *cmd, *arg, *sp;
        int rc = 0;

        printf("ftp> ");
        fflush(stdout);

        if (!fgets(line, sizeof line, stdin)) {
            printf("\n[*] EOF on stdin, closing connection...\n");
            send_hdr(sock_fd, CMD_QUIT, 0, NULL, NULL);
            break;
        }

        cmd = trim_whitespace(line);
        if (*cmd == '\0')
            continue;

        sp = strpbrk(cmd, " \t");
        if (sp) {
            *sp = '\0';
            arg = trim_whitespace(sp + 1);
        } else {
            arg = "";
        }

        if (strcasecmp(cmd, "STOR") == 0 || strcasecmp(cmd, "PUT") == 0) {
            if (*arg == '\0') {
                printf("Usage: STOR <local_filepath>\n");
                continue;
            }
            rc = do_stor(sock_fd, arg);
        } else if (strcasecmp(cmd, "RETR") == 0 || strcasecmp(cmd, "GET") == 0) {
            if (*arg == '\0') {
                printf("Usage: RETR <remote_filename>\n");
                continue;
            }
            rc = do_retr(sock_fd, arg);
        } else if (strcasecmp(cmd, "HELP") == 0 || strcmp(cmd, "?") == 0) {
            print_help();
        } else if (strcasecmp(cmd, "QUIT") == 0 || strcasecmp(cmd, "EXIT") == 0) {
            ctrl_hdr_t rep;
            if (send_hdr(sock_fd, CMD_QUIT, 0, NULL, NULL) == IO_OK &&
                recv_hdr(sock_fd, &rep) == IO_OK) {
                printf("< %u %s\n", rep.code, rep.message);
            }
            break;
        } else {
            printf("[?] Unknown command \"%s\". Type HELP for usage.\n", cmd);
        }

        if (rc < 0) {
            fprintf(stderr, "[!] Connection lost: %s\n", strerror(errno));
            break;
        }
    }

    close(sock_fd);
    printf("[-] Disconnected.\n");
    return EXIT_SUCCESS;
}