#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

#define WORKERS  4
#define ITEMS    1000
#define CAPACITY 8

struct shared {
  bbuf_t buffer;
  int storage[CAPACITY];
  mutex_t check;
  unsigned char seen[ITEMS];
  int received;
  int errors;
  int done;
};

static int children[WORKERS];
static int count;

static void
fail(const char *reason)
{
  fprintf(2, "bbuftest: FAIL %s\n", reason);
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
  bbuf_init(&s->buffer, s->storage, CAPACITY);
  mutex_init(&s->check);

  for (int id = 0; id < 2; id++) {
    if (spawn() == 0) {
      for (int i = 0; i < ITEMS / 2; i++)
        bbuf_put(&s->buffer, id * (ITEMS / 2) + i);
      __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
      exit(0);
    }
  }

  for (int id = 0; id < 2; id++) {
    if (spawn() == 0) {
      for (int i = 0; i < ITEMS / 2; i++) {
        int value = bbuf_get(&s->buffer);
        mutex_lock(&s->check);
        if (value < 0 || value >= ITEMS || s->seen[value])
          s->errors++;
        else
          s->seen[value] = 1;
        s->received++;
        mutex_unlock(&s->check);
      }
      __atomic_add_fetch(&s->done, 1, __ATOMIC_RELEASE);
      exit(0);
    }
  }

  finish(&s->done);
  if (s->received != ITEMS || s->errors != 0)
    fail("missing, duplicate or invalid item");
  for (int i = 0; i < ITEMS; i++) {
    if (!s->seen[i])
      fail("missing item");
  }
  if (s->buffer.head != s->buffer.tail || s->buffer.empty.value != CAPACITY ||
      s->buffer.full.value != 0)
    fail("buffer not empty");
  printf("bbuftest: PASS (1000 unique items, capacity 8)\n");
  exit(0);
}
