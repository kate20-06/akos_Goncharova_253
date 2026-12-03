#ifndef NETWORK_H
#define NETWORK_H

#include <stddef.h>
#include <sys/socket.h>
#include <netinet/in.h>

/** @brief Parses a UDP port in the range 1..65535. */
int parse_port(const char *text, int *port);
/** @brief Converts an IPv4 address and port to a socket address. */
int udp_address(const char *ip, int port, struct sockaddr_in *address);
/** @brief Creates a UDP socket bound to the specified local address. */
int create_udp_server(const char *ip, int port);
/** @brief Creates a UDP client socket with a receive timeout. */
int create_udp_client(void);
/** @brief Sends one text datagram to the specified peer. */
int udp_send(int fd, const struct sockaddr_in *peer, const char *message);
/** @brief Receives a zero-terminated datagram, checking for truncation. */
int udp_receive(int fd, struct sockaddr_in *peer, char *out, size_t size);
/** @brief Compares two IPv4 UDP endpoints. */
int same_endpoint(const struct sockaddr_in *a, const struct sockaddr_in *b);

#endif
