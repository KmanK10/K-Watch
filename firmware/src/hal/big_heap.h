#pragma once

#include <stddef.h>

// Memory from PSRAM, or internal RAM if that is full. Plain malloc() gives small blocks internal
// RAM first, but the Bluetooth radio allocates there each time it wakes and aborts the watch when
// it cannot. Use these for anything that is large or comes in large numbers. Release with free().
void *big_malloc(size_t size);
void *big_realloc(void *p, size_t size);
char *big_strdup(const char *s);
