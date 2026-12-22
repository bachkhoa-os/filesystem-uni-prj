#include "extinspect.h"

#include <assert.h>
#include <errno.h>
#include <linux/fiemap.h>
#include <locale.h>
#include <pty.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Exercise the same tty detection and column count as the CLI. */
static FILE *terminal(int *master, unsigned short columns)
{
    struct winsize size = {.ws_row = 40, .ws_col = columns};
    int slave;
    assert(openpty(master, &slave, NULL, NULL, &size) == 0);
    FILE *stream = fdopen(slave, "w");
    assert(stream);
    return stream;
}

static char *capture(FILE *stream, int master)
{
    assert(fclose(stream) == 0);
    size_t used = 0;
    char *text = malloc(8192);
    assert(text);
    for (;;) {
        assert(used < 8191);
        ssize_t n = read(master, text + used, 8191 - used);
        if (n <= 0) {
            assert(n == 0 || errno == EIO);
            break;
        }
        used += (size_t)n;
    }
    text[used] = '\0';
    assert(close(master) == 0);
    return text;
}

static void check_width(const char *text, size_t columns)
{
    while (*text) {
        size_t length = strcspn(text, "\r\n");
        assert(length <= columns);
        text += length;
        text += strspn(text, "\r\n");
    }
}

static char *render(const struct file_meta *meta)
{
    char *output = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&output, &size);

    assert(stream != NULL);
    report_metadata(stream, meta);
    assert(fclose(stream) == 0);
    return output;
}

static void test_image_sources(void)
{
    struct map_range ranges[] = {
        {.kind = MAP_DATA, .logical = 0, .length = 2048, .physical = 18432,
         .source = {.kind = SOURCE_POINTER, .entry = 0, .last_entry = 1}},
        {.kind = MAP_HOLE, .logical = 2048, .length = 10240,
         .source = {.kind = SOURCE_POINTER, .entry = 2, .last_entry = 11}},
        {.kind = MAP_DATA, .logical = 12288, .length = 262144, .physical = 22528,
         .source = {.kind = SOURCE_POINTER, .root_index = 12, .block = 21, .last_entry = 255}},
        {.kind = MAP_DATA, .logical = 274432, .length = 10, .physical = 307200,
         .source = {.kind = SOURCE_POINTER, .root_index = 13, .parent = 278, .block = 279}},
    };
    struct image_result result = {
        .block_size = 1024, .location = {.inode = 22},
        .meta = {.mask = STATX_TYPE | STATX_MODE | STATX_SIZE | STATX_INO,
                 .ino = 22, .mode = S_IFREG | 0644, .size = 274442},
        .mapping = {.ranges = ranges, .count = 4, .status = MAPPING_COMPLETE},
    };
    char *output = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&output, &size);
    assert(stream != NULL);
    report_image(stream, "/test", &result);
    assert(fclose(stream) == 0);
    assert(strstr(output, "[mapping]\nblock size: 1024 bytes"));
    assert(strstr(output, "image_off_bytes fs_block source"));
    assert(strstr(output, "DATA 0 2048 18432 18 i_block[0..1]"));
    assert(strstr(output, "HOLE 2048 10240 - - i_block[2..11]"));
    assert(strstr(output, "i_block[12] -> block 21[0..255]"));
    assert(strstr(output, "DATA 274432 10 307200 300 i_block[13] -> block 278[0] -> block 279[0]"));
    free(output);

    int master;
    assert(setenv("TERM", "xterm-256color", 1) == 0);
    assert(setenv("NO_COLOR", "1", 1) == 0);
    stream = terminal(&master, 120);
    report_image(stream, "/test", &result);
    output = capture(stream, master);
    assert(strstr(output, "EXTINSPECT  /  IMAGE"));
    assert(strstr(output, "INODE LOCATION") && strstr(output, "FILE METADATA"));
    assert(strstr(output, "TIMESTAMPS (UTC)") && strstr(output, "unavailable"));
    assert(strstr(output, "BLOCK MAPPING") && strstr(output, "4 ranges"));
    assert(strstr(output, "File offset (B)") && strstr(output, "Image offset (B)"));
    assert(strstr(output, "0644 (rw-r--r--)") && strstr(output, "274,442 bytes"));
    assert(strstr(output, "Direct") && strstr(output, "Single indirect") && strstr(output, "Double indirect"));
    assert(strstr(output, "MAPPING SOURCES") && strstr(output, "[4]"));
    assert(strstr(output, "i_block[13] -> block 278[0] -> block 279[0]"));
    assert(!strchr(output, '\033'));
    check_width(output, 120);
    free(output);

    stream = terminal(&master, 80);
    report_image(stream, "/a/very/long/path/with/enough/characters/to/require/another/line/at/80/end.bin",
                 &result);
    output = capture(stream, master);
    check_width(output, 80);
    assert(strstr(output, "end.bin") && strstr(output, "FS block"));
    /* Numbers end under their column headings, including the short final run. */
    const char *header = strstr(output, "  #");
    assert(header);
    const char *last = strstr(header, "  4 ");
    assert(last && strstr(last, "300") && strstr(header, "FS block"));
    assert(strstr(last, "300") + 3 - last == strstr(header, "FS block") + 8 - header);
    free(output);

    stream = terminal(&master, 40);
    report_image(stream, "/test", &result);
    output = capture(stream, master);
    check_width(output, 40);
    assert(strstr(output, "[4]  DATA") && strstr(output, "307,200"));
    assert(strstr(output, "block 279[0]"));
    free(output);
}

