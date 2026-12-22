#include "image_internal.h"
#include "io_exact.h"
#include "le.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    SUPER_OFFSET = 1024, SUPER_SIZE = 1024, INODE_SIZE = 256, GD_SIZE = 32,
    EXT_MAGIC = 0xef53,
    EXT_VALID_FS = 0x01, EXT_NEEDS_RECOVERY = 0x04,
    HAS_JOURNAL = 0x04, FILETYPE = 0x02, EXTENT = 0x40, SPARSE_SUPER_LARGE_FILE = 0x03,
    ROOT_INODE = 2,
};

struct directory_entry {
    uint32_t inode;
    unsigned char type;
    uint64_t offset;
};

int image_fail(struct image *image, int status, const char *reason, int system_error,
               const char *unit, uint64_t value)
{
    *image->error = (struct image_error) {
        .reason = reason, .system_error = system_error, .unit = unit, .value = value,
    };
    return status;
}

int invalid_at(struct image *image, const char *reason, uint64_t offset)
{
    return image_fail(image, 3, reason, 0, "image byte", offset);
}

int read_at(struct image *image, void *buffer, size_t size, uint64_t offset,
            const char *operation)
{
    if (pread_exact(image->fd, buffer, size, offset, image->limit) == 0)
        return 0;
    if (errno == ERANGE)
        return invalid_at(image, operation, offset);
    return image_fail(image, 2, operation, errno, "image byte", offset);
}

static int check_features(struct image *image, const unsigned char *sb)
{
    const uint32_t incompat = read_le32(sb + 96);
    if (incompat & EXT_NEEDS_RECOVERY)
        return invalid_at(image, "filesystem needs journal recovery", SUPER_OFFSET + 96);
    const uint16_t state = read_le16(sb + 58);
    if (state != EXT_VALID_FS)
        return invalid_at(image, "filesystem is not clean", SUPER_OFFSET + 58);

    const uint32_t actual[FEATURE_SETS] = {
        [FEATURE_COMPAT] = read_le32(sb + 92),
        [FEATURE_INCOMPAT] = incompat,
        [FEATURE_RO_COMPAT] = read_le32(sb + 100),
    };
    const uint32_t expected[FEATURE_SETS] = {
        [FEATURE_COMPAT] = HAS_JOURNAL,
        [FEATURE_INCOMPAT] = FILETYPE | (image->ext4 ? EXTENT : 0),
        [FEATURE_RO_COMPAT] = SPARSE_SUPER_LARGE_FILE,
    };
    if (memcmp(actual, expected, sizeof(actual)) == 0)
        return 0;
    /* Report every difference at once, so one run explains the whole mismatch. */
    int status = invalid_at(image, "filesystem features do not match the supported profile",
                            SUPER_OFFSET + 92);
    for (int set = 0; set < FEATURE_SETS; ++set) {
        image->error->unexpected[set] = actual[set] & ~expected[set];
        image->error->missing[set] = expected[set] & ~actual[set];
    }
    return status;
}

