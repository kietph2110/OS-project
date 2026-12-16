#ifndef URWLOCK_H
#define URWLOCK_H

#include "user/usync.h"

// Reader-writer lock built on a mutex and two condition variables.
// Many readers or one writer may hold it at a time. A waiting writer
// stops new readers from entering, so readers that keep arriving
// cannot starve writers.
typedef struct {
  mutex_t lock;        // Protects the three counters.
  cond_t readers_ok;   // Readers sleep here.
  cond_t writers_ok;   // Writers sleep here.
  int readers;         // Readers holding the lock.
  int writer;          // 1 while a writer holds the lock.
  int waiting_writers; // Writers waiting in rw_wrlock().
} rwlock_t;

void rw_init(rwlock_t *rw);
void rw_rdlock(rwlock_t *rw);
void rw_rdunlock(rwlock_t *rw);
void rw_wrlock(rwlock_t *rw);
void rw_wrunlock(rwlock_t *rw);

#endif
