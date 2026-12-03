#ifndef SERVER_INTERNAL_H
#define SERVER_INTERNAL_H

#include "model.h"
#include "network.h"

#include <pthread.h>
#include <signal.h>
#include <stdint.h>

#define MAX_CLIENTS 192

/** @brief Registered UDP worker or observer. */
typedef struct {
    struct sockaddr_in address;
    int role;
    int id;
    int alive;
    int pending_tick;
    int64_t last_seen_ms;
} Client;

/** @brief Garden state shared by the UDP receiver and scheduler. */
typedef struct {
    Settings settings;
    Flower flowers[MAX_FLOWERS];
    Gardener gardeners[MAX_GARDENERS];
    Client clients[MAX_CLIENTS];
    int flower_step[MAX_FLOWERS];
    int gardener_step[MAX_GARDENERS];
    int tick;
    int finished;
    int socket_fd;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
} Garden;

extern Garden garden;
extern volatile sig_atomic_t interrupted;

/** @brief Sends one datagram to a registered client. */
void send_to(Client *client, const char *text);
/** @brief Tests whether the given worker is registered. */
int worker_connected(int role, int id);
/** @brief Sends a full garden snapshot to one observer. */
void send_snapshot(Client *client);
/** @brief Handles an incoming UDP datagram. */
void receive_client_message(const struct sockaddr_in *address, const char *line);
/** @brief Returns monotonic time in milliseconds. */
int64_t monotonic_ms(void);
/** @brief Removes clients that have stopped sending heartbeats. */
void expire_clients(void);

#endif
