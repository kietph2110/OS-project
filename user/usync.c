#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"
#include "user/usync.h"

// Initialize before making the lock available to other users.
void
uspin_init(uspinlock_t *lk)
{
  __atomic_store_n(&lk->locked, 0, __ATOMIC_RELAXED);
}

// Busy-wait until the lock is acquired.
void
uspin_lock(uspinlock_t *lk)
{
  while (__atomic_exchange_n(&lk->locked, 1, __ATOMIC_ACQUIRE) != 0)
    ;
}

// Only the current holder may release the lock.
void
uspin_unlock(uspinlock_t *lk)
{
  __atomic_store_n(&lk->locked, 0, __ATOMIC_RELEASE);
}

// Initialize before exposing the mutex to other processes.
void
mutex_init(mutex_t *m)
{
  __atomic_store_n(&m->state, 0, __ATOMIC_RELAXED);
}

void
mutex_lock(mutex_t *m)
{
  int expected = 0;

  // Fast path: acquire without entering the kernel.
  if (__atomic_compare_exchange_n(&m->state, &expected, 1, 0, __ATOMIC_ACQUIRE,
                                  __ATOMIC_RELAXED))
    return;

  // Slow path: keep the possible-waiter state when acquiring.
  for (;;) {
    if (__atomic_exchange_n(&m->state, 2, __ATOMIC_ACQUIRE) == 0)
      return;

    futex_wait(&m->state, 2);
  }
}

void
mutex_unlock(mutex_t *m)
{
  int old = __atomic_exchange_n(&m->state, 0, __ATOMIC_RELEASE);

  if (old == 2)
    futex_wake(&m->state, 1);
}

/*
 * Initialize a counting semaphore.
 */
void
sem_init(sem_t *s, int initial)
{
  mutex_init(&s->lock);
  s->value = initial < 0 ? 0 : initial;
  s->next_ticket = 0;
  s->served_ticket = 0;
  __atomic_store_n(&s->sequence, 0, __ATOMIC_RELAXED);
}

/*
 * Acquire one permit, sleeping if unavailable.
 */
void
sem_wait(sem_t *s)
{
  mutex_lock(&s->lock);

  s->value--;

  // A permit was immediately available.
  if (s->value >= 0) {
    mutex_unlock(&s->lock);
    return;
  }

  // No permit: obtain a waiting ticket.
  int ticket = s->next_ticket++;

  for (;;) {
    // This ticket has received a permit.
    if (s->served_ticket > ticket) {
      mutex_unlock(&s->lock);
      return;
    }

    int expected = __atomic_load_n(&s->sequence, __ATOMIC_ACQUIRE);

    mutex_unlock(&s->lock);

    // May sleep, or return immediately if sequence changed.
    futex_wait(&s->sequence, expected);

    mutex_lock(&s->lock);
  }
}

/*
 * Release one permit.
 */
void
sem_post(sem_t *s)
{
  int wake;

  mutex_lock(&s->lock);

  // A negative value means a wait request is unserved.
  wake = (s->value < 0);
  s->value++;

  if (wake) {
    s->served_ticket++;
    __atomic_add_fetch(&s->sequence, 1, __ATOMIC_RELEASE);
  }

  mutex_unlock(&s->lock);

  // Wake all registered waiters; ticket order
  // decides which waiter has received a permit.
  if (wake)
    futex_wake(&s->sequence, 64);
}

void
cond_init(cond_t *cv)
{
  __atomic_store_n(&cv->seq, 0, __ATOMIC_RELAXED);
}

// The caller holds m and rechecks its predicate after this call.
void
cond_wait(cond_t *cv, mutex_t *m)
{
  int expected = __atomic_load_n(&cv->seq, __ATOMIC_ACQUIRE);
  mutex_unlock(m);
  futex_wait(&cv->seq, expected);
  mutex_lock(m);
}

void
cond_signal(cond_t *cv)
{
  __atomic_add_fetch(&cv->seq, 1, __ATOMIC_RELEASE);
  futex_wake(&cv->seq, 1);
}

void
cond_broadcast(cond_t *cv)
{
  __atomic_add_fetch(&cv->seq, 1, __ATOMIC_RELEASE);
  futex_wake(&cv->seq, NPROC);
}

void
barrier_init(barrier_t *b, int n)
{
  mutex_init(&b->lock);
  cond_init(&b->cv);
  b->n = n;
  b->arrived = 0;
  b->generation = 0;
}

void
barrier_wait(barrier_t *b)
{
  mutex_lock(&b->lock);

  unsigned int generation = b->generation;

  if (++b->arrived == b->n) {
    b->arrived = 0;
    b->generation++;

    cond_broadcast(&b->cv);
  } else {
    while (generation == b->generation)
      cond_wait(&b->cv, &b->lock);
  }

  mutex_unlock(&b->lock);
}

void
bbuf_init(bbuf_t *b, int *storage, int n)
{
  sem_init(&b->empty, n);
  sem_init(&b->full, 0);
  mutex_init(&b->lock);

  b->data = storage;
  b->capacity = n;
  b->head = 0;
  b->tail = 0;
}

void
bbuf_put(bbuf_t *b, int value)
{
  sem_wait(&b->empty);

  mutex_lock(&b->lock);

  b->data[b->tail] = value;
  b->tail = (b->tail + 1) % b->capacity;

  mutex_unlock(&b->lock);

  sem_post(&b->full);
}

int
bbuf_get(bbuf_t *b)
{
  sem_wait(&b->full);

  mutex_lock(&b->lock);

  int value = b->data[b->head];
  b->head = (b->head + 1) % b->capacity;

  mutex_unlock(&b->lock);

  sem_post(&b->empty);

  return value;
}

void
philo_take(mutex_t *chopsticks, int id, int n)
{
  int left = id;
  int right = (id + 1) % n;

  int first = left < right ? left : right;
  int second = left < right ? right : left;

  mutex_lock(&chopsticks[first]);
  mutex_lock(&chopsticks[second]);
}

void
philo_put(mutex_t *chopsticks, int id, int n)
{
  int left = id;
  int right = (id + 1) % n;

  int first = left < right ? left : right;
  int second = left < right ? right : left;

  mutex_unlock(&chopsticks[second]);
  mutex_unlock(&chopsticks[first]);
}
