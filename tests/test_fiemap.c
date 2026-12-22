#include "extinspect.h"

#include <assert.h>
#include <errno.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum scenario {
    MULTI_BATCH, GAPS_AND_FLAGS, ALL_HOLE, REACH_EOF, UNSUPPORTED,
    BAD_COUNT, ZERO_LENGTH, OVERLAP, LOGICAL_OVERFLOW, PHYSICAL_OVERFLOW,
    EARLY_LAST, SECOND_ERROR, SECOND_OVERLAP,
};

static enum scenario scenario;
static unsigned int calls;
static uint64_t file_size;

static struct fiemap_extent extent(uint64_t logical, uint64_t physical,
                                  uint64_t length, unsigned int flags)
{
    return (struct fiemap_extent) {
        .fe_logical = logical, .fe_physical = physical,
        .fe_length = length, .fe_flags = flags,
    };
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    struct fiemap *map = va_arg(args, struct fiemap *);
    va_end(args);

    assert(fd == 7 && request == FS_IOC_FIEMAP);
    assert(map->fm_flags == 0 && map->fm_extent_count == 32);
    assert(map->fm_length == file_size - map->fm_start);
    assert(map->fm_start == (calls == 0 ? 0 : scenario == MULTI_BATCH ? 32 : 4));
    ++calls;

    if (scenario == UNSUPPORTED || (scenario == SECOND_ERROR && calls == 2)) {
        errno = scenario == UNSUPPORTED ? EOPNOTSUPP : EIO;
        return -1;
    }

    map->fm_mapped_extents = 1;
    switch (scenario) {
    case MULTI_BATCH:
        if (calls == 1) {
            map->fm_mapped_extents = 32;
            for (unsigned int i = 0; i < 32; ++i)
                map->fm_extents[i] = extent(i, 100 + i, 1, 0);
        } else {
            map->fm_extents[0] = extent(32, 200, 1, FIEMAP_EXTENT_LAST);
        }
        break;
    case GAPS_AND_FLAGS:
        map->fm_mapped_extents = 3;
        map->fm_extents[0] = extent(2, 50, 2, FIEMAP_EXTENT_UNWRITTEN);
        map->fm_extents[1] = extent(6, 0, 2, FIEMAP_EXTENT_DELALLOC);
        map->fm_extents[2] = extent(8, UINT64_MAX, 1,
                                   FIEMAP_EXTENT_LAST | FIEMAP_EXTENT_UNKNOWN | 0x80000000U);
        break;
    case ALL_HOLE:
        map->fm_mapped_extents = 0;
        break;
    case REACH_EOF:
        map->fm_extents[0] = extent(0, 50, 16, 0);
        break;
    case BAD_COUNT:
        map->fm_mapped_extents = 33;
        break;
    case ZERO_LENGTH:
        map->fm_extents[0] = extent(0, 50, 0, 0);
        break;
    case OVERLAP:
    case EARLY_LAST:
        map->fm_mapped_extents = 2;
        map->fm_extents[0] = extent(0, 50, 4, scenario == EARLY_LAST ? FIEMAP_EXTENT_LAST : 0);
        map->fm_extents[1] = extent(scenario == OVERLAP ? 3 : 4, 60, 4, 0);
        break;
    case LOGICAL_OVERFLOW:
        map->fm_extents[0] = extent(UINT64_MAX - 3, 50, 4, 0);
        break;
    case PHYSICAL_OVERFLOW:
        map->fm_extents[0] = extent(0, UINT64_MAX - 3, 4, 0);
        break;
    case SECOND_ERROR:
    case SECOND_OVERLAP:
        map->fm_extents[0] = extent(calls == 1 ? 2 : 3, 50, 2, 0);
        break;
    default:
        assert(0);
    }
    return 0;
}

static struct file_mapping mapping_for(enum scenario input, uint64_t size, uint32_t mask)
{
    scenario = input;
    calls = 0;
    file_size = size;
    struct file_mapping mapping = {0};
    read_live_mapping(7, &(struct file_meta) {.mask = mask, .size = size}, &mapping);
    return mapping;
}

static void check_range(const struct map_range *range, enum map_kind kind,
                        uint64_t logical, uint64_t length, uint64_t physical)
{
    assert(range->kind == kind && range->logical == logical && range->length == length);
    if (kind == MAP_DATA || kind == MAP_UNWRITTEN)
        assert(range->physical == physical);
}

static void check_report(const struct file_mapping *mapping)
{
    char *output = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&output, &length);
    assert(stream != NULL);
    report_mapping(stream, mapping);
    assert(fclose(stream) == 0);
    assert(strstr(output, "UNWRITTEN") && strstr(output, "DELALLOC"));
    assert(strstr(output, "UNKNOWN 8 1 unknown") && strstr(output, "0x80000000"));
    free(output);
}

int main(void)
{
    struct file_mapping map = mapping_for(MULTI_BATCH, 33, STATX_SIZE);
    assert(calls == 2 && map.status == MAPPING_COMPLETE && map.count == 33);
    check_range(&map.ranges[32], MAP_DATA, 32, 1, 200);
    free(map.ranges);

    map = mapping_for(GAPS_AND_FLAGS, 10, STATX_SIZE);
    assert(calls == 1 && map.status == MAPPING_COMPLETE && map.count == 6);
    check_range(&map.ranges[0], MAP_HOLE, 0, 2, 0);
    check_range(&map.ranges[1], MAP_UNWRITTEN, 2, 2, 50);
    check_range(&map.ranges[2], MAP_HOLE, 4, 2, 0);
    check_range(&map.ranges[3], MAP_UNKNOWN, 6, 2, 0);
    check_range(&map.ranges[4], MAP_UNKNOWN, 8, 1, 0);
    check_range(&map.ranges[5], MAP_HOLE, 9, 1, 0);
    check_report(&map);
    free(map.ranges);

    map = mapping_for(ALL_HOLE, 10, STATX_SIZE);
    assert(calls == 1 && map.status == MAPPING_COMPLETE && map.count == 1);
    check_range(&map.ranges[0], MAP_HOLE, 0, 10, 0);
    free(map.ranges);

    map = mapping_for(REACH_EOF, 9, STATX_SIZE);
    assert(calls == 1 && map.status == MAPPING_COMPLETE && map.count == 1);
    check_range(&map.ranges[0], MAP_DATA, 0, 9, 50);
    free(map.ranges);

    map = mapping_for(UNSUPPORTED, 0, STATX_SIZE);
    assert(calls == 0 && map.status == MAPPING_EMPTY && map.count == 0);
    map = mapping_for(UNSUPPORTED, 0, 0);
    assert(calls == 0 && map.status == MAPPING_UNAVAILABLE && map.error == ENODATA);
    map = mapping_for(UNSUPPORTED, 9, STATX_SIZE);
    assert(calls == 1 && map.status == MAPPING_UNAVAILABLE && map.error == EOPNOTSUPP);

    for (enum scenario input = BAD_COUNT; input <= SECOND_OVERLAP; ++input) {
        map = mapping_for(input, input == LOGICAL_OVERFLOW ? UINT64_MAX : 9, STATX_SIZE);
        assert(map.status == MAPPING_FAILED && map.ranges == NULL && map.count == 0);
        assert(map.error == (input == SECOND_ERROR ? EIO : EPROTO));
        assert(calls == (input >= SECOND_ERROR ? 2U : 1U));
    }

    puts("PASS: 15 FIEMAP and mapping report cases");
}
