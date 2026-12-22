#include "extinspect.h"
#include "io_exact.h"
#include "le.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned int simulation;
static unsigned int reads;
static unsigned int inspections;

ssize_t __real_pread(int fd, void *buffer, size_t length, off_t offset);

ssize_t __wrap_pread(int fd, void *buffer, size_t length, off_t offset)
{
    if (simulation == 0)
        return __real_pread(fd, buffer, length, offset);
    assert(fd == -1);
    ++reads;
    if (simulation == 1) {
        if (reads == 1) {
            errno = EINTR;
            return -1;
        }
        assert(length >= 1 && offset >= 3 && offset <= 5);
        *(unsigned char *)buffer = (unsigned char)offset;
        return 1;
    }
    return 0;
}

static void test_reads(void)
{
    const unsigned char disk[] = {0x78, 0x56, 0x34, 0x12};
    unsigned char buffer[3] = {0};
    uint64_t result;
    assert(read_le16(disk) == 0x5678 && read_le32(disk) == 0x12345678);
    assert(u64_add(5, 7, &result) && result == 12);
    assert(u64_mul(5, 7, &result) && result == 35);
    assert(!u64_add(UINT64_MAX, 1, &result));
    assert(!u64_mul(UINT64_MAX, 2, &result));

    simulation = 1;
    assert(pread_exact(-1, buffer, sizeof(buffer), 3, 6) == 0);
    assert(reads == 4 && memcmp(buffer, (unsigned char[]){3, 4, 5}, 3) == 0);
    simulation = 2;
    assert(pread_exact(-1, buffer, sizeof(buffer), 3, 6) == -1 && errno == EIO);
    assert(pread_exact(-1, buffer, sizeof(buffer), 4, 6) == -1 && errno == ERANGE);
    assert(pread_exact(-1, buffer, sizeof(buffer), UINT64_MAX, UINT64_MAX) == -1 && errno == ERANGE);
    assert(reads == 5);
    simulation = 0;
}

static void put_le(unsigned char *p, uint32_t value, size_t width)
{
    for (size_t i = 0; i < width; ++i) {
        p[i] = (unsigned char)value;
        value >>= 8;
    }
}

static void inode(unsigned char *p, uint16_t mode, uint32_t size, uint16_t links)
{
    put_le(p, mode, 2);
    put_le(p + 4, size, 4);
    put_le(p + 26, links, 2);
}

static void extent_header(unsigned char *p, uint16_t entries, uint16_t capacity, uint16_t depth)
{
    put_le(p, 0xf30a, 2);
    put_le(p + 2, entries, 2);
    put_le(p + 4, capacity, 2);
    put_le(p + 6, depth, 2);
}

static void extent(unsigned char *p, uint32_t logical, uint16_t length, uint32_t physical)
{
    put_le(p, logical, 4);
    put_le(p + 4, length, 2);
    put_le(p + 8, physical, 4);
}

static void dir_blocks(unsigned char *p, uint32_t first, uint16_t count, int ext4)
{
    if (ext4) {
        put_le(p + 32, 0x80000, 4);
        extent_header(p + 40, 1, 4, 0);
        extent(p + 52, 0, count, first);
    } else {
        for (uint16_t i = 0; i < count; ++i)
            put_le(p + 40 + 4 * i, first + i, 4);
    }
}

static void entry(unsigned char *p, uint32_t number, uint16_t length,
                  unsigned char type, const char *name)
{
    put_le(p, number, 4);
    put_le(p + 4, length, 2);
    p[6] = (unsigned char)strlen(name);
    p[7] = type;
    memcpy(p + 8, name, p[6]);
}

struct fixture {
    const char *path;
    int fd;
    unsigned char *data;
    uint32_t block_size;
    uint32_t ipg;
    size_t size;
};

static void write_fixture(const struct fixture *f)
{
    assert(pwrite(f->fd, f->data, f->size, 0) == (ssize_t)f->size);
}

