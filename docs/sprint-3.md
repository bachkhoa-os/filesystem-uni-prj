# Sprint 3 — Giải mã vị trí dữ liệu trên image ext3 và ext4

**[measured] Hoàn thành.** Ngày 12/12/2026, `extinspect image` cho kết quả khớp với `live` và `debugfs bmap` ở cả **297 block logic** của bộ mẫu Sprint 2. Năm tệp có dữ liệu hoặc vùng đã cấp phát. Hai tệp rỗng đều báo `no mapping (size 0)`. SHA-256 của cả hai image giữ nguyên.

## 1. Từ inode đến vị trí dữ liệu

**[design]** Sau khi tra đường dẫn, `image` đọc metadata của inode đích và giải mã `i_block`. Thư mục và tệp thường dùng chung bộ giải mã. Các chỉ số trong cột `source` bắt đầu từ 0.

- Với **ext3**, 12 con trỏ đầu trỏ trực tiếp tới dữ liệu. `i_block[12]` trỏ tới bảng 256 con trỏ. `i_block[13]` thêm một cấp bảng nữa. Khi một con trỏ bằng 0, toàn bộ phần tệp thuộc nhánh đó là hole. Các con trỏ liên tiếp trong cùng bảng có thể gộp thành một dòng nếu chúng cùng chỉ hole hoặc trỏ tới các block dữ liệu liên tiếp.
- Với **ext4**, cây depth 0 chứa tối đa 4 extent trong inode. Ở depth 1, mỗi index trỏ tới một leaf chứa tối đa 340 extent. Khoảng trống giữa các extent tạo thành hole. Giá trị `ee_len` bằng 32768 chỉ 32768 block dữ liệu. Giá trị lớn hơn 32768 chỉ `ee_len − 32768` block unwritten.
- Hai bộ giải mã kiểm tra biên của cả vùng vật lý trước khi giới hạn phần hiển thị theo kích thước tệp. Chúng kiểm tra cả block chứa bảng con trỏ và leaf để phát hiện chu trình, block dùng lại hoặc vùng vật lý chồng nhau. Khi gặp cấu trúc sai, CLI trả mã 3 và ghi lý do vào stderr trước khi in bất kỳ kết quả nào.

## 2. Kết quả trên bảy tệp mẫu

