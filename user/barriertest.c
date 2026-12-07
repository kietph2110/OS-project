#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

#define WORKERS 4
#define ROUNDS  100

struct shared {
  barrier_t barrier;
  int arrived[ROUNDS];
  int errors;
  int done;
};

static int children[WORKERS];
static int count;

static void
fail(const char *reason)
{
  fprintf(2, "barriertest: FAIL %s\n", reason);
  for (int i = 0; i < count; i++)
    kill(children[i]);
  while (wait(0) > 0)
    ;
  exit(1);
}

static int
spawn(void)
{
  int pid = fork();
  if (pid < 0)
    fail("fork");
  if (pid > 0)
    children[count++] = pid;
  return pid;
}

static void
finish(int *done)
{
  // The parent detects a worker that never reaches completion.
  for (int ticks = 0; ticks < 200; ticks++) {
    if (__atomic_load_n(done, __ATOMIC_ACQUIRE) == WORKERS)
      break;
    pause(1);
  }
  if (__atomic_load_n(done, __ATOMIC_ACQUIRE) != WORKERS)
    fail("worker timeout");

  while (count > 0) {
    int status;
    int pid = wait(&status);
    if (pid < 0)
      fail("wait");
    for (int i = 0; i < count; i++) {
      if (children[i] == pid) {
        children[i] = children[--count];
        break;
      }
    }
    if (status != 0)
      fail("worker exit status");
  }
}

int
main(void)
{
  struct shared *s = shmalloc(1);
  if (s == 0)
    fail("shmalloc");
  memset(s, 0, sizeof(*s));
  barrier_init(&s->barrier, WORKERS);

  for (int id = 0; id < WORKERS; id++) {
    if (spawn() == 0) {
      for (int round = 0; round < ROUNDS; round++) {
        if (round % 10 == 0 && id == (round / 10) % WORKERS)
          pause(1);
        __atomic_add_fetch(&s->arrived[round], 1, __ATOMIC_RELEASE);
        barrier_wait(&s->barrier);
        if (__atomic_load_n(&s->arrived[round], __ATOMIC_ACQUIRE) != WORKERS)
          __atomic_add_fetch(&s->errors, 1, __ATOMIC_RELAXED);
      }
      __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
      exit(0);
    }
  }

  finish(&s->done);
  if (s->errors != 0 || s->barrier.generation != ROUNDS ||
      s->barrier.arrived != 0)
    fail("phase violation");
  for (int round = 0; round < ROUNDS; round++) {
    if (s->arrived[round] != WORKERS)
      fail("arrival count");
  }
  printf("barriertest: PASS (4 workers, 100 rounds)\n");
  exit(0);
}
