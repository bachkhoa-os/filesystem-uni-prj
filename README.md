# extinspect — đọc metadata, inode/extent và vị trí block của file trên ext3/ext4

**Đề tài:** Tìm hiểu ext3/ext4 trên Linux và xây dựng chương trình dùng API để đọc metadata, inode/extent và vị trí block của file.

`extinspect` là tool dòng lệnh viết bằng C, **chỉ đọc**. Với một file trên ext3/ext4, tool cho biết:

1. **Metadata**: inode number, permission, owner, link count, size, timestamp.
2. **Vị trí dữ liệu**: file nằm ở những block nào trên thiết bị, mỗi đoạn dài bao nhiêu.

Hai chế độ đọc cùng một tệp theo hai cách độc lập. Script kiểm chứng ở mục 7 so sánh kết quả sau khi unmount image.

- `live`: hỏi kernel qua `statx` và `ioctl(FS_IOC_FIEMAP)`.
- `image`: tự đọc disk image, tự giải mã superblock, directory, inode, block pointer và extent tree.

Hai cách ra cùng kết quả thì đáng tin. Nếu lệch, decoder sai hoặc mình hiểu chưa đúng ở đâu đó. Chỗ lệch đó đáng viết vào báo cáo.

**Disk image** là một file thường chứa nguyên một filesystem. Tạo bằng `truncate`, rồi chạy `mke2fs` lên file đó. Dùng image để thử thoải mái mà không đụng vào ổ thật.

> **[measured] Phần kỹ thuật của Sprint 4 hoàn thành.** Trên bộ mẫu mở rộng, 13 lượt tệp với 317 block logic khớp giữa `image`, `live` và `debugfs`. 22 bản sao image hỏng đều bị từ chối. Xem [kết quả và cách chạy lại](docs/sprint-4.md).

## 1. Hai chế độ

| Lệnh | Làm gì |
| --- | --- |
| `extinspect live /mnt/extlab/lab/islands.bin` | Mở file trên filesystem đang mount. Đọc metadata bằng `statx`, đọc vị trí dữ liệu bằng FIEMAP, cùng trên một file descriptor. |
| `extinspect image ext4.img /lab/islands.bin` | Mở disk image đã unmount, chỉ đọc. Đi từ root directory của image theo path để tìm inode, rồi giải mã inode và vị trí block. |

Path trong chế độ `image` tính từ root directory **của image** (`/lab/islands.bin`), không phải từ mount point.

## 2. Kiến thức nền

### 2.1 Bố cục trên đĩa

```
byte 0     1024
│ boot area │ superblock │ group descriptor table │ block group 0 │ block group 1 │ ...
```

- Superblock luôn nằm ở byte 1024. Với block size 1 KiB, superblock là block 1 và group descriptor table bắt đầu ở block 2. Với block size 4 KiB, superblock nằm trong block 0 và group descriptor table bắt đầu ở block 1.
- Mỗi block group có: block bitmap, inode bitmap, inode table, rồi data block. Một số group có thêm bản backup của superblock và group descriptor table (feature `sparse_super`).
- Group descriptor cho biết inode table của group đó bắt đầu ở block nào.

### 2.2 Từ path đến inode

- **Inode** là record chứa thông tin của file: loại, permission, owner, size, timestamp, và chỗ lưu dữ liệu. Tên file không nằm trong inode.
- Directory cũng là một file. Dữ liệu của nó là danh sách directory entry `(inode, rec_len, name_len, file_type, name)`.
- Root directory luôn là inode 2. Để tra `/lab/islands.bin`: đọc dữ liệu của inode 2, tìm `lab`. Đọc dữ liệu của `lab`, tìm `islands.bin`.
- Tìm inode trên đĩa:

```
group = (ino - 1) / inodes_per_group
index = (ino - 1) % inodes_per_group
byte  = inode_table_block(group) × block_size + index × inode_size
```

### 2.3 Từ inode đến data block

