#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "common.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define SLAVE_NAME "slave"

enum { kChildrenCount = 2 };

// Биты кода завершения, могут сочетаться, 0 означает успех
static const unsigned int kErrInput = 0x01U;         // ошибка чтения stdin или имени файла
static const unsigned int kErrSetup = 0x02U;         // ошибка файлов, отображения или fork
static const unsigned int kErrChild1Write = 0x04U;   // ошибка передачи child1
static const unsigned int kErrChild2Write = 0x08U;   // ошибка передачи child2
static const unsigned int kErrChild1Status = 0x10U;  // child1 завершился с ошибкой
static const unsigned int kErrChild2Status = 0x20U;  // child2 завершился с ошибкой

typedef struct {
    const char* label;
    unsigned int write_err;
    unsigned int status_err;
    char filename[PATH_MAX];
    int file_fd;
    channel_t channel;
    int active;
    int status_failed;
    pid_t pid;
} child_t;

static int check_std_fds(void) {
    int all_open = 1;
    for (int fd = 0; fd <= 2; fd++) {
        if (fcntl(fd, F_GETFD) == -1) {
            fprintf(stderr, "Standard descriptor %d is closed.\n", fd);
            all_open = 0;
        }
    }
    if (!all_open) {
        return 1;
    }
    return 0;
}

static int close_fd(int* fd) {
    int result = 0;
    if (*fd != -1) {
        if (close(*fd) == -1) {
            perror("close");
            result = -1;
        }
        *fd = -1;
    }
    return result;
}

static int build_slave_path(const char* argv0, char* path, size_t size) {
    const char* dir = "./";
    int dir_len = 2;
    if (argv0 != NULL) {
        const char* slash = strrchr(argv0, '/');
        if (slash != NULL) {
            dir = argv0;
            dir_len = (int)(slash - argv0 + 1);
        }
    }

    int len = snprintf(path, size, "%.*s%s", dir_len, dir, SLAVE_NAME);
    if (len < 0 || (size_t)len >= size) {
        fprintf(stderr, "Path to the slave program is too long.\n");
        return -1;
    }
    return 0;
}

static int read_filename(const char* label, char* name, size_t size) {
    if (isatty(STDIN_FILENO)) {
        fprintf(stderr, "Enter file name for %s: ", label);
    }

    size_t len = 0;
    for (;;) {
        char symbol = '\0';
        ssize_t bytes_read = read_retry(STDIN_FILENO, &symbol, 1);
        if (bytes_read == -1) {
            perror("Failed to read input");
            return -1;
        }
        if (bytes_read == 0 || symbol == '\n') {
            break;
        }
        if (symbol == '\0') {
            fprintf(stderr, "File name for %s contains a null byte.\n", label);
            return -1;
        }
        if (len + 1 >= size) {
            fprintf(stderr, "File name for %s is too long.\n", label);
            return -1;
        }
        name[len++] = symbol;
    }

    if (len > 0 && name[len - 1] == '\r') {
        len--;
    }
    name[len] = '\0';

    if (len == 0) {
        fprintf(stderr, "No file name for %s.\n", label);
        return -1;
    }
    return 0;
}

