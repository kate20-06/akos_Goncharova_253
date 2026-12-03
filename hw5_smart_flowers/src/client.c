#include "network.h"
#include "worker_protocol.h"

#include <errno.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(CLIENT_FLOWER)
#define ROLE "FLOWER"
#elif defined(CLIENT_GARDENER)
#define ROLE "GARDENER"
#else
#define ROLE "OBSERVER"
#endif

static volatile sig_atomic_t stopped = 0;

/** @brief Requests termination on an interrupt or termination signal. */
static void stop_handler(int number) {
    (void)number;
    stopped = 1;
}

/** @brief Returns monotonic time for hello and heartbeat intervals. */
static int64_t now_ms(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

/** @brief Runs an independent UDP worker or whole-garden observer. */
int main(int argc, char **argv) {
    int port;
#ifdef CLIENT_OBSERVER
    if (argc != 3 || !parse_port(argc > 2 ? argv[2] : NULL, &port)) {
        fprintf(stderr, "Usage: %s <server_ip> <port>\n", argv[0]);
        return 1;
    }
#else
    if (argc != 4 || !parse_port(argc > 2 ? argv[2] : NULL, &port)) {
        fprintf(stderr, "Usage: %s <server_ip> <port> <id>\n", argv[0]);
        return 1;
    }
    char *end;
    errno = 0;
    long id = strtol(argv[3], &end, 10);
    if (errno || *end || id < 1 || id > 100) {
        fprintf(stderr, "Invalid worker number\n");
        return 1;
    }
#endif
    struct sockaddr_in server;
    if (!udp_address(argv[1], port, &server)) {
        fprintf(stderr, "Invalid IPv4 address\n");
        return 1;
    }
    int fd = create_udp_client();
    if (fd < 0) {
        perror("Cannot create UDP client");
        return 1;
    }
    struct sigaction action = {0};
    action.sa_handler = stop_handler;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    char hello[100];
#ifdef CLIENT_OBSERVER
    snprintf(hello, sizeof(hello), "HELLO %s", ROLE);
#else
    snprintf(hello, sizeof(hello), "HELLO %s %ld", ROLE, id);
#endif
    char line[WORKER_LINE_SIZE];
#ifndef CLIENT_OBSERVER
    char reply[WORKER_LINE_SIZE];
#endif
    int accepted = 0, finished = 0;
    int64_t start = now_ms(), last_sent = 0, last_message = start;
    while (!stopped) {
        int64_t now = now_ms();
        if (!accepted && now - last_sent >= 400) {
            udp_send(fd, &server, hello);
            last_sent = now;
        } else if (accepted && now - last_sent >= 450) {
            udp_send(fd, &server, "PING");
            last_sent = now;
        }
        if ((!accepted && now - start > 10000) ||
            (accepted && now - last_message > 6000)) {
            fprintf(stderr, "UDP server did not respond\n");
            break;
        }
        struct sockaddr_in from;
        int result = udp_receive(fd, &from, line, sizeof(line));
        if (result == -1) continue;
        if (result <= 0 || !same_endpoint(&from, &server)) continue;
        last_message = now_ms();
        if (strcmp(line, "PONG") == 0) continue;
        if (strcmp(line, "WELCOME") == 0) {
            if (!accepted) puts("WELCOME");
            accepted = 1;
            continue;
        }
        if (strncmp(line, "ERROR", 5) == 0) {
            puts(line);
            break;
        }
        if (strncmp(line, "FINISH", 6) == 0) {
            puts(line);
            finished = 1;
            break;
        }
#ifndef CLIENT_OBSERVER
#ifdef CLIENT_FLOWER
        if (accepted && strncmp(line, "FJOB ", 5) == 0) {
            if (execute_flower_job(line, reply, sizeof(reply))) udp_send(fd, &server, reply);
            continue;
        }
#else
        if (accepted && strncmp(line, "GJOB ", 5) == 0) {
            if (execute_gardener_job(line, reply, sizeof(reply))) udp_send(fd, &server, reply);
            continue;
        }
#endif
#endif
        puts(line);
        fflush(stdout);
    }
    if (accepted && !finished) udp_send(fd, &server, "QUIT");
    close(fd);
    return finished ? 0 : (stopped && accepted ? 0 : 1);
}
