#include "extinspect.h"

#include <errno.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

enum { BATCH_SIZE = 32 };

static int append_hole(struct file_mapping *mapping, uint64_t start, uint64_t end)
{
    if (start == end)
        return 0;
    return append_range(mapping, (struct map_range) {
        .logical = start, .length = end - start, .kind = MAP_HOLE,
    });
}

static enum map_kind extent_kind(uint32_t flags)
{
    if (flags & (FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC))
        return MAP_UNKNOWN;
    if (flags & FIEMAP_EXTENT_UNWRITTEN)
        return MAP_UNWRITTEN;
    return MAP_DATA;
}

static int collect_ranges(int fd, uint64_t size, struct file_mapping *mapping)
{
    const size_t buffer_size = sizeof(struct fiemap) + BATCH_SIZE * sizeof(struct fiemap_extent);
    struct fiemap *batch = malloc(buffer_size);
    if (batch == NULL)
        return ENOMEM;

    uint64_t next = 0;
    int error = 0;
    while (next < size) {
        memset(batch, 0, buffer_size);
        batch->fm_start = next;
        batch->fm_length = size - next;
        batch->fm_extent_count = BATCH_SIZE;
        int result;
        do {
            result = ioctl(fd, FS_IOC_FIEMAP, batch);
        } while (result < 0 && errno == EINTR);
        if (result < 0) {
            error = errno;
            if (next == 0 && (error == ENOTTY || error == EOPNOTSUPP))
                mapping->status = MAPPING_UNAVAILABLE;
            break;
        }

        if (batch->fm_mapped_extents > BATCH_SIZE) {
            error = EPROTO;
            break;
        }
        if (batch->fm_mapped_extents == 0)
            break;

        for (uint32_t i = 0; i < batch->fm_mapped_extents; ++i) {
            const struct fiemap_extent *extent = &batch->fm_extents[i];
            const uint64_t logical = extent->fe_logical;
            const uint64_t length = extent->fe_length;
            const uint32_t flags = extent->fe_flags;
            const enum map_kind kind = extent_kind(flags);
            if (logical < next || logical >= size || length == 0 ||
                length > UINT64_MAX - logical ||
                (kind != MAP_UNKNOWN && length > UINT64_MAX - extent->fe_physical) ||
                ((flags & FIEMAP_EXTENT_LAST) && i + 1 != batch->fm_mapped_extents)) {
                error = EPROTO;
                break;
            }

            error = append_hole(mapping, next, logical);
            if (error != 0)
                break;
            next = logical + length;
            error = append_range(mapping, (struct map_range) {
                .logical = logical, .length = (next < size ? next : size) - logical,
                .physical = extent->fe_physical, .flags = flags, .kind = kind,
            });
            if (error != 0)
                break;
        }
        if (error != 0 || (batch->fm_extents[batch->fm_mapped_extents - 1].fe_flags & FIEMAP_EXTENT_LAST))
            break;
    }

    if (error == 0 && next < size)
        error = append_hole(mapping, next, size);
    free(batch);
    return error;
}

void read_live_mapping(int fd, const struct file_meta *meta, struct file_mapping *mapping)
{
    *mapping = (struct file_mapping) {.status = MAPPING_COMPLETE};
    if (!(meta->mask & STATX_SIZE)) {
        mapping->status = MAPPING_UNAVAILABLE;
        mapping->error = ENODATA;
    } else if (meta->size == 0) {
        mapping->status = MAPPING_EMPTY;
    } else {
        mapping->error = collect_ranges(fd, meta->size, mapping);
        if (mapping->error != 0) {
            if (mapping->status != MAPPING_UNAVAILABLE)
                mapping->status = MAPPING_FAILED;
            free(mapping->ranges);
            mapping->ranges = NULL;
            mapping->count = 0;
            mapping->capacity = 0;
        }
    }
}