static struct fixture make_fixture(char *path, int ext4)
{
    struct fixture f = {
        .path = path, .fd = mkstemp(path),
        .block_size = ext4 ? 4096 : 1024, .ipg = ext4 ? 16 : 8,
    };
    assert(f.fd >= 0);
    const uint32_t bs = f.block_size;
    const uint32_t first = ext4 ? 0 : 1;
    const uint32_t blocks = 64 + first;
    f.size = (size_t)bs * blocks;
    f.data = calloc(1, f.size);
    assert(f.data);
    unsigned char *sb = f.data + 1024;
    put_le(sb, 2 * f.ipg, 4);
    put_le(sb + 4, blocks, 4);
    put_le(sb + 20, first, 4);
    put_le(sb + 24, ext4 ? 2 : 0, 4);
    put_le(sb + 28, ext4 ? 2 : 0, 4);
    put_le(sb + 32, 32, 4);
    put_le(sb + 36, 32, 4);
    put_le(sb + 40, f.ipg, 4);
    put_le(sb + 56, 0xef53, 2);
    put_le(sb + 58, 1, 2);
    put_le(sb + 76, 1, 4);
    put_le(sb + 88, 256, 2);
    put_le(sb + 92, 4, 4);
    put_le(sb + 96, ext4 ? 0x42 : 0x02, 4);
    put_le(sb + 100, 3, 4);
    unsigned char *gdt = f.data + (first + 1) * bs;
    put_le(gdt, 3, 4);
    put_le(gdt + 4, 4, 4);
    put_le(gdt + 8, 5, 4);
    put_le(gdt + 32, 35, 4);
    put_le(gdt + 36, 36, 4);
    put_le(gdt + 40, 37, 4);
    f.data[4 * bs] = 0x0e;
    f.data[36 * bs] = 1;
    unsigned char *root = f.data + 5 * bs + 256;
    unsigned char *lab = root + 256;
    inode(root, S_IFDIR | 0755, bs, 2);
    dir_blocks(root, 8, 1, ext4);
    inode(lab, S_IFDIR | 0755, 2 * bs, 2);
    dir_blocks(lab, 9, 2, ext4);
    inode(lab + 256, S_IFLNK | 0777, 4, 1);
    memcpy(lab + 256 + 40, "/lab", 4);
    inode(f.data + 37 * bs, S_IFREG | 0644, 0, 1);
    if (ext4) {
        put_le(f.data + 37 * bs + 32, 0x80000, 4);
        extent_header(f.data + 37 * bs + 40, 0, 4, 0);
    }

    entry(f.data + 8 * bs, 3, (uint16_t)bs, 2, "lab");
    entry(f.data + 9 * bs, 0, (uint16_t)bs, 0, "");
    entry(f.data + 10 * bs, 4, 16, 7, "sym");
    entry(f.data + 10 * bs + 16, f.ipg + 1, (uint16_t)(bs - 16), 1, "file");
    write_fixture(&f);
    return f;
}

static struct image_result inspect(const struct fixture *f, const char *path,
                                   int status, const char *reason)
{
    struct image_result result;
    struct image_error error;
    int actual = inspect_image(f->path, path, &result, &error);
    if (actual != status)
        fprintf(stderr, "%s: expected %d, got %d (%s)\n", path, status, actual,
                actual ? error.reason : "success");
    assert(actual == status);
    if (status != 0) {
        if (!strstr(error.reason, reason))
            fprintf(stderr, "%s: expected '%s', got '%s'\n", path, reason, error.reason);
        assert(strstr(error.reason, reason) != NULL);
        assert(result.mapping.ranges == NULL && result.mapping.count == 0);
    }
    ++inspections;
    return result;
}

static struct image_location expect(const struct fixture *f, const char *path,
                                    int status, const char *reason)
{
    struct image_result result = inspect(f, path, status, reason);
    free(result.mapping.ranges);
    return result.location;
}

static void changed(struct fixture *f, size_t offset, size_t width, uint32_t value,
                    const char *path, const char *reason)
{
    unsigned char saved[4];
    assert(width <= sizeof(saved));
    memcpy(saved, f->data + offset, width);
    put_le(f->data + offset, value, width);
    assert(pwrite(f->fd, f->data + offset, width, (off_t)offset) == (ssize_t)width);
    expect(f, path, 3, reason);
    assert(pwrite(f->fd, saved, width, (off_t)offset) == (ssize_t)width);
    memcpy(f->data + offset, saved, width);
}

