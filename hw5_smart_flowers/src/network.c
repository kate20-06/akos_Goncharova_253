#include "network.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

int parse_port(const char *text, int *port) {
    if (!text || !*text) return 0;
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || *end || value < 1 || value > 65535) return 0;
    *port = (int)value;
    return 1;
}

int udp_address(const char *ip, int port, struct sockaddr_in *address) {
    memset(address, 0, sizeof(*address));
    address->sin_family = AF_INET;
    address->sin_port = htons((unsigned short)port);
    return inet_pton(AF_INET, ip, &address->sin_addr) == 1;
}

int create_udp_server(const char *ip, int port) {
    struct sockaddr_in address;
    if (!udp_address(ip, port, &address)) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int create_udp_client(void) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 250000};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int udp_send(int fd, const struct sockaddr_in *peer, const char *message) {
    size_t size = strlen(message);
    if (size > 60000) return 0;
    ssize_t sent = sendto(fd, message, size, 0,
                          (const struct sockaddr *)peer, sizeof(*peer));
    return sent == (ssize_t)size;
}

int udp_receive(int fd, struct sockaddr_in *peer, char *out, size_t size) {
    if (size < 2) return -2;
    struct iovec iov = {.iov_base = out, .iov_len = size - 1};
    struct msghdr msg = {0};
    msg.msg_name = peer;
    msg.msg_namelen = sizeof(*peer);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n < 0) return -1;
    if (msg.msg_flags & MSG_TRUNC) return -2;
    out[n] = '\0';
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    return (int)n;
}

int same_endpoint(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    return a->sin_family == b->sin_family && a->sin_port == b->sin_port &&
           a->sin_addr.s_addr == b->sin_addr.s_addr;
}
