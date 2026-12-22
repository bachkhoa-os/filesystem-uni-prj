#include "io_exact.h"

#include <errno.h>
#include <limits.h>
#include <unistd.h>

_Static_assert(sizeof(off_t) >= sizeof(int64_t), "image offsets require 64-bit off_t");

bool u64_add(uint64_t left, uint64_t right, uint64_t *result)
{
    if (right > UINT64_MAX - left)
        return false;
    *result = left + right;
    return true;
}

bool u64_mul(uint64_t left, uint64_t right, uint64_t *result)
{
    if (left != 0 && right > UINT64_MAX / left)
        return false;
    *result = left * right;
    return true;
}

int pread_exact(int fd, void *buffer, size_t length, uint64_t offset, uint64_t limit)
{
    uint64_t end;
    if (!u64_add(offset, length, &end) || end > limit || end > INT64_MAX) {
        errno = ERANGE;
        return -1;
    }

    unsigned char *bytes = buffer;
    while (length != 0) {
        size_t chunk = length > SSIZE_MAX ? SSIZE_MAX : length;
        ssize_t n = pread(fd, bytes, chunk, (off_t)offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (n == 0)
                errno = EIO;
            return -1;
        }
        offset += (size_t)n;
        bytes += n;
        length -= (size_t)n;
    }
    return 0;
}
