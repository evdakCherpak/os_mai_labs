#include "commands.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int32_t parse_float(const char* text, float32_t* value) {
    char* end = NULL;
    errno = 0;
    float32_t parsed = strtof(text, &end);
    if (errno != 0 || end == text || *end != '\0' || !isfinite(parsed)) {
        return -1;
    }
    *value = parsed;
    return 0;
}

static int32_t parse_integer(const char* text, int32_t* value) {
    char* end = NULL;
    errno = 0;
    intmax_t parsed = strtoimax(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        parsed < INT32_MIN || parsed > INT32_MAX) {
        return -1;
    }
    *value = (int32_t)parsed;
    return 0;
}

static int32_t calculate_derivative(const contracts_t* contracts, char* arguments[]) {
    float32_t point = 0.0f;
    float32_t step = 0.0f;
    if (parse_float(arguments[0], &point) != 0 ||
        parse_float(arguments[1], &step) != 0 || step == 0.0f) {
        fprintf(stderr, "Expected finite a and nonzero delta\n");
        return -1;
    }

    errno = 0;
    float32_t value = contracts->derivative(point, step);
    if (errno != 0 || !isfinite(value)) {
        fprintf(stderr, "Cannot calculate derivative for these arguments\n");
        return -1;
    }
    if (printf("%.9g\n", value) < 0) {
        perror("write result");
        return -1;
    }
    return 0;
}

static int32_t count_primes(const contracts_t* contracts, char* arguments[]) {
    int32_t first = 0;
    int32_t last = 0;
    if (parse_integer(arguments[0], &first) != 0 || parse_integer(arguments[1], &last) != 0 ||
        first < 1 || last < first) {
        fprintf(stderr, "Expected integers 1 <= a <= b <= INT32_MAX\n");
        return -1;
    }

    errno = 0;
    int32_t cnt = contracts->prime_count(first, last);
    if (cnt < 0) {
        perror("prime_count");
        return -1;
    }
    if (printf("%" PRId32 "\n", cnt) < 0) {
        perror("write result");
        return -1;
    }
    return 0;
}

static int32_t execute_command(char* line, contracts_t* contracts,
                               switch_fn switch_library, void* context) {
    char* tokens[4];
    size_t cnt = 0;
    char* state = NULL;
    char* token = strtok_r(line, " \t\r\n\v\f", &state);
    while (token != NULL && cnt < 4) {
        tokens[cnt] = token;
        ++cnt;
        token = strtok_r(NULL, " \t\r\n\v\f", &state);
    }
    if (cnt == 0) {
        return 0;
    }
    if (strcmp(tokens[0], "0") == 0 && cnt == 1) {
        if (switch_library == NULL) {
            fprintf(stderr, "Library switching is available only in runtime\n");
            return -1;
        }
        return switch_library(context, contracts);
    }
    if (strcmp(tokens[0], "1") == 0 && cnt == 3) {
        return calculate_derivative(contracts, tokens + 1);
    }
    if (strcmp(tokens[0], "2") == 0 && cnt == 3) {
        return count_primes(contracts, tokens + 1);
    }
    fprintf(stderr, "Expected: 0, 1 a delta or 2 a b\n");
    return -1;
}

int32_t run_commands(contracts_t* contracts, switch_fn switch_library, void* context) {
    if (isatty(STDIN_FILENO)) {
        fprintf(stderr, "Commands: 1 a delta, 2 a b, EOF to finish\n");
        if (switch_library != NULL) {
            fprintf(stderr, "0 switches the library, initially library 1\n");
        }
    }

    char* line = NULL;
    size_t capacity = 0;
    ssize_t length = 0;
    int32_t status = 0;
    while ((length = getline(&line, &capacity, stdin)) != -1) {
        if (memchr(line, '\0', (size_t)length) != NULL) {
            fprintf(stderr, "Input contains a null byte\n");
            status = 1;
            continue;
        }
        if (execute_command(line, contracts, switch_library, context) != 0) {
            status = 1;
        }
        if (fflush(stdout) == EOF) {
            perror("flush output");
            status = 1;
            break;
        }
    }
    if (!feof(stdin) && length == -1) {
        perror("read command");
        status = 1;
    }
    free(line);
    return status;
}
