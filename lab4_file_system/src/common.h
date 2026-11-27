#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include <sys/types.h>

#include <semaphore.h>

enum {
    kBlockSize = 4096,
    kNameSize = 32,
};

// Коды завершения дочернего процесса, не дошедшего до main() программы slave
enum {
    kChildSetupFailed = 126,
    kChildExecFailed = 127,
};

// Коды завершения программы slave
enum {
    kSlaveReadFailed = 1,
    kSlaveWriteFailed = 2,
    kSlaveMappingFailed = 3,
    kSlaveSyncFailed = 4,
};

typedef struct {
    size_t len;
    int done;
    char buf[kBlockSize];
} mapped_data_t;

typedef struct {
    int fd;
    mapped_data_t* data;
    sem_t* ready;
    sem_t* free_slot;
    char ready_name[kNameSize];
    char free_name[kNameSize];
    char map_name[kNameSize];
    int owner;
} channel_t;

void channel_init(channel_t* channel);

int channel_create(channel_t* channel);

int channel_open(channel_t* channel, int fd, const char* ready_name, const char* free_name);

int channel_close(channel_t* channel);

int wait_semaphore(sem_t* semaphore);

ssize_t read_retry(int fd, void* buf, size_t len);

int write_all(int fd, const void* buf, size_t len);

#endif
