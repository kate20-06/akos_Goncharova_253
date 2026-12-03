#include "constants.h"
#include "flower_logic.h"
#include "input.h"
#include "logger.h"
#include "model.h"
#include "network.h"
#include "statistics.h"
#include "server_internal.h"
#include "worker_protocol.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_TICK_MS 120
#define RETRY_MS 350

static int tick_ms = DEFAULT_TICK_MS;
Garden garden = {.mutex = PTHREAD_MUTEX_INITIALIZER,
                 .changed = PTHREAD_COND_INITIALIZER};
volatile sig_atomic_t interrupted = 0;

/** @brief Records a request to stop the server. */
static void stop_handler(int number) {
    (void)number;
    interrupted = 1;
}

/** @brief Delays the model without ignoring termination signals. */
static void sleep_ms(int millis) {
    struct timespec time = {.tv_sec = millis / 1000,
                            .tv_nsec = (long)(millis % 1000) * 1000000L};
    while (nanosleep(&time, &time) == -1 && errno == EINTR) {
        if (interrupted) break;
    }
}

int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void send_to(Client *client, const char *text) {
    if (client->alive) udp_send(garden.socket_fd, &client->address, text);
}

int worker_connected(int role, int id) {
    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (garden.clients[i].alive && garden.clients[i].role == role &&
            garden.clients[i].id == id) return 1;
    return 0;
}

void send_snapshot(Client *client) {
    char line[256];
    int alive = 0, dry = 0, overwatered = 0, waterings = 0;
    for (int i = 0; i < garden.settings.flower_count; ++i) {
        const Flower *f = &garden.flowers[i];
        waterings += f->watering_count;
        if (f->state == FLOWER_DRY) dry++;
        else if (f->state == FLOWER_DEAD_OVERWATERED) overwatered++;
        else alive++;
    }
    snprintf(line, sizeof(line), "SNAPSHOT tick=%d alive=%d dry=%d overwatered=%d waterings=%d\n",
             garden.tick, alive, dry, overwatered, waterings);
    send_to(client, line);
    for (int i = 0; i < garden.settings.flower_count; ++i) {
        const Flower *f = &garden.flowers[i];
        snprintf(line, sizeof(line), "FLOWER %d state=%s moisture=%d request=%d gardener=%d waterings=%d\n",
                 f->id, flower_state_name(f->state), f->moisture,
                 f->request_active, f->assigned_gardener, f->watering_count);
        send_to(client, line);
    }
    for (int i = 0; i < garden.settings.gardener_count; ++i) {
        const Gardener *g = &garden.gardeners[i];
        snprintf(line, sizeof(line), "GARDENER %d busy=%d flower=%d work_left=%d\n",
                 g->id, g->busy, g->flower_index == NO_FLOWER_INDEX
                 ? 0 : g->flower_index + 1, g->work_left);
        send_to(client, line);
    }
    send_to(client, "END_SNAPSHOT\n");
}

/** @brief Publishes role-specific state and complete observer snapshots. */
static void publish_state(void) {
    char line[256];
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        Client *c = &garden.clients[i];
        if (!c->alive) continue;
        if (c->role == 3) send_snapshot(c);
        else if (c->role == 1) {
            Flower *f = &garden.flowers[c->id - 1];
            snprintf(line, sizeof(line), "STATE tick=%d flower=%d state=%s moisture=%d request=%d\n",
                     garden.tick, f->id, flower_state_name(f->state), f->moisture,
                     f->request_active);
            send_to(c, line);
        } else {
            Gardener *g = &garden.gardeners[c->id - 1];
            snprintf(line, sizeof(line), "STATE tick=%d gardener=%d busy=%d flower=%d\n",
                     garden.tick, g->id, g->busy, g->flower_index + 1);
            send_to(c, line);
        }
    }
}

/** @brief Finds the current endpoint for a numbered worker. */
static Client *find_worker(int role, int id) {
    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (garden.clients[i].alive && garden.clients[i].role == role &&
            garden.clients[i].id == id) return &garden.clients[i];
    return NULL;
}

/** @brief Waits for client activity with a finite timeout. */
static void wait_for_change(int millis) {
    struct timespec limit;
    clock_gettime(CLOCK_REALTIME, &limit);
    limit.tv_nsec += (long)millis * 1000000L;
    limit.tv_sec += limit.tv_nsec / 1000000000L;
    limit.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(&garden.changed, &garden.mutex, &limit);
}

/** @brief Waits until every configured flower and gardener is available. */
static int wait_for_workers(void) {
    pthread_mutex_lock(&garden.mutex);
    while (!interrupted) {
        int ready = 1;
        expire_clients();
        for (int i = 1; i <= garden.settings.flower_count; ++i)
            if (!worker_connected(1, i)) ready = 0;
        for (int i = 1; i <= garden.settings.gardener_count; ++i)
            if (!worker_connected(2, i)) ready = 0;
        if (ready) break;
        wait_for_change(150);
    }
    int ok = !interrupted;
    pthread_mutex_unlock(&garden.mutex);
    return ok;
}