| | ext3 | ext4 |
| --- | --- | --- |
| Cách map | 15 pointer trong inode: 12 direct, 1 single indirect, 1 double indirect, 1 triple indirect | Extent tree. Mỗi extent là một dãy block liên tiếp |
| Lưu ở đâu | `i_block` (60 byte) | `i_block` (60 byte): header 12 byte + tối đa 4 entry 12 byte. Entry thừa nằm ở leaf block |
| Hole | Pointer bằng 0 | Khoảng trống giữa hai extent |
| Journal | Có (`has_journal`) | Có (`has_journal`) |

**ext3, block size 1 KiB.** Mỗi indirect block chứa 256 pointer. Logical block 0–11 là direct, 12–267 đi qua single indirect, 268–65803 đi qua double indirect. Hai ranh giới 11/12 và 267/268 dễ sai nhất, nên được test riêng.

**ext4, block size 4 KiB.** Header của extent tree có magic `0xF30A`, số entry, số entry tối đa và **depth** của cây.

- Depth 0: entry trong inode là extent `(logical block đầu, length, physical block đầu)`.
- Depth 1: entry trong inode là index trỏ tới leaf block. Leaf block chứa các extent.
- Length lớn hơn 32768 nghĩa là extent **unwritten**: đã cấp phát nhưng đọc ra toàn số 0. Length thật là giá trị trừ 32768.

### 2.4 Ba loại địa chỉ, không được trộn

| Đại lượng | Ý nghĩa | Đơn vị khi in ra |
| --- | --- | --- |
| Logical offset | Vị trí trong file | byte |
| Block number | Số thứ tự block trong filesystem | block, ghi kèm block size |
| Image/device offset | `block number × block_size` (image bắt đầu từ byte 0) | byte |

Mọi con số in ra đều ghi kèm đơn vị.

### 2.5 Hai API của kernel

- **`statx`** trả metadata kèm `stx_mask`, cho biết field nào thực sự có giá trị. `stx_blocks` tính theo đơn vị 512 byte, không phải theo block size của filesystem.
- **FIEMAP** trả danh sách extent của file theo từng batch. Mỗi extent có logical offset, physical offset (byte trên thiết bị), length và flag.
- Các trường hợp đặc biệt:
  - **Hole**: không có block nào được cấp phát. FIEMAP không trả extent cho vùng đó.
  - **Unwritten**: đã cấp phát, đọc ra số 0, có flag `FIEMAP_EXTENT_UNWRITTEN`.
  - **Delayed allocation**: đã giữ chỗ nhưng chưa có địa chỉ. Physical offset lúc này là *unknown*.

## 3. Đọc kết quả

Khi in trực tiếp ra terminal, cả `image` và `live` đều căn cột theo chiều rộng cửa sổ. Nếu bảng quá rộng, mỗi vùng dữ liệu được trình bày thành một nhóm dòng. Thời gian hiển thị theo UTC đến nano giây. Dấu phẩy phân cách hàng nghìn, còn `(B)` là đơn vị byte.

- `image` hiển thị vị trí inode, offset trong image và số block của filesystem. Cột `#` chỉ đến dòng cùng số trong `MAPPING SOURCES`.
- `live` hiển thị offset trên thiết bị và các cờ FIEMAP, gồm cả giá trị hex và tên cờ.
- Đặt `NO_COLOR=1` để tắt màu mà vẫn giữ bảng. Với `TERM=dumb`, chương trình tắt màu và dùng đường kẻ ASCII. Đường kẻ cũng dùng ASCII nếu locale không hỗ trợ UTF-8.
- Khi chuyển đầu ra qua pipe hoặc ghi vào tệp, chương trình giữ định dạng văn bản cho script. Số byte được in liền, thời gian tính từ Unix epoch.

### 3.1 Bảng ánh xạ trên ext3

**[measured]** Hai mục cuối của lệnh `NO_COLOR=1 build/extinspect image fixtures/sprint2/ext3.img /lab/ladder.bin` trên terminal 120 cột.

