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

// Four processes go through a barrier PHASES times.  After each
// barrier_wait() every process must have reached the same phase.
#define BARRIER_N 4
#define PHASES    50

struct barrier_data {
  barrier_t b;
  int phase[BARRIER_N];
  int bad;
};

int
barrier_body(void)
{
  struct barrier_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  barrier_init(&d->b, BARRIER_N);
  for (int i = 0; i < BARRIER_N; i++) {
    if (fork() == 0) {
      for (int p = 1; p <= PHASES; p++) {
        __atomic_store_n(&d->phase[i], p, __ATOMIC_RELEASE);
        barrier_wait(&d->b);
        for (int j = 0; j < BARRIER_N; j++)
          if (__atomic_load_n(&d->phase[j], __ATOMIC_ACQUIRE) < p)
            __atomic_add_fetch(&d->bad, 1, __ATOMIC_RELAXED);
      }
      exit(0);
    }
  }
  for (int i = 0; i < BARRIER_N; i++)
    wait(0);
  return d->bad != 0;
}

// Two producers and two consumers pass values through an 8-slot bounded
// buffer.  The buffer and its storage are both in the shared page.
#define BBUF_SLOTS 8
#define BBUF_ITEMS 200

struct bbuf_data {
  bbuf_t b;
  int storage[BBUF_SLOTS];
  mutex_t m;
  int sum;
};

int
bbuf_body(void)
{
  struct bbuf_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  bbuf_init(&d->b, d->storage, BBUF_SLOTS);
  mutex_init(&d->m);
  for (int i = 0; i < 4; i++) {
    if (fork() == 0) {
      for (int j = 1; j <= BBUF_ITEMS; j++) {
        if (i < 2) {
          bbuf_put(&d->b, j);
        } else {
          int v = bbuf_get(&d->b);
          mutex_lock(&d->m);
          d->sum += v;
          mutex_unlock(&d->m);
        }
      }
      exit(0);
    }
  }
  for (int i = 0; i < 4; i++)
    wait(0);
  return d->sum != BBUF_ITEMS * (BBUF_ITEMS + 1);
}

// Five philosophers, one mutex_t per chopstick, all in the shared page.
// Two neighbours must never eat at the same time.
#define PHILO_N 5
#define MEALS   50

struct philo_data {
  mutex_t chopsticks[PHILO_N];
  int eating[PHILO_N];
  int meals[PHILO_N];
  int bad;
};

int
philo_body(void)
{
  struct philo_data *d = shmalloc(1);

  if (d == 0)
    return 1;
  for (int i = 0; i < PHILO_N; i++)
    mutex_init(&d->chopsticks[i]);
  for (int i = 0; i < PHILO_N; i++) {
    if (fork() == 0) {
      int left = (i + PHILO_N - 1) % PHILO_N;
      int right = (i + 1) % PHILO_N;
      for (int j = 0; j < MEALS; j++) {
        philo_take(d->chopsticks, i, PHILO_N);
        __atomic_store_n(&d->eating[i], 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&d->eating[left], __ATOMIC_SEQ_CST) ||
            __atomic_load_n(&d->eating[right], __ATOMIC_SEQ_CST))
          __atomic_add_fetch(&d->bad, 1, __ATOMIC_RELAXED);
        d->meals[i]++;
        __atomic_store_n(&d->eating[i], 0, __ATOMIC_SEQ_CST);
        philo_put(d->chopsticks, i, PHILO_N);
      }
      exit(0);
    }
  }
  for (int i = 0; i < PHILO_N; i++)
    wait(0);
  for (int i = 0; i < PHILO_N; i++)
    if (d->meals[i] != MEALS)
      return 1;
  return d->bad != 0;
}

int
main(void)
{
  leak_test("mutex", mutex_body);
  leak_test("semaphore", sem_body);
  leak_test("cond broadcast", cond_bcast_body);
  leak_test("cond signal", cond_signal_body);
  leak_test("barrier", barrier_body);
  leak_test("bounded buffer", bbuf_body);
  leak_test("philosophers", philo_body);
  if (fails == 0)
    printf("usyncleak: ALL PASS\n");
  else
    printf("usyncleak: %d FAIL\n", fails);
  exit(fails);
}
