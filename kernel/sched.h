#ifndef XV6_SCHED_H
#define XV6_SCHED_H
#include "schedinfo.h"

// The scheduler owns context switches. The policy owns queue membership.
// Callers of ready/block/finish hold p->lock. pick() removes a task and
// releases the queue lock BEFORE the scheduler acquires that task's lock.
void sched_init(void);
void sched_new(struct proc *);
void sched_ready(struct proc *);
void sched_block(struct proc *);
void sched_finish(struct proc *);
struct proc *sched_pick(int cpu);
void sched_charge(struct proc *, uint64 now);
void idle_init(void);
void idle_run(struct proc *);
struct proc *idle_at(int);
int sched_set(int, int);
int sched_read(int, uint64, int);

// The three class implementations share this queue lock. No lock is
// acquired by a class callback. In particular, none calls sched() or swtch().
struct class_rq {
  struct spinlock lock;
  struct proc *rt_head[NPRIO], *rt_tail[NPRIO];
  struct proc *fair;
  struct proc *running[NCPU];
  uint64 min_vruntime;
};
struct sched_class {
  int policy;
  void (*enqueue)(struct class_rq *, struct proc *);
  struct proc *(*pick)(struct class_rq *, int);
  int (*tick)(struct class_rq *, struct proc *);
};
extern const struct sched_class rt_sched_class, fair_sched_class, idle_sched_class;
void fair_update_min(struct class_rq *, uint64);

static inline void
sched_request(int cpu)
{
  __atomic_store_n(&cpus[cpu].resched, 1, __ATOMIC_RELEASE);
}

static inline int
sched_pending(void)
{
  return __atomic_exchange_n(&mycpu()->resched, 0, __ATOMIC_ACQ_REL);
}
#endif
