# Sprint 1 — Bản đơn giản

Mục tiêu của Sprint 1 là làm bản đầu tiên của `extinspect` để xem thông tin cơ bản của một tệp trên ext3 và ext4.

## Chạy thử

```bash
make
build/extinspect live README.md
```

Lệnh `live` in ra số inode, quyền, chủ sở hữu, kích thước và thời gian của tệp. Xem [báo cáo Sprint 1 đầy đủ](sprint-1.md) để biết cách tạo image và kiểm tra kết quả.

## Tóm tắt kết quả

**[measured]**

- Tạo hai image mẫu, một ext3 và một ext4. Cả hai qua kiểm tra `e2fsck` và có đúng các flag theo thiết kế.
- Đối chiếu thông tin của 6 tệp trong máy ảo. Kết quả của `extinspect live` khớp với `stat`.
- Chạy 12 ca kiểm thử. Tất cả đều đạt.