static void test_live_terminal(void)
{
    assert(setenv("TERM", "xterm-256color", 1) == 0);
    assert(setenv("NO_COLOR", "1", 1) == 0);
    struct file_meta meta = {
        .mask = STATX_MODE | STATX_SIZE | STATX_BLOCKS | STATX_BTIME,
        .mode = S_IFREG | 07754, .size = 275456, .blocks = 544,
        .btime = {.seconds = -1, .nanoseconds = 1},
    };
    struct map_range ranges[] = {
        {.kind = MAP_HOLE, .length = 4096},
        {.kind = MAP_UNKNOWN, .logical = 4096, .length = 4096,
         .flags = FIEMAP_EXTENT_DELALLOC | 0x80000000},
        {.kind = MAP_UNWRITTEN, .logical = 8192, .physical = 16384, .length = 267264,
         .flags = FIEMAP_EXTENT_UNWRITTEN | FIEMAP_EXTENT_LAST},
    };
    struct file_mapping mapping = {.ranges = ranges, .count = 3, .status = MAPPING_COMPLETE};
    int master;
    FILE *stream = terminal(&master, 160);
    report_live(stream, "test\033[2J", &meta, &mapping);
    char *output = capture(stream, master);
    check_width(output, 160);
    assert(strstr(output, "EXTINSPECT  /  LIVE") && strstr(output, "test\\x1B[2J"));
    assert(strstr(output, "Inode         unavailable") && strstr(output, "Mode          unavailable"));
    assert(strstr(output, "7754 (rwsr-sr-T)") && strstr(output, "275,456 bytes (269 KiB)"));
    assert(strstr(output, "544 sectors of 512 B") && strstr(output, "1969-12-31 23:59:59.000000001"));
    assert(strstr(output, "Device offset (B)") && strstr(output, "FIEMAP flags"));
    assert(!strstr(output, "FS block") && !strstr(output, "MAPPING SOURCES"));
    assert(strstr(output, "unknown") && strstr(output, "0x80000004 DELALLOC unknown-bits=0x80000000"));
    assert(strstr(output, "16,384") && strstr(output, "0x00000801 LAST UNWRITTEN"));
    assert(!strchr(output, '\033'));
    free(output);

    assert(unsetenv("NO_COLOR") == 0);
    stream = terminal(&master, 80);
    report_live(stream, "/test", &meta, &mapping);
    output = capture(stream, master);
    assert(strstr(output, "\033[1;36mEXTINSPECT") && strstr(output, "\033[0m"));
    assert(strstr(output, "\033[1;35mUNWRITTEN") && strstr(output, "\033[1;33mHOLE"));
    free(output);

    assert(setenv("TERM", "dumb", 1) == 0);
    meta.size = UINT64_MAX;
    ranges[2].physical = UINT64_MAX - 267264;
    stream = terminal(&master, 80);
    report_live(stream, "/test", &meta, &mapping);
    output = capture(stream, master);
    assert(!strchr(output, '\033') && strstr(output, "===="));
    assert(strstr(output, "18,446,744,073,709,551,615 bytes"));
    assert(strstr(output, "18,446,744,073,709,284,351"));
    check_width(output, 80);
    free(output);

    meta.size = meta.blocks = 1;
    ranges[0] = (struct map_range){.kind = MAP_UNKNOWN, .length = 1,
        .flags = FIEMAP_EXTENT_LAST | FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC};
    mapping.count = 1;
    stream = terminal(&master, 80);
    report_live(stream, "/tiny", &meta, &mapping);
    output = capture(stream, master);
    assert(strstr(output, "1 byte ") && strstr(output, "1 sector of 512 B"));
    assert(strstr(output, "1 range") && strstr(output, "# Kind"));
    assert(strstr(output, "unknown 0x00000007 LAST UNKNOWN DELALLOC"));
    check_width(output, 80);
    free(output);
}

static void test_mapping_notices(void)
{
    assert(setenv("NO_COLOR", "1", 1) == 0);
    const struct file_meta meta = {0};
    const struct file_mapping cases[] = {
        {.status = MAPPING_EMPTY},
        {.status = MAPPING_UNAVAILABLE, .error = ENODATA},
        {.status = MAPPING_UNAVAILABLE, .error = EOPNOTSUPP},
        {.status = MAPPING_FAILED, .error = EIO},
    };
    const char *expected[] = {"no mapping (size 0)", "file size unavailable",
                              "FIEMAP unsupported", "mapping incomplete"};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        int master;
        FILE *stream = terminal(&master, 40);
        report_live(stream, "/test", &meta, &cases[i]);
        char *output = capture(stream, master);
        check_width(output, 40);
        assert(strstr(output, "BLOCK MAPPING") && strstr(output, expected[i]));
        assert(!strstr(output, "FIEMAP flags") && !strstr(output, "MAPPING SOURCES"));
        free(output);
    }
}

