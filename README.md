# Project 26107: Futex, Semaphore, Condition Variable trên xv6-riscv

Bài tập lớn môn Hệ điều hành, học kỳ 20261 (đề tài số 08).

## Mục lục

1. [Thành viên và phân công](#1-thành-viên-và-phân-công)
2. [Bài toán và mục tiêu](#2-bài-toán-và-mục-tiêu)
3. [Kiến trúc](#3-kiến-trúc)
4. [System call mới](#4-system-call-mới)
5. [Thiết kế trong kernel](#5-thiết-kế-trong-kernel)
6. [Thư viện đồng bộ tầng user](#6-thư-viện-đồng-bộ-tầng-user)
7. [Build và chạy](#7-build-và-chạy)
8. [Kiểm thử](#8-kiểm-thử)
9. [Đo hiệu năng](#9-đo-hiệu-năng)
10. [Hạn chế](#10-hạn-chế)
11. [Các tệp thay đổi và tài liệu](#11-các-tệp-thay-đổi-và-tài-liệu)

## 1. Thành viên và phân công

| Thành viên | MSSV | Phần phụ trách |
|---|---|---|
| Phạm Nguyễn Anh Kiệt | 20233483 | `futex_wait`, `futex_wake`, `yield`, `freeinodes`; `futexbench`; `futexstub`, `futexstress`, `projecttests`; CI; quản lý dự án và báo cáo |
| Đặng Trung Kiên | 20233473 | Trang nhớ chia sẻ (`PTE_SH`, đếm tham chiếu), `shmalloc`, `freepages`; `shmtest`, `usyncleak`; reader-writer lock |
| Trần Ngọc Lâm | 20223714 | `futex_key`; thư viện `usync` và các test của thư viện |

## 2. Bài toán và mục tiêu

xv6 gốc không có cách nào để chương trình người dùng chờ một khóa mà không tốn
CPU: hoặc quay vòng (spin), chiếm trọn một CPU, hoặc `pause` rồi thử lại. Các
tiến trình cũng không có vùng nhớ chung để đặt biến khóa, vì `fork()` sao chép
toàn bộ bộ nhớ.

Đề tài bổ sung **futex** (fast userspace mutex) cho xv6:

- Khi **không tranh chấp**, khóa và mở khóa chỉ dùng lệnh nguyên tử RISC-V ở
  tầng user, không vào kernel.
- Khi **có tranh chấp**, tiến trình gọi `futex_wait` để ngủ trong kernel và
  được đánh thức bằng `futex_wake`.

Trên nền đó, nhóm xây mutex, semaphore, condition variable, barrier, bounded
buffer, dining philosophers và reader-writer lock.

## 3. Kiến trúc

```
 Chương trình user (test, benchmark)
          │
 Thư viện đồng bộ   user/usync.c, user/urwlock.c
          │  lệnh nguyên tử; chỉ gọi kernel khi phải ngủ / đánh thức
 ─────────┼──────────────────────────────────────────── system call
          │
 Kernel   futex_wait / futex_wake    kernel/sysproc.c, kernel/proc.c
          futex_key (ảo → vật lý)    kernel/vm.c
          trang chia sẻ, refcnt      kernel/vm.c, kernel/kalloc.c
```

Ví dụ với mutex: A lấy khóa bằng một lệnh nguyên tử. B thấy khóa bận, đánh dấu
"có người chờ" rồi gọi `futex_wait` và ngủ. A mở khóa, thấy có người chờ nên gọi
`futex_wake`. B thức dậy và lấy khóa.

## 4. System call mới

| System call | Số | Ý nghĩa | Trả về |
|---|---|---|---|
| `int futex_wait(int *addr, int val)` | 23 | Nếu `*addr == val` thì ngủ đến khi được đánh thức | 0 khi được đánh thức; -1 nếu `*addr != val`, `addr` sai hoặc bị kill |
| `int futex_wake(int *addr, int n)` | 24 | Đánh thức tối đa `n` tiến trình đang chờ trên `addr` | Số tiến trình đã đánh thức; -1 nếu `n <= 0` hoặc `addr` sai |
| `void *shmalloc(int npages)` | 25 | Cấp 1–16 trang dùng chung; con sau `fork()` thấy cùng trang | Địa chỉ ảo; 0 nếu lỗi |
| `int freepages(void)` | 26 | Số trang vật lý còn trống | Số trang |
| `int yield(void)` | 27 | Nhường CPU cho tiến trình khác | 0 |
| `int freeinodes(void)` | 28 | Số inode còn trống trên đĩa gốc | Số inode |

`addr` phải căn lề 4 byte và nằm trong trang user đã ánh xạ.

## 5. Thiết kế trong kernel

### 5.1. Khóa định danh là địa chỉ vật lý

`futex_key()` tra bảng trang để đổi địa chỉ ảo thành địa chỉ vật lý. Hai tiến
trình dùng chung một trang có thể thấy nó ở địa chỉ ảo khác nhau, nhưng địa chỉ
vật lý chỉ có một, nên chúng chờ trên cùng một khóa.

### 5.2. Hàng đợi chờ

Không thêm cấu trúc dữ liệu mới: tiến trình chờ đặt `p->chan = key`.
`wakeup_n(chan, n)` duyệt bảng tiến trình và đánh thức tối đa `n` tiến trình có
cùng `chan`. Một spinlock `futex_lock` bảo vệ bước kiểm tra giá trị. Nhóm chọn
cách này thay cho bảng băm vì `NPROC = 64` nên quét cả bảng đủ nhanh, và dùng
lại được cơ chế `sleep_prepare()`/`sleep()` của xv6.

### 5.3. Chống mất tín hiệu đánh thức

`futex_wait` thực hiện đúng thứ tự:

1. Giữ `futex_lock`.
2. So sánh `*addr` với `val`; khác thì nhả khóa và trả về -1.
3. `sleep_prepare(key)` để ghi danh chờ.
4. Nhả `futex_lock`.
5. Đi ngủ.

Nếu `futex_wake` chen vào giữa bước 4 và 5 thì nó xóa `p->chan`, và tiến trình
không ngủ nữa. Tham số `val` xử lý trường hợp khóa đã được mở trước khi tiến
trình kịp vào kernel. Thứ tự khóa luôn là `futex_lock` rồi `p->lock`.

### 5.4. Kill khi đang chờ

`kkill()` chỉ đánh thức tiến trình đang ngủ, nên lệnh kill đến ngay trước khi
ngủ có thể bị mất. `sleep_killable()` kiểm tra `p->killed` trong lúc giữ
`p->lock` để đóng khe hở này, và xóa `p->chan` khi tiến trình bị kill để
`futex_wake` sau đó không đếm nhầm.

### 5.5. Trang nhớ chia sẻ

- `shmalloc()` cấp trang, xóa về 0 và ánh xạ với cờ `PTE_SH` (bit RSW 8, phần
  cứng bỏ qua).
- Khi `fork()`, `uvmcopy()` ánh xạ trang có `PTE_SH` vào **cùng trang vật lý**
  của con thay vì sao chép.
- Mỗi trang vật lý có một bộ đếm tham chiếu, khóa bằng `kref.lock`. `kalloc()`
  đặt 1, `fork()` tăng, `kfree()` giảm và chỉ trả trang về khi còn 0.
- `exit()`, `exec()`, `sbrk()` âm đều đi qua `kfree()` nên không phải sửa.

![Luồng xử lý trang chung khi fork() và exit()](docs/memory-design/so_do/3_luong_fork_exit.svg)

## 6. Thư viện đồng bộ tầng user

Khi dùng giữa nhiều tiến trình, đối tượng đồng bộ và dữ liệu được bảo vệ phải
nằm trong trang chung do `shmalloc()` cấp.

| Đối tượng | Cách làm |
|---|---|
| Spinlock | Atomic exchange lặp đến khi lấy được |
| Mutex | Ba trạng thái: 0 mở, 1 đã khóa, 2 đã khóa và có thể có người chờ. Chỉ vào kernel khi ở trạng thái 2 |
| Semaphore | Bộ đếm có dấu; người chờ lấy vé và được phục vụ theo thứ tự vé |
| Condition variable | Số thứ tự thông báo `seq`; `cond_wait` ghi lại `seq`, mở mutex, ngủ nếu `seq` chưa đổi |
| Barrier | Dùng lại được nhiều lượt nhờ số hiệu lượt (`generation`) |
| Bounded buffer | Hai semaphore (`empty`, `full`) và một mutex |
| Dining philosophers | Luôn lấy đũa có số nhỏ trước, nên không tạo vòng chờ (không deadlock) |
| Reader-writer lock | Nhiều reader hoặc một writer; writer đang chờ thì chặn reader mới để không bị đói |

![Sơ đồ trạng thái mutex](docs/design-proposal/images/mutex_state_machine.png)

## 7. Build và chạy

Hướng dẫn cho Ubuntu (CI của nhóm chạy trên Ubuntu 26.04). Trên Windows có thể
dùng Ubuntu trong WSL. Cần QEMU phiên bản 7.2 trở lên.

```sh
sudo apt-get update
sudo apt-get install -y git make gcc python3 bc gcc-riscv64-linux-gnu qemu-system-riscv
git clone https://github.com/kietph2110/OS-project.git
cd OS-project
make qemu
```

Khi dấu nhắc `$` hiện ra là xv6 đã chạy. Thoát QEMU: bấm `Ctrl-a`, thả ra rồi
bấm `x`. Số CPU mặc định là 3, đổi bằng `make qemu CPUS=1`.

## 8. Kiểm thử

### 8.1. Trong shell của xv6

| Lệnh | Nội dung |
|---|---|
| `projecttests` | Chạy 12 chương trình test của đề tài, in PASS/FAIL, kiểm tra rò rỉ trang và inode |
| `projecttests stress` | Chạy các test đồng thời, mỗi test 10 lần |
| `usertests` | Bộ test gốc của xv6 |
| `grind` | Test ngẫu nhiên gốc của xv6, chạy đến khi thoát QEMU |

`projecttests` thành công khi dòng cuối là `projecttests: ALL PASS`.

### 8.2. Nội dung từng test

| Chương trình | Kiểm tra |
|---|---|
| `futexstub` | Tham số sai; giá trị khác `val`; kill tiến trình đang chờ và đang vào `futex_wait`; cha con đánh thức nhau; `wake(1)` đánh thức từng tiến trình |
| `shmtest` | Tham số, chia sẻ giữa cha, con, cháu; rò rỉ trang sau `fork`, `exec`, `sbrk` |
| `usynctest`, `mutexcounter` | Khóa, mở khóa; nhiều tiến trình cùng tăng bộ đếm |
| `semaphoretest`, `condtest`, `barriertest` | Semaphore, condition variable, barrier |
| `bbuftest`, `philotest` | Bounded buffer không mất hay lặp dữ liệu; philosophers không deadlock |
| `usyncleak` | Không rò rỉ trang khi dùng các đối tượng đồng bộ |
| `futexstress` | 8 tiến trình wait/wake ngẫu nhiên, kill 3; không còn ai chờ, không mất trang |
| `rwlocktest` | Nhiều reader cùng đọc, writer độc quyền, writer không bị đói |

### 8.3. Tự động từ máy ngoài và CI

```sh
./test-xv6.py usertests
CPUS=1 ./test-xv6.py projecttests
CPUS=4 ./test-xv6.py projecttests
CPUS=4 ./test-xv6.py stress
CPUS=4 ./test-xv6.py bench
./test-xv6.py crash
```

GitHub Actions (`.github/workflows/test.yml`) chạy mỗi lần push: kiểm tra định
dạng, build, `usertests`, `projecttests`, `stress` và `bench` với 1 và 4 CPU,
`crash`; thêm một job build trên macOS.

## 9. Đo hiệu năng

### 9.1. `futexbench`

| Phép đo | Nội dung |
|---|---|
| Ping-pong | Hai tiến trình chuyền lượt qua futex, và qua condition variable |
| Tranh chấp khóa | 1, 2, 4 tiến trình cùng tăng một bộ đếm dưới mutex, spinlock, yield lock, semaphore |

Chạy `futexbench`, hoặc `futexbench <số vòng tăng> <số lượt ping-pong> <số lần lặp>`,
ví dụ `futexbench 1000 100 2`. Thời gian đọc từ bộ đếm `time` của RISC-V (10 MHz
trên QEMU) và in bằng micro giây; mỗi phép đo (kể cả ping-pong) in trung bình, độ lệch chuẩn,
min, max. Thời gian không tính `fork`.

### 9.2. Kết quả đã đo

Số liệu dưới đây đo bằng **phiên bản `futexbench` trước đó** (commit `2bfa83a`,
đơn vị tick ≈ 0,1 giây), lệnh `futexbench 500000 20000 5`, máy Intel Core
i9-12900H, QEMU. Bản hiện tại đo bằng micro giây nên không so trực tiếp được.

| Phép đo (tick, trung bình 5 lần) | 1 CPU | 2 CPU | 3 CPU | 4 CPU |
|---|---|---|---|---|
| Ping-pong futex, 20000 vòng (1 lần) | 20 | 15 | 12 | 16 |
| Ping-pong condition variable (1 lần) | 21 | 19 | 20 | 20 |
| Mutex, 4 tiến trình | 0,6 | 1,8 | 2,2 | 1,4 |
| Spinlock, 4 tiến trình | 1,0 | 1,2 | 1,4 | 2,4 |
| Yield lock, 4 tiến trình | 0,6 | 0,8 | 0,8 | 0,8 |
| Semaphore, 4 tiến trình | 130,0 | 813,4 | 1366,8 | 1109,0 |

Nhận xét:

- Mutex, spinlock và yield lock chưa phân biệt được, vì thời gian đo gần bằng
  độ phân giải 1 tick.
- Semaphore chậm hơn mutex hàng trăm lần khi tranh chấp. Giải thích từ mã nguồn:
  quyền được trao theo thứ tự vé nên mỗi vòng cần một lần ngủ và đánh thức, và
  `sem_post` đánh thức mọi người chờ trong khi chỉ một người được đi.

## 10. Hạn chế

- `wakeup_n` không đánh thức theo thứ tự đến trước (không FIFO).
- Một khóa `futex_lock` chung cho mọi futex; `wakeup_n` quét cả bảng tiến trình.
- Mutex chưa có kế thừa độ ưu tiên (priority inheritance).
- `shmalloc` tối đa 16 trang mỗi lần, không có `shmfree`.
- Không có copy-on-write: trang thường vẫn được sao chép khi `fork()`.

## 11. Các tệp thay đổi và tài liệu

| Tệp | Nội dung |
|---|---|
| `kernel/syscall.h`, `kernel/syscall.c`, `user/usys.pl`, `user/user.h` | Đăng ký 6 system call mới |
| `kernel/sysproc.c` | Thân các system call |
| `kernel/proc.c`, `kernel/defs.h` | `futex_lock`, `wakeup_n`, `sleep_killable` |
| `kernel/vm.c` | `futex_key`, `uvmcopy` với `PTE_SH` |
| `kernel/kalloc.c`, `kernel/riscv.h` | Đếm tham chiếu, `PTE_SH` |
| `kernel/fs.c` | `countfreeinodes` |
| `kernel/start.c` | Cho user đọc bộ đếm `time` (`rdtime`) |
| `user/usync.[ch]`, `user/urwlock.[ch]` | Thư viện đồng bộ |
| `user/*test.c`, `user/futexstub.c`, `user/futexstress.c`, `user/usyncleak.c` | Test |
| `user/futexbench.c` | Đo hiệu năng |
| `test-xv6.py`, `.github/workflows/test.yml`, `Makefile` | Chạy tự động và CI |

Tài liệu chi tiết:

- [Design Proposal](docs/design-proposal/README.md) (bản thiết kế ban đầu)
- [Thiết kế bộ nhớ chia sẻ](docs/memory-design/README.md)
- [Chia sẻ trang khi `fork()` và kiểm thử](docs/page-sharing/README.md)

Mã gốc xv6 của MIT và giấy phép xem ở tệp `README` và `LICENSE`.
