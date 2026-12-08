#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

// Stress test for futex_wait/futex_wake. Workers sleep on and wake
// random words in a shared page.

#define NWORKERS 8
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

static void
worker(void)
{
  seed = getpid();
  for (int i = 0; i < ROUNDS; i++) {
    int *p = &w[rnd(NWORDS)];

    if (rnd(2) == 0) {
      futex_wait(p, __atomic_load_n(p, __ATOMIC_ACQUIRE));
    } else {
      int n = 1 + rnd(3);

      __atomic_add_fetch(p, 1, __ATOMIC_RELEASE);
      int r = futex_wake(p, n);
      if (r < 0 || r > n) {
        printf("futexstress: futex_wake(%d) returned %d\n", n, r);
        exit(1);
      }
    }
  }
  exit(0);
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
  int wakerpid, status;
  int fails = 0;

  w = shmalloc(1);
  if (w == 0) {
    printf("futexstress: shmalloc failed\n");
    exit(1);
  }

  wakerpid = spawn(waker);
  for (int i = 0; i < NWORKERS; i++)
    spawn(worker);

  // The waker never exits by itself, so these are all workers.
  for (int i = 0; i < NWORKERS; i++) {
    wait(&status);
    if (status != 0)
      fails++;
  }
  kill(wakerpid);
  wait(0);

  if (fails) {
    printf("futexstress: %d workers failed\n", fails);
    exit(1);
  }
  printf("futexstress: OK\n");
  exit(0);
}
