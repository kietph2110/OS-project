# Chia sẻ trang khi fork() và kiểm thử

Người thực hiện: Đặng Trung Kiên – 20233473

Tài liệu này mô tả phần chia sẻ trang nhớ giữa các tiến trình (để futex và
thư viện đồng bộ trong `user/usync.c` dùng được giữa nhiều tiến trình) và
cách nhóm kiểm thử phần này. Thiết kế ban đầu ở
[`docs/memory-design`](../memory-design/README.md).

## 1. Vấn đề

xv6 không có luồng, các tiến trình chỉ chia sẻ dữ liệu qua `fork()`. Nhưng
`fork()` gốc sao chép toàn bộ bộ nhớ, nên sau `fork()` cha và con có hai bản
riêng của mọi biến: một `mutex_t` đặt trong biến toàn cục không còn là cùng
một khóa. Cần một vùng nhớ mà sau `fork()` cha và con vẫn trỏ vào **cùng
trang vật lý**, và trang đó chỉ được giải phóng khi tiến trình cuối cùng dùng
nó không còn ánh xạ.

## 2. Thiết kế và cài đặt

| Thành phần | File | Nội dung |
|---|---|---|
| Bit `PTE_SH` | `kernel/riscv.h` | `PTE_SH = 1L << 8`, bit RSW mà phần cứng bỏ qua; đánh dấu trang dùng chung. |
| Bộ đếm tham chiếu | `kernel/kalloc.c` | `kref.refcnt[]` một phần tử cho mỗi trang vật lý trong `[KERNBASE, PHYSTOP)`, khóa riêng `kref.lock`. |
| `kalloc()` / `kfree()` | `kernel/kalloc.c` | `kalloc()` đặt refcnt = 1; `kfree()` giảm refcnt và chỉ trả trang về freelist khi về 0. `kref_inc()` thêm một tham chiếu. |
| `shmalloc(n)` | `kernel/sysproc.c` (syscall 25) | Cấp `n` trang (1–16) đã xóa về 0 ngay trên `p->sz`, ánh xạ `PTE_R|PTE_W|PTE_U|PTE_SH`, trả về địa chỉ ảo hoặc 0 khi lỗi. |
| `uvmcopy()` | `kernel/vm.c` | Khi `fork()`: trang có `PTE_SH` được ánh xạ cùng địa chỉ vật lý sang con và gọi `kref_inc()`; trang thường vẫn sao chép như cũ. |
| `freepages()` | `kernel/sysproc.c` (syscall 26) | Trả về số trang trên freelist (`kfreecount()`), dùng để phát hiện rò rỉ trang. |

Vòng đời một trang dùng chung:

1. `shmalloc()` → `kalloc()`: refcnt = 1.
2. Mỗi `fork()` → `uvmcopy()` → `kref_inc()`: refcnt + 1.
3. Mỗi lần một tiến trình bỏ ánh xạ (thoát, `exec()`, `sbrk()` thu nhỏ) →
   `uvmunmap(..., do_free=1)` → `kfree()`: refcnt − 1.
4. refcnt về 0 → trang về freelist.

Vì mọi đường giải phóng đều đi qua `kfree()`, không cần sửa `exit()`,
`exec()` hay `sbrk()`. Các lỗi dùng sai bị bắt ngay bằng `panic`:
`kfree: double free` (refcnt đã bằng 0), `kalloc: refcnt` (trang trên
freelist mà refcnt khác 0), `kref_inc: free page`.

Sơ đồ: [bố cục trang](../memory-design/so_do/1_bo_cuc_trang_nho.svg),
[bảng refcnt](../memory-design/so_do/2_bang_refcount.svg),
[luồng fork/exit](../memory-design/so_do/3_luong_fork_exit.svg).

## 3. Kiểm thử

### 3.1. `user/shmtest.c` – chức năng và rò rỉ trang (16 ca)

