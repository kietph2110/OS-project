#ifndef USER_USYNC_H
#define USER_USYNC_H

// User-space spinlock using atomic operations.
typedef struct {
  int locked;
} uspinlock_t;

void uspin_init(uspinlock_t *lk);
void uspin_lock(uspinlock_t *lk);
void uspin_unlock(uspinlock_t *lk);

/*
 * Three-state futex-based mutex.
 * 0: unlocked
 * 1: locked without known waiters
 * 2: locked with possible waiters
 */
typedef struct {
  int state;
} mutex_t;

void mutex_init(mutex_t *m);
void mutex_lock(mutex_t *m);
void mutex_unlock(mutex_t *m);

/*
 * Counting semaphore based on futex.
 *
 * value > 0: available permits
 * value = 0: no permits available
 * value < 0: unsatisfied wait requests
 */
typedef struct {
  mutex_t lock;
  int value;
  int next_ticket;   // Next waiting ticket.
  int served_ticket; // Boundary of granted tickets.
  int sequence;      // Futex notification sequence.
} sem_t;

void sem_init(sem_t *s, int initial);
void sem_wait(sem_t *s);
void sem_post(sem_t *s);

// Notification sequence for a condition variable.
// The predicate is protected by an external mutex.
typedef struct {
  int seq;
} cond_t;

void cond_init(cond_t *cv);
void cond_wait(cond_t *cv, mutex_t *m);
void cond_signal(cond_t *cv);
void cond_broadcast(cond_t *cv);

// Reusable barrier for a fixed number of participants.
typedef struct {
  mutex_t lock;
  cond_t cv;
  int n;                   // Required participants.
  int arrived;             // Arrivals in the current round.
  unsigned int generation; // Current synchronization round.
} barrier_t;

void barrier_init(barrier_t *b, int n);
void barrier_wait(barrier_t *b);

// Bounded circular buffer for producers and consumers.
typedef struct {
  sem_t empty;  // Available slots.
  sem_t full;   // Available items.
  mutex_t lock; // Protects buffer operations.

  int *data;
  int capacity;
  int head; // Next read position.
  int tail; // Next write position.
} bbuf_t;

void bbuf_init(bbuf_t *b, int *storage, int n);
void bbuf_put(bbuf_t *b, int value);
int bbuf_get(bbuf_t *b);

// Acquire and release chopsticks using resource ordering.
void philo_take(mutex_t *chopsticks, int id, int n);
void philo_put(mutex_t *chopsticks, int id, int n);

#endif
