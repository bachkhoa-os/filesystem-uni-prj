#include "image_internal.h"
#include "io_exact.h"

#include <errno.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <sys/stat.h>

/* Track physical intervals separately so sorting never changes logical order.
   The list includes all mapping blocks and the full extent even past EOF. */
struct block_span {
    uint32_t first;
    uint32_t end;
};

static int allocation_error(struct image_map *map)
{
    return image_fail(map->image, 2, "allocate block mapping", ENOMEM,
                      "inode", map->inode->meta.ino);
}

static int claim_blocks(struct image_map *map, uint64_t block, uint64_t count)
{
    struct image *image = map->image;
    if (block < image->after_gdt || block >= image->blocks || count > image->blocks - block)
        return image_fail(image, 3, "invalid block range", 0, "filesystem block", block);
    if (map->capacity == map->count) {
        if (map->capacity > SIZE_MAX / sizeof(*map->used) / 2)
            return allocation_error(map);
        size_t capacity = map->capacity ? 2 * map->capacity : 16;
        struct block_span *used = realloc(map->used, capacity * sizeof(*used));
        if (used == NULL)
            return allocation_error(map);
        map->used = used;
        map->capacity = capacity;
    }
    map->used[map->count++] = (struct block_span){block, block + count};
    return 0;
}

static int by_start(const void *a, const void *b)
{
    const struct block_span *left = a, *right = b;
    return (left->first > right->first) - (left->first < right->first);
}

static int check_disjoint(struct image_map *map)
{
    if (map->count < 2)
        return 0;
    qsort(map->used, map->count, sizeof(*map->used), by_start);
    for (size_t i = 1; i < map->count; ++i) {
        if (map->used[i].first < map->used[i - 1].end)
            return image_fail(map->image, 3, "repeated or overlapping block range", 0,
                              "filesystem block", map->used[i].first);
    }
    return 0;
}

int read_mapping_block(struct image_map *map, uint64_t block, unsigned char *bytes)
{
    int status = claim_blocks(map, block, 1);
    if (status != 0)
        return status;
    /* Detect a cycle before interpreting a previously visited block again. */
    for (size_t i = 0; i + 1 < map->count; ++i) {
        if (block >= map->used[i].first && block < map->used[i].end)
            return image_fail(map->image, 3, "repeated mapping block", 0, "filesystem block", block);
    }
    const uint32_t bs = map->image->block_size;
    return read_at(map->image, bytes, bs, block * bs, "read mapping block");
}

int map_run(struct image_map *map, enum map_kind kind, uint64_t physical, uint64_t count,
            struct map_source source)
{
    const uint64_t start = map->next;
    const uint32_t bs = map->image->block_size;
    const uint64_t size = map->inode->meta.size;
    uint64_t end;
    if (!count || !u64_add(start, count, &end) || end > (UINT64_C(1) << 32))
        return invalid_at(map->image, "invalid logical block range", map->inode->offset + 40);
    if (S_ISDIR(map->inode->meta.mode) && (kind == MAP_UNWRITTEN || end > map->blocks))
        return invalid_at(map->image, "invalid directory extent length or kind", map->inode->offset + 40);
    if (kind != MAP_HOLE) {
        int status = claim_blocks(map, physical, count);
        if (status != 0)
            return status;
    }
    map->next = end;
    /* Both block numbers are now bounded by 2^32, and bs is at most 4096. */
    const uint64_t logical = start * bs;
    if (logical >= size)
        return 0;
    struct map_range range = {
        .logical = logical, .length = (end * bs < size ? end * bs : size) - logical,
        .physical = physical * bs, .kind = kind, .source = source,
    };
    if (append_range(map->output, range) != 0)
        return allocation_error(map);
    return 0;
}

int map_inode(struct image *image, const struct disk_inode *inode, struct file_mapping *output)
{
    const uint64_t size = inode->meta.size;
    const uint32_t bs = image->block_size;
    struct image_map map = {
        .image = image, .inode = inode, .output = output,
        .blocks = size / bs + (size % bs != 0),
    };
    *output = (struct file_mapping){.status = size ? MAPPING_COMPLETE : MAPPING_EMPTY};
    const uint64_t flags_offset = inode->offset + 32;
    if (S_ISDIR(inode->meta.mode)) {
        if (size % bs || map.blocks > image->blocks)
            return invalid_at(image, "invalid directory size", inode->offset + 4);
        if (inode->flags & FS_INDEX_FL)
            return invalid_at(image, "unsupported indexed directory", flags_offset);
    }
    if (inode->flags & FS_INLINE_DATA_FL)
        return invalid_at(image, "unsupported inline data", flags_offset);
    if (inode->flags & FS_ENCRYPT_FL)
        return invalid_at(image, "unsupported encrypted inode", flags_offset);
    if (inode->flags & FS_HUGE_FILE_FL)
        return invalid_at(image, "unsupported huge file", flags_offset);
    if (inode->flags & (FS_COMPR_FL | FS_COMPRBLK_FL))
        return invalid_at(image, "unsupported compressed inode", flags_offset);
    if (image->ext4 != ((inode->flags & FS_EXTENT_FL) != 0))
        return invalid_at(image, "extent flag disagrees with image profile", flags_offset);

    int status = image->ext4 ? map_ext4(&map) : map_ext3(&map);
    if (status == 0)
        status = check_disjoint(&map);
    free(map.used);
    if (status != 0) {
        free(output->ranges);
        *output = (struct file_mapping){.status = MAPPING_FAILED};
    }
    return status;
}
