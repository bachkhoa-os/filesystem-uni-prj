# extinspect — phần đã triển khai và kiểm chứng

**[measured] Phần kỹ thuật của Sprint 4 hoàn thành ngày 22/12/2026.** Xem [báo cáo Sprint 4](sprint-4.md) để biết số liệu mới nhất. Báo cáo cuối kỳ chưa xong.

**[measured] Sprint 3 hoàn thành ngày 12/12/2026.** Cả hai chế độ đã trả metadata và ánh xạ của tệp thường. Kết quả của 7 tệp mẫu, gồm 297 block logic, khớp với các công cụ tham chiếu. Xem [báo cáo Sprint 3](sprint-3.md) để chạy lại và kiểm tra từng ranh giới.

## 1. Snapshot khi kết thúc Sprint 2

Các số dòng, danh sách tệp và lịch sử dưới đây ghi lại thời điểm nghiệm thu Sprint 2. Mục 2 và mục 6 mô tả trạng thái hiện tại.

- `extinspect` là CLI chỉ đọc viết bằng C, biên dịch theo GNU C11. `live` hỏi kernel về regular file trên filesystem đang mount. `image` tra inode theo đường dẫn tuyệt đối tính từ root của disk image.
- **kết quả đo** tại thư mục gốc trước khi thêm tài liệu này. Hai lệnh `ls` liệt kê gốc và các tệp, thư mục ngay bên dưới mỗi thư mục dự án. Các khối lệnh trích nguyên dòng output. `wc -l` gồm cả dòng trống và chú thích. `.gitignore` liệt kê `/build/` và `/fixtures/`.
- `main` có một commit chỉ thêm `README.md`. Tính mọi ref có hai commit, trong đó `0115889` thuộc `origin/dev`. `docs/sprint-2.md` xác định `b992a1e` là mốc trước các thay đổi trong working tree. `fixtures/sprint2/source-sha256.txt` lưu dấu vân tay của mã và test khi nghiệm thu.

```console
$ ls -mA -w 120
.agents, .aws, .codex, .git, .gitignore, AGENT.md, Makefile, README.md, build, docs, fixtures, scripts, src, tests
$ ls -dm -w 120 build/* docs/* fixtures/* scripts/* src/* tests/*
build/debug, build/extinspect, build/release, build/sprint2-vm, docs/sprint-1-don-gian.md, docs/sprint-1.md,
docs/sprint-2.md, fixtures/sprint1, fixtures/sprint2, scripts/check_fixtures.sh, scripts/check_live.sh,
scripts/make_fixtures.sh, scripts/normalize_mapping.awk, scripts/run_tests.sh, src/extinspect.h, src/fiemap.c,
src/image.c, src/io_exact.c, src/io_exact.h, src/le.h, src/live.c, src/main.c, src/report.c, tests/test_fiemap.c,
tests/test_image.c, tests/test_live.sh, tests/test_mapping_diff.sh, tests/test_report.c
$ wc -l src/* scripts/* tests/* Makefile
   72 src/extinspect.h
  134 src/fiemap.c
  385 src/image.c
   49 src/io_exact.c
   12 src/io_exact.h
   16 src/le.h
   63 src/live.c
   61 src/main.c
  155 src/report.c
  125 scripts/check_fixtures.sh
  184 scripts/check_live.sh
   87 scripts/make_fixtures.sh
  102 scripts/normalize_mapping.awk
   53 scripts/run_tests.sh
  175 tests/test_fiemap.c
  258 tests/test_image.c
   99 tests/test_live.sh
   38 tests/test_mapping_diff.sh
   59 tests/test_report.c
   88 Makefile
 2215 total
$ gcc --version
gcc (Ubuntu 15.2.0-4ubuntu4) 15.2.0
$ make --version
GNU Make 4.4.1
$ uname -r
6.17.0-41-generic
$ mke2fs -V
mke2fs 1.47.2 (1-Jan-2025)
$ git log --format=%H HEAD | wc -l
1
$ git shortlog -sn HEAD
     1	tund04
$ git log --all --oneline --decorate
0115889 (origin/dev) filesystem
b992a1e (HEAD -> main, origin/main, origin/HEAD) Add project description to README.md
```

## 2. Tiến độ theo sprint

