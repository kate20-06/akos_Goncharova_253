#include "server_internal.h"
#include "worker_protocol.h"
#include "logger.h"

#include <stdio.h>
#include <string.h>

#define CLIENT_TIMEOUT_MS 2500

/** @brief Finds the peer registered at a particular UDP endpoint. */
static Client *find_endpoint(const struct sockaddr_in *address) {
    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (garden.clients[i].alive &&
            same_endpoint(&garden.clients[i].address, address))
            return &garden.clients[i];
    return NULL;
}

void expire_clients(void) {
    int64_t now = monotonic_ms();
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        Client *c = &garden.clients[i];
        if (c->alive && now - c->last_seen_ms > CLIENT_TIMEOUT_MS) {
            log_event("Клиент отключён: роль=%d номер=%d (тайм-аут)\n",
                      c->role, c->id);
            c->alive = 0;
            c->pending_tick = 0;
            pthread_cond_broadcast(&garden.changed);
        }
    }
}

/** @brief Validates and registers one client at its UDP endpoint. */
static void register_client(const struct sockaddr_in *address, const char *line) {
    int role = 0, id = 0, count = 0;
    if (strcmp(line, "HELLO OBSERVER") == 0) role = 3;
    else if (sscanf(line, "HELLO FLOWER %d %n", &id, &count) == 1 &&
             count > 0 && line[count] == '\0') role = 1;
    else if (sscanf(line, "HELLO GARDENER %d %n", &id, &count) == 1 &&
             count > 0 && line[count] == '\0') role = 2;

    if (!role || (role == 1 && (id < 1 || id > garden.settings.flower_count)) ||
        (role == 2 && (id < 1 || id > garden.settings.gardener_count))) {
        udp_send(garden.socket_fd, address, "ERROR invalid role or worker number\n");
        return;
    }
    Client *existing = find_endpoint(address);
    if (existing) {
        if (existing->role == role && existing->id == id) {
            existing->last_seen_ms = monotonic_ms();
            send_to(existing, "WELCOME\n");
        } else {
            udp_send(garden.socket_fd, address, "ERROR endpoint already registered\n");
        }
        return;
    }
    if (garden.finished || (role != 3 && worker_connected(role, id))) {
        udp_send(garden.socket_fd, address, "ERROR duplicate worker or finished session\n");
        return;
    }
    Client *slot = NULL;
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        if (!garden.clients[i].alive) {
            slot = &garden.clients[i];
            break;
        }
    }
    if (!slot) {
        udp_send(garden.socket_fd, address, "ERROR too many clients\n");
        return;
    }
    memset(slot, 0, sizeof(*slot));
    slot->address = *address;
    slot->role = role;
    slot->id = id;
    slot->alive = 1;
    slot->last_seen_ms = monotonic_ms();
    send_to(slot, "WELCOME\n");
    if (role == 3) send_snapshot(slot);
    log_event("Клиент подключён: роль=%d номер=%d\n", role, id);
    pthread_cond_broadcast(&garden.changed);
}

/** @brief Applies one checked worker result at most once per tick. */
static void receive_step(Client *client, const char *line) {
    if (!client->pending_tick || garden.finished) return;
    int tick = client->pending_tick;
    if (client->role == 1) {
        Flower next;
        if (!parse_flower_result(line, tick, client->id, &next)) return;
        Flower *old = &garden.flowers[client->id - 1];
        if (next.drying_rate != old->drying_rate) return;
        log_event("[%02d] Цветок %d: влажность %d -> %d, состояние %s\n",
                  tick, client->id, old->moisture, next.moisture,
                  flower_state_name(next.state));
        *old = next;
        garden.flower_step[client->id - 1] = tick;
    } else if (client->role == 2) {
        Gardener next;
        Flower changed;
        int index;
        if (!parse_gardener_result(line, tick, client->id, &next,
                                   &index, &changed)) return;
        if (next.speed != garden.gardeners[client->id - 1].speed ||
            (index >= 0 && (index >= garden.settings.flower_count ||
                            changed.id != index + 1))) return;
        garden.gardeners[client->id - 1] = next;
        if (index >= 0) {
            Flower *old = &garden.flowers[index];
            log_event("[%02d] Садовник %d: цветок %d, влажность %d -> %d, состояние %s\n",
                      tick, client->id, changed.id, old->moisture,
                      changed.moisture, flower_state_name(changed.state));
            *old = changed;
        }
        garden.gardener_step[client->id - 1] = tick;
    } else return;
    client->pending_tick = 0;
    pthread_cond_broadcast(&garden.changed);
}

void receive_client_message(const struct sockaddr_in *address, const char *line) {
    pthread_mutex_lock(&garden.mutex);
    expire_clients();
    if (strncmp(line, "HELLO ", 6) == 0) {
        register_client(address, line);
    } else {
        Client *client = find_endpoint(address);
        if (client) {
            client->last_seen_ms = monotonic_ms();
            if (strcmp(line, "QUIT") == 0) {
                client->alive = 0;
                client->pending_tick = 0;
                pthread_cond_broadcast(&garden.changed);
            } else if (strcmp(line, "PING") == 0) {
                send_to(client, "PONG\n");
            } else if (strncmp(line, "FRESULT ", 8) == 0 ||
                       strncmp(line, "GRESULT ", 8) == 0) {
                receive_step(client, line);
            }
        }
    }
    pthread_mutex_unlock(&garden.mutex);
}
