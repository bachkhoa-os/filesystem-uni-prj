# Sprint 4 — Liên kết, inode ngoài group 0 và image lỗi

**[measured] Phần kỹ thuật hoàn thành ngày 22/12/2026.** Trên bộ mẫu mở rộng, `image`, `live` và e2fsprogs khớp nhau ở 13 lượt tệp, gồm 317 block logic (hard link được đếm lại). 22 bản sao image bị sửa hỏng đều bị từ chối với mã 3. SHA-256 của hai image gốc giữ nguyên. Báo cáo cuối kỳ làm sau phần này.

## 1. Bộ mẫu mở rộng

**[design]** `bash scripts/make_fixtures.sh fixtures/sprint4 --full` tạo mọi tệp của các sprint trước, thêm `islands.link`, `islands.sym` và `far.bin`.

Bộ mẫu cũ không có inode nào ngoài group 0. Image ext4 cũ còn chỉ có một group. Bộ mới dùng 16 inode mỗi group (`-N 128` trên ext3, `-g 8192 -N 32` trên ext4). 11 inode đầu được dành sẵn, nên 8 tệp phụ là đủ để lấp đầy group 0. `far.bin` được ghi sau cùng bằng `debugfs`. Script dừng nếu tệp này vẫn nằm trong group 0.

**[measured]** Vị trí inode khớp `debugfs imap`.

| Image | Tệp trong `/lab` | Inode | Group | Index | Offset trong image (byte) | Số liên kết |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| ext3 | `empty.bin` | 13 | 0 | 12 | 8192 | 1 |
| ext3 | `islands.bin`, `islands.link` | 22 | 1 | 5 | 8395008 | 2 |
| ext3 | `islands.sym` | 23 | 1 | 6 | 8395264 | 1 |
| ext3 | `ladder.bin` | 24 | 1 | 7 | 8395520 | 1 |
| ext3 | `far.bin` | 25 | 1 | 8 | 8395776 | 1 |
| ext4 | `empty.bin` | 13 | 0 | 12 | 19456 | 1 |
| ext4 | `fragmented.bin` | 22 | 1 | 5 | 33572096 | 1 |
| ext4 | `islands.bin`, `islands.link` | 23 | 1 | 6 | 33572352 | 2 |
| ext4 | `islands.sym` | 24 | 1 | 7 | 33572608 | 1 |
| ext4 | `unwritten.bin` | 25 | 1 | 8 | 33572864 | 1 |
| ext4 | `far.bin` | 26 | 1 | 9 | 33573120 | 1 |

Ví dụ với `far.bin` trên ext4: `(26 − 1) / 16 = 1` dư `9`. `debugfs` cho biết inode này nằm ở block 8196, offset `0x900`, tức `8196 × 4096 + 2304 = 33573120`.

- **Hard link**: hai tên trả cùng inode, cùng ánh xạ, số liên kết là 2.
- **Symlink**: `image` trả inode của chính symlink và ghi rõ `mapping not decoded (symbolic link)`. Metadata khớp `stat` lúc mount. `live` từ chối symlink với mã 2.

## 2. Image lỗi

**[measured]** `tests/test_bad_images.sh` sửa một trường trên mỗi bản sao tạm. Trước khi sửa, bản sao phải đọc được. Sau khi sửa, CLI phải trả mã 3, để trống stdout và nêu đúng lý do.

| Lỗi | ext3 | ext4 |
| --- | :---: | :---: |
| Sai magic của superblock | ✓ | ✓ |
| Chưa unmount sạch, cờ `needs_recovery` | ✓ | ✓ |
| Thừa `64bit`, thừa `metadata_csum`, thiếu `has_journal` | ✓ | ✓ |
| Image bị cắt còn 32 MiB | ✓ | ✓ |
| Directory entry có `rec_len` bằng 3 | ✓ | ✓ |
| Con trỏ dữ liệu ra ngoài filesystem | ✓ | ✓ |
| Bảng double indirect trỏ về chính nó | ✓ | |
| Kích thước cần triple indirect | ✓ | |
| Extent tree depth 2, sai magic của leaf | | ✓ |

## 3. Thay đổi trong chương trình

- Khi feature không đúng profile, thông báo nêu tên mọi feature thừa và thiếu. Tên khớp `dumpe2fs` ở mọi bit mà công cụ này có tên. Bit lạ in dạng hex. Ví dụ với image ext4 tạo bằng tham số mặc định của `mke2fs` 1.47.2:

```text
unexpected: ext_attr, resize_inode, dir_index, orphan_file, 64bit, flex_bg, metadata_csum_seed, huge_file, dir_nlink, extra_isize, metadata_csum
```

- `live` nói rõ khi path có symlink.
- Script so sánh đối chiếu thêm block group và offset của inode với `debugfs imap`. Khi cố tình làm sai offset, group hoặc dòng thông báo symlink, phép so sánh đều báo lỗi.

## 4. Cách kiểm chứng

**[measured]** Trên máy chủ và trong QEMU 10.1.0 (Linux 6.17.0-41-generic, e2fsprogs 1.47.2, GNU stat 9.5), bản release và ASan/UBSan đều qua bảy nhóm. LeakSanitizer bật trong máy ảo.

| Nhóm | Số ca |
| --- | ---: |
| Metadata report | 18 |
| FIEMAP | 15 |
| Image decoder | 130 |
| CLI | 22 |
| Mapping diff | 11 |
| Fixture images | 2 |
| Bad images | 22 |

Bộ mẫu Sprint 2 cũng được đo lại trong máy ảo với mã hiện tại và vẫn khớp cả 297 block. `tests/test_large_images.sh` khớp trên cả hai bản build. Một bản clone mới, sau `make clean`, build được, qua bảy nhóm và phép kiểm trong máy ảo với bộ mẫu Sprint 4.

```bash
make test fixtures=fixtures/sprint4
make DEBUG=1 test fixtures=fixtures/sprint4
bash tests/test_large_images.sh build/release/extinspect
bash scripts/run_vm.sh fixtures/sprint4 --probe-delalloc
bash scripts/demo.sh --pause
```

`scripts/run_vm.sh` chạy phép đối chiếu cần mount trong máy ảo, nên máy chủ không cần quyền root. Kernel và log nằm trong `.vm/`, ngoài phạm vi của `make clean`. `scripts/demo.sh` đặt kết quả của `extinspect` cạnh `debugfs`. Bỏ `--pause` để chạy liền mạch.

SHA-256 của bộ mẫu đã đo:

```text
6f35e21fc761bc0ebb294960a703c694fa77ebbce9d27f64c7d3a50e660c9bbd  ext3.img
710579212e766c52b73526bb53c2b3260555f674783027e9307e644c86361a34  ext4.img
```

Log lưu ngoài Git tại `fixtures/sprint4/`. Khi tạo lại image, số block và SHA-256 có thể khác.

## 5. Giới hạn và việc còn lại

- Giới hạn hỗ trợ giữ nguyên như [README](../README.md#4-phạm-vi). Chương trình không giải mã đích của symlink.
- Các ca lỗi chỉ sửa từng trường riêng lẻ. Chưa thử fuzzing.
- Nhánh `origin/dev` của Nguyen Duc Tu đọc loại filesystem, thiết bị, mount point và dung lượng qua `statfs` và `/proc/self/mounts`. Phần này chưa gộp vào `extinspect`. Nhánh đó đang commit cả tệp nhị phân `build/test_filesystem`.
