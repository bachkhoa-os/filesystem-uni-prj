# Sprint 2 — FIEMAP và tra inode theo đường dẫn

## Phạm vi

`extinspect live` đọc `statx` và FIEMAP trên cùng một file descriptor. Báo cáo ánh xạ dùng đơn vị byte và phân biệt dữ liệu, hole, extent unwritten và extent có vị trí vật lý chưa xác định.

`extinspect image` đọc image đã unmount để tìm inode từ đường dẫn tuyệt đối. Kết quả gồm số inode, block group, chỉ số trong bảng inode và vị trí inode tính theo byte trong image. Sprint 2 đọc directory block trực tiếp của ext3 và extent depth 0 của ext4. Ánh xạ dữ liệu của tệp trong image thuộc Sprint 3.

## Chạy lại

**[design]** Chạy từ thư mục gốc trên Linux có e2fsprogs, GNU stat và loop device. Chọn một thư mục fixture mới nếu `fixtures/sprint2` đã tồn tại. Script đối chiếu chỉ cần quyền nâng cao khi mount và unmount.

```bash
set -e
mkdir -p fixtures
bash scripts/make_fixtures.sh fixtures/sprint2 --with-unwritten >fixtures/sprint2-generation.log 2>&1
mv fixtures/sprint2-generation.log fixtures/sprint2/generation.log
make test fixtures=fixtures/sprint2
make DEBUG=1 test fixtures=fixtures/sprint2

(cd fixtures/sprint2 && sha256sum ext3.img ext4.img >sha256-before.txt)
bash scripts/check_live.sh fixtures/sprint2 build/release/extinspect --probe-delalloc >fixtures/sprint2/live.log 2>&1
(cd fixtures/sprint2 && sha256sum ext3.img ext4.img >sha256-after.txt && cmp sha256-before.txt sha256-after.txt)
```

## Kết quả

**[synthetic]** Các ca FIEMAP dùng phản hồi ioctl được kiểm soát để tái hiện nhiều batch, các kiểu hole và extent, cờ lạ, kết quả chồng lấn, tràn số và lỗi giữa chừng. Các ca image dùng buffer tự dựng để kiểm tra đọc ngắn, `EINTR`, EOF, offset ngoài giới hạn, profile lỗi, inode ngoài group 0, bản ghi thư mục sai và symlink.

**[measured]** Chạy bằng GCC 15.2.0, GNU Make 4.4.1 và e2fsprogs 1.47.2. Máy ảo QEMU 10.1.0 dùng Linux `6.17.0-41-generic`, GNU stat 9.5 và util-linux 2.41. Hai image qua `e2fsck -fn` và khớp profile trong README.

| Image | Tệp | Inode từ `image`, `stat` và `debugfs` | Ánh xạ từ `live` khớp `filefrag` |
| --- | --- | --- | --- |
| ext3 | `islands.bin` | 14 | Hai vùng dữ liệu, một hole |
| ext3 | `empty.bin` | 13 | Tệp rỗng |
| ext3 | `ladder.bin` | 15 | Ba vùng dữ liệu |
| ext4 | `islands.bin` | 15 | Hai vùng dữ liệu, một hole |
| ext4 | `empty.bin` | 13 | Tệp rỗng |
| ext4 | `fragmented.bin` | 14 | Sáu vùng dữ liệu |
| ext4 | `unwritten.bin` | 16 | 8192 byte unwritten |

**[measured]** Hai tệp `islands.bin` có hole ở byte 4096 và ký tự `B` ở byte 8192. SHA-256 của cả hai image giống nhau trước và sau khi đối chiếu mounted và tra inode.

**[measured]** Trong lần thăm dò trên bản sao ext4 có thể ghi, cả hai công cụ thấy delayed allocation ngay lần đầu. `extinspect` báo 4096 byte với cờ `UNKNOWN` và `DELALLOC`, cùng vị trí vật lý `unknown`. Kết quả chuẩn hoá khớp `filefrag`.

**[measured]** Bản release và ASan/UBSan qua cả sáu nhóm kiểm thử. Bản chạy trong QEMU bật LeakSanitizer. Sandbox của máy chủ cần `ASAN_OPTIONS=detect_leaks=0`.

## Hồ sơ lưu trữ

Code và bài test nằm cùng báo cáo trong repo. Thư mục `fixtures/sprint2/` lưu ngoài Git, gồm hai image sparse, `generation.log`, kết quả thô và chuẩn hoá trong `live.log`, log kiểm thử thường và sanitizer, cùng hai bản SHA-256 của image. `source-sha256.txt` ghi dấu vân tay của code, script và bài test tại thời điểm nghiệm thu. Git HEAD `b992a1e5b880d7dab1fae8e923697ebe8d6fe5e9` là mốc trước các thay đổi trong working tree.
