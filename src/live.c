#include "extinspect.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static struct file_time file_time(struct statx_timestamp timestamp)
{
    return (struct file_time) { timestamp.tv_sec, timestamp.tv_nsec };
}

const char *read_live(const char *path, struct file_meta *meta, struct file_mapping *mapping)
{
    struct statx stx = {0};

    struct open_how how = {
        .flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK, // Do not wait on a FIFO.
        .resolve = RESOLVE_NO_SYMLINKS,
    };
    int fd = (int)syscall(SYS_openat2, AT_FDCWD, path, &how, sizeof(how));
    if (fd < 0)
        return errno == ELOOP ? "symlinks are not followed in live mode for" : "openat2";

    int rc = statx(fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS | STATX_BTIME, &stx);
    int stat_error = errno;
    if (rc < 0) {
        close(fd);
        errno = stat_error;
        return "statx";
    }

    if (!(stx.stx_mask & STATX_TYPE)) {
        close(fd);
        errno = ENODATA;
        return "statx did not report file type for";
    }
    if (!S_ISREG(stx.stx_mode)) {
        close(fd);
        errno = EINVAL;
        return "expected a regular file";
    }

    *meta = (struct file_meta) {
        .mask = stx.stx_mask,
        .ino = stx.stx_ino,
        .mode = stx.stx_mode,
        .uid = stx.stx_uid,
        .gid = stx.stx_gid,
        .links = stx.stx_nlink,
        .size = stx.stx_size,
        .blocks = stx.stx_blocks,
        .atime = file_time(stx.stx_atime),
        .mtime = file_time(stx.stx_mtime),
        .ctime = file_time(stx.stx_ctime),
        .btime = file_time(stx.stx_btime),
    };
    read_live_mapping(fd, meta, mapping);
    close(fd);
    return NULL;
}
