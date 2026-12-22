#include "queue.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zmq.h>

struct Peer {
    uint64_t token;
    void *socket;
    Peer *next;
};

void *resize_array(void *old, size_t count, size_t width) {
    void *memory = count <= SIZE_MAX / width ? realloc(old, count * width) : NULL;
    if (!memory) {
        fputs("Error: Out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    return memory;
}

int64_t now_ms(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

bool parse_integer(const char *text, int64_t *value) {
    if (!text || (*text != '-' && (*text < '0' || *text > '9'))) return false;
    char *end;
    errno = 0;
    intmax_t n = strtoimax(text, &end, 10);
    if (errno || end == text || *end || n < INT64_MIN || n > INT64_MAX) return false;
    *value = (int64_t)n;
    return true;
}

Packet *packet_new(enum operation op, const char *key) {
    size_t size = strlen(key) + 1;
    Packet *packet = resize_array(NULL, sizeof(Packet) + size, 1);
    memset(packet, 0, sizeof(Packet));
    packet->op = op;
    memcpy(packet->key, key, size);
    return packet;
}

static bool endpoint(char *path, size_t size, const char *directory, uint64_t token) {
    int n = snprintf(path, size, "ipc://%s/%" PRIu64, directory, token);
    return n >= 0 && (size_t)n < size;
}

bool queue_open(Queue *q, const char *directory, uint64_t self) {
    *q = (Queue){.directory = directory, .self = self, .context = zmq_ctx_new()};
    if (q->context) q->inbox = zmq_socket(q->context, ZMQ_PULL);
    char path[128];
    if (q->inbox && endpoint(path, sizeof path, directory, self) &&
        zmq_bind(q->inbox, path) == 0) return true;
    queue_close(q);
    return false;
}

void queue_forget(Queue *q, uint64_t token) {
    for (Peer **link = &q->peers; *link; link = &(*link)->next) {
        Peer *peer = *link;
        if (peer->token == token) {
            *link = peer->next;
            zmq_close(peer->socket);
            free(peer);
            return;
        }
    }
}

void queue_close(Queue *q) {
    while (q->peers) queue_forget(q, q->peers->token);
    if (q->inbox) zmq_close(q->inbox);
    if (q->context) zmq_ctx_term(q->context);
}

static void *outbox(Queue *q, uint64_t token) {
    for (Peer *peer = q->peers; peer; peer = peer->next)
        if (peer->token == token) return peer->socket;
    char path[128];
    if (!endpoint(path, sizeof path, q->directory, token)) return NULL;
    void *socket = zmq_socket(q->context, ZMQ_PUSH);
    if (!socket) return NULL;
    int linger = 0;
    if (zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof linger) ||
        zmq_connect(socket, path)) {
        zmq_close(socket);
        return NULL;
    }
    Peer *peer = resize_array(NULL, 1, sizeof *peer);
    *peer = (Peer){token, socket, q->peers};
    q->peers = peer;
    return socket;
}

bool queue_send(Queue *q, Packet *p) {
    if (!p->route.count || p->back.count >= sizeof p->back.hops / sizeof(uint64_t)) return false;
    void *socket = outbox(q, p->route.hops[--p->route.count]);
    p->back.hops[p->back.count++] = q->self;
    size_t length = offsetof(Packet, key) + strlen(p->key) + 1;
    return socket && zmq_send(socket, p, length, ZMQ_DONTWAIT) >= 0;
}

Packet *queue_receive(Queue *q) {
    zmq_msg_t msg;
    zmq_msg_init(&msg);
    Packet *p = NULL;
    if (zmq_msg_recv(&msg, q->inbox, ZMQ_DONTWAIT) >= 0) {
        size_t length = zmq_msg_size(&msg);
        const char *data = zmq_msg_data(&msg);
        if (length > offsetof(Packet, key) && data[length - 1] == 0) {
            p = resize_array(NULL, length < sizeof *p ? sizeof *p : length, 1);
            memcpy(p, data, length);
            size_t limit = sizeof p->route.hops / sizeof(uint64_t);
            if (p->route.count > limit || p->back.count > limit) {
                free(p);
                p = NULL;
            }
        }
    }
    zmq_msg_close(&msg);
    return p;
}

int queue_poll(Queue *q, long timeout, bool input) {
    zmq_pollitem_t items[] = {{q->inbox, 0, ZMQ_POLLIN, 0}, {NULL, 0, ZMQ_POLLIN, 0}};
    if (zmq_poll(items, input ? 2 : 1, timeout) < 0) return errno == EINTR ? 0 : -1;
    unsigned events = items[0].revents ? QUEUE_MESSAGE : 0u;
    if (input && items[1].revents) events |= QUEUE_INPUT;
    return (int)events;
}