static int read_superblock(struct image *image)
{
    unsigned char sb[SUPER_SIZE];
    if (image->limit < SUPER_OFFSET + SUPER_SIZE)
        return invalid_at(image, "truncated superblock", SUPER_OFFSET);
    int status = read_at(image, sb, sizeof(sb), SUPER_OFFSET, "read superblock");
    if (status != 0)
        return status;
    if (read_le16(sb + 56) != EXT_MAGIC)
        return invalid_at(image, "invalid superblock magic", SUPER_OFFSET + 56);

    const uint32_t log_size = read_le32(sb + 24);
    if (log_size != 0 && log_size != 2)
        return invalid_at(image, "unsupported block size", SUPER_OFFSET + 24);
    image->block_size = UINT32_C(1024) << log_size;
    image->ext4 = log_size == 2;
    if (read_le32(sb + 76) != 1)
        return invalid_at(image, "unsupported superblock revision", SUPER_OFFSET + 76);
    if (read_le16(sb + 88) != INODE_SIZE)
        return invalid_at(image, "unsupported inode size", SUPER_OFFSET + 88);
    status = check_features(image, sb);
    if (status != 0)
        return status;
    /* Legacy superblocks leave s_desc_size zero for the 32-byte format. */
    const uint16_t descriptor_size = read_le16(sb + 254);
    if (descriptor_size != 0 && descriptor_size != GD_SIZE)
        return invalid_at(image, "unsupported descriptor size", SUPER_OFFSET + 254);

    image->first_block = read_le32(sb + 20);
    image->blocks = read_le32(sb + 4);
    image->blocks_per_group = read_le32(sb + 32);
    image->inodes = read_le32(sb);
    image->inodes_per_group = read_le32(sb + 40);
    const uint32_t bitmap_bits = image->block_size * 8;
    const uint32_t inodes_per_block = image->block_size / INODE_SIZE;
    if (image->first_block != (image->ext4 ? 0U : 1U) ||
        image->blocks <= image->first_block + 1 ||
        image->blocks_per_group == 0 || image->blocks_per_group > bitmap_bits ||
        read_le32(sb + 28) != log_size || read_le32(sb + 36) != image->blocks_per_group ||
        image->inodes_per_group < inodes_per_block || image->inodes_per_group > bitmap_bits ||
        image->inodes_per_group % inodes_per_block != 0 || image->inodes < ROOT_INODE)
        return invalid_at(image, "invalid filesystem geometry", SUPER_OFFSET);

    const uint64_t groups = 1 + (image->blocks - image->first_block - 1) / image->blocks_per_group;
    if (image->inodes != groups * image->inodes_per_group)
        return invalid_at(image, "inconsistent inode geometry", SUPER_OFFSET);
    /* All factors below are bounded 32-bit fields; the products fit uint64_t. */
    const uint64_t fs_size = (uint64_t)image->blocks * image->block_size;
    if (fs_size > image->limit)
        return invalid_at(image, "truncated image for filesystem geometry", image->limit);
    image->limit = fs_size;
    image->gdt_offset = (uint64_t)(image->first_block + 1) * image->block_size;
    if (groups * GD_SIZE > fs_size - image->gdt_offset)
        return invalid_at(image, "group descriptor table exceeds filesystem", image->gdt_offset);
    image->after_gdt = image->first_block + 1 +
        (groups * GD_SIZE + image->block_size - 1) / image->block_size;
    return 0;
}

static unsigned char inode_type(uint16_t mode)
{
    switch (mode & S_IFMT) {
    case S_IFREG: return 1;
    case S_IFDIR: return 2;
    case S_IFCHR: return 3;
    case S_IFBLK: return 4;
    case S_IFIFO: return 5;
    case S_IFSOCK: return 6;
    case S_IFLNK: return 7;
    default: return 0;
    }
}

static struct file_time decode_time(const unsigned char *raw, size_t length,
                                    size_t seconds, size_t extra)
{
    uint32_t bits = length >= extra + 4 ? read_le32(raw + extra) : 0;
    return (struct file_time) {
        .seconds = (int32_t)read_le32(raw + seconds) + ((int64_t)(bits & 3) << 32),
        .nanoseconds = bits >> 2,
    };
}

