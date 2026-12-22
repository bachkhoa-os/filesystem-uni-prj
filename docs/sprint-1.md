# Sprint 1 — Kiểm chứng metadata trên ext3 và ext4

## Kiến thức dùng trong Sprint 1

- Superblock mô tả hình học và các tính năng của hệ thống tệp. Mỗi group descriptor chỉ đến bảng inode của một block group. Một mục thư mục nối tên tệp với số inode.
- `statx` đọc metadata qua kernel. Mặt nạ `stx_mask` cho biết trường nào có giá trị. `stx_size` đo kích thước logic theo byte. `stx_blocks` đếm số sector đã cấp phát theo đơn vị 512 byte, bất kể block size của hệ thống tệp.

## Môi trường và lệnh

**[measured]** Bản chạy dùng QEMU 10.1.0 với Linux `6.17.0-41-generic`. Công cụ được biên dịch bằng GCC 15.2.0 và GNU Make 4.4.1. Máy ảo chạy GNU `stat` 9.5, e2fsprogs 1.47.2, Bash 5.2.37 và util-linux 2.41.

```bash
make
make test
ASAN_OPTIONS=detect_leaks=0 make DEBUG=1 test  # Shell sandbox
# Trong VM Linux
bash tests/test_live.sh /lab/build/release/extinspect
bash tests/test_live.sh /lab/build/debug/extinspect
/lab/build/release/test_report
/lab/build/debug/test_report
bash -x scripts/make_fixtures.sh /tmp/sprint1
bash scripts/check_live.sh /tmp/sprint1 /lab/build/release/extinspect
(cd /tmp/sprint1 && sha256sum ext3.img ext4.img)
```

`make_fixtures.sh` tạo hai image 64 MiB bằng `mke2fs -d`, sau đó chạy `dumpe2fs -h`, `e2fsck -fn` và `debugfs` trên image chưa mount. `check_live.sh` mount từng image với `loop,ro,noload`, so sánh từng trường với GNU `stat`, rồi unmount. Đường dẫn `/lab/build/release/extinspect` ở trên là vị trí của tệp thực thi trong VM kiểm chứng. Khi chạy từ bản checkout thông thường, script tự tìm `build/extinspect`.

## Kết quả

**[measured]** Cả hai image có trạng thái `clean`, qua `e2fsck -fn` và có đúng các flag trong hồ sơ. Inode của cả hai image dài 256 byte. Flag `64bit` vắng mặt nên group descriptor dài 32 byte.

| Image | Kích thước block | Flag thực tế |
| --- | --- | --- |
| ext3 | 1024 byte | `has_journal filetype sparse_super large_file` |
| ext4 | 4096 byte | `has_journal filetype extent sparse_super large_file` |

**[measured]** Tất cả các trường do `live` in ra khớp GNU `stat` trên 6 tệp, gồm inode, mode, quyền, UID/GID, số liên kết, kích thước, phần cấp phát và cả bốn timestamp.

| Image | Tệp | Inode | Kích thước (byte) | Cấp phát (sector 512 byte) |
| --- | --- | ---: | ---: | ---: |
| ext3 | `islands.bin` | 14 | 12288 | 16 |
| ext3 | `empty.bin` | 13 | 0 | 0 |
| ext3 | `ladder.bin` | 15 | 275456 | 544 |
| ext4 | `islands.bin` | 15 | 12288 | 16 |
| ext4 | `empty.bin` | 13 | 0 | 0 |
| ext4 | `fragmented.bin` | 14 | 45056 | 56 |

**[measured]** `debugfs` xác nhận `islands.bin` có hole tại offset 4096 byte trên cả hai image. Trên ext3, các block logic `11`, `12`, `267`, `268` của `ladder.bin` ánh xạ tới block vật lý `4663`, `4665`, `4920`, `4923`. Trên ext4, `fragmented.bin` có sáu extent ở độ sâu 1.

**[synthetic]** Hai ca kiểm tra phần in metadata xác nhận rằng trường thiếu bit tương ứng được hiển thị là `unavailable`, giá trị 0 hợp lệ được giữ lại và timestamp trước epoch giữ đủ độ chính xác nano giây. Bản thường và bản ASan/UBSan đều qua hai ca này và mười ca CLI trong VM, với LeakSanitizer được bật ở bản ASan.

Hai image và log đầy đủ của lần chạy nằm trong `fixtures/sprint1/` trên máy đã chạy kiểm chứng, gồm `generation.log`, `live.log` và `sha256.txt`. Các giá trị inode, block vật lý và hash ở lần tạo image tiếp theo có thể khác.
