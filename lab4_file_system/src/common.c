#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

void channel_init(channel_t* channel) {
    *channel = (channel_t){
        .fd = -1,
        .data = MAP_FAILED,
        .ready = SEM_FAILED,
        .free_slot = SEM_FAILED,
    };
}

static int map_channel(channel_t* channel) {
    channel->data = mmap(NULL, sizeof(mapped_data_t), PROT_READ | PROT_WRITE, MAP_SHARED, channel->fd, 0);
    if (channel->data == MAP_FAILED) {
        perror("mmap");
        return -1;
    }
    return 0;
}

int channel_create(channel_t* channel) {
    strcpy(channel->map_name, ".lab4-map-XXXXXX");
    channel->fd = mkstemp(channel->map_name);
    if (channel->fd == -1) {
        channel->map_name[0] = '\0';
        perror("mkstemp");
        return -1;
    }

    const char* suffix = channel->map_name + strlen(channel->map_name) - 6;
    int ready_len = snprintf(channel->ready_name, kNameSize, "/mai4-%ld-%s-r", (long)getpid(), suffix);
    int free_len = snprintf(channel->free_name, kNameSize, "/mai4-%ld-%s-f", (long)getpid(), suffix);
    if (ready_len < 0 || ready_len >= kNameSize || free_len < 0 || free_len >= kNameSize) {
        fprintf(stderr, "Semaphore name is too long.\n");
        return -1;
    }

    if (unlink(channel->map_name) == -1) {
        perror("unlink mapping");
        return -1;
    }
    channel->map_name[0] = '\0';

    if (fcntl(channel->fd, F_SETFD, FD_CLOEXEC) == -1 || ftruncate(channel->fd, (off_t)sizeof(mapped_data_t)) == -1) {
        perror("prepare mapping");
        return -1;
    }
    if (map_channel(channel) != 0) {
        return -1;
    }
    channel->data->len = 0;
    channel->data->done = 0;

    channel->owner = 1;
    channel->ready = sem_open(channel->ready_name, O_CREAT | O_EXCL, 0600, 0);
    if (channel->ready == SEM_FAILED) {
        perror("sem_open ready");
        return -1;
    }
    channel->free_slot = sem_open(channel->free_name, O_CREAT | O_EXCL, 0600, 1);
    if (channel->free_slot == SEM_FAILED) {
        perror("sem_open free");
        return -1;
    }
    return 0;
}

int channel_open(channel_t* channel, int fd, const char* ready_name, const char* free_name) {
    channel->fd = fd;
    struct stat info;
    if (fstat(fd, &info) == -1) {
        perror("fstat mapping");
        return -1;
    }
    if (!S_ISREG(info.st_mode) || info.st_size != (off_t)sizeof(mapped_data_t)) {
        fprintf(stderr, "Invalid mapping file.\n");
        return -1;
    }
    if (map_channel(channel) != 0) {
        return -1;
    }
    channel->ready = sem_open(ready_name, 0);
    if (channel->ready == SEM_FAILED) {
        perror("sem_open ready");
        return -1;
    }
    channel->free_slot = sem_open(free_name, 0);
    if (channel->free_slot == SEM_FAILED) {
        perror("sem_open free");
        return -1;
    }
    return 0;
}

static int close_semaphore(sem_t** semaphore, const char* name, int owner) {
    if (*semaphore == SEM_FAILED) {
        return 0;
    }
    int result = 0;
    if (owner && sem_unlink(name) == -1) {
        perror("sem_unlink");
        result = -1;
    }
    if (sem_close(*semaphore) == -1) {
        perror("sem_close");
        result = -1;
    }
    *semaphore = SEM_FAILED;
    return result;
}

int channel_close(channel_t* channel) {
    int result = 0;
    if (close_semaphore(&channel->ready, channel->ready_name, channel->owner) != 0) {
        result = -1;
    }
    if (close_semaphore(&channel->free_slot, channel->free_name, channel->owner) != 0) {
        result = -1;
    }
    if (channel->data != MAP_FAILED) {
        if (munmap(channel->data, sizeof(mapped_data_t)) == -1) {
            perror("munmap");
            result = -1;
        }
        channel->data = MAP_FAILED;
    }
    if (channel->fd != -1) {
        if (close(channel->fd) == -1) {
            perror("close mapping");
            result = -1;
        }
        channel->fd = -1;
    }
    if (channel->map_name[0] != '\0') {
        if (unlink(channel->map_name) == -1) {
            perror("unlink mapping");
            result = -1;
        }
        channel->map_name[0] = '\0';
    }
    return result;
}

int wait_semaphore(sem_t* semaphore) {
    int result = 0;
    do {
        result = sem_wait(semaphore);
    } while (result == -1 && errno == EINTR);
    return result;
}

ssize_t read_retry(int fd, void* buf, size_t len) {
    ssize_t bytes_read = 0;
    do {
        bytes_read = read(fd, buf, len);
    } while (bytes_read == -1 && errno == EINTR);
    return bytes_read;
}

int write_all(int fd, const void* buf, size_t len) {
    const char* cursor = buf;
    while (len > 0) {
        ssize_t written = write(fd, cursor, len);
        if (written == 0) {
            errno = EIO;
            return -1;
        }
        if (written == -1) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        cursor += written;
        len -= (size_t)written;
    }
    return 0;
}
