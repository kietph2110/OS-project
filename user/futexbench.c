#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

// Simple benchmarks for the futex based locks. Times are measured
// with uptime(), so the unit is a timer tick (about 0.1 s).

#define ROUNDS 1000
#define LOOPS  5000

#define USE_MUTEX 0
#define USE_SPIN  1
#define USE_SEM   2

struct shared {
  int turn;
  mutex_t m;
  uspinlock_t spin;
  sem_t sem;
  int counter;
};

static struct shared *sh;

// Two processes pass a turn back and forth. Each side sleeps in
// futex_wait until the other one hands the turn over.
static void
pingpong(void)
{
  int pid, t0, t1;

  sh->turn = 0;
  t0 = uptime();

  pid = fork();
  if (pid < 0) {
    printf("futexbench: fork failed\n");
    exit(1);
  }

  int me = pid == 0 ? 1 : 0;
  int other = 1 - me;

  for (int i = 0; i < ROUNDS; i++) {
    while (__atomic_load_n(&sh->turn, __ATOMIC_ACQUIRE) != me)
      futex_wait(&sh->turn, other);
    __atomic_store_n(&sh->turn, other, __ATOMIC_RELEASE);
    futex_wake(&sh->turn, 1);
  }

  if (pid == 0)
    exit(0);
  wait(0);
  t1 = uptime();

  printf("pingpong: %d round trips in %d ticks\n", ROUNDS, t1 - t0);
}

static void
lock(int kind)
{
  if (kind == USE_MUTEX)
    mutex_lock(&sh->m);
  else if (kind == USE_SPIN)
    uspin_lock(&sh->spin);
  else
    sem_wait(&sh->sem);
}

static void
unlock(int kind)
{
  if (kind == USE_MUTEX)
    mutex_unlock(&sh->m);
  else if (kind == USE_SPIN)
    uspin_unlock(&sh->spin);
  else
    sem_post(&sh->sem);
}

// nproc processes each add LOOPS to a shared counter under the lock.
// Returns the number of ticks it took.
static int
counter(int kind, int nproc)
{
  int t0, t1;

  mutex_init(&sh->m);
  uspin_init(&sh->spin);
  sem_init(&sh->sem, 1);
  sh->counter = 0;

  t0 = uptime();
  for (int i = 0; i < nproc; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("futexbench: fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      for (int j = 0; j < LOOPS; j++) {
        lock(kind);
        sh->counter++;
        unlock(kind);
      }
      exit(0);
    }
  }
  for (int i = 0; i < nproc; i++)
    wait(0);
  t1 = uptime();

  return t1 - t0;
}

static void
locks(void)
{
  int n[] = {1, 2, 4};

  printf("nproc  mutex  spinlock  sem  (ticks for %d ops each)\n", LOOPS);
  for (int i = 0; i < 3; i++) {
    int tm = counter(USE_MUTEX, n[i]);
    int ts = counter(USE_SPIN, n[i]);
    int tsem = counter(USE_SEM, n[i]);
    printf("%d      %d      %d         %d\n", n[i], tm, ts, tsem);
  }
}

int
main(void)
{
  sh = shmalloc(1);
  if (sh == 0) {
    printf("futexbench: shmalloc failed\n");
    exit(1);
  }

  pingpong();
  locks();
  exit(0);
}
