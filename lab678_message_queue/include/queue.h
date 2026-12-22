#ifndef QUEUE_H
#define QUEUE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define QUEUE_MESSAGE 1u
#define QUEUE_INPUT 2u

enum operation {
    PING, STORE, LOOKUP, CONFIGURE, FORGET, HEARTBEAT, ACK, VALUE, MISSING
};

typedef struct {
    size_t count;
    uint64_t hops[sizeof(size_t) * CHAR_BIT];
} Route;

typedef struct {
    Route route;
    Route back;
    uint64_t serial;
    uint64_t token;
    int64_t value;
    enum operation op;
    char key[];
} Packet;

typedef struct Peer Peer;

typedef struct {
    const char *directory;
    uint64_t self;
    void *context;
    void *inbox;
    Peer *peers;
} Queue;

void *resize_array(void *old, size_t count, size_t width);
Packet *packet_new(enum operation op, const char *key);
int64_t now_ms(void);
bool parse_integer(const char *text, int64_t *value);
bool queue_open(Queue *queue, const char *directory, uint64_t self);
void queue_close(Queue *queue);
void queue_forget(Queue *queue, uint64_t token);
bool queue_send(Queue *queue, Packet *packet);
Packet *queue_receive(Queue *queue);
int queue_poll(Queue *queue, long timeout, bool input);
int worker(uint64_t self, const char *directory, pid_t owner);

#endif