/* Every differing bit must reach the report, across all three masks. */
static void test_feature_differences(struct fixture *f, int ext4)
{
    unsigned char *sb = f->data + 1024;
    unsigned char saved[12];
    struct image_result result;
    struct image_error error;
    memcpy(saved, sb + 92, sizeof(saved));
    put_le(sb + 92, 0x20, 4);
    put_le(sb + 96, 0x80000280, 4);
    put_le(sb + 100, 0x401, 4);
    write_fixture(f);
    assert(inspect_image(f->path, "/", &result, &error) == 3);
    ++inspections;
    assert(strstr(error.reason, "features") && error.value == 1024 + 92);
    assert(error.unexpected[FEATURE_COMPAT] == 0x20 && error.missing[FEATURE_COMPAT] == 0x04);
    assert(error.unexpected[FEATURE_INCOMPAT] == 0x80000280);
    assert(error.missing[FEATURE_INCOMPAT] == (ext4 ? 0x42U : 0x02U));
    assert(error.unexpected[FEATURE_RO_COMPAT] == 0x400 && error.missing[FEATURE_RO_COMPAT] == 0x02);
    memcpy(sb + 92, saved, sizeof(saved));
    write_fixture(f);
}

static void test_metadata(struct fixture *f)
{
    const uint32_t off = 37 * f->block_size;
    unsigned char *p = f->data + off;
    struct image_result result = inspect(f, "/lab/file", 0, NULL);
    assert(result.block_size == f->block_size && result.meta.ino == f->ipg + 1);
    assert(!(result.meta.mask & STATX_BTIME));
    assert(result.mapping.status == MAPPING_EMPTY && !result.mapping.ranges);
    free(result.mapping.ranges);

    put_le(p + 2, 42, 2);
    put_le(p + 24, 7, 2);
    put_le(p + 120, 1, 2);
    put_le(p + 122, 2, 2);
    put_le(p + 8, UINT32_MAX, 4);
    put_le(p + 16, 3, 4);
    put_le(p + 128, 32, 2);
    put_le(p + 136, 21, 4);
    put_le(p + 144, 11, 4);
    write_fixture(f);
    result = inspect(f, "/lab/file", 0, NULL);
    assert(result.meta.uid == 65578 && result.meta.gid == 131079);
    assert(result.meta.mode == (S_IFREG | 0644) && result.meta.links == 1);
    assert(result.meta.atime.seconds == -1 && result.meta.atime.nanoseconds == 0);
    assert(result.meta.mtime.seconds == 4294967299 && result.meta.mtime.nanoseconds == 5);
    assert((result.meta.mask & STATX_BTIME) && result.meta.btime.seconds == 11);
    free(result.mapping.ranges);
    changed(f, off + 132, 4, 4000000000U, "/lab/file", "nanoseconds");
}

static void range_at(const struct image_result *result, size_t i, enum map_kind kind,
                     uint64_t logical, uint64_t length, uint64_t physical)
{
    assert(i < result->mapping.count);
    const struct map_range *r = &result->mapping.ranges[i];
    assert(r->kind == kind && r->logical == logical && r->length == length);
    assert(r->physical == physical && r->source.kind != SOURCE_FIEMAP);
}