```text
BLOCK MAPPING  ·  3 ranges
────────────────────────────────────────────────────────────────────────────────────────────────
  #    Kind    File offset (B)    Length (B)    Image offset (B)    FS block    Addressing
  ─    ────    ───────────────    ──────────    ────────────────    ────────    ───────────────
  1    DATA                  0        12,288           4,763,648       4,652    Direct
  2    DATA             12,288       262,144           4,776,960       4,665    Single indirect
  3    DATA            274,432         1,024           5,041,152       4,923    Double indirect

MAPPING SOURCES
────────────────────────────────────────────────────────────────────────────────────────────────
  [1]  i_block[0..11]
  [2]  i_block[12] → block 4664[0..255]
  [3]  i_block[13] → block 4921[0] → block 4922[0]
```

Dòng 3 bắt đầu ở byte `274432` của tệp, tức block logic `268`. Lần theo `i_block[13]` qua hai block con trỏ `4921` và `4922` sẽ tới block dữ liệu `4923`, ở byte `4923 × 1024 = 5041152` của image.

### 3.2 Đầu ra qua pipe trên ext4

**[measured]** Trích các phần liên quan đến vị trí dữ liệu từ lệnh `build/extinspect image fixtures/sprint2/ext4.img /lab/islands.bin | cat`. Tệp có 4096 byte `A`, một hole dài 4096 byte, rồi 4096 byte `B`.

```text
[resolve]
path: /lab/islands.bin
[inode]
inode: 15
group: 0
index: 14
image offset: 19968 bytes
```

```text
[mapping]
block size: 4096 bytes
kind logical_off_bytes length_bytes image_off_bytes fs_block source
DATA 0 4096 8458240 2065 inode extent 0
HOLE 4096 4096 - - extent gap
DATA 8192 4096 8462336 2066 inode extent 1
```

- Inode table của group 0 bắt đầu ở block 4. Inode 15 có index 14, nằm ở byte `4 × 4096 + 14 × 256 = 19968` của image.
- Tại byte 4096 của tệp, `HOLE` có hai dấu `-` vì vùng này không có block vật lý.
- Tại byte 8192 của tệp, byte `B` đầu tiên nằm ở block 2066, tức byte `2066 × 4096 = 8462336` của image.

Khi tạo lại image, vị trí vật lý có thể thay đổi. Lấy số block từ `debugfs` trên đúng image cần đo.

## 4. Phạm vi

**Hỗ trợ**

- Regular file, file rỗng, file có hole và extent unwritten (ext4).
- `image` trả inode của chính symlink ở **cuối** path. `live` chỉ nhận regular file và từ chối symlink ở mọi thành phần của path.
- ext3 block size 1 KiB: direct, single indirect, double indirect.
- ext4 block size 4 KiB: extent tree depth 0 và 1.

Hard link, symlink và inode ngoài group 0 được kiểm chứng trên cả hai image của bộ mẫu Sprint 4.

**Giới hạn**

- Ghi vào filesystem, replay journal, image chưa unmount sạch hoặc còn `needs_recovery`.
- Triple indirect, extent tree depth từ 2 trở lên.
- Feature ngoài profile ở mục 5: `flex_bg`, `64bit`, `metadata_csum`, `bigalloc`, `inline_data`, `huge_file`, encryption, ...
- Image có partition table hoặc filesystem không bắt đầu từ byte 0.
- Symlink nằm **giữa** path.

Người chạy cần unmount image trước khi dùng `image`. Tool kiểm tra trạng thái sạch trong superblock và không tự tra danh sách mount của hệ điều hành.

## 5. Disk image mẫu

Cả hai profile dùng inode 256 byte và group descriptor 32 byte.

| | ext3 | ext4 |
| --- | --- | --- |
| Block size | 1 KiB | 4 KiB |
| compat | `has_journal` | `has_journal` |
| incompat | `filetype` | `filetype`, `extent` |
| ro_compat | `sparse_super`, `large_file` | `sparse_super`, `large_file` |
| Cần test | direct, single indirect, double indirect | extent tree depth 0 và 1 |

