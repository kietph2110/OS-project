#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

#define WORKERS 5
#define MEALS   100

struct shared {
  mutex_t chopsticks[WORKERS];
  mutex_t check;
  int eating[WORKERS];
  int meals[WORKERS];
  int errors;
  int done;
};

static int children[WORKERS];
static int count;

static void
fail(const char *reason)
{
  fprintf(2, "philotest: FAIL %s\n", reason);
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
  mutex_init(&s->check);
  for (int id = 0; id < WORKERS; id++)
    mutex_init(&s->chopsticks[id]);

  for (int id = 0; id < WORKERS; id++) {
    if (spawn() == 0) {
      int left = (id + WORKERS - 1) % WORKERS;
      int right = (id + 1) % WORKERS;
      for (int meal = 0; meal < MEALS; meal++) {
        philo_take(s->chopsticks, id, WORKERS);
        mutex_lock(&s->check);
        if (s->eating[left] || s->eating[right])
          s->errors++;
        s->eating[id] = 1;
        mutex_unlock(&s->check);

        // Occasionally hold both chopsticks across a scheduling interval.
        if (meal % 10 == 0)
          pause(1);

        mutex_lock(&s->check);
        s->eating[id] = 0;
        s->meals[id]++;
        mutex_unlock(&s->check);
        philo_put(s->chopsticks, id, WORKERS);
      }
      __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
      exit(0);
    }
  }

  finish(&s->done);
  if (s->errors != 0)
    fail("adjacent philosophers ate together");
  for (int id = 0; id < WORKERS; id++) {
    if (s->meals[id] != MEALS || s->eating[id] != 0)
      fail("meal count");
    printf("philotest: philosopher %d ate %d times\n", id, s->meals[id]);
  }
  printf("philotest: PASS (5 philosophers, 100 meals each)\n");
  exit(0);
}