- **Sprint 1 - Hoàn thành** theo tiêu chí metadata và hai fixture trong `docs/sprint-1.md`. CLI đã đối chiếu trực tiếp ở mục 3 là `build/extinspect live README.md`.
- `src/main.c` → phân luồng CLI. `src/live.c` → mở một file descriptor chỉ đọc bằng `openat2`, dùng `statx` với `AT_EMPTY_PATH` để đọc inode, mode, UID/GID, số liên kết, size, số sector và timestamp.
- `src/report.c` → xét từng bit `stx_mask`, in `unavailable` cho trường thiếu, giữ giá trị 0 và nano giây. `scripts/make_fixtures.sh`, `scripts/check_fixtures.sh`, `scripts/check_live.sh` → tạo mẫu, kiểm tra disk image và đối chiếu metadata với GNU `stat`.
- Giới hạn Sprint 1 là metadata của regular file. `tests/test_live.sh` kiểm tra từ chối FIFO và symlink ở mọi thành phần đường dẫn. FIEMAP được nghiệm thu ở Sprint 2.
- **Sprint 2 - Hoàn thành** theo hai phép đối chiếu trong `docs/sprint-2.md`. CLI lưu trong log tương ứng với `build/extinspect image fixtures/sprint2/ext4.img /lab/islands.bin`.
- `src/fiemap.c` → gọi `FS_IOC_FIEMAP` trên cùng descriptor, tối đa 32 extent mỗi batch, không bật `SYNC`. Giới hạn kết quả trong `[0, size)`, bỏ toàn bộ dãy nếu truy vấn lỗi giữa chừng. `src/report.c` → in DATA, HOLE, UNWRITTEN hoặc UNKNOWN cùng offset theo byte và raw flags.
- `src/image.c` → kiểm tra superblock, feature mask và geometry, tra từ inode 2 qua directory entry, inode bitmap và inode table. Với `n = inode − 1`, `group = n / inodes_per_group` (chia nguyên), `index = n % inodes_per_group`, `offset = inode_table_block × block_size + index × inode_size`.
- `src/le.h`, `src/io_exact.c` → đọc little-endian, kiểm tra tràn số, lặp `pread` khi đọc ngắn hoặc gặp `EINTR`. `scripts/normalize_mapping.awk` → chuẩn hoá theo byte và gộp các vùng DATA hoặc UNWRITTEN cùng loại, liền cả logical offset lẫn physical offset để so với `filefrag -v -b1`.
- Trong chế độ `image`, Sprint 2 tra inode qua directory ext3 dùng direct pointer và directory ext4 dùng extent depth 0. CLI `image` trả path, inode, group, index và byte offset của inode. Mã thoát là 0 khi thành công, 1 cho lỗi cú pháp, 2 cho lỗi hệ thống/I/O và 3 cho disk image sai hoặc ngoài phạm vi.

**Sprint 3 - Hoàn thành**