**[measured]** Mỗi image có kích thước 64 MiB, inode 256 byte và group descriptor 32 byte. Cả hai qua `e2fsck -fn` và khớp profile trong [README](../README.md#5-disk-image-mẫu). Bảng đếm cả block logic nằm trong hole.

| Image | Tệp trong `/lab` | Inode | Kích thước (byte) | Block logic | Kết quả |
| --- | --- | ---: | ---: | ---: | --- |
| ext3, 1 KiB | `islands.bin` | 14 | 12288 | 12 | 8 block dữ liệu, 4 block hole |
| ext3, 1 KiB | `ladder.bin` | 15 | 275456 | 269 | Direct, single và double indirect |
| ext3, 1 KiB | `empty.bin` | 13 | 0 | 0 | Không có ánh xạ |
| ext4, 4 KiB | `islands.bin` | 15 | 12288 | 3 | Depth 0, hai extent và một hole |
| ext4, 4 KiB | `fragmented.bin` | 14 | 45056 | 11 | Depth 1, sáu extent và năm hole |
| ext4, 4 KiB | `unwritten.bin` | 16 | 8192 | 2 | Cả hai block đều unwritten |
| ext4, 4 KiB | `empty.bin` | 13 | 0 | 0 | Không có ánh xạ |

### Hai ranh giới của ext3

**[measured]** Bốn lệnh `bmap` cho `/lab/ladder.bin` trên cùng image xác nhận từng chuyển tiếp.

| Block logic | Nguồn | Block dữ liệu | Offset trong image (byte) |
| ---: | --- | ---: | ---: |
| 11 | `i_block[11]` | 4663 | 4774912 |
| 12 | `i_block[12] → block 4664[0]` | 4665 | 4776960 |
| 267 | `i_block[12] → block 4664[255]` | 4920 | 5038080 |
| 268 | `i_block[13] → block 4921[0] → block 4922[0]` | 4923 | 5041152 |

Tại block logic 268, hai lần tra bảng dẫn tới block 4923. Offset trong tệp là `268 × 1024 = 274432` byte. Offset trong image là `4923 × 1024 = 5041152` byte. Ba block 4664, 4921 và 4922 chứa con trỏ. Chúng giải thích vì sao `allocated` là 544 sector 512 byte, tương ứng 272 block, trong khi tệp chỉ có 269 block dữ liệu.

### Extent, hole và unwritten trên ext4

**[measured]** `debugfs ex` cho thấy `fragmented.bin` dùng leaf ở block 2063. Sáu entry trong leaf lần lượt trỏ tới các block 2058, 2059, 2060, 2061, 2062 và 2064. Hai dòng cuối của báo cáo thể hiện hole liền trước extent thứ sáu.

```text
HOLE 36864 4096 - - extent gap
DATA 40960 4096 8454144 2064 inode index 0 -> extent leaf block 2063, entry 5
```

Hai bản `islands.bin` đều có hole ở khoảng byte `[4096, 8192)` và ký tự `B` tại byte 8192. Với `unwritten.bin`, `debugfs bmap` trả về 2067 và 2068 với dấu `(uninit)`. Báo cáo giữ địa chỉ vật lý vì hai block này đã được cấp phát.

```text
UNWRITTEN 0 8192 8466432 2067 inode extent 0
```

## 3. Cách kiểm chứng

**[measured]** Dùng GCC 15.2.0, GNU Make 4.4.1, e2fsprogs 1.47.2, GNU stat 9.5, util-linux 2.41 và Linux 6.17.0-41-generic. Máy ảo QEMU 10.1.0 dùng bản sao có cùng SHA-256 với image gốc.

1. Khi mount ở offset 0 với `loop,ro,noload`, script lưu metadata và ánh xạ từ `live`, đối chiếu với `stat` và `filefrag -v -b1`.
2. Sau khi unmount thành công, script chạy `image`, lấy metadata từ `debugfs stat` và tra từng block logic bằng `debugfs bmap`. Với ext4, `debugfs ex` xác nhận độ sâu và vị trí leaf. Với ext3, `debugfs stat` cho biết các block chứa bảng con trỏ.
3. Script quy đổi về byte, gộp các vùng cùng loại liền nhau về cả địa chỉ logic và vật lý, rồi so sánh loại, offset logic, độ dài và offset vật lý. Các hole kề nhau được gộp theo địa chỉ logic. Thiếu dòng, thiếu kết quả `bmap` hoặc sai quan hệ giữa `fs_block` và `image_off_bytes` đều làm phép kiểm thất bại.
4. Script so sánh metadata từ image với kết quả `stat` đã lưu, so sánh ánh xạ với `live` và kiểm tra lại SHA-256.

**[synthetic]** Bộ kiểm thử chạy 128 lượt đọc image tự dựng, kèm kiểm tra đọc ngắn, `EINTR`, EOF và tràn số. Các ca ánh xạ gồm nhánh rỗng, block cuối thiếu byte, size vượt 32 bit, `ee_len` 32768/32769, nhiều leaf, con trỏ lặp, extent chồng nhau, sai magic, sai depth và triple indirect. Cả bản release và ASan/UBSan đều qua sáu nhóm.

**[measured]** Bài kiểm riêng `tests/test_large_images.sh` tạo hai image tạm, đối chiếu với `debugfs` rồi dọn tệp. Thư mục 1100 mục chiếm 276 block trên ext3 và 69 block trên ext4. Đường dẫn tới mục cuối đi qua double indirect trên ext3 và leaf ngoài inode trên ext4. Tệp thưa `/many` có 360 extent ext4 trải trên hai leaf. Sáu phép so sánh khớp thêm 3947 block logic. Bộ này chỉ đối chiếu ngoại tuyến, tính riêng với 297 block đã đo cả hai chế độ.

**[measured]** Trên các bản sao tạm của image, bốn thay đổi được thử riêng lẻ gồm tăng kích thước `ladder.bin` đến mức cần triple indirect, cho bảng double indirect trỏ về chính nó, đặt depth của `fragmented.bin` thành 2 và cho extent cuối trỏ ra ngoài image. Cả 8 lần chạy trên hai bản build đều trả mã 3, ghi vị trí lỗi vào stderr và để trống stdout. Chi tiết nằm trong `fixtures/sprint3/rejection-checks.log`.

## 4. Chạy lại

**[design]** Từ thư mục gốc, nếu chưa có bộ mẫu, tạo hai image trong thư mục mới theo [hướng dẫn tạo mẫu](../README.md#5-disk-image-mẫu). Giữ hai image ở trạng thái đã unmount khi chạy các bài kiểm ngoại tuyến.

```bash
make test fixtures=fixtures/sprint2
make DEBUG=1 test fixtures=fixtures/sprint2
bash tests/test_large_images.sh build/release/extinspect
build/release/extinspect image fixtures/sprint2/ext3.img /lab/ladder.bin
build/release/extinspect image fixtures/sprint2/ext4.img /lab/fragmented.bin
debugfs -R 'bmap /lab/ladder.bin 268' fixtures/sprint2/ext3.img
debugfs -R 'ex /lab/fragmented.bin' fixtures/sprint2/ext4.img
```

**[measured]** Sandbox của máy chủ chặn thao tác kiểm tra tiến trình của LeakSanitizer. Trong sandbox dùng `ASAN_OPTIONS=detect_leaks=0 make DEBUG=1 test fixtures=fixtures/sprint2`. Trong máy ảo chạy cả bộ kiểm thử với LeakSanitizer bật và có GNU `find` để xác nhận script không ghi ra ngoài thư mục fixture.

**[design]** Trên máy Linux có loop device, chạy phép đối chiếu hai chế độ. Chỉ `mount` và `umount` cần quyền nâng cao.

```bash
bash scripts/check_live.sh fixtures/sprint2 build/release/extinspect
```

**[measured]** SHA-256 trước và sau khi đo trùng nhau cho từng image.

```text
3fb7a5f42ff2e9ca7630ceb9734b224bafe305cf004eebcf57fe8e3a5566844a  ext3.img
b1cc31edf1d1497a39eff234a1fbfdeaed8b7884a229eef70cb891455166afb0  ext4.img
```

Hồ sơ cục bộ tại `fixtures/sprint3/` gồm `versions.txt`, `source-sha256.txt`, `live.log`, log kiểm thử release, sanitizer và hai bản SHA-256. Khi tạo lại image, số inode, vị trí block và SHA-256 có thể khác. Hãy so sánh trên cùng một image trong từng lần chạy.

## 5. Giới hạn

Chương trình nhận image thường, bắt đầu từ byte 0 và đúng profile ở mục 5 của README. Người chạy cần unmount trước khi đọc. Phép kiểm cấu trúc chỉ xét các inode và block đã duyệt. Dùng `e2fsck -fn` để kiểm tra tính nhất quán của toàn bộ image. Sprint 4 sẽ mở rộng bộ mẫu liên kết, inode ngoài group 0, image hỏng trên bản sao riêng và hoàn thiện demo, báo cáo cuối kỳ.
