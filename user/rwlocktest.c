#include "kernel/types.h"
#include "user/user.h"
#include "user/urwlock.h"

// Tests for the reader-writer lock in user/urwlock.c. Every case runs
// in its own child process with the lock in a shmalloc page, so that
// the forked readers and writers share it. At the end the number of
// free pages must be the same as at the start.

#define READERS 3
#define WRITERS 2
#define RLOOPS  300
#define WLOOPS  200
#define LIMIT   50 // reader rounds before giving up on the writer

struct shared {
  rwlock_t rw;
  int readers_in; // readers inside the lock right now
  int writer_in;  // writers inside the lock right now
  int max_readers;
  int bad;
  int a, b; // a writer increments both; readers must see them equal
  int stop;
};

int fails;

struct shared *
setup(void)
{
  struct shared *s = shmalloc(1);

  if (s == 0) {
    printf("rwlocktest: shmalloc failed\n");
    exit(1);
  }
  rw_init(&s->rw);
  return s;
}

// Waits for n children and returns how many of them failed.
int
waitall(int n)
{
  int status, bad = 0;

  for (int i = 0; i < n; i++) {
    wait(&status);
    if (status != 0)
      bad++;
  }
  return bad;
}

void
enter_read(struct shared *s)
{
  int n = __atomic_add_fetch(&s->readers_in, 1, __ATOMIC_SEQ_CST);
  int max = __atomic_load_n(&s->max_readers, __ATOMIC_SEQ_CST);

  while (n > max &&
         !__atomic_compare_exchange_n(&s->max_readers, &max, n, 0,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
    ;
  if (__atomic_load_n(&s->writer_in, __ATOMIC_SEQ_CST) != 0)
    __atomic_add_fetch(&s->bad, 1, __ATOMIC_SEQ_CST);
}

void
leave_read(struct shared *s)
{
  __atomic_sub_fetch(&s->readers_in, 1, __ATOMIC_SEQ_CST);
}

void
enter_write(struct shared *s)
{
  if (__atomic_add_fetch(&s->writer_in, 1, __ATOMIC_SEQ_CST) != 1 ||
      __atomic_load_n(&s->readers_in, __ATOMIC_SEQ_CST) != 0)
    __atomic_add_fetch(&s->bad, 1, __ATOMIC_SEQ_CST);
}

void
leave_write(struct shared *s)
{
  __atomic_sub_fetch(&s->writer_in, 1, __ATOMIC_SEQ_CST);
}

// One process takes and releases the read lock (twice, nested) and the
// write lock; nothing may block and the counters must be back to 0.
int
test_single(void)
{
  struct shared *s = setup();

  rw_rdlock(&s->rw);
  rw_rdlock(&s->rw);
  rw_rdunlock(&s->rw);
  rw_rdunlock(&s->rw);
  rw_wrlock(&s->rw);
  rw_wrunlock(&s->rw);
  return s->rw.readers != 0 || s->rw.writer != 0 || s->rw.waiting_writers != 0;
}

// Readers stay inside for a while; more than one must be inside at once.
int
test_readers_share(void)
{
  struct shared *s = setup();

  for (int i = 0; i < READERS + 1; i++) {
    if (fork() == 0) {
      rw_rdlock(&s->rw);
      enter_read(s);
      pause(5);
      leave_read(s);
      rw_rdunlock(&s->rw);
      exit(0);
    }
  }
  if (waitall(READERS + 1) != 0)
    return 1;
  return s->max_readers < 2 || s->bad != 0;
}

// Writers increment a and b with a gap in between; readers must never
// see a writer inside, and a writer never sees anyone else inside.
int
test_writer_exclusive(void)
{
  struct shared *s = setup();

  for (int i = 0; i < WRITERS; i++) {
    if (fork() == 0) {
      for (int j = 0; j < WLOOPS; j++) {
        rw_wrlock(&s->rw);
        enter_write(s);
        s->a++;
        for (volatile int k = 0; k < 100; k++)
          ;
        s->b++;
        leave_write(s);
        rw_wrunlock(&s->rw);
      }
      exit(0);
    }
  }
  for (int i = 0; i < READERS; i++) {
    if (fork() == 0) {
      for (int j = 0; j < RLOOPS; j++) {
        rw_rdlock(&s->rw);
        enter_read(s);
        if (s->a != s->b)
          __atomic_add_fetch(&s->bad, 1, __ATOMIC_SEQ_CST);
        leave_read(s);
        rw_rdunlock(&s->rw);
      }
      exit(0);
    }
  }
  if (waitall(WRITERS + READERS) != 0)
    return 1;
  return s->bad != 0 || s->a != WRITERS * WLOOPS || s->b != WRITERS * WLOOPS;
}

// Readers keep taking the read lock so that it is almost never free.
// A writer arrives later and must still get in: a reader that loops
// LIMIT times without seeing stop means the writer starved.
int
test_writer_not_starved(void)
{
  struct shared *s = setup();

  for (int i = 0; i < READERS; i++) {
    if (fork() == 0) {
      for (int j = 0; j < LIMIT; j++) {
        rw_rdlock(&s->rw);
        if (__atomic_load_n(&s->stop, __ATOMIC_SEQ_CST)) {
          rw_rdunlock(&s->rw);
          exit(0);
        }
        pause(1);
        rw_rdunlock(&s->rw);
      }
      exit(1);
    }
  }
  pause(5);
  if (fork() == 0) {
    rw_wrlock(&s->rw);
    __atomic_store_n(&s->stop, 1, __ATOMIC_SEQ_CST);
    rw_wrunlock(&s->rw);
    exit(0);
  }
  return waitall(READERS + 1) != 0;
}

void
run(char *name, int (*test)(void))
{
  int status;

  if (fork() == 0)
    exit(test());
  wait(&status);
  if (status == 0) {
    printf("%s: PASS\n", name);
  } else {
    printf("%s: FAIL\n", name);
    fails++;
  }
}

int
main(void)
{
  int before = freepages();

  run("single process", test_single);
  run("readers share the lock", test_readers_share);
  run("writer exclusive", test_writer_exclusive);
  run("writer not starved", test_writer_not_starved);

  int after = freepages();
  if (before == after) {
    printf("no page leak: PASS\n");
  } else {
    printf("no page leak: FAIL (%d free before, %d after)\n", before, after);
    fails++;
  }

  if (fails == 0)
    printf("rwlocktest: ALL PASS\n");
  else
    printf("rwlocktest: %d FAIL\n", fails);
  exit(fails);
}
