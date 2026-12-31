#pragma once

#define SONIA_EXIT       0
#define SONIA_PRINT      1
#define SONIA_KEY        2
#define SONIA_HEAP       3
#define SONIA_OPEN       4
#define SONIA_READ       5
#define SONIA_WRITE      6
#define SONIA_SEEK       7
#define SONIA_CLOSE      8
#define SONIA_CLEAR      9
#define SONIA_POSITION  10
#define SONIA_CELL      11

#define SONIA_KEY_SHIFT_TAP 1
#define SONIA_KEY_TIMED 2
#define SONIA_SHIFT_TAP 265

#define SONIA_READ_ONLY 0
#define SONIA_READ_WRITE 1
#define SONIA_REPLACE 2

#define SONIA_INVALID   -1
#define SONIA_ADDRESS   -2
#define SONIA_UNKNOWN   -3
#define SONIA_MEMORY    -4
#define SONIA_HANDLE    -5
#define SONIA_MISSING   -6
#define SONIA_DENIED    -7
#define SONIA_IO        -8
#define SONIA_FULL      -9

#define SONIA_ARGUMENT  12
#define SONIA_PATH      13
#define SONIA_LIST      14
#define SONIA_MKDIR     15
#define SONIA_REMOVE    16
#define SONIA_MOVE      17
#define SONIA_SAVE      18
#define SONIA_LAUNCH    19
#define SONIA_ROWS      20
#define SONIA_COPY      21
#define SONIA_STAT      22
#define SONIA_COLUMNS   23
#define SONIA_DISPLAY   24

#define SONIA_DISPLAY_GET  0
#define SONIA_DISPLAY_MODE 1
#define SONIA_DISPLAY_TEXT 2

#define SONIA_EXISTS   -10
#define SONIA_BUSY     -11
#define SONIA_NOT_DIR  -12
#define SONIA_IS_DIR   -13

#define SONIA_PATH_BYTES 4096
#define SONIA_TEXT_MAX 65534
#define SONIA_FILE 1
#define SONIA_DIRECTORY 2
#define SONIA_PROGRAM 3

#ifndef __ASSEMBLER__
#include <stdint.h>

struct sonia_display {
    uint32_t width, height, size, requested, limit;
};

struct sonia_info {
    uint64_t size, capacity, free_bytes, read_only;
};

struct sonia_entry {
    uint64_t index;
    char name[256];
};

struct sonia_value {
    const char *data;
    uint64_t length;
};
#endif
