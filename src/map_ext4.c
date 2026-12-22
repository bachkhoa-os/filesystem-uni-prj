#include "image_internal.h"
#include "le.h"

enum { MAGIC = 0xf30a, HEADER = 12, ENTRY = 12, INLINE_MAX = 4, BLOCK_SIZE = 4096 };

static int check_header(struct image_map *map, const unsigned char *p, uint64_t offset,
                        bool root)
{
    const uint16_t capacity = root ? INLINE_MAX : (BLOCK_SIZE - HEADER) / ENTRY;
    const uint16_t entries = read_le16(p + 2);
    const uint16_t depth = read_le16(p + 6);
    if (read_le16(p) != MAGIC || read_le16(p + 4) != capacity || entries > capacity)
        return invalid_at(map->image, "invalid extent header", offset);
    if (depth > (root ? 1 : 0))
        return invalid_at(map->image, "invalid or unsupported extent depth", offset + 6);
    if ((!root || depth) && entries == 0)
        return invalid_at(map->image, "empty extent index or external leaf", offset + 2);
    return 0;
}

static int gap_to(struct image_map *map, uint64_t logical)
{
    if (map->next >= logical)
        return 0;
    return map_run(map, MAP_HOLE, 0, logical - map->next, (struct map_source){.kind = SOURCE_GAP});
}

static int leaf(struct image_map *map, const unsigned char *node, struct map_source source,
                uint32_t key)
{
    const uint16_t entries = read_le16(node + 2);
    const uint64_t offset = source.block ? (uint64_t)source.block * BLOCK_SIZE : map->inode->offset + 40;
    for (uint16_t i = 0; i < entries; ++i) {
        const size_t pos = HEADER + i * ENTRY;
        const unsigned char *e = node + pos;
        uint32_t logical = read_le32(e);
        uint16_t length = read_le16(e + 4);
        uint64_t physical = (uint64_t)read_le16(e + 6) << 32 | read_le32(e + 8);
        if (i == 0 && source.block && logical != key)
            return invalid_at(map->image, "extent index disagrees with leaf", offset + pos);
        if (logical < map->next)
            return invalid_at(map->image, "invalid extent order or overlap", offset + pos);
        if (!length)
            return invalid_at(map->image, "zero extent length", offset + pos + 4);
        int status = gap_to(map, logical);
        if (status != 0)
            return status;
        enum map_kind kind = MAP_DATA;
        if (length > 32768) {
            kind = MAP_UNWRITTEN;
            length -= 32768;
        }
        source.entry = i;
        status = map_run(map, kind, physical, length, source);
        if (status != 0)
            return status;
    }
    return 0;
}

static int extent_tree(struct image_map *map)
{
    const unsigned char *root = map->inode->block_map;
    const uint64_t offset = map->inode->offset + 40;
    int status = check_header(map, root, offset, true);
    if (status != 0)
        return status;
    struct map_source source = {.kind = SOURCE_EXTENT};
    if (read_le16(root + 6) == 0)
        return leaf(map, root, source, 0);

    const uint16_t entries = read_le16(root + 2);
    uint32_t previous = 0;
    for (uint16_t i = 0; i < entries; ++i) {
        const size_t pos = HEADER + i * ENTRY;
        const unsigned char *index = root + pos;
        uint32_t key = read_le32(index);
        uint64_t block = read_le32(index + 4) | (uint64_t)read_le16(index + 8) << 32;
        if (i && (key <= previous || key < map->next))
            return invalid_at(map->image, "invalid extent index order or overlap", offset + pos);
        previous = key;
        unsigned char bytes[BLOCK_SIZE];
        status = read_mapping_block(map, block, bytes);
        if (status != 0)
            return status;
        status = check_header(map, bytes, block * BLOCK_SIZE, false);
        if (status != 0)
            return status;
        source.root_index = i;
        source.block = block;
        status = leaf(map, bytes, source, key);
        if (status != 0)
            return status;
    }
    return 0;
}

int map_ext4(struct image_map *map)
{
    if (map->blocks > (UINT64_C(1) << 32))
        return invalid_at(map->image, "file size exceeds extent address space", map->inode->offset + 4);
    int status = extent_tree(map);
    return status ? status : gap_to(map, map->blocks);
}
