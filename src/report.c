#include "extinspect.h"

#include <errno.h>
#include <inttypes.h>
#include <langinfo.h>
#include <linux/fiemap.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

static const char *const kinds[] = {
    [MAP_DATA] = "DATA", [MAP_UNWRITTEN] = "UNWRITTEN",
    [MAP_HOLE] = "HOLE", [MAP_UNKNOWN] = "UNKNOWN",
};

static void print_number(FILE *stream, const char *name, uint32_t mask,
                         uint32_t bit, uint64_t value, const char *unit)
{
    if (mask & bit)
        fprintf(stream, "%s: %" PRIu64 "%s\n", name, value, unit);
    else
        fprintf(stream, "%s: unavailable\n", name);
}

static void print_time(FILE *stream, const char *name, uint32_t mask,
                       uint32_t bit, struct file_time time)
{
    if (mask & bit) {
        fprintf(stream, "%s: %" PRId64 " s + %09" PRIu32 " ns since Unix epoch\n",
                name, time.seconds, time.nanoseconds);
    } else {
        fprintf(stream, "%s: unavailable\n", name);
    }
}

void report_metadata(FILE *stream, const struct file_meta *meta)
{
    uint32_t mask = meta->mask;
    uint32_t mode_bits = STATX_TYPE | STATX_MODE;

    fputs("[metadata]\n", stream);
    print_number(stream, "inode", mask, STATX_INO, meta->ino, "");
    if ((mask & mode_bits) == mode_bits)
        fprintf(stream, "mode: %07o\n", (unsigned int)meta->mode);
    else
        fputs("mode: unavailable\n", stream);

    if (mask & STATX_MODE)
        fprintf(stream, "permissions: %04o\n", (unsigned int)(meta->mode & 07777));
    else
        fputs("permissions: unavailable\n", stream);

    print_number(stream, "uid", mask, STATX_UID, meta->uid, "");
    print_number(stream, "gid", mask, STATX_GID, meta->gid, "");
    print_number(stream, "links", mask, STATX_NLINK, meta->links, "");
    print_number(stream, "size", mask, STATX_SIZE, meta->size, " bytes");
    print_number(stream, "allocated", mask, STATX_BLOCKS, meta->blocks, " sectors of 512 B");
    print_time(stream, "atime", mask, STATX_ATIME, meta->atime);
    print_time(stream, "mtime", mask, STATX_MTIME, meta->mtime);
    print_time(stream, "ctime", mask, STATX_CTIME, meta->ctime);
    print_time(stream, "btime", mask, STATX_BTIME, meta->btime);
}

/* Sized for all flag names together, the raw mask and unknown bits. */
enum { FLAG_SIZE = 192, SOURCE_SIZE = 128 };

static void format_flags(char text[FLAG_SIZE], uint32_t flags)
{
    static const struct {
        uint32_t bit;
        const char *name;
    } names[] = {
        {FIEMAP_EXTENT_LAST, "LAST"},
        {FIEMAP_EXTENT_UNKNOWN, "UNKNOWN"},
        {FIEMAP_EXTENT_DELALLOC, "DELALLOC"},
        {FIEMAP_EXTENT_ENCODED, "ENCODED"},
        {FIEMAP_EXTENT_DATA_ENCRYPTED, "DATA_ENCRYPTED"},
        {FIEMAP_EXTENT_NOT_ALIGNED, "NOT_ALIGNED"},
        {FIEMAP_EXTENT_DATA_INLINE, "DATA_INLINE"},
        {FIEMAP_EXTENT_DATA_TAIL, "DATA_TAIL"},
        {FIEMAP_EXTENT_UNWRITTEN, "UNWRITTEN"},
        {FIEMAP_EXTENT_MERGED, "MERGED"},
        {FIEMAP_EXTENT_SHARED, "SHARED"},
    };
    size_t used = snprintf(text, FLAG_SIZE, "0x%08" PRIx32, flags);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && used < FLAG_SIZE; ++i) {
        if (flags & names[i].bit) {
            used += snprintf(text + used, FLAG_SIZE - used, " %s", names[i].name);
            flags &= ~names[i].bit;
        }
    }
    if (flags != 0 && used < FLAG_SIZE)
        snprintf(text + used, FLAG_SIZE - used, " unknown-bits=0x%08" PRIx32, flags);
}

