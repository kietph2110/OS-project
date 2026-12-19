# Project 08: Futexes, Semaphores, Condition Variables (xv6-riscv)
Bài tập lớn môn Hệ điều hành - Học kỳ 20261

## Thành viên nhóm:
1. Phạm Nguyễn Anh Kiệt - 20233483
2. Đặng Trung Kiên - 20233473
3. Trần Ngọc Lâm - 20223714

## Build và chạy

Hướng dẫn cho Ubuntu (CI của nhóm chạy trên Ubuntu 26.04). Trên Windows có thể
dùng Ubuntu trong WSL. Cần QEMU phiên bản 7.2 trở lên.

### 1. Cài công cụ

```sh
sudo apt-get update
sudo apt-get install -y git make gcc python3 bc gcc-riscv64-linux-gnu qemu-system-riscv
```

### 2. Lấy mã nguồn và khởi động xv6

```sh
git clone https://github.com/kietph2110/OS-project.git
cd OS-project
make qemu
```

Khi dấu nhắc `$` hiện ra là xv6 đã chạy. Thoát QEMU: bấm `Ctrl-a`, thả ra rồi
bấm `x`. Số CPU mặc định là 3, có thể đổi bằng `make qemu CPUS=1`.

### 3. Chạy kiểm thử trong shell của xv6

| Lệnh | Nội dung |
|---|---|
| `projecttests` | Chạy toàn bộ test của đề tài, kiểm tra thêm rò rỉ trang nhớ và inode |
| `projecttests stress` | Chạy các test đồng thời, mỗi test 10 lần |
| `rwlocktest` | Test khóa đọc–ghi (`user/urwlock.c`): nhiều reader cùng đọc, writer độc quyền, writer không bị đói, không rò rỉ trang |
| `futexbench` | Đo ping-pong qua futex và condition variable; so sánh mutex, spinlock, yield lock, semaphore |
| `futexbench 1000 100 2` | Bản chạy nhanh: số vòng tăng, số lượt ping-pong, số lần lặp |
| `usertests` | Bộ test gốc của xv6 |
| `grind` | Test ngẫu nhiên gốc của xv6, chạy liên tục đến khi thoát QEMU |

`projecttests` chạy thành công khi dòng cuối là `projecttests: ALL PASS`.
Thời gian của `futexbench` đọc từ bộ đếm `time` của RISC-V (10 MHz trên QEMU) và in bằng micro giây (us). Mỗi phép đo khóa in trung bình (`mean`), độ lệch chuẩn (`sd`), thời gian ngắn nhất và dài nhất của các lần lặp; thời gian không tính `fork`.

### 4. Chạy kiểm thử tự động từ máy ngoài

```sh
./test-xv6.py usertests
CPUS=1 ./test-xv6.py projecttests
CPUS=4 ./test-xv6.py projecttests
CPUS=4 ./test-xv6.py stress
CPUS=4 ./test-xv6.py bench
./test-xv6.py crash
```

GitHub Actions chạy các bước này mỗi lần push (`.github/workflows/test.yml`).

## Thành phần chính

| Phần | Tệp |
|---|---|
| `futex_wait`, `futex_wake` | `kernel/sysproc.c`, `kernel/proc.c` |
| Trang nhớ chia sẻ `shmalloc` | `kernel/vm.c`, `kernel/kalloc.c` |
| Mutex, semaphore, condition variable, barrier, bounded buffer, philosophers | `user/usync.c`, `user/usync.h` |
| Khóa đọc–ghi (reader–writer lock) | `user/urwlock.c`, `user/urwlock.h` |
| Test và đo đạc | `user/projecttests.c`, `user/futexbench.c`, `user/futexstress.c` |

Tài liệu thiết kế nằm trong thư mục `docs/`. Mã gốc xv6 của MIT và giấy phép xem
ở tệp `README` và `LICENSE`.
