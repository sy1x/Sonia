#pragma once
#include <stdbool.h>

static inline bool equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static inline void copy(char *to, const char *from) {
    while ((*to++ = *from++)) {}
}