Bộ mẫu gồm các tệp sau. Hai hàng cuối chỉ có khi tạo với `--full`.

| File | Mục đích |
| --- | --- |
| `islands.bin` | Có hole: `A` ở offset 0, hole ở byte 4096, byte `B` ở byte 8192 |
| `ladder.bin` (ext3) | Đủ lớn để vượt ranh giới logical block 11/12 và 267/268. Mỗi block mang số thứ tự của nó để đối chiếu nội dung |
| `fragmented.bin` (ext4) | Nhiều đoạn dữ liệu cách nhau bằng hole, hơn 4 extent để ép extent tree depth 1 |
| `unwritten.bin` (ext4) | Tạo bằng `fallocate`, chỉ có extent unwritten |
| `empty.bin` | Size 0 |
| `islands.link`, `islands.sym` | Hard link và symlink tới `islands.bin` |
| `far.bin`, inode ngoài group 0 | Kiểm tra công thức group/index |

**[design]** Chạy từ thư mục gốc của dự án. Mỗi lệnh cần một thư mục chưa tồn tại. Các ví dụ ở mục 3 dùng `fixtures/sprint2`. Demo và phép kiểm đầy đủ dùng `fixtures/sprint4`.

```bash
mkdir -p fixtures
bash scripts/make_fixtures.sh fixtures/sprint2 --with-unwritten
bash scripts/make_fixtures.sh fixtures/sprint4 --full
```

Script tạo hai image 64 MiB bằng `mke2fs -d`, thêm `unwritten.bin` bằng `debugfs` trên image mới và kiểm tra bằng `dumpe2fs -h`, `e2fsck -fn` và `debugfs`. Bước này không cần mount. Chỉ script đối chiếu `live` ở mục 7 cần quyền mount và unmount. Kernel mới thường dùng driver ext4 để mount cả image ext3.

## 6. Kiểm chứng

Mỗi kết quả của `extinspect` được đối chiếu với một tool độc lập:

| Cần kiểm | Tool đối chiếu |
| --- | --- |
| inode, permission, owner, size, số sector 512 B | `stat` |
| extent trên filesystem đang mount | `filefrag -v` (đơn vị là block, cần đổi sang byte) |
| inode và block trên image chưa mount | `debugfs -R "stat <ino>"`, `ex`, `blocks`, `bmap <file> <logical block>` |
| feature và geometry (block size, inode/group, inode size) | `dumpe2fs -h` |
| image nhất quán | `e2fsck -fn` |
| image không bị sửa | `sha256sum` trước và sau khi chạy `image` |

Cách so sánh: đổi mọi thứ sang **byte**. Trước khi so, gộp các đoạn liền nhau cả về logical lẫn physical và cùng loại, vì kernel và decoder có thể chia extent khác nhau.

Các điểm cần test riêng:

- ext3: logical block 11/12 và 267/268.
- ext4: extent tree depth 0 và depth 1, đối chiếu từng extent với `debugfs`.
- `islands.bin`: hole ở byte 4096, byte `B` ở byte 8192. Physical block lấy từ tool tham chiếu, trên chính image đó.
- File rỗng, extent unwritten, inode ngoài group 0, hard link, symlink.
- Image lỗi (làm trên bản copy riêng): feature ngoài profile, image bị cắt ngắn, pointer ngoài phạm vi, directory entry sai length.

Trong báo cáo, tách rõ ba loại: **ví dụ thiết kế**, **ca synthetic** (buffer tự dựng) và **kết quả đo trên image mẫu**.

## 7. Build và dùng

Cần: GCC, Make, libc, Linux UAPI headers. Bash và e2fsprogs để tạo image và kiểm chứng. Tool **không** dùng `libext2fs`, vì mục đích là tự giải mã để đối chiếu với e2fsprogs.

