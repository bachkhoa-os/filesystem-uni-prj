# AGENT.md — extinspect

`extinspect` is a **read-only** C command-line tool that inspects one file on ext3/ext4 in two independent ways:

- `live`: asks the kernel (`statx`, `ioctl(FS_IOC_FIEMAP)`) about a file on a mounted filesystem.
- `image`: decodes an unmounted image itself (superblock, directories, inode, block pointers / extent tree).

The point of the project is that the two answers can be compared with each other and with e2fsprogs. [README.md](README.md) (Vietnamese) is the source of truth for scope, supported profiles, fixture files and the 8-week plan. This file says how to build, which rules the code must follow, and how to prove it works. If the two files disagree, stop and ask instead of picking one.

## Build and test

| Command | Purpose |
| --- | --- |
| `make` | Build `build/extinspect` |
| `make DEBUG=1` | Build with `-O0 -g -fsanitize=address,undefined` |
| `make test` | Unit tests on hand-built buffers, plus fixture tests if images exist. No root needed. |
| `make clean` | Remove `build/` |
| `bash scripts/run_vm.sh <fixtures>` | Mounted comparison and all suites in QEMU, without root. State lives in `.vm/`. |

- Compiler flags: `-std=gnu11 -Wall -Wextra -Wpedantic -Werror`. Warnings are bugs.
- Dependencies: GCC, Make, libc, Linux UAPI headers (`<linux/fiemap.h>`, `<linux/fs.h>`). **Do not link `libext2fs`**: e2fsprogs is used only as an independent check, never inside the tool.
- The tool and the scripts run on a real Linux machine. `scripts/make_fixtures.sh` and `scripts/check_live.sh` need root only for `mount`/`umount` (loop device). They operate on image files under `fixtures/` only.

## Layout

```
src/main.c        argument parsing, dispatch, exit codes
src/report.c      all printing; shared by both modes
src/live.c        opens one fd for statx and FIEMAP; knows nothing about ext on-disk format
src/fiemap.c      FIEMAP batching, validation and range collection
src/image.c       superblock, group descriptors, inode lookup, directory walk
src/image_map.c   shared mapping checks: block bounds, overlaps, cycles, ranges
src/map_ext3.c    direct / single / double indirect decoder
src/map_ext4.c    extent tree decoder (depth 0 and 1)
src/mapping.c     growable list of ranges, used by both modes
src/io_exact.c    pread_exact() and bounds helpers
src/le.h          explicit little-endian readers
tests/  scripts/  fixtures/   (fixtures/*.img is not committed)
```

Both modes fill the same structures (`file_meta`, a list of `map_range`), and only `report.c` prints. A `map_range` holds: logical offset and length in bytes, a kind (`DATA`, `UNWRITTEN`, `HOLE`, `UNKNOWN`), the device/image byte offset or "unknown", raw flags, and a source description (for example `i_block[12]` or `extent leaf block 5120, entry 3`). Keep CLI handling, presentation, kernel queries and the image decoder in separate modules.

## Rules for all code

- Never open an input for writing. No `O_WRONLY`, `O_RDWR`, `O_CREAT`, `O_TRUNC`, no `mmap` with write access, no mount/mkfs/losetup from inside the program.
- Treat every on-disk value as hostile. Validate before use; do not assume `e2fsck` has run.
- Check arithmetic for overflow before building any offset or length. Use `uint64_t` for offsets and reject wraparound.
- Decode little-endian fields from byte buffers with explicit helpers. Do not overlay packed structs on buffers.
- Reads go through `pread_exact()`: loop on short reads, retry on `EINTR`, fail on unexpected EOF, and refuse any read outside the declared filesystem size or the image length.
- Every error names what failed and where (path, offset or block). Never print a guessed value in place of an unknown one.

## `live` mode

- Open the file once (`O_RDONLY | O_CLOEXEC`) and use that descriptor for everything.
- Call `statx(fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS | STATX_BTIME, &stx)`. Honor `stx_mask`: print a field only if its bit is set, otherwise print `unavailable`. Report inode, mode and permissions, uid/gid, link count, size, supported timestamps. `stx_blocks` is in 512-byte units.
- Read FIEMAP in bounded batches (for example 32 extents per call) over `[0, size)`. Do not set `FIEMAP_FLAG_SYNC`. After each batch:
  - validate: lengths are non-zero, extents are ordered and non-overlapping, no overflow, the batch fits the buffer;
  - advance the next query start to the logical end of the last returned extent;
  - stop on `FIEMAP_EXTENT_LAST`, on an empty batch, or when the start reaches the size.
- Keep raw flags and print their names. Unknown flag bits are printed as hex, not dropped.
- Interpretation: no extent means hole; `UNWRITTEN` means allocated but reads as zero; `UNKNOWN` or `DELALLOC` means the device offset is unknown (print `unknown`, never `0`).
- A gap is reported as a hole only when the whole content range was queried successfully. If FIEMAP is unsupported, fails, or coverage is incomplete, say so explicitly and keep the metadata already read.
- Empty file: print metadata and "no mapping (size 0)"; no query needed.

## `image` mode

