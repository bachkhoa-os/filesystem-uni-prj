#ifndef EXTINSPECT_H
#define EXTINSPECT_H

#include <stdint.h>
#include <stdio.h>

struct file_time {
    int64_t seconds;
    uint32_t nanoseconds;
};

/* Validity bits use the STATX_* mask. */
struct file_meta {
    uint32_t mask;
    uint64_t ino;
    uint16_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t links;
    uint64_t size;
    uint64_t blocks; /* 512-byte sectors */
    struct file_time atime;
    struct file_time mtime;
    struct file_time ctime;
    struct file_time btime;
};

enum map_kind { MAP_DATA, MAP_UNWRITTEN, MAP_HOLE, MAP_UNKNOWN };
enum mapping_status { MAPPING_COMPLETE, MAPPING_EMPTY, MAPPING_UNAVAILABLE, MAPPING_FAILED };

enum source_kind { SOURCE_FIEMAP, SOURCE_POINTER, SOURCE_EXTENT, SOURCE_GAP };

/* Zero-based slots. A zero block means that the entries are in the inode. */
struct map_source {
    enum source_kind kind;
    uint16_t root_index;
    uint32_t parent;
    uint16_t parent_entry;
    uint32_t block;
    uint16_t entry;
    uint16_t last_entry; /* Last slot of a contiguous pointer run. */
};

struct map_range {
    uint64_t logical;
    uint64_t length;
    uint64_t physical;
    uint32_t flags;
    enum map_kind kind;
    struct map_source source;
};

struct file_mapping {
    struct map_range *ranges;
    size_t count;
    size_t capacity;
    enum mapping_status status;
    int error;
};

struct image_location {
    uint32_t inode;
    uint32_t group;
    uint32_t index;
    uint64_t offset;
};

struct image_result {
    struct image_location location;
    uint32_t block_size;
    struct file_meta meta;
    struct file_mapping mapping;
};

enum feature_set { FEATURE_COMPAT, FEATURE_INCOMPAT, FEATURE_RO_COMPAT, FEATURE_SETS };

struct image_error {
    const char *reason;
    int system_error;
    const char *unit;
    uint64_t value;
    /* Feature bits that differ from the accepted profile, one mask per set. */
    uint32_t unexpected[FEATURE_SETS];
    uint32_t missing[FEATURE_SETS];
};

/* Successful callers own mapping.ranges. Live may report a separate mapping error. */
int append_range(struct file_mapping *mapping, struct map_range range);
const char *read_live(const char *path, struct file_meta *meta, struct file_mapping *mapping);
void read_live_mapping(int fd, const struct file_meta *meta, struct file_mapping *mapping);
int inspect_image(const char *path, const char *file, struct image_result *result,
                  struct image_error *error);
void report_metadata(FILE *stream, const struct file_meta *meta);
void report_mapping(FILE *stream, const struct file_mapping *mapping);
void report_live(FILE *stream, const char *path, const struct file_meta *meta,
                 const struct file_mapping *mapping);
void report_image(FILE *stream, const char *file, const struct image_result *result);
void report_image_error(const char *path, const char *file, const struct image_error *error);
void report_usage(FILE *stream);
void report_error(const char *operation, const char *path, int error);

#endif
