#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <spawn.h>

#include "queue.h"

extern char** environ;

typedef struct {
    int64_t id;
    uint64_t token;
    pid_t pid;
    int64_t last;
    bool warned;
    bool active;
} Node;

typedef struct Request {
    uint64_t serial;
    int64_t id;
    int64_t deadline;
    struct Request* next;
} Request;

static char directory[] = "/tmp/mai678-XXXXXX";
static char* program;
static Queue queue;
static Node* nodes;
static size_t count, capacity;
static uint64_t next_token, next_serial, configuration, awaited;
static int64_t period;
static Request* pending;
static volatile sig_atomic_t stopping;
static bool poll_failed;

static void stop(int signum) {
    (void)signum;
    stopping = 1;
}

static void reap(Node* node, bool terminate) {
    if (node->pid <= 0) {
        return;
    }
    if (terminate) {
        kill(node->pid, SIGKILL);
    }
    pid_t result;
    do {
        result = waitpid(node->pid, NULL, terminate ? 0 : WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (result > 0 || (result < 0 && errno == ECHILD)) {
        node->pid = -1;
    }
}

static void unlink_endpoint(uint64_t token) {
    char path[96];
    snprintf(path, sizeof path, "%s/%" PRIu64, directory, token);
    unlink(path);
}

static void cleanup(void) {
    for (size_t i = 0; i < count; ++i) {
        reap(&nodes[i], true);
        unlink_endpoint(nodes[i].token);
    }
    free(nodes);
    while (pending) {
        Request* next = pending->next;
        free(pending);
        pending = next;
    }
    queue_close(&queue);
    unlink_endpoint(0);
    rmdir(directory);
}

static Route path_to(size_t index) {
    Route route = {0};
    size_t position = index + 1, level = 1;
    while (level <= position / 2) {
        level *= 2;
    }
    for (;;) {
        route.hops[route.count++] = nodes[position - 1].token;
        if (level == 1) {
            return route;
        }
        level /= 2;
        position = level + position % level;
    }
}

static void accept_packet(const Packet* p) {
    if (p->op == HEARTBEAT) {
        for (size_t i = 0; i < count; ++i) {
            if (nodes[i].token == p->token) {
                nodes[i].last = now_ms();
                nodes[i].warned = false;
                break;
            }
        }
        return;
    }
    if (p->serial == awaited && p->op == ACK) {
        awaited = 0;
        return;
    }
    for (Request** link = &pending; *link; link = &(*link)->next) {
        Request* r = *link;
        if (r->serial != p->serial) {
            continue;
        }
        if (p->op == VALUE) {
            printf("Ok:%" PRId64 ": %" PRId64 "\n", r->id, p->value);
        } else if (p->op == MISSING) {
            printf("Ok:%" PRId64 ": '%s' not found\n", r->id, p->key);
        } else {
            printf("Ok:%" PRId64 "\n", r->id);
        }
        *link = r->next;
        free(r);
        break;
    }
}

static void tick(void) {
    for (size_t i = 0; i < 256; ++i) {
        Packet* p = queue_receive(&queue);
        if (!p) {
            break;
        }
        accept_packet(p);
        free(p);
    }
    int64_t now = now_ms();
    Request** link = &pending;
    while (*link) {
        Request* r = *link;
        if (r->deadline <= now) {
            printf("Error:%" PRId64 ": Node is unavailable\n", r->id);
            *link = r->next;
            free(r);
        } else {
            link = &r->next;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        Node* n = &nodes[i];
        reap(n, false);
        if (n->active && period && !n->warned && now - n->last >= 4 * period) {
            printf("Heartbit: node %" PRId64 " is unavailable now\n", n->id);
            n->warned = true;
        }
    }
}

static int poll_events(bool input) {
    long timeout = period && period < 50 ? (long)period : 50;
    int events = queue_poll(&queue, timeout, input);
    if (events < 0) {
        fputs("Error: Cannot poll message queue\n", stderr);
        poll_failed = true;
        stopping = 1;
    }
    tick();
    return events;
}

static void drain(void) {
    while (pending && !stopping) {
        poll_events(false);
    }
}

static bool ping(size_t index) {
    Packet* p = packet_new(PING, "");
    p->route = path_to(index);
    p->serial = ++next_serial;
    awaited = p->serial;
    bool sent = queue_send(&queue, p);
    free(p);
    int64_t deadline = now_ms() + 1500;
    while (sent && awaited && !stopping && now_ms() < deadline) {
        poll_events(false);
    }
    bool ok = sent && !awaited;
    awaited = 0;
    return ok;
}

static void send_configuration(Route route) {
    Packet* p = packet_new(CONFIGURE, "");
    p->route = route;
    p->token = ++configuration;
    p->value = period;
    queue_send(&queue, p);
    free(p);
}

static void start_heartbit(size_t index) {
    nodes[index].last = now_ms();
    nodes[index].warned = false;
    send_configuration(path_to(index));
}

static void create_node(int64_t id) {
    if (count == capacity) {
        capacity = capacity ? 2 * capacity : 8;
        nodes = resize_array(nodes, capacity, sizeof *nodes);
    }
    uint64_t token = ++next_token;
    char address[32], owner[32];
    snprintf(address, sizeof address, "%" PRIu64, token);
    snprintf(owner, sizeof owner, "%jd", (intmax_t)getpid());
    char* args[] = {program, "--worker", directory, address, owner, NULL};
    pid_t pid;
    if (posix_spawnp(&pid, program, NULL, NULL, args, environ)) {
        puts("Error: Cannot start worker");
        return;
    }
    size_t index = count++;
    nodes[index] = (Node){.id = id, .token = token, .pid = pid, .last = now_ms()};
    if (!ping(index)) {
        reap(&nodes[index], true);
        --count;
        queue_forget(&queue, token);
        unlink_endpoint(token);
        puts(count ? "Error: Parent is unavailable" : "Error: Cannot start worker");
        return;
    }
    nodes[index].active = true;
    if (period) {
        start_heartbit(index);
    }
    printf("Ok: %jd\n", (intmax_t)pid);
}

static void remove_node(size_t index) {
    drain();
    if (!ping(index)) {
        puts("Error: Node is unavailable");
        return;
    }
    uint64_t retired = nodes[index].token;
    reap(&nodes[index], true);
    nodes[index] = nodes[--count];
    size_t alive = 0;
    for (size_t i = 0; i < count; ++i) {
        if (nodes[i].pid > 0) {
            Node displaced = nodes[alive];
            nodes[alive++] = nodes[i];
            nodes[i] = displaced;
        }
    }
    queue_forget(&queue, retired);
    unlink_endpoint(retired);
    for (size_t i = 0; i < count; ++i) {
        Route route = path_to(i);
        Packet* p = packet_new(FORGET, "");
        p->route = route;
        p->token = retired;
        queue_send(&queue, p);
        free(p);
        send_configuration(route);
    }
    puts("Ok");
}

static void execute(size_t index, const char* key, bool store, int64_t value) {
    Packet* p = packet_new(store ? STORE : LOOKUP, key);
    p->route = path_to(index);
    p->serial = ++next_serial;
    p->value = value;
    if (queue_send(&queue, p)) {
        Request* r = resize_array(NULL, 1, sizeof *r);
        *r = (Request){p->serial, nodes[index].id, now_ms() + 1500, pending};
        pending = r;
    } else {
        printf("Error:%" PRId64 ": Node is unavailable\n", nodes[index].id);
    }
    free(p);
}

static void set_heartbit(int64_t interval) {
    if (interval <= 0 || interval > INT64_MAX / 4) {
        puts("Error: Invalid interval");
        return;
    }
    period = interval;
    for (size_t i = 0; i < count; ++i) {
        start_heartbit(i);
    }
    puts("Ok");
}

static void exec_command(size_t index, char** words, size_t n) {
    const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    int64_t value = 0;
    if ((n != 3 && n != 4) || words[2][strspn(words[2], alphabet)] || (n == 4 && !parse_integer(words[3], &value))) {
        printf("Error:%" PRId64 ": Invalid arguments\n", nodes[index].id);
        return;
    }
    execute(index, words[2], n == 4, value);
}

static void node_command(int64_t id, char** words, size_t n) {
    const char* op = words[0];
    size_t index = 0;
    while (index < count && nodes[index].id != id) {
        ++index;
    }
    if (strcmp(op, "create") == 0 && (n == 2 || n == 3)) {
        if (index == count) {
            create_node(id);
        } else {
            puts("Error: Already exists");
        }
    } else if ((strcmp(op, "remove") == 0 || strcmp(op, "ping") == 0) && n == 2) {
        if (index == count) {
            puts("Error: Not found");
        } else if (strcmp(op, "remove") == 0) {
            remove_node(index);
        } else {
            puts(ping(index) ? "Ok: 1" : "Ok: 0");
        }
    } else if (strcmp(op, "exec") == 0) {
        if (index == count) {
            printf("Error:%" PRId64 ": Not found\n", id);
        } else {
            exec_command(index, words, n);
        }
    } else {
        puts("Error: Invalid command");
    }
}

static void command(char* line) {
    char *words[5], *state = NULL;
    size_t n = 0;
    const char* spaces = " \t\r\n\v\f";
    for (char* w = strtok_r(line, spaces, &state); w && n < 5; w = strtok_r(NULL, spaces, &state)) {
        words[n++] = w;
    }
    if (!n) {
        return;
    }
    if (strcmp(words[0], "exit") == 0 && n == 1) {
        drain();
        stopping = 1;
        return;
    }
    int64_t id;
    if (n < 2 || !parse_integer(words[1], &id)) {
        puts("Error: Invalid command");
    } else if (strcmp(words[0], "heartbit") == 0 && n == 2) {
        set_heartbit(id);
    } else {
        node_command(id, words, n);
    }
}

typedef struct {
    char* data;
    size_t used;
    size_t capacity;
} InputBuffer;

static void consume_input(InputBuffer* input, const char* chunk, size_t size) {
    size_t needed = input->used + size + 1;
    if (needed > input->capacity) {
        input->capacity = needed * 2;
        input->data = resize_array(input->data, input->capacity, 1);
    }
    memcpy(input->data + input->used, chunk, size);
    input->used += size;
    input->data[input->used] = '\0';

    char *start = input->data, *end;
    while (!stopping && (end = strchr(start, '\n')) != NULL) {
        *end = '\0';
        command(start);
        tick();
        start = end + 1;
    }
    input->used -= (size_t)(start - input->data);
    memmove(input->data, start, input->used + 1);
}

static int run(void) {
    InputBuffer input = {0};
    int status = 0;
    while (!stopping) {
        int ready = poll_events(true);
        if (ready < 0 || !((unsigned)ready & QUEUE_INPUT)) {
            continue;
        }
        char chunk[4096];
        ssize_t size = read(STDIN_FILENO, chunk, sizeof chunk);
        if (size < 0 && errno == EINTR) {
            continue;
        }
        if (size < 0) {
            fputs("Error: Cannot read input\n", stderr);
            status = 1;
            break;
        }
        if (!size) {
            if (input.used) {
                command(input.data);
            }
            drain();
            break;
        }
        consume_input(&input, chunk, (size_t)size);
    }
    free(input.data);
    return poll_failed ? 1 : status;
}

int main(int argc, char** argv) {
    if (argc == 5 && strcmp(argv[1], "--worker") == 0) {
        int64_t token, owner;
        if (!parse_integer(argv[3], &token) || token <= 0 || !parse_integer(argv[4], &owner) || owner <= 0 ||
            (pid_t)owner != owner)
        {
            return 1;
        }
        return worker((uint64_t)token, argv[2], (pid_t)owner);
    }
    if (argc != 1) {
        fputs("Error: Invalid arguments\n", stderr);
        return 1;
    }
    if (!mkdtemp(directory)) {
        fputs("Error: Cannot create queue directory\n", stderr);
        return 1;
    }
    if (!queue_open(&queue, directory, 0)) {
        fputs("Error: Cannot open message queue\n", stderr);
        rmdir(directory);
        return 1;
    }
    atexit(cleanup);
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    setvbuf(stdout, NULL, _IOLBF, 0);
    program = argv[0];
    return run();
}
