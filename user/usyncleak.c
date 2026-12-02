#include "kernel/types.h"
#include "user/user.h"
#include "user/usync.h"

// Page leak tests for synchronization objects kept in shmalloc pages.
// Every round a coordinator process allocates a shared page, puts the
// objects there, forks workers that use them and waits for all of them.
// After 20 rounds the number of free pages must be the same as before.

#define ROUNDS  20
#define WORKERS 3
#define LOOPS   200

int fails;

void
expect(char *name, int got, int want)
{
  if (got == want) {
    printf("%s: PASS\n", name);
  } else {
    printf("%s: FAIL (got %d, want %d)\n", name, got, want);
    fails++;
  }
}

// Runs body() in a fresh coordinator process ROUNDS times and checks
// both its exit status and the number of free pages.
void
leak_test(char *name, int (*body)(void))
{
  char buf[64];
  int before = 0, after, status, bad = 0;

  for (int round = 0; round <= ROUNDS; round++) {
    if (round == 1)
      before = freepages();
    if (fork() == 0)
      exit(body());
    wait(&status);
    if (status != 0)
      bad++;
  }
  after = freepages();

  strcpy(buf, name);
  strcpy(buf + strlen(buf), " correct");
  expect(buf, bad, 0);
  strcpy(buf, name);
  strcpy(buf + strlen(buf), " no page leak");
  expect(buf, after - before, 0);
}

struct mutex_data {
  mutex_t m;
  int count;
};

int
mutex_body(void)
{
  struct mutex_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  mutex_init(&d->m);
  for (int i = 0; i < WORKERS; i++) {
    if (fork() == 0) {
      for (int j = 0; j < LOOPS; j++) {
        mutex_lock(&d->m);
        d->count++;
        mutex_unlock(&d->m);
      }
      exit(0);
    }
  }
  for (int i = 0; i < WORKERS; i++)
    wait(0);
  return d->count != WORKERS * LOOPS;
}

struct sem_data {
  sem_t s;
  int count;
};

int
sem_body(void)
{
  struct sem_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  sem_init(&d->s, 1);
  for (int i = 0; i < WORKERS; i++) {
    if (fork() == 0) {
      for (int j = 0; j < LOOPS; j++) {
        sem_wait(&d->s);
        d->count++;
        sem_post(&d->s);
      }
      exit(0);
    }
  }
  for (int i = 0; i < WORKERS; i++)
    wait(0);
  return d->count != WORKERS * LOOPS;
}

// Waiters sleep on a condition variable until the coordinator sets
// ready and wakes all of them with cond_broadcast().
struct bcast_data {
  mutex_t m;
  cond_t c;
  int ready;
  int woke;
};

int
cond_bcast_body(void)
{
  struct bcast_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  mutex_init(&d->m);
  cond_init(&d->c);
  for (int i = 0; i < WORKERS; i++) {
    if (fork() == 0) {
      mutex_lock(&d->m);
      while (!d->ready)
        cond_wait(&d->c, &d->m);
      d->woke++;
      mutex_unlock(&d->m);
      exit(0);
    }
  }
  pause(1);
  mutex_lock(&d->m);
  d->ready = 1;
  cond_broadcast(&d->c);
  mutex_unlock(&d->m);
  for (int i = 0; i < WORKERS; i++)
    wait(0);
  return d->woke != WORKERS;
}

// One producer and one consumer pass LOOPS values through a single slot
// and wake each other with cond_signal().
struct slot_data {
  mutex_t m;
  cond_t c;
  int full;
  int value;
  int sum;
};

int
cond_signal_body(void)
{
  struct slot_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  mutex_init(&d->m);
  cond_init(&d->c);
  if (fork() == 0) {
    for (int i = 0; i < LOOPS; i++) {
      mutex_lock(&d->m);
      while (!d->full)
        cond_wait(&d->c, &d->m);
      d->sum += d->value;
      d->full = 0;
      cond_signal(&d->c);
      mutex_unlock(&d->m);
    }
    exit(0);
  }
  for (int i = 1; i <= LOOPS; i++) {
    mutex_lock(&d->m);
    while (d->full)
      cond_wait(&d->c, &d->m);
    d->value = i;
    d->full = 1;
    cond_signal(&d->c);
    mutex_unlock(&d->m);
  }
  wait(0);
  return d->sum != LOOPS * (LOOPS + 1) / 2;
}

int
main(void)
{
  leak_test("mutex", mutex_body);
  leak_test("semaphore", sem_body);
  leak_test("cond broadcast", cond_bcast_body);
  leak_test("cond signal", cond_signal_body);
  if (fails == 0)
    printf("usyncleak: ALL PASS\n");
  else
    printf("usyncleak: %d FAIL\n", fails);
  exit(fails);
}
