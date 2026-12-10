#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

// Simple benchmarks for the futex based locks. Times are measured
// with uptime(), so the unit is a timer tick (about 0.1 s).

// usage: futexbench [loops [rounds [runs]]]
// loops is the number of increments per process in the lock tests,
// rounds the number of ping-pong round trips and runs the number of
// times each lock test is repeated.

static int loops = 100000;
static int rounds = 20000;
static int runs = 5;

#define USE_MUTEX 0
#define USE_SPIN  1
#define USE_YIELD 2
#define USE_SEM   3

struct shared {
  int turn;
  mutex_t m;
  cond_t c;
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

  for (int i = 0; i < rounds; i++) {
    while (__atomic_load_n(&sh->turn, __ATOMIC_ACQUIRE) != me)
      futex_wait(&sh->turn, other);
    __atomic_store_n(&sh->turn, other, __ATOMIC_RELEASE);
    futex_wake(&sh->turn, 1);
  }

  if (pid == 0)
    exit(0);
  wait(0);
  t1 = uptime();

  // The child makes the last move, so the turn ends back at 0.
  if (sh->turn != 0) {
    printf("futexbench: pingpong ended with turn %d\n", sh->turn);
    exit(1);
  }
  printf("pingpong: %d round trips in %d ticks\n", rounds, t1 - t0);
}

// Same as pingpong(), but the turn is protected by a mutex and each
// side waits for it on a condition variable.
static void
condpingpong(void)
{
  int pid, t0, t1;

  mutex_init(&sh->m);
  cond_init(&sh->c);
  sh->turn = 0;
  t0 = uptime();

  pid = fork();
  if (pid < 0) {
    printf("futexbench: fork failed\n");
    exit(1);
  }

  int me = pid == 0 ? 1 : 0;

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
  t1 = uptime();

  if (sh->turn != 0) {
    printf("futexbench: cond pingpong ended with turn %d\n", sh->turn);
    exit(1);
  }
  printf("cond pingpong: %d round trips in %d ticks\n", rounds, t1 - t0);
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
      for (int j = 0; j < loops; j++) {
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

  if (sh->counter != nproc * loops) {
    printf("futexbench: counter is %d, expected %d\n", sh->counter,
           nproc * loops);
    exit(1);
  }
  return t1 - t0;
}

// Repeats one lock test and prints the average, shortest and longest
// time. The average is shown with one decimal.
static void
measure(char *name, int kind, int nproc)
{
  int total = 0, min = 0, max = 0;

  for (int i = 0; i < runs; i++) {
    int t = counter(kind, nproc);
    total += t;
    if (i == 0 || t < min)
      min = t;
    if (t > max)
      max = t;
  }

  // Runs shorter than one tick count as one tick each in the rate.
  long ops = (long)nproc * loops * runs;
  int avg = total * 10 / runs;
  printf("%s nproc=%d ticks=%d.%d min=%d max=%d ops/tick=%ld\n", name, nproc,
         avg / 10, avg % 10, min, max, ops / (total < runs ? runs : total));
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
  if (loops <= 0 || rounds <= 0 || runs <= 0) {
    printf("usage: futexbench [loops [rounds [runs]]]\n");
    exit(1);
  }

  sh = shmalloc(1);
  if (sh == 0) {
    printf("futexbench: shmalloc failed\n");
    exit(1);
  }

  pingpong();
  condpingpong();
  locks();
  printf("futexbench: OK\n");
  exit(0);
}
