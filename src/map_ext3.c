#include "image_internal.h"
#include "le.h"

enum { DIRECT = 12, BLOCK_SIZE = 1024, FANOUT = BLOCK_SIZE / 4 };

/* Keep the slot boundaries of a run so the report can explain every block. */
static int pointers(struct image_map *map, const unsigned char *table, uint16_t entries,
                    struct map_source source)
{
    for (uint16_t i = 0; i < entries && map->next < map->blocks;) {
        uint32_t first = read_le32(table + 4 * i);
        uint16_t j = i + 1;
        while (j < entries && (uint64_t)(j - i) < map->blocks - map->next) {
            uint64_t expected = first ? (uint64_t)first + (j - i) : 0;
            if (read_le32(table + 4 * j) != expected)
                break;
            ++j;
        }
        source.entry = i;
        source.last_entry = j - 1;
        int status = map_run(map, first ? MAP_DATA : MAP_HOLE, first, j - i, source);
        if (status != 0)
            return status;
        i = j;
    }
    return 0;
}

static int missing_subtree(struct image_map *map, struct map_source source, uint32_t capacity)
{
    uint64_t left = map->blocks - map->next;
    return map_run(map, MAP_HOLE, 0, left < capacity ? left : capacity, source);
}

static int indirect(struct image_map *map, uint32_t block, struct map_source source)
{
    if (!block)
        return missing_subtree(map, source, FANOUT);
    unsigned char bytes[BLOCK_SIZE];
    int status = read_mapping_block(map, block, bytes);
    if (status != 0)
        return status;
    source.parent = source.block;
    source.parent_entry = source.entry;
    source.block = block;
    return pointers(map, bytes, FANOUT, source);
}

int map_ext3(struct image_map *map)
{
    if (map->blocks > DIRECT + FANOUT + FANOUT * FANOUT)
        return invalid_at(map->image, "triple indirect blocks are unsupported",
                          map->inode->offset + 40 + 14 * 4);

    const unsigned char *root = map->inode->block_map;
    struct map_source source = {.kind = SOURCE_POINTER};
    int status = pointers(map, root, DIRECT, source);
    if (status != 0 || map->next == map->blocks)
        return status;

    source.root_index = source.entry = source.last_entry = 12;
    status = indirect(map, read_le32(root + 12 * 4), source);
    if (status != 0 || map->next == map->blocks)
        return status;

    source.root_index = source.entry = source.last_entry = 13;
    source.block = read_le32(root + 13 * 4);
    if (!source.block)
        return missing_subtree(map, source, FANOUT * FANOUT);
    unsigned char bytes[BLOCK_SIZE];
    status = read_mapping_block(map, source.block, bytes);
    if (status != 0)
        return status;
    for (uint16_t i = 0; i < FANOUT && map->next < map->blocks; ++i) {
        source.entry = source.last_entry = i;
        status = indirect(map, read_le32(bytes + 4 * i), source);
        if (status != 0)
            return status;
    }
    return 0;
}
