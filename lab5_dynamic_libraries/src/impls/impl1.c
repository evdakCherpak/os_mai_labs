#include "contracts.h"

#include <errno.h>
#include <math.h>
#include <stdbool.h>

float32_t derivative(float32_t a, float32_t delta) {
    if (!isfinite(a) || !isfinite(delta) || delta == 0.0f) {
        errno = EDOM;
        return NAN;
    }

    float64_t point = a;
    float64_t step = delta;
    if (point + step == point) {
        errno = ERANGE;
        return NAN;
    }

    float64_t diff = cos(point + step) - cos(point);
    return (float32_t)(diff / step);
}

static bool is_prime(int32_t num) {
    if (num < 2) {
        return false;
    }
    for (int32_t div = 2; div < num; ++div) {
        if (num % div == 0) {
            return false;
        }
    }
    return true;
}

int32_t prime_count(int32_t a, int32_t b) {
    if (a < 1 || b < a) {
        errno = EDOM;
        return -1;
    }

    int32_t cnt = 0;
    for (int32_t num = a; ; ++num) {
        cnt += is_prime(num);
        if (num == b) {
            break;
        }
    }
    return cnt;
}
