#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "common.h"

static int is_vowel(char symbol) {
    return symbol != '\0' && strchr("aeiouAEIOU", symbol) != NULL;
}

static int filter_blocks(channel_t* channel) {
    char buf[kBlockSize];
    for (;;) {
        if (wait_semaphore(channel->ready) == -1) {
            perror("sem_wait ready");
            return kSlaveSyncFailed;
        }

        size_t len = channel->data->len;
        int done = channel->data->done;
        if (len > sizeof(buf) || (done != 0 && done != 1) || (done && len != 0)) {
            fprintf(stderr, "slave[%d]: invalid mapped block.\n", (int)getpid());
            return kSlaveReadFailed;
        }
        memcpy(buf, channel->data->buf, len);
        // После копирования родитель может заполнять следующий блок
        if (sem_post(channel->free_slot) == -1) {
            perror("sem_post free");
            return kSlaveSyncFailed;
        }
        if (done) {
            return 0;
        }

        size_t filtered = 0;
        for (size_t i = 0; i < len; i++) {
            if (!is_vowel(buf[i])) {
                buf[filtered++] = buf[i];
            }
        }
        if (write_all(STDOUT_FILENO, buf, filtered) != 0) {
            fprintf(stderr, "slave[%d]: write failed: %s\n", (int)getpid(), strerror(errno));
            return kSlaveWriteFailed;
        }
    }
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Usage: slave READY_SEMAPHORE FREE_SEMAPHORE\n");
        return kChildSetupFailed;
    }

    channel_t channel;
    channel_init(&channel);
    int result = kSlaveMappingFailed;
    if (channel_open(&channel, STDIN_FILENO, argv[1], argv[2]) == 0) {
        result = filter_blocks(&channel);
    }
    if (channel_close(&channel) != 0 && result == 0) {
        result = kSlaveMappingFailed;
    }
    return result;
}
