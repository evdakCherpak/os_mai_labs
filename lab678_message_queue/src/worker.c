#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "queue.h"

typedef struct {
    char* key;
    int64_t value;
} Entry;

typedef struct {
    Entry* entries;
    size_t count;
    size_t capacity;
} Dictionary;

static void access_key(Dictionary* dict, Packet* p) {
    size_t first = 0, last = dict->count;
    while (first < last) {
        size_t middle = first + (last - first) / 2;
        if (strcmp(dict->entries[middle].key, p->key) < 0) {
            first = middle + 1;
        } else {
            last = middle;
        }
    }
    bool found = first < dict->count && strcmp(dict->entries[first].key, p->key) == 0;
    if (p->op == LOOKUP) {
        p->op = found ? VALUE : MISSING;
        if (found) {
            p->value = dict->entries[first].value;
        }
        return;
    }
    if (!found) {
        if (dict->count == dict->capacity) {
            dict->capacity = dict->capacity ? 2 * dict->capacity : 8;
            dict->entries = resize_array(dict->entries, dict->capacity, sizeof(Entry));
        }
        memmove(dict->entries + first + 1, dict->entries + first, (dict->count - first) * sizeof(Entry));
        dict->entries[first].key = resize_array(NULL, strlen(p->key) + 1, 1);
        strcpy(dict->entries[first].key, p->key);
        ++dict->count;
    }
    dict->entries[first].value = p->value;
    p->op = ACK;
}

typedef struct {
    Route upstream;
    int64_t period;
    int64_t next;
    uint64_t version;
} Heartbeat;

static void handle_packet(Queue* queue, Dictionary* dictionary, Heartbeat* heartbeat, Packet* p) {
    if (p->route.count) {
        queue_send(queue, p);
        return;
    }
    switch (p->op) {
        case CONFIGURE:
            if (p->token > heartbeat->version) {
                heartbeat->version = p->token;
                heartbeat->upstream = p->back;
                heartbeat->period = p->value;
                heartbeat->next = now_ms();
            }
            return;
        case FORGET:
            queue_forget(queue, p->token);
            return;
        case STORE:
        case LOOKUP:
            access_key(dictionary, p);
            break;
        default:
            p->op = ACK;
            break;
    }
    p->route = p->back;
    p->back.count = 0;
    queue_send(queue, p);
}

static void send_heartbeat_if_due(Queue* queue, Heartbeat* heartbeat) {
    if (!heartbeat->period || now_ms() < heartbeat->next) {
        return;
    }
    Packet* beat = packet_new(HEARTBEAT, "");
    beat->route = heartbeat->upstream;
    beat->token = queue->self;
    queue_send(queue, beat);
    free(beat);
    heartbeat->next = now_ms() + heartbeat->period;
}

int worker(uint64_t self, const char* directory, pid_t owner) {
    Queue queue;
    if (!queue_open(&queue, directory, self)) {
        fputs("Error: Cannot open message queue\n", stderr);
        return 1;
    }
    Dictionary dictionary = {0};
    Heartbeat heartbeat = {0};
    int status = 0;
    while (getppid() == owner) {
        int64_t delay = heartbeat.period ? heartbeat.next - now_ms() : 100;
        if (queue_poll(&queue, delay < 0 ? 0 : delay > 100 ? 100 : (long)delay, false) < 0) {
            status = 1;
            break;
        }
        Packet* p = queue_receive(&queue);
        if (p) {
            handle_packet(&queue, &dictionary, &heartbeat, p);
            free(p);
        }
        send_heartbeat_if_due(&queue, &heartbeat);
    }
    for (size_t i = 0; i < dictionary.count; ++i) {
        free(dictionary.entries[i].key);
    }
    free(dictionary.entries);
    queue_close(&queue);
    return status;
}
