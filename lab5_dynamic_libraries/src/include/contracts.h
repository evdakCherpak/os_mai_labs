#ifndef CONTRACTS_H
#define CONTRACTS_H

#include "types.h"

typedef float32_t (*derivative_fn)(float32_t, float32_t);
typedef int32_t (*prime_count_fn)(int32_t, int32_t);

typedef struct {
    derivative_fn derivative;
    prime_count_fn prime_count;
} contracts_t;

float32_t derivative(float32_t a, float32_t delta);
int32_t prime_count(int32_t a, int32_t b);

#endif
