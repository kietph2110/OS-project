#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"
#include "user/usync.h"

// Simple benchmarks for the futex based locks. Times are read from the
// RISC-V time counter (rdtime), which runs at 10 MHz on QEMU's virt
// machine, and printed in microseconds. A timer tick is 0.1 s, which
// is too coarse for the faster locks.

// usage: futexbench [loops [rounds [runs]]]
// loops is the number of increments per process in the lock tests,
// rounds the number of ping-pong round trips and runs the number of
// times each test is repeated.

static int loops = 100000;
static int rounds = 20000;
static int runs = 5;

#define USE_MUTEX 0
#define USE_SPIN  1
#define USE_YIELD 2
#define USE_SEM   3

struct shared {
  int turn;
  int go; // start gate for the lock tests
  mutex_t m;
  cond_t c;
  uspinlock_t spin;
  sem_t sem;
  int counter;
};

static struct shared *sh;

// Current time in microseconds.
static uint64
now_us(void)
{
  uint64 t;
  asm volatile("rdtime %0" : "=r"(t));
  return t / 10;
}

// Integer square root, for the standard deviation.
static uint64
isqrt(uint64 x)
{
  uint64 r = 0, bit = 1UL << 62;

  while (bit > x)
    bit >>= 2;
  while (bit) {
    if (x >= r + bit) {
      x -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return r;
}

// Two processes pass a turn back and forth. Each side sleeps in
// futex_wait until the other one hands the turn over.
static uint64
pingpong(void)
{
  int pid;
  uint64 t0, t1;

  sh->turn = 0;

  pid = fork();
  if (pid < 0) {
    printf("futexbench: fork failed\n");
    exit(1);
  }

  int me = pid == 0 ? 1 : 0;
  int other = 1 - me;

  // The parent moves first, so the time starts after fork() here.
  t0 = now_us();

  for (int i = 0; i < rounds; i++) {
    while (__atomic_load_n(&sh->turn, __ATOMIC_ACQUIRE) != me)
      futex_wait(&sh->turn, other);
    __atomic_store_n(&sh->turn, other, __ATOMIC_RELEASE);
    futex_wake(&sh->turn, 1);
  }

  if (pid == 0)
    exit(0);
  wait(0);
  t1 = now_us();

  // The child makes the last move, so the turn ends back at 0.
  if (sh->turn != 0) {
    printf("futexbench: pingpong ended with turn %d\n", sh->turn);
    exit(1);
  }
  return t1 - t0;
}

// Same as pingpong(), but the turn is protected by a mutex and each
// side waits for it on a condition variable.
static uint64
condpingpong(void)
{
  int pid;
  uint64 t0, t1;

  mutex_init(&sh->m);
  cond_init(&sh->c);
  sh->turn = 0;

  pid = fork();
  if (pid < 0) {
    printf("futexbench: fork failed\n");
    exit(1);
  }

  int me = pid == 0 ? 1 : 0;

  t0 = now_us();
  for (int i = 0; i < rounds; i++) {
    mutex_lock(&sh->m);
    while (sh->turn != me)
      cond_wait(&sh->c, &sh->m);
    sh->turn = 1 - me;
    cond_signal(&sh->c);
    mutex_unlock(&sh->m);
  }

  if (pid == 0)
    exit(0);
  wait(0);
  t1 = now_us();

  if (sh->turn != 0) {
    printf("futexbench: cond pingpong ended with turn %d\n", sh->turn);
    exit(1);
  }
  return t1 - t0;
}

// Like uspin_lock(), but gives up the CPU while the lock is taken.
static void
yield_lock(uspinlock_t *lk)
{
  while (__atomic_exchange_n(&lk->locked, 1, __ATOMIC_ACQUIRE) != 0)
    yield();
}

static void
lock(int kind)
{
  if (kind == USE_MUTEX)
    mutex_lock(&sh->m);
  else if (kind == USE_SPIN)
    uspin_lock(&sh->spin);
  else if (kind == USE_YIELD)
    yield_lock(&sh->spin);
  else
    sem_wait(&sh->sem);
}

static void
unlock(int kind)
{
  if (kind == USE_MUTEX)
    mutex_unlock(&sh->m);
  else if (kind == USE_SPIN || kind == USE_YIELD)
    uspin_unlock(&sh->spin);
  else
    sem_post(&sh->sem);
}

// nproc processes each add loops to a shared counter under the lock.
// The processes are forked first and wait at a start gate, so the time
// does not include fork(). Returns the time in microseconds.
static uint64
counter(int kind, int nproc)
{
  uint64 t0, t1;

  mutex_init(&sh->m);
  uspin_init(&sh->spin);
  sem_init(&sh->sem, 1);
  sh->counter = 0;
  __atomic_store_n(&sh->go, 0, __ATOMIC_SEQ_CST);

  for (int i = 0; i < nproc; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("futexbench: fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      while (__atomic_load_n(&sh->go, __ATOMIC_ACQUIRE) == 0)
        futex_wait(&sh->go, 0);
      for (int j = 0; j < loops; j++) {
        lock(kind);
        sh->counter++;
        unlock(kind);
      }
      exit(0);
    }
  }

  t0 = now_us();
  __atomic_store_n(&sh->go, 1, __ATOMIC_RELEASE);
  futex_wake(&sh->go, NPROC);
  for (int i = 0; i < nproc; i++)
    wait(0);
  t1 = now_us();

  if (sh->counter != nproc * loops) {
    printf("futexbench: counter is %d, expected %d\n", sh->counter,
           nproc * loops);
    exit(1);
  }
  return t1 - t0;
}

#define MAXRUNS 100

struct stats {
  uint64 mean, sd, min, max;
};

// Mean, sample standard deviation, shortest and longest of the first
// runs entries of t.
static struct stats
summarize(uint64 *t)
{
  struct stats s = {0, 0, t[0], t[0]};
  uint64 total = 0, var = 0;

  for (int i = 0; i < runs; i++) {
    total += t[i];
    if (t[i] < s.min)
      s.min = t[i];
    if (t[i] > s.max)
      s.max = t[i];
  }
  s.mean = total / runs;
  for (int i = 0; i < runs; i++) {
    uint64 d = t[i] > s.mean ? t[i] - s.mean : s.mean - t[i];
    var += d * d;
  }
  // Sample standard deviation (n - 1); 0 when there is a single run.
  s.sd = runs > 1 ? isqrt(var / (runs - 1)) : 0;
  return s;
}

// Repeats one ping-pong test and prints its statistics in microseconds,
// and the mean time of one round trip.
static void
measure_pingpong(char *name, uint64 (*test)(void))
{
  uint64 t[MAXRUNS];

  for (int i = 0; i < runs; i++)
    t[i] = test();
  struct stats s = summarize(t);

  printf("%s rounds=%d mean=%d us sd=%d us min=%d max=%d (%d us each)\n", name,
         rounds, (int)s.mean, (int)s.sd, (int)s.min, (int)s.max,
         (int)(s.mean / rounds));
}

// Repeats one lock test and prints its statistics in microseconds, and
// the number of lock/unlock pairs per millisecond (from the mean).
static void
measure(char *name, int kind, int nproc)
{
  uint64 t[MAXRUNS];

  for (int i = 0; i < runs; i++)
    t[i] = counter(kind, nproc);
  struct stats s = summarize(t);

  uint64 ops = (uint64)nproc * loops;
  printf("%s nproc=%d mean=%d us sd=%d us min=%d max=%d ops/ms=%d\n", name,
         nproc, (int)s.mean, (int)s.sd, (int)s.min, (int)s.max,
         (int)(ops * 1000 / (s.mean ? s.mean : 1)));
}

static void
locks(void)
{
  int n[] = {1, 2, 4};
  char *name[] = {"mutex", "spinlock", "yieldlock", "sem"};

  printf("%d increments per process, %d runs\n", loops, runs);
  for (int i = 0; i < 3; i++) {
    for (int kind = USE_MUTEX; kind <= USE_SEM; kind++)
      measure(name[kind], kind, n[i]);
  }
}

int
main(int argc, char *argv[])
{
  if (argc > 1)
    loops = atoi(argv[1]);
  if (argc > 2)
    rounds = atoi(argv[2]);
  if (argc > 3)
    runs = atoi(argv[3]);
  if (loops <= 0 || rounds <= 0 || runs <= 0 || runs > MAXRUNS) {
    printf("usage: futexbench [loops [rounds [runs]]], runs <= %d\n", MAXRUNS);
    exit(1);
  }

  sh = shmalloc(1);
  if (sh == 0) {
    printf("futexbench: shmalloc failed\n");
    exit(1);
  }

  printf("ping-pong, %d runs\n", runs);
  measure_pingpong("pingpong", pingpong);
  measure_pingpong("cond pingpong", condpingpong);
  locks();
  printf("futexbench: OK\n");
  exit(0);
}