**Accepted profiles** (anything else is rejected with an error that names the offending feature or value). Both use 256-byte inodes and 32-byte group descriptors.

| | ext3 | ext4 |
| --- | --- | --- |
| Block size | 1 KiB | 4 KiB |
| compat | `has_journal` | `has_journal` |
| incompat | `filetype` | `filetype`, `extent` |
| ro_compat | `sparse_super`, `large_file` | `sparse_super`, `large_file` |

**Opening**
- Open read-only. Check magic, feature flags, block size, inode size, descriptor size, geometry against the image length, and that the filesystem is clean (valid-state flag set, error flag clear, `needs_recovery` not set).
- Group descriptors start at block `s_first_data_block + 1`.

**Path lookup**
- In Sprint 2, directory lookup covers ext3 direct blocks and ext4 depth-0 extents. Sprint 3 extends the shared block mapping to indirect directories, external extent leaves and regular files.
- Paths are absolute and start at inode 2. Split on `/`.
- For each directory, read its data through the same mapping decoder used for regular files (directories use indirect pointers or extents too). Validate each entry: `rec_len` is a multiple of 4, at least `8 + name_len` rounded up, and does not cross the block end; `name_len` fits. Ignore entries with inode 0.
- Before using an inode number: it is in `[1, s_inodes_count]`, its bit is set in the inode bitmap, `i_links_count > 0`, and any known entry `file_type` agrees with the inode mode.
- Inode location: `group = (ino-1) / inodes_per_group`, `index = (ino-1) % inodes_per_group`, byte offset = `inode_table_block(group) * block_size + index * inode_size`.
- A symlink as the final component returns the symlink's own inode. A symlink in the middle of the path is rejected.

**Mapping decoders** (chosen by inode type and the `EXTENTS` inode flag)
- ext3: logical blocks 0–11 direct, then single indirect, then double indirect. Pointer 0 is a hole. Triple indirect is unsupported: reject if the file size needs it.
- ext4: header magic `0xF30A`; `eh_entries <= eh_max`; `eh_max` matches the space (4 in the inode, `(block_size - 12) / 12` in a block); depth is 0 or 1; child depth equals parent depth minus 1; entries are strictly ascending; extents do not overlap; every block number is inside the filesystem. `ee_len > 32768` is unwritten with length `ee_len - 32768`.
- Detect cycles and repeated metadata blocks. Reject malformed, cyclic and unsupported structures; never "repair".
- Report data ranges only within the logical file size. Pointer blocks and extent-tree blocks are metadata and do not appear as data. A range with no mapping inside the size is a hole.
- Every reported range carries its source structure so a reader can recompute the image byte offset by hand. Keep logical file offsets, filesystem block numbers and image byte offsets as separate, labeled quantities.

## Output conventions

- Every number has a unit (`bytes`, `blocks of N bytes`, `sectors of 512 B`).
- Sections: `[metadata]`, `[mapping]`, plus `[resolve]`/`[inode]` in `image` mode. Errors go to stderr prefixed `extinspect:`.
- Exit codes: `0` success; `1` usage error; `2` system or I/O error; `3` invalid or unsupported image.
- Both modes must be comparable: same column meaning, byte units, same hole/unwritten/unknown vocabulary.

## Fixtures and acceptance

1. Build disposable ext3 and ext4 images on Linux using the recipe in README section 5. Record the generation commands, tool versions (`mke2fs -V`, `uname -r`), geometry, the features actually enabled (`dumpe2fs -h`) and the expected sample contents. Run `e2fsck -fn` on each unmounted image.
2. Mount a clean image read-only on a loop device at offset 0 with `ro,noload`. Capture `extinspect live`, `stat` and `filefrag -v` for the file. Unmount successfully, then run `extinspect image`. Compare in common units (bytes). Before comparing, merge adjacent ranges that are contiguous in both logical and device offset and have the same kind.
3. ext3: check logical blocks 11/12 and 267/268 in a file that crosses both boundaries. ext4: confirm a depth-0 tree and a depth-1 tree against `debugfs` (`ex`, `stat`, `bmap`). Sparse sample: hole at byte 4096, byte `B` at byte 8192; take the expected physical block from the reference tool on that same image.
4. Also cover: unwritten extents, empty file, an inode outside group 0, hard links, symlinks. On dedicated copies, test out-of-profile features, truncated images, invalid pointers, cyclic structures and malformed directory records. Record `sha256sum` of the clean unmounted image before and after running `image`; they must be identical.
5. Unit tests build their inputs in memory (synthetic buffers) and cover: little-endian helpers, `pread_exact` with short reads and EOF, overflow checks, directory-entry validation, indirect decoding, extent decoding, and malformed variants of each.

Scripts that touch images must `test -f` the path and refuse block devices.

## Reporting and working agreements

- Label every example as `[design]`, `[synthetic]` or `[measured]`. Never present a number you did not obtain from a run as measured. If you have not run something, say so.
- Claim support only for cases exercised by a passing test. Out-of-profile input is rejected, not best-effort decoded.
- One sprint item at a time, in small changes. A feature is done when it has code, a test, and a recorded comparison against the reference tool.
- Do not add features, formats or dependencies beyond README scope. If a requirement is ambiguous, ask.
