#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

size_t video_probe(uintptr_t physical, size_t visible);
bool video_mode(unsigned width, unsigned height);