static int decode_inode(struct image *image, uint32_t number, uint64_t offset,
                        const unsigned char *raw, struct disk_inode *inode)
{
    const uint16_t extra = read_le16(raw + 128);
    if (extra > INODE_SIZE - 128 || extra % 4)
        return invalid_at(image, "invalid extra inode size", offset + 128);
    const size_t length = 128 + extra;
    struct file_meta *meta = &inode->meta;
    *meta = (struct file_meta) {
        .mask = STATX_BASIC_STATS,
        .ino = number,
        .mode = read_le16(raw),
        .uid = read_le16(raw + 2) | (uint32_t)read_le16(raw + 120) << 16,
        .gid = read_le16(raw + 24) | (uint32_t)read_le16(raw + 122) << 16,
        .links = read_le16(raw + 26),
        .size = read_le32(raw + 4),
        .blocks = read_le32(raw + 28),
        .atime = decode_time(raw, length, 8, 140),
        .ctime = decode_time(raw, length, 12, 132),
        .mtime = decode_time(raw, length, 16, 136),
    };
    if (meta->links == 0)
        return invalid_at(image, "inode has zero link count", offset + 26);
    if (inode_type(meta->mode) == 0)
        return invalid_at(image, "invalid inode mode type", offset);
    if (S_ISREG(meta->mode) || (image->ext4 && S_ISDIR(meta->mode)))
        meta->size |= (uint64_t)read_le32(raw + 108) << 32;
    if (length >= 148) {
        meta->btime = decode_time(raw, length, 144, 148);
        meta->mask |= STATX_BTIME;
    }
    if (meta->atime.nanoseconds >= 1000000000 || meta->mtime.nanoseconds >= 1000000000 ||
        meta->ctime.nanoseconds >= 1000000000 || meta->btime.nanoseconds >= 1000000000)
        return invalid_at(image, "invalid inode timestamp nanoseconds", offset);
    inode->offset = offset;
    inode->flags = read_le32(raw + 32);
    memcpy(inode->block_map, raw + 40, sizeof(inode->block_map));
    return 0;
}

static int load_inode(struct image *image, uint32_t number, struct image_location *location,
                      struct disk_inode *inode)
{
    if (number == 0 || number > image->inodes)
        return image_fail(image, 3, "invalid inode number", 0, "inode", number);
    const uint32_t group = (number - 1) / image->inodes_per_group;
    const uint32_t index = (number - 1) % image->inodes_per_group;
    const uint64_t gd_offset = image->gdt_offset + (uint64_t)group * GD_SIZE;
    unsigned char gd[GD_SIZE];
    int status = read_at(image, gd, sizeof(gd), gd_offset, "read group descriptor");
    if (status != 0)
        return status;

    const uint64_t group_start = (uint64_t)group * image->blocks_per_group + image->first_block;
    uint64_t group_end = group_start + image->blocks_per_group;
    if (group_end > image->blocks)
        group_end = image->blocks;
    const uint64_t table = read_le32(gd + 8);
    const uint64_t table_end = table + (uint64_t)image->inodes_per_group * INODE_SIZE / image->block_size;
    const uint64_t bitmap = read_le32(gd + 4);
    if (table == 0 || table < group_start || table_end > group_end)
        return invalid_at(image, "inode table outside its block group", gd_offset + 8);
    if (bitmap == 0 || bitmap < group_start || bitmap >= group_end ||
        (bitmap >= table && bitmap < table_end))
        return invalid_at(image, "invalid inode bitmap block", gd_offset + 4);

    const uint64_t offset = table * image->block_size + (uint64_t)index * INODE_SIZE;
    const uint64_t bitmap_offset = bitmap * image->block_size + index / 8;
    unsigned char allocated;
    status = read_at(image, &allocated, 1, bitmap_offset, "read inode bitmap");
    if (status != 0)
        return status;
    if (!(allocated & (1U << (index % 8))))
        return image_fail(image, 3, "inode is not allocated", 0, "inode", number);

    unsigned char raw[INODE_SIZE];
    status = read_at(image, raw, sizeof(raw), offset, "read inode");
    if (status != 0)
        return status;
    *location = (struct image_location) {.inode = number, .group = group, .index = index, .offset = offset};
    return decode_inode(image, number, offset, raw, inode);
}

