#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

// Simple benchmarks for the futex based locks. Times are measured
// with uptime(), so the unit is a timer tick (about 0.1 s).

#define ROUNDS 1000

struct shared {
  int turn;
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

int
main(void)
{
  sh = shmalloc(1);
  if (sh == 0) {
    printf("futexbench: shmalloc failed\n");
    exit(1);
  }

  pingpong();
  exit(0);
}
