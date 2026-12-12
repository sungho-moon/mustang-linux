/* Fast (<1ms) Unix-socket client for phosh-osk-stub PosCompleterPipe -> mustang-pinyind. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define SOCK_PATH "/run/mustang-gui/pinyin.sock"

static void write_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += (size_t)n;
    }
}

int main(void) {
    char inbuf[512];
    size_t inlen = 0;
    while (inlen < sizeof(inbuf) - 1) {
        ssize_t n = read(STDIN_FILENO, inbuf + inlen, sizeof(inbuf) - 1 - inlen);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        inlen += (size_t)n;
    }
    inbuf[inlen] = '\0';

    /* Trim leading/trailing whitespace */
    size_t start = 0;
    while (start < inlen && (inbuf[start] == ' ' || inbuf[start] == '\t' || inbuf[start] == '\r' || inbuf[start] == '\n')) {
        start++;
    }
    size_t end = inlen;
    while (end > start && (inbuf[end - 1] == ' ' || inbuf[end - 1] == '\t' || inbuf[end - 1] == '\r' || inbuf[end - 1] == '\n')) {
        end--;
    }
    if (start >= end) {
        return 0;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        write_all(STDOUT_FILENO, inbuf + start, end - start);
        write_all(STDOUT_FILENO, "\n", 1);
        return 0;
    }

    struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        write_all(STDOUT_FILENO, inbuf + start, end - start);
        write_all(STDOUT_FILENO, "\n", 1);
        return 0;
    }

    write_all(fd, inbuf + start, end - start);
    write_all(fd, "\n", 1);
    shutdown(fd, SHUT_WR);

    char outbuf[4096];
    ssize_t n;
    int got_any = 0;
    while ((n = read(fd, outbuf, sizeof(outbuf))) > 0) {
        got_any = 1;
        write_all(STDOUT_FILENO, outbuf, (size_t)n);
    }
    close(fd);

    if (!got_any) {
        write_all(STDOUT_FILENO, inbuf + start, end - start);
        write_all(STDOUT_FILENO, "\n", 1);
    }
    return 0;
}