static int scan_directory_block(struct image *image, uint64_t block, const char *name,
                                size_t length, struct directory_entry *entry)
{
    unsigned char bytes[4096];
    const uint64_t offset = block * image->block_size;
    int status = read_at(image, bytes, image->block_size, offset, "read directory block");
    if (status != 0)
        return status;

    for (size_t i = 0; i < image->block_size;) {
        if (image->block_size - i < 8)
            return invalid_at(image, "truncated directory record header", offset + i);
        const unsigned char *record = bytes + i;
        const uint32_t number = read_le32(record);
        const uint16_t rec_len = read_le16(record + 4);
        const size_t name_len = record[6];
        const size_t minimum = (8 + name_len + 3) & ~(size_t)3;
        if (rec_len % 4 != 0 || rec_len < minimum || rec_len > image->block_size - i)
            return invalid_at(image, "invalid directory record length", offset + i);
        if (number > image->inodes)
            return invalid_at(image, "invalid directory entry inode number", offset + i);
        if (number != 0 && name_len == length && memcmp(record + 8, name, length) == 0) {
            if (entry->inode != 0)
                return invalid_at(image, "duplicate directory entry name", offset + i);
            *entry = (struct directory_entry) {.inode = number, .type = record[7], .offset = offset + i};
        }
        i += rec_len;
    }
    return 0;
}

static int find_entry(struct image *image, const struct disk_inode *dir, uint64_t offset,
                      const char *name, size_t length, struct directory_entry *entry)
{
    struct file_mapping mapping;
    int status = map_inode(image, dir, &mapping);
    if (status != 0)
        return status;
    *entry = (struct directory_entry){0};
    for (size_t i = 0; i < mapping.count && !status; ++i) {
        const struct map_range *range = &mapping.ranges[i];
        if (range->kind == MAP_HOLE)
            continue;
        uint64_t first = range->physical / image->block_size;
        uint64_t count = range->length / image->block_size;
        for (uint64_t j = 0; j < count && !status; ++j)
            status = scan_directory_block(image, first + j, name, length, entry);
    }
    free(mapping.ranges);
    if (status != 0)
        return status;
    if (entry->inode == 0)
        return image_fail(image, 2, "find path component", ENOENT, "directory inode image byte", offset);
    return 0;
}

static int resolve(struct image *image, const char *file, struct image_result *result)
{
    struct image_location *location = &result->location;
    struct disk_inode inode;
    int status = load_inode(image, ROOT_INODE, location, &inode);
    if (status != 0)
        return status;
    if (!S_ISDIR(inode.meta.mode))
        return invalid_at(image, "root inode is not a directory", location->offset);

    const char *part = file;
    while (*part != '\0') {
        while (*part == '/')
            ++part;
        if (!S_ISDIR(inode.meta.mode))
            return image_fail(image, 2, "traverse non-directory inode", ENOTDIR, "inode", location->inode);
        if (*part == '\0')
            break;
        const size_t length = strcspn(part, "/");
        struct directory_entry entry;
        status = find_entry(image, &inode, location->offset, part, length, &entry);
        if (status != 0)
            return status;
        status = load_inode(image, entry.inode, location, &inode);
        if (status != 0)
            return status;
        if (entry.type != 0 && entry.type != inode_type(inode.meta.mode))
            return invalid_at(image, "directory entry type disagrees with inode mode", entry.offset);
        part += length;
        if (S_ISLNK(inode.meta.mode) && *part != '\0')
            return invalid_at(image, "symlink in a non-final path component is unsupported", entry.offset);
    }
    result->meta = inode.meta;
    result->block_size = image->block_size;
    if (S_ISREG(inode.meta.mode) || S_ISDIR(inode.meta.mode))
        return map_inode(image, &inode, &result->mapping);
    return 0;
}

int inspect_image(const char *path, const char *file, struct image_result *result,
                  struct image_error *error)
{
    struct image image = {.error = error};
    *result = (struct image_result){0};
    if (file[0] != '/')
        return image_fail(&image, 1, "expected an absolute image path", 0, NULL, 0);
    image.fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (image.fd < 0)
        return image_fail(&image, 2, "open image", errno, NULL, 0);

    struct stat st;
    int status;
    if (fstat(image.fd, &st) < 0) {
        status = image_fail(&image, 2, "stat image", errno, NULL, 0);
    } else if (!S_ISREG(st.st_mode) || st.st_size < 0) {
        status = image_fail(&image, 2, "expected a regular image file", 0, NULL, 0);
    } else {
        image.limit = (uint64_t)st.st_size;
        status = read_superblock(&image);
        if (status == 0)
            status = resolve(&image, file, result);
    }
    close(image.fd);
    return status;
}