**[measured]** Chạy từ thư mục gốc với bộ mẫu ở mục 5. Các lệnh dưới đây không cần root.

```bash
make
make inspect FILE=README.md
build/extinspect image fixtures/sprint2/ext3.img /lab/ladder.bin
build/extinspect image fixtures/sprint2/ext4.img /lab/fragmented.bin
make test fixtures=fixtures/sprint4
make DEBUG=1 test fixtures=fixtures/sprint4
bash tests/test_large_images.sh build/release/extinspect
bash scripts/demo.sh
```

`make test` mặc định dùng `fixtures/sprint1`. Nếu cả `ext3.img` lẫn `ext4.img` đều vắng mặt, hai nhóm kiểm thử image thật sẽ báo `SKIP`. Dùng `fixtures=fixtures/sprint4` để kiểm đủ mọi trường hợp. Bài kiểm thư mục lớn chạy riêng, tự tạo và dọn hai image tạm.

**[measured]** Trên Linux có loop device, lệnh sau mount từng image với `loop,ro,noload`, lưu kết quả `live`, `stat` và `filefrag`, rồi unmount trước khi chạy `image` và `debugfs`. Script so sánh ánh xạ theo byte và kiểm lại SHA-256.

```bash
bash scripts/check_live.sh fixtures/sprint4 build/release/extinspect
```

**[measured]** Nếu không muốn dùng quyền root, chạy cùng phép kiểm trong máy ảo QEMU. Cần có sẵn cả bản release và bản debug từ hai lệnh `make test` ở trên.

```bash
bash scripts/run_vm.sh fixtures/sprint4
```

Xem [Sprint 1 — metadata](docs/sprint-1.md), [Sprint 2 — FIEMAP và tra inode](docs/sprint-2.md), [Sprint 3 — giải mã ánh xạ dữ liệu](docs/sprint-3.md) và [Sprint 4 — liên kết, inode ngoài group 0 và image lỗi](docs/sprint-4.md).

Quy ước cho coding agent nằm trong [AGENT.md](AGENT.md).

## 8. Kế hoạch 8 tuần

| Sprint | Việc | Đạt khi |
| --- | --- | --- |
| 1 · Tuần 1–2 | Đọc tài liệu ext3/ext4. Cài e2fsprogs trên máy Linux. Viết script tạo hai image mẫu, ghi lại version tool và feature thực tế. `live` in metadata từ `statx`. | Hai image qua `e2fsck -fn` và `dumpe2fs -h` đúng profile. Metadata của `live` khớp `stat`. |
| 2 · Tuần 3–4 | `live` thêm FIEMAP (batch, hole, unwritten, delayed allocation). `image` kiểm tra superblock và profile, tra path ra inode. | Mapping của `live` khớp `filefrag -v`. `image` ra cùng inode number với `stat` và `debugfs`. |
| 3 · Tuần 5–6 | Giải mã vị trí block trong image: ext3 (direct, single, double indirect), ext4 (extent tree depth 0 và 1). | Block khớp `debugfs` và khớp `live` trên cả hai image, kể cả các ranh giới ở mục 6. |
| 4 · Tuần 7–8 | Test file rỗng, unwritten, inode ngoài group 0, hard link, symlink, image lỗi. Kiểm tra hash image gốc. Hoàn thiện demo và báo cáo. | Mọi trường hợp ở mục 6 có kết quả. SHA-256 image gốc không đổi. Báo cáo tách rõ thiết kế, synthetic và kết quả đo. |

## 9. Tài liệu tham khảo

- [Linux FIEMAP](https://docs.kernel.org/filesystems/fiemap.html)
- [ext4 on-disk layout (tài liệu kernel)](https://docs.kernel.org/filesystems/ext4/index.html)
- [statx(2)](https://man7.org/linux/man-pages/man2/statx.2.html)
- Man page của `mke2fs`, `dumpe2fs`, `debugfs`, `e2fsck`, `filefrag`
