#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

#define WORKERS 4
#define ITEMS   200

struct shared {
  mutex_t lock;
  cond_t gate;
  cond_t readable;
  cond_t writable;
  int ready;
  int permits;
  int done;
  int full;
  int slot;
};

static int children[WORKERS];
static int count;

static void
fail(const char *reason)
{
  for (int i = 0; i < count; i++)
    kill(children[i]);
  while (wait(0) > 0)
    ;
  fprintf(2, "condtest: FAIL %s\n", reason);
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
await_count(int *counter, int target, const char *reason)
{
  for (int ticks = 0; ticks < 100; ticks++) {
    if (__atomic_load_n(counter, __ATOMIC_ACQUIRE) == target)
      return;
    pause(1);
  }
  fail(reason);
}

static void
reap(void)
{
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

static void
test_wake(struct shared *s)
{
  for (int i = 0; i < WORKERS; i++) {
    if (spawn() == 0) {
      mutex_lock(&s->lock);
      __atomic_add_fetch(&s->ready, 1, __ATOMIC_RELEASE);
      while (s->permits == 0)
        cond_wait(&s->gate, &s->lock);
      s->permits--;
      mutex_unlock(&s->lock);
      __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
      exit(0);
    }
  }

  await_count(&s->ready, WORKERS, "workers did not become ready");
  mutex_lock(&s->lock);
  s->permits = 1;
  cond_signal(&s->gate);
  mutex_unlock(&s->lock);
  await_count(&s->done, 1, "signal did not release a worker");
  printf("condtest: PASS signal\n");

  mutex_lock(&s->lock);
  s->permits = WORKERS - 1;
  cond_broadcast(&s->gate);
  mutex_unlock(&s->lock);
  await_count(&s->done, WORKERS, "broadcast left workers waiting");
  reap();
  printf("condtest: PASS broadcast\n");
}

static void
test_slot(struct shared *s)
{
  s->done = 0;
  if (spawn() == 0) {
    for (int item = 1; item <= ITEMS; item++) {
      mutex_lock(&s->lock);
      while (s->full)
        cond_wait(&s->writable, &s->lock);
      s->slot = item;
      s->full = 1;
      cond_signal(&s->readable);
      mutex_unlock(&s->lock);
    }
    __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
    exit(0);
  }

  if (spawn() == 0) {
    int errors = 0;
    for (int expected = 1; expected <= ITEMS; expected++) {
      mutex_lock(&s->lock);
      while (!s->full)
        cond_wait(&s->readable, &s->lock);
      if (s->slot != expected)
        errors++;
      s->full = 0;
      cond_signal(&s->writable);
      mutex_unlock(&s->lock);
    }
    __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
    exit(errors != 0);
  }

  await_count(&s->done, 2, "producer/consumer did not finish");
  reap();
  if (s->full)
    fail("slot still full");
  printf("condtest: PASS producer/consumer\n");
}

int
main(void)
{
  struct shared *s = shmalloc(1);
  if (s == 0)
    fail("shmalloc");
  memset(s, 0, sizeof(*s));
  mutex_init(&s->lock);
  cond_init(&s->gate);
  cond_init(&s->readable);
  cond_init(&s->writable);
  test_wake(s);
  test_slot(s);
  printf("condtest: ALL PASS\n");
  exit(0);
}
