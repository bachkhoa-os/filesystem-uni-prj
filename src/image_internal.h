#ifndef EXTINSPECT_IMAGE_INTERNAL_H
#define EXTINSPECT_IMAGE_INTERNAL_H

#include "extinspect.h"

#include <stdbool.h>

struct image {
    int fd;
    struct image_error *error;
    uint64_t limit;
    uint64_t gdt_offset;
    uint32_t block_size;
    uint32_t first_block;
    uint32_t after_gdt;
    uint32_t blocks;
    uint32_t blocks_per_group;
    uint32_t inodes;
    uint32_t inodes_per_group;
    bool ext4;
};

struct disk_inode {
    struct file_meta meta;
    uint64_t offset;
    uint32_t flags;
    unsigned char block_map[60];
};

/* Scratch space for one inode. next and blocks are logical block numbers. */
struct image_map {
    struct image *image;
    const struct disk_inode *inode;
    struct file_mapping *output;
    uint64_t blocks;
    uint64_t next;
    struct block_span *used;
    size_t count;
    size_t capacity;
};

int image_fail(struct image *image, int status, const char *reason, int system_error,
               const char *unit, uint64_t value);
int invalid_at(struct image *image, const char *reason, uint64_t offset);
int read_at(struct image *image, void *buffer, size_t size, uint64_t offset,
            const char *operation);
int map_inode(struct image *image, const struct disk_inode *inode, struct file_mapping *output);
int read_mapping_block(struct image_map *map, uint64_t block, unsigned char *bytes);
int map_run(struct image_map *map, enum map_kind kind, uint64_t physical, uint64_t count,
            struct map_source source);
int map_ext3(struct image_map *map);
int map_ext4(struct image_map *map);

#endif