- `src/image.c` đọc metadata từ inode 256 byte. Hai chế độ dùng chung `file_meta`, `file_mapping` và hàm thêm vùng trong `src/mapping.c`. Kết quả `image_result` giữ cả vị trí inode và block size.
- `src/image_map.c` chọn bộ giải mã theo profile và cờ extent của inode. Thư mục và tệp thường đều dùng `src/map_ext3.c` hoặc `src/map_ext4.c`. Bộ giải mã kiểm tra giới hạn địa chỉ, loại bỏ kết quả dở dang khi lỗi và chặn trường hợp một block vừa chứa con trỏ vừa được báo là dữ liệu.
- `src/report.c` in bốn phần `[resolve]`, `[inode]`, `[metadata]` và `[mapping]` cho tệp thường. Mỗi hàng ánh xạ chỉ ra nguồn trong inode, bảng con trỏ, leaf hoặc khoảng trống của cây extent.
- **[measured]** `scripts/compare_image.sh` đối chiếu với `debugfs` trên image đã unmount. `scripts/check_live.sh` đối chiếu thêm với kết quả `live`, `stat` và `filefrag` đã thu khi mount chỉ đọc. SHA-256 của hai image giữ nguyên. Bài kiểm ngoại tuyến `tests/test_large_images.sh` khớp thêm 3947 block trên hai image tạm.
- **[synthetic]** Khi nghiệm thu Sprint 3, bộ kiểm thử gồm 3 ca báo cáo, 15 ca FIEMAP, 128 lượt đọc image tự dựng, 22 ca CLI và kiểm tra đường dẫn, 11 ca so sánh ánh xạ. Nhóm thứ sáu kiểm tra hai image thật. Giao diện terminal thêm sau đó nâng số ca báo cáo lên 17. Số ca hiện tại nằm trong [báo cáo Sprint 4](sprint-4.md#4-cách-kiểm-chứng).

**Sprint 4 - Xong phần kỹ thuật**

- `scripts/make_fixtures.sh --full` thêm hard link, symlink và inode ngoài group 0 trên cả hai image. `scripts/compare_image.sh` đối chiếu thêm vị trí inode với `debugfs imap`.
- `tests/test_bad_images.sh` thử 22 bản sao image hỏng. `scripts/run_vm.sh` chạy mọi phép kiểm cần mount trong QEMU. `scripts/demo.sh` là kịch bản trình bày.
- `src/image.c` và `src/report.c` nêu tên feature thừa hoặc thiếu so với profile.

## 3. Kiểm chứng Sprint 1 và Sprint 2

- **kết quả đo** của `make test` ghi trong `docs/sprint-1.md` và các log release dưới đây. Sprint 1 có 2 ca metadata synthetic, 10 ca CLI và kiểm tra riêng hai disk image. Lần này chỉ đọc log vì target thay symlink `build/extinspect`, tạo log và tệp tạm (`Makefile`, `scripts/run_tests.sh`).
- Log Sprint 1 chỉ ghi tổng. Tên mô tả trong bảng dựa trên `tests/test_report.c` và `tests/test_live.sh` hiện có. `expect_status` kiểm mã thoát, stdout rỗng và tiền tố `extinspect:` ở stderr.

```console
$ cat build/release/test-logs.Mty4fy/{metadata,cli,fixtures}.log
PASS: 2 synthetic metadata report cases
PASS: 10 CLI cases
PASS: 2 clean fixture images and core file layouts
```

| Ca | Điều kiện kiểm tra |
|---|---|
| Mask có `MODE`, thiếu `TYPE` | Quyền `0640`, UID và size bằng 0 vẫn hiện. Inode và mode thiếu bit hiện `unavailable`. `btime` là −1 giây + 1 ns. |
| Mask có `TYPE`, thiếu `MODE` | Mode và quyền đều `unavailable`, `btime` bằng 0 hiển thị đủ 9 chữ số nano giây. |
| `live` trên `file with spaces` | Đọc được tên chứa khoảng trắng, size 11 byte, quyền `0640`, đơn vị cấp phát là sector 512 B. |
| `live` trên `empty` | Size 0 byte và 0 sector. |
| CLI không đối số | In hướng dẫn, trả 1. |
| `live` thiếu path | In hướng dẫn, trả 1. |
| `live` thừa đối số | `live "$tmp/empty" extra` trả 1. |
| `image` chỉ có một đối số | `image "$tmp/empty"` trả 1. |
| `live` trên path thiếu | Trả 2, stderr chứa path. |
| `live` trên symlink cuối | `link` trỏ tới `empty`, trả 2. |
| `live` qua symlink trung gian | `dir-link/file` qua symlink tới directory, trả 2. |
| `live` trên FIFO | Trả 2 trong giới hạn `timeout 2`, tránh chờ tiến trình ghi. |

- **kết quả đo** của bộ test đã mở rộng. Bản mặc định dùng `fixtures/sprint1` (`build/release/test-logs.m9eRuO/`). Bảng trích stdout của `make test fixtures=fixtures/sprint2` đã lưu ở `fixtures/sprint2/release-tests.log`. Image decoder in PASS và không đếm ca. Hàng CLI gồm 13 ca CLI và 9 ca từ chối đường dẫn fixture.

```console
$ make test fixtures=fixtures/sprint2
| Suite           | Result  | Count |
| Metadata report | PASS    |     2 |
| FIEMAP          | PASS    |    15 |
| Image decoder   | PASS    |     - |
| CLI             | PASS    |    22 |
| Mapping diff    | PASS    |     3 |
| Fixture images  | PASS    |     2 |
```

- **Synthetic** ở `tests/test_fiemap.c` dùng ioctl giả để kiểm tra nhiều batch, hole, cờ lạ, unwritten, vị trí unknown, extent chồng lấn, tràn số và lỗi batch sau. `tests/test_image.c` kiểm tra EOF/đọc ngắn, geometry, bitmap, link count, `rec_len`, `file_type`, inode ở group 1 và symlink. `tests/test_mapping_diff.sh` kiểm tra hai định dạng và mapping thiếu.
- **kết quả đo** của bản ASan/UBSan có cùng sáu nhóm PASS (`fixtures/sprint2/sanitizer-tests.log`). So sánh trong VM dùng QEMU 10.1.0, GNU `stat` 9.5 và e2fsprogs 1.47.2 (`fixtures/sprint2/versions.txt`).
- **kết quả đo** trên `README.md` khớp ở inode 798297, quyền `0664`, UID/GID 1000/1000, một liên kết, size 14963 byte và 32 sector × 512 B. Bốn timestamp bên `live` dùng giây Unix và nano giây, bên `stat` dùng giờ `+0700`.

```console
$ make help
extinspect build commands

  make                    Build build/extinspect (default)
  make inspect FILE=path  Show live inode, metadata and block mappings for a regular file
  make test               Run tests and check fixture images if present
  make DEBUG=1            Build with AddressSanitizer and UndefinedBehaviorSanitizer
  make DEBUG=1 test       Run tests with sanitizers enabled
  make clean              Remove the build directory
  make help               Show this help
$ build/extinspect live README.md
[metadata]
inode: 798297
mode: 0100664
permissions: 0664
uid: 1000
gid: 1000
links: 1
size: 14963 bytes
allocated: 32 sectors of 512 B
atime: 1796465091 s + 790704517 ns since Unix epoch
mtime: 1796465090 s + 215692337 ns since Unix epoch
ctime: 1796465090 s + 215692337 ns since Unix epoch
btime: 1796460078 s + 869478023 ns since Unix epoch
[mapping]
kind logical_off_bytes length_bytes device_off_bytes flags
DATA 0 14963 13787316224 0x00000001 LAST
$ stat README.md
  File: README.md
  size: 14963     	Blocks: 32         IO Block: 4096   regular file
Device: 10307h/66311d	Inode: 798297      Links: 1
Access: (0664/-rw-rw-r--)  Uid: ( 1000/quynhcolleen)   Gid: ( 1000/quynhcolleen)
Access: 2026-12-05 17:04:51.790704517 +0700
Modify: 2026-12-05 17:04:50.215692337 +0700
Change: 2026-12-05 17:04:50.215692337 +0700
 Birth: 2026-12-05 15:41:18.869478023 +0700
```

- **kết quả đo** trong VM. Sprint 1 ghi `bash scripts/check_live.sh /tmp/sprint1 /lab/build/release/extinspect`. Sprint 2 ghi `bash scripts/check_live.sh fixtures/sprint2 build/release/extinspect --probe-delalloc`. Đối chiếu metadata với GNU `stat`, FIEMAP với `filefrag`, inode của `image` với `stat` và `debugfs` sau unmount.
- Đoạn giải inode ứng với `build/release/extinspect image /lab/fixtures/sprint2/ext4.img /lab/islands.bin`. Dòng UNWRITTEN thuộc `unwritten.bin`. Dòng DELALLOC được đo trên bản sao ext4 mount `rw`.

```console
$ cat fixtures/sprint{1,2}/live.log
PASS: metadata matched GNU stat on 6 files across 2 images
ext4 /lab/islands.bin
DATA 0 4096 8458240 0x00000000
HOLE 4096 4096 - 0x00000000
DATA 8192 4096 8462336 0x00000001 LAST
UNWRITTEN 0 8192 8466432 0x00000801 LAST UNWRITTEN
/lab/fixtures/sprint2/ext4.img /lab/islands.bin (unmounted)
GNU stat inode: 15
Inode: 15   Type: regular    Mode:  0664   Flags: 0x80000
[resolve]
path: /lab/islands.bin
[inode]
inode: 15
group: 0
index: 14
image offset: 19968 bytes
Delayed allocation probe 1
UNKNOWN 0 4096 unknown 0x00000007 LAST UNKNOWN DELALLOC
PASS: 7 files matched GNU stat, filefrag and debugfs across 2 images
```

## 4. Fixture ext3 và ext4

- Công thức trong `scripts/make_fixtures.sh` tạo cây tạm chứa `/lab`, tạo disk image bằng `truncate -s 64M`, nạp cây bằng `mke2fs -F -t <type> -b <block_size> -I 256 -L extlab-<type> -O none,<features> -d <tree> <image>`.
- Sprint 1 lưu `bash -x scripts/make_fixtures.sh /tmp/sprint1`. Tài liệu Sprint 2 ghi `bash scripts/make_fixtures.sh fixtures/sprint2 --with-unwritten`. Script hiện tại yêu cầu thư mục mới trong `fixtures/`. `scripts/check_fixtures.sh` kiểm profile với `dumpe2fs -h`, tính nhất quán với `e2fsck -fn` và layout với `debugfs`.
- **kết quả đo** của cả hai bộ (`fixtures/sprint{1,2}/generation.log`). Mỗi disk image dài 67108864 byte (64 MiB), có 16384 inode dài 256 byte. Group descriptor dài 32 byte do profile thiếu `64bit`.

| Profile | Block size × số block | First block | Block/group | Inode/group | Số group |
|---|---|---:|---:|---:|---:|
| ext3 | 1024 byte × 65536 | 1 | 8192 | 2048 | 8 |
| ext4 | 4096 byte × 16384 | 0 | 32768 | 16384 | 1 |

| Tệp dưới `/lab/` | Nội dung kỳ vọng theo script tạo mẫu | Kết quả đo trong `fixtures/sprint2/{generation,live}.log` |
|---|---|---|
| `islands.bin`, cả hai | 12288 byte gồm 4096 `A`, hole `[4096,8192)` đọc ra 0, rồi 4096 `B`. | Inode 14 (ext3), 15 (ext4). `bmap` ext3 tại block 0/4/8 trả 4644/0/4648. ext4 tại 0/1/2 trả 2065/0/2066. |
| `empty.bin`, cả hai | 0 byte. | Inode 13 trên cả hai. `live` ghi 0 sector. |
| `ladder.bin`, ext3 | 269 block × 1024 = 275456 byte. Block 0–268 chứa số thứ tự dạng ASCII `%01024d`. | Inode 15. `debugfs bmap` tại 11/12/267/268 trả 4663/4665/4920/4923. |
| `fragmented.bin`, ext4 | 45056 byte. Sáu block `A` tại 0, 2, 4, 6, 8, 10, xen năm hole. | Inode 14. `debugfs dump_extents -l` ghi sáu extent ở depth 1. |
| `unwritten.bin`, ext4 Sprint 2 | `debugfs` thực hiện `fallocate /lab/unwritten.bin 0 1`, đặt size 8192 byte. Giá trị đọc kỳ vọng là 0. | Inode 16. `debugfs` ghi `(0-1[u]):2067-2068`, FIEMAP ghi `UNWRITTEN` cho cả 8192 byte. |

- `Filesystem features` ghi lần lượt cho ext3 và ext4. `has_journal` thuộc compat, `filetype` và `extent` thuộc incompat, `sparse_super` và `large_file` thuộc ro_compat. Các cặp SHA-256 đã lưu lần lượt thuộc Sprint 1, Sprint 2 trước và Sprint 2 sau khi đối chiếu.

```console
$ cat fixtures/sprint2/generation.log
Filesystem features:      has_journal filetype sparse_super large_file
Filesystem state:         clean
extlab-ext3: 15/16384 files (0.0% non-contiguous), 8530/65536 blocks
Filesystem features:      has_journal filetype extent sparse_super large_file
Filesystem state:         clean
extlab-ext4: 16/16384 files (6.3% non-contiguous), 2069/16384 blocks
$ cat fixtures/sprint1/sha256.txt fixtures/sprint2/sha256-before.txt fixtures/sprint2/sha256-after.txt
fcb7a157c5c4ff9e6a467f37a2ded6baf5eb8ddbc4c446eff52e1b9e19b238a1  ext3.img
33c86a75093ef3ec93f77138526edfddd640b25329fd13d0720b8ee8baaa09b2  ext4.img
3fb7a5f42ff2e9ca7630ceb9734b224bafe305cf004eebcf57fe8e3a5566844a  ext3.img
b1cc31edf1d1497a39eff234a1fbfdeaed8b7884a229eef70cb891455166afb0  ext4.img
3fb7a5f42ff2e9ca7630ceb9734b224bafe305cf004eebcf57fe8e3a5566844a  ext3.img
b1cc31edf1d1497a39eff234a1fbfdeaed8b7884a229eef70cb891455166afb0  ext4.img
```

## 5. Vấn đề đã gặp trong Sprint 1 và Sprint 2

- `make_fixtures` thử tạo tệp tạm trước khi từ chối path ngoài `fixtures/` → kiểm tra đường dẫn thực trước khi tạo thư mục hoặc gọi `mktemp`. Log từ FAIL sang PASS với 9 ca từ chối (`build/release/test-logs.{wL4nVP,EQmuas}/cli.log`).
- VM thiếu `wc`, phép đếm dòng stderr của test CLI thất bại → `build/sprint2-vm/prepare.sh` đóng gói `wc`. Log lần sau qua phép kiểm này (`build/release/test-logs.6Il4DA/cli.log`, `fixtures/sprint2/test-logs/guest-release/cli.log`).
- Bản debug thiếu `libasan.so.8` → script chuẩn bị VM chép thư viện do `ldd build/debug/extinspect` liệt kê. Test `image` sau đó PASS trong guest (`build/debug/test-logs.8uf8q1/image.log`, `fixtures/sprint2/test-logs/guest-sanitizer/image.log`).
- LeakSanitizer báo lỗi môi trường ptrace → dùng `ASAN_OPTIONS=detect_leaks=0` trong sandbox, bật kiểm tra rò bộ nhớ trong VM (`build/debug/test-logs.MOIAjC/image.log`, `docs/sprint-1.md`, `docs/sprint-2.md`).

```console
$ cat build/release/test-logs.{wL4nVP,EQmuas,6Il4DA}/cli.log build/debug/test-logs.{8uf8q1,MOIAjC}/image.log fixtures/sprint2/test-logs/guest-release/cli.log
FAIL: make_fixtures returned an unexpected error for /tmp/tmp.4r08t99J4o/fixture-repo/outside/new: fixture script tried to create scratch files before rejecting the path
PASS: 19 cases (10 CLI, 9 fixture path rejections)
tests/test_live.sh: line 78: wc: command not found
build/debug/test_image: error while loading shared libraries: libasan.so.8: cannot open shared object file: No such file or directory
==54==HINT: LeakSanitizer does not work under ptrace (strace, gdb, etc)
tests/test_live.sh: line 81: find: command not found
PASS: 22 cases (13 CLI, 9 fixture path rejections)
```

## 6. Giới hạn và công việc còn lại

- `image` yêu cầu tệp image thường đã unmount, filesystem bắt đầu ở byte 0 và đúng profile trong README. Chương trình kiểm tra trạng thái sạch và cờ `needs_recovery`. Người dùng chịu trách nhiệm unmount. Với các profile không có `64bit`, trường `s_desc_size` bằng 0 hoặc 32 đều chỉ descriptor 32 byte.
- ext3 hỗ trợ tới hết block logic 65803. ext4 hỗ trợ depth 0 và 1. Chương trình từ chối triple indirect, depth lớn hơn 1, thư mục có chỉ mục và dữ liệu inline. Kiểm tra ánh xạ trong từng inode không thay thế `e2fsck` trên toàn image.
- `live` dùng `openat2`, `statx` và FIEMAP cho regular file. Nếu thiếu FIEMAP, CLI vẫn in metadata. Nếu truy vấn lỗi giữa chừng, CLI báo `mapping incomplete` và trả mã 2.
- **[synthetic]** `image` đã kiểm tra symlink cuối path, từ chối symlink giữa path và tra inode ở group 1. `live` từ chối symlink. Sprint 4 đã xác nhận các trường hợp này trên image thật. Việc còn lại là báo cáo cuối kỳ.
- **[measured]** Cả bốn image gốc trong `fixtures/sprint1` và `fixtures/sprint2` khớp SHA-256 đã lưu. Máy ảo Sprint 3 có GNU `find`. `tests/test_live.sh` hiện dừng nếu `find` thất bại, tránh báo PASS khi không thể kiểm tra thư mục bên ngoài.

## 7. Giới hạn của hồ sơ cũ

Log CLI Sprint 1 chỉ lưu tổng số 10 ca. Danh sách từng ca ở mục 3 được suy ra từ mã kiểm thử sau đó. Không có bản mã tại đúng thời điểm nghiệm thu Sprint 1 để đối chiếu từng dòng.