/** @brief Retries a UDP job until its result arrives or the server stops. */
static int run_worker(int role, int index) {
    int id = index + 1;
    int64_t last_sent = 0;
    char job[WORKER_LINE_SIZE];
    pthread_mutex_lock(&garden.mutex);
    while (!interrupted) {
        expire_clients();
        int completed = role == 1 ? garden.flower_step[index] : garden.gardener_step[index];
        if (completed == garden.tick) break;
        Client *client = find_worker(role, id);
        if (!client) {
            last_sent = 0;
            wait_for_change(150);
            continue;
        }
        int64_t now = monotonic_ms();
        if (client->pending_tick != garden.tick || now - last_sent >= RETRY_MS) {
            int ok = role == 1
                ? make_flower_job(job, sizeof(job), garden.tick,
                                  &garden.flowers[index], &garden.settings)
                : make_gardener_job(job, sizeof(job), garden.tick,
                                    &garden.gardeners[index], garden.flowers,
                                    &garden.settings);
            if (!ok) {
                interrupted = 1;
                break;
            }
            client->pending_tick = garden.tick;
            send_to(client, job);
            last_sent = now;
        }
        wait_for_change(120);
    }
    int ok = !interrupted;
    pthread_mutex_unlock(&garden.mutex);
    return ok;
}

/** @brief Coordinates model ticks without executing worker model functions. */
static void *run_ticks(void *unused) {
    (void)unused;
    log_event("Ожидание подключения всех цветов и садовников...\n");
    if (wait_for_workers()) {
        for (int tick = 1; tick <= OBSERVATION_PERIOD && !interrupted; ++tick) {
            pthread_mutex_lock(&garden.mutex);
            garden.tick = tick;
            log_event("Такт %d\n", tick);
            pthread_mutex_unlock(&garden.mutex);
            int ok = 1;
            for (int i = 0; i < garden.settings.flower_count && ok; ++i)
                ok = run_worker(1, i);
            for (int i = 0; i < garden.settings.gardener_count && ok; ++i)
                ok = run_worker(2, i);
            if (!ok) break;
            pthread_mutex_lock(&garden.mutex);
            publish_state();
            int done = all_flowers_inactive(garden.flowers, garden.settings.flower_count);
            pthread_mutex_unlock(&garden.mutex);
            if (done) break;
            sleep_ms(tick_ms);
        }
    }
    pthread_mutex_lock(&garden.mutex);
    garden.finished = 1;
    char finish[80];
    snprintf(finish, sizeof(finish), "FINISH tick=%d\n", garden.tick);
    for (int repeat = 0; repeat < 3; ++repeat)
        for (int i = 0; i < MAX_CLIENTS; ++i)
            if (garden.clients[i].alive) send_to(&garden.clients[i], finish);
    pthread_cond_broadcast(&garden.changed);
    pthread_mutex_unlock(&garden.mutex);
    return NULL;
}

/** @brief Starts the UDP server and reads incoming datagrams. */
int main(int argc, char **argv) {
    int port;
    const char *delay = getenv("SMART_FLOWERS_TICK_MS");
    if (delay && *delay) {
        char *end;
        errno = 0;
        long value = strtol(delay, &end, 10);
        if (errno || *end || value < 10 || value > 10000) {
            fprintf(stderr, "SMART_FLOWERS_TICK_MS must be between 10 and 10000\n");
            return 1;
        }
        tick_ms = (int)value;
    }
    if ((argc != 3 && argc != 4) || !parse_port(argc > 2 ? argv[2] : NULL, &port)) {
        fprintf(stderr, "Usage: %s <bind_ip> <port> [settings.cfg]\n", argv[0]);
        return 1;
    }
    int ok = argc == 4 ? read_settings_from_file(argv[3], &garden.settings)
                       : read_settings(&garden.settings);
    if (!ok || !validate_settings(&garden.settings)) return 1;
    int fd = create_udp_server(argv[1], port);
    if (fd < 0) {
        perror("Cannot start UDP server");
        return 1;
    }
    garden.socket_fd = fd;
    struct sigaction action = {0};
    action.sa_handler = stop_handler;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    for (int i = 0; i < garden.settings.flower_count; ++i)
        init_flower(&garden.flowers[i], i + 1, INITIAL_MOISTURE,
                    garden.settings.drying_rates[i]);
    for (int i = 0; i < garden.settings.gardener_count; ++i)
        init_gardener(&garden.gardeners[i], i + 1, garden.settings.gardener_speed);
    logger_init(DEFAULT_LOG_FILE);
    print_settings(&garden.settings);
    log_event("UDP server listening on %s:%d\n", argv[1], port);
    pthread_t ticks;
    if (pthread_create(&ticks, NULL, run_ticks, NULL) != 0) {
        close(fd);
        logger_close();
        return 1;
    }
    while (!interrupted) {
        pthread_mutex_lock(&garden.mutex);
        int done = garden.finished;
        pthread_mutex_unlock(&garden.mutex);
        if (done) break;
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int ready = poll(&pfd, 1, 80);
        if (ready > 0 && (pfd.revents & POLLIN)) {
            char data[WORKER_LINE_SIZE];
            struct sockaddr_in address;
            int n = udp_receive(fd, &address, data, sizeof(data));
            if (n > 0) receive_client_message(&address, data);
        }
        if (ready < 0 && errno != EINTR) break;
    }
    interrupted = 1;
    pthread_join(ticks, NULL);
    close(fd);
    print_final_statistics(garden.flowers, garden.settings.flower_count, garden.tick);
    logger_close();
    return 0;
}