static int open_output_file(const char* filename) {
    int fd = -1;
    do {
        fd = open(filename, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    } while (fd == -1 && errno == EINTR);

    if (fd == -1) {
        fprintf(stderr, "Cannot open '%s' for writing: %s\n", filename, strerror(errno));
    }
    return fd;
}

static int is_same_regular_file(int fd1, int fd2) {
    struct stat first;
    struct stat second;
    if (fstat(fd1, &first) == -1 || fstat(fd2, &second) == -1) {
        perror("fstat");
        return -1;
    }
    return S_ISREG(first.st_mode) && first.st_dev == second.st_dev && first.st_ino == second.st_ino;
}

static pid_t spawn_slave(const char* slave_path, const child_t* child) {
    pid_t pid = fork();
    if (pid != 0) {
        return pid;
    }

    if (dup2(child->channel.fd, STDIN_FILENO) == -1 || dup2(child->file_fd, STDOUT_FILENO) == -1) {
        perror("dup2");
        _exit(kChildSetupFailed);
    }

    char* const kArgs[] = {(char*)SLAVE_NAME, (char*)child->channel.ready_name, (char*)child->channel.free_name, NULL};
    execv(slave_path, kArgs);

    fprintf(stderr, "Cannot execute '%s': %s\n", slave_path, strerror(errno));
    _exit(kChildExecFailed);
}

// 0: ребёнок ещё работает; 1: завершился. Ошибка сохраняется в структуре.
static int wait_child(child_t* child, int options) {
    int status = 0;
    pid_t waited = 0;
    do {
        waited = waitpid(child->pid, &status, options);
    } while (waited == -1 && errno == EINTR);

    if (waited == 0) {
        return 0;
    }
    child->pid = -1;
    if (waited == -1) {
        fprintf(stderr, "waitpid for %s failed: %s\n", child->label, strerror(errno));
        child->status_failed = 1;
        return 1;
    }
    if (WIFSIGNALED(status)) {
        fprintf(stderr, "%s was killed by signal %d.\n", child->label, WTERMSIG(status));
        child->status_failed = 1;
        return 1;
    }
    if (!WIFEXITED(status)) {
        fprintf(stderr, "%s did not exit normally.\n", child->label);
        child->status_failed = 1;
        return 1;
    }

    int code = WEXITSTATUS(status);
    if (code != 0) {
        fprintf(stderr, "%s finished with exit code %d.\n", child->label, code);
        child->status_failed = 1;
    }
    return 1;
}

static int wait_free_slot(child_t* child) {
    for (;;) {
        if (child->pid <= 0 || wait_child(child, WNOHANG)) {
            fprintf(stderr, "%s stopped reading its mapping.\n", child->label);
            return -1;
        }
        if (sem_trywait(child->channel.free_slot) == 0) {
            return 0;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno != EAGAIN) {
            perror("sem_trywait free");
            return -1;
        }

        // Короткое ожидание позволяет проверять PID даже при гибели читателя.
        struct timespec delay = {.tv_sec = 0, .tv_nsec = 1000000};
        while (nanosleep(&delay, &delay) == -1) {
            if (errno != EINTR) {
                perror("nanosleep");
                return -1;
            }
        }
    }
}

static int send_block(child_t* child, const char* buf, size_t len, int done) {
    if (wait_free_slot(child) != 0) {
        return -1;
    }
    mapped_data_t* data = child->channel.data;
    if (len != 0) {
        memcpy(data->buf, buf, len);
    }
    data->len = len;
    data->done = done;
    if (sem_post(child->channel.ready) == -1) {
        perror("sem_post ready");
        return -1;
    }
    return 0;
}

static int prepare_output(int fd) {
    struct stat info;
    if (fstat(fd, &info) == -1) {
        perror("fstat output");
        return -1;
    }
    if (S_ISREG(info.st_mode) && ftruncate(fd, 0) == -1) {
        perror("ftruncate output");
        return -1;
    }
    return 0;
}

static unsigned int start_children(child_t children[kChildrenCount], const char* argv0) {
    char slave_path[PATH_MAX];
    if (build_slave_path(argv0, slave_path, sizeof(slave_path)) != 0) {
        return kErrSetup;
    }

    for (int i = 0; i < kChildrenCount; i++) {
        if (read_filename(children[i].label, children[i].filename, sizeof(children[i].filename)) != 0) {
            return kErrInput;
        }
    }

    for (int i = 0; i < kChildrenCount; i++) {
        children[i].file_fd = open_output_file(children[i].filename);
        if (children[i].file_fd == -1) {
            return kErrSetup;
        }
    }

    int same = is_same_regular_file(children[0].file_fd, children[1].file_fd);
    if (same == 1) {
        fprintf(stderr, "Both children cannot write to the same file.\n");
        return kErrInput;
    }
    if (same == -1) {
        return kErrSetup;
    }

    for (int i = 0; i < kChildrenCount; i++) {
        same = is_same_regular_file(children[i].file_fd, STDIN_FILENO);
        if (same == 1) {
            fprintf(stderr, "Output cannot overwrite the input file.\n");
            return kErrInput;
        }
        if (same == -1) {
            return kErrSetup;
        }
    }
    for (int i = 0; i < kChildrenCount; i++) {
        if (prepare_output(children[i].file_fd) != 0 || channel_create(&children[i].channel) != 0) {
            return kErrSetup;
        }
    }

    for (int i = 0; i < kChildrenCount; i++) {
        children[i].pid = spawn_slave(slave_path, &children[i]);
        if (children[i].pid == -1) {
            fprintf(stderr, "fork for %s failed: %s\n", children[i].label, strerror(errno));
            return kErrSetup;
        }
        children[i].active = 1;
        int map_closed = close_fd(&children[i].channel.fd);
        int file_closed = close_fd(&children[i].file_fd);
        if (map_closed != 0 || file_closed != 0) {
            return kErrSetup;
        }
    }
    return 0;
}

static unsigned int forward_lines(child_t children[kChildrenCount]) {
    if (isatty(STDIN_FILENO)) {
        fprintf(stderr, "Enter lines (Ctrl+D to finish):\n");
    }

    char buf[kBlockSize];
    size_t line_index = 0;
    int alive = kChildrenCount;
    unsigned int flags = 0;

    while (alive > 0) {
        ssize_t bytes_read = read_retry(STDIN_FILENO, buf, sizeof(buf));
        if (bytes_read == 0) {
            break;
        }
        if (bytes_read == -1) {
            perror("Failed to read input");
            flags |= kErrInput;
            break;
        }

        char* start = buf;
        char* end = buf + bytes_read;
        while (start < end) {
            char* newline = memchr(start, '\n', (size_t)(end - start));
            char* piece_end = end;
            child_t* dst = &children[line_index % kChildrenCount];
            if (newline != NULL) {
                piece_end = newline + 1;
                line_index = (line_index + 1) % kChildrenCount;
            }

            if (dst->active && send_block(dst, start, (size_t)(piece_end - start), 0) != 0) {
                fprintf(stderr, "Transfer to %s failed; its next lines are dropped.\n", dst->label);
                dst->active = 0;
                alive--;
                flags |= dst->write_err;
            }
            start = piece_end;
        }
    }
    return flags;
}

static unsigned int finish_children(child_t children[kChildrenCount], int abort_work) {
    unsigned int flags = 0;
    for (int i = 0; i < kChildrenCount; i++) {
        child_t* child = &children[i];
        if (!abort_work && child->active && send_block(child, NULL, 0, 1) != 0) {
            child->active = 0;
            flags |= child->write_err;
        }
        if ((abort_work || !child->active) && child->pid > 0) {
            if (kill(child->pid, SIGTERM) == -1 && errno != ESRCH) {
                perror("kill child");
                flags |= kErrSetup;
            }
        }
        if (close_fd(&child->file_fd) != 0) {
            flags |= kErrSetup;
        }
    }

    for (int i = 0; i < kChildrenCount; i++) {
        child_t* child = &children[i];
        if (child->pid > 0) {
            wait_child(child, 0);
        }
        if (child->status_failed) {
            flags |= child->status_err;
        }
        if (channel_close(&child->channel) != 0) {
            flags |= kErrSetup;
        }
    }
    return flags;
}

int main(int argc, char* argv[]) {
    if (check_std_fds() != 0) {
        return (int)kErrSetup;
    }

    child_t children[kChildrenCount] = {
        {
            .label = "child1",
            .write_err = kErrChild1Write,
            .status_err = kErrChild1Status,
            .file_fd = -1,
            .pid = -1,
        },
        {
            .label = "child2",
            .write_err = kErrChild2Write,
            .status_err = kErrChild2Status,
            .file_fd = -1,
            .pid = -1,
        },
    };

    for (int i = 0; i < kChildrenCount; i++) {
        channel_init(&children[i].channel);
    }

    const char* argv0 = NULL;
    if (argc > 0) {
        argv0 = argv[0];
    }
    unsigned int result = start_children(children, argv0);
    if (result == 0) {
        result = forward_lines(children);
    }
    return (int)(result | finish_children(children, (result & (kErrInput | kErrSetup)) != 0));
}