| Nhóm | Ca kiểm thử |
|---|---|
| Tham số | `shmalloc(0)`, `shmalloc(-1)`, `shmalloc(17)` trả về 0 |
| Cấp phát | trả về địa chỉ khác 0, thẳng hàng trang, trang đã xóa về 0 |
| Chia sẻ | con ghi cha thấy; biến thường vẫn bị sao chép; 4 trang cùng chia sẻ; cháu ghi cha thấy; trang còn sống khi cha thoát trước |
| Với futex | `futex_wake` đánh thức tiến trình khác qua trang chung; 50 vòng fork/exit |
| Rò rỉ trang | `freepages()` không đổi sau 20 vòng fork/exit, sau `exec()`, sau `sbrk()` thu nhỏ đè lên trang chung |

### 3.2. `user/usyncleak.c` – rò rỉ trang với các đối tượng đồng bộ

Mỗi ca chạy 20 vòng; mỗi vòng một tiến trình điều phối mới gọi
`shmalloc(1)`, đặt đối tượng đồng bộ vào trang chung, `fork()` các tiến
trình dùng chung rồi đợi tất cả thoát. Kiểm tra kết quả đúng và
`freepages()` trước = sau (vòng 0 để khởi động).

| Ca | Cách kiểm tra đúng |
|---|---|
| mutex | 3 tiến trình × 200 lần tăng bộ đếm |
| semaphore | `sem_init(1)`, 3 tiến trình × 200 lần |
| cond broadcast | 3 tiến trình `cond_wait` đến khi `ready = 1`, đủ 3 tiến trình tỉnh dậy |
| cond signal | producer/consumer một ô, 200 giá trị, kiểm tra tổng |
| barrier | 4 tiến trình qua `barrier_wait()` 50 lần, không ai bị tụt pha |
| bounded buffer | 2 producer, 2 consumer, 400 giá trị qua bộ đệm 8 ô (cả mảng lưu trữ trong trang chung) |
| philosophers | 5 tiến trình × 50 bữa, hai người cạnh nhau không ăn cùng lúc |

### 3.3. Kiểm thử hồi quy

- `usertests` (bản đầy đủ của xv6) và `grind` với `CPUS=4`: kiểm tra việc
  sửa `kalloc.c`, `vm.c` không làm hỏng chức năng sẵn có.
- `projecttests` chạy tất cả test của nhóm (gồm `shmtest` và `usyncleak`)
  trong GitHub Actions với `CPUS=1` và `CPUS=4`.
- Bước `crash` (`./test-xv6.py crash`): kiểm tra phục hồi log của hệ thống
  file. Bước này từng đỏ ngẫu nhiên vì hai lý do:
  - `test-xv6.py` tắt QEMU ở mốc thời gian cố định tính từ lúc khởi động;
  - `fs.img` chỉ còn khoảng 400 block trống (các chương trình chiếm 1558
    block), trong khi `logstress` cần khoảng 1600 block, nên `logstress` hết
    đĩa và dừng trước khi QEMU bị tắt, không còn gì để phục hồi.

  Cách sửa (PR #21): chờ dòng `init: starting sh` rồi mới chạy `logstress`,
  tắt QEMU sau 0,5–1,5 s ngẫu nhiên, và tăng `FSSIZE` từ 2000 lên 4000 block.

## 4. Kết quả

| Kiểm thử | Kết quả |
|---|---|
| `shmtest` | 16/16 PASS |
| `usyncleak` | 7 ca × 2 điều kiện = 14/14 PASS, số trang trống không đổi |
| `usertests`, `CPUS=4` | ALL TESTS PASSED |
| `grind`, `CPUS=4` | chạy liên tục không `panic` |
| GitHub Actions trên `main` | build, usertests, projecttests `CPUS=1`/`CPUS=4`, bench, crash PASS |

## 5. Hạn chế

- `shmalloc()` chỉ cấp tối đa 16 trang mỗi lần và không có hàm giải phóng
  riêng (`shmfree`); trang chung chỉ được trả khi tiến trình thoát, `exec()`
  hoặc thu nhỏ bằng `sbrk()`.
- Vùng chung nằm ngay trên `p->sz`, nên `sbrk()` âm có thể bỏ ánh xạ cả
  vùng chung (an toàn vì refcnt, nhưng con trỏ cũ sẽ không dùng được nữa).
- Mọi trang dùng chung một khóa `kref.lock`; với nhiều CPU cùng `fork()`
  liên tục khóa này có thể thành điểm tranh chấp.
- Không có copy-on-write: trang thường vẫn được sao chép toàn bộ khi `fork()`.