static void test_single_indirect(void)
{
    char path[] = "/tmp/extinspect-single-XXXXXX";
    struct fixture f = make_fixture(path, 0);
    const size_t file = 37 * 1024;
    unsigned char *p = f.data + file;
    put_le(p + 4, 13 * 1024 + 5, 4);
    put_le(p + 40 + 11 * 4, 17, 4);
    put_le(p + 40 + 12 * 4, 18, 4);
    put_le(f.data + 18 * 1024, 19, 4);
    put_le(f.data + 18 * 1024 + 4, 20, 4);
    write_fixture(&f);
    struct image_result result = inspect(&f, "/lab/file", 0, NULL);
    assert(result.mapping.status == MAPPING_COMPLETE && result.mapping.count == 3);
    range_at(&result, 0, MAP_HOLE, 0, 11264, 0);
    range_at(&result, 1, MAP_DATA, 11264, 1024, 17408);
    range_at(&result, 2, MAP_DATA, 12288, 1029, 19456);
    const struct map_source *src = &result.mapping.ranges[2].source;
    assert(src->root_index == 12 && src->block == 18 && src->entry == 0 && src->last_entry == 1);
    free(result.mapping.ranges);
    changed(&f, file + 32, 4, 0x80000, "/lab/file", "extent");
    changed(&f, file + 40 + 11 * 4, 4, 65, "/lab/file", "block range");
    changed(&f, file + 40 + 12 * 4, 4, 65, "/lab/file", "block range");
    changed(&f, 18 * 1024, 4, UINT32_MAX, "/lab/file", "block range");
    changed(&f, 18 * 1024, 4, 18, "/lab/file", "repeated");
    changed(&f, 18 * 1024 + 4, 4, 17, "/lab/file", "repeated");
    put_le(p + 40 + 12 * 4, 0, 4);
    write_fixture(&f);
    result = inspect(&f, "/lab/file", 0, NULL);
    range_at(&result, 2, MAP_HOLE, 12288, 1029, 0);
    assert(result.mapping.ranges[2].source.entry == 12);
    free(result.mapping.ranges);
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_double_indirect(void)
{
    char path[] = "/tmp/extinspect-double-XXXXXX";
    struct fixture f = make_fixture(path, 0);
    const size_t file = 37 * 1024;
    unsigned char *p = f.data + file;
    put_le(p + 4, 525 * 1024, 4);
    put_le(p + 40 + 12 * 4, 18, 4);
    put_le(p + 40 + 13 * 4, 19, 4);
    put_le(f.data + 18 * 1024 + 255 * 4, 16, 4);
    put_le(f.data + 19 * 1024, 20, 4);
    put_le(f.data + 20 * 1024, 17, 4);
    write_fixture(&f);
    struct image_result result = inspect(&f, "/lab/file", 0, NULL);
    range_at(&result, 2, MAP_DATA, 273408, 1024, 16384);
    range_at(&result, 3, MAP_DATA, 274432, 1024, 17408);
    range_at(&result, 4, MAP_HOLE, 275456, 261120, 0);
    range_at(&result, 5, MAP_HOLE, 536576, 1024, 0);
    const struct map_source *src = &result.mapping.ranges[3].source;
    assert(src->root_index == 13 && src->parent == 19 && src->parent_entry == 0);
    assert(src->block == 20 && src->entry == 0);
    free(result.mapping.ranges);
    changed(&f, file + 108, 4, 1, "/lab/file", "triple indirect");
    changed(&f, file + 4, 4, 65804 * 1024 + 1, "/lab/file", "triple indirect");
    changed(&f, 19 * 1024, 4, 19, "/lab/file", "repeated");
    changed(&f, 19 * 1024 + 4, 4, 20, "/lab/file", "repeated");
    changed(&f, 19 * 1024, 4, 65, "/lab/file", "block range");
    changed(&f, 20 * 1024, 4, 19, "/lab/file", "repeated");
    /* A missing first-level entry must not shift a later nonzero subtree. */
    put_le(f.data + 19 * 1024, 0, 4);
    put_le(f.data + 19 * 1024 + 4, 21, 4);
    put_le(f.data + 21 * 1024, 22, 4);
    write_fixture(&f);
    result = inspect(&f, "/lab/file", 0, NULL);
    range_at(&result, 3, MAP_HOLE, 274432, 262144, 0);
    range_at(&result, 4, MAP_DATA, 536576, 1024, 22528);
    assert(result.mapping.ranges[4].source.parent_entry == 1);
    free(result.mapping.ranges);
    put_le(p + 4, 65804 * 1024, 4);
    put_le(p + 40 + 13 * 4, 0, 4);
    write_fixture(&f);
    result = inspect(&f, "/lab/file", 0, NULL);
    range_at(&result, 3, MAP_HOLE, 274432, 67108864, 0);
    free(result.mapping.ranges);
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_indirect_directory(void)
{
    char path[] = "/tmp/extinspect-dir-XXXXXX";
    struct fixture f = make_fixture(path, 0);
    unsigned char *lab = f.data + 5 * 1024 + 512;
    put_le(lab + 4, 13 * 1024, 4);
    dir_blocks(lab, 11, 12, 0);
    for (size_t i = 11; i < 23; ++i)
        entry(f.data + i * 1024, 0, 1024, 0, "");
    put_le(lab + 40 + 12 * 4, 23, 4);
    put_le(f.data + 23 * 1024, 10, 4);
    write_fixture(&f);
    assert(expect(&f, "/lab/file", 0, NULL).inode == 9);
    changed(&f, 23 * 1024, 4, 11, "/lab/file", "repeated");
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_inode_extents(void)
{
    char path[] = "/tmp/extinspect-extents-XXXXXX";
    struct fixture f = make_fixture(path, 1);
    const size_t file = 37 * 4096;
    const size_t root = file + 40;
    unsigned char *p = f.data + root;
    put_le(f.data + file + 4, 4 * 4096 + 7, 4);
    extent_header(p, 3, 4, 0);
    extent(p + 12, 1, 2, 18);
    extent(p + 24, 4, 0x8002, 20);
    extent(p + 36, 8, 0x8001, 22);
    write_fixture(&f);
    struct image_result result = inspect(&f, "/lab/file", 0, NULL);
    assert(result.mapping.count == 4);
    range_at(&result, 0, MAP_HOLE, 0, 4096, 0);
    range_at(&result, 1, MAP_DATA, 4096, 8192, 73728);
    range_at(&result, 2, MAP_HOLE, 12288, 4096, 0);
    range_at(&result, 3, MAP_UNWRITTEN, 16384, 7, 81920);
    assert(result.mapping.ranges[0].source.kind == SOURCE_GAP);
    assert(result.mapping.ranges[3].source.kind == SOURCE_EXTENT);
    assert(result.mapping.ranges[3].source.entry == 1);
    free(result.mapping.ranges);
    changed(&f, file + 32, 4, 0, "/lab/file", "extent flag");
    changed(&f, file + 32, 4, 0x10080000, "/lab/file", "inline");
    changed(&f, file + 32, 4, 0x80800, "/lab/file", "encrypted");
    changed(&f, file + 32, 4, 0xc0000, "/lab/file", "huge");
    changed(&f, file + 32, 4, 0x80004, "/lab/file", "compressed");
    changed(&f, file + 108, 4, UINT32_MAX, "/lab/file", "size");
    changed(&f, root, 2, 0, "/lab/file", "extent header");
    changed(&f, root + 4, 2, 5, "/lab/file", "extent header");
    changed(&f, root + 6, 2, 2, "/lab/file", "extent depth");
    changed(&f, root + 16, 2, 0, "/lab/file", "extent length");
    changed(&f, root + 18, 2, 1, "/lab/file", "block range");
    changed(&f, root + 20, 4, 63, "/lab/file", "block range");
    changed(&f, root + 24, 4, 2, "/lab/file", "order");
    changed(&f, root + 24, 4, UINT32_MAX, "/lab/file", "logical block range");
    changed(&f, root + 32, 4, 19, "/lab/file", "overlapping");
    changed(&f, root + 44, 4, 64, "/lab/file", "block range");
    extent_header(p, 0, 4, 0);
    put_le(f.data + file + 108, 1, 4);
    write_fixture(&f);
    result = inspect(&f, "/lab/file", 0, NULL);
    assert(result.mapping.count == 1 && result.meta.size == 4294983687);
    range_at(&result, 0, MAP_HOLE, 0, 4294983687, 0);
    free(result.mapping.ranges);
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_length_boundary(void)
{
    char path[] = "/tmp/extinspect-length-XXXXXX";
    struct fixture f = make_fixture(path, 1);
    /* A sparse backing file leaves room for a 32768-block initialized extent.
       Use inode 5 in group 0 so the larger groups need no extra test data. */
    put_le(f.data + 1024 + 4, 65536, 4);
    put_le(f.data + 1024 + 32, 32768, 4);
    put_le(f.data + 1024 + 36, 32768, 4);
    f.data[4 * 4096] |= 0x10;
    put_le(f.data + 10 * 4096 + 16, 5, 4);
    unsigned char *file = f.data + 5 * 4096 + 1024;
    inode(file, S_IFREG | 0600, 32769 * 4096, 1);
    put_le(file + 32, 0x80000, 4);
    extent_header(file + 40, 2, 4, 0);
    extent(file + 52, 0, 32768, 1024);
    extent(file + 64, 32768, 32769, 34000);
    write_fixture(&f);
    assert(ftruncate(f.fd, 65536 * 4096) == 0);
    struct image_result result = inspect(&f, "/lab/file", 0, NULL);
    range_at(&result, 0, MAP_DATA, 0, 134217728, 4194304);
    range_at(&result, 1, MAP_UNWRITTEN, 134217728, 4096, 139264000);
    free(result.mapping.ranges);
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_extent_leaves(void)
{
    char path[] = "/tmp/extinspect-leaves-XXXXXX";
    struct fixture f = make_fixture(path, 1);
    const size_t lab = 5 * 4096 + 512;
    const size_t file = 37 * 4096;
    const size_t root = file + 40;
    const size_t leaf = 12 * 4096;
    unsigned char *p = f.data + root;
    put_le(f.data + file + 4, 6 * 4096, 4);
    extent_header(p, 2, 4, 1);
    put_le(p + 16, 12, 4);
    put_le(p + 24, 3, 4);
    put_le(p + 28, 13, 4);
    extent_header(f.data + leaf, 1, 340, 0);
    extent(f.data + leaf + 12, 0, 2, 20);
    extent_header(f.data + 13 * 4096, 1, 340, 0);
    extent(f.data + 13 * 4096 + 12, 3, 0x8001, 19);
    write_fixture(&f);
    struct image_result result = inspect(&f, "/lab/file", 0, NULL);
    assert(result.mapping.count == 4);
    range_at(&result, 0, MAP_DATA, 0, 8192, 81920);
    range_at(&result, 1, MAP_HOLE, 8192, 4096, 0);
    range_at(&result, 2, MAP_UNWRITTEN, 12288, 4096, 77824);
    range_at(&result, 3, MAP_HOLE, 16384, 8192, 0);
    const struct map_source *src = &result.mapping.ranges[2].source;
    assert(src->root_index == 1 && src->block == 13 && src->entry == 0);
    free(result.mapping.ranges);
    changed(&f, root + 2, 2, 0, "/lab/file", "empty");
    changed(&f, root + 20, 2, 1, "/lab/file", "block range");
    changed(&f, root + 24, 4, 0, "/lab/file", "order");
    changed(&f, root + 28, 4, 12, "/lab/file", "repeated");
    changed(&f, leaf + 2, 2, 0, "/lab/file", "empty");
    changed(&f, leaf + 2, 2, 341, "/lab/file", "header");
    changed(&f, leaf + 4, 2, 4, "/lab/file", "header");
    changed(&f, leaf + 6, 2, 1, "/lab/file", "depth");
    changed(&f, leaf + 12, 4, 1, "/lab/file", "index");
    changed(&f, leaf + 16, 2, 4, "/lab/file", "order");
    changed(&f, leaf + 20, 4, 12, "/lab/file", "repeated");
    changed(&f, 13 * 4096 + 20, 4, 20, "/lab/file", "overlapping");

    /* Put the directory's only data extent in an external leaf. */
    extent_header(f.data + lab + 40, 1, 4, 1);
    put_le(f.data + lab + 56, 14, 4);
    put_le(f.data + lab + 60, 0, 4);
    extent_header(f.data + 14 * 4096, 1, 340, 0);
    extent(f.data + 14 * 4096 + 12, 0, 2, 9);
    write_fixture(&f);
    assert(expect(&f, "/lab/file", 0, NULL).inode == 17);
    changed(&f, 14 * 4096 + 16, 2, 0x8002, "/lab/file", "directory extent");
    assert(close(f.fd) == 0 && unlink(path) == 0);
    free(f.data);
}

static void test_profile(int ext4)
{
    char image[] = "/tmp/extinspect-image-XXXXXX";
    struct fixture f = make_fixture(image, ext4);
    const uint32_t bs = f.block_size;
    const uint32_t gdt = ext4 ? bs : 2 * bs;
    const uint32_t lab = 5 * bs + 512;
    struct image_location loc = expect(&f, "/", 0, NULL);
    assert(loc.inode == 2 && loc.group == 0 && loc.index == 1 && loc.offset == 5 * bs + 256);
    loc = expect(&f, "//lab//file", 0, NULL);
    assert(loc.inode == f.ipg + 1 && loc.group == 1 && loc.index == 0 && loc.offset == 37 * bs);
    loc = expect(&f, "/lab/sym", 0, NULL);
    assert(loc.inode == 4);
    expect(&f, "/lab/", 0, NULL);
    expect(&f, "/lab/miss", 2, "find");
    expect(&f, "/lab/file/child", 2, "directory");
    expect(&f, "/lab/file/", 2, "directory");
    expect(&f, "/lab/sym/child", 3, "symlink");
    changed(&f, 1024 + 56, 2, 0, "/", "magic");
    changed(&f, 1024 + 58, 2, 3, "/", "clean");
    changed(&f, 1024 + 58, 2, 5, "/", "clean");
    changed(&f, 1024 + 88, 2, 128, "/", "inode size");
    changed(&f, 1024 + 254, 2, 64, "/", "descriptor size");
    changed(&f, 1024 + 96, 4, (ext4 ? 0x42 : 0x02) | 4, "/", "recovery");
    changed(&f, 1024 + 96, 4, (ext4 ? 0x42 : 0x02) | 0x80, "/", "feature");
    changed(&f, 1024 + 32, 4, 0, "/", "geometry");
    changed(&f, gdt + 40, 4, 300, "/lab/file", "inode table");
    changed(&f, 36 * bs, 1, 0, "/lab/file", "allocated");
    changed(&f, 37 * bs + 26, 2, 0, "/lab/file", "link count");
    changed(&f, 37 * bs + 128, 2, 132, "/lab/file", "extra inode");
    changed(&f, 37 * bs + 128, 2, 7, "/lab/file", "extra inode");
    changed(&f, 10 * bs + 16, 4, 2 * f.ipg + 1, "/lab/file", "inode number");
    changed(&f, 10 * bs + 23, 1, 2, "/lab/file", "type");
    const off_t type_offset = 10 * bs + 23;
    assert(pwrite(f.fd, (unsigned char[]){0}, 1, type_offset) == 1);
    assert(expect(&f, "/lab/file", 0, NULL).inode == f.ipg + 1);
    assert(pwrite(f.fd, f.data + type_offset, 1, type_offset) == 1);
    changed(&f, 10 * bs + 4, 2, 0, "/lab/file", "record length");
    changed(&f, 10 * bs + 4, 2, 10, "/lab/file", "record length");
    changed(&f, 10 * bs + 4, 2, bs + 4, "/lab/file", "record length");
    changed(&f, 10 * bs + 6, 1, 20, "/lab/file", "record length");
    changed(&f, lab + 32, 4, ext4 ? 0x81000 : 0x1000, "/lab/file", "indexed");
    test_feature_differences(&f, ext4);
    test_metadata(&f);
    if (ext4) {
        changed(&f, lab + 46, 2, 2, "/lab/file", "extent depth");
        changed(&f, lab + 42, 2, 5, "/lab/file", "extent header");
        changed(&f, lab + 56, 2, 0x8001, "/lab/file", "extent length");
        changed(&f, lab + 60, 4, 64, "/lab/file", "block range");
    } else {
        changed(&f, lab + 4, 4, 13 * bs - 1, "/lab/file", "directory size");
        changed(&f, lab + 40, 4, 65, "/lab/file", "block range");
        changed(&f, lab + 40, 4, 10, "/lab/file", "repeated");
    }
    assert(ftruncate(f.fd, (off_t)f.size - 1) == 0);
    expect(&f, "/", 3, "truncated");
    assert(ftruncate(f.fd, 1000) == 0);
    expect(&f, "/", 3, "truncated");
    assert(close(f.fd) == 0 && unlink(image) == 0);
    free(f.data);
}

int main(void)
{
    test_reads();
    test_indirect_directory();
    test_double_indirect();
    test_single_indirect();
    test_extent_leaves();
    test_length_boundary();
    test_inode_extents();
    test_profile(0);
    test_profile(1);
    struct image_result result;
    struct image_error error;
    assert(inspect_image("/tmp", "/", &result, &error) == 2);
    assert(strstr(error.reason, "regular image") != NULL);
    printf("PASS: %u synthetic image inspections plus bounded I/O checks\n", inspections);
}
