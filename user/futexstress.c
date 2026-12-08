#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

// Stress test for futex_wait/futex_wake. Workers sleep on and wake
// random words in a shared page while the parent kills some of them.

#define NWORKERS 8
#define NVICTIMS 3
#define NWORDS   4
#define ROUNDS   200

static int *w;
static uint seed;

// Returns a pseudo-random number from 0 to n - 1.
static int
rnd(int n)
{
  seed = seed * 1103515245 + 12345;
  return (seed >> 16) % n;
}

// Does n random operations, or never stops if n is 0.
static void
stress(int n)
{
  seed = getpid();
  for (int i = 0; n == 0 || i < n; i++) {
    int *p = &w[rnd(NWORDS)];

    if (rnd(2) == 0) {
      futex_wait(p, __atomic_load_n(p, __ATOMIC_ACQUIRE));
    } else {
      int max = 1 + rnd(3);

      __atomic_add_fetch(p, 1, __ATOMIC_RELEASE);
      int r = futex_wake(p, max);
      if (r < 0 || r > max) {
        printf("futexstress: futex_wake(%d) returned %d\n", max, r);
        exit(1);
      }
    }
  }
}

static void
worker(void)
{
  stress(ROUNDS);
  exit(0);
}

// Runs until the parent kills it, asleep in futex_wait or not.
static void
victim(void)
{
  stress(0);
}

// Wakes everybody once per tick, because all workers may end up
// asleep at the same time. Runs until the parent kills it.
static void
waker(void)
{
  for (;;) {
    for (int i = 0; i < NWORDS; i++)
      futex_wake(&w[i], NPROC);
    pause(1);
  }
}

// Runs fn in a child process and returns its pid.
static int
spawn(void (*fn)(void))
{
  int pid = fork();

  if (pid < 0) {
    printf("futexstress: fork failed\n");
    exit(1);
  }
  if (pid == 0)
    fn();
  return pid;
}

int
main(void)
{
  int victims[NVICTIMS];
  int wakerpid, status, before, after;
  int killed = 0, fails = 0;

  w = shmalloc(1);
  if (w == 0) {
    printf("futexstress: shmalloc failed\n");
    exit(1);
  }

  before = freepages();
  wakerpid = spawn(waker);
  for (int i = 0; i < NVICTIMS; i++)
    victims[i] = spawn(victim);
  for (int i = NVICTIMS; i < NWORKERS; i++)
    spawn(worker);

  seed = getpid();
  for (int i = 0; i < NVICTIMS; i++) {
    pause(1 + rnd(5));
    kill(victims[i]);
  }

  // The waker never exits by itself, so these are all workers.
  // A killed process has exit status -1.
  for (int i = 0; i < NWORKERS; i++) {
    wait(&status);
    if (status == -1)
      killed++;
    else if (status != 0)
      fails++;
  }
  kill(wakerpid);
  wait(0);
  after = freepages();

  if (fails) {
    printf("futexstress: %d workers failed\n", fails);
    exit(1);
  }
  if (killed != NVICTIMS) {
    printf("futexstress: %d workers killed, expected %d\n", killed, NVICTIMS);
    exit(1);
  }

  // Everybody is gone, so no waiter and no page may be left behind.
  for (int i = 0; i < NWORDS; i++) {
    int r = futex_wake(&w[i], NPROC);
    if (r != 0) {
      printf("futexstress: %d waiters left on word %d\n", r, i);
      exit(1);
    }
  }
  if (after != before) {
    printf("futexstress: %d free pages, expected %d\n", after, before);
    exit(1);
  }
  printf("futexstress: OK\n");
  exit(0);
}
