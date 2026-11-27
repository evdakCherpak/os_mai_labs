// Подмены подключаются только к отдельной тестовой сборке master.
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <semaphore.h>

static int should_fail(const char* name, unsigned int count) {
    const char* request = getenv("LAB4_FAIL");
    char point[64];
    snprintf(point, sizeof(point), "%s:%u", name, count);
    return request != NULL && strcmp(request, point) == 0;
}

int test_mkstemp(char* name) {
    static unsigned int count = 0;
    if (should_fail("mkstemp", ++count)) {
        errno = EACCES;
        return -1;
    }
    return mkstemp(name);
}

int test_ftruncate(int fd, off_t size) {
    static unsigned int count = 0;
    if (should_fail("ftruncate", ++count)) {
        errno = ENOSPC;
        return -1;
    }
    return ftruncate(fd, size);
}

void* test_mmap(void* address, size_t size, int prot, int flags, int fd, off_t offset) {
    static unsigned int count = 0;
    if (should_fail("mmap", ++count)) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return mmap(address, size, prot, flags, fd, offset);
}

sem_t* test_sem_open(const char* name, int flags, ...) {
    static unsigned int count = 0;
    if (should_fail("sem_open", ++count)) {
        errno = ENOSPC;
        return SEM_FAILED;
    }
    sem_t* semaphore = SEM_FAILED;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode_t mode = (mode_t)va_arg(args, int);
        unsigned int value = va_arg(args, unsigned int);
        va_end(args);
        semaphore = sem_open(name, flags, mode, value);
    } else {
        semaphore = sem_open(name, flags);
    }
    const char* trace = getenv("LAB4_SEM_TRACE");
    if (semaphore != SEM_FAILED && trace != NULL) {
        FILE* output = fopen(trace, "a");
        if (output == NULL || fprintf(output, "%s\n", name) < 0 || fclose(output) != 0) {
            _exit(125);
        }
    }
    return semaphore;
}

pid_t test_fork(void) {
    static unsigned int count = 0;
    if (should_fail("fork", ++count)) {
        errno = EAGAIN;
        return -1;
    }
    return fork();
}

pid_t test_waitpid(pid_t pid, int* status, int options) {
    static unsigned int count = 0;
    if (should_fail("waitpid", ++count)) {
        errno = EINTR;
        return -1;
    }
    return waitpid(pid, status, options);
}
