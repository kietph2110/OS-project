#include "kernel/types.h"
#include "user/user.h"
#include "user/urwlock.h"

void
rw_init(rwlock_t *rw)
{
  mutex_init(&rw->lock);
  cond_init(&rw->readers_ok);
  cond_init(&rw->writers_ok);
  rw->readers = 0;
  rw->writer = 0;
  rw->waiting_writers = 0;
}

void
rw_rdlock(rwlock_t *rw)
{
  mutex_lock(&rw->lock);
  // Also wait while a writer is waiting, otherwise readers that keep
  // arriving could hold the lock forever.
  while (rw->writer || rw->waiting_writers > 0)
    cond_wait(&rw->readers_ok, &rw->lock);
  rw->readers++;
  mutex_unlock(&rw->lock);
}

void
rw_rdunlock(rwlock_t *rw)
{
  mutex_lock(&rw->lock);
  rw->readers--;
  // The last reader out lets one waiting writer in.
  if (rw->readers == 0)
    cond_signal(&rw->writers_ok);
  mutex_unlock(&rw->lock);
}

void
rw_wrlock(rwlock_t *rw)
{
  mutex_lock(&rw->lock);
  rw->waiting_writers++;
  while (rw->writer || rw->readers > 0)
    cond_wait(&rw->writers_ok, &rw->lock);
  rw->waiting_writers--;
  rw->writer = 1;
  mutex_unlock(&rw->lock);
}

void
rw_wrunlock(rwlock_t *rw)
{
  mutex_lock(&rw->lock);
  rw->writer = 0;
  // Hand over to the next writer if there is one, else wake all readers.
  if (rw->waiting_writers > 0)
    cond_signal(&rw->writers_ok);
  else
    cond_broadcast(&rw->readers_ok);
  mutex_unlock(&rw->lock);
}