static void test_extent_terminal(void)
{
    struct map_range ranges[] = {
        {.kind = MAP_DATA, .length = 4096, .physical = 8192,
         .source = {.kind = SOURCE_EXTENT, .block = 123, .entry = 1}},
        {.kind = MAP_HOLE, .logical = 4096, .length = 4096, .source = {.kind = SOURCE_GAP}},
    };
    struct image_result image = {
        .block_size = 4096, .location = {.inode = 42},
        .meta = {.mask = STATX_TYPE | STATX_MODE | STATX_SIZE | STATX_INO,
                 .mode = S_IFREG | 0644, .ino = 42, .size = 8192},
        .mapping = {.status = MAPPING_COMPLETE, .ranges = ranges, .count = 2},
    };
    assert(setenv("TERM", "xterm", 1) == 0);
    assert(setenv("NO_COLOR", "1", 1) == 0);
    int utf8 = setlocale(LC_CTYPE, "C.UTF-8") != NULL;
    int master;
    FILE *stream = terminal(&master, 80);
    report_image(stream, "/lab/tệp.bin", &image);
    char *output = capture(stream, master);
    assert(strstr(output, "ext4") && strstr(output, "4,096 bytes"));
    assert(strstr(output, "Extent leaf") && strstr(output, "Extent gap"));
    assert(strstr(output, "extent leaf block 123, entry 1"));
    if (utf8) {
        assert(strstr(output, "━") && strstr(output, "─") && strstr(output, "→"));
        assert(strstr(output, "/lab/tệp.bin"));
    }
    free(output);

    image.meta.mode = S_IFLNK | 0777;
    image.mapping = (struct file_mapping){0};
    stream = terminal(&master, 80);
    report_image(stream, "/link", &image);
    output = capture(stream, master);
    assert(strstr(output, "INODE LOCATION") && strstr(output, "mapping not decoded (symbolic link)"));
    assert(!strstr(output, "MAPPING SOURCES"));
    free(output);

    size_t size = 0;
    stream = open_memstream(&output, &size);
    assert(stream != NULL);
    report_image(stream, "/link", &image);
    assert(fclose(stream) == 0);
    assert(strstr(output, "[mapping]\nmapping not decoded (symbolic link)\n"));
    free(output);
    assert(setlocale(LC_CTYPE, "C"));
}

static void test_usage(void)
{
    int master;
    assert(setenv("TERM", "xterm", 1) == 0);
    assert(unsetenv("NO_COLOR") == 0);
    FILE *stream = terminal(&master, 80);
    report_usage(stream);
    char *output = capture(stream, master);
    assert(strstr(output, "\033[1;31mextinspect: usage:") && strstr(output, "\033[0m"));
    free(output);
}

int main(void)
{
    test_image_sources();
    test_live_terminal();
    test_mapping_notices();
    test_extent_terminal();
    test_usage();
    struct file_meta meta = {
        .mask = STATX_SIZE | STATX_UID | STATX_MODE | STATX_BTIME,
        .ino = 42,
        .mode = S_IFREG | 0640,
        .uid = 0,
        .gid = 12,
        .links = 7,
        .size = 0,
        .blocks = 9,
        .btime = { .seconds = -1, .nanoseconds = 1 },
    };
    char *output = render(&meta);

    assert(strstr(output, "inode: unavailable\n") != NULL);
    assert(strstr(output, "mode: unavailable\n") != NULL);
    assert(strstr(output, "permissions: 0640\n") != NULL);
    assert(strstr(output, "uid: 0\n") != NULL);
    assert(strstr(output, "gid: unavailable\n") != NULL);
    assert(strstr(output, "links: unavailable\n") != NULL);
    assert(strstr(output, "size: 0 bytes\n") != NULL);
    assert(strstr(output, "allocated: unavailable\n") != NULL);
    assert(strstr(output, "atime: unavailable\n") != NULL);
    assert(strstr(output, "mtime: unavailable\n") != NULL);
    assert(strstr(output, "ctime: unavailable\n") != NULL);
    assert(strstr(output, "btime: -1 s + 000000001 ns since Unix epoch\n") != NULL);
    free(output);

    meta.mask = STATX_TYPE | STATX_BTIME;
    meta.btime = (struct file_time) {0};
    output = render(&meta);
    assert(strstr(output, "mode: unavailable\n") != NULL);
    assert(strstr(output, "permissions: unavailable\n") != NULL);
    assert(strstr(output, "btime: 0 s + 000000000 ns since Unix epoch\n") != NULL);
    free(output);

    puts("PASS: 18 synthetic metadata, mapping and terminal report cases");
    return 0;
}