static void format_source(char text[SOURCE_SIZE], const struct map_source *source,
                          const char *arrow)
{
    char slots[24], parent[48] = "";
    switch (source->kind) {
    case SOURCE_POINTER:
        if (source->entry == source->last_entry)
            snprintf(slots, sizeof(slots), "[%u]", source->entry);
        else
            snprintf(slots, sizeof(slots), "[%u..%u]", source->entry, source->last_entry);
        if (source->block) {
            if (source->parent)
                snprintf(parent, sizeof(parent), " %s block %" PRIu32 "[%u]",
                         arrow, source->parent, source->parent_entry);
            snprintf(text, SOURCE_SIZE, "i_block[%u]%s %s block %" PRIu32 "%s",
                     source->root_index, parent, arrow, source->block, slots);
        } else
            snprintf(text, SOURCE_SIZE, "i_block%s", slots);
        break;
    case SOURCE_EXTENT:
        if (source->block)
            snprintf(text, SOURCE_SIZE, "inode index %u %s extent leaf block %" PRIu32 ", entry %u",
                     source->root_index, arrow, source->block, source->entry);
        else
            snprintf(text, SOURCE_SIZE, "inode extent %u", source->entry);
        break;
    case SOURCE_GAP:
        strcpy(text, "extent gap");
        break;
    case SOURCE_FIEMAP:
        strcpy(text, "FIEMAP");
        break;
    }
}

static bool has_mapping(uint16_t mode)
{
    return S_ISREG(mode) || S_ISDIR(mode);
}

static const char *type_notice(uint16_t mode)
{
    return S_ISLNK(mode) ? "mapping not decoded (symbolic link)" : "mapping not decoded (special file)";
}

static const char *mapping_notice(const struct file_mapping *mapping, const char **reason)
{
    *reason = NULL;
    switch (mapping->status) {
    case MAPPING_EMPTY:
        return "no mapping (size 0)";
    case MAPPING_UNAVAILABLE:
        *reason = mapping->error == ENODATA ? "(file size unavailable)" : "(FIEMAP unsupported)";
        return "mapping unavailable";
    case MAPPING_FAILED:
        *reason = strerror(mapping->error);
        return "mapping incomplete (FIEMAP):";
    case MAPPING_COMPLETE:
        return NULL;
    }
    return NULL;
}

/* Image and live rows share the first four columns used for comparison. */
static void print_mapping(FILE *stream, const struct file_mapping *mapping, uint32_t block_size)
{
    fputs("[mapping]\n", stream);
    if (block_size)
        fprintf(stream, "block size: %" PRIu32 " bytes\n", block_size);
    const char *reason;
    const char *notice = mapping_notice(mapping, &reason);
    if (notice) {
        fprintf(stream, "%s%s%s\n", notice, reason ? " " : "", reason ? reason : "");
        return;
    }
    fputs(block_size ? "kind logical_off_bytes length_bytes image_off_bytes fs_block source\n"
                     : "kind logical_off_bytes length_bytes device_off_bytes flags\n", stream);
    for (size_t i = 0; i < mapping->count; ++i) {
        const struct map_range *range = &mapping->ranges[i];
        fprintf(stream, "%s %" PRIu64 " %" PRIu64 " ",
                kinds[range->kind], range->logical, range->length);
        if (range->kind == MAP_HOLE)
            fputs("-", stream);
        else if (range->kind == MAP_UNKNOWN)
            fputs("unknown", stream);
        else
            fprintf(stream, "%" PRIu64, range->physical);
        fputc(' ', stream);
        char detail[FLAG_SIZE];
        if (block_size) {
            if (range->kind == MAP_HOLE)
                fputs("- ", stream);
            else
                fprintf(stream, "%" PRIu64 " ", range->physical / block_size);
            format_source(detail, &range->source, "->");
        } else {
            format_flags(detail, range->flags);
        }
        fprintf(stream, "%s\n", detail);
    }
}

