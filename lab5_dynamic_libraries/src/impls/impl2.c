#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#include "contracts.h"

float32_t derivative(float32_t a, float32_t delta) {
    if (!isfinite(a) || !isfinite(delta) || delta == 0.0f) {
        errno = EDOM;
        return NAN;
    }

    float64_t point = a;
    float64_t step = delta;
    if (point + step == point || point - step == point) {
        errno = ERANGE;
        return NAN;
    }

    float64_t diff = cos(point + step) - cos(point - step);
    return (float32_t)(diff / (2.0 * step));
}

int32_t prime_count(int32_t a, int32_t b) {
    if (a < 1 || b < a) {
        errno = EDOM;
        return -1;
    }

    if ((uintmax_t)b >= (uintmax_t)SIZE_MAX) {
        errno = ENOMEM;
        return -1;
    }
    size_t size = (size_t)b + 1;
    uint8_t* sieve = calloc(size, sizeof(*sieve));
    if (sieve == NULL) {
        errno = ENOMEM;
        return -1;
    }

    sieve[0] = 1;
    sieve[1] = 1;
    for (int32_t prime = 2; prime <= b / prime; ++prime) {
        if (sieve[prime]) {
            continue;
        }
        for (int32_t multiple = prime * prime;; multiple += prime) {
            sieve[multiple] = 1;
            if (multiple > b - prime) {
                break;
            }
        }
    }

    int32_t cnt = 0;
    for (int32_t num = a;; ++num) {
        if (!sieve[num]) {
            ++cnt;
        }
        if (num == b) {
            break;
        }
    }
    free(sieve);
    return cnt;
}
