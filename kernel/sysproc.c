#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0; // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if (t == SBRK_EAGER || n < 0) {
    if (growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if (addr + n < addr)
      return -1;
    if (addr + n > TRAPFRAME)
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if (n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while (ticks - ticks0 < n) {
    if (killed(myproc())) {
      release(&tickslock);
      return -1;
    }
    sleep_prepare(&ticks);
    release(&tickslock);
    sleep();
    acquire(&tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

// Give up the CPU so that another runnable process can run.
uint64
sys_yield(void)
{
  yield();
  return 0;
}

// Sleeps on addr if the futex word still equals val, else returns -1.
uint64
sys_futex_wait(void)
{
  uint64 addr, key;
  int val;

  argaddr(0, &addr);
  argint(1, &val);
  key = futex_key(myproc()->pagetable, addr);
  if (key == 0)
    return -1;

  acquire(&futex_lock);
  if (*(int *)key != val) {
    release(&futex_lock);
    return -1;
  }
  // Register on the channel before dropping futex_lock so a wake that
  // arrives in between still finds this process.
  sleep_prepare((void *)key);
  release(&futex_lock);
  sleep();

  // kkill() wakes a sleeper without clearing its channel; clear it here
  // so a later futex_wake does not count this process as a waiter.
  if (killed(myproc())) {
    acquire(&myproc()->lock);
    myproc()->chan = 0;
    release(&myproc()->lock);
    return -1;
  }
  return 0;
}

// Wakes at most n waiters on addr and returns how many.
uint64
sys_futex_wake(void)
{
  uint64 addr, key;
  int n, woken;

  argaddr(0, &addr);
  argint(1, &n);
  if (n <= 0)
    return -1;
  key = futex_key(myproc()->pagetable, addr);
  if (key == 0)
    return -1;

  acquire(&futex_lock);
  woken = wakeup_n((void *)key, n);
  release(&futex_lock);
  return woken;
}

#define SHM_MAXPAGES 16

// Allocate npages zeroed pages above the process image and map them
// with PTE_SH, so that fork() shares them instead of copying.
// Returns the virtual address, or 0 on error.
uint64
sys_shmalloc(void)
{
  struct proc *p = myproc();
  uint64 va, a;
  char *mem;
  int n;

  argint(0, &n);
  if (n <= 0 || n > SHM_MAXPAGES)
    return 0;
  va = PGROUNDUP(p->sz);
  if (va + (uint64)n * PGSIZE > TRAPFRAME)
    return 0;

  for (a = va; a < va + (uint64)n * PGSIZE; a += PGSIZE) {
    if ((mem = kalloc()) == 0)
      goto bad;
    memset(mem, 0, PGSIZE);
    if (mappages(p->pagetable, a, PGSIZE, (uint64)mem,
                 PTE_R | PTE_W | PTE_U | PTE_SH) != 0) {
      kfree(mem);
      goto bad;
    }
  }
  p->sz = va + (uint64)n * PGSIZE;
  return va;

bad:
  uvmunmap(p->pagetable, va, (a - va) / PGSIZE, 1);
  return 0;
}

// Return the number of free inodes on the root disk.
uint64
sys_freeinodes(void)
{
  return countfreeinodes(ROOTDEV);
}

// Return the number of free physical pages.
uint64
sys_freepages(void)
{
  return kfreecount();
}