void report_mapping(FILE *stream, const struct file_mapping *mapping)
{
    print_mapping(stream, mapping, 0);
}

/* Only interactive output uses this layout. Keep the pipe format above stable. */
struct terminal {
    FILE *out;
    int width;
    bool color;
    bool utf8;
};

#define RESET   "\033[0m"
#define MUTED   "\033[2m"
#define BRIGHT  "\033[1m"
#define CYAN    "\033[1;36m"
#define RED     "\033[1;31m"
#define GREEN   "\033[1;32m"
#define YELLOW  "\033[1;33m"
#define MAGENTA "\033[1;35m"

static bool terminal_init(struct terminal *t, FILE *stream)
{
    *t = (struct terminal){.out = stream};
    int fd = fileno(stream);
    if (fd < 0 || !isatty(fd))
        return false;

    struct winsize size = {0};
    const char *term = getenv("TERM");
    bool dumb = term && strcmp(term, "dumb") == 0;
    t->width = 80;
    if (ioctl(fd, TIOCGWINSZ, &size) == 0 && size.ws_col)
        t->width = size.ws_col;
    t->color = !dumb && !getenv("NO_COLOR");
    t->utf8 = !dumb && strcmp(nl_langinfo(CODESET), "UTF-8") == 0;
    return true;
}

static void style(const struct terminal *t, const char *code)
{
    if (t->color)
        fputs(code, t->out);
}

static void rule(const struct terminal *t, int length, bool heavy)
{
    const char *symbol = t->utf8 ? (heavy ? "━" : "─") : (heavy ? "=" : "-");
    style(t, MUTED);
    for (int i = 0; i < length; ++i)
        fputs(symbol, t->out);
    style(t, RESET);
}

/* Count display cells, never splitting a multibyte path or sending its control
 * bytes to the terminal. Continuations start in the same column as the value. */
static void wrapped(const struct terminal *t, const char *text, int indent, bool literal)
{
    int column = indent;
    mbstate_t state = {0};
    while (*text) {
        if (*text == ' ' && column + 1 + (int)strcspn(text + 1, " ") > t->width) {
            fprintf(t->out, "\n%*s", indent, "");
            column = indent;
            if (!literal) {
                ++text;
                continue;
            }
        }
        wchar_t wc;
        size_t n = mbrtowc(&wc, text, MB_CUR_MAX, &state);
        int cells = n > MB_CUR_MAX ? -1 : wcwidth(wc);
        if (cells < 0) {
            state = (mbstate_t){0};
            n = 1;
        }
        int width = cells < 0 ? 4 : cells;
        if (column > indent && column + width > t->width) {
            fprintf(t->out, "\n%*s", indent, "");
            column = indent;
        }
        if (cells < 0)
            fprintf(t->out, "\\x%02X", (unsigned char)*text);
        else
            fwrite(text, 1, n, t->out);
        text += n;
        column += width;
    }
}

static void heading(const struct terminal *t, const char *title, bool top)
{
    if (!top)
        fputc('\n', t->out);
    style(t, CYAN);
    wrapped(t, title, 0, false);
    style(t, RESET);
    fputc('\n', t->out);
    rule(t, t->width, top);
    fputs(top ? "\n\n" : "\n", t->out);
}

enum { VALUE_COLUMN = 16, SECOND_COLUMN = 42 };

static void label(const struct terminal *t, const char *name)
{
    style(t, MUTED);
    fprintf(t->out, "%-*s", VALUE_COLUMN - 2, name);
    style(t, RESET);
}

