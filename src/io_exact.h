#ifndef EXTINSPECT_IO_EXACT_H
#define EXTINSPECT_IO_EXACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool u64_add(uint64_t left, uint64_t right, uint64_t *result);
bool u64_mul(uint64_t left, uint64_t right, uint64_t *result);
int pread_exact(int fd, void *buffer, size_t length, uint64_t offset, uint64_t limit);

#endif