static void field_value(const struct terminal *t, const char *name, const char *value, bool literal)
{
    fputs("  ", t->out);
    int indent = VALUE_COLUMN;
    if (t->width < 48 && indent + (int)strlen(value) > t->width) {
        indent = t->width < 33 ? 2 : 4;
        style(t, MUTED);
        fprintf(t->out, "%s\n%*s", name, indent, "");
        style(t, RESET);
    } else
        label(t, name);
    style(t, BRIGHT);
    wrapped(t, value, indent, literal);
    style(t, RESET);
    fputc('\n', t->out);
}

static void field(const struct terminal *t, const char *name, const char *value)
{
    field_value(t, name, value, false);
}

static void pair(const struct terminal *t, const char *name, const char *value,
                 const char *other, const char *second)
{
    int gap = SECOND_COLUMN - VALUE_COLUMN - (int)strlen(value);
    if (t->width < 72 || gap < 2 || SECOND_COLUMN + VALUE_COLUMN - 2 + (int)strlen(second) > t->width) {
        field(t, name, value);
        field(t, other, second);
        return;
    }
    fputs("  ", t->out);
    label(t, name);
    style(t, BRIGHT);
    fprintf(t->out, "%s%*s", value, gap, "");
    style(t, RESET);
    label(t, other);
    style(t, BRIGHT);
    fprintf(t->out, "%s\n", second);
    style(t, RESET);
}

/* A uint64_t has at most 20 digits and six thousands separators. */
static void grouped(char out[32], uint64_t value)
{
    char digits[21];
    int length = snprintf(digits, sizeof(digits), "%" PRIu64, value);
    for (int i = 0; i < length; ++i) {
        if (i && (length - i) % 3 == 0)
            *out++ = ',';
        *out++ = digits[i];
    }
    *out = '\0';
}

static void byte_count(char out[80], uint64_t bytes, bool human)
{
    static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    char number[32];
    grouped(number, bytes);
    if (!human || bytes < 1024) {
        snprintf(out, 80, "%s %s", number, bytes == 1 ? "byte" : "bytes");
        return;
    }
    unsigned unit = 0;
    double scaled = (double)bytes;
    while (scaled >= 1024 && unit + 1 < sizeof(units) / sizeof(*units)) {
        scaled /= 1024;
        ++unit;
    }
    snprintf(out, 80, "%s bytes (%.*f %s)", number, scaled == (unsigned)scaled ? 0 : 1,
             scaled, units[unit]);
}

static void permissions(char out[32], uint16_t mode)
{
    char bits[] = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i)
        if (!(mode & (0400 >> i)))
            bits[i] = '-';
    if (mode & S_ISUID)
        bits[2] = mode & S_IXUSR ? 's' : 'S';
    if (mode & S_ISGID)
        bits[5] = mode & S_IXGRP ? 's' : 'S';
    if (mode & S_ISVTX)
        bits[8] = mode & S_IXOTH ? 't' : 'T';
    snprintf(out, 32, "%04o (%s)", mode & 07777, bits);
}

static void timestamp(const struct terminal *t, const char *name, bool valid, struct file_time time)
{
    char date[40], value[80] = "unavailable";
    time_t seconds = time.seconds;
    struct tm utc;
    if (valid) {
        if ((int64_t)seconds == time.seconds && gmtime_r(&seconds, &utc) &&
            strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", &utc))
            snprintf(value, sizeof(value), "%s.%09" PRIu32, date, time.nanoseconds);
        else
            snprintf(value, sizeof(value), "%" PRId64 " s + %09" PRIu32 " ns since Unix epoch",
                     time.seconds, time.nanoseconds);
    }
    field(t, name, value);
}

static void terminal_metadata(const struct terminal *t, const struct file_meta *meta)
{
    uint32_t mask = meta->mask;
    const uint32_t full_mode = STATX_TYPE | STATX_MODE;
    char mode[16] = "unavailable", perms[32] = "unavailable";
    char uid[16] = "unavailable", gid[16] = "unavailable", links[32] = "unavailable";
    char size[80] = "unavailable", allocated[64] = "unavailable";
    if ((mask & full_mode) == full_mode)
        snprintf(mode, sizeof(mode), "%07o", meta->mode);
    if (mask & STATX_MODE)
        permissions(perms, meta->mode);
    if (mask & STATX_UID)
        snprintf(uid, sizeof(uid), "%" PRIu32, meta->uid);
    if (mask & STATX_GID)
        snprintf(gid, sizeof(gid), "%" PRIu32, meta->gid);
    if (mask & STATX_NLINK)
        grouped(links, meta->links);
    if (mask & STATX_SIZE)
        byte_count(size, meta->size, true);
    if (mask & STATX_BLOCKS) {
        char count[32];
        grouped(count, meta->blocks);
        snprintf(allocated, sizeof(allocated), "%s %s of 512 B", count,
                 meta->blocks == 1 ? "sector" : "sectors");
    }

    heading(t, "FILE METADATA", false);
    pair(t, "Mode", mode, "Permissions", perms);
    pair(t, "UID", uid, "GID", gid);
    pair(t, "Size", size, "Hard links", links);
    field(t, "Allocated", allocated);
    heading(t, "TIMESTAMPS (UTC)", false);
    timestamp(t, "Accessed", mask & STATX_ATIME, meta->atime);
    timestamp(t, "Modified", mask & STATX_MTIME, meta->mtime);
    timestamp(t, "Changed", mask & STATX_CTIME, meta->ctime);
    timestamp(t, "Created", mask & STATX_BTIME, meta->btime);
}

static const char *addressing(const struct map_source *source)
{
    switch (source->kind) {
    case SOURCE_POINTER:
        if (source->root_index == 13)
            return "Double indirect";
        return source->root_index == 12 ? "Single indirect" : "Direct";
    case SOURCE_EXTENT:
        return source->block ? "Extent leaf" : "Inode extent";
    case SOURCE_GAP:
        return "Extent gap";
    case SOURCE_FIEMAP:
        return "FIEMAP";
    }
    return "Unknown";
}

enum column { ROW, KIND, LOGICAL, LENGTH, PHYSICAL, BLOCK, DETAIL, COLUMNS };

struct table_row {
    char number[32], logical[32], length[32], physical[32], block[32], flags[FLAG_SIZE];
    const char *cell[COLUMNS];
};

static void map_row(struct table_row *row, const struct map_range *range, size_t number,
                    uint32_t block_size)
{
    snprintf(row->number, sizeof(row->number), "%zu", number);
    row->cell[ROW] = row->number;
    row->cell[KIND] = kinds[range->kind];
    grouped(row->logical, range->logical);
    grouped(row->length, range->length);
    row->cell[LOGICAL] = row->logical;
    row->cell[LENGTH] = row->length;
    if (range->kind == MAP_HOLE || range->kind == MAP_UNKNOWN) {
        row->cell[PHYSICAL] = range->kind == MAP_HOLE ? "-" : "unknown";
        row->cell[BLOCK] = row->cell[PHYSICAL];
    } else {
        grouped(row->physical, range->physical);
        row->cell[PHYSICAL] = row->physical;
        if (block_size) {
            grouped(row->block, range->physical / block_size);
            row->cell[BLOCK] = row->block;
        }
    }
    if (block_size) {
        row->cell[DETAIL] = addressing(&range->source);
    } else {
        row->cell[BLOCK] = NULL;
        format_flags(row->flags, range->flags);
        row->cell[DETAIL] = row->flags;
    }
}

static const char *const kind_styles[] = {
    [MAP_DATA] = GREEN, [MAP_HOLE] = YELLOW, [MAP_UNKNOWN] = YELLOW, [MAP_UNWRITTEN] = MAGENTA,
};

static void table_line(const struct terminal *t, const int widths[], int gap,
                       const char *const cells[], const char *kind_style)
{
    fputs("  ", t->out);
    for (int i = 0; i < COLUMNS; ++i) {
        if (!widths[i])
            continue;
        if (i != ROW)
            fprintf(t->out, "%*s", gap, "");
        if (!cells) {
            rule(t, widths[i], false);
            continue;
        }
        if (!kind_style || i == KIND)
            style(t, kind_style ? kind_style : BRIGHT);
        int width = i == DETAIL ? 0 : i == KIND ? -widths[i] : widths[i];
        fprintf(t->out, "%*s", width, cells[i]);
        if (!kind_style || i == KIND)
            style(t, RESET);
    }
    fputc('\n', t->out);
}

static void stacked_row(const struct terminal *t, const char *const cells[], const char *color)
{
    fprintf(t->out, "\n  [%s]  ", cells[ROW]);
    style(t, color);
    fputs(cells[KIND], t->out);
    style(t, RESET);
    fputc('\n', t->out);
    field(t, "File off (B)", cells[LOGICAL]);
    field(t, "Length (B)", cells[LENGTH]);
    field(t, cells[BLOCK] ? "Image off (B)" : "Dev off (B)", cells[PHYSICAL]);
    if (cells[BLOCK])
        field(t, "FS block", cells[BLOCK]);
    field(t, cells[BLOCK] ? "Addressing" : "FIEMAP flags", cells[DETAIL]);
}

struct table {
    const char *headers[COLUMNS];
    int widths[COLUMNS];
    int gap;
};

static void layout_table(struct terminal *t, struct table *table,
                         const struct file_mapping *mapping, uint32_t block_size)
{
    *table = (struct table){.headers = {"#", "Kind", "File offset (B)", "Length (B)",
        block_size ? "Image offset (B)" : "Device offset (B)", block_size ? "FS block" : NULL,
        block_size ? "Addressing" : "FIEMAP flags"}};
    /* Measure first so one unusually large offset cannot shift later columns.
     * Only one formatted row is retained, regardless of the number of ranges. */
    int data_width[COLUMNS] = {0};
    struct table_row row;
    for (size_t i = 0; i < mapping->count; ++i) {
        map_row(&row, &mapping->ranges[i], i + 1, block_size);
        for (int c = 0; c < COLUMNS; ++c) {
            int length = row.cell[c] ? (int)strlen(row.cell[c]) : 0;
            if (length > data_width[c])
                data_width[c] = length;
        }
    }
    int gaps = block_size ? COLUMNS - 1 : COLUMNS - 2;
    int space;
    for (int compact = 0; compact <= 2; ++compact) {
        if (compact == 1) {
            table->headers[LOGICAL] = "File off (B)";
            table->headers[PHYSICAL] = block_size ? "Image off (B)" : "Device off (B)";
        } else if (compact == 2)
            table->headers[LENGTH] = "Len (B)";
        space = t->width - 2;
        for (int c = 0; c < COLUMNS; ++c) {
            int length = table->headers[c] ? (int)strlen(table->headers[c]) : 0;
            table->widths[c] = length > data_width[c] ? length : data_width[c];
            space -= table->widths[c];
        }
        table->gap = space / gaps;
        if (table->gap >= 2 || (compact && table->gap == 1))
            break;
    }
    if (table->gap > 4)
        table->gap = 4;
    /* Keep the usual report compact. Grow only for wide offsets and flags. */
    int used = table->gap > 0 ? t->width - space + gaps * table->gap : 0;
    if (t->width > 96)
        t->width = used > 96 ? used : 96;
}

static void terminal_mapping(const struct terminal *t, const struct file_mapping *mapping,
                             uint32_t block_size, const struct table *table)
{
    char title[80] = "BLOCK MAPPING";
    if (mapping->status == MAPPING_COMPLETE) {
        char count[32];
        grouped(count, mapping->count);
        snprintf(title, sizeof(title), "BLOCK MAPPING  %s  %s %s", t->utf8 ? "·" : "-",
                 count, mapping->count == 1 ? "range" : "ranges");
    }
    heading(t, title, false);
    const char *reason;
    const char *notice = mapping_notice(mapping, &reason);
    if (notice) {
        fputs("  ", t->out);
        style(t, mapping->status == MAPPING_FAILED ? RED : MUTED);
        wrapped(t, notice, 2, false);
        if (reason) {
            if (3 + strlen(notice) + strlen(reason) <= (size_t)t->width)
                fprintf(t->out, " %s", reason);
            else {
                fputs("\n    ", t->out);
                wrapped(t, reason, 4, false);
            }
        }
        style(t, RESET);
        fputc('\n', t->out);
        return;
    }

    struct table_row row;
    if (table->gap > 0) {
        table_line(t, table->widths, table->gap, table->headers, NULL);
        table_line(t, table->widths, table->gap, NULL, NULL);
    }
    for (size_t i = 0; i < mapping->count; ++i) {
        const struct map_range *range = &mapping->ranges[i];
        map_row(&row, range, i + 1, block_size);
        if (table->gap > 0)
            table_line(t, table->widths, table->gap, row.cell, kind_styles[range->kind]);
        else
            stacked_row(t, row.cell, kind_styles[range->kind]);
    }
    if (block_size && mapping->count) {
        heading(t, "MAPPING SOURCES", false);
        for (size_t i = 0; i < mapping->count; ++i) {
            char source[SOURCE_SIZE];
            format_source(source, &mapping->ranges[i].source, t->utf8 ? "→" : "->");
            style(t, CYAN);
            int indent = fprintf(t->out, "  [%*zu]  ", table->widths[ROW], i + 1);
            style(t, RESET);
            wrapped(t, source, indent, false);
            fputc('\n', t->out);
        }
    }
}

static void terminal_report(struct terminal *t, const char *path,
                            const struct file_meta *meta, const struct file_mapping *mapping,
                            const struct image_result *image)
{
    uint32_t block_size = image ? image->block_size : 0;
    bool show_map = !image || has_mapping(meta->mode);
    struct table table;
    if (show_map && mapping->status == MAPPING_COMPLETE)
        layout_table(t, &table, mapping, block_size);
    else if (t->width > 96)
        t->width = 96;
    heading(t, image ? "EXTINSPECT  /  IMAGE" : "EXTINSPECT  /  LIVE", true);
    field_value(t, "File", path, true);
    char inode[32] = "unavailable";
    if (image) {
        const struct image_location *loc = &image->location;
        char bytes[80], group[32], index[32];
        /* The two accepted profiles have distinct, validated block sizes. */
        field(t, "Filesystem", image->block_size == 4096 ? "ext4" : "ext3");
        byte_count(bytes, image->block_size, false);
        field(t, "Block size", bytes);
        heading(t, "INODE LOCATION", false);
        grouped(inode, loc->inode);
        grouped(group, loc->group);
        grouped(index, loc->index);
        byte_count(bytes, loc->offset, false);
        pair(t, "Inode", inode, "Block group", group);
        pair(t, "Index", index, "Image offset", bytes);
    } else {
        if (meta->mask & STATX_INO)
            grouped(inode, meta->ino);
        field(t, "Inode", inode);
    }
    terminal_metadata(t, meta);
    if (show_map)
        terminal_mapping(t, mapping, block_size, &table);
    else {
        heading(t, "BLOCK MAPPING", false);
        fputs("  ", t->out);
        style(t, MUTED);
        wrapped(t, type_notice(meta->mode), 2, false);
        style(t, RESET);
        fputc('\n', t->out);
    }
    fputc('\n', t->out);
    rule(t, t->width, true);
    fputc('\n', t->out);
}

void report_live(FILE *stream, const char *path, const struct file_meta *meta,
                 const struct file_mapping *mapping)
{
    struct terminal t;
    if (terminal_init(&t, stream)) {
        terminal_report(&t, path, meta, mapping, NULL);
        return;
    }
    report_metadata(stream, meta);
    report_mapping(stream, mapping);
}

void report_image(FILE *stream, const char *file, const struct image_result *result)
{
    struct terminal t;
    if (terminal_init(&t, stream)) {
        terminal_report(&t, file, &result->meta, &result->mapping, result);
        return;
    }
    const struct image_location *location = &result->location;
    fprintf(stream, "[resolve]\npath: %s\n[inode]\ninode: %" PRIu32 "\n"
                    "group: %" PRIu32 "\nindex: %" PRIu32 "\nimage offset: %" PRIu64 " bytes\n",
            file, location->inode, location->group, location->index, location->offset);
    report_metadata(stream, &result->meta);
    if (has_mapping(result->meta.mode))
        print_mapping(stream, &result->mapping, result->block_size);
    else
        fprintf(stream, "[mapping]\n%s\n", type_notice(result->meta.mode));
}

static void begin_error(struct terminal *t, FILE *stream)
{
    terminal_init(t, stream);
    style(t, RED);
    fputs("extinspect: ", stream);
}

static void error_path(const struct terminal *t, const char *path)
{
    fputc('\'', t->out);
    if (t->width)
        wrapped(t, path, 0, true);
    else
        fputs(path, t->out);
    fputc('\'', t->out);
}

static void end_error(const struct terminal *t)
{
    style(t, RESET);
    fputc('\n', t->out);
}

void report_usage(FILE *stream)
{
    struct terminal t;
    begin_error(&t, stream);
    fputs("usage: extinspect live <path>\n"
          "                   extinspect image <image> <absolute-path>", stream);
    end_error(&t);
}

/* Names follow dumpe2fs. A bit without a name is printed as hex. */
static const char *const feature_names[FEATURE_SETS][32] = {
    [FEATURE_COMPAT] = {
        "dir_prealloc", "imagic_inodes", "has_journal", "ext_attr", "resize_inode", "dir_index",
        "lazy_bg", [8] = "snapshot_bitmap", "sparse_super2", "fast_commit", "stable_inodes",
        "orphan_file",
    },
    [FEATURE_INCOMPAT] = {
        "compression", "filetype", "needs_recovery", "journal_dev", "meta_bg", [6] = "extent",
        "64bit", "mmp", "flex_bg", "ea_inode", [12] = "dirdata", "metadata_csum_seed",
        "large_dir", "inline_data", "encrypt", "casefold",
    },
    [FEATURE_RO_COMPAT] = {
        "sparse_super", "large_file", [3] = "huge_file", "uninit_bg", "dir_nlink", "extra_isize",
        "has_snapshot", "quota", "bigalloc", "metadata_csum", "replica", "read-only", "project",
        "shared_blocks", "verity", "orphan_present",
    },
};

static void print_features(const char *title, const uint32_t masks[FEATURE_SETS])
{
    static const char *const sets[] = {"compat", "incompat", "ro_compat"};
    const char *separator = title;
    for (int set = 0; set < FEATURE_SETS; ++set) {
        for (int bit = 0; bit < 32; ++bit) {
            const uint32_t flag = UINT32_C(1) << bit;
            if (!(masks[set] & flag))
                continue;
            fputs(separator, stderr);
            separator = ", ";
            if (feature_names[set][bit])
                fputs(feature_names[set][bit], stderr);
            else
                fprintf(stderr, "%s 0x%" PRIx32, sets[set], flag);
        }
    }
}

void report_image_error(const char *path, const char *file, const struct image_error *error)
{
    struct terminal t;
    begin_error(&t, stderr);
    fprintf(stderr, "%s in ", error->reason);
    error_path(&t, path);
    fputs(" for ", stderr);
    error_path(&t, file);
    if (error->unit != NULL)
        fprintf(stderr, " at %s %" PRIu64, error->unit, error->value);
    print_features("; unexpected: ", error->unexpected);
    print_features("; missing: ", error->missing);
    if (error->system_error != 0)
        fprintf(stderr, ": %s", strerror(error->system_error));
    end_error(&t);
}

void report_error(const char *operation, const char *path, int error)
{
    struct terminal t;
    begin_error(&t, stderr);
    fprintf(stderr, "%s ", operation);
    error_path(&t, path);
    fprintf(stderr, ": %s", strerror(error));
    end_error(&t);
}
